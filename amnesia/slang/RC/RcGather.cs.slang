#include "RcWork.h"

// Cache diffuse irradiance for a 4x4 octahedral grid of surface normals.
// Reuse the merged directional samples across all sixteen convolutions.
groupshared float4 samples[16];
groupshared float4 directions[16];

[shader("compute")]
[numthreads(16,1,1)]
void rcGather(uint3 group : SV_GroupID, uint lane : SV_GroupIndex)
{
    if (group.x >= gRcCache[rcStats()]) return;
    uint slot = gRcCache[rcActive(group.x)];
    float3 v = rcDecode((float2(lane&3u,lane>>2u)+0.5f)*0.25f);
    float inv = rsqrt(dot(v,v));
    directions[lane] = float4(v*inv,inv*inv*inv);
    samples[lane] = rcUnpack(gRcDirections[2*(rcDirOffset(slot,0)+lane)+1].zw);
    GroupMemoryBarrierWithGroupSync();
    float4 result = float4(0);
    float total = 0;
    for (uint i=0; i<16; ++i)
    {
        float w = saturate(dot(directions[lane].xyz,directions[i].xyz))*directions[i].w;
        total += w;
        result += w*rcQualityWeight(samples[i].a)*float4(samples[i].rgb,1);
    }
    uint2 packed = rcPack(float4(result.rgb/max(result.a,1e-5f),result.a/total));
    uint at = rcIrr(slot)+2*lane;
    gRcCache[at] = packed.x;
    gRcCache[at+1] = packed.y;
    if (lane == 0) gRcCache[slot*8+6] = 1;
}
