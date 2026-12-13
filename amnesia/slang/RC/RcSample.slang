#include "RcCache.h"

// One LOD's interpolation, normalized, falling back towards the coarser
// levels while its confidence (a) is thin: fresh or stale probes must not
// read black. Returns rgb and the confidence actually found (a).
float4 rcLevel(float3 pos, float3 normal, uint lod)
{
    float3 sum = float3(0);
    float weight = 0;
    float need = 1;
    for (uint k = 0; k < 3u && need > 0.0f; ++k)
    {
        float4 l = rcInterpolate(pos,normal,min(lod+k,kRcMaxLod));
        if (l.a > 1e-4f)
        {
            float trust = saturate(l.a / kRcMinConfidence) * need;
            sum += trust * (l.rgb / l.a);
            weight += trust;
            need -= trust;
        }
        if (lod + k >= kRcMaxLod) break;
    }
    return weight > 0 ? float4(sum / weight, weight) : float4(0);
}

public float3 rcIndirect(float3 pos, float3 normal)
{
    if (gRc.indirectEnabled == 0u) return float3(0);
    float2 band = rcLodBlend(rcLod(pos));
    uint lod = uint(band.x);
    float4 light = rcLevel(pos,normal,lod);
    if (band.y > 0)
    {
        // Blend normalized values: a level with fewer samples must not pull
        // the result towards black.
        float4 next = rcLevel(pos,normal,lod+1u);
        float t = next.a > 0 ? (light.a > 0 ? band.y : 1.0f) : 0.0f;
        return lerp(light.rgb,next.rgb,t);
    }
    return light.rgb;
}

// Debug view 11: white = the base level's own probes are confident; red =
// rescued by coarser fallback levels; black = no probe data at all.
public float3 rcConfidenceView(float3 pos, float3 normal)
{
    if (gRc.indirectEnabled == 0u) return float3(0);
    uint lod = uint(rcLodBlend(rcLod(pos)).x);
    float own = saturate(rcInterpolate(pos,normal,lod).a / kRcMinConfidence);
    float found = rcLevel(pos,normal,lod).a;
    return float3(found, own, own);
}

// Merged and per-interval directional radiance, read-only (RcWork.h writes it).
[vk::binding(43,2)] StructuredBuffer<uint4> gRcDirections;

uint rcSampleDirOffset(uint slot,uint c)
{
    return rcDirectionStart(c,gRc.baseSlots)+(slot-rcSlotStart(c,gRc.baseSlots))*rcSide(c)*rcSide(c);
}

// Cascade c around pos along dir: trilinear over its probes, bilinear over its
// octahedral direction cells, weighted by sample quality. `merged` returns
// the merged radiance (rgb, a = 1); otherwise the raw interval (rgb radiance
// inside it, a = transmittance). `weight` is 0 when nothing was cached.
float4 rcSampleCascade(float3 pos, uint lod, uint c, float3 dir, bool merged, out float weight)
{
    float spacing = rcSpacing(lod) * float(1u << c);
    float3 grid = pos / spacing - 0.5f;
    int3 base = int3(floor(grid));
    float3 f = grid - float3(base);
    uint side = rcSide(c);
    float2 g = clamp(rcOct(dir) * float(side) - 0.5f, 0.0f, float(side - 1u));
    uint2 d0 = min(uint2(g), side - 2u);
    float2 df = g - float2(d0);
    float4 sum = float4(0);
    weight = 0;
    for (uint i = 0; i < 8; ++i)
    {
        int3 corner = int3(i & 1u, (i >> 1u) & 1u, i >> 2u);
        uint slot = rcFind(rcKey(base + corner, lod), c);
        if (slot == rcMissing) continue;
        float3 tw = lerp(1 - f, f, float3(corner));
        uint first = rcSampleDirOffset(slot, c);
        for (uint k = 0; k < 4; ++k)
        {
            uint2 dk = uint2(k & 1u, k >> 1u);
            uint2 dc = d0 + dk;
            float2 bw = lerp(1 - df, df, float2(dk));
            uint4 record = gRcDirections[2u * (first + dc.y * side + dc.x) + 1u];
            float4 m = rcUnpack(record.zw);
            float w = tw.x * tw.y * tw.z * bw.x * bw.y * rcQualityWeight(m.a);
            if (!(w > 0)) continue;
            sum += w * (merged ? float4(m.rgb, 1) : rcUnpack(record.xy));
            weight += w;
        }
    }
    return weight > 0 ? sum / weight : float4(0);
}

// Indirect radiance arriving along the reflection vector R, for a GGX lobe of
// `alpha`. As chandra's specular: the merged radiance of the cascade whose
// angular cells match the lobe, behind the raw intervals of the nearer
// cascades. Where that cascade holds nothing, the cosine-convolved irradiance
// around R stands in. Multiply by rcEnvBrdf for the reflected radiance.
float3 rcSpecularAt(float3 pos, float3 R, float alpha, uint lod)
{
    uint k = rcSpecularCascade(alpha, gRc.cascadeCount);
    float weight;
    float3 light = rcSampleCascade(pos, lod, k, R, true, weight).rgb;
    if (!(weight > 0))
    {
        float4 irr = rcInterpolate(pos, R, lod);
        light = irr.rgb / max(irr.a, 0.005f);
    }
    for (uint c = k; c-- > 0;)
    {
        float4 interval = rcSampleCascade(pos, lod, c, R, false, weight);
        if (weight > 0) light = interval.rgb + saturate(interval.a) * light;
    }
    return select(isfinite(light), max(light, 0.0f), float3(0));
}

public float3 rcSpecular(float3 pos, float3 R, float alpha)
{
    if (gRc.indirectEnabled == 0u) return float3(0);
    float2 band = rcLodBlend(rcLod(pos));
    float3 light = rcSpecularAt(pos, R, alpha, uint(band.x));
    if (band.y > 0) light = lerp(light, rcSpecularAt(pos, R, alpha, uint(band.x) + 1u), band.y);
    // Specular occlusion: coarse cascades span walls and can reflect light
    // seen from behind the geometry. The finest probes, fed from this
    // surface's own pixels, bound what may arrive around R.
    float3 bound = rcIndirect(pos, R) * kRcSpecularLeak;
    return min(light, bound);
}
