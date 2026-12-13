// Metal backend: programs (MSL libraries + slang reflection), pipeline state
// caches, shadow resource bindings, push constants and the bindless argument
// buffer.
//
// Binding model (see amnesia/slang/BindlessAccess.h and the slangc Metal rule
// in premake/slang.lua):
//   * Every non-bindless global is an auto-slotted [[buffer]] / [[texture]] /
//     [[sampler]] whose index the reflection JSON names. Indices are
//     module-wide, so one slot table serves the vertex and fragment functions
//     of a program alike.
//   * Set 0 is one ParameterBlock, `gBindless`, lowered to a tier-2 argument
//     buffer of 8-byte entries (MTLResourceID for textures/samplers, gpuAddress
//     for buffers) laid out in ascending binding order.
//   * `gPushConstants` is a constant buffer replayed with set*Bytes.
#include "graphics/RIMTL.h"

#if DEVICE_IMPL_MTL

#include "RIMTLInternal.h"
#include "graphics/RIBuffer.h"
#include "graphics/RICommand.h"
#include "graphics/RIDescriptor.h"
#include "graphics/RIFormat.h"
#include "graphics/RIProgram.h"
#include "graphics/RITexture.h"
#include "graphics/RITextureView.h"
#include "system/LowLevelSystem.h"

#include <rapidjson/document.h>

#include <algorithm>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

static constexpr uint32_t RI_MTL_MAX_BUFFER_SLOTS = RI_MTL_VERTEX_BUFFER_BASE; // 0..15
static constexpr uint32_t RI_MTL_MAX_TEXTURE_SLOTS = 64;
static constexpr uint32_t RI_MTL_MAX_SAMPLER_SLOTS = 16;
static constexpr uint32_t RI_MTL_MAX_PUSH_BYTES = 4096; // set*Bytes limit

enum RIMTLSlotKind : uint8_t { RI_MTL_SLOT_BUFFER, RI_MTL_SLOT_TEXTURE, RI_MTL_SLOT_SAMPLER };

struct RIMTLSlot {
  hash_t hash = 0;
  std::string name;
  RIMTLSlotKind kind = RI_MTL_SLOT_BUFFER;
  uint32_t index = 0;
  bool readWrite = false;
};

struct RIMTLPipelineEntry {
  struct mtlc_render_pipeline_state pso {};
  struct mtlc_depth_stencil_state depthStencil {};
  enum mtlc_primitive_type primitive = MTLC_PRIMITIVE_TYPE_TRIANGLE;
  enum mtlc_cull_mode cull = MTLC_CULL_MODE_NONE;
  enum mtlc_winding winding = MTLC_WINDING_CLOCKWISE;
  enum mtlc_triangle_fill_mode fill = MTLC_TRIANGLE_FILL_MODE_FILL;
  bool depthBias = false;
  float biasConstant = 0, biasSlope = 0, biasClamp = 0;
  bool depthClamp = false;
  uint32_t stencilRef = 0;
};

struct RIMTLProgramState {
  std::string debugName;
  struct mtlc_function functions[hpl::RIProgram::PROGRAM_STAGES_MAX] {};
  std::vector<RIMTLSlot> slots;
  int32_t pushSlot = -1;
  uint32_t pushSize = 0;
  int32_t bindlessSlot = -1;
  // gBindless member offsets as this program's reflection states them, in
  // declaration order, checked once against the bindless set's layout.
  std::vector<uint32_t> bindlessOffsets;
  bool bindlessChecked = false;
  uint32_t threads[3] = {1, 1, 1};
  std::unordered_map<hash_t, RIMTLPipelineEntry> pipelines;
  struct mtlc_compute_pipeline_state compute {};
  bool computeFailed = false;
};

struct RIMTLBindlessState {
  struct Range {
    uint32_t binding;
    uint32_t offset; // bytes into the argument buffer
    uint32_t count;
    uint32_t type;   // VkDescriptorType
    uint32_t first;  // index of element 0 in `objects`
  };
  struct mtlc_buffer argumentBuffer {};
  uint8_t *cpu = nullptr;
  uint32_t size = 0;
  std::vector<Range> ranges; // ascending binding order
  // Per element: the object written there, for residency.
  std::vector<void *> objects;
  std::vector<uint8_t> writable;
  std::vector<void *> readList;
  std::vector<void *> writeList;
  bool listsDirty = true;
};

// Per-command shadow of what the next draw/dispatch must see bound. Metal
// binds per encoder, so everything here is replayed whenever an encoder opens.
struct RIMTLBindingState {
  struct BufferSlot {
    void *obj;
    uint64_t offset;
  };
  BufferSlot buffers[RI_MTL_MAX_BUFFER_SLOTS];
  void *textures[RI_MTL_MAX_TEXTURE_SLOTS];
  void *samplers[RI_MTL_MAX_SAMPLER_SLOTS];
  uint32_t bufferDirty;
  uint64_t textureDirty;
  uint32_t samplerDirty;

  // Push bytes persist across pipeline changes (as Vulkan push constants do);
  // the slot they and gBindless land in belongs to the bound program, since
  // the reflection allocates indices per program.
  uint8_t push[RI_MTL_MAX_PUSH_BYTES];
  uint32_t pushSize;
  bool pushDirty;

  RIMTLBindlessState *bindless;
  bool bindlessDirty;
  uint32_t residencyEpoch; // encoderEpoch the residency was declared for

  const RIMTLPipelineEntry *render;
  RIMTLProgramState *renderProgram;
  bool renderDirty;
  RIMTLProgramState *computeProgram;
  bool computeDirty;
};

static int32_t ri_mtl_push_slot(const RIMTLProgramState *p) { return p ? p->pushSlot : -1; }
static int32_t ri_mtl_bindless_slot(const RIMTLProgramState *p) { return p ? p->bindlessSlot : -1; }


// metal-c's handle retain/release are plain -retain/-release sends, so any
// handle type serves for an untyped id.
static inline void ri_mtl_retain(void *obj) { mtlc_texture_retain(mtlc_texture_from_id(obj)); }
static inline void ri_mtl_release(void *obj) { mtlc_texture_release(mtlc_texture_from_id(obj)); }

// =============================================================================
// Binding state
// =============================================================================

RIMTLBindingState *RIMTL_CreateBindingState() {
  auto *s = new RIMTLBindingState();
  RIMTL_ResetBindingState(s);
  return s;
}

void RIMTL_DestroyBindingState(RIMTLBindingState *state) { delete state; }

