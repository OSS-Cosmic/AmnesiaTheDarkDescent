#include "../HostDefinitions.h"
#include "../BindlessAccess.h"
import SceneTypes;
import PerFrame.resource;
import RC.RcCommon;

// Shadow denoiser for the 1-2 ray per pixel visibility (RcShadowCommon.h),
// SVGF-style: temporal accumulation with a per-pixel history length, then
// two edge-aware a-trous passes whose strength falls as the history grows.
//
// History and filtered images are two-layer arrays:
//   layer 0: rgb visibility, a = view depth (0: no shadowed light here)
//   layer 1: world normal, a = history length in frames
//   layer 2: rgb specular visibility (separate ratio, RcShadowCommon.h)

[vk::binding(60, 2)] Texture2D<float2> gRcMotion;
[vk::binding(61, 2)] Texture2DArray<float4> gRcRaw; // 0: diffuse ratio, 1: specular ratio
[vk::binding(62, 2)] Texture2DArray<float4> gRcPrevious;
[vk::binding(63, 2)] RWTexture2DArray<float4> gRcFiltered;
[vk::binding(64, 2)] Texture2DArray<float4> gRcSpatialIn;
[vk::binding(65, 2)] RWTexture2DArray<float4> gRcSpatialOut;

struct RcSpatialPush { uint step; };
[vk::push_constant] RcSpatialPush gPushConstants HPL_PUSH_CONSTANT_REGISTER;

float rcViewDepth(float3 p) { return abs(mul(gPerFrame.viewMat, float4(p, 1)).z); }

// Raw luminance of the group plus a 2-pixel apron; negative: no shadowed light.
static const int kRcApron = 2;
static const int kRcTile = int(kRcGroupSize) + 2 * kRcApron;
groupshared float rcRawTile[kRcTile * kRcTile];
groupshared float rcRawSpecTile[kRcTile * kRcTile];

// History clamped in luminance to mean +- k sigma, keeping its colour.
float3 rcClampHistory(float3 history, float mean, float sigma, float k)
{
    float lum = rcShadowLuminance(history.r, history.g, history.b);
    float bounded = clamp(lum, mean - k * sigma - 0.02f, mean + k * sigma + 0.02f);
    return lum > 1e-4f ? history * (bounded / lum) : float3(bounded);
}

void rcTileMoments(int2 local, bool specular, out float mean, out float sigma)
{
    float sum = 0, m2 = 0, n = 0;
    for (int y = -2; y <= 2; ++y)
    for (int x = -2; x <= 2; ++x)
    {
        uint t = uint((local.y + y) * kRcTile + local.x + x);
        float v = specular ? rcRawSpecTile[t] : rcRawTile[t];
        if (v < 0) continue;
        sum += v; m2 += v * v; n += 1;
    }
    mean = sum / max(n, 1.0f);
    sigma = sqrt(max(m2 / max(n, 1.0f) - mean * mean, 0.0f));
}

