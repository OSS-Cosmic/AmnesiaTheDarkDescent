#pragma once
import RC.RcCommon;
import PerFrame.resource;

#ifdef RC_WRITE
[vk::binding(42,2)] RWStructuredBuffer<uint> gRcCache;
#else
[vk::binding(42,2)] StructuredBuffer<uint> gRcCache;
#endif

// A slot stores claim, key.xy, last use, representative, demand, quality,
// and the preceding frame's occupancy. The last four words of the cache
// count active probes, failed inserts, light list overflow and traced rays.
uint rcIrr(uint slot) { return 8u*gRc.slots + slot*32u; }
uint rcSecondary(uint slot,uint parity) { return rcIrr(gRc.baseSlots) + (parity*gRc.baseSlots+slot)*4u; }
uint rcActive(uint i) { return rcSecondary(0,2) + i; }
uint rcStats() { return rcActive(gRc.baseSlots); }

uint rcHash(uint x)
{
    x ^= x >> 16; x *= 0x7feb352du;
    x ^= x >> 15; x *= 0x846ca68bu;
    return x ^ (x >> 16);
}

uint2 rcKey(int3 cell,uint lod)
{
    return uint2(rcKeyLow(uint(cell.x),uint(cell.y)), rcKeyHigh(uint(cell.y),uint(cell.z),lod));
}
int3 rcCell(uint2 key)
{
    uint3 bits = uint3(key.x,(key.x >> 19) | (key.y << 13),key.y >> 6);
    return int3(bits << 13) >> 13;
}
uint rcTag(uint2 key) { return rcHash(key.x ^ rcHash(key.y)) | 1u; }
uint rcAddress(uint tag,uint c,uint i)
{
    return rcSlotStart(c,gRc.baseSlots) + (((tag >> 1u)+i) & (rcSlots(c,gRc.baseSlots)-1u));
}
bool rcMatches(uint slot,uint2 key)
{
    return gRcCache[slot*8+1] == key.x && gRcCache[slot*8+2] == key.y;
}
static const uint rcMissing = 0xffffffffu;
static const uint rcAttempts = 12u;
uint rcFind(uint2 key,uint c)
{
    uint tag = rcTag(key);
    for (uint i = 0; i < rcAttempts; ++i)
    {
        uint slot = rcAddress(tag,c,i);
        uint claim = gRcCache[slot*8];
        if (claim == tag && rcMatches(slot,key)) return slot;
        // Tombstones preserve the search chain until the next full reset.
        if (claim == 0u) break;
    }
    return rcMissing;
}

float rcLod(float3 pos)
{
    float3 d = abs(pos-gPerFrame.posW);
    return clamp(log2(max(max(d.x,d.y),max(d.z,4.0f))/4.0f),0.0f,7.0f);
}
float rcSpacing(uint lod) { return 2.0f*gRc.baseInterval*float(1u<<lod); }
float2 rcOct(float3 v)
{
    float2 p = v.xy / max(dot(abs(v),float3(1)),1e-8f);
    if (v.z < 0) p = (1.0f-abs(p.yx))*select(p < 0,float2(-1),float2(1));
    return p*0.5f+0.5f;
}
float3 rcDecode(float2 uv)
{
    float2 p = 2.0f*uv-1.0f;
    float3 v = float3(p,1.0f-dot(abs(p),float2(1)));
    v.xy += select(v.xy < 0,float2(1),float2(-1))*saturate(-v.z);
    return v;
}
uint2 rcPack(float4 value)
{
    // Radiance is bounded by 16, quality by 8. Square-root encoding
    // preserves dim light without requiring native 16-bit GPU arithmetic.
    // clamp() leaves NaN undefined in SPIR-V and MSL: zero it explicitly.
    value = select(isfinite(value), value, float4(0));
    uint4 h = uint4(round(sqrt(clamp(value,0.0f,16.0f))*16383.0f));
    return h.xz | (h.yw << 16);
}
float4 rcUnpack(uint2 h)
{
    float4 v = float4(h.x & 65535u,h.x >> 16,h.y & 65535u,h.y >> 16)/16383.0f;
    return v*v;
}

float4 rcReadIrradiance(uint slot,float2 uv)
{
    float2 grid = clamp(uv*4-0.5f,0.0f,3.0f);
    uint2 base = min(uint2(grid),2u);
    float2 f = grid-float2(base);
    float4 result = float4(0);
    [unroll]
    for (uint i = 0; i < 4; ++i)
    {
        uint2 corner = uint2(i&1u,i>>1u);
        uint2 p = base+corner;
        uint at = rcIrr(slot)+2*(p.y*4+p.x);
        float2 w = lerp(1-f,f,float2(corner));
        result += w.x*w.y*rcUnpack(uint2(gRcCache[at],gRcCache[at+1]));
    }
    return result;
}

float4 rcInterpolate(float3 pos,float3 normal,uint lod)
{
    float3 grid = pos/rcSpacing(lod)-0.5f;
    float3 f = frac(grid);
    float4 result = float4(0);
    for (uint i = 0; i < 8; ++i)
    {
        int3 corner = int3(i&1u,(i>>1u)&1u,i>>2u);
        uint slot = rcFind(rcKey(int3(floor(grid))+corner,lod),0);
        if (slot == rcMissing || gRcCache[8*slot+6] == 0u) continue;
        float3 w = lerp(1-f,f,float3(corner));
        float4 irr = rcReadIrradiance(slot,rcOct(normal));
        float age = float(gRc.tick-gRcCache[8*slot+3]);
        float weight = w.x*w.y*w.z*irr.a*rcAgeWeight(age,float(rcLifetime(gRc.pixelStride)));
        result += weight*float4(irr.rgb,1);
    }
    return result;
}