void RIMTL_ResetBindingState(RIMTLBindingState *s) {
  if (!s)
    return;
  memset(s, 0, sizeof(*s));
  s->residencyEpoch = UINT32_MAX;
}

void RIMTL_InvalidateBindings(struct RICmd &cmd) {
  RIMTLBindingState *s = cmd.mtl.binding;
  if (!s)
    return;
  s->bufferDirty = 0;
  for (uint32_t i = 0; i < RI_MTL_MAX_BUFFER_SLOTS; ++i)
    if (s->buffers[i].obj)
      s->bufferDirty |= 1u << i;
  s->textureDirty = 0;
  for (uint32_t i = 0; i < RI_MTL_MAX_TEXTURE_SLOTS; ++i)
    if (s->textures[i])
      s->textureDirty |= 1ull << i;
  s->samplerDirty = 0;
  for (uint32_t i = 0; i < RI_MTL_MAX_SAMPLER_SLOTS; ++i)
    if (s->samplers[i])
      s->samplerDirty |= 1u << i;
  s->pushDirty = s->pushSize > 0;
  s->bindlessDirty = s->bindless != nullptr;
  s->renderDirty = s->render != nullptr;
  s->computeDirty = s->computeProgram != nullptr;
}

static void ri_mtl_bindless_lists(RIMTLBindlessState &b) {
  if (!b.listsDirty)
    return;
  b.readList.clear();
  b.writeList.clear();
  for (size_t i = 0; i < b.objects.size(); ++i) {
    if (!b.objects[i])
      continue;
    (b.writable[i] ? b.writeList : b.readList).push_back(b.objects[i]);
  }
  std::sort(b.readList.begin(), b.readList.end());
  b.readList.erase(std::unique(b.readList.begin(), b.readList.end()), b.readList.end());
  std::sort(b.writeList.begin(), b.writeList.end());
  b.writeList.erase(std::unique(b.writeList.begin(), b.writeList.end()), b.writeList.end());
  b.listsDirty = false;
}

static constexpr mtlc_uinteger RI_MTL_RW = MTLC_RESOURCE_USAGE_READ | MTLC_RESOURCE_USAGE_WRITE;

void RIMTL_FlushRenderBindings(struct RICmd &cmd) {
  RIMTLBindingState *s = cmd.mtl.binding;
  struct mtlc_render_command_encoder enc = cmd.mtl.render;
  if (!s || mtlc_render_command_encoder_is_nil(enc))
    return;
  if (s->renderDirty && s->render) {
    const RIMTLPipelineEntry &p = *s->render;
    mtlc_render_command_encoder_set_render_pipeline_state(enc, p.pso);
    if (!mtlc_depth_stencil_state_is_nil(p.depthStencil))
      mtlc_render_command_encoder_set_depth_stencil_state(enc, p.depthStencil);
    mtlc_render_command_encoder_set_cull_mode(enc, p.cull);
    mtlc_render_command_encoder_set_front_facing_winding(enc, p.winding);
    mtlc_render_command_encoder_set_triangle_fill_mode(enc, p.fill);
    if (p.depthBias)
      mtlc_render_command_encoder_set_depth_bias(enc, p.biasConstant, p.biasSlope, p.biasClamp);
    else
      mtlc_render_command_encoder_set_depth_bias(enc, 0.0f, 0.0f, 0.0f);
    mtlc_render_command_encoder_set_depth_clip_mode(
        enc, p.depthClamp ? MTLC_DEPTH_CLIP_MODE_CLAMP : MTLC_DEPTH_CLIP_MODE_CLIP);
    mtlc_render_command_encoder_set_stencil_reference_value(enc, p.stencilRef);
    cmd.mtl.primitiveType = (uint8_t)p.primitive;
    s->renderDirty = false;
  }
  for (uint32_t m = s->bufferDirty; m; m &= m - 1) {
    const uint32_t i = (uint32_t)__builtin_ctz(m);
    struct mtlc_buffer b = mtlc_buffer_from_id(s->buffers[i].obj);
    if (mtlc_buffer_is_nil(b))
      continue;
    mtlc_render_command_encoder_set_vertex_buffer(enc, b, s->buffers[i].offset, i);
    mtlc_render_command_encoder_set_fragment_buffer(enc, b, s->buffers[i].offset, i);
  }
  s->bufferDirty = 0;
  for (uint64_t m = s->textureDirty; m; m &= m - 1) {
    const uint32_t i = (uint32_t)__builtin_ctzll(m);
    struct mtlc_texture t = mtlc_texture_from_id(s->textures[i]);
    if (mtlc_texture_is_nil(t))
      continue;
    mtlc_render_command_encoder_set_vertex_texture(enc, t, i);
    mtlc_render_command_encoder_set_fragment_texture(enc, t, i);
  }
  s->textureDirty = 0;
  for (uint32_t m = s->samplerDirty; m; m &= m - 1) {
    const uint32_t i = (uint32_t)__builtin_ctz(m);
    struct mtlc_sampler_state smp = mtlc_sampler_state_from_id(s->samplers[i]);
    if (mtlc_sampler_state_is_nil(smp))
      continue;
    mtlc_render_command_encoder_set_vertex_sampler_state(enc, smp, i);
    mtlc_render_command_encoder_set_fragment_sampler_state(enc, smp, i);
  }
  s->samplerDirty = 0;
  const int32_t pushSlot = ri_mtl_push_slot(s->renderProgram);
  const int32_t bindlessSlot = ri_mtl_bindless_slot(s->renderProgram);
  if (s->pushDirty && pushSlot >= 0 && s->pushSize) {
    mtlc_render_command_encoder_set_vertex_bytes(enc, s->push, s->pushSize, (mtlc_uinteger)pushSlot);
    mtlc_render_command_encoder_set_fragment_bytes(enc, s->push, s->pushSize, (mtlc_uinteger)pushSlot);
    s->pushDirty = false;
  }
  if (s->bindless && bindlessSlot >= 0) {
    if (s->bindlessDirty) {
      mtlc_render_command_encoder_set_vertex_buffer(enc, s->bindless->argumentBuffer, 0,
                                                    (mtlc_uinteger)bindlessSlot);
      mtlc_render_command_encoder_set_fragment_buffer(enc, s->bindless->argumentBuffer, 0,
                                                      (mtlc_uinteger)bindlessSlot);
      s->bindlessDirty = false;
    }
    if (s->residencyEpoch != cmd.mtl.encoderEpoch) {
      RIMTLBindlessState &b = *s->bindless;
      ri_mtl_bindless_lists(b);
      const mtlc_uinteger stages = MTLC_RENDER_STAGE_VERTEX | MTLC_RENDER_STAGE_FRAGMENT;
      if (!b.readList.empty())
        mtlc_render_command_encoder_use_resources(enc, b.readList.data(), b.readList.size(),
                                                  MTLC_RESOURCE_USAGE_READ, stages);
      if (!b.writeList.empty())
        mtlc_render_command_encoder_use_resources(enc, b.writeList.data(), b.writeList.size(),
                                                  RI_MTL_RW, stages);
      const RIMTLResidency *r = cmd.mtl.device ? cmd.mtl.device->mtl.residency : nullptr;
      if (r && !r->objects.empty())
        mtlc_render_command_encoder_use_resources(enc, r->objects.data(), r->objects.size(),
                                                  MTLC_RESOURCE_USAGE_READ, stages);
      s->residencyEpoch = cmd.mtl.encoderEpoch;
    }
  }
}

