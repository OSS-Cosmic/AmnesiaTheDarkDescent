#include "../BindlessAccess.h"
#include "../HostDefinitions.h"
#include "../Constants.h"
import SceneTypes;
import bindless;
import PerFrame.resource;
import ILight;
import RC.RcCommon;
#include "RcTriangles.h"

// Layer 0: diffuse visibility ratio (rgb), a = shadowed light present.
// Layer 1: specular visibility ratio (rgb).
[vk::binding(57, 2)] RWTexture2DArray<float4> gRcVisibilityRW;
[vk::binding(59, 2)] Texture2D<uint4> gRcSurface;
// Temporal light reservoir (chandra algorithm/ris.rs): last frame's choice per
// pixel, reprojected with the motion vectors and validated against last
// frame's filtered depth/normal (the denoiser's display image).
[vk::binding(60, 2)] Texture2D<float2> gRcMotion;
[vk::binding(66, 2)] Texture2DArray<float4> gRcPrevGeometry;
[vk::binding(67, 2)] Texture2D<uint2> gRcReservoirPrev;
[vk::binding(68, 2)] RWTexture2D<uint2> gRcReservoirOut;

// Project a sample on the biased segment. Negative values are in front.
bool rcDepth(float3 p, out uint2 pixel, out float delta, out float3 scene)
{
    pixel = uint2(0); delta = 0; scene = float3(0);
    float4 v = mul(gPerFrame.viewMat, float4(p, 1));
    float4 clip = mul(gPerFrame.projMat, v);
    if (clip.w <= 0.0f || any(abs(clip.xy) >= clip.w)) return false;
    float2 uv = clip.xy / clip.w * float2(0.5f,-0.5f) + 0.5f;
    uint2 size = uint2(gRc.screenWidth, gRc.screenHeight);
    pixel = min(uint2(uv * float2(size)), size - 1u);
    float4 hit = gRcPosition.Load(int3(pixel,0));
    scene = hit.xyz;
    delta = abs(v.z) - abs(mul(gPerFrame.viewMat, float4(scene,1)).z);
    return hit.w > 0.0f;
}

float rcContact(RcSurface s, LightSample ls, float radius, float reach)
{
    float bias = gRc.baseInterval * 0.25f;
    float3 origin = s.position + s.normal * bias;
    float3 segment = rcBiasedSegment(ls.dir, ls.distance, s.normal, bias);
    float len = length(segment);
    float limit = min(rcShadowSegment(len, rcEmitterTrim(radius,reach)), 32.0f);
    if (limit <= bias || dot(segment, ls.dir) <= 0) return 1;
    float3 dir = segment / len;
    uint count = 24u;
    float prev = bias;
    for (uint i = 1; i <= count; ++i)
    {
        float t = lerp(bias, limit, float(i) / float(count));
        uint2 pixel;
        float delta;
        float3 hit;
        if (rcDepth(origin + t * dir, pixel, delta, hit) && delta > 0 && delta < gRc.screenThickness + t - prev)
        {
            float lo = prev, hi = t;
            [unroll]
            for (int j = 0; j < 3; ++j)
            {
                float mid = (lo + hi) * 0.5f;
                if (rcDepth(origin + mid * dir, pixel, delta, hit) && delta > 0) hi = mid;
                else lo = mid;
            }
            if (rcDepth(origin + hi * dir, pixel, delta, hit) && delta > 0 &&
                dot(hit - s.position, s.normal) > bias)
            {
                float z = abs(mul(gPerFrame.viewMat, float4(hit,1)).z);
                float footprint = 2.0f * z * tan(gPerFrame.cameraFov * 0.5f) / float(gRc.screenHeight);
                float thickness = min(gRc.screenThickness, max(0.025f, footprint * 3.0f));
                if (delta <= thickness)
                {
                    uint slot = gRcSurface.Load(int3(pixel,0)).x;
                    if ((BINDLESS_SCENE_OBJECTS(slot).renderFlags & kObjectFlagShadowCaster) != 0u)
                    {
                        uint2 edge = min(pixel, uint2(gRc.screenWidth,gRc.screenHeight) - 1u - pixel);
                        float confidence = smoothstep(0.0f, 12.0f, float(min(edge.x,edge.y)));
                        return 1.0f - confidence * (1.0f - smoothstep(0.8f,1.0f,hi/limit));
                    }
                }
            }
        }
        prev = t;
    }
    return 1;
}

// One shadowed light as seen from the receiver: its sample, emitter size,
// reach and unshadowed power.
struct RcCandidate
{
    LightSample ls;
    float radius;
    float reach;
    float3 power;
    float weight; // luminance of power
    float3 spec;  // power * GGX D at kRcShadowSpecAlpha: specular ranking
    uint index;   // world light index, decorrelates the disk sample
    uint type;    // 0 point, 1 spot, 2 area, 3 directional
    bool valid;
};