[shader("compute")]
[numthreads(kRcGroupSize,kRcGroupSize,1)]
void rcTemporal(uint3 id : SV_DispatchThreadID, uint3 gid : SV_GroupID, uint gi : SV_GroupIndex)
{
    uint2 size = uint2(gRc.screenWidth, gRc.screenHeight);
    int2 origin = int2(gid.xy * kRcGroupSize) - kRcApron;
    for (uint t = gi; t < uint(kRcTile * kRcTile); t += kRcGroupSize * kRcGroupSize)
    {
        int2 q = clamp(origin + int2(int(t) % kRcTile, int(t) / kRcTile), int2(0), int2(size) - 1);
        float4 v = gRcRaw.Load(int4(q, 0, 0));
        float4 sp = gRcRaw.Load(int4(q, 1, 0));
        // Only this frame's checkerboard holds fresh samples.
        bool fresh = v.a > 0 && rcCheckerTraced(uint(q.x), uint(q.y), gRc.tick);
        rcRawTile[t] = fresh ? rcShadowLuminance(v.r, v.g, v.b) : -1.0f;
        rcRawSpecTile[t] = fresh ? rcShadowLuminance(sp.r, sp.g, sp.b) : -1.0f;
    }
    GroupMemoryBarrierWithGroupSync();
    if (any(id.xy >= size)) return;
    float4 raw = gRcRaw.Load(int4(id.xy, 0, 0));
    float3 rawSpec = gRcRaw.Load(int4(id.xy, 1, 0)).rgb;
    RcSurface s = rcLoadSurface(id.xy, gPerFrame.invViewRotationMat);
    // Not traced this frame (checkerboard): rebuild the sample from the four
    // traced cross neighbours on the same surface, and count it half.
    bool traced = rcCheckerTraced(id.x, id.y, gRc.tick);
    if (!traced && s.valid)
    {
        float3 sum = float3(0), sumSpec = float3(0);
        float total = 0, present = 0;
        float tolerance = 0.005f + rcViewDepth(s.position) * 0.002f;
        const int2 cross[4] = { int2(1,0), int2(-1,0), int2(0,1), int2(0,-1) };
        for (uint k = 0; k < 4; ++k)
        {
            int2 q = int2(id.xy) + cross[k];
            if (any(q < 0) || any(q >= int2(size))) continue;
            float4 v = gRcRaw.Load(int4(q, 0, 0));
            if (v.a <= 0) continue;
            RcSurface o = rcLoadSurface(uint2(q), gPerFrame.invViewRotationMat);
            if (!o.valid) continue;
            float w = rcEdgeWeight(dot(o.position - s.position, s.normal), tolerance)
                    * rcEdgeWeight(1 - dot(o.normal, s.normal), 0.15f) + 1e-4f;
            sum += w * v.rgb;
            sumSpec += w * gRcRaw.Load(int4(q, 1, 0)).rgb;
            total += w;
            present = 1;
        }
        raw = float4(total > 0 ? sum / total : raw.rgb, present);
        rawSpec = total > 0 ? sumSpec / total : rawSpec;
    }
    if (!s.valid || raw.a == 0)
    {
        gRcFiltered[uint3(id.xy, 0)] = float4(raw.rgb, 0);
        gRcFiltered[uint3(id.xy, 1)] = float4(s.normal, 0);
        gRcFiltered[uint3(id.xy, 2)] = float4(rawSpec, 0);
        return;
    }
    float depth = rcViewDepth(s.position);

    // 5x5 luminance moments of the raw signal bound the history. A 3x3 of
    // 1-3 binary samples is often uniform (sigma 0) and would reset history
    // to this frame's noise every frame.
    int2 local = int2(id.xy) - origin;
    float mean, sigma, meanSpec, sigmaSpec;
    rcTileMoments(local, false, mean, sigma);
    rcTileMoments(local, true, meanSpec, sigmaSpec);

    // Bilinear reprojection; each tap must be the same surface.
    float3 history = float3(0), historySpec = float3(0);
    float length = 0, weight = 0;
    if (gRc.historyWeight > 0)
    {
        float2 uv = (float2(id.xy) + 0.5f) / float2(size) - gRcMotion.Load(int3(id.xy, 0))
                  + float2(gPerFrame.jitterX - gPerFrame.prevJitterX, gPerFrame.jitterY - gPerFrame.prevJitterY);
        float2 at = uv * float2(size) - 0.5f;
        int2 base = int2(floor(at));
        float2 f = at - float2(base);
        float expected = abs(mul(gPerFrame.prevViewMat, float4(s.position, 1)).z);
        for (uint i = 0; i < 4; ++i)
        {
            int2 c = int2(i & 1u, i >> 1u);
            int2 q = base + c;
            if (any(q < 0) || any(q >= int2(size))) continue;
            float2 b = lerp(1 - f, f, float2(c));
            float4 old = gRcPrevious.Load(int4(q, 0, 0));
            if (old.a <= 0) continue;
            float4 meta = gRcPrevious.Load(int4(q, 1, 0));
            float w = b.x * b.y * rcHistoryConfidence(old.a - expected, expected, dot(meta.xyz, s.normal), 0.0f);
            if (!(w > 0)) continue;
            history += w * old.rgb;
            historySpec += w * gRcPrevious.Load(int4(q, 2, 0)).rgb;
            length += w * meta.a;
            weight += w;
        }
    }
    float3 result = raw.rgb, resultSpec = rawSpec;
    float len = 1;
    if (weight > 0.05f)
    {
        float previousLength = length / weight;
        // Tight right after a disocclusion, wide once converged so a still
        // image keeps averaging.
        float k = rcClampWidth(previousLength);
        len = min(previousLength + (traced ? 1.0f : 0.5f), kRcHistoryMax);
        float a = rcHistoryBlend(len) * (traced ? 1.0f : 0.5f);
        result = lerp(rcClampHistory(history / weight, mean, sigma, k), raw.rgb, a);
        resultSpec = lerp(rcClampHistory(historySpec / weight, meanSpec, sigmaSpec, k), rawSpec, a);
    }
    gRcFiltered[uint3(id.xy, 0)] = float4(result, min(depth, 65504.0f));
    gRcFiltered[uint3(id.xy, 1)] = float4(s.normal, len);
    gRcFiltered[uint3(id.xy, 2)] = float4(resultSpec, 0);
}