void RIMTL_FlushComputeBindings(struct RICmd &cmd) {
  RIMTLBindingState *s = cmd.mtl.binding;
  struct mtlc_compute_command_encoder enc = cmd.mtl.compute;
  if (!s || mtlc_compute_command_encoder_is_nil(enc))
    return;
  if (s->computeDirty && s->computeProgram &&
      !mtlc_compute_pipeline_state_is_nil(s->computeProgram->compute)) {
    mtlc_compute_command_encoder_set_compute_pipeline_state(enc, s->computeProgram->compute);
    s->computeDirty = false;
  }
  for (uint32_t m = s->bufferDirty; m; m &= m - 1) {
    const uint32_t i = (uint32_t)__builtin_ctz(m);
    struct mtlc_buffer b = mtlc_buffer_from_id(s->buffers[i].obj);
    if (!mtlc_buffer_is_nil(b))
      mtlc_compute_command_encoder_set_buffer(enc, b, s->buffers[i].offset, i);
  }
  s->bufferDirty = 0;
  for (uint64_t m = s->textureDirty; m; m &= m - 1) {
    const uint32_t i = (uint32_t)__builtin_ctzll(m);
    struct mtlc_texture t = mtlc_texture_from_id(s->textures[i]);
    if (!mtlc_texture_is_nil(t))
      mtlc_compute_command_encoder_set_texture(enc, t, i);
  }
  s->textureDirty = 0;
  for (uint32_t m = s->samplerDirty; m; m &= m - 1) {
    const uint32_t i = (uint32_t)__builtin_ctz(m);
    struct mtlc_sampler_state smp = mtlc_sampler_state_from_id(s->samplers[i]);
    if (!mtlc_sampler_state_is_nil(smp))
      mtlc_compute_command_encoder_set_sampler_state(enc, smp, i);
  }
  s->samplerDirty = 0;
  const int32_t pushSlot = ri_mtl_push_slot(s->computeProgram);
  const int32_t bindlessSlot = ri_mtl_bindless_slot(s->computeProgram);
  if (s->pushDirty && pushSlot >= 0 && s->pushSize) {
    mtlc_compute_command_encoder_set_bytes(enc, s->push, s->pushSize, (mtlc_uinteger)pushSlot);
    s->pushDirty = false;
  }
  if (s->bindless && bindlessSlot >= 0) {
    if (s->bindlessDirty) {
      mtlc_compute_command_encoder_set_buffer(enc, s->bindless->argumentBuffer, 0,
                                              (mtlc_uinteger)bindlessSlot);
      s->bindlessDirty = false;
    }
    if (s->residencyEpoch != cmd.mtl.encoderEpoch) {
      RIMTLBindlessState &b = *s->bindless;
      ri_mtl_bindless_lists(b);
      if (!b.readList.empty())
        mtlc_compute_command_encoder_use_resources(enc, b.readList.data(), b.readList.size(),
                                                   MTLC_RESOURCE_USAGE_READ);
      if (!b.writeList.empty())
        mtlc_compute_command_encoder_use_resources(enc, b.writeList.data(), b.writeList.size(),
                                                   RI_MTL_RW);
      const RIMTLResidency *r = cmd.mtl.device ? cmd.mtl.device->mtl.residency : nullptr;
      if (r && !r->objects.empty())
        mtlc_compute_command_encoder_use_resources(enc, r->objects.data(), r->objects.size(),
                                                   MTLC_RESOURCE_USAGE_READ);
      s->residencyEpoch = cmd.mtl.encoderEpoch;
    }
  }
}

// =============================================================================
// Programs
// =============================================================================

static const rapidjson::Value *ri_mtl_member(const rapidjson::Value &v, const char *name) {
  return v.IsObject() && v.HasMember(name) ? &v[name] : nullptr;
}