RcCandidate rcNoCandidate()
{
    RcCandidate c = {};
    c.valid = false;
    return c;
}

// Evaluates world light `i` (points, spots, areas, then directionals) at s.
RcCandidate rcEvaluateLight(uint i, RcSurface s)
{
    RcCandidate c = rcNoCandidate();
    c.index = i;
    LightSample ls;
    bool ok = false;
    if (i < gPerFrame.pointLightCount)
    {
        PointLight l = gPointLights[i];
        ok = l.sample(s.position,0,ls);
        c.radius = max(l.sourceRadius,gRc.minEmitterRadius); c.reach = l.radius; c.type = 0;
    }
    else if ((i -= gPerFrame.pointLightCount) < gPerFrame.spotLightCount)
    {
        SpotLight l = gSpotLights[i];
        ok = l.sample(s.position,0,ls);
        c.radius = max(l.sourceRadius,gRc.minEmitterRadius); c.reach = l.radius; c.type = 1;
    }
    else if ((i -= gPerFrame.spotLightCount) < gPerFrame.areaLightCount)
    {
        RectLight l = gAreaLights[i];
        ok = l.sample(s.position,0,ls);
        c.radius = max(0.5f*length(float2(l.width,l.height)),gRc.minEmitterRadius); c.reach = l.radius; c.type = 2;
    }
    else
    {
        DirectionalLight l = gDirectionalLights[i - gPerFrame.areaLightCount];
        ok = l.sample(s.position,0,ls);
        c.radius = 0; c.reach = 0; c.type = 3;
    }
    if (!ok) return c;
    c.ls = ls;
    float3 li = select(isfinite(ls.Li), max(ls.Li,0.0f), float3(0));
    c.power = li * saturate(dot(s.normal, ls.dir));
    c.weight = rcShadowLuminance(c.power.x, c.power.y, c.power.z);
    float3 V = rcSafeNormalize(gPerFrame.posW - s.position, s.normal);
    float3 H = rcSafeNormalize(V + ls.dir, s.normal);
    c.spec = c.power * rcSpecularWeight(dot(s.normal, H), kRcShadowSpecAlpha);
    c.valid = c.weight > 0.0f;
    return c;
}

float rcCandidateVisibility(RcSurface s, RcCandidate c, uint2 pixel)
{
    if (gRc.geometry.z == 0u || gRc.shadowDebug == 1u)
        return rcContact(s, c.ls, c.radius, c.reach);
    float2 u = rcShadowSample(pixel.x, pixel.y, gRc.tick, c.index);
    return rcTriangleVisibility(s, c.ls, c.reach, c.radius, u);
}

// Last frame's reservoir at the surface's previous pixel, if the surface was
// visible there. Empty otherwise.
RcReservoir rcPreviousReservoir(uint2 pixel, RcSurface s)
{
    RcReservoir none;
    none.light = kRcReservoirNone; none.hash = 0; none.m = 0; none.ratio = 0;
    if (gRc.historyWeight <= 0) return none;
    uint2 size = uint2(gRc.screenWidth, gRc.screenHeight);
    float2 uv = (float2(pixel) + 0.5f) / float2(size) - gRcMotion.Load(int3(pixel, 0))
              + float2(gPerFrame.jitterX - gPerFrame.prevJitterX, gPerFrame.jitterY - gPerFrame.prevJitterY);
    int2 q = int2(floor(uv * float2(size)));
    if (any(q < 0) || any(q >= int2(size))) return none;
    float4 geometry = gRcPrevGeometry.Load(int4(q, 0, 0));
    if (geometry.a <= 0) return none;
    float expected = abs(mul(gPerFrame.prevViewMat, float4(s.position, 1)).z);
    float3 normal = gRcPrevGeometry.Load(int4(q, 1, 0)).xyz;
    if (rcHistoryConfidence(geometry.a - expected, expected, dot(normal, s.normal), 0.0f) < 0.25f)
        return none;
    return rcReservoirClamp(rcReservoirUnpack(gRcReservoirPrev.Load(int3(q, 0))), kRcReservoirMaxM - 1.0f);
}

void rcPushCandidate(inout RcPick pick, inout RcCandidate chosen, RcCandidate c)
{
    pick = rcPickAdd(pick, c.weight);
    if (pick.taken != 0u) chosen = c;
}

// Tile bounds include every valid receiver, including depth discontinuities.
groupshared float3 tileMin[256];
groupshared float3 tileMax[256];
groupshared uint tileLights[kRcTileCapacity];
groupshared uint tileCount;

