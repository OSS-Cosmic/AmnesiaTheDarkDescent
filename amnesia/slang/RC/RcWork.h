#pragma once
#define RC_WRITE 1
#include "RcCache.h"

// One fixed-point accumulation record and one packed history/merge record
// per direction. The latter holds interval RGBA, merged RGB and quality.
// Writers see the buffer as flat words: Metal cannot take the address of a
// uint4 component for an atomic. Record `at` is words 4*at .. 4*at+3; the
// read-only view in RcSample.slang still reads it as uint4.
[vk::binding(43,2)] RWStructuredBuffer<uint> gRcDirections;
uint4 rcDirLoad(uint at)
{
    uint w = 4u*at;
    return uint4(gRcDirections[w],gRcDirections[w+1u],gRcDirections[w+2u],gRcDirections[w+3u]);
}
void rcDirStore(uint at,uint4 v)
{
    uint w = 4u*at;
    gRcDirections[w] = v.x;
    gRcDirections[w+1u] = v.y;
    gRcDirections[w+2u] = v.z;
    gRcDirections[w+3u] = v.w;
}
[vk::binding(44,2)] RWStructuredBuffer<uint> gRcLights;
[vk::binding(45,2)] RWStructuredBuffer<uint> gRcDispatch;
// Rays handed out per base slot this frame (rcPixelRays); index k of a probe's
// R2 sequence, so rays from different pixels stay stratified.
[vk::binding(46,2)] RWStructuredBuffer<uint> gRcRayCount;
uint rcDirOffset(uint slot,uint c)
{
    return rcDirectionStart(c,gRc.baseSlots)+(slot-rcSlotStart(c,gRc.baseSlots))*rcSide(c)*rcSide(c);
}
uint rcLightOffset(uint3 p) { return (p.x+16u*(p.y+16u*p.z))*(kRcLightCapacity+1u); }
int3 rcLightCell(float3 pos) { return int3(floor(pos/2.0f))-int3(floor(gPerFrame.posW/2.0f))+8; }
uint rcRequestGrid() { return rcRequestCount(gRc.screenWidth,gRc.screenHeight,gRc.pixelStride); }
bool rcPrimary(uint request) { return rcRequestIndex(request) < rcRequestGrid(); }
// Pixel a registration index visits this frame (jittered inside its cell).
uint2 rcRequestPixel(uint index)
{
    uint stride = gRc.pixelStride;
    uint width = rcProbeCount(gRc.screenWidth,stride);
    uint2 px = uint2(index%width,index/width)*stride + rcStrideJitter(gRc.tick,stride);
    return min(px,uint2(gRc.screenWidth,gRc.screenHeight)-1u);
}
RcSurface rcSource(uint request)
{
    uint index = rcRequestIndex(request);
    uint count = rcRequestGrid();
    if (index < count)
        return rcLoadSurface(rcRequestPixel(index),gPerFrame.invViewRotationMat);
    uint p = rcSecondary(index-count,(gRc.tick^1u)&1u);
    RcSurface s;
    s.position = asfloat(uint3(gRcCache[p],gRcCache[p+1],gRcCache[p+2]));
    uint n = gRcCache[p+3];
    s.normal = normalize(rcDecode(float2(n&65535u,n>>16)/65535.0f));
    s.valid = n != 0u;
    return s;
}

// Split one full-length ray into transparent intervals and a single hit.
// Count in the low half and clear samples in the high half of the fourth
// word. Reserve a sample before adding RGB to bound integer accumulation.
void rcDeposit(uint at,bool clear,float3 energy)
{
    uint count;
    InterlockedAdd(gRcDirections[4u*at+3u],0u,count);
    for (;;)
    {
        if ((count & 65535u) == 65535u) return;
        uint prior;
        InterlockedCompareExchange(gRcDirections[4u*at+3u],count,count+(clear ? 65537u : 1u),prior);
        if (prior == count) break;
        count = prior;
    }
    if (!clear)
    {
        uint3 q = uint3(round(energy*2048.0f));
        InterlockedAdd(gRcDirections[4u*at],q.x);
        InterlockedAdd(gRcDirections[4u*at+1u],q.y);
        InterlockedAdd(gRcDirections[4u*at+2u],q.z);
    }
}