static bool ri_mtl_parse_reflection(RIMTLProgramState &p, const std::string &json,
                                    const char *entry, bool wantThreads) {
  rapidjson::Document doc;
  doc.Parse(json.data(), json.size());
  if (doc.HasParseError() || !doc.IsObject())
    return false;
  if (const rapidjson::Value *params = ri_mtl_member(doc, "parameters"); params && params->IsArray()) {
    for (const auto &param : params->GetArray()) {
      const rapidjson::Value *name = ri_mtl_member(param, "name");
      const rapidjson::Value *binding = ri_mtl_member(param, "binding");
      const rapidjson::Value *type = ri_mtl_member(param, "type");
      if (!name || !name->IsString() || !binding || !type)
        continue;
      const rapidjson::Value *kind = ri_mtl_member(*binding, "kind");
      const rapidjson::Value *index = ri_mtl_member(*binding, "index");
      if (!kind || !kind->IsString() || !index || !index->IsUint())
        continue;
      std::string n = name->GetString();
      const std::string k = kind->GetString();
      const rapidjson::Value *typeKind = ri_mtl_member(*type, "kind");
      const std::string tk = typeKind && typeKind->IsString() ? typeKind->GetString() : "";
      // Module-wide indices repeat across every entry of a file; first wins.
      if (std::any_of(p.slots.begin(), p.slots.end(),
                      [&](const RIMTLSlot &s) { return s.name == n; }) ||
          (n == "gPushConstants" && p.pushSlot >= 0) || (n == "gBindless" && p.bindlessSlot >= 0))
        continue;
      if (n == "gPushConstants") {
        p.pushSlot = (int32_t)index->GetUint();
        if (const rapidjson::Value *evl = ri_mtl_member(*type, "elementVarLayout"))
          if (const rapidjson::Value *b = ri_mtl_member(*evl, "binding"))
            if (const rapidjson::Value *size = ri_mtl_member(*b, "size"); size && size->IsUint())
              p.pushSize = size->GetUint();
        continue;
      }
      if (tk == "parameterBlock" && n == "gBindless") {
        p.bindlessSlot = (int32_t)index->GetUint();
        if (const rapidjson::Value *evl = ri_mtl_member(*type, "elementVarLayout"))
          if (const rapidjson::Value *t = ri_mtl_member(*evl, "type"))
            if (const rapidjson::Value *fields = ri_mtl_member(*t, "fields"); fields && fields->IsArray())
              for (const auto &f : fields->GetArray())
                if (const rapidjson::Value *b = ri_mtl_member(f, "binding"))
                  if (const rapidjson::Value *off = ri_mtl_member(*b, "offset"); off && off->IsUint())
                    p.bindlessOffsets.push_back(off->GetUint());
        continue;
      }
      RIMTLSlot slot;
      // PerFrame/resource.slang declares the per-frame block as a one-element
      // StructuredBuffer `gPerFrameBuffer` under METAL (with a `gPerFrame`
      // property over element 0). The host binds it as "gPerFrame", so the
      // slot answers to that name.
      if (n == "gPerFrameBuffer")
        n = "gPerFrame";
      slot.name = n;
      slot.hash = hash_data(HASH_INITIAL_VALUE, n.c_str(), n.size());
      slot.index = index->GetUint();
      const rapidjson::Value *access = ri_mtl_member(*type, "access");
      slot.readWrite = access && access->IsString() && strcmp(access->GetString(), "readWrite") == 0;
      if (k == "constantBuffer")
        slot.kind = RI_MTL_SLOT_BUFFER;
      else if (k == "shaderResource" || k == "unorderedAccess")
        slot.kind = RI_MTL_SLOT_TEXTURE;
      else if (k == "samplerState")
        slot.kind = RI_MTL_SLOT_SAMPLER;
      else
        continue;
      p.slots.push_back(std::move(slot));
    }
  }
  if (wantThreads) {
    if (const rapidjson::Value *eps = ri_mtl_member(doc, "entryPoints"); eps && eps->IsArray()) {
      for (const auto &ep : eps->GetArray()) {
        const rapidjson::Value *name = ri_mtl_member(ep, "name");
        if (!name || !name->IsString() || (entry && strcmp(name->GetString(), entry) != 0))
          continue;
        if (const rapidjson::Value *tg = ri_mtl_member(ep, "threadGroupSize");
            tg && tg->IsArray() && tg->Size() == 3)
          for (uint32_t i = 0; i < 3; ++i)
            p.threads[i] = (*tg)[i].IsUint() ? std::max(1u, (*tg)[i].GetUint()) : 1u;
      }
    }
  }
  return true;
}

// Libraries are cached by source content: several programs load the same
// .metal file for different stages or variants, and runtime MSL compilation is
// the expensive part of program creation.
struct RIMTLLibraryCache {
  std::mutex lock;
  std::unordered_map<hash_t, struct mtlc_library> libraries;
};
static RIMTLLibraryCache &ri_mtl_library_cache() {
  static RIMTLLibraryCache cache;
  return cache;
}

static struct mtlc_library ri_mtl_library(RIDevice &device, const char *source, size_t size,
                                          const char *debugName) {
  const hash_t key = hash_data(HASH_INITIAL_VALUE, source, size);
  RIMTLLibraryCache &cache = ri_mtl_library_cache();
  {
    std::lock_guard<std::mutex> guard(cache.lock);
    auto it = cache.libraries.find(key);
    if (it != cache.libraries.end())
      return it->second;
  }
  RIMTLAutoreleasePool pool;
  struct mtlc_compile_options options = mtlc_compile_options_init();
  mtlc_compile_options_set_language_version(options, MTLC_LANGUAGE_VERSION_3_1);
  struct ns_error err = ns_error_from_id(nullptr);
  struct mtlc_library lib = mtlc_device_new_library_with_source(
      device.mtl.device, ns_string_from_utf8_slice(source, size), options, &err);
  mtlc_compile_options_release(options);
  if (mtlc_library_is_nil(lib)) {
    hpl::Error("RI MTL: MSL compile failed for '%s': %s\n", debugName ? debugName : "<program>",
               ns_error_is_nil(err) ? "unknown error"
                                    : ns_string_utf8(ns_error_localized_description(err)));
    return lib;
  }
  std::lock_guard<std::mutex> guard(cache.lock);
  auto [it, inserted] = cache.libraries.emplace(key, lib);
  if (!inserted) {
    mtlc_library_release(lib);
    return it->second;
  }
  return lib;
}

RIMTLProgramState *RIMTL_ProgramCreate(struct RIDevice &device, const RIMTLProgramStage *stages,
                                       size_t stageCount, const char *debugName) {
  auto state = std::make_unique<RIMTLProgramState>();
  state->debugName = debugName ? debugName : "<unnamed program>";
  RIMTLAutoreleasePool pool;
  for (size_t i = 0; i < stageCount; ++i) {
    const RIMTLProgramStage &st = stages[i];
    if (st.stage >= hpl::RIProgram::PROGRAM_STAGES_MAX)
      continue;
    if (st.stage != hpl::RIProgram::PROGRAM_STAGE_VERTEX &&
        st.stage != hpl::RIProgram::PROGRAM_STAGE_FRAGMENT &&
        st.stage != hpl::RIProgram::PROGRAM_STAGE_COMPUTE) {
      hpl::FatalError("RI MTL: program '%s' uses a ray-tracing stage, which Metal "
                      "does not support\n",
                      state->debugName.c_str());
      return nullptr;
    }
    struct mtlc_library lib = ri_mtl_library(device, st.source, st.sourceSize, debugName);
    if (mtlc_library_is_nil(lib))
      hpl::FatalError("RI MTL: could not build the MSL library for '%s'\n",
                      state->debugName.c_str());
    // slangc renames entries that collide with MSL reserved names (a literal
    // `main` becomes `main_0`), so fall back to the suffixed spelling.
    const char *entry = st.entryPoint && *st.entryPoint ? st.entryPoint : "main";
    std::string fn = entry;
    state->functions[st.stage] = mtlc_library_new_function(lib, ri_mtl_str(fn.c_str()));
    if (mtlc_function_is_nil(state->functions[st.stage])) {
      fn += "_0";
      state->functions[st.stage] = mtlc_library_new_function(lib, ri_mtl_str(fn.c_str()));
    }
    if (mtlc_function_is_nil(state->functions[st.stage]))
      hpl::FatalError("RI MTL: program '%s' has no function '%s'\n", state->debugName.c_str(),
                      fn.c_str());
    if (!st.reflectionJson ||
        !ri_mtl_parse_reflection(*state, *st.reflectionJson, entry,
                                 st.stage == hpl::RIProgram::PROGRAM_STAGE_COMPUTE))
      hpl::FatalError("RI MTL: program '%s' has unusable reflection for '%s'\n",
                      state->debugName.c_str(), entry);
  }
  for (const RIMTLSlot &s : state->slots) {
    const uint32_t limit = s.kind == RI_MTL_SLOT_BUFFER    ? RI_MTL_MAX_BUFFER_SLOTS
                           : s.kind == RI_MTL_SLOT_TEXTURE ? RI_MTL_MAX_TEXTURE_SLOTS
                                                           : RI_MTL_MAX_SAMPLER_SLOTS;
    if (s.index >= limit)
      hpl::FatalError("RI MTL: program '%s' binds '%s' at slot %u, past the backend's "
                      "budget of %u\n",
                      state->debugName.c_str(), s.name.c_str(), s.index, limit);
  }
  if (state->pushSlot >= (int32_t)RI_MTL_MAX_BUFFER_SLOTS ||
      state->bindlessSlot >= (int32_t)RI_MTL_MAX_BUFFER_SLOTS)
    hpl::FatalError("RI MTL: program '%s' places push constants or gBindless past "
                    "buffer slot %u\n",
                    state->debugName.c_str(), RI_MTL_MAX_BUFFER_SLOTS);
  return state.release();
}

