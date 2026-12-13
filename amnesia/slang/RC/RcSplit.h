#pragma once
#include "../BindlessAccess.h"
#include "../HostDefinitions.h"
#include "../Constants.h"
import SceneTypes;
import bindless;
import PerFrame.resource;
import ILight;
import RC.RcCommon;
#include "RcTriangles.h"
#include "RcWork.h"

// Unshadowed diffuse light at a ray hit. Shadowing is applied afterwards to
// one picked light (rcShadeHit), not traced per light.
float3 rcBounceLight(RcSurface s, LightSample ls)
{
    float cosine = saturate(dot(s.normal,ls.dir));
    if (cosine <= 0) return float3(0);
    // A hit on top of a light can sample an unbounded falloff.
    float3 li = select(isfinite(ls.Li), max(ls.Li,0.0f), float3(0));
    return li * (cosine/kRcPi);
}

// One shadowed light at a hit, kept by the reservoir in rcShadeHit.
struct RcBounceLight
{
    LightSample ls;
    float reach;
    float3 light;
    float weight;
    bool valid;
};

void rcBouncePick(inout RcPick pick, inout RcBounceLight chosen, RcBounceLight candidate)
{
    pick = rcPickAdd(pick, candidate.weight);
    if (pick.taken != 0u) chosen = candidate;
}

// The strongest shadow-casting light at the hit is always traced; every other
// one goes through the pick (one more traced, divided by its probability). A
// light that loses the strongest role is handed to the pick then, so each
// light is seen by exactly one of the two. One coin flip no longer decides
// whether the dominant light's shadow lands, which showed as blotchy,
// crawling bounce light.
void rcBouncePush(inout RcPick pick, inout RcBounceLight chosen, inout RcBounceLight strongest,
                  LightSample ls, float reach, float3 contribution, bool shadowed)
{
    if (!shadowed) return;
    RcBounceLight candidate;
    candidate.ls = ls;
    candidate.reach = reach;
    candidate.light = contribution;
    candidate.weight = rcShadowLuminance(contribution.x, contribution.y, contribution.z);
    candidate.valid = candidate.weight > 0.0f;
    if (!candidate.valid) return;
    if (!strongest.valid || candidate.weight > strongest.weight)
    {
        if (strongest.valid) rcBouncePick(pick, chosen, strongest);
        strongest = candidate;
    }
    else
        rcBouncePick(pick, chosen, candidate);
}

// Reconstruct the actual triangle hit, including animated material UVs.
// Lights a caller must not see at bounce hits: the gameplay light sensor
// (RcProbe.cs) hides the player's own darkness-assist light and lantern, or
// they would light the walls and cancel their own darkness penalty. Ids are
// packed as Scene.slang packLightId (type << 30 | GPU slot).
static uint gRcExcludeCount = 0u;
static uint gRcExcludeIds[4];

bool rcLightExcluded(uint type, uint slot)
{
    uint id = (type << 30u) | (slot & 0x3fffffffu);
    for (uint k = 0u; k < gRcExcludeCount && k < 4u; ++k)
        if (gRcExcludeIds[k] == id) return true;
    return false;
}

