#pragma once
#include "../HostDefinitions.h"
#ifdef __cplusplus
#include <cmath>
#include <cstring>
#endif
HOST_NAMESPACE_BEGIN

// The hash table is partitioned by cascade. Every slot owns a contiguous
// octahedral direction block. Cap angular growth for the outer intervals.
SHARED_CONST uint kRcMaxCascades = 6u;
SHARED_CONST uint kRcGroupSize = 8u;
// Base (cascade-0) probe slots, chosen per quality at runtime and passed as
// RcConstants::baseSlots. A power of two; at most kRcMaxBaseSlots so the
// per-probe dispatches stay under the 65535 workgroup limit.
SHARED_CONST uint kRcMinBaseSlots = 16384u;
SHARED_CONST uint kRcMaxBaseSlots = 32768u;
// Probe lifetime: rcLifetime(pixelStride), below.
SHARED_CONST uint kRcMaxRays = 16u;
SHARED_CONST uint kRcRequestGroupsX = 4096u;
SHARED_CONST uint kRcLightCapacity = 32u;
SHARED_CONST uint kRcLightCells = 4096u;
SHARED_CONST float kRcPi = 3.14159265358979f;

SLANG_PUBLIC struct RcConstants {
    SLANG_PUBLIC uint cascadeCount;
    SLANG_PUBLIC uint screenWidth;
    SLANG_PUBLIC uint screenHeight;
    SLANG_PUBLIC uint indirectEnabled;
    SLANG_PUBLIC float baseInterval;
    SLANG_PUBLIC uint tick;
    SLANG_PUBLIC float minEmitterRadius;
    SLANG_PUBLIC uint reserved0;
    SLANG_PUBLIC float screenThickness;
    SLANG_PUBLIC float historyWeight;
    SLANG_PUBLIC uint baseSlots;   // cascade-0 slots, power of two
    SLANG_PUBLIC uint shadowDebug;
    SLANG_PUBLIC uint4 geometry; // static/dynamic nodes, tracer, reuse cache
    SLANG_PUBLIC uint rays;
    SLANG_PUBLIC uint pixelStride;
    SLANG_PUBLIC uint slots;
    SLANG_PUBLIC uint secondary;
};

SLANG_PUBLIC inline uint rcSlots(uint c, uint base) {
    return base >> (c < 2u ? 2u*c : c+2u);
}
SLANG_PUBLIC inline uint rcSide(uint c) { return c < 2u ? 4u << c : 16u; }
SLANG_PUBLIC inline uint rcSlotStart(uint c, uint base) {
    uint n = 0;
    for (uint i = 0; i < c; ++i) n += rcSlots(i, base);
    return n;
}
SLANG_PUBLIC inline uint rcDirectionStart(uint c, uint base) {
    uint n = 0;
    for (uint i = 0; i < c; ++i) n += rcSlots(i, base)*rcSide(i)*rcSide(i);
    return n;
}
// 8 words per slot. Base probes additionally own 16 packed irradiance
// samples, two secondary hit records and one entry in the active list.
SLANG_PUBLIC inline uint rcCacheWords(uint slots, uint base) {
    return slots*8u + base*41u + 4u;
}
// 19 signed bits per world coordinate, plus three bits of spatial LOD.
// Cascade identity is implicit in the table partition.
SLANG_PUBLIC inline uint rcKeyLow(uint x, uint y) {
    return (x & 0x7ffffu) | (y << 19u);
}
SLANG_PUBLIC inline uint rcKeyHigh(uint y, uint z, uint lod) {
    return ((y >> 13u) & 63u) | ((z & 0x7ffffu) << 6u) | (lod << 25u);
}
SLANG_PUBLIC inline float rcAbs(float v) { return v < 0.0f ? -v : v; }

SLANG_PUBLIC inline uint rcProbeCount(uint pixels, uint spacing)
{
    return spacing == 0u ? 0u : (pixels + spacing - 1u) / spacing;
}