void RIMTL_ProgramDestroy(struct RIDevice &device, RIMTLProgramState *p) {
  (void)device;
  if (!p)
    return;
  for (auto &fn : p->functions)
    if (!mtlc_function_is_nil(fn))
      mtlc_function_release(fn);
  for (auto &[key, entry] : p->pipelines) {
    if (!mtlc_render_pipeline_state_is_nil(entry.pso))
      mtlc_render_pipeline_state_release(entry.pso);
    if (!mtlc_depth_stencil_state_is_nil(entry.depthStencil))
      mtlc_depth_stencil_state_release(entry.depthStencil);
  }
  if (!mtlc_compute_pipeline_state_is_nil(p->compute))
    mtlc_compute_pipeline_state_release(p->compute);
  delete p;
}

static struct mtlc_stencil_descriptor ri_mtl_stencil(const hpl::RIStencilFaceDesc &f) {
  struct mtlc_stencil_descriptor d = mtlc_stencil_descriptor_init();
  mtlc_stencil_descriptor_set_stencil_compare_function(d, ri_mtl_RICompareFuncToMTL(f.compareFunc));
  mtlc_stencil_descriptor_set_stencil_failure_operation(d, ri_mtl_RIStencilOpToMTL(f.failOp));
  mtlc_stencil_descriptor_set_depth_failure_operation(d, ri_mtl_RIStencilOpToMTL(f.depthFailOp));
  mtlc_stencil_descriptor_set_depth_stencil_pass_operation(d, ri_mtl_RIStencilOpToMTL(f.passOp));
  mtlc_stencil_descriptor_set_read_mask(d, f.compareMask);
  mtlc_stencil_descriptor_set_write_mask(d, f.writeMask);
  return d;
}

