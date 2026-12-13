#pragma once
// Shared bindings and helpers for the Standard renderer's radiance cascades.
// Layout and math: RC/RcTypes.h.
//
import PerFrame.resource;
__exported import RC.RcTypes;

[vk::binding(48, 2)] public ConstantBuffer<RcConstants> gRc;
// G-buffer of the frame being lit: world position (w <= 0: no surface) and the
// geometric view-space normal, the same targets the opaque resolve reads.
[vk::binding(49, 2)] public Texture2D<float4> gRcPosition;
[vk::binding(50, 2)] public Texture2D<float4> gRcNormal;

public float3 rcSafeNormalize(float3 v, float3 fallback)
{
    float l = dot(v, v);
    return isfinite(l) && l > 1.0e-12f ? v * rsqrt(l) : fallback;
}

// A surface sample of the G-buffer: world position and world normal.
public struct RcSurface
{
    public float3 position;
    public float3 normal;
    public bool valid;
};

public RcSurface rcLoadSurface(uint2 pixel, float4x4 invViewRotation)
{
    RcSurface s;
    float4 p = gRcPosition.Load(int3(pixel, 0));
    float3 nv = gRcNormal.Load(int3(pixel, 0)).xyz;
    s.position = p.xyz;
    s.normal = rcSafeNormalize(mul((float3x3)invViewRotation, nv), float3(0.0f, 1.0f, 0.0f));
    s.valid = p.w > 0.0f && all(isfinite(p.xyz));
    return s;
}
