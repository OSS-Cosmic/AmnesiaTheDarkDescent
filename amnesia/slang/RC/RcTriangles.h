#pragma once
import Standard.StandardRaster;
import MaterialRaster;

// Both tracers use the raster UV transform and dissolve test.
bool rcHole(UniformObject obj, StandardRasterVertex a, StandardRasterVertex b,
            StandardRasterVertex c, float2 bary)
{
    VertexData v = {};
    float2 uv = a.uv + bary.x * (b.uv - a.uv) + bary.y * (c.uv - a.uv);
    v.texC = mul(obj.uvMat, float4(uv, 0, 1)).xy;
    return materialAlphaTest(v, obj.materialID, obj.dissolveAmount);
}

struct RcHit { uint slot; uint primitive; float2 bary; };

#ifdef RC_HARDWARE
bool rcTraceGeometry(float3 origin, float3 dir, inout float end, bool shadow, out RcHit hit)
{
    hit = {};
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = dir;
    ray.TMin = 0.0001f;
    ray.TMax = end;
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q;
    // Shadow rays cull front faces like Material.slang traceShadowRay: the
    // receiver's own surface can't occlude it, and the TLAS adds a cull-free
    // twin for two-sided casters.
    q.TraceRayInline(gRtAccel, shadow ? (RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH |
                                         RAY_FLAG_CULL_FRONT_FACING_TRIANGLES) : 0u,
                     shadow ? kRayMaskShadow : kRayMaskOpaque, ray);
    while (q.Proceed())
    {
        if (q.CandidateType() != CANDIDATE_NON_OPAQUE_TRIANGLE) continue;
        UniformObject obj = BINDLESS_SCENE_OBJECTS(q.CandidateInstanceID());
        uint i = q.CandidatePrimitiveIndex() * 3u;
        if (!rcHole(obj, fetchStandardRasterVertex(obj,i), fetchStandardRasterVertex(obj,i+1),
                    fetchStandardRasterVertex(obj,i+2), q.CandidateTriangleBarycentrics()))
            q.CommitNonOpaqueTriangleHit();
    }
    if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT) return false;
    hit.slot = q.CommittedInstanceID();
    hit.primitive = q.CommittedPrimitiveIndex();
    hit.bary = q.CommittedTriangleBarycentrics();
    end = q.CommittedRayT();
    return true;
}
#else
struct RcNode {
    float3 lo;
    uint slotPlusOne;
    float3 hi;
    uint primitiveOrSkip;
};
[vk::binding(40, 2)] StructuredBuffer<RcNode> gRcStatic;
[vk::binding(41, 2)] StructuredBuffer<RcNode> gRcMoving;

bool rcIntersect(RcNode node, float3 origin, float3 dir, bool shadow, inout float end, inout RcHit hit)
{
    UniformObject obj = BINDLESS_SCENE_OBJECTS(rcNodeSlot(node.slotPlusOne));
    uint i = node.primitiveOrSkip * 3u;
    StandardRasterVertex a = fetchStandardRasterVertex(obj,i);
    StandardRasterVertex b = fetchStandardRasterVertex(obj,i+1);
    StandardRasterVertex c = fetchStandardRasterVertex(obj,i+2);
    float3 e1 = mul((float3x3)obj.modelMat,b.position-a.position);
    float3 e2 = mul((float3x3)obj.modelMat,c.position-a.position);
    float3 p = cross(dir,e2);
    float det = dot(e1,p);
    if (abs(det) < 1e-10f) return false;
    // Match the hardware cull: instances carry TRIANGLE_FLIP_FACING, so a
    // triangle is front-facing when counter-clockwise from the ray origin in
    // object space (det > 0 here); a mirrored model matrix flips world winding.
    if (shadow && (node.slotPlusOne & kRcNodeTwoSided) == 0u &&
        det * determinant((float3x3)obj.modelMat) > 0.0f)
        return false;
    float3 delta = origin - mul(obj.modelMat,float4(a.position,1)).xyz;
    float3 q = cross(delta,e1);
    float2 bary = float2(dot(delta,p),dot(q,dir))/det;
    float t = dot(e2,q)/det;
    if (t <= 0.0001f || t >= end || any(bary < 0) || bary.x+bary.y > 1) return false;
    if (rcHole(obj,a,b,c,bary)) return false;
    hit.slot = rcNodeSlot(node.slotPlusOne);
    hit.primitive = node.primitiveOrSkip;
    hit.bary = bary;
    end = t;
    return true;
}

bool rcTraceGeometry(float3 origin, float3 dir, inout float end, bool shadow, out RcHit hit)
{
    hit = {};
    bool found = false;
    uint mask = shadow ? kRcNodeShadow : kRcNodeBounce;
    float3 inv = select(dir < 0, float3(-1), float3(1)) / max(abs(dir),1e-15f);
    [unroll]
    for (uint tree = 0; tree < 2; ++tree)
    {
        uint i = 0;
        while (i < gRc.geometry[tree])
        {
            RcNode node;
            if (tree == 0u) node = gRcStatic[i];
            else node = gRcMoving[i];
            float3 a = (node.lo-origin)*inv;
            float3 b = (node.hi-origin)*inv;
            float3 lo = min(a,b), hi = max(a,b);
            bool overlap = max(max(lo.x,lo.y),max(lo.z,0.0f)) <= min(min(hi.x,hi.y),min(hi.z,end));
            if (!overlap && node.slotPlusOne == 0u) i = node.primitiveOrSkip;
            else
            {
                if (overlap && (node.slotPlusOne & mask) != 0u)
                {
                    if (rcIntersect(node,origin,dir,shadow,end,hit))
                    {
                        if (shadow) return true;
                        found = true;
                    }
                }
                ++i;
            }
        }
    }
    return found;
}
#endif

// Shadow ray from the surface to the emitter. With `radius` > 0 it aims at a
// point of the emitter's disk (facing the receiver) chosen by `u`, so the
// filtered result is a penumbra; radius 0 aims at the centre.
float rcTriangleVisibility(RcSurface s, LightSample ls, float reach, float radius = 0.0f,
                           float2 u = float2(0.5f))
{
    float3 dir = ls.dir;
    float distance = ls.distance;
    if (radius > 0.0f && radius < distance && isfinite(distance))
    {
        float3 axis = abs(dir.z) < 0.999f ? float3(0,0,1) : float3(0,1,0);
        float3 t = normalize(cross(axis, dir));
        float3 b = cross(dir, t);
        float2 d = rcDiskSample(u.x, u.y) * radius;
        float3 toPoint = dir * distance + t * d.x + b * d.y;
        distance = length(toPoint);
        dir = toPoint / distance;
    }
    // G-buffer positions lose precision with distance; culling front faces
    // handles the receiver itself, this keeps neighbours from catching it.
    float viewDepth = abs(mul(gPerFrame.viewMat, float4(s.position, 1)).z);
    float bias = max(max(0.0005f, viewDepth * 2e-4f),
                     max(abs(s.position.x),max(abs(s.position.y),abs(s.position.z))) * 1e-6f);
    float3 segment = rcBiasedSegment(dir, distance, s.normal, bias);
    float len = length(segment);
    float end = len - rcPointShadowNear(reach);
    if (end <= bias || dot(segment,dir) <= 0) return 1;
    RcHit hit;
    return rcTraceGeometry(s.position + bias*s.normal, segment / len, end, true, hit) ? 0.0f : 1.0f;
}