bool rcCandidate(uint index, float3 low, float3 high)
{
    float3 pos;
    float radius;
    uint enabled;
    if (index < gPerFrame.pointLightCount)
    {
        PointLight l = gPointLights[index];
        pos = l.position; radius = l.radius; enabled = l.shadowEnabled;
    }
    else if ((index -= gPerFrame.pointLightCount) < gPerFrame.spotLightCount)
    {
        SpotLight l = gSpotLights[index];
        pos = l.position; radius = l.radius; enabled = l.shadowEnabled;
    }
    else if ((index -= gPerFrame.spotLightCount) < gPerFrame.areaLightCount)
    {
        RectLight l = gAreaLights[index];
        pos = l.position; radius = l.radius; enabled = l.shadowEnabled;
    }
    else
    {
        DirectionalLight l = gDirectionalLights[index - gPerFrame.areaLightCount];
        return l.radius > 0 && (l.shadowEnabled != 0u || gPerFrame.allLightsCastShadows != 0u);
    }
    float3 d = pos - clamp(pos, low, high);
    return radius > 0 && (enabled != 0u || gPerFrame.allLightsCastShadows != 0u) &&
           dot(d,d) <= radius * radius;
}

void rcShadowBody(uint3 id, uint lane)
{
    uint2 size = uint2(gRc.screenWidth, gRc.screenHeight);
    // Half-width dispatch: this thread traces one pixel of this frame's
    // checkerboard (rcCheckerPixel), so no lane idles.
    uint2 pixel = rcCheckerPixel(id.x, id.y, gRc.tick);
    RcSurface s = rcLoadSurface(min(pixel, size-1u), gPerFrame.invViewRotationMat);
    tileMin[lane] = s.valid ? s.position : float3(1e30f);
    tileMax[lane] = s.valid ? s.position : float3(-1e30f);
    if (lane == 0u) tileCount = 0u;
    GroupMemoryBarrierWithGroupSync();
    for (uint stride = 128u; stride > 0; stride >>= 1u)
    {
        if (lane < stride)
        {
            tileMin[lane] = min(tileMin[lane],tileMin[lane+stride]);
            tileMax[lane] = max(tileMax[lane],tileMax[lane+stride]);
        }
        GroupMemoryBarrierWithGroupSync();
    }
    uint count = gPerFrame.pointLightCount + gPerFrame.spotLightCount +
                 gPerFrame.areaLightCount + gPerFrame.directionalLightCount;
    for (uint i = lane; i < count; i += 256u)
    {
        if (rcCandidate(i, tileMin[0], tileMax[0]))
        {
            uint slot;
            InterlockedAdd(tileCount, 1u, slot);
            if (slot < kRcTileCapacity) tileLights[slot] = i;
        }
    }
    GroupMemoryBarrierWithGroupSync();
    if (any(pixel >= size)) return;
    // The untraced neighbour keeps its reservoir alive: carry last frame's
    // choice over (reprojected) so reuse survives the alternating pattern.
    uint2 other = uint2(pixel.x ^ 1u, pixel.y);
    if (other.x < size.x)
    {
        RcSurface so = rcLoadSurface(other, gPerFrame.invViewRotationMat);
        RcReservoir carried = rcPreviousReservoir(other, so);
        if (!so.valid) carried.light = kRcReservoirNone;
        gRcReservoirOut[other] = rcReservoirPack(carried);
    }
    // At most three shadow rays per pixel, whatever the light count: the
    // strongest light by diffuse power and the strongest by specular weight
    // (often the same, then one ray), plus one of the rest from the temporal
    // reservoir. Diffuse and specular get separate visibility ratios, so an
    // occluded light's highlight is not kept alive by other lights' diffuse.
    float3 total = float3(0), visible = float3(0);
    float3 totalSpec = float3(0), visibleSpec = float3(0);
    bool overflow = tileCount > kRcTileCapacity;
    uint lightCount = overflow ? count : tileCount;
    // One pass: track the strongest-diffuse (S) and strongest-specular (G)
    // lights; a light joins the reservoir stream once it holds neither role.
    RcCandidate strongest = rcNoCandidate();
    RcCandidate glossiest = rcNoCandidate();
    float glossWeight = 0;
    RcCandidate chosen = rcNoCandidate();
    RcPick pick = rcPickStart(rcShadowPickSample(pixel.x, pixel.y, gRc.tick));
    if (s.valid)
    for (uint j = 0; j < lightCount; ++j)
    {
        uint i = overflow ? j : tileLights[j];
        if (overflow && !rcCandidate(i,s.position,s.position)) continue;
        RcCandidate c = rcEvaluateLight(i, s);
        if (!c.valid) continue;
        total += c.power;
        totalSpec += c.spec;
        float g = rcShadowLuminance(c.spec.x, c.spec.y, c.spec.z);
        bool beatsS = !strongest.valid || c.weight > strongest.weight;
        bool beatsG = !glossiest.valid || g > glossWeight;
        RcCandidate oldS = strongest, oldG = glossiest;
        if (beatsS) strongest = c;
        if (beatsG) { glossiest = c; glossWeight = g; }
        // Every light ends in exactly one place: a role (S or G) or the
        // stream. Push whichever of {old S, old G, c} now holds no role.
        if (oldS.valid && oldS.index != strongest.index && oldS.index != glossiest.index)
            rcPushCandidate(pick, chosen, oldS);
        if (oldG.valid && oldG.index != oldS.index &&
            oldG.index != strongest.index && oldG.index != glossiest.index)
            rcPushCandidate(pick, chosen, oldG);
        if (c.index != strongest.index && c.index != glossiest.index)
            rcPushCandidate(pick, chosen, c);
    }
    bool twoStrong = glossiest.valid && strongest.valid && glossiest.index != strongest.index;
    float3 rest = max(total - strongest.power - (twoStrong ? glossiest.power : float3(0)), 0.0f);
    float3 restSpec = max(totalSpec - strongest.spec - (twoStrong ? glossiest.spec : float3(0)), 0.0f);
    RcReservoir stored;
    stored.light = kRcReservoirNone; stored.hash = 0; stored.m = 0; stored.ratio = 0;
    if (strongest.valid)
    {
        float v0 = rcCandidateVisibility(s, strongest, pixel);
        visible += strongest.power * v0;
        visibleSpec += strongest.spec * v0;
        if (twoStrong)
        {
            float v1 = rcCandidateVisibility(s, glossiest, pixel);
            visible += glossiest.power * v1;
            visibleSpec += glossiest.spec * v1;
        }
        float sum = rcShadowLuminance(total.x, total.y, total.z);
        if (chosen.valid && pick.total > kRcShadowMinShare * sum)
        {
            // Fresh reservoir {chosen, weightSum = sum of the rest, M = 1},
            // merged with last frame's (ReSTIR temporal reuse, 1/M weights).
            float weightSum = pick.total, m = 1.0f;
            RcReservoir previous = rcPreviousReservoir(pixel, s);
            if (previous.light != kRcReservoirNone && previous.light != strongest.index &&
                !(twoStrong && previous.light == glossiest.index) && previous.light < count)
            {
                RcCandidate z = rcEvaluateLight(previous.light, s);
                if (z.valid && rcLightHash(z.type, z.radius, z.reach) == previous.hash)
                {
                    float w = z.weight * previous.ratio;
                    weightSum += w;
                    m += previous.m;
                    // pick.u is still uniform after the stream; reuse it.
                    if (w > 0 && pick.u * weightSum < w) chosen = z;
                }
            }
            float W = weightSum / (m * chosen.weight);
            float v = rcCandidateVisibility(s, chosen, pixel);
            visible += chosen.power * W * v;
            visibleSpec += chosen.spec * W * v;
            // Keep the choice only while it is lit: occluded picks are not
            // reused, so pixels settle on the lights that reach them.
            if (v > 0)
            {
                stored.light = chosen.index;
                stored.hash = rcLightHash(chosen.type, chosen.radius, chosen.reach);
                stored.m = m;
                stored.ratio = weightSum / chosen.weight;
            }
        }
        else
        {
            visible += rest; // negligible remainder: unoccluded
            visibleSpec += restSpec;
        }
    }
    gRcReservoirOut[pixel] = rcReservoirPack(stored);
    float3 v = float3(rcVisibilityRatio(visible.x,total.x),rcVisibilityRatio(visible.y,total.y),
                      rcVisibilityRatio(visible.z,total.z));
    if (gRc.shadowDebug == 5u)
        v = gRc.geometry.z == 2u ? float3(0,1,0) : gRc.geometry.z == 1u ? float3(0,0,1) : float3(1,0,0);
    if (gRc.shadowDebug == 6u) v = float3(saturate(float(tileCount)/float(kRcTileCapacity)));
    float3 vs = float3(rcVisibilityRatio(visibleSpec.x,totalSpec.x),rcVisibilityRatio(visibleSpec.y,totalSpec.y),
                       rcVisibilityRatio(visibleSpec.z,totalSpec.z));
    if (gRc.shadowDebug == 5u || gRc.shadowDebug == 6u) vs = v;
    gRcVisibilityRW[uint3(pixel, 0)] = float4(v, any(total > 1e-6f) ? 1.0f : 0.0f);
    gRcVisibilityRW[uint3(pixel, 1)] = float4(vs, 0.0f);
}