// ---- Probe representatives ---------------------------------------------
// Registration visits one pixel per stride cell (grid index i < count) and
// then the secondary hit records (index count + j). A probe's representative,
// the surface its rays leave from, is the registrant with the smallest
// request word: a per-frame hash in the top 12 bits makes it a random pick,
// so over frames every registrant (and its normal) is traced, as chandra
// traces from every pixel.
SHARED_CONST uint kRcRequestIndexBits = 20u;
SHARED_CONST uint kRcRequestIndexMask = (1u << kRcRequestIndexBits) - 1u;

SLANG_PUBLIC inline uint rcRequestCount(uint width, uint height, uint stride)
{
    return rcProbeCount(width, stride) * rcProbeCount(height, stride);
}

// Smallest stride (>= the requested one) whose grid plus the secondary
// records fits the index field; the all-ones index is reserved.
SLANG_PUBLIC inline uint rcFitStride(uint width, uint height, uint stride, uint baseSlots)
{
    uint s = stride < 1u ? 1u : stride;
    while (rcRequestCount(width, height, s) + baseSlots >= kRcRequestIndexMask) ++s;
    return s;
}

SLANG_PUBLIC inline uint rcPackRequest(uint index, uint hash)
{
    return (hash & ~kRcRequestIndexMask) | (index & kRcRequestIndexMask);
}

SLANG_PUBLIC inline uint rcRequestIndex(uint request) { return request & kRcRequestIndexMask; }

// Pixel offset inside a stride cell for a frame: an R2 sequence, so every
// position in the cell is visited at a low-discrepancy rate.
SLANG_PUBLIC inline uint2 rcStrideJitter(uint tick, uint stride)
{
    float fx = 0.5f + float(tick & 65535u) * 0.7548776662f;
    float fy = 0.5f + float(tick & 65535u) * 0.5698402910f;
    fx -= float(int(fx));
    fy -= float(int(fy));
    uint x = uint(fx * float(stride));
    uint y = uint(fy * float(stride));
    return uint2(x < stride ? x : stride - 1u, y < stride ? y : stride - 1u);
}

SLANG_PUBLIC inline float rcIntervalEnd(uint cascade, float r0)
{
    float end = r0;
    for (uint i = 0u; i < cascade; ++i) end *= 4.0f;
    return end;
}

SLANG_PUBLIC inline uint rcHitLevel(float distance, float end, uint count)
{
    uint level = 0u;
    while (level + 1u < count && distance > end) { end *= 4.0f; ++level; }
    return level;
}

// Near interval in front of the far one: radiance gathered nearer occludes
// everything behind it in proportion to its transmittance.
SLANG_PUBLIC inline float4 rcMergeInterval(float4 nearRadiance, float4 farRadiance)
{
    return float4(nearRadiance.x + nearRadiance.w * farRadiance.x,
                  nearRadiance.y + nearRadiance.w * farRadiance.y,
                  nearRadiance.z + nearRadiance.w * farRadiance.z,
                  nearRadiance.w * farRadiance.w);
}

SLANG_PUBLIC inline float rcVisibilityRatio(float visible, float total)
{
    if (!(total > 1.0e-6f)) return 1.0f;
    float v = visible / total;
    return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
}

SHARED_CONST uint kRcTileSize = 16u;
SHARED_CONST uint kRcTileCapacity = 64u;

SLANG_PUBLIC inline float rcEdgeWeight(float error, float tolerance)
{
    float t = rcAbs(error) / tolerance;
    return t < 1.0f ? (1.0f - t) * (1.0f - t) : 0.0f;
}

SLANG_PUBLIC inline float rcHistoryConfidence(float depthError, float depth, float alignment, float change)
{
    float tolerance = depth * 0.01f + 0.015f;
    return rcEdgeWeight(depthError, tolerance) * rcEdgeWeight(1.0f - alignment, 0.15f)
         * rcEdgeWeight(change, 0.45f);
}

SLANG_PUBLIC inline float3 rcBiasedSegment(float3 dir, float distance, float3 normal, float bias)
{
    return float3(dir.x * distance - normal.x * bias,
                  dir.y * distance - normal.y * bias,
                  dir.z * distance - normal.z * bias);
}

