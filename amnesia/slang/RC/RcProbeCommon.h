#pragma once
// Gameplay illumination sensor for the Standard backend (cLightProbeQuery):
// the same question LightProbePass.cs answers for the ray-traced backend, with
// the radiance cascades' data, so the player's darkness/sanity follows what is
// rendered. Direct: every light's radiance times one traced shadow ray (no
// surface cosine: a point sensor integrates the sphere). Indirect: 64 fixed
// Fibonacci rays shaded like a cascade ray hit (rcShadeHit), times 4pi/64.
// Fixed directions and pick keep a still sensor still.
#include "RcSplit.h"

[vk::binding(0, 2)] StructuredBuffer<LightProbeRequest> gProbeRequests;
[vk::binding(1, 2)] RWStructuredBuffer<LightProbeResult> gProbeResults;

struct RcProbePush
{
    uint probeCount;
    uint excludeCount;
    uint excludeIds[kMaxLightProbeExcludes];
};
[vk::push_constant] RcProbePush gPushConstants HPL_PUSH_CONSTANT_REGISTER;

groupshared float3 rcProbeSamples[kLightProbeSampleCount];

float3 rcProbeDirection(uint i)
{
    float z = 1.0f - 2.0f * (float(i) + 0.5f) / float(kLightProbeSampleCount);
    float phi = float(i) * 2.399963229728653f;
    float r = sqrt(max(0.0f, 1.0f - z * z));
    return float3(r * cos(phi), r * sin(phi), z);
}

// Light `index` in RC order (points, spots, areas, directionals) as seen from
// `pos`, shadow-tested with one centre ray. Zero when excluded or culled.
float3 rcProbeLight(uint index, float3 pos)
{
    uint np = gPerFrame.pointLightCount, ns = gPerFrame.spotLightCount;
    uint total = np + ns + gPerFrame.areaLightCount;
    LightSample ls;
    bool ok = false, casts = false;
    float reach = 0;
    uint type, slot;
    if (index < np)
    {
        type = 0u; slot = index;
        PointLight l = gPointLights[slot];
        ok = l.radius > 0 && l.sample(pos, 0.0f, ls); casts = l.castsShadow(); reach = l.radius;
    }
    else if (index < np + ns)
    {
        type = 1u; slot = index - np;
        SpotLight l = gSpotLights[slot];
        ok = l.radius > 0 && l.sample(pos, 0.0f, ls); casts = l.castsShadow(); reach = l.radius;
    }
    else if (index < total)
    {
        type = 2u; slot = index - np - ns;
        RectLight l = gAreaLights[slot];
        ok = l.radius > 0 && l.sample(pos, 0.0f, ls); casts = l.castsShadow(); reach = l.radius;
    }
    else
    {
        type = 3u; slot = index - total;
        DirectionalLight l = gDirectionalLights[slot];
        ok = l.radius > 0 && l.sample(pos, 0.0f, ls); casts = l.castsShadow(); reach = 0;
    }
    if (!ok || rcLightExcluded(type, slot)) return float3(0);
    float3 li = select(isfinite(ls.Li), max(ls.Li, 0.0f), float3(0));
    if ((gPerFrame.allLightsCastShadows != 0u || casts) && gRc.geometry.z != 0u)
    {
        // A point sensor: face the light so the ray leaves straight towards it.
        RcSurface s;
        s.position = pos;
        s.normal = ls.dir;
        s.valid = true;
        if (rcTriangleVisibility(s, ls, reach) == 0) return float3(0);
    }
    return li;
}

void rcProbeBody(uint probe, uint lane)
{
    // Uniform across the group, so no lane skips a barrier.
    if (probe >= gPushConstants.probeCount || probe >= kMaxLightProbes) return;
    gRcExcludeCount = min(gPushConstants.excludeCount, kMaxLightProbeExcludes);
    for (uint k = 0u; k < kMaxLightProbeExcludes; ++k) gRcExcludeIds[k] = gPushConstants.excludeIds[k];
    float3 pos = gProbeRequests[probe].posW;

    // Direct: lanes split the world's lights.
    float3 sum = float3(0);
    uint lights = gPerFrame.pointLightCount + gPerFrame.spotLightCount +
                  gPerFrame.areaLightCount + gPerFrame.directionalLightCount;
    for (uint i = lane; i < lights; i += kLightProbeSampleCount)
        sum += rcProbeLight(i, pos);

    // Indirect: one fixed direction per lane, shaded like a cascade hit. Needs
    // this frame's RC light grid (indirect enabled).
    if (gRc.indirectEnabled != 0u && gRc.geometry.z != 0u)
    {
        float3 dir = rcProbeDirection(lane);
        float distance = 1.0e4f;
        RcHit hit;
        if (rcTraceGeometry(pos, dir, distance, false, hit))
        {
            RcSurface bounce;
            float3 radiance = rcShadeHit(hit, dir, 0.5f, bounce);
            if (all(isfinite(radiance)))
                sum += radiance * (12.566370614359172f / float(kLightProbeSampleCount));
        }
    }
    rcProbeSamples[lane] = select(isfinite(sum), max(sum, 0.0f), float3(0));
    GroupMemoryBarrierWithGroupSync();
    for (uint stride = kLightProbeSampleCount / 2u; stride > 0u; stride >>= 1u)
    {
        if (lane < stride) rcProbeSamples[lane] += rcProbeSamples[lane + stride];
        GroupMemoryBarrierWithGroupSync();
    }
    if (lane == 0u)
    {
        LightProbeResult r;
        r.irradiance = rcProbeSamples[0];
        r.padding = 0.0f;
        gProbeResults[probe] = r;
    }
}