// View-space position of a pixel at view depth `depth` (the history's layer
// 0 alpha): pure ALU, so the a-trous taps need no G-buffer loads.
float3 rcViewPosition(int2 pixel, float depth, float2 size)
{
    float2 uv = (float2(pixel) + 0.5f) / size;
    float4 far = mul(gPerFrame.invProjMat, float4(uv.x * 2 - 1, 1 - uv.y * 2, 1, 1));
    float3 ray = far.xyz / far.w;
    return ray * (depth / max(abs(ray.z), 1e-6f));
}

[shader("compute")]
[numthreads(kRcGroupSize,kRcGroupSize,1)]
void rcSpatial(uint3 id : SV_DispatchThreadID)
{
    uint2 size = uint2(gRc.screenWidth, gRc.screenHeight);
    if (any(id.xy >= size)) return;
    float4 center = gRcSpatialIn.Load(int4(id.xy, 0, 0));
    float4 meta = gRcSpatialIn.Load(int4(id.xy, 1, 0));
    float3 centerSpec = gRcSpatialIn.Load(int4(id.xy, 2, 0)).rgb;
    gRcSpatialOut[uint3(id.xy, 1)] = meta;
    if (center.a <= 0)
    {
        gRcSpatialOut[uint3(id.xy, 0)] = center;
        gRcSpatialOut[uint3(id.xy, 2)] = float4(centerSpec, 0);
        return;
    }
    // Depth and normal come from the history itself (layer 0 a, layer 1 xyz).
    float2 fsize = float2(size);
    float3 p = rcViewPosition(int2(id.xy), center.a, fsize);
    float3 n = mul((float3x3)gPerFrame.viewMat, meta.xyz);
    int step = int(max(gPushConstants.step, 1u));
    float tolerance = 0.005f + center.a * 0.002f;
    float3 sum = float3(0), sumSpec = float3(0);
    float total = 0;
    for (int y = -1; y <= 1; ++y)
    for (int x = -1; x <= 1; ++x)
    {
        int2 q = int2(id.xy) + int2(x, y) * step;
        if (any(q < 0) || any(q >= int2(size))) continue;
        float4 v = gRcSpatialIn.Load(int4(q, 0, 0));
        if (v.a <= 0) continue;
        float w = rcAtrousTap3(x) * rcAtrousTap3(y);
        if (x != 0 || y != 0)
        {
            float3 o = gRcSpatialIn.Load(int4(q, 1, 0)).xyz;
            w *= rcEdgeWeight(dot(rcViewPosition(q, v.a, fsize) - p, n), tolerance)
               * rcEdgeWeight(1 - dot(o, meta.xyz), 0.15f);
        }
        if (!(w > 0)) continue;
        sum += w * v.rgb;
        sumSpec += w * gRcSpatialIn.Load(int4(q, 2, 0)).rgb;
        total += w;
    }
    float3 filtered = total > 0 ? sum / total : center.rgb;
    float3 filteredSpec = total > 0 ? sumSpec / total : centerSpec;
    float mix = rcSpatialMix(meta.a);
    gRcSpatialOut[uint3(id.xy, 0)] = float4(lerp(center.rgb, filtered, mix), center.a);
    gRcSpatialOut[uint3(id.xy, 2)] = float4(lerp(centerSpec, filteredSpec, mix), 0);
}