// ---- Indirect specular -----------------------------------------------------

#ifdef __cplusplus
SLANG_PUBLIC inline float rcExp2(float v) { return std::exp2(v); }
SLANG_PUBLIC inline float rcSqrt(float v) { return std::sqrt(v); }
#else
SLANG_PUBLIC inline float rcExp2(float v) { return exp2(v); }
SLANG_PUBLIC inline float rcSqrt(float v) { return sqrt(v); }
#endif

// Split-sum environment BRDF, Karis' analytic fit ("Physically Based Shading
// on Mobile"): reflectance of a GGX lobe under uniform radiance, so
// specular = L(R) * (F0 * scale + bias). `alpha` is GGX alpha; the fit takes the
// perceptual roughness sqrt(alpha).
SLANG_PUBLIC inline float2 rcEnvBrdfScaleBias(float noV, float alpha)
{
    float r = rcSqrt(alpha < 0.0f ? 0.0f : (alpha > 1.0f ? 1.0f : alpha));
    float rx = r * -1.0f + 1.0f;
    float ry = r * -0.0275f + 0.0425f;
    float rz = r * -0.572f + 1.04f;
    float rw = r * 0.022f - 0.04f;
    float n = noV < 0.0f ? 0.0f : (noV > 1.0f ? 1.0f : noV);
    float e = rcExp2(-9.28f * n);
    float a004 = (rx * rx < e ? rx * rx : e) * rx + ry;
    return float2(-1.04f * a004 + rz, 1.04f * a004 + rw);
}

SLANG_PUBLIC inline float rcEnvBrdf(float f0, float noV, float alpha)
{
    float2 sb = rcEnvBrdfScaleBias(noV, alpha);
    float v = f0 * sb.x + sb.y;
    return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
}

// Finest cascade whose direction cells (full-sphere octahedral, side
// rcSide(c), about 3.5 / side radians across) are no narrower than the GGX
// lobe. Narrow lobes read finer angular cascades, whose own intervals start
// further out; the nearer cascades' raw intervals are composited in front.
SLANG_PUBLIC inline uint rcSpecularCascade(float alpha, uint count)
{
    // Capped at cascade 1: coarser probes span walls, so they only enter
    // through the merge, behind the nearer intervals.
    uint c = alpha > 0.45f ? 0u : 1u;
    uint last = count > 0u ? count - 1u : 0u;
    return c < last ? c : last;
}

// Indirect specular may exceed the finest probes' irradiance around R by at
// most this factor (specular occlusion against coarse-cascade leaks).
SHARED_CONST float kRcSpecularLeak = 4.0f;

// ---- Specular shadow weighting ----------------------------------------------
// The shadow pass has no material, so it ranks lights for the specular
// visibility ratio with GGX D at this representative roughness.
SHARED_CONST float kRcShadowSpecAlpha = 0.3f;

// GGX normal distribution D(NoH, alpha), the specular weight of a light.
SLANG_PUBLIC inline float rcSpecularWeight(float noh, float alpha)
{
    float a2 = alpha * alpha;
    float n = noh < 0.0f ? 0.0f : (noh > 1.0f ? 1.0f : noh);
    float d = n * n * (a2 - 1.0f) + 1.0f;
    return a2 / (kRcPi * d * d);
}

// ---- Emitters --------------------------------------------------------------

// Near plane of the retired point-light shadow cube (StandardPointShadowNear):
// it must not scale far with reach, or the walls of a hearth 0.15 m from the
// fire fall inside it and the light escapes.
SLANG_PUBLIC inline float rcPointShadowNear(float reach)
{
    float n = reach * 0.01f;
    return n < 0.01f ? 0.01f : (n > 0.05f ? 0.05f : n);
}

SLANG_PUBLIC inline float rcEmitterTrim(float radius, float reach)
{
    float nearPlane = rcPointShadowNear(reach);
    return radius > nearPlane ? radius : nearPlane;
}

