// Shared world-space probe addressing, interval merge, visibility and BVH math.
#include "../../amnesia/slang/RC/RcTypes.h"
#include "graphics/RcBvh.h"
#include "utest.h"

#include <cmath>
#include <initializer_list>

using namespace hpl;

namespace {
float Dot(float3 a, float3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
} // namespace

UTEST(StandardRadianceCascades, SpatialKeyPreservesSignedCoordinatesAndLod) {
  for (int x : {-262144, -1, 0, 262143})
    for (int y : {-262144, -8193, -1, 0, 8192, 262143})
      for (int z : {-262144, -1, 0, 262143})
        for (uint lod = 0; lod < 8; ++lod) {
          const uint lo = rcKeyLow(x, y), hi = rcKeyHigh(y, z, lod);
          EXPECT_EQ(lo & 0x7ffffu, uint(x) & 0x7ffffu);
          EXPECT_EQ(((lo >> 19) | (hi << 13)) & 0x7ffffu, uint(y) & 0x7ffffu);
          EXPECT_EQ((hi >> 6) & 0x7ffffu, uint(z) & 0x7ffffu);
          EXPECT_EQ(hi >> 25, lod);
        }
}

UTEST(StandardRadianceCascades, ProbePartitionsAreContiguousAndBounded) {
  for (uint base : {kRcMinBaseSlots, kRcMaxBaseSlots}) {
    uint probes = 0, directions = 0;
    for (uint c = 0; c < kRcMaxCascades; ++c) {
      EXPECT_EQ(rcSlotStart(c, base), probes);
      EXPECT_EQ(rcDirectionStart(c, base), directions);
      EXPECT_EQ(rcSlots(c, base) & (rcSlots(c, base) - 1u), 0u);
      EXPECT_TRUE(rcSide(c) == 4 || rcSide(c) == 8 || rcSide(c) == 16);
      probes += rcSlots(c, base);
      directions += rcSlots(c, base) * rcSide(c) * rcSide(c);
      EXPECT_EQ(rcCacheWords(probes, base), probes * 8u + base * (32u + 8u + 1u) + 4u);
    }
    EXPECT_EQ(rcDirectionStart(kRcMaxCascades, base), directions);
    // Direction records stay within a 128 MiB storage range at the largest table.
    EXPECT_TRUE(uint64_t(directions) * 32u <= 128ull * 1024u * 1024u);
  }
  // One workgroup per base probe: the dispatch must stay under 65535 groups.
  EXPECT_TRUE(kRcMaxBaseSlots < 65535u);
  EXPECT_TRUE(kRcMaxRays * kRcMaxBaseSlots <= 524288u);
}

UTEST(StandardRadianceCascades, PackedFluenceCannotOverflow) {
  const uint64_t maxSum = uint64_t(65535) * 16 * 2048;
  EXPECT_TRUE(maxSum < uint64_t(1) << 32);
  EXPECT_EQ(65535u * 65537u, 0xffffffffu);
}

UTEST(StandardRadianceCascades, MergeOccludesFarRadiance) {
  const float4 far(1.0f, 2.0f, 3.0f, 1.0f);
  const float4 blocked = rcMergeInterval(float4(0.1f, 0.1f, 0.1f, 0.0f), far);
  ASSERT_NEAR(blocked.x, 0.1f, 1e-6f);
  ASSERT_EQ(blocked.w, 0.0f);
  const float4 clear = rcMergeInterval(float4(0.0f, 0.0f, 0.0f, 1.0f), far);
  ASSERT_NEAR(clear.z, 3.0f, 1e-6f);
  ASSERT_EQ(clear.w, 1.0f);
}

UTEST(StandardRadianceCascades, DirectVisibilityIsBounded) {
  EXPECT_EQ(rcVisibilityRatio(0, 0), 1.f);
  EXPECT_EQ(rcVisibilityRatio(0, 2), 0.f);
  EXPECT_EQ(rcVisibilityRatio(3, 4), .75f);
  EXPECT_EQ(rcVisibilityRatio(40, 2), 1.f);
}

UTEST(StandardRadianceCascades, ShadowNearMatchesRetiredCube) {
  // Same clamp as StandardPointShadowNear: 1% of reach within [1 cm, 5 cm].
  EXPECT_NEAR(rcPointShadowNear(0.5f), 0.01f, 1e-6f);
  EXPECT_NEAR(rcPointShadowNear(3.0f), 0.03f, 1e-6f);
  EXPECT_NEAR(rcPointShadowNear(22.0f), 0.05f, 1e-6f);
}

UTEST(StandardRadianceCascades, TrimRespectsSourceRadiusAndNearPlane) {
  EXPECT_NEAR(rcEmitterTrim(0.f, 5.f), .05f, 1e-6f);
  EXPECT_NEAR(rcEmitterTrim(.2f, 5.f), .2f, 1e-6f);
}

UTEST(StandardRadianceCascades, ShadowSegmentNeverNegative) {
  EXPECT_NEAR(rcShadowSegment(2.0f, 0.375f), 1.625f, 1e-6f);
  EXPECT_EQ(rcShadowSegment(0.2f, 0.375f), 0.0f);
  EXPECT_EQ(rcShadowSegment(0.0f, 0.0f), 0.0f);
}

UTEST(StandardRadianceCascades, BiasedRayStillEndsAtFlame) {
  const float3 dir(.6f, .8f, 0.f);
  const float3 n(0.f, 1.f, 0.f);
  for (float bias : {.0125f, .125f, .25f, .5f}) {
    const float3 ray = rcBiasedSegment(dir, 2.f, n, bias);
    EXPECT_NEAR(ray.x, 1.2f, 1e-6f);
    EXPECT_NEAR(ray.y + bias, 1.6f, 1e-6f);
    const float len = std::sqrt(Dot(ray, ray));
    const float trim = rcEmitterTrim(.05f, 5.f);
    EXPECT_NEAR(len - rcShadowSegment(len, trim), trim, 1e-6f);
  }
}

UTEST(StandardRadianceCascades, FilterRejectsSilhouettes) {
  EXPECT_EQ(rcEdgeWeight(0.f, .01f), 1.f);
  EXPECT_EQ(rcEdgeWeight(.005f, .01f), .25f);
  EXPECT_EQ(rcEdgeWeight(-.02f, .01f), 0.f);
}

UTEST(StandardRadianceCascades, HistoryRejectsDisocclusionAndLightingChanges) {
  EXPECT_EQ(rcHistoryConfidence(0.f, 3.f, 1.f, 0.f), 1.f);
  EXPECT_EQ(rcHistoryConfidence(.1f, 3.f, 1.f, 0.f), 0.f);
  EXPECT_EQ(rcHistoryConfidence(0.f, 3.f, .5f, 0.f), 0.f);
  EXPECT_EQ(rcHistoryConfidence(0.f, 3.f, 1.f, .5f), 0.f);
  EXPECT_NEAR(rcHistoryConfidence(0.f, 3.f, 1.f, .225f), .25f, 1e-6f);
}

UTEST(StandardRadianceCascades, SplitHitBelongsToOneInterval) {
  for (unsigned count = 1; count <= kRcMaxCascades; ++count) {
    EXPECT_EQ(rcHitLevel(0.f, .05f, count), 0u);
    for (unsigned c = 0; c < count; ++c) {
      float end = rcIntervalEnd(c, .05f);
      EXPECT_EQ(rcHitLevel(end, .05f, count), c);
      EXPECT_EQ(rcHitLevel(end + .001f, .05f, count), c + 1 < count ? c + 1 : c);
    }
  }
}

UTEST(StandardRadianceCascades, StacklessTreeSkipsOnlyMissedSubtrees) {
  std::vector<RcBvhNode> leaves, nodes;
  RcBuildTree(nodes, nullptr, 0);
  EXPECT_TRUE(nodes.empty());
  for (unsigned i = 0; i < 37; ++i) {
    float x = float((i * 13) % 37);
    leaves.push_back({float3(x, 0, 0), 0xc0000001u, float3(x + .5f, 1, 1), unsigned(x)});
  }
  RcBuildTree(nodes, leaves.data(), leaves.size());
  ASSERT_EQ(nodes.size(), 2 * leaves.size() - 1);
  EXPECT_EQ(nodes.front().primitiveOrSkip, nodes.size());
  // A ray parallel to Z intersects all boxes containing the specified X.
  for (int j = -1; j < 75; ++j) {
    const float x = j * .5f + .25f;
    unsigned hits = 0;
    for (size_t i = 0; i < nodes.size();) {
      const auto &node = nodes[i];
      bool overlap = x >= node.lo.x && x <= node.hi.x;
      if (!node.slotPlusOne && !overlap) {
        ASSERT_GT(node.primitiveOrSkip, i);
        ASSERT_LE(node.primitiveOrSkip, nodes.size());
        i = node.primitiveOrSkip;
      } else {
        if (node.slotPlusOne && overlap) {
          EXPECT_EQ(node.primitiveOrSkip, unsigned(x));
          ++hits;
        }
        ++i;
      }
    }
    EXPECT_EQ(hits, j >= 0 && j < 74 && j % 2 == 0 ? 1u : 0u);
  }
}

UTEST(StandardRadianceCascades, RepresentativeRequestRoundTrips) {
  for (uint index : {0u, 1u, 123456u, kRcRequestIndexMask - 1u})
    for (uint hash : {0u, 0x7fffffffu, 0x80000000u, 0xfff00000u, 0x12345678u}) {
      const uint r = rcPackRequest(index, hash);
      EXPECT_EQ(rcRequestIndex(r), index);
      EXPECT_EQ(r & ~kRcRequestIndexMask, hash & ~kRcRequestIndexMask);
      EXPECT_NE(r, 0xffffffffu); // reserved as "no request"
    }
}

UTEST(StandardRadianceCascades, StrideFitsRequestIndexField) {
  for (uint base : {kRcMinBaseSlots, kRcMaxBaseSlots})
    for (uint w : {1280u, 1920u, 2560u, 3840u, 7680u}) {
      const uint h = w * 9u / 16u;
      const uint s = rcFitStride(w, h, 2u, base);
      EXPECT_GE(s, 2u);
      EXPECT_LT(rcRequestCount(w, h, s) + base, kRcRequestIndexMask);
      if (s > 2u) // and it is the smallest such stride
        EXPECT_GE(rcRequestCount(w, h, s - 1u) + base, kRcRequestIndexMask);
    }
  EXPECT_EQ(rcFitStride(1920u, 1080u, 4u, kRcMaxBaseSlots), 4u);
}

UTEST(StandardRadianceCascades, StrideJitterCoversTheCell) {
  for (uint stride : {2u, 4u, 8u}) {
    bool seen[8][8] = {};
    for (uint tick = 0; tick < 256u; ++tick) {
      const uint2 j = rcStrideJitter(tick, stride);
      ASSERT_LT(j.x, stride);
      ASSERT_LT(j.y, stride);
      seen[j.y][j.x] = true;
    }
    uint covered = 0;
    for (uint y = 0; y < stride; ++y)
      for (uint x = 0; x < stride; ++x)
        covered += seen[y][x];
    EXPECT_EQ(covered, stride * stride);
  }
}

UTEST(StandardRadianceCascades, EnvBrdfIsBoundedAndFresnelLike) {
  for (float alpha : {0.0f, 0.05f, 0.3f, 1.0f})
    for (float noV : {0.0f, 0.1f, 0.5f, 1.0f})
      for (float f0 : {0.0f, 0.04f, 1.0f}) {
        const float v = rcEnvBrdf(f0, noV, alpha);
        EXPECT_GE(v, 0.0f);
        EXPECT_LE(v, 1.0f);
      }
  // Smooth dielectric: ~F0 head-on, rising toward 1 at grazing incidence.
  EXPECT_NEAR(rcEnvBrdf(0.04f, 1.0f, 0.0f), 0.04f, 0.02f);
  EXPECT_GT(rcEnvBrdf(0.04f, 0.0f, 0.0f), 0.9f);
  // A perfect mirror reflects everything at every angle.
  EXPECT_NEAR(rcEnvBrdf(1.0f, 0.7f, 0.0f), 1.0f, 0.05f);
  // Rough surfaces lose the grazing peak.
  EXPECT_LT(rcEnvBrdf(0.04f, 0.0f, 1.0f), rcEnvBrdf(0.04f, 0.0f, 0.0f));
}

UTEST(StandardRadianceCascades, SpecularCascadeFollowsRoughness) {
  uint prev = rcSpecularCascade(0.0f, kRcMaxCascades);
  EXPECT_EQ(prev, 1u); // capped: coarser cascades span walls
  for (float alpha = 0.0f; alpha <= 1.0f; alpha += 0.01f) {
    const uint c = rcSpecularCascade(alpha, kRcMaxCascades);
    EXPECT_LE(c, prev); // rougher never picks a finer angular cascade
    prev = c;
  }
  EXPECT_EQ(rcSpecularCascade(1.0f, kRcMaxCascades), 0u);
  EXPECT_EQ(rcSpecularCascade(0.0f, 2u), 1u); // clamped to the last cascade
  EXPECT_EQ(rcSpecularCascade(0.0f, 1u), 0u);
}

UTEST(StandardRadianceCascades, DiskSamplesStayOnTheEmitter) {
  double sx = 0.0, sy = 0.0, inner = 0.0;
  const int n = 64;
  for (int j = 0; j < n; ++j)
    for (int i = 0; i < n; ++i) {
      const float2 d = rcDiskSample((i + 0.5f) / n, (j + 0.5f) / n);
      const float r2 = d.x * d.x + d.y * d.y;
      EXPECT_LE(r2, 1.0f + 1e-5f);
      sx += d.x;
      sy += d.y;
      inner += r2 < 0.25f; // inside radius 1/2: a quarter of the area
    }
  EXPECT_NEAR(sx / (n * n), 0.0, 1e-3);
  EXPECT_NEAR(sy / (n * n), 0.0, 1e-3);
  EXPECT_NEAR(inner / (n * n), 0.25, 0.02); // area preserving
}

UTEST(StandardRadianceCascades, ShadowSampleIsUnitSquareAndVariesPerFrame) {
  for (uint tick : {0u, 1u, 1000u, 0xffffffffu})
    for (uint px : {0u, 7u, 1919u}) {
      const float2 u = rcShadowSample(px, px / 2u, tick, 3u);
      EXPECT_GE(u.x, 0.0f);
      EXPECT_LT(u.x, 1.0f);
      EXPECT_GE(u.y, 0.0f);
      EXPECT_LT(u.y, 1.0f);
    }
  const float2 a = rcShadowSample(10u, 20u, 5u, 0u), b = rcShadowSample(10u, 20u, 6u, 0u);
  EXPECT_TRUE(a.x != b.x || a.y != b.y);
}

UTEST(StandardRadianceCascades, ReservoirPickIsProportionalToWeight) {
  const float weights[4] = {1.0f, 3.0f, 0.0f, 6.0f};
  int hits[4] = {};
  const int trials = 20000;
  for (int t = 0; t < trials; ++t) {
    RcPick pick = rcPickStart((t + 0.5f) / trials);
    int chosen = -1;
    for (int i = 0; i < 4; ++i) {
      pick = rcPickAdd(pick, weights[i]);
      if (pick.taken)
        chosen = i;
    }
    ASSERT_GE(chosen, 0);
    hits[chosen]++;
    EXPECT_NEAR(pick.total, 10.0f, 1e-4f);
  }
  EXPECT_EQ(hits[2], 0);
  for (int i = 0; i < 4; ++i)
    EXPECT_NEAR(hits[i] / float(trials), weights[i] / 10.0f, 0.01f);
}

UTEST(StandardRadianceCascades, SampledShadowEstimatorIsUnbiased) {
  // Strongest light traced always, one of the rest picked by power and
  // weighted by 1/probability: the average must equal the exact ratio.
  const float power[4] = {5.0f, 2.0f, 1.0f, 1.0f};
  const float vis[4] = {1.0f, 0.0f, 1.0f, 0.0f};
  float exact = 0.0f, total = 0.0f;
  for (int i = 0; i < 4; ++i) {
    exact += power[i] * vis[i];
    total += power[i];
  }
  const int trials = 40000;
  double mean = 0.0;
  for (int t = 0; t < trials; ++t) {
    RcPick pick = rcPickStart((t + 0.5f) / trials);
    int chosen = -1;
    for (int i = 1; i < 4; ++i) {
      pick = rcPickAdd(pick, power[i]);
      if (pick.taken)
        chosen = i;
    }
    float visible = power[0] * vis[0] + power[chosen] * (pick.total / power[chosen]) * vis[chosen];
    mean += visible / total;
  }
  EXPECT_NEAR(mean / trials, exact / total, 0.005);
}

UTEST(StandardRadianceCascades, HistoryBlendFollowsLength) {
  EXPECT_NEAR(rcHistoryBlend(0.0f), 1.0f, 1e-6f);
  EXPECT_NEAR(rcHistoryBlend(1.0f), 1.0f, 1e-6f);
  EXPECT_NEAR(rcHistoryBlend(4.0f), 0.25f, 1e-6f);
  EXPECT_NEAR(rcHistoryBlend(kRcHistoryMax), 1.0f / kRcHistoryMax, 1e-6f);
  EXPECT_NEAR(rcHistoryBlend(1000.0f), 1.0f / kRcHistoryMax, 1e-6f);
  EXPECT_NEAR(rcSpatialMix(1.0f), 1.0f, 1e-6f);
  EXPECT_NEAR(rcSpatialMix(kRcHistoryMax), 0.5f, 1e-6f);
}

UTEST(StandardRadianceCascades, AtrousKernelIsNormalized) {
  float sum = 0.0f;
  for (int y = -2; y <= 2; ++y)
    for (int x = -2; x <= 2; ++x)
      sum += rcAtrousTap(x) * rcAtrousTap(y);
  EXPECT_NEAR(sum, 1.0f, 1e-6f);
  EXPECT_EQ(rcAtrousTap(3), 0.0f);
}

UTEST(StandardRadianceCascades, ClampWidthGrowsWithHistory) {
  float last = 0.0f;
  for (float len = 0.0f; len <= 64.0f; len += 1.0f) {
    float k = rcClampWidth(len);
    EXPECT_GE(k, last);
    EXPECT_GE(k, 1.5f);
    EXPECT_LE(k, 5.5f);
    last = k;
  }
  EXPECT_NEAR(rcClampWidth(1000.0f), 5.5f, 1e-6f);
  EXPECT_NEAR(rcSpatialMix(1000.0f), 0.5f, 1e-6f);
}

UTEST(StandardRadianceCascades, NodePackingKeepsSlotAndFlags) {
  for (uint slot : {0u, 1u, 12345u, kRcNodeSlotMask - 1u}) {
    uint flags = kRcNodeShadow | kRcNodeTwoSided;
    uint packed = rcPackNode(slot, flags);
    EXPECT_EQ(rcNodeSlot(packed), slot);
    EXPECT_EQ(packed & ~kRcNodeSlotMask, flags);
    EXPECT_NE(packed & kRcNodeSlotMask, 0u); // leaves are never mistaken for inner nodes
  }
}

UTEST(StandardRadianceCascades, ShadowSampleAxesAreDecorrelated) {
  // Within one frame, x and y of neighbouring pixels must not lie on a line.
  double sx = 0, sy = 0, sxy = 0, sxx = 0, syy = 0, spx = 0, spxy = 0, spp = 0;
  const int n = 64;
  for (uint y = 0; y < n; ++y)
    for (uint x = 0; x < n; ++x) {
      float2 u = rcShadowSample(x, y, 5u, 0u);
      float p = rcShadowPickSample(x, y, 5u);
      EXPECT_GE(p, 0.0f);
      EXPECT_LT(p, 1.0f);
      sx += u.x; sy += u.y; sxy += u.x * u.y; sxx += u.x * u.x; syy += u.y * u.y;
      spx += p; spxy += p * u.x; spp += p * p;
    }
  const double m = n * n;
  double cov = sxy / m - (sx / m) * (sy / m);
  double corr = cov / std::sqrt((sxx / m - (sx / m) * (sx / m)) * (syy / m - (sy / m) * (sy / m)));
  EXPECT_LT(std::abs(corr), 0.2);
  double covp = spxy / m - (spx / m) * (sx / m);
  double corrp = covp / std::sqrt((spp / m - (spx / m) * (spx / m)) * (sxx / m - (sx / m) * (sx / m)));
  EXPECT_LT(std::abs(corrp), 0.2);
}

UTEST(StandardRadianceCascades, LodBandOnlyBlendsNearTheNextLevel) {
  EXPECT_EQ(rcLodBlend(2.0f).x, 2.0f);
  EXPECT_EQ(rcLodBlend(2.0f).y, 0.0f);
  EXPECT_EQ(rcLodBlend(2.5f).y, 0.0f);
  EXPECT_EQ(rcLodBlend(2.75f).y, 0.0f);
  EXPECT_NEAR(rcLodBlend(2.875f).y, 0.5f, 1e-5f);
  EXPECT_NEAR(rcLodBlend(2.9999f).y, 1.0f, 1e-3f);
  EXPECT_EQ(rcLodBlend(-1.0f).x, 0.0f);
  EXPECT_EQ(rcLodBlend(7.0f).x, 7.0f);
  EXPECT_EQ(rcLodBlend(7.0f).y, 0.0f);
  // Continuous across the boundary: the weight of level 3 just below 3.0
  // matches level 3 alone just above it.
  for (float level = 0.0f; level < 6.9f; level += 0.01f) {
    float2 a = rcLodBlend(level), b = rcLodBlend(level + 0.001f);
    float wa = a.x + a.y, wb = b.x + b.y; // effective level
    EXPECT_LT(std::abs(wb - wa), 0.02f);
  }
}

UTEST(StandardRadianceCascades, ReservoirPackRoundTrips) {
  RcReservoir r;
  r.light = 1234u;
  r.hash = 0xabu;
  r.m = 17.0f;
  r.ratio = 3.25f;
  RcReservoir back = rcReservoirUnpack(rcReservoirPack(r));
  EXPECT_EQ(back.light, r.light);
  EXPECT_EQ(back.hash, r.hash);
  EXPECT_EQ(back.m, r.m);
  EXPECT_EQ(back.ratio, r.ratio);
  // Zeroed storage (first frame) is empty.
  EXPECT_EQ(rcReservoirUnpack(uint2(0u, 0u)).light, kRcReservoirNone);
  // Corrupt ratios are dropped.
  EXPECT_EQ(rcReservoirUnpack(uint2(1u | (1u << 16), 0x7fc00000u)).light, kRcReservoirNone);
  RcReservoir c = rcReservoirClamp(back, 4.0f);
  EXPECT_EQ(c.m, 4.0f);
  EXPECT_NEAR(c.ratio, 3.25f * 4.0f / 17.0f, 1e-6f);
}

UTEST(StandardRadianceCascades, LightHashSeparatesLights) {
  EXPECT_EQ(rcLightHash(0u, 0.1f, 5.0f), rcLightHash(0u, 0.1f, 5.0f));
  int same = 0;
  for (uint i = 0; i < 64; ++i)
    same += rcLightHash(0u, 0.1f, 5.0f) == rcLightHash(i & 3u, 0.05f + 0.01f * float(i), 2.0f + float(i));
  EXPECT_LT(same, 4);
}

UTEST(StandardRadianceCascades, TemporalReservoirStaysUnbiasedWithoutOcclusion) {
  // Static pixel, every light visible: the chained temporal estimate of the
  // non-strongest share must average to its exact value.
  const float p[3] = {1.0f, 2.0f, 5.0f};
  const float exact = p[0] + p[1] + p[2];
  RcReservoir prev;
  prev.light = kRcReservoirNone;
  prev.m = 0.0f;
  prev.ratio = 0.0f;
  prev.hash = 0u;
  double mean = 0.0;
  const int frames = 200000;
  uint state = 12345u;
  auto rnd = [&]() {
    state = state * 1664525u + 1013904223u;
    return float(state >> 8) / 16777216.0f;
  };
  for (int f = 0; f < frames; ++f) {
    RcPick pick = rcPickStart(rnd());
    uint chosen = 0;
    for (uint i = 0; i < 3; ++i) {
      pick = rcPickAdd(pick, p[i]);
      if (pick.taken)
        chosen = i;
    }
    float weightSum = pick.total, m = 1.0f;
    RcReservoir r = rcReservoirClamp(prev, kRcReservoirMaxM - 1.0f);
    if (r.light != kRcReservoirNone) {
      float w = p[r.light] * r.ratio;
      weightSum += w;
      m += r.m;
      if (w > 0 && pick.u * weightSum < w)
        chosen = r.light;
    }
    float W = weightSum / (m * p[chosen]);
    mean += p[chosen] * W;
    prev.light = chosen;
    prev.m = m;
    prev.ratio = weightSum / p[chosen];
  }
  EXPECT_NEAR(mean / frames, exact, 0.02 * exact);
}

UTEST(StandardRadianceCascades, SpecularWeightPeaksAtTheHalfVector) {
  const float sharp = 0.1f, broad = 0.5f;
  EXPECT_GT(rcSpecularWeight(1.0f, sharp), rcSpecularWeight(0.95f, sharp));
  EXPECT_GT(rcSpecularWeight(1.0f, sharp), rcSpecularWeight(1.0f, broad));
  // A sharper lobe falls off faster away from the peak.
  EXPECT_LT(rcSpecularWeight(0.9f, sharp) / rcSpecularWeight(1.0f, sharp),
            rcSpecularWeight(0.9f, broad) / rcSpecularWeight(1.0f, broad));
  EXPECT_NEAR(rcSpecularWeight(1.0f, kRcShadowSpecAlpha), 1.0f / (kRcPi * kRcShadowSpecAlpha * kRcShadowSpecAlpha), 1e-3f);
  EXPECT_GE(rcSpecularWeight(-1.0f, sharp), 0.0f);
}

UTEST(StandardRadianceCascades, DebugViewParsing) {
  EXPECT_EQ(rcParseDebugView(nullptr), 0u);
  EXPECT_EQ(rcParseDebugView(""), 0u);
  EXPECT_EQ(rcParseDebugView("7"), 7u);
  EXPECT_EQ(rcParseDebugView("9"), 9u);
  EXPECT_EQ(rcParseDebugView("10"), 10u);
  EXPECT_EQ(rcParseDebugView("11"), 11u);
  EXPECT_EQ(rcParseDebugView("12"), 0u);
  EXPECT_EQ(rcParseDebugView("100"), 0u);
  EXPECT_EQ(rcParseDebugView("x"), 0u);
  EXPECT_EQ(rcParseDebugView("8a"), 0u);
}

UTEST(StandardRadianceCascades, CheckerboardTracesEveryPixelOncePerTwoFrames) {
  const uint w = 9, h = 5;
  for (uint tick = 0; tick < 4; ++tick) {
    int seen[2][h][w] = {};
    for (uint t = tick; t < tick + 2; ++t)
      for (uint y = 0; y < h; ++y)
        for (uint x = 0; x < (w + 1) / 2; ++x) {
          uint2 p = rcCheckerPixel(x, y, t);
          if (p.x >= w)
            continue;
          EXPECT_TRUE(rcCheckerTraced(p.x, p.y, t));
          seen[0][p.y][p.x]++;
        }
    for (uint y = 0; y < h; ++y)
      for (uint x = 0; x < w; ++x)
        EXPECT_EQ(seen[0][y][x], 1);
  }
}

UTEST(StandardRadianceCascades, ThreeTapKernelIsNormalized) {
  float sum = 0.0f;
  for (int y = -1; y <= 1; ++y)
    for (int x = -1; x <= 1; ++x)
      sum += rcAtrousTap3(x) * rcAtrousTap3(y);
  EXPECT_NEAR(sum, 1.0f, 1e-6f);
  EXPECT_EQ(rcAtrousTap3(2), 0.0f);
}

UTEST(StandardRadianceCascades, LightRolesPushEveryOtherLightOnce) {
  // Mirrors the single light pass in RcShadowCommon.h: every light ends as
  // the strongest-diffuse (S), the strongest-specular (G) or in the stream.
  uint state = 7u;
  auto rnd = [&]() {
    state = state * 1664525u + 1013904223u;
    return float(state >> 8) / 16777216.0f;
  };
  for (int trial = 0; trial < 2000; ++trial) {
    const int n = 1 + int(rnd() * 12.0f);
    float diffuse[12], gloss[12];
    int pushed[12] = {};
    int s = -1, g = -1;
    for (int i = 0; i < n; ++i) {
      diffuse[i] = rnd();
      gloss[i] = rnd();
      const int oldS = s, oldG = g;
      if (s < 0 || diffuse[i] > diffuse[s])
        s = i;
      if (g < 0 || gloss[i] > gloss[g])
        g = i;
      if (oldS >= 0 && oldS != s && oldS != g)
        pushed[oldS]++;
      if (oldG >= 0 && oldG != oldS && oldG != s && oldG != g)
        pushed[oldG]++;
      if (i != s && i != g)
        pushed[i]++;
    }
    for (int i = 0; i < n; ++i)
      EXPECT_EQ(pushed[i], (i == s || i == g) ? 0 : 1);
  }
}

UTEST(StandardRadianceCascades, ProbeHistoryConvergesToCascadeCap) {
  EXPECT_NEAR(rcMergeCap(0), kRcMergeCap, 1e-5f);
  EXPECT_NEAR(rcMergeCap(1), kRcMergeCapMax, 1e-5f); // side 8: 4x cells
  EXPECT_NEAR(rcMergeCap(4), kRcMergeCapMax, 1e-5f);
  // Steady rays: quality saturates at the cap, never above.
  float q = 0.0f;
  for (int f = 0; f < 400; ++f)
    q = rcMergeHistory(q, rcMergeCap(0)) + 2.0f;
  EXPECT_LE(q, rcMergeCap(0) + 2.0f + 1e-4f);
  EXPECT_GE(q, rcMergeCap(0));
  // A sparse cell (one ray every 4th frame) keeps ~1/(1-decay)/4 samples,
  // far more than the old 0.9 decay's ~2.5.
  q = 0.0f;
  for (int f = 0; f < 2000; ++f)
    q = rcMergeHistory(q, rcMergeCap(0)) + ((f & 3) == 0 ? 1.0f : 0.0f);
  EXPECT_GT(q, 6.0f);
}

UTEST(StandardRadianceCascades, ProbeHistoryResetsOnLightChangeOnly) {
  EXPECT_TRUE(rcMergeChanged(1.0f, 5.0f, 4.0f, 30.0f));  // light on
  EXPECT_TRUE(rcMergeChanged(1.0f, 0.1f, 4.0f, 30.0f));  // light off
  EXPECT_FALSE(rcMergeChanged(1.0f, 2.0f, 4.0f, 30.0f)); // noise
  EXPECT_FALSE(rcMergeChanged(1.0f, 9.0f, 1.0f, 30.0f)); // one ray
  EXPECT_FALSE(rcMergeChanged(1.0f, 9.0f, 4.0f, 2.0f));  // thin history
  EXPECT_FALSE(rcMergeChanged(0.0f, 0.03f, 4.0f, 30.0f)); // dim floor
}

UTEST(StandardRadianceCascades, ProbeQualityEncodingFitsPackRange) {
  // rcPack clamps channels at 16.
  EXPECT_LE(rcEncodeQuality(kRcMergeCapMax), 16.0f);
  EXPECT_NEAR(rcDecodeQuality(rcEncodeQuality(37.0f)), 37.0f, 1e-4f);
  // Weight matches the old saturate(quality) semantics.
  EXPECT_NEAR(rcQualityWeight(rcEncodeQuality(0.5f)), 0.5f, 1e-5f);
  EXPECT_NEAR(rcQualityWeight(rcEncodeQuality(20.0f)), 1.0f, 1e-5f);
  EXPECT_NEAR(rcQualityWeight(0.0f), 0.0f, 1e-6f);
}

UTEST(StandardRadianceCascades, BounceStrongestPlusPickIsUnbiased) {
  // rcShadeHit: the strongest light is traced exactly, the rest through one
  // weighted pick divided by its probability. Expected occluded energy must
  // equal the true occluded sum.
  const float w[5] = {0.9f, 0.3f, 0.05f, 0.4f, 0.15f};
  const bool blocked[5] = {true, false, true, true, false};
  float truth = 0.0f;
  for (int i = 0; i < 5; ++i)
    truth += blocked[i] ? w[i] : 0.0f;
  const int samples = 20000;
  double mean = 0.0;
  for (int k = 0; k < samples; ++k) {
    RcPick pick = rcPickStart((k + 0.5f) / samples);
    int strongest = -1, chosen = -1;
    float chosenW = 0.0f;
    auto toPick = [&](int i) {
      pick = rcPickAdd(pick, w[i]);
      if (pick.taken) { chosen = i; chosenW = w[i]; }
    };
    for (int i = 0; i < 5; ++i) {
      if (strongest < 0 || w[i] > w[strongest]) {
        if (strongest >= 0) toPick(strongest);
        strongest = i;
      } else
        toPick(i);
    }
    float occluded = blocked[strongest] ? w[strongest] : 0.0f;
    if (chosen >= 0 && blocked[chosen])
      occluded += w[chosen] * (pick.total / chosenW);
    mean += occluded;
  }
  EXPECT_NEAR(float(mean / samples), truth, 0.01f);
}

UTEST(StandardRadianceCascades, ProbeLifetimeOutlivesJitterCycle) {
  // A probe reached by one sub-pixel of its stride cell is revisited about
  // every stride^2 frames; it must not expire in between.
  for (uint stride = 2u; stride <= 7u; ++stride)
    EXPECT_GE(rcLifetime(stride), 2u * stride * stride);
  EXPECT_LE(rcLifetime(16u), 240u);
  // Full weight until the last quarter, then fading to 0 at expiry.
  const float life = float(rcLifetime(4u));
  EXPECT_NEAR(rcAgeWeight(0.0f, life), 1.0f, 1e-6f);
  EXPECT_NEAR(rcAgeWeight(0.75f * life, life), 1.0f, 1e-5f);
  EXPECT_LT(rcAgeWeight(0.9f * life, life), 1.0f);
  EXPECT_NEAR(rcAgeWeight(life, life), 0.0f, 1e-6f);
}

UTEST(StandardRadianceCascades, ProbeHistoryResetIgnoresSparseNoise) {
  EXPECT_FALSE(rcMergeChanged(1.0f, 9.0f, 2.0f, 30.0f)); // two rays disagree
  EXPECT_FALSE(rcMergeChanged(1.0f, 9.0f, 4.0f, 6.0f));  // unsettled history
  EXPECT_FALSE(rcMergeChanged(0.0f, 0.15f, 4.0f, 30.0f)); // under the floor
  EXPECT_TRUE(rcMergeChanged(0.0f, 1.0f, 4.0f, 30.0f));   // light switched on
  // A trip keeps half the history (never less than this frame's rays).
  EXPECT_NEAR(rcMergeChangedHistory(30.0f, 4.0f), 15.0f, 1e-6f);
  EXPECT_NEAR(rcMergeChangedHistory(6.0f, 4.0f), 4.0f, 1e-6f);
}