static bool ri_mtl_build_pipeline(RIDevice &device, RIMTLProgramState &p, const RICmd &cmd,
                                  const char *debugName, const hpl::RIGraphicsPipelineDesc &desc,
                                  RIMTLPipelineEntry &out) {
  RIMTLAutoreleasePool pool;
  struct mtlc_render_pipeline_descriptor pd = mtlc_render_pipeline_descriptor_init();
  mtlc_render_pipeline_descriptor_set_label(pd, ri_mtl_str(debugName ? debugName : p.debugName.c_str()));
  mtlc_render_pipeline_descriptor_set_vertex_function(pd, p.functions[hpl::RIProgram::PROGRAM_STAGE_VERTEX]);
  if (!mtlc_function_is_nil(p.functions[hpl::RIProgram::PROGRAM_STAGE_FRAGMENT]))
    mtlc_render_pipeline_descriptor_set_fragment_function(
        pd, p.functions[hpl::RIProgram::PROGRAM_STAGE_FRAGMENT]);

  if (desc.vertexInput.attributeCount) {
    struct mtlc_vertex_descriptor vd = mtlc_vertex_descriptor_new();
    struct mtlc_vertex_attribute_descriptor_array attrs = mtlc_vertex_descriptor_attributes(vd);
    struct mtlc_vertex_buffer_layout_descriptor_array layouts = mtlc_vertex_descriptor_layouts(vd);
    for (uint32_t i = 0; i < desc.vertexInput.attributeCount; ++i) {
      const hpl::RIVertexAttributeDesc &a = desc.vertexInput.attributes[i];
      struct mtlc_vertex_attribute_descriptor ad =
          mtlc_vertex_attribute_descriptor_array_object(attrs, a.location);
      mtlc_vertex_attribute_descriptor_set_format(ad, RIFormatToMTLVertexFormat(a.format));
      mtlc_vertex_attribute_descriptor_set_offset(ad, a.offset);
      mtlc_vertex_attribute_descriptor_set_buffer_index(ad, RI_MTL_VERTEX_BUFFER_BASE + a.binding);
    }
    // Metal rejects a buffer layout no attribute reads (Vulkan allows it).
    uint64_t usedBindings = 0;
    for (uint32_t i = 0; i < desc.vertexInput.attributeCount; ++i)
      usedBindings |= 1ull << (desc.vertexInput.attributes[i].binding & 63u);
    for (uint32_t i = 0; i < desc.vertexInput.bindingCount; ++i) {
      const hpl::RIVertexBindingDesc &b = desc.vertexInput.bindings[i];
      if (!(usedBindings & (1ull << (b.binding & 63u))))
        continue;
      struct mtlc_vertex_buffer_layout_descriptor ld = mtlc_vertex_buffer_layout_descriptor_array_object(
          layouts, RI_MTL_VERTEX_BUFFER_BASE + b.binding);
      mtlc_vertex_buffer_layout_descriptor_set_stride(ld, b.stride);
      mtlc_vertex_buffer_layout_descriptor_set_step_function(ld, ri_mtl_RIVertexInputRateToMTL(b.inputRate));
      mtlc_vertex_buffer_layout_descriptor_set_step_rate(ld, 1);
    }
    mtlc_render_pipeline_descriptor_set_vertex_descriptor(pd, vd);
  }

  // The pipeline's attachment formats must match the open render pass
  // exactly, so prefer what beginRendering recorded over the desc.
  const bool inPass = !mtlc_render_command_encoder_is_nil(cmd.mtl.render);
  struct mtlc_render_pipeline_color_attachment_descriptor_array colors =
      mtlc_render_pipeline_descriptor_color_attachments(pd);
  const uint32_t colorCount = inPass ? cmd.mtl.colorCount
                                     : std::min<uint32_t>(desc.renderTarget.colorCount,
                                                          RI_MTL_MAX_COLOR_ATTACHMENTS);
  for (uint32_t i = 0; i < colorCount; ++i) {
    const enum mtlc_pixel_format fmt =
        inPass ? (enum mtlc_pixel_format)cmd.mtl.colorFormats[i]
               : RIFormatToMTL(desc.renderTarget.colorFormats[i]);
    if (fmt == MTLC_PIXEL_FORMAT_INVALID)
      continue;
    struct mtlc_render_pipeline_color_attachment_descriptor ca =
        mtlc_render_pipeline_color_attachment_descriptor_array_object(colors, i);
    mtlc_render_pipeline_color_attachment_descriptor_set_pixel_format(ca, fmt);
    const hpl::RIBlendAttachmentDesc &bl =
        desc.blend[i < desc.blendCount ? i : (desc.blendCount ? desc.blendCount - 1 : 0)];
    const bool haveBlend = desc.blendCount > 0;
    mtlc_render_pipeline_color_attachment_descriptor_set_blending_enabled(ca, haveBlend && bl.blendEnable);
    if (haveBlend) {
      mtlc_render_pipeline_color_attachment_descriptor_set_rgb_blend_factors(
          ca, ri_mtl_RIBlendFactorToMTL(bl.srcColor), ri_mtl_RIBlendFactorToMTL(bl.dstColor));
      mtlc_render_pipeline_color_attachment_descriptor_set_alpha_blend_factors(
          ca, ri_mtl_RIBlendFactorToMTL(bl.srcAlpha), ri_mtl_RIBlendFactorToMTL(bl.dstAlpha));
      mtlc_render_pipeline_color_attachment_descriptor_set_blend_operations(
          ca, ri_mtl_RIBlendOpToMTL(bl.colorOp), ri_mtl_RIBlendOpToMTL(bl.alphaOp));
      mtlc_render_pipeline_color_attachment_descriptor_set_write_mask(
          ca, ri_mtl_RIColorWriteMaskToMTL(bl.writeMask));
    }
  }
  enum mtlc_pixel_format depthFmt = MTLC_PIXEL_FORMAT_INVALID, stencilFmt = MTLC_PIXEL_FORMAT_INVALID;
  if (inPass) {
    depthFmt = (enum mtlc_pixel_format)cmd.mtl.depthFormat;
    stencilFmt = (enum mtlc_pixel_format)cmd.mtl.stencilFormat;
  } else {
    const enum mtlc_pixel_format d = RIFormatToMTL(desc.renderTarget.depthFormat);
    const enum mtlc_pixel_format s = RIFormatToMTL(desc.renderTarget.stencilFormat);
    if (RIMTL_FormatHasDepth(d))
      depthFmt = d;
    if (RIMTL_FormatHasStencil(d))
      stencilFmt = d;
    else if (RIMTL_FormatHasStencil(s))
      stencilFmt = s;
  }
  mtlc_render_pipeline_descriptor_set_depth_attachment_pixel_format(pd, depthFmt);
  mtlc_render_pipeline_descriptor_set_stencil_attachment_pixel_format(pd, stencilFmt);
  const uint32_t samples = inPass ? std::max<uint32_t>(1, cmd.mtl.sampleCount)
                                  : std::max<uint32_t>(1, desc.sampleCount);
  mtlc_render_pipeline_descriptor_set_raster_sample_count(pd, samples);
  mtlc_render_pipeline_descriptor_set_alpha_to_coverage_enabled(pd, desc.alphaToCoverage);
  mtlc_render_pipeline_descriptor_set_input_primitive_topology(pd, ri_mtl_RITopologyClassToMTL(desc.topology));
  // Metal cannot cull both faces; drop rasterization instead, which renders
  // the same nothing.
  const bool cullAll = desc.raster.cullMode == RI_CULL_MODE_BOTH;
  if (cullAll)
    mtlc_render_pipeline_descriptor_set_rasterization_enabled(pd, false);

  struct ns_error err = ns_error_from_id(nullptr);
  out.pso = mtlc_device_new_render_pipeline_state(device.mtl.device, pd, &err);
  mtlc_render_pipeline_descriptor_release(pd);
  if (mtlc_render_pipeline_state_is_nil(out.pso)) {
    hpl::Error("RI MTL: render pipeline '%s' failed: %s\n", debugName ? debugName : p.debugName.c_str(),
               ns_error_is_nil(err) ? "unknown error"
                                    : ns_string_utf8(ns_error_localized_description(err)));
    return false;
  }

  if (depthFmt != MTLC_PIXEL_FORMAT_INVALID || stencilFmt != MTLC_PIXEL_FORMAT_INVALID) {
    const hpl::RIDepthStencilDesc &ds = desc.depthStencil;
    struct mtlc_depth_stencil_descriptor dd = mtlc_depth_stencil_descriptor_init();
    mtlc_depth_stencil_descriptor_set_depth_compare_function(
        dd, ds.depthTest ? ri_mtl_RICompareFuncToMTL(ds.depthCompare) : MTLC_COMPARE_FUNCTION_ALWAYS);
    // As in Vulkan, writes only happen when the test is enabled.
    mtlc_depth_stencil_descriptor_set_depth_write_enabled(dd, ds.depthTest && ds.depthWrite);
    if (ds.stencilTest && stencilFmt != MTLC_PIXEL_FORMAT_INVALID) {
      struct mtlc_stencil_descriptor front = ri_mtl_stencil(ds.front);
      struct mtlc_stencil_descriptor back = ri_mtl_stencil(ds.back);
      mtlc_depth_stencil_descriptor_set_front_face_stencil(dd, front);
      mtlc_depth_stencil_descriptor_set_back_face_stencil(dd, back);
      mtlc_stencil_descriptor_release(front);
      mtlc_stencil_descriptor_release(back);
    }
    out.depthStencil = mtlc_device_new_depth_stencil_state(device.mtl.device, dd);
    mtlc_depth_stencil_descriptor_release(dd);
  }
  out.primitive = ri_mtl_RITopologyToMTL(desc.topology);
  out.cull = cullAll ? MTLC_CULL_MODE_NONE : ri_mtl_RICullModeToMTL(desc.raster.cullMode);
  out.winding = ri_mtl_RIFrontFaceToMTL(desc.raster.frontFace);
  out.fill = ri_mtl_RIPolygonModeToMTL(desc.raster.polygonMode);
  out.depthBias = desc.raster.depthBiasEnable;
  out.biasConstant = desc.raster.depthBiasConstant;
  out.biasSlope = desc.raster.depthBiasSlope;
  out.biasClamp = desc.raster.depthBiasClamp;
  out.depthClamp = desc.raster.depthClamp;
  out.stencilRef = desc.depthStencil.stencilReference;
  return true;
}