// Concentric (Shirley-Chiu) map of [0,1)^2 onto the unit disk: area
// preserving, so uniform u gives uniform points on the emitter's disk.
SLANG_PUBLIC inline float2 rcDiskSample(float ux, float uy)
{
    float a = 2.0f * ux - 1.0f;
    float b = 2.0f * uy - 1.0f;
    if (a == 0.0f && b == 0.0f) return float2(0.0f, 0.0f);
    float r, phi;
    if (a * a > b * b) { r = a; phi = (kRcPi * 0.25f) * (b / a); }
    else               { r = b; phi = (kRcPi * 0.5f) - (kRcPi * 0.25f) * (a / b); }
#ifdef __cplusplus
    return float2(r * std::cos(phi), r * std::sin(phi));
#else
    return float2(r * cos(phi), r * sin(phi));
#endif
}

// Interleaved gradient noise (Jimenez 2014): a cheap per-pixel blue-ish rank.
SLANG_PUBLIC inline float rcIgn(float px, float py)
{
    float v = 52.9829189f * (0.06711056f * px + 0.00583715f * py);
    return v - float(int(v));
}

// Per-pixel, per-frame sample position. IGN is linear in the pixel, so a
// shifted grid only adds a constant; the second axis uses IGN of the
// transposed pixel, a different gradient, so a frame's points fill the disk
// instead of lying on one line. An R2 step over frames integrates it.
SLANG_PUBLIC inline float2 rcShadowSample(uint px, uint py, uint tick, uint light)
{
    float t = float((tick + 7u * light) & 4095u);
    float ux = rcIgn(float(px), float(py)) + t * 0.7548776662f;
    float uy = rcIgn(float(py), float(px)) + t * 0.5698402910f;
    return float2(ux - float(int(ux)), uy - float(int(uy)));
}

// Uniform for the per-pixel light pick, decorrelated from the disk samples.
SLANG_PUBLIC inline float rcShadowPickSample(uint px, uint py, uint tick)
{
    float u = rcIgn(float(px) * 3.0f + float(py), float(py) * 3.0f - float(px)) + float(tick & 4095u) * 0.6180339887f;
    return u - float(int(u));
}

// ---- Checkerboard shadow tracing ---------------------------------------------
// The shadow pass runs at half width: thread (x', y) traces the pixel of a
// checkerboard that alternates every frame, so each pixel is traced every
// other frame and the temporal pass fills the rest from its traced neighbours.
SLANG_PUBLIC inline uint2 rcCheckerPixel(uint x, uint y, uint tick)
{
    return uint2(2u * x + ((y + tick) & 1u), y);
}

SLANG_PUBLIC inline bool rcCheckerTraced(uint x, uint y, uint tick)
{
    return ((x + y + tick) & 1u) == 0u;
}

// ---- Debug views (HPL_RC_DEBUG) ---------------------------------------------
// 1 contact shadows, 5 tracer, 6 tile load, 7 history length, 8 indirect
// diffuse, 9 direct specular, 10 indirect specular; anything else: off.
SHARED_CONST uint kRcDebugMax = 11u; // 11: probe confidence (white) / age (red)
#ifdef __cplusplus
SLANG_PUBLIC inline uint rcParseDebugView(const char *v)
{
    if (!v || v[0] < '0' || v[0] > '9') return 0u;
    uint n = uint(v[0] - '0');
    if (v[1] >= '0' && v[1] <= '9') { n = n * 10u + uint(v[1] - '0'); if (v[2]) return 0u; }
    else if (v[1]) return 0u;
    return n <= kRcDebugMax ? n : 0u;
}
#endif

// ---- Temporal light reservoir (chandra algorithm/ris.rs, ReSTIR DI) -------
// Per pixel: the light picked for the non-strongest share, its sample count M
// and ratio = weightSum / p_hat(light), where p_hat is the luminance of the
// light's unshadowed power at that pixel. Reused next frame with weight
// p_hat_now(light) * ratio, so lights that proved visible keep being chosen.
SHARED_CONST float kRcReservoirMaxM = 20.0f;
SHARED_CONST uint kRcReservoirNone = 0xffffu;