float3 rcShadeHit(RcHit hit, float3 dir, float pickU, out RcSurface s)
{
    UniformObject obj = BINDLESS_SCENE_OBJECTS(hit.slot);
    uint i = hit.primitive * 3u;
    StandardRasterVertex a = fetchStandardRasterVertex(obj,i);
    StandardRasterVertex b = fetchStandardRasterVertex(obj,i+1);
    StandardRasterVertex c = fetchStandardRasterVertex(obj,i+2);
    float3 ab = b.position-a.position, ac = c.position-a.position;
    s.valid = true;
    s.position = mul(obj.modelMat,float4(a.position+hit.bary.x*ab+hit.bary.y*ac,1)).xyz;
    // Degenerate triangles have no normal; NaN here would poison the
    // fixed-point deposits and spread through merge and secondary bounce.
    s.normal = rcSafeNormalize(cross(mul((float3x3)obj.modelMat,ab),mul((float3x3)obj.modelMat,ac)),-dir);
    if (dot(s.normal,dir) > 0) s.normal = -s.normal;
    float2 uv = a.uv+(b.uv-a.uv)*hit.bary.x+(c.uv-a.uv)*hit.bary.y;
    uv = mul(obj.uvMat,float4(uv,0,1)).xy;
    DiffuseMaterial m = loadDiffuseMaterial(obj.materialID);
    float3 albedo = m.tex[0] == kInvalidTextureIndex ? float3(0.5f) : sampleBindless2DLevel(m.tex[0],uv,2).rgb;
    float3 emission = float3(0);
    if (m.tex[5] != kInvalidTextureIndex && obj.illuminationAmount > 0)
        emission = sampleBindless2DLevel(m.tex[5],uv,2).rgb * obj.illuminationAmount;
    float3 light = float3(0);
    LightSample ls;
    // Every light lands unshadowed; the strongest shadow-casting light is
    // traced, plus one of the rest picked by contribution whose occluded share
    // is removed divided by its pick probability. Two rays per hit at most
    // instead of one per light; the probe's moving average absorbs the rest.
    RcPick pick = rcPickStart(pickU);
    RcBounceLight chosen = {};
    chosen.valid = false;
    RcBounceLight strongest = {};
    strongest.valid = false;
    float3 contribution;
    uint np = gPerFrame.pointLightCount, ns = gPerFrame.spotLightCount;
    uint total = np+ns+gPerFrame.areaLightCount;
    int3 cell = rcLightCell(s.position);
    uint offset = rcLightOffset(uint3(clamp(cell,0,15)));
    uint count = gRcLights[offset];
    bool full = any(cell < 0) || any(cell >= 16) || count > kRcLightCapacity;
    if (full) count = total;
    for (uint j = 0; j < count + gPerFrame.directionalLightCount; ++j)
    {
        uint index;
        if (j >= count) index = total+(j-count);
        else if (full) index = j;
        else index = gRcLights[offset+1+j];
        bool allCast = gPerFrame.allLightsCastShadows != 0u;
        if (gRcExcludeCount != 0u)
        {
            uint type = index < np ? 0u : (index < np+ns ? 1u : (index < total ? 2u : 3u));
            uint slot = index - (type == 0u ? 0u : (type == 1u ? np : (type == 2u ? np+ns : total)));
            if (rcLightExcluded(type, slot)) continue;
        }
        if (index < np)
        {
            PointLight l = gPointLights[index];
            if (l.radius > 0 && l.sample(s.position,gRc.baseInterval,ls))
            {
                contribution = rcBounceLight(s,ls);
                light += contribution;
                rcBouncePush(pick,chosen,strongest,ls,l.radius,contribution,l.castsShadow() || allCast);
            }
        }
        else if (index < np+ns)
        {
            SpotLight l = gSpotLights[index-np];
            if (l.radius > 0 && l.sample(s.position,gRc.baseInterval,ls))
            {
                contribution = rcBounceLight(s,ls);
                light += contribution;
                rcBouncePush(pick,chosen,strongest,ls,l.radius,contribution,l.castsShadow() || allCast);
            }
        }
        else if (index < total)
        {
            RectLight l = gAreaLights[index-np-ns];
            if (l.radius > 0 && l.sample(s.position,gRc.baseInterval,ls))
            {
                contribution = rcBounceLight(s,ls);
                light += contribution;
                rcBouncePush(pick,chosen,strongest,ls,l.radius,contribution,l.castsShadow() || allCast);
            }
        }
        else
        {
            DirectionalLight l = gDirectionalLights[index-total];
            if (l.radius > 0 && l.sample(s.position,gRc.baseInterval,ls))
            {
                contribution = rcBounceLight(s,ls);
                light += contribution;
                rcBouncePush(pick,chosen,strongest,ls,l.radius,contribution,l.castsShadow() || allCast);
            }
        }
    }
    float3 occluded = float3(0);
    if (strongest.valid && rcTriangleVisibility(s,strongest.ls,strongest.reach) == 0)
        occluded += strongest.light;
    if (chosen.valid && rcTriangleVisibility(s,chosen.ls,chosen.reach) == 0)
        occluded += chosen.light * (pick.total / chosen.weight);
    light = max(light - occluded, 0.0f);
    if (gRc.secondary != 0u && gRc.geometry.w != 0u)
    {
        uint lod = min(7u,uint(rcLod(s.position))+2u);
        float4 prev = rcInterpolate(s.position,s.normal,lod);
        light += min(prev.rgb/max(prev.a,0.05f),float3(4));
    }
    return clamp(emission + albedo * light, 0.0f, 16.0f);
}

// Rays a base probe traces this frame: more where more pixels see it.
uint rcRayBudget(uint demand) { return min(gRc.rays, 4u + 2u*demand); }

// Direction k of a probe's scrambled R2 sequence this frame, on the hemisphere
// of `normal`.
float3 rcProbeRayDir(uint slot, uint k, float3 normal)
{
    uint claim = gRcCache[slot*8];
    float2 shift = float2(claim&65535u,claim>>16)/65536.0f;
    float2 u = frac(shift + float((gRc.tick&4095u)*gRc.rays+k)*float2(0.754877666f,0.569840296f));
    float z = 2*u.x-1;
    float phi = u.y*(2*kRcPi);
    float3 dir = float3(float2(cos(phi),sin(phi))*sqrt(saturate(1-z*z)),z);
    return dot(dir,normal) < 0 ? -dir : dir;
}

