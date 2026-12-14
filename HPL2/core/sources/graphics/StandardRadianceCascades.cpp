#include "graphics/StandardRadianceCascades.h"

#include "graphics/GlobalManagedSets.h"
#include "graphics/RIBarrier.h"
#include "graphics/RIDescriptor.h"
#include "graphics/RIFormat.h"
#include "graphics/RIGpuProfiler.h"
#include "graphics/WorldLightBindings.h"
#include "resources/Resources.h"
#include "scene/World.h"

#include "graphics/RcBvh.h"
#include "system/LowLevelSystem.h"
#include "graphics/GraphicUtils.h"
#include "graphics/LightProbeQuery.h"
#include "graphics/Material.h"
#include "graphics/Renderable.h"
#include "graphics/VertexBuffer.h"
#include "graphics/RIResourceUploader.h"
#include "scene/RenderableSet.h"
#include "math/Math.h"
#include <cstring>
#include <algorithm>
#include <array>
#include <cstdlib>

namespace hpl {
// Static and moving geometry have independent buffers. The CPU builds bounds
// only. Leaves reference the same object slot and primitive as rasterization.
struct RcGeometry {
  uint64_t cookie;
  uint32_t slot;
  cVertexBuffer *vb;
  cMatrixf model;
  int vertices, indices;
  uint32_t generation; // vertex data revision: skinned meshes animate in place
  bool operator==(const RcGeometry &b) const {
    return cookie == b.cookie && slot == b.slot && vb == b.vb && vertices == b.vertices &&
           indices == b.indices && generation == b.generation &&
           std::memcmp(model.v, b.model.v, sizeof(model.v)) == 0;
  }
};

struct RcSoftwareTree {
  std::vector<RcGeometry> objects;
  RISharedPointer<RIBuffer> buffer;
  uint32_t count = 0;
};

static bool UpdateRcTree(cGraphics *graphics, const cStandardRadianceCascades::Inputs &in,
                         eWorldContainerType type, RcSoftwareTree &tree) {
  auto *set = in.world->GetRenderableSet(type);
  std::vector<RcGeometry> objects;
  bool complete = true;
  rendering::WalkAndPrepareRenderList(
      set, in.frustum,
      [&](iRenderable *o) {
        if (!complete || !o || o->GetRenderType() != eRenderableType_SubMesh ||
            (!o->GetRenderFlagBit(eRenderableFlag_ShadowOnly) &&
             !o->GetRenderFlagBit(eRenderableFlag_VisibleInNonReflection)))
          return;
        auto *mat = o->GetMaterial();
        auto *vb = o->GetVertexBuffer();
        if (!vb || !mat || mat->GetMaterialID() == MaterialID::Decal ||
            cMaterial::IsTranslucent(mat->GetMaterialID()))
          return;
        if (vb->GetElementNum(eVertexBufferElement_Position) < 3 ||
            vb->GetElementFormat(eVertexBufferElement_Position) != eVertexBufferElementFormat_Float) {
          complete = false;
          return;
        }
        vb->SubmitToGPU(&graphics->device);
        uint32_t slot = in.world->SubmitRenderableObject(o, in.context, in.frustum);
        if (slot == UINT32_MAX) {
          complete = false;
          return;
        }
        auto *model = o->GetModelMatrix(in.frustum);
        // Upper bits distinguish shadow hulls from visible bounce geometry.
        if (slot >= kRcNodeSlotMask) {
          complete = false;
          return;
        }
        uint32_t flags = 0;
        if (!o->GetRenderFlagBit(eRenderableFlag_ShadowOnly))
          flags |= kRcNodeBounce;
        if (!o->GetRenderFlagBit(eRenderableFlag_ShadowReplaced) &&
            (graphics->allLightsCastShadows || o->GetRenderFlagBit(eRenderableFlag_ShadowCaster)))
          flags |= kRcNodeShadow;
        if (!(flags & (kRcNodeBounce | kRcNodeShadow)))
          return;
        // Shadow rays cull front faces (as Material.slang traceShadowRay);
        // two-sided casters must block from both sides.
        if (o->GetRenderFlagBit(eRenderableFlag_TwoSidedShadow))
          flags |= kRcNodeTwoSided;
        slot = rcPackNode(slot, flags) - 1u;
        objects.push_back({o->GetUniqueCookie(), slot, vb, model ? *model : cMatrixf::Identity,
                           vb->GetVertexNum(), vb->GetIndexNum(), vb->GeometryGeneration()});
      },
      0, true);
  if (!complete)
    return false;
  // Reuse the uploaded tree while no object was added, removed, moved or
  // re-skinned; a static set must also be compiled (its contents are final).
  if ((type != eWorldContainerType_Static || set->IsCompiled()) && !tree.buffer.isEmpty() &&
      objects == tree.objects)
    return true;

  // Each tree occupies one storage descriptor. Fall back for oversized
  // worlds instead of truncating geometry or creating an invalid range.
  const uint64_t maxRange = graphics->device.physicalAdapter.storageBufferMaxRange;
  uint64_t leafCount = 0;
  for (const auto &o : objects)
    leafCount += (o.indices ? o.indices : o.vertices) / 3;
  if (maxRange && 2 * leafCount * sizeof(RcBvhNode) > maxRange)
    return false;
  std::vector<RcBvhNode> leaves, nodes;
  leaves.reserve(leafCount);
  for (const auto &o : objects) {
    const auto *pos = o.vb->GetFloatArray(eVertexBufferElement_Position);
    const auto *idx = o.vb->GetIndices();
    const int stride = o.vb->GetElementNum(eVertexBufferElement_Position);
    const int triangles = (o.indices ? o.indices : o.vertices) / 3;
    if (!pos || (o.indices && !idx))
      return false;
    for (int i = 0; i < triangles; ++i) {
      RcBvhNode leaf{float3(1e30f), o.slot + 1u, float3(-1e30f), uint32_t(i)};
      for (int k = 0; k < 3; ++k) {
        const uint32_t vertex = idx && o.indices ? idx[3 * i + k] : uint32_t(3 * i + k);
        if (vertex >= uint32_t(o.vertices))
          return false;
        const float *p = pos + size_t(vertex) * stride;
        const auto w = cMath::MatrixMul(o.model, cVector3f(p[0], p[1], p[2]));
        for (int a = 0; a < 3; ++a) {
          if (!std::isfinite(w.v[a]))
            return false;
          leaf.lo[a] = std::min(leaf.lo[a], w.v[a] - 0.0001f);
          leaf.hi[a] = std::max(leaf.hi[a], w.v[a] + 0.0001f);
        }
      }
      leaves.push_back(leaf);
    }
  }
  nodes.reserve(std::max<size_t>(1, leaves.size() * 2));
  RcBuildTree(nodes, leaves.data(), leaves.size());
  const uint32_t count = uint32_t(nodes.size());
  if (!count)
    nodes.push_back({});
  size_t bytes = sizeof(RcBvhNode) * nodes.size();
  RISharedPointer<RIBuffer> buffer(
      &graphics->device, RIBuffer::create(&graphics->device, {uint64_t(bytes),
                                                              RI_BUFFER_USAGE_SHADER_RESOURCE_STORAGE |
                                                                  RI_BUFFER_USAGE_TRANSFER_DST,
                                                              RI_MEMORY_DEVICE, 0}));
  if (buffer.isEmpty())
    return false;
  RIResourceBufferTransaction tx = {};
  tx.target = *buffer;
  tx.size = bytes;
  tx.currentState = RI_RESOURCE_STATE_UNDEFINED;
  tx.currentStages = RI_STAGE_NONE;
  tx.postState = RI_RESOURCE_STATE_SHADER_RESOURCE;
  tx.postStages = RI_STAGE_COMPUTE;
  RI_ResourceBeginCopyBuffer(&graphics->device, &graphics->uploader, &tx);
  std::memcpy(tx.mapped.data, nodes.data(), bytes);
  RI_ResourceEndCopyBuffer(&graphics->device, &graphics->uploader, &tx);
  graphics->graphicsDefer.push(buffer);
  tree = {std::move(objects), std::move(buffer), count};
  return true;
}

static_assert(sizeof(RcConstants) == 80, "RcConstants layout changed");

namespace {

void DeferProgram(cGraphics *graphics, std::shared_ptr<RIProgram> &program) {
  auto old = std::move(program);
  if (old && graphics)
    graphics->graphicsDefer.push(std::function<void()>(
        [old = std::move(old), device = &graphics->device]() mutable { old->dispose(device); }));
}

uint32_t GroupCount(uint32_t n) { return (n + kRcGroupSize - 1u) / kRcGroupSize; }

} // namespace

StandardRadianceCascadeTargets::~StandardRadianceCascadeTargets() {
  cGraphics *graphics = Interface<cGraphics>::Get();
  if (!graphics)
    return;
  for (Image *image : {&visibility, &history[0], &history[1], &display, &reservoir[0], &reservoir[1]}) {
    if (!image->storage.isEmpty())
      graphics->graphicsDefer.push(image->storage);
    if (!image->sampled.isEmpty())
      graphics->graphicsDefer.push(image->sampled);
    if (!image->texture.isEmpty())
      graphics->graphicsDefer.push(image->texture);
  }
}

cStandardRadianceCascades::cStandardRadianceCascades(cGraphics *graphics, cResources *resources)
    : mpGraphics(graphics), mpResources(resources) {}

cStandardRadianceCascades::~cStandardRadianceCascades() { DestroyData(); }

cStandardRadianceCascades::Settings cStandardRadianceCascades::SettingsForQuality(int quality) {
  Settings s;
  if (quality <= 0) {
    s.cascadeCount = 4;
    s.pixelStride = 8;
    s.rays = 4;
    s.baseSlots = kRcMinBaseSlots;
  } else if (quality >= 2) {
    s.cascadeCount = 6;
    s.pixelStride = 2;
    s.rays = kRcMaxRays;
  }
  return s;
}

void cStandardRadianceCascades::SetSettings(const Settings &settings) {
  Settings s = settings;
  s.cascadeCount = std::clamp<uint32_t>(s.cascadeCount, 1u, kRcMaxCascades);
  s.pixelStride = std::clamp(s.pixelStride, 2u, 16u);
  s.rays = std::clamp(s.rays, 1u, kRcMaxRays);
  s.baseSlots = std::clamp(s.baseSlots, kRcMinBaseSlots, kRcMaxBaseSlots);
  while (s.baseSlots & (s.baseSlots - 1u)) // the table masks with slots - 1
    s.baseSlots &= s.baseSlots - 1u;
  s.baseInterval = std::max(s.baseInterval, 1.0e-3f);
  s.minEmitterRadius = std::max(s.minEmitterRadius, 1.0e-3f);
  s.screenThickness = std::max(s.screenThickness, 1.0e-3f);
  m_settings = s;
}

bool cStandardRadianceCascades::LoadProgram(ComputeProgram &out, const char *shader,
                                            const char *entry) {
  auto bin = RIProgram::loadShaderStage(mpResources->GetFileSearcher(), shader, entry);
  if (bin.empty())
    return false;
  const RIBindlessLayout external[] = {mpGraphics->globalset->m_bindlessSet.layout()};
  auto program = std::make_shared<RIProgram>();
  std::array<RIProgram::ModuleStage, 1> stages = {
      RIProgram::ModuleStage{RIProgram::PROGRAM_STAGE_COMPUTE, bin, entry}};
  program->initialize(&mpGraphics->device, stages, external, shader);
  DeferProgram(mpGraphics, out.program);
  out.program = std::move(program);
  out.name = entry;
  return true;
}

bool cStandardRadianceCascades::WantsTlas() const {
  // cGraphics::rcSoftwareRays starts from HPL_RC_TRACER; the debug window flips it.
  return m_shadowRQ.program && m_depositRQ.program && m_pixelRaysRQ.program &&
         !(mpGraphics && mpGraphics->rcSoftwareRays);
}

bool cStandardRadianceCascades::AppendSampleBindings(
    cGraphics *graphics, StandardRadianceCascadeTargets *targets,
    std::vector<RIProgram::DescriptorBinding> &bindings) {
  const bool enabled = targets && targets->cacheValid && !targets->directions.isEmpty();
  RISharedPointer<RIBuffer> cache, directions;
  if (enabled) {
    cache = targets->cache;
    directions = targets->directions;
  } else {
    // Every material pipeline reflects the probe buffers, even with GI off.
    const auto dummy = [&](uint64_t bytes) {
      RISharedPointer<RIBuffer> b(
          &graphics->device,
          RIBuffer::create(&graphics->device,
                           {bytes, RI_BUFFER_USAGE_SHADER_RESOURCE_STORAGE, RI_MEMORY_DEVICE, 0}));
      if (!b.isEmpty())
        graphics->graphicsDefer.push(b);
      return b;
    };
    cache = dummy(16);
    directions = dummy(32);
    if (cache.isEmpty() || directions.isEmpty())
      return false;
  }
  if (targets)
    bindings.push_back(targets->constants);
  else {
    RcConstants disabled{};
    bindings.emplace_back("gRc", RIDescriptor(), 0, false);
    graphics->UpdateFrameUBO(&bindings.back().descriptor, &disabled, sizeof(disabled));
  }
  const RcConstants &k = targets ? targets->constantsSnapshot : RcConstants{};
  const uint32_t bytes = enabled ? 4u * rcCacheWords(k.slots, k.baseSlots) : 16u;
  const uint32_t directionBytes =
      enabled ? 32u * rcDirectionStart(k.cascadeCount, k.baseSlots) : 32u;
  bindings.emplace_back("gRcCache", RIDescriptor::storageBuffer(&graphics->device, cache.Get(), 0,
                                                                bytes, 4, false, true));
  bindings.emplace_back("gRcDirections",
                        RIDescriptor::storageBuffer(&graphics->device, directions.Get(), 0,
                                                    directionBytes, 16, false, true));
  return true;
}

bool cStandardRadianceCascades::LoadData() {
  if (m_loaded)
    return true;
  if (!mpGraphics || !mpResources || !mpGraphics->globalset)
    return false;
  m_loaded = LoadProgram(m_shadow, "RcShadow.cs", "rcShadow") &&
             LoadProgram(m_filter, "RcFilter.cs", "rcTemporal") &&
             LoadProgram(m_spatial, "RcFilter.cs", "rcSpatial");
  if (m_loaded && mpGraphics->device.rayQueryEnabled)
    LoadProgram(m_shadowRQ, "RcShadowRQ.cs", "rcShadow");
  if (m_loaded) {
    LoadProgram(m_age, "RcPrepare.cs", "rcAge");
    LoadProgram(m_register, "RcPrepare.cs", "rcRegisterProbes");
    LoadProgram(m_compact, "RcPrepare.cs", "rcCompact");
    LoadProgram(m_lightGrid, "RcPrepare.cs", "rcLightGrid");
    LoadProgram(m_deposit, "RcSplit.cs", "rcDepositRays");
    LoadProgram(m_pixelRays, "RcSplit.cs", "rcPixelRays");
    LoadProgram(m_probe, "RcProbe.cs", "rcProbe");
    LoadProgram(m_merge, "RcResolve.cs", "rcMergeProbes");
    LoadProgram(m_gather, "RcGather.cs", "rcGather");
    if (m_shadowRQ.program)
      LoadProgram(m_depositRQ, "RcSplitRQ.cs", "rcDepositRays");
      LoadProgram(m_pixelRaysRQ, "RcSplitRQ.cs", "rcPixelRays");
      LoadProgram(m_probeRQ, "RcProbeRQ.cs", "rcProbe");
  } else {
    DestroyData();
  }
  return m_loaded;
}

void cStandardRadianceCascades::DestroyData() {
  for (ComputeProgram *p : {&m_gather, &m_shadow, &m_filter, &m_spatial, &m_shadowRQ, &m_age, &m_register,
                            &m_compact, &m_lightGrid, &m_deposit, &m_depositRQ, &m_merge,
                            &m_pixelRays, &m_pixelRaysRQ, &m_probe, &m_probeRQ})
    DeferProgram(mpGraphics, p->program);
  m_loaded = false;
}

bool cStandardRadianceCascades::CreateImage(StandardRadianceCascadeTargets::Image &image,
                                            uint32_t format, uint32_t width, uint32_t height,
                                            uint32_t layers, const char *debugName) {
  RITextureDesc td{};
  td.type = RI_TEXTURE_2D;
  td.format = format;
  td.width = width;
  td.height = height;
  td.depth = 1;
  td.layerNum = layers;
  td.mipNum = 1;
  td.sampleCount = 1;
  // Written and read by compute, read by the resolve's fragment shader, while
  // held in UNORDERED_ACCESS for its whole life.
  td.usage = RI_USAGE_SHADER_RESOURCE | RI_USAGE_SHADER_RESOURCE_STORAGE | RI_USAGE_SIMULTANEOUS_ACCESS;
  RITexture created = RITexture::create(&mpGraphics->device, td);
  if (created.isEmpty())
    return false;
  image.texture = RISharedPointer<RITexture>(&mpGraphics->device, created);
  image.texture->setDebugObjectName(&mpGraphics->device, debugName);

  const bool array = layers > 1;
  RITextureViewDesc vd{};
  vd.format = format;
  vd.mipNum = 1;
  vd.layerNum = layers;
  vd.viewType =
      array ? RI_VIEWTYPE_SHADER_RESOURCE_STORAGE_2D_ARRAY : RI_VIEWTYPE_SHADER_RESOURCE_STORAGE_2D;
  RITextureView storage = RITextureView::create(&mpGraphics->device, image.texture.Get(), vd);
  vd.viewType = array ? RI_VIEWTYPE_SHADER_RESOURCE_2D_ARRAY : RI_VIEWTYPE_SHADER_RESOURCE_2D;
  RITextureView sampled = RITextureView::create(&mpGraphics->device, image.texture.Get(), vd);
  if (storage.isEmpty() || sampled.isEmpty())
    return false;
  image.storage = RISharedPointer<RITextureView>(&mpGraphics->device, storage);
  image.sampled = RISharedPointer<RITextureView>(&mpGraphics->device, sampled);
  return true;
}

void cStandardRadianceCascades::ReleaseTargets(StandardRadianceCascadeTargets &targets) {
  for (auto *image : {&targets.visibility, &targets.history[0], &targets.history[1], &targets.display,
                      &targets.reservoir[0], &targets.reservoir[1]}) {
    if (mpGraphics) {
      if (!image->storage.isEmpty())
        mpGraphics->graphicsDefer.push(image->storage);
      if (!image->sampled.isEmpty())
        mpGraphics->graphicsDefer.push(image->sampled);
      if (!image->texture.isEmpty())
        mpGraphics->graphicsDefer.push(image->texture);
    }
    *image = {};
  }
  targets.cacheValid = false;
  targets.historyValid = false;
  targets.width = targets.height = 0;
  targets.initialized = false;
}

bool cStandardRadianceCascades::EnsureTargets(StandardRadianceCascadeTargets &targets, uint32_t width,
                                              uint32_t height) {
  if (targets.width == width && targets.height == height && !targets.visibility.texture.isEmpty())
    return true;
  ReleaseTargets(targets);
  // visibility: diffuse + specular ratio layers; history/display add the
  // filter's normal/length layer between them (RcFilter.cs.slang).
  if (!CreateImage(targets.visibility, RI_FORMAT_RGBA16_SFLOAT, width, height, 2,
                   "StandardRC.visibility") ||
      !CreateImage(targets.history[0], RI_FORMAT_RGBA16_SFLOAT, width, height, 3, "RC.history0") ||
      !CreateImage(targets.history[1], RI_FORMAT_RGBA16_SFLOAT, width, height, 3, "RC.history1") ||
      !CreateImage(targets.display, RI_FORMAT_RGBA16_SFLOAT, width, height, 3, "RC.display") ||
      !CreateImage(targets.reservoir[0], RI_FORMAT_RG32_UINT, width, height, 1, "RC.reservoir0") ||
      !CreateImage(targets.reservoir[1], RI_FORMAT_RG32_UINT, width, height, 1, "RC.reservoir1")) {
    ReleaseTargets(targets);
    return false;
  }
  targets.width = width;
  targets.height = height;
  targets.initialized = false;
  return true;
}

void cStandardRadianceCascades::Dispatch(RICmd *cmd, uint32_t frameIndex, ComputeProgram &program,
                                         std::vector<RIProgram::DescriptorBinding> &bindings,
                                         const void *push, size_t pushSize, uint32_t x, uint32_t y,
                                         RIBuffer *indirect) {
  if (!program.program || x == 0 || y == 0)
    return;
  program.program->bindComputePipeline(&mpGraphics->device, cmd, hash_u32(HASH_INITIAL_VALUE, 0u),
                                       program.name);
  program.program->bindBindlessDescriptorSet(cmd, &mpGraphics->globalset->m_bindlessSet, 0,
                                             VK_PIPELINE_BIND_POINT_COMPUTE);
  program.program->bindDescriptors(&mpGraphics->device, cmd, frameIndex, bindings.data(),
                                   bindings.size(), VK_PIPELINE_BIND_POINT_COMPUTE);
  if (push && pushSize)
    cmd->vk_d3d12_setPushConstants(&mpGraphics->device, *program.program, 0,
                                   static_cast<uint32_t>(pushSize), push);
  if (indirect)
    cmd->dispatchIndirect(&mpGraphics->device, indirect, 0);
  else
    cmd->dispatch(&mpGraphics->device, x, y, 1);
}

bool cStandardRadianceCascades::Record(RICmd *cmd, uint32_t frameIndex,
                                       StandardRadianceCascadeTargets &targets, uint32_t width,
                                       uint32_t height, const Inputs &inputs) {
  // Re-armed below when this frame's sensor can answer; gameplay falls back otherwise.
  if (mpGraphics)
    mpGraphics->standardProbeSensor = false;
  if (!m_loaded || !cmd || width == 0 || height == 0 || !inputs.position || !inputs.normal ||
      !inputs.surface || !inputs.velocity || !inputs.world)
    return false;
  if (!EnsureTargets(targets, width, height))
    return false;

  RIDevice *dev = &mpGraphics->device;
  HarvestStats(targets);
  if (!targets.initialized) {
    for (auto *image : {&targets.visibility, &targets.history[0], &targets.history[1], &targets.display,
                        &targets.reservoir[0], &targets.reservoir[1]})
      cmd->vk_d3d12_textureBarrier(RITextureBarrier(image->texture.Get(), RI_RESOURCE_STATE_UNDEFINED,
                                                    RI_RESOURCE_STATE_UNORDERED_ACCESS, RI_STAGE_NONE,
                                                    RI_STAGE_COMPUTE | RI_STAGE_FRAGMENT));
    targets.initialized = true;
  }

  RcConstants constants{};
  constants.rays = m_settings.rays;
  // Registration indices share a 20-bit field with the representative hash.
  constants.pixelStride = rcFitStride(width, height, m_settings.pixelStride, m_settings.baseSlots);
  constants.tick = static_cast<uint32_t>(mpGraphics->frameIndex);
  // HPL_RC_SECONDARY=0 drops the multi-bounce feedback (diagnostic: compares
  // RC at a single bounce against the path tracer's fixed depth).
  static const bool kSecondaryAllowed = [] {
    const char *env = std::getenv("HPL_RC_SECONDARY");
    return !(env && env[0] == '0');
  }();
  constants.secondary = (kSecondaryAllowed && inputs.giQuality >= 2) ? 1u : 0u;
  constants.baseSlots = m_settings.baseSlots;
  constants.slots = rcSlotStart(m_settings.cascadeCount, constants.baseSlots);
  constants.cascadeCount = m_settings.cascadeCount;
  constants.screenWidth = width;
  constants.screenHeight = height;
  const bool wantSplit = inputs.giQuality > 0;
  auto *tlas =
      WantsTlas() && inputs.world->NeedsTlas() ? inputs.world->GetTlas() : nullptr;
  constants.geometry = uint4(0, 0, tlas ? 2u : 0u, 0);
  if (!tlas) {
    bool ready = inputs.context && inputs.frustum;
    for (int i = 0; i < 2; ++i) {
      auto &tree = targets.trees[i];
      if (!tree)
        tree = std::make_shared<RcSoftwareTree>();
      if (ready)
        ready = UpdateRcTree(mpGraphics, inputs,
                             i ? eWorldContainerType_Dynamic : eWorldContainerType_Static, *tree);
      if (ready)
        constants.geometry[i] = tree->count;
    }
    mpGraphics->globalset->flushMirrors(&mpGraphics->device);
    constants.geometry.z = ready ? 1u : 0u;
  }
  constants.baseInterval = m_settings.baseInterval;
  constants.minEmitterRadius = m_settings.minEmitterRadius;
  constants.screenThickness = m_settings.screenThickness;
  static const uint32_t debug = [] {
    return rcParseDebugView(std::getenv("HPL_RC_DEBUG"));
  }();
  constants.shadowDebug = debug;
  const bool reuse = !inputs.reset && targets.constantsSnapshot.screenWidth == width &&
                     targets.constantsSnapshot.screenHeight == height &&
                     targets.constantsSnapshot.geometry.z == constants.geometry.z &&
                     targets.previousWorld == inputs.world && targets.previousGi == inputs.giQuality &&
                     targets.previousAllCast == mpGraphics->allLightsCastShadows &&
                     targets.constantsSnapshot.baseInterval == constants.baseInterval &&
                     targets.constantsSnapshot.baseSlots == constants.baseSlots &&
                     targets.constantsSnapshot.cascadeCount == constants.cascadeCount &&
                     targets.constantsSnapshot.screenThickness == constants.screenThickness &&
                     targets.constantsSnapshot.minEmitterRadius == constants.minEmitterRadius &&
                     targets.recordedFrame + 1 == mpGraphics->frameIndex;
  auto &deposit = tlas ? m_depositRQ : m_deposit;
  auto &pixelRays = tlas ? m_pixelRaysRQ : m_pixelRays;
  bool split = wantSplit && constants.geometry.z && m_age.program && m_register.program &&
               m_compact.program && m_lightGrid.program && deposit.program && pixelRays.program &&
               m_merge.program && m_gather.program;
  const uint32_t cacheBytes = 4u * rcCacheWords(constants.slots, constants.baseSlots);
  const uint32_t directionBytes =
      32u * rcDirectionStart(constants.cascadeCount, constants.baseSlots);
  const uint32_t lightBytes = 4u * kRcLightCells * (kRcLightCapacity + 1u);
  const bool useIndirect = !RIIsTargetSelected(RI_DEVICE_API_D3D12);
  if (split) {
    if (targets.allocatedCascades != constants.cascadeCount ||
        targets.allocatedBaseSlots != constants.baseSlots) {
      targets.cache = {};
      targets.directions = {};
      targets.rayCount = {};
      targets.allocatedCascades = constants.cascadeCount;
      targets.allocatedBaseSlots = constants.baseSlots;
      targets.cacheValid = false;
    }
    auto ensure = [&](RISharedPointer<RIBuffer> &buffer, uint32_t bytes, uint32_t extra = 0) {
      if (dev->physicalAdapter.storageBufferMaxRange &&
          bytes > dev->physicalAdapter.storageBufferMaxRange)
        return false;
      if (buffer.isEmpty())
        buffer = RISharedPointer<RIBuffer>(
            dev, RIBuffer::create(dev, {bytes, RI_BUFFER_USAGE_SHADER_RESOURCE_STORAGE | extra,
                                        RI_MEMORY_DEVICE, 0}));
      if (buffer.isEmpty())
        return false;
      mpGraphics->graphicsDefer.push(buffer);
      return true;
    };
    split = ensure(targets.cache, cacheBytes, RI_BUFFER_USAGE_TRANSFER_SRC) && ensure(targets.directions, directionBytes) &&
            ensure(targets.lights, lightBytes) &&
            ensure(targets.rayCount, 4u * constants.baseSlots) &&
            ensure(targets.dispatchArgs, 16, useIndirect ? RI_BUFFER_USAGE_INDIRECT : 0);
  }
  constants.indirectEnabled = split ? 1u : 0u;
  constants.geometry.w = split && reuse && targets.cacheValid ? 1u : 0u;
  targets.cacheValid = split;
  // Validity only: the temporal pass blends by per-pixel history length.
  constants.historyWeight = reuse && targets.historyValid ? 1.0f : 0.0f;
  targets.constants = RIProgram::DescriptorBinding("gRc", RIDescriptor(), 0, false);
  mpGraphics->UpdateFrameUBO(&targets.constants.descriptor, &constants, sizeof(constants));

  RIGpuScope _gs(&mpGraphics->profiler, cmd, "StandardRC");
  // Finish earlier fragment reads before recycling any cache slots.
  cmd->vk_d3d12_memoryBarrier(RIMemoryBarrier(RI_RESOURCE_STATE_UNORDERED_ACCESS,
                                              RI_RESOURCE_STATE_UNORDERED_ACCESS,
                                              RI_STAGE_COMPUTE | RI_STAGE_FRAGMENT, RI_STAGE_COMPUTE));

  const RIProgram::DescriptorBinding position("gRcPosition",
                                              RIDescriptor::sampledImage(dev, inputs.position));
  const RIProgram::DescriptorBinding normal("gRcNormal",
                                            RIDescriptor::sampledImage(dev, inputs.normal));
  const auto uavBarrier = [&](uint32_t after) {
    cmd->vk_d3d12_memoryBarrier(RIMemoryBarrier(RI_RESOURCE_STATE_UNORDERED_ACCESS,
                                                RI_RESOURCE_STATE_UNORDERED_ACCESS, RI_STAGE_COMPUTE,
                                                after));
  };

  const auto appendGeometry = [&](std::vector<RIProgram::DescriptorBinding> &b) {
    if (tlas) {
      b.emplace_back("gRtAccel", RIDescriptor::accelerationStructure(dev, tlas));
    } else {
      for (int i = 0; i < 2; ++i) {
        auto &tree = *targets.trees[i];
        if (tree.buffer.isEmpty()) {
          // Provide a legal empty descriptor even in screen-only fallback.
          RISharedPointer<RIBuffer> empty(
              dev, RIBuffer::create(dev, {sizeof(RcBvhNode), RI_BUFFER_USAGE_SHADER_RESOURCE_STORAGE,
                                          RI_MEMORY_DEVICE, 0}));
          if (empty.isEmpty())
            return false;
          tree.buffer = std::move(empty);
        }
        mpGraphics->graphicsDefer.push(tree.buffer);
        b.emplace_back(i ? "gRcMoving" : "gRcStatic",
                       RIDescriptor::storageBuffer(dev, tree.buffer.Get(), 0,
                                                   sizeof(RcBvhNode) * std::max(1u, tree.count),
                                                   sizeof(RcBvhNode), false, true));
      }
    }
    return true;
  };

  if (split) {
    std::vector<RIProgram::DescriptorBinding> b = {inputs.frameBinding, targets.constants, position,
                                                   normal};
    auto storage = [&](const char *name, RISharedPointer<RIBuffer> &buffer, uint32_t bytes,
                       uint32_t stride) {
      b.emplace_back(name,
                     RIDescriptor::storageBuffer(dev, buffer.Get(), 0, bytes, stride, false, true));
    };
    storage("gRcCache", targets.cache, cacheBytes, 4);
    // Writers index it as flat uint words (Metal has no atomics on a uint4
    // component); the resolve-time read binding keeps the uint4 stride.
    storage("gRcDirections", targets.directions, directionBytes, 4);
    storage("gRcLights", targets.lights, lightBytes, 4);
    storage("gRcDispatch", targets.dispatchArgs, 16, 4);
    storage("gRcRayCount", targets.rayCount, 4u * constants.baseSlots, 4);
    if (!appendGeometry(b))
      return false;
    AppendWorldLightBindings(b, inputs.world);
    RIBuffer *args = useIndirect ? targets.dispatchArgs.Get() : nullptr;
    {
      RIGpuScope scope(&mpGraphics->profiler, cmd, "RC.Prepare");
      const uint32_t groups = rcProbeCount(constants.slots, 128);
      Dispatch(cmd, frameIndex, m_age, b, nullptr, 0, groups, 1);
      uavBarrier(RI_STAGE_COMPUTE);
      uint32_t requests =
          rcProbeCount(width, constants.pixelStride) * rcProbeCount(height, constants.pixelStride);
      if (constants.secondary)
        requests += constants.baseSlots;
      const uint32_t registrationGroups = rcProbeCount(requests, 128);
      Dispatch(cmd, frameIndex, m_register, b, nullptr, 0,
               std::min(registrationGroups, kRcRequestGroupsX),
               rcProbeCount(registrationGroups, kRcRequestGroupsX));
      Dispatch(cmd, frameIndex, m_lightGrid, b, nullptr, 0, kRcLightCells / 64, 1);
      uavBarrier(RI_STAGE_COMPUTE);
      Dispatch(cmd, frameIndex, m_compact, b, nullptr, 0, groups, 1);
      uavBarrier(RI_STAGE_COMPUTE);
      if (args)
        cmd->vk_d3d12_bufferBarrier(RIBufferBarrier(args, RI_RESOURCE_STATE_STORAGE_WRITE,
                                                    RI_RESOURCE_STATE_INDIRECT_ARGUMENT,
                                                    RI_STAGE_COMPUTE, RI_STAGE_DRAW_INDIRECT));
    }
    {
      // Visible probes: rays from the pixels that see them (chandra compute_rays).
      RIGpuScope scope(&mpGraphics->profiler, cmd, "RC.PixelRays");
      const uint32_t pixelGroups = rcProbeCount(
          rcProbeCount(width, constants.pixelStride) * rcProbeCount(height, constants.pixelStride), 128);
      Dispatch(cmd, frameIndex, pixelRays, b, nullptr, 0, std::min(pixelGroups, kRcRequestGroupsX),
               rcProbeCount(pixelGroups, kRcRequestGroupsX));
    }
    {
      // Secondary probes: rays from last frame's hit records.
      RIGpuScope scope(&mpGraphics->profiler, cmd, "RC.Split");
      Dispatch(cmd, frameIndex, deposit, b, nullptr, 0, constants.baseSlots, 1, args);
      uavBarrier(RI_STAGE_COMPUTE);
    }
    {
      RIGpuScope scope(&mpGraphics->profiler, cmd, "RC.Merge");
      for (uint32_t c = constants.cascadeCount; c-- > 0;) {
        Dispatch(cmd, frameIndex, m_merge, b, &c, sizeof(c), rcSlots(c, constants.baseSlots), 1);
        uavBarrier(RI_STAGE_COMPUTE);
      }
    }
    {
      RIGpuScope scope(&mpGraphics->profiler, cmd, "RC.Irradiance");
      Dispatch(cmd, frameIndex, m_gather, b, nullptr, 0, constants.baseSlots, 1, args);
      if (args)
        cmd->vk_d3d12_bufferBarrier(RIBufferBarrier(args, RI_RESOURCE_STATE_INDIRECT_ARGUMENT,
                                                    RI_RESOURCE_STATE_UNORDERED_ACCESS,
                                                    RI_STAGE_DRAW_INDIRECT, RI_STAGE_COMPUTE));
    }
    RecordStats(cmd, targets, frameIndex, constants.slots, constants.baseSlots);

    // Gameplay light sensor (cLightProbeQuery): the darkness/sanity reading
    // from the same traced shadows and cascade bounce light the frame shows.
    auto &probe = tlas ? m_probeRQ : m_probe;
    cLightProbeQuery *query = mpGraphics->lightProbe;
    if (query && probe.program) {
      mpGraphics->standardProbeSensor = true;
      query->Poll(dev, mpGraphics->graphicsTimeline.completed(dev));
      RIBuffer *requests = query->GetRequestBuffer(mpGraphics->frameIndex);
      RIBuffer *results = query->GetResultBuffer(mpGraphics->frameIndex);
      if (query->WantsDispatch() && requests && results && query->BeginFrame(mpGraphics->frameIndex)) {
        RIGpuScope scope(&mpGraphics->profiler, cmd, "RC.LightProbe");
        std::vector<RIProgram::DescriptorBinding> pb = b;
        pb.emplace_back("gProbeRequests",
                        RIDescriptor::storageBuffer(dev, requests, 0, query->GetRequestBufferRange()));
        pb.emplace_back("gProbeResults",
                        RIDescriptor::storageBuffer(dev, results, 0, query->GetResultBufferRange()));
        const cLightProbeQuery::cPushConstants push = query->GetPushConstants();
        Dispatch(cmd, frameIndex, probe, pb, &push, sizeof(push), push.mlProbeCount, 1);
        query->RecordReadback(dev, cmd, mpGraphics->frameIndex, mpGraphics->graphicsTimeline.pending() + 1);
      }
    }
  }

  // Trace direct visibility at full resolution independently of the GI cache.
  {
    // Shadow and filter use separate modules so the filter needs no BVH or TLAS.
    const uint32_t prev = targets.current;
    targets.current ^= 1u;
    std::vector<RIProgram::DescriptorBinding> b = {
        inputs.frameBinding,
        targets.constants,
        position,
        normal,
        RIProgram::DescriptorBinding("gRcSurface", RIDescriptor::sampledImage(dev, inputs.surface)),
        RIProgram::DescriptorBinding(
            "gRcVisibilityRW", RIDescriptor::storageImage(dev, targets.visibility.storage.Get())),
        // Temporal light reservoir: last frame's choice, reprojected and
        // validated against last frame's filtered depth and normal.
        RIProgram::DescriptorBinding("gRcMotion", RIDescriptor::sampledImage(dev, inputs.velocity)),
        RIProgram::DescriptorBinding(
            "gRcPrevGeometry", RIDescriptor::sampledImage(dev, targets.display.sampled.Get(),
                                                          RI_RESOURCE_STATE_UNORDERED_ACCESS)),
        RIProgram::DescriptorBinding(
            "gRcReservoirPrev", RIDescriptor::sampledImage(dev, targets.reservoir[prev].sampled.Get(),
                                                           RI_RESOURCE_STATE_UNORDERED_ACCESS)),
        RIProgram::DescriptorBinding(
            "gRcReservoirOut",
            RIDescriptor::storageImage(dev, targets.reservoir[targets.current].storage.Get()))};
    std::vector<RIProgram::DescriptorBinding> filterBindings = {
        inputs.frameBinding,
        targets.constants,
        position,
        normal,
        RIProgram::DescriptorBinding("gRcMotion", RIDescriptor::sampledImage(dev, inputs.velocity)),
        RIProgram::DescriptorBinding("gRcRaw",
                                     RIDescriptor::sampledImage(dev, targets.visibility.sampled.Get(),
                                                                RI_RESOURCE_STATE_UNORDERED_ACCESS)),
        RIProgram::DescriptorBinding(
            // Last frame's first a-trous pass (SVGF feedback): read here before
            // this frame's spatial pass rewrites it.
            "gRcPrevious", RIDescriptor::sampledImage(dev, targets.display.sampled.Get(),
                                                      RI_RESOURCE_STATE_UNORDERED_ACCESS)),
        RIProgram::DescriptorBinding(
            "gRcFiltered",
            RIDescriptor::storageImage(dev, targets.history[targets.current].storage.Get()))};
    AppendWorldLightBindings(b, inputs.world);
    if (!appendGeometry(b))
      return false;
    {
      RIGpuScope shadow(&mpGraphics->profiler, cmd, "RC.Shadow");
      // Half width: each thread traces one pixel of this frame's checkerboard.
      Dispatch(cmd, frameIndex, tlas ? m_shadowRQ : m_shadow, b, nullptr, 0,
               rcProbeCount(rcProbeCount(width, 2u), kRcTileSize), rcProbeCount(height, kRcTileSize));
      uavBarrier(RI_STAGE_COMPUTE);
    }
    {
      RIGpuScope filter(&mpGraphics->profiler, cmd, "RC.Shadow.Temporal");
      Dispatch(cmd, frameIndex, m_filter, filterBindings, nullptr, 0, GroupCount(width),
               GroupCount(height));
      uavBarrier(RI_STAGE_COMPUTE);
    }
    {
      // Two a-trous passes: history[cur] -> display -> history[prev]. The
      // previous history is dead once the temporal pass has read it, so it
      // holds the final image until next frame's temporal pass rewrites it.
      RIGpuScope spatial(&mpGraphics->profiler, cmd, "RC.Shadow.Spatial");
      const StandardRadianceCascadeTargets::Image *chain[3] = {&targets.history[targets.current], &targets.display,
                               &targets.history[prev]};
      for (uint32_t pass = 0; pass < 2; ++pass) {
        const uint32_t step = 1u << pass;
        std::vector<RIProgram::DescriptorBinding> spatialBindings = {
            inputs.frameBinding,
            targets.constants,
            position,
            normal,
            RIProgram::DescriptorBinding(
                "gRcSpatialIn", RIDescriptor::sampledImage(dev, chain[pass]->sampled.Get(),
                                                           RI_RESOURCE_STATE_UNORDERED_ACCESS)),
            RIProgram::DescriptorBinding(
                "gRcSpatialOut", RIDescriptor::storageImage(dev, chain[pass + 1]->storage.Get()))};
        Dispatch(cmd, frameIndex, m_spatial, spatialBindings, &step, sizeof(step),
                 GroupCount(width), GroupCount(height));
        uavBarrier(RI_STAGE_COMPUTE);
      }
    }
  }
  uavBarrier(RI_STAGE_COMPUTE | RI_STAGE_FRAGMENT);
  targets.historyValid = true;
  targets.previousWorld = inputs.world;
  targets.previousGi = inputs.giQuality;
  targets.previousAllCast = mpGraphics->allLightsCastShadows;
  targets.constantsSnapshot = constants;
  targets.recordedFrame = mpGraphics->frameIndex;
  return true;
}

void cStandardRadianceCascades::HarvestStats(StandardRadianceCascadeTargets &targets) {
  const uint64_t completed = mpGraphics->graphicsTimeline.completed(&mpGraphics->device);
  uint64_t newest = 0;
  for (auto &slot : targets.stats) {
    if (!slot.timeline || slot.timeline > completed || slot.buffer.isEmpty())
      continue;
    if (slot.timeline > newest) {
      slot.buffer->invalidateMappedRange(&mpGraphics->device, 0, 0);
      if (slot.buffer->mappedAddress) {
        std::memcpy(targets.lastStats, slot.buffer->mappedAddress, sizeof(targets.lastStats));
        newest = slot.timeline;
      }
    }
    slot.timeline = 0;
  }
  if (!newest)
    return;
  const uint32_t *v = targets.lastStats;
  static const bool log = std::getenv("HPL_RC_DEBUG") != nullptr;
  if (log && mpGraphics->frameIndex % 120 == 0)
    Log("StandardRC: active=%u failedInserts=%u lightOverflow=%u rays=%u slots=%u\n", v[0], v[1],
        v[2], v[3], m_settings.baseSlots);
  // Failed inserts leave holes in the indirect light; an overflowing light
  // cell falls back to the full list (correct but slower).
  if (v[1] && !targets.warnedFailed) {
    Warning("StandardRC: %u probe inserts failed (base slots %u); indirect light has holes\n",
            v[1], m_settings.baseSlots);
    targets.warnedFailed = true;
  }
  if (v[2] && !targets.warnedLights) {
    Warning("StandardRC: %u light cells overflowed %u entries\n", v[2], kRcLightCapacity);
    targets.warnedLights = true;
  }
}

void cStandardRadianceCascades::RecordStats(RICmd *cmd, StandardRadianceCascadeTargets &targets,
                                            uint32_t frameIndex, uint32_t slots,
                                            uint32_t baseSlots) {
  auto &slot = targets.stats[frameIndex % RI_NUMBER_FRAMES_FLIGHT];
  RIDevice *dev = &mpGraphics->device;
  if (slot.buffer.isEmpty()) {
    slot.buffer = RISharedPointer<RIBuffer>(
        dev, RIBuffer::create(dev, {sizeof(targets.lastStats), RI_BUFFER_USAGE_TRANSFER_DST,
                                    RI_MEMORY_HOST_READBACK, 0}));
    if (slot.buffer.isEmpty())
      return;
  }
  // The stats words are the last four of the cache (RcCache.h rcStats()).
  const uint64_t at = 4ull * (rcCacheWords(slots, baseSlots) - 4u);
  cmd->vk_d3d12_bufferBarrier(RIBufferBarrier(targets.cache.Get(), RI_RESOURCE_STATE_UNORDERED_ACCESS,
                                              RI_RESOURCE_STATE_COPY_SRC, RI_STAGE_COMPUTE,
                                              RI_STAGE_COPY));
  cmd->copyBuffer(dev, targets.cache.Get(), at, slot.buffer.Get(), 0, sizeof(targets.lastStats));
  cmd->vk_d3d12_bufferBarrier(RIBufferBarrier(targets.cache.Get(), RI_RESOURCE_STATE_COPY_SRC,
                                              RI_RESOURCE_STATE_UNORDERED_ACCESS, RI_STAGE_COPY,
                                              RI_STAGE_COMPUTE | RI_STAGE_FRAGMENT));
  // The copy rides this frame's submit.
  slot.timeline = mpGraphics->graphicsTimeline.pending() + 1;
}

void cStandardRadianceCascades::AppendResolveBindings(
    StandardRadianceCascadeTargets &targets,
    std::vector<RIProgram::DescriptorBinding> &bindings) const {
  AppendSampleBindings(mpGraphics, &targets, bindings);
  bindings.emplace_back("gRcVisibility",
                        RIDescriptor::sampledImage(&mpGraphics->device,
                                                   targets.history[targets.current ^ 1u].sampled.Get(),
                                                   RI_RESOURCE_STATE_UNORDERED_ACCESS));
}

} // namespace hpl