SLANG_PUBLIC struct RcReservoir {
    SLANG_PUBLIC uint light; // kRcReservoirNone: empty
    SLANG_PUBLIC uint hash;  // 8-bit identity of the light
    SLANG_PUBLIC float m;
    SLANG_PUBLIC float ratio;
};

#ifdef __cplusplus
SLANG_PUBLIC inline uint rcFloatBits(float v) { uint u; std::memcpy(&u, &v, 4); return u; }
SLANG_PUBLIC inline float rcBitsFloat(uint u) { float v; std::memcpy(&v, &u, 4); return v; }
#else
SLANG_PUBLIC inline uint rcFloatBits(float v) { return asuint(v); }
SLANG_PUBLIC inline float rcBitsFloat(uint u) { return asfloat(u); }
#endif

SLANG_PUBLIC inline uint2 rcReservoirPack(RcReservoir r)
{
    float m = r.m < 0.0f ? 0.0f : (r.m > 255.0f ? 255.0f : r.m);
    uint x = (r.light & 0xffffu) | (uint(m + 0.5f) << 16) | ((r.hash & 255u) << 24);
    return uint2(x, rcFloatBits(r.ratio));
}

SLANG_PUBLIC inline RcReservoir rcReservoirUnpack(uint2 v)
{
    RcReservoir r;
    r.light = v.x & 0xffffu;
    r.m = float((v.x >> 16) & 255u);
    r.hash = v.x >> 24;
    r.ratio = rcBitsFloat(v.y);
    if (!(r.ratio >= 0.0f) || !(r.ratio < 3.0e38f)) { r.ratio = 0.0f; r.light = kRcReservoirNone; }
    if (r.m <= 0.0f) r.light = kRcReservoirNone;
    return r;
}

// Caps a reused reservoir's history (chandra clamp_samples): fewer samples
// with proportionally less weight, so stale choices age out.
SLANG_PUBLIC inline RcReservoir rcReservoirClamp(RcReservoir r, float maxM)
{
    if (r.m > maxM) { r.ratio *= maxM / r.m; r.m = maxM; }
    return r;
}

// 8-bit identity of a light from its emitter size and reach: a different light
// landing on the same index after the list changes is rejected.
SLANG_PUBLIC inline uint rcLightHash(uint type, float radius, float reach)
{
    uint h = rcFloatBits(radius) * 0x9e3779b1u ^ rcFloatBits(reach) * 0x85ebca77u ^ (type + 1u) * 0xc2b2ae3du;
    h ^= h >> 15; h *= 0x2c1b3c6du; h ^= h >> 12;
    return h >> 24;
}

// ---- LOD band (chandra cache.rs iter_lods) -------------------------------
// Probes of LOD floor(level) cover a position; only in the last kRcLodBand
// (log2 units) before the next level are LOD+1 probes registered and blended
// in too, so each level owns its range and transitions are narrow and fed.
SHARED_CONST float kRcLodBand = 0.25f;
SHARED_CONST uint kRcMaxLod = 7u;

// x = lower LOD, y = weight of LOD x+1 (0 outside the band).
SLANG_PUBLIC inline float2 rcLodBlend(float level)
{
    float l = level < 0.0f ? 0.0f : level;
    float lower = float(int(l));
    if (lower >= float(kRcMaxLod)) return float2(float(kRcMaxLod), 0.0f);
    float t = (l - lower - (1.0f - kRcLodBand)) / kRcLodBand;
    t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
    return float2(lower, t);
}

// ---- Software BVH leaf flags ----------------------------------------------
// A leaf's slotPlusOne is (object slot + 1) | flags.
SHARED_CONST uint kRcNodeShadow = 0x80000000u;   // blocks shadow rays
SHARED_CONST uint kRcNodeBounce = 0x40000000u;   // visible to bounce rays
SHARED_CONST uint kRcNodeTwoSided = 0x20000000u; // shadow rays hit both faces
SHARED_CONST uint kRcNodeSlotMask = 0x1fffffffu;

SLANG_PUBLIC inline uint rcPackNode(uint slot, uint flags) { return ((slot + 1u) & kRcNodeSlotMask) | flags; }
SLANG_PUBLIC inline uint rcNodeSlot(uint packed) { return (packed & kRcNodeSlotMask) - 1u; }

