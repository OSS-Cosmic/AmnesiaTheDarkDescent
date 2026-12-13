#include "BindlessAccess.h"
// Direct-lighting pass — stage 2 of 3 (ReSTIR DI spatial reuse + resolve).
//
// Per pixel: reconstruct the surface, take the temporally-merged reservoir from
// DirectLightingPass, and merge a few same-surface neighbours' reservoirs
// (geometry-rejected on the depth/normal key, so light can't leak across
// surfaces). Then RESOLVE: one soft (blue-noise disk) shadow ray for the chosen
// light, weighted by the reservoir's UCW -> demodulated irradiance for
// RELAX, which filters direct lighting independently of GI.
//
// The merged reservoir is also written out as the next frame's temporal history.
// One shadow ray per pixel per frame; the reuse drives the effective candidate
// count into the hundreds.

#include "../HostDefinitions.h"
#include "../Constants.h"
#include "../../../HPL2/extern/NRD/Shaders/NRD.hlsli"

import SceneTypes;
import Scene;
import RayCone;
import bindless;                       // gPackedHitInfo, gRtAccel, lights, grid
import HitInfo;
import PerFrame.resource;
import Shading;                        // prepareDiffuseShading / directTargetPdf / resolveDirectReservoir
import Random;
import Reservoir;

// Pass-private (set 2). Slot 0 is a gap; the remaining bindings keep their
// numbers so the host-side layout stays stable. Slots 5-7 (velocity and the
// two history textures) were dropped with the temporal accumulation.
[vk::binding(1, 2)] Texture2D<float4>   gReservoirIn;          // temporally-merged reservoir
[vk::binding(2, 2)] Texture2D<float4>   gDirectKey;            // current surface key (viewZ, normal.xyz)
[vk::binding(3, 2)] RWTexture2D<float4> gReservoirOut;         // output: final reservoir (next frame's history)
[vk::binding(4, 2)] RWTexture2D<float4> gDirectLighting;       // output: resolved demodulated irradiance (rgb; .a unused)
[vk::binding(5, 2)] RWTexture2D<float4> gDirectSpecular;       // output: resolved direct specular radiance (rgb; .a = light distance)

