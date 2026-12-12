#pragma once

// Private helpers shared by the RIMTL*.cpp translation units.
#include "graphics/RIDevice.h"
#include "graphics/RIMTL.h"

#include "graphics/RIPipelineDesc.h"
#include "system/Hasher.h"

#include <string>
#include <unordered_map>
#include <vector>

#if DEVICE_IMPL_MTL

// Scoped autorelease pool. Metal hands out autoreleased objects (command
// buffers, encoders, descriptors, NSStrings, drawables), and nothing in the
// engine's frame loop drains a pool on its behalf, so every backend entry point
// that creates one wraps itself in this and retains whatever must outlive it.
struct RIMTLAutoreleasePool {
  RIMTLAutoreleasePool() : pool(mtlc_autorelease_pool_push()) {}
  ~RIMTLAutoreleasePool() { mtlc_autorelease_pool_pop(pool); }
  RIMTLAutoreleasePool(const RIMTLAutoreleasePool &) = delete;
  RIMTLAutoreleasePool &operator=(const RIMTLAutoreleasePool &) = delete;
  void *pool;
};

// Autoreleased NSString; only valid inside an RIMTLAutoreleasePool scope.
static inline struct ns_string ri_mtl_str(const char *s) {
  return ns_string_from_utf8(s ? s : "");
}

static inline uint32_t ri_mtl_max_u32(uint32_t a, uint32_t b) { return a > b ? a : b; }
static inline uint32_t ri_mtl_min_u32(uint32_t a, uint32_t b) { return a < b ? a : b; }

// Device-wide set of buffers reachable through raw gpuAddress pointers. The
// flat `objects` array is rebuilt lazily so encoders can hand it straight to
// useResources.
struct RIMTLResidency {
  std::unordered_map<void *, uint32_t> index; // obj -> position in objects
  std::vector<void *> objects;
};
void RIMTL_ResidencyAdd(struct RIDevice &device, void *obj);
void RIMTL_ResidencyRemove(struct RIDevice &device, void *obj);

// Shadow binding state for RIProgram (RIMTLProgram.cpp). RIRenderer.cpp only
// needs to create/destroy it, invalidate it when a new encoder opens, and flush
// it before a draw or dispatch.
struct RIMTLBindingState *RIMTL_CreateBindingState();
void RIMTL_DestroyBindingState(struct RIMTLBindingState *state);
void RIMTL_ResetBindingState(struct RIMTLBindingState *state);
void RIMTL_InvalidateBindings(struct RICmd &cmd);
void RIMTL_FlushRenderBindings(struct RICmd &cmd);
void RIMTL_FlushComputeBindings(struct RICmd &cmd);

// -- Programs (RIMTLProgram.cpp) -------------------------------------------
// RIProgram keeps an opaque pointer to this; everything Metal-specific about a
// program (functions, reflected slots, PSO caches) lives behind it.
struct RIMTLProgramState;
struct RIMTLBindlessState;
struct RIMTLProgramStage {
  uint8_t stage;              // RIProgram::ProgramStages
  const char *entryPoint;     // MSL function name
  const char *source;         // MSL text (not NUL-terminated)
  size_t sourceSize;
  const std::string *reflectionJson; // slang reflection-v1 document
};
RIMTLProgramState *RIMTL_ProgramCreate(struct RIDevice &device, const RIMTLProgramStage *stages,
                                       size_t stageCount, const char *debugName);
void RIMTL_ProgramDestroy(struct RIDevice &device, RIMTLProgramState *program);
void RIMTL_ProgramBindPipeline(struct RIDevice &device, RIMTLProgramState *program,
                               struct RICmd &cmd, hash_t cacheKey, const char *debugName,
                               const hpl::RIGraphicsPipelineDesc &desc);
void RIMTL_ProgramBindComputePipeline(struct RIDevice &device, RIMTLProgramState *program,
                                      struct RICmd &cmd, const char *debugName);
// Writes one named descriptor into the command's shadow slots. False when the
// program does not reflect the name (the shared binding vector may serve
// several programs).
bool RIMTL_ProgramBindDescriptor(RIMTLProgramState *program, struct RICmd &cmd, hash_t nameHash,
                                 const struct RIDescriptor &descriptor);
bool RIMTL_ProgramBindBindless(RIMTLProgramState *program, struct RICmd &cmd,
                               RIMTLBindlessState *bindless);
void RIMTL_ProgramSetPushConstants(RIMTLProgramState *program, struct RICmd &cmd,
                                   uint32_t offset, uint32_t size, const void *data);

struct RIMTLBindlessBinding {
  uint32_t binding;
  uint32_t descriptorCount;
  uint32_t descriptorType; // VkDescriptorType
};
RIMTLBindlessState *RIMTL_BindlessCreate(struct RIDevice &device,
                                         const RIMTLBindlessBinding *bindings, size_t count);
void RIMTL_BindlessDestroy(struct RIDevice &device, RIMTLBindlessState *state);
// All-or-nothing: validates every write before touching the argument buffer.
bool RIMTL_BindlessWrite(struct RIDevice &device, RIMTLBindlessState *state, uint32_t binding,
                         uint32_t arrayElement, const struct RIDescriptor &descriptor,
                         bool validateOnly);

#endif // DEVICE_IMPL_MTL