// ---- Bounded shadow-ray budget ------------------------------------------
// Streaming weighted reservoir with one uniform: each candidate of weight w is
// taken with probability w / (running total), and u is rescaled so the same
// number keeps deciding later candidates. The survivor is distributed in
// proportion to weight, so a shadow ray traced only for it, divided by its
// pick probability w / total, estimates the whole set without bias.
SLANG_PUBLIC struct RcPick {
    SLANG_PUBLIC float u;      // in [0,1)
    SLANG_PUBLIC float total;  // sum of weights seen
    SLANG_PUBLIC uint taken;   // 1 when the last candidate replaced the pick
};

SLANG_PUBLIC inline RcPick rcPickStart(float u)
{
    RcPick r;
    r.u = u < 0.0f ? 0.0f : (u >= 1.0f ? 0.99999994f : u);
    r.total = 0.0f;
    r.taken = 0u;
    return r;
}

SLANG_PUBLIC inline RcPick rcPickAdd(RcPick r, float w)
{
    r.taken = 0u;
    if (!(w > 0.0f)) return r;
    r.total += w;
    float p = w / r.total;
    if (r.u < p) { r.u = r.u / p; r.taken = 1u; }
    else r.u = (r.u - p) / (1.0f - p);
    if (r.u >= 1.0f) r.u = 0.99999994f;
    return r;
}

// Lights whose share of the remaining power is below this are taken as
// unoccluded instead of traced.
SHARED_CONST float kRcShadowMinShare = 0.005f;

SLANG_PUBLIC inline float rcShadowLuminance(float r, float g, float b)
{
    return 0.2126f * r + 0.7152f * g + 0.0722f * b;
}

// ---- Probe history ---------------------------------------------------------
// Each octahedral direction cell of a probe keeps a moving average of the
// rays deposited into it (rcMergeProbes). `quality` is its sample count:
// decayed per frame, capped. Few rays land in one cell per frame, so a short
// history shows as crawling, blotchy bounce light even with a still camera.
SHARED_CONST float kRcMergeDecay = 0.97f;   // sparse cells average ~33 frames
SHARED_CONST float kRcMergeCap = 32.0f;     // samples kept at cascade 0
SHARED_CONST float kRcMergeCapMax = 128.0f;
// A frame whose mean differs from the history by this factor (either way) is
// a light change, not noise: the history is cut so the cell follows at once.
SHARED_CONST float kRcMergeReset = 4.0f;
// rcPack bounds every channel by 16, so the merged record stores quality
// divided by this; readers weigh a cell by rcQualityWeight.
SHARED_CONST float kRcQualityScale = 8.0f;

// Higher cascades split a probe into more direction cells (rcSide), so each
// cell gets proportionally fewer rays and keeps proportionally more history.
SLANG_PUBLIC inline float rcMergeCap(uint c)
{
    float side = float(rcSide(c));
    float cap = kRcMergeCap * side * side / 16.0f;
    return cap > kRcMergeCapMax ? kRcMergeCapMax : cap;
}

// Weight of last frame's average before this frame's `count` rays are added.
SLANG_PUBLIC inline float rcMergeHistory(float previousQuality, float cap)
{
    float q = previousQuality * kRcMergeDecay;
    return q > cap ? cap : q;
}

// True when this frame's mean luminance (over `count` rays) and the history
// (worth `previous` samples) disagree by more than kRcMergeReset. Single rays
// and thin histories never trigger it; a dim floor keeps black noise out.
// Rays in one cell leave different pixels, so two of them disagreeing 4x is
// ordinary in a high-contrast room: demand 4 rays and a settled history.
SLANG_PUBLIC inline bool rcMergeChanged(float historyLum, float frameLum, float count, float previous)
{
    if (count < 4.0f || previous < 8.0f) return false;
    float lo = historyLum < frameLum ? historyLum : frameLum;
    float hi = historyLum < frameLum ? frameLum : historyLum;
    const float floorLum = 0.05f;
    return hi > kRcMergeReset * (lo > floorLum ? lo : floorLum);
}