void RIMTL_ProgramBindPipeline(struct RIDevice &device, RIMTLProgramState *p, struct RICmd &cmd,
                               hash_t cacheKey, const char *debugName,
                               const hpl::RIGraphicsPipelineDesc &desc) {
  if (!p || !cmd.mtl.binding)
    return;
  // Attachment formats come from the open pass, so they join the key.
  hash_t key = cacheKey;
  key = hash_data(key, cmd.mtl.colorFormats, sizeof(uint32_t) * cmd.mtl.colorCount);
  key = hash_u64(hash_u64(hash_u64(key, cmd.mtl.depthFormat), cmd.mtl.stencilFormat),
                 ((uint64_t)cmd.mtl.colorCount << 8) | cmd.mtl.sampleCount);
  auto it = p->pipelines.find(key);
  if (it == p->pipelines.end()) {
    RIMTLPipelineEntry entry;
    if (!ri_mtl_build_pipeline(device, *p, cmd, debugName, desc, entry))
      return;
    it = p->pipelines.emplace(key, entry).first;
  }
  RIMTLBindingState *s = cmd.mtl.binding;
  s->render = &it->second;
  s->renderDirty = true;
  if (s->renderProgram != p) {
    // Slot indices move with the program; replay into the new ones.
    s->renderProgram = p;
    s->pushDirty = s->pushSize > 0;
    s->bindlessDirty = s->bindless != nullptr;
  }
  cmd.mtl.primitiveType = (uint8_t)it->second.primitive;
}

void RIMTL_ProgramBindComputePipeline(struct RIDevice &device, RIMTLProgramState *p,
                                      struct RICmd &cmd, const char *debugName) {
  if (!p || !cmd.mtl.binding)
    return;
  if (mtlc_compute_pipeline_state_is_nil(p->compute) && !p->computeFailed) {
    RIMTLAutoreleasePool pool;
    struct ns_error err = ns_error_from_id(nullptr);
    p->compute = mtlc_device_new_compute_pipeline_state(
        device.mtl.device, p->functions[hpl::RIProgram::PROGRAM_STAGE_COMPUTE], &err);
    if (mtlc_compute_pipeline_state_is_nil(p->compute)) {
      p->computeFailed = true;
      hpl::Error("RI MTL: compute pipeline '%s' failed: %s\n",
                 debugName ? debugName : p->debugName.c_str(),
                 ns_error_is_nil(err) ? "unknown error"
                                      : ns_string_utf8(ns_error_localized_description(err)));
      return;
    }
  }
  RIMTLBindingState *s = cmd.mtl.binding;
  if (s->computeProgram != p) {
    s->pushDirty = s->pushSize > 0;
    s->bindlessDirty = s->bindless != nullptr;
  }
  s->computeProgram = p;
  s->computeDirty = true;
  for (int i = 0; i < 3; ++i)
    cmd.mtl.threadsPerThreadgroup[i] = p->threads[i];
}

bool RIMTL_ProgramBindDescriptor(RIMTLProgramState *p, struct RICmd &cmd, hash_t nameHash,
                                 const struct RIDescriptor &d) {
  RIMTLBindingState *s = cmd.mtl.binding;
  if (!p || !s)
    return false;
  const RIMTLSlot *slot = nullptr;
  for (const RIMTLSlot &candidate : p->slots)
    if (candidate.hash == nameHash) {
      slot = &candidate;
      break;
    }
  if (!slot)
    return false;
  switch (slot->kind) {
  case RI_MTL_SLOT_BUFFER: {
    void *buffer = (d.type == RI_DESCRIPTOR_TYPE_UNIFORM_BUFFER ||
                    d.type == RI_DESCRIPTOR_TYPE_STORAGE_BUFFER)
                       ? d.payload.buffer.mtlBuffer
                       : nullptr;
    if (!buffer)
      return true;
    s->buffers[slot->index] = {buffer, d.payload.buffer.offset};
    s->bufferDirty |= 1u << slot->index;
    return true;
  }
  case RI_MTL_SLOT_TEXTURE:
    if (d.type != RI_DESCRIPTOR_TYPE_SAMPLED_IMAGE && d.type != RI_DESCRIPTOR_TYPE_STORAGE_IMAGE)
      return true;
    s->textures[slot->index] = d.payload.texture.mtlTexture;
    s->textureDirty |= 1ull << slot->index;
    return true;
  case RI_MTL_SLOT_SAMPLER:
    if (d.type != RI_DESCRIPTOR_TYPE_SAMPLER)
      return true;
    s->samplers[slot->index] = d.payload.sampler.mtlSampler;
    s->samplerDirty |= 1u << slot->index;
    return true;
  }
  return false;
}

void RIMTL_ProgramSetPushConstants(RIMTLProgramState *p, struct RICmd &cmd, uint32_t offset,
                                   uint32_t size, const void *data) {
  RIMTLBindingState *s = cmd.mtl.binding;
  if (!p || !s || !size || p->pushSlot < 0)
    return;
  if (offset + size > RI_MTL_MAX_PUSH_BYTES) {
    assert(false && "push constants beyond the set*Bytes limit");
    return;
  }
  memcpy(s->push + offset, data, size);
  // MSL lays the block out naturally (16-byte rounded); hand over at least
  // that many bytes, zero-padded.
  const uint32_t reflected = (p->pushSize + 15u) & ~15u;
  s->pushSize = std::max(s->pushSize, std::max(reflected, (offset + size + 15u) & ~15u));
  s->pushDirty = true;
}

void RIMTL_SetPushConstants(struct RICmd &cmd, hpl::RIProgram &program, uint32_t offset,
                            uint32_t size, const void *data) {
  RIMTL_ProgramSetPushConstants(program.getMTLState(), cmd, offset, size, data);
}