// Trace one ray from surface s for base probe `slot` (LOD lod, cell) and
// deposit it into every cascade it crosses. `record` stores the hit as next
// frame's secondary bounce source.
void rcTraceAndDeposit(uint slot, uint lod, int3 cell, RcSurface s, float3 dir, uint k, bool record)
{
    float r0 = rcSpacing(lod)*0.5f;
    float distance = rcIntervalEnd(gRc.cascadeCount-1u,r0);
    RcHit hit;
    float3 energy = float3(0);
    bool found = rcTraceGeometry(s.position+s.normal*0.001f,dir,distance,false,hit);
    if (found)
    {
        RcSurface bounce;
        energy = rcShadeHit(hit,dir,float(rcHash(slot*kRcMaxRays+k ^ gRc.tick*0x9e3779b9u))*(1.0f/4294967296.0f),bounce);
        if (!all(isfinite(energy))) energy = float3(0);
        if (record && gRc.secondary != 0u)
        {
            uint at = rcSecondary(slot,gRc.tick&1u);
            uint2 n = uint2(round(rcOct(bounce.normal)*65535.0f));
            gRcCache[at] = asuint(bounce.position.x);
            gRcCache[at+1] = asuint(bounce.position.y);
            gRcCache[at+2] = asuint(bounce.position.z);
            gRcCache[at+3] = max(1u,n.x | (n.y<<16));
        }
    }
    uint stop = rcHitLevel(distance,r0,gRc.cascadeCount);
    for (uint c=0; c<=stop; ++c)
    {
        uint probe = c == 0 ? slot : rcFind(rcKey(cell>>c,lod),c);
        if (probe == rcMissing) continue;
        uint side = rcSide(c);
        uint2 d = min(uint2(rcOct(dir)*float(side)),side-1u);
        rcDeposit(2u*(rcDirOffset(probe,c)+d.y*side+d.x),!found || c<stop,energy);
    }
}

// Secondary probes (seeded by last frame's hits, no pixel sees them): rays
// from their representative record. Visible probes take rays from
// rcPixelRaysBody instead.
void rcSplitBody(uint3 group, uint lane)
{
    if (group.x >= gRcCache[rcStats()]) return;
    uint slot = gRcCache[rcActive(group.x)];
    uint p = slot*8;
    uint request = gRcCache[p+4];
    if (rcPrimary(request)) return;
    if (lane >= 2u) return;
    uint lod = gRcCache[p+2] >> 25;
    RcSurface s = rcSource(request);
    int3 cell = int3(floor(s.position/rcSpacing(lod)));
    if (!rcMatches(slot,rcKey(cell,lod))) return;
    if (lane == 0) InterlockedAdd(gRcCache[rcStats()+3],2u);
    rcTraceAndDeposit(slot,lod,cell,s,rcProbeRayDir(slot,lane,s.normal),lane,false);
}

// chandra trace.rs compute_rays: every request-grid pixel traces from its own
// surface for the probes it registered with (one LOD, two in the band). Each
// probe hands out consecutive indices of its R2 sequence, so the rays of one
// probe are stratified even though they leave different pixels. A probe seen
// by few pixels gives each of them several rays to meet its budget.
void rcPixelRaysBody(uint index)
{
    if (index >= rcRequestGrid()) return;
    RcSurface s = rcLoadSurface(rcRequestPixel(index),gPerFrame.invViewRotationMat);
    if (!s.valid) return;
    float2 band = rcLodBlend(rcLod(s.position));
    uint levels = band.y > 0.0f ? 2u : 1u;
    for (uint level=0; level<levels; ++level)
    {
        uint lod = uint(band.x)+level;
        int3 cell = int3(floor(s.position/rcSpacing(lod)));
        uint slot = rcFind(rcKey(cell,lod),0u);
        if (slot == rcMissing || slot >= gRc.baseSlots) continue;
        uint demand = max(gRcCache[slot*8+5],1u);
        uint budget = rcRayBudget(demand);
        uint share = (budget + demand - 1u) / demand;
        uint first;
        InterlockedAdd(gRcRayCount[slot],share,first);
        if (first >= budget) continue;
        uint last = min(first+share,budget);
        InterlockedAdd(gRcCache[rcStats()+3],last-first);
        for (uint k=first; k<last; ++k)
            rcTraceAndDeposit(slot,lod,cell,s,rcProbeRayDir(slot,k,s.normal),k,k == 0u);
    }
}