[shader("compute")]
[numthreads(16, 16, 1)]
void csMain(uint3 tid : SV_DispatchThreadID)
{
    uint outW, outH;
    gDirectLighting.GetDimensions(outW, outH);
    // Camera-jitter audit (a): this dispatch covers the full render extent,
    // matching the V-buffer, direct key, reservoirs, and lighting output. `p`
    // is the primary raster sample in that common grid; no camera ray is
    // reconstructed and no jittered UV conversion is required.
    int2 p = int2(tid.xy);
    if (p.x >= int(outW) || p.y >= int(outH))
        return;

    // The surface is recovered from the full-resolution V-buffer hit (only its
    // barycentrics are POM-perturbed), not from a pixel-to-ray reconstruction;
    // it already follows the raster sample and needs no extra jitter term.
    HitInfo hitInfo = HitInfo(gPackedHitInfo[uint2(p)]);
    if (!hitInfo.isValid())
    {
        gReservoirOut[p]  = float4(0.f, 0.f, 0.f, 0.f);
        gDirectLighting[p] = float4(0.f, 0.f, 0.f, 0.f);
        gDirectSpecular[p] = float4(0.f, 0.f, 0.f, 0.f);
        return;
    }

    TriangleHit th  = hitInfo.getTriangleHit();
    uint materialID = BINDLESS_SCENE_OBJECTS(th.instanceID).materialID;
    float triLod;
    VertexData v    = getVertexDataAndLodConstant(th, triLod);
    // Use the geometric interpolated normal: cone-to-surface projection must
    // not be changed by a normal map applied later during shading.
    float3 toHit  = v.posW - gPerFrame.posW;
    float  hitT   = length(toHit);
    RayCone cone  = rayConePropagate(rayConePrimary(), hitT);
    float texLodBase = rayConeTexLodBase(cone, triLod, v.normalW,
                                         toHit / max(hitT, 1e-6f));
    float surfaceFootprintW = rayConeSurfaceFootprint(cone, v.normalW,
                                                      toHit / max(hitT, 1e-6f));
    UniformObject obj = BINDLESS_SCENE_OBJECTS(th.instanceID);
    DiffuseShading sd = prepareDiffuseShading(v, materialID, obj.illuminationAmount,
                                              texLodBase, surfaceFootprintW,
                                              /*decodeRoughness*/ false, /*applyNormalMap*/ true);

    float4 ckey = gDirectKey.Load(int3(p, 0));
    // Category (b): this guide is the current V-buffer key, including viewZ
    // from the unjittered view transform; spatial reuse must not add projection
    // jitter to it.
    float  curZ = ckey.x;
    float3 curN = normalize(ckey.yzw);

    // Decorrelate this pass's RNG stream from the temporal pass (different pixel
    // hash) so the neighbour picks and the resolve disk sample aren't aliased.
    RNG rng;
    rng.init(uint2(p) + uint2(13u, 37u), gPerFrame.totalFrames);

    // Start the combination from the center (temporal) reservoir.
    Reservoir R; R.init();
    Reservoir c = unpackReservoir(gReservoirIn.Load(int3(p, 0)));
    mergeDirectReservoir(R, c, directTargetPdf(sd, c.y), rng);

    // Merge a few same-surface neighbours.
    for (int i = 0; i < kSpatialSamples; ++i)
    {
        float2 o = (rng.next_float2() * 2.0f - 1.0f) * kSpatialRadius;
        // Category (a): neighbours remain integer samples of the same
        // full-resolution raster-derived grid. No coarser-grid offset or UV
        // jitter belongs in this same-grid spatial reuse operation.
        int2   q = p + int2(int(round(o.x)), int(round(o.y)));
        if (q.x < 0 || q.y < 0 || q.x >= int(outW) || q.y >= int(outH)) continue;
        if (q.x == p.x && q.y == p.y) continue;

        float4 nkey = gDirectKey.Load(int3(q, 0));
        float3 nN   = nkey.yzw;
        if (dot(nN, nN) <= 1.0e-8f) continue;                       // invalid neighbour
        if (abs(curZ - nkey.x) > kReprojZRelTol * max(curZ, 1.0e-3f)) continue;
        if (dot(curN, normalize(nN)) < kReprojNormalCos) continue;  // geometry reject

        Reservoir nb = unpackReservoir(gReservoirIn.Load(int3(q, 0)));
        mergeDirectReservoir(R, nb, directTargetPdf(sd, nb.y), rng);
    }

    R.finalizeCombine();
    gReservoirOut[p] = packReservoir(R);   // next frame's temporal history

    // Resolve the chosen light with one soft (blue-noise disk) shadow ray.
    DirectShade resolved = resolveDirectReservoirShade(sd, R, rng);
    float3 curResolved = resolved.diffuse;

    // RELAX accumulates and spatially filters this signal downstream. Its diffuse
    // prepass is disabled, so diffuse hit distance (.a) is unused.
    // Sanitize before storing FP16, as for the other NRD radiance inputs.
    gDirectLighting[p] = RELAX_FrontEnd_PackRadianceAndHitDist(curResolved, 1.0f, true);
    // Direct specular (Standard's per-light GGX highlight). RELAX's specular
    // reprojection uses hit distance for the virtual (reflected) motion, so
    // store the chosen light's distance; no light leaves it at 0.
    float lightDistance = 0.0f;
    if (!R.isEmpty())
    {
        LightSample ls;
        if (getLight(R.y).sample(sd.posW, sd.surfaceFootprintW, ls))
            lightDistance = ls.distance;
    }
    gDirectSpecular[p] = RELAX_FrontEnd_PackRadianceAndHitDist(resolved.specular,
                                                              min(lightDistance, 1.0e4f), true);
}