bool RIMTL_ProgramBindBindless(RIMTLProgramState *p, struct RICmd &cmd, RIMTLBindlessState *b) {
  RIMTLBindingState *s = cmd.mtl.binding;
  if (!p || !s || !b)
    return false;
  if (p->bindlessSlot < 0)
    return true; // this program does not read set 0
  if (!p->bindlessChecked) {
    p->bindlessChecked = true;
    bool match = p->bindlessOffsets.size() == b->ranges.size();
    for (size_t i = 0; match && i < b->ranges.size(); ++i)
      match = p->bindlessOffsets[i] == b->ranges[i].offset;
    if (!match)
      hpl::Error("RI MTL: program '%s' expects a gBindless layout that differs from the "
                 "bindless set (%zu vs %zu members); shader and host bindings are out of "
                 "step\n",
                 p->debugName.c_str(), p->bindlessOffsets.size(), b->ranges.size());
  }
  if (s->bindless != b) {
    s->bindless = b;
    s->bindlessDirty = true;
  }
  return true;
}

// =============================================================================
// Bindless argument buffer
// =============================================================================

// VkDescriptorType values used by the engine's set-0 layout.
static constexpr uint32_t RI_VK_SAMPLER = 0, RI_VK_SAMPLED_IMAGE = 2, RI_VK_STORAGE_IMAGE = 3,
                          RI_VK_UNIFORM_BUFFER = 6, RI_VK_STORAGE_BUFFER = 7,
                          RI_VK_ACCELERATION_STRUCTURE = 1000150000;

RIMTLBindlessState *RIMTL_BindlessCreate(struct RIDevice &device,
                                         const RIMTLBindlessBinding *bindings, size_t count) {
  auto state = std::make_unique<RIMTLBindlessState>();
  std::vector<RIMTLBindlessBinding> sorted(bindings, bindings + count);
  std::sort(sorted.begin(), sorted.end(),
            [](const RIMTLBindlessBinding &a, const RIMTLBindlessBinding &b) {
              return a.binding < b.binding;
            });
  uint32_t offset = 0, elements = 0;
  for (const RIMTLBindlessBinding &b : sorted) {
    // Ray-tracing members are compiled out of the Metal shaders.
    if (b.descriptorType == RI_VK_ACCELERATION_STRUCTURE)
      continue;
    const uint32_t n = std::max(1u, b.descriptorCount);
    state->ranges.push_back({b.binding, offset, n, b.descriptorType, elements});
    offset += n * 8u;
    elements += n;
  }
  state->size = std::max(offset, 16u);
  state->objects.assign(elements, nullptr);
  state->writable.assign(elements, 0);
  RIMTLAutoreleasePool pool;
  state->argumentBuffer =
      mtlc_device_new_buffer(device.mtl.device, state->size, MTLC_RESOURCE_STORAGE_MODE_SHARED);
  if (mtlc_buffer_is_nil(state->argumentBuffer)) {
    hpl::Error("RI MTL: could not allocate the %u-byte bindless argument buffer\n", state->size);
    return nullptr;
  }
  mtlc_buffer_set_label(state->argumentBuffer, ri_mtl_str("RI bindless argument buffer"));
  state->cpu = (uint8_t *)mtlc_buffer_contents(state->argumentBuffer);
  memset(state->cpu, 0, state->size);
  hpl::Log("RI MTL: bindless argument buffer %u bytes, %zu members\n", state->size,
           state->ranges.size());
  return state.release();
}

void RIMTL_BindlessDestroy(struct RIDevice &device, RIMTLBindlessState *state) {
  (void)device;
  if (!state)
    return;
  for (void *object : state->objects)
    if (object)
      ri_mtl_release(object);
  if (!mtlc_buffer_is_nil(state->argumentBuffer))
    mtlc_buffer_release(state->argumentBuffer);
  delete state;
}

bool RIMTL_BindlessWrite(struct RIDevice &device, RIMTLBindlessState *state, uint32_t binding,
                         uint32_t arrayElement, const struct RIDescriptor &d, bool validateOnly) {
  if (!state)
    return false;
  const RIMTLBindlessState::Range *range = nullptr;
  for (const auto &r : state->ranges)
    if (r.binding == binding) {
      range = &r;
      break;
    }
  if (!range || arrayElement >= range->count)
    return false;
  uint64_t value = 0;
  void *object = nullptr;
  bool writable = false;
  if (!d.isEmpty()) {
    switch (range->type) {
    case RI_VK_SAMPLED_IMAGE:
    case RI_VK_STORAGE_IMAGE: {
      if (d.type != RI_DESCRIPTOR_TYPE_SAMPLED_IMAGE && d.type != RI_DESCRIPTOR_TYPE_STORAGE_IMAGE)
        return false;
      object = d.payload.texture.mtlTexture;
      if (!object)
        return false;
      if (!validateOnly)
        value = mtlc_texture_gpu_resource_id(mtlc_texture_from_id(object)).impl;
      writable = range->type == RI_VK_STORAGE_IMAGE;
      break;
    }
    case RI_VK_SAMPLER: {
      if (d.type != RI_DESCRIPTOR_TYPE_SAMPLER || !d.payload.sampler.mtlSampler)
        return false;
      if (!validateOnly)
        value = mtlc_sampler_state_gpu_resource_id(mtlc_sampler_state_from_id(d.payload.sampler.mtlSampler)).impl;
      break; // samplers need no residency
    }
    case RI_VK_UNIFORM_BUFFER:
    case RI_VK_STORAGE_BUFFER: {
      if ((d.type != RI_DESCRIPTOR_TYPE_UNIFORM_BUFFER && d.type != RI_DESCRIPTOR_TYPE_STORAGE_BUFFER) ||
          !d.payload.buffer.mtlBuffer || !d.payload.buffer.mtlGpuAddress)
        return false;
      object = d.payload.buffer.mtlBuffer;
      value = d.payload.buffer.mtlGpuAddress + d.payload.buffer.offset;
      writable = range->type == RI_VK_STORAGE_BUFFER;
      break;
    }
    default:
      return false;
    }
  }
  if (validateOnly)
    return true;
  memcpy(state->cpu + range->offset + (size_t)arrayElement * 8u, &value, sizeof(value));
  const uint32_t idx = range->first + arrayElement;
  if (state->objects[idx] != object || state->writable[idx] != (uint8_t)writable) {
    // The set owns a reference to everything it names. Engine code may free
    // a texture before retiring its bindless slot -- harmless on Vulkan, but
    // useResources would touch the dead object here.
    if (object != state->objects[idx]) {
      if (object)
        ri_mtl_retain(object);
      if (state->objects[idx])
        ri_mtl_release(state->objects[idx]);
    }
    state->objects[idx] = object;
    state->writable[idx] = (uint8_t)writable;
    state->listsDirty = true;
  }
  (void)device;
  return true;
}

#endif // DEVICE_IMPL_MTL
