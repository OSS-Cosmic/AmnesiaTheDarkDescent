#include "../BindlessAccess.h"
import SceneTypes;
import bindless;
import ILight;
#include "RcWork.h"

[shader("compute")]
[numthreads(128,1,1)]
void rcAge(uint3 id : SV_DispatchThreadID)
{
    uint slot = id.x;
    if (slot >= gRc.slots) return;
    if (slot == 0)
    {
        gRcDispatch[0] = 0;
        gRcDispatch[1] = gRcDispatch[2] = 1;
        for (uint i=0; i<4; ++i) gRcCache[rcStats()+i] = 0;
    }
    uint p = slot*8;
    bool reset = gRc.geometry.w == 0;
    if (reset)
    {
        gRcCache[p] = 0u;
        gRcCache[p+3] = 0u;
        uint c = 0;
        while (slot >= rcSlotStart(c+1u,gRc.baseSlots)) ++c;
        uint first = rcDirOffset(slot,c);
        for (uint j=0; j<rcSide(c)*rcSide(c); ++j)
            gRcDirections[2*(first+j)] = uint4(0);
    }
    else if (gRc.tick-gRcCache[p+3] >= rcLifetime(gRc.pixelStride) && gRcCache[p] != 0u)
        gRcCache[p] = 2u; // deleted, continue searching through this slot
    gRcCache[p+7] = gRcCache[p];
    gRcCache[p+4] = rcMissing;
    gRcCache[p+5] = 0;
    if (slot < gRc.baseSlots) gRcCache[rcSecondary(slot,gRc.tick&1u)+3] = 0;
}

// Only the claimant writes the full key. Registration reads the immutable
// previous table to avoid duplicates behind expired entries. Full keys are
// checked again after the registration barrier before tracing or depositing.
void rcRegister(int3 cell,uint lod,uint c,uint request)
{
    if (any(cell < -262144) || any(cell > 262143)) return;
    uint2 key = rcKey(cell,lod);
    uint tag = rcTag(key);
    uint p = rcMissing;
    for (uint i=0; i<rcAttempts; ++i)
    {
        uint slot = rcAddress(tag,c,i);
        uint old = gRcCache[slot*8+7];
        if (old == 0u) break;
        if (old == tag && rcMatches(slot,key)) { p = slot*8; break; }
    }
    if (p == rcMissing)
    {
        for (uint i=0; i<rcAttempts; ++i)
        {
            uint at = rcAddress(tag,c,i)*8;
            uint empty = gRcCache[at+7];
            if (empty != 0u && empty != 2u) continue;
            uint old;
            InterlockedCompareExchange(gRcCache[at],empty,tag,old);
            if (old == empty)
            {
                gRcCache[at+1] = key.x;
                gRcCache[at+2] = key.y;
                gRcCache[at+6] = 0u;
            }
            if (old == empty || old == tag) { p = at; break; }
        }
    }
    if (p == rcMissing) { InterlockedAdd(gRcCache[rcStats()+1],1u); return; }
    InterlockedMin(gRcCache[p+4],request);
    InterlockedAdd(gRcCache[p+5],1u);
}

[shader("compute")]
[numthreads(128,1,1)]
void rcRegisterProbes(uint3 id : SV_DispatchThreadID)
{
    id.x += id.y * kRcRequestGroupsX * 128u;
    uint count = rcRequestGrid();
    bool primary = id.x < count;
    if (!primary && (gRc.secondary == 0 || gRc.geometry.w == 0 || id.x-count >= gRc.baseSlots)) return;
    // Smallest word wins the representative: a fresh hash every frame, with
    // the top bit set for secondary records so a visible pixel always wins.
    uint pick = rcHash(id.x ^ (gRc.tick*0x9e3779b9u));
    pick = primary ? (pick & 0x7fffffffu) : (pick | 0x80000000u);
    uint request = rcPackRequest(id.x, pick);
    RcSurface s = rcSource(request);
    if (!s.valid) return;
    float level = rcLod(s.position);
    // Secondary hits use a coarser grid and draw their own smaller ray budget.
    if (!primary)
    {
        uint lod = min(7u,uint(level)+2u);
        int3 cell = int3(floor(s.position/rcSpacing(lod)));
        for (uint c=0; c<gRc.cascadeCount; ++c) rcRegister(cell >> c,lod,c,request);
        return;
    }
    // A pixel feeds its own LOD, and inside the transition band the next one
    // as well, so the probes the sampler blends towards exist.
    float2 band = rcLodBlend(level);
    uint levels = band.y > 0.0f ? 2u : 1u;
    for (uint k=0; k<levels; ++k)
    {
        uint lod = uint(band.x)+k;
        int3 cell = int3(floor(s.position/rcSpacing(lod)));
        for (uint c=0; c<gRc.cascadeCount; ++c) rcRegister(cell >> c,lod,c,request);
    }
}

[shader("compute")]
[numthreads(128,1,1)]
void rcCompact(uint3 id : SV_DispatchThreadID)
{
    uint slot = id.x;
    if (slot >= gRc.slots || gRcCache[slot*8+5] == 0) return;
    gRcCache[slot*8+3] = gRc.tick;
    if (slot >= gRc.baseSlots) return;
    gRcRayCount[slot] = 0u;
    uint index;
    InterlockedAdd(gRcCache[rcStats()],1u,index);
    gRcCache[rcActive(index)] = slot;
    InterlockedAdd(gRcDispatch[0],1u);
}

// Conservative two-metre light cells. Overflow or a hit beyond this grid
// takes the complete world list, so culling cannot remove a contribution.
[shader("compute")]
[numthreads(64,1,1)]
void rcLightGrid(uint3 id : SV_DispatchThreadID)
{
    uint3 cell = uint3(id.x&15u,(id.x>>4)&15u,id.x>>8);
    float3 center = (floor(gPerFrame.posW/2.0f)+float3(cell)-7.5f)*2;
    uint offset = rcLightOffset(cell), n = 0;
    uint np = gPerFrame.pointLightCount, ns = gPerFrame.spotLightCount;
    for (uint i=0; i<np+ns+gPerFrame.areaLightCount; ++i)
    {
        float3 pos;
        float radius;
        if (i < np) { PointLight l = gPointLights[i]; pos = l.position; radius = l.radius; }
        else if (i < np+ns) { SpotLight l = gSpotLights[i-np]; pos = l.position; radius = l.radius; }
        else { RectLight l = gAreaLights[i-np-ns]; pos = l.position; radius = l.radius; }
        float3 d = max(abs(pos-center)-1,0.0f);
        if (radius <= 0 || dot(d,d) > radius*radius) continue;
        if (n < kRcLightCapacity) gRcLights[offset+1+n] = i;
        ++n;
    }
    if (n > kRcLightCapacity) InterlockedAdd(gRcCache[rcStats()+2],1u);
    gRcLights[offset] = n;
}
