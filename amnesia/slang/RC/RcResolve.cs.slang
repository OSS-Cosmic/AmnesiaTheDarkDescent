#include "../HostDefinitions.h"
#include "../BindlessAccess.h"
#include "RcWork.h"

struct RcMergePush { uint cascade; };
[vk::push_constant] RcMergePush gPushConstants HPL_PUSH_CONSTANT_REGISTER;

// Far probes are shared by all directions in this workgroup.
groupshared uint parents[8];
groupshared float weights[8];

[shader("compute")]
[numthreads(64,1,1)]
void rcMergeProbes(uint3 group : SV_GroupID, uint lane : SV_GroupIndex)
{
    uint c = gPushConstants.cascade;
    uint slot = rcSlotStart(c,gRc.baseSlots)+group.x;
    uint p = slot*8;
    if (gRcCache[p+5] == 0u) return;
    bool fresh = gRcCache[p+7] <= 2u;
    uint side = rcSide(c);
    bool hasFar = c+1 < gRc.cascadeCount;
    if (lane < 8 && hasFar)
    {
        uint2 key = uint2(gRcCache[p+1],gRcCache[p+2]);
        float3 grid = float3(rcCell(key))*0.5f-0.25f;
        int3 corner = int3(lane&1u,(lane>>1u)&1u,lane>>2u);
        uint parent = rcFind(rcKey(int3(floor(grid))+corner,key.y>>25),c+1);
        float3 w = lerp(1-frac(grid),frac(grid),float3(corner));
        parents[lane] = parent;
        weights[lane] = w.x*w.y*w.z;
    }
    GroupMemoryBarrierWithGroupSync();
    for (uint i=lane; i<side*side; i+=64)
    {
        uint at = 2u*(rcDirOffset(slot,c)+i);
        uint4 sum = gRcDirections[at];
        gRcDirections[at] = uint4(0);
        uint4 old = uint4(0);
        if (!fresh) old = gRcDirections[at+1];
        float4 interval = rcUnpack(old.xy);
        float previous = rcMergeHistory(rcDecodeQuality(rcUnpack(old.zw).a),rcMergeCap(c));
        float count = float(sum.w & 65535u);
        if (count > 0)
        {
            float4 frameSum = float4(float3(sum.xyz)/2048.0f,float(sum.w>>16));
            float3 frameMean = frameSum.rgb/count;
            // A light switched or flickered hard: drop most of the history so
            // the cell follows within a frame instead of fading over ~30.
            if (rcMergeChanged(rcShadowLuminance(interval.r,interval.g,interval.b),
                               rcShadowLuminance(frameMean.r,frameMean.g,frameMean.b),count,previous))
                previous = rcMergeChangedHistory(previous,count);
        }
        float quality = previous+count;
        if (count > 0)
            interval = (interval*previous+float4(float3(sum.xyz)/2048.0f,float(sum.w>>16)))/quality;
        else if (quality < 0.05f)
        {
            quality = 0;
            interval = float4(0);
        }

        float4 far = float4(0);
        if (hasFar && quality > 0 && interval.w > 0)
        {
            uint nextSide = rcSide(c+1);
            uint ratio = nextSide/side;
            uint2 start = uint2(i%side,i/side)*ratio;
            for (uint j=0; j<8; ++j)
            {
                uint parent = parents[j];
                if (parent == rcMissing) continue;
                uint first = rcDirOffset(parent,c+1);
                for (uint k=0; k<ratio*ratio; ++k)
                {
                    uint2 d = start+uint2(k&1u,k>>1u);
                    uint index = first+d.y*nextSide+d.x;
                    float4 sample = rcUnpack(gRcDirections[2*index+1].zw);
                    float w = weights[j]*rcQualityWeight(sample.a);
                    far += w*float4(sample.rgb,1);
                }
            }
        }
        float3 color = rcMergeInterval(interval,float4(far.rgb/max(far.a,1e-5f),1)).rgb;
        gRcDirections[at+1] = uint4(rcPack(interval),rcPack(float4(color,rcEncodeQuality(min(quality,rcMergeCap(c))))));
    }
}