// History kept on a light change: half, so one noisy trip cannot wipe a
// cell; a real switch trips every frame and converges within a few.
SLANG_PUBLIC inline float rcMergeChangedHistory(float previous, float count)
{
    float half = previous * 0.5f;
    return half > count ? half : count;
}

// ---- Probe lifetime ---------------------------------------------------------
// Registration pixels jitter inside their stride cell (rcStrideJitter), so a
// probe only a few sub-pixels reach is revisited every ~stride^2 frames. It
// must outlive that gap, or it is deleted and rebuilt from empty -- patches of
// bounce light popping out and back.
SLANG_PUBLIC inline uint rcLifetime(uint stride)
{
    uint t = 4u * stride * stride;
    return t < 32u ? 32u : (t > 240u ? 240u : t);
}

// Interpolation weight of a probe last touched `age` frames ago: full until
// the last quarter of its lifetime, then fading out before deletion.
SLANG_PUBLIC inline float rcAgeWeight(float age, float lifetime)
{
    float w = 4.0f * (1.0f - age / lifetime);
    return w < 0.0f ? 0.0f : (w > 1.0f ? 1.0f : w);
}

// Below this interpolation confidence a level blends towards the next
// coarser one instead of reading dark.
SHARED_CONST float kRcMinConfidence = 0.25f;

SLANG_PUBLIC inline float rcEncodeQuality(float quality) { return quality / kRcQualityScale; }
SLANG_PUBLIC inline float rcDecodeQuality(float stored) { return stored * kRcQualityScale; }
// 1 once a cell holds a full sample; what the old unscaled saturate(a) gave.
SLANG_PUBLIC inline float rcQualityWeight(float stored)
{
    float w = stored * kRcQualityScale;
    return w < 0.0f ? 0.0f : (w > 1.0f ? 1.0f : w);
}

// ---- Shadow denoiser -------------------------------------------------------
// Frames of history a pixel may accumulate; 1/len is the blend of a new
// sample, so a converged pixel averages the last ~32 frames.
SHARED_CONST float kRcHistoryMax = 32.0f;

SLANG_PUBLIC inline float rcHistoryBlend(float length)
{
    float len = length < 1.0f ? 1.0f : length;
    float a = 1.0f / len;
    return a < 1.0f / kRcHistoryMax ? 1.0f / kRcHistoryMax : a;
}

// B3-spline taps of the 5x5 a-trous kernel (sum 1 per axis).
SLANG_PUBLIC inline float rcAtrousTap(int offset)
{
    int o = offset < 0 ? -offset : offset;
    return o == 0 ? 0.375f : (o == 1 ? 0.25f : (o == 2 ? 0.0625f : 0.0f));
}

// 3-tap B-spline weights (1/4, 1/2, 1/4) of the 3x3 a-trous kernel.
SLANG_PUBLIC inline float rcAtrousTap3(int offset)
{
    return offset == 0 ? 0.5f : ((offset == 1 || offset == -1) ? 0.25f : 0.0f);
}

// How much of the spatially filtered value replaces the temporal one: full
// after a disocclusion, half once the history is converged.
SLANG_PUBLIC inline float rcSpatialMix(float length)
{
    float len = length < 1.0f ? 1.0f : length;
    float m = 2.0f / rcSqrt(len);
    return m > 1.0f ? 1.0f : (m < 0.5f ? 0.5f : m);
}

// Width, in standard deviations of the raw 5x5 neighbourhood, of the window
// history is clamped to: 1.5 after a disocclusion, 5.5 once 16+ frames deep.
SLANG_PUBLIC inline float rcClampWidth(float length)
{
    float t = length / 16.0f;
    t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
    return 1.5f + 4.0f * t;
}

// Segment a shadow ray traces before stopping `trim` short of the emitter.
SLANG_PUBLIC inline float rcShadowSegment(float distance, float trim)
{
    float end = distance - trim;
    return end > 0.0f ? end : 0.0f;
}


HOST_NAMESPACE_END
