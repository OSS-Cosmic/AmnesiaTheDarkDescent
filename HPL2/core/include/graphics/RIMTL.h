#ifndef RI_MTL_H
#define RI_MTL_H

// Metal backend entry points, called from the runtime-dispatched lifecycle
// paths in RIRenderer.cpp (and the other RI*.cpp files) when the active backend
// is RI_DEVICE_API_MTL. Mirrors RID3D12.h. Only visible when DEVICE_SUPPORT_MTL
// is defined by the premake build (macOS).
//
// The backend is written against metal-c (HPL2/extern/metal-c): plain C over
// the Objective-C runtime, so none of this needs an Objective-C compiler.
//
// Scope: raster + compute only. Slang cannot target Metal ray tracing, so
// acceleration structures, ray-tracing pipelines and ray query are reported
// unsupported and the engine runs the Standard renderer.
#include "graphics/RIPreamble.h"
#include "graphics/RIPipeline.h" // RIBlendFactor_e, RICompareFunc_e, ...

#include <cassert>

#if DEVICE_IMPL_MTL

namespace hpl {
class RIProgram;
}
struct RIRenderer;
struct RIPhysicalAdapter;
struct RIDevice;
struct RIBackendInit;
struct RIDeviceDesc;
struct RIBufferDesc;
struct RIBuffer;
struct RITexture;
struct RITextureDesc;
struct RITextureView;
struct RITextureViewDesc;
struct RISampler;
struct RIPool;
struct RICmd;
struct RIQueue;
struct RISubmitDesc;
struct RIMemoryStats;
struct RIBeginRenderingDesc;
struct RIViewport;
struct RIRect;
struct RIBufferTextureCopyDesc;
struct RIImageCopyDesc;
struct RIQueryPool;

// -- Renderer / adapter / device --------------------------------------------
int RIMTL_InitRenderer(struct RIRenderer &renderer, const struct RIBackendInit *init);
void RIMTL_ShutdownRenderer(struct RIRenderer &renderer);
int RIMTL_EnumerateAdapters(struct RIRenderer &renderer, struct RIPhysicalAdapter *adapters,
                            uint32_t *numAdapters);
int RIMTL_InitDevice(struct RIDevice &device, const struct RIDeviceDesc *init);
void RIMTL_DisposeDevice(struct RIDevice &device);
bool RIMTL_DeviceIsValid(const struct RIDevice &device);
bool RIMTL_QueryMemoryStats(const struct RIDevice &device, struct RIMemoryStats *out);

// -- Buffers ----------------------------------------------------------------
int RIMTL_CreateBuffer(struct RIDevice &device, const struct RIBufferDesc &desc, struct RIBuffer &out);
void RIMTL_DisposeBuffer(struct RIDevice &device, struct RIBuffer &buffer);
void RIMTL_SetBufferDebugName(struct RIDevice &device, struct RIBuffer &buffer, const char *name);
// Managed (discrete-GPU host-upload) buffers need didModifyRange: after CPU
// writes; Shared buffers are coherent and these are no-ops.
void RIMTL_FlushBufferRange(struct RIDevice &device, struct RIBuffer &buffer, uint64_t offset,
                            uint64_t size);
void RIMTL_InvalidateBufferRange(struct RIDevice &device, struct RIBuffer &buffer,
                                 uint64_t offset, uint64_t size);

// -- Textures / views / samplers --------------------------------------------
int RIMTL_CreateTexture(struct RIDevice &device, const struct RITextureDesc &desc, struct RITexture &out);
void RIMTL_DisposeTexture(struct RIDevice &device, struct RITexture &texture);
void RIMTL_SetTextureDebugName(struct RIDevice &device, struct RITexture &texture, const char *name);
int RIMTL_CreateTextureView(struct RIDevice &device, const struct RITexture &tex,
                            const struct RITextureViewDesc &desc, struct RITextureView &out);
void RIMTL_DisposeTextureView(struct RIDevice &device, struct RITextureView &view);
void RIMTL_DisposeSampler(struct RIDevice &device, struct RISampler &sampler);

// -- Command pools / command buffers ----------------------------------------
void RIMTL_PoolInit(struct RIDevice &device, struct RIPool &pool, struct RIQueue &queue);
void RIMTL_PoolReset(struct RIDevice &device, struct RIPool &pool);
void RIMTL_PoolDispose(struct RIDevice &device, struct RIPool &pool);
void RIMTL_CmdInit(struct RIDevice &device, struct RICmd &cmd, struct RIPool &pool);
void RIMTL_CmdBegin(struct RIDevice &device, struct RICmd &cmd);
void RIMTL_CmdEnd(struct RIDevice &device, struct RICmd &cmd);
void RIMTL_CmdDispose(struct RIDevice &device, struct RICmd &cmd);

// Encoder management. At most one encoder is open on a command buffer.
// RenderEncoder is only valid inside vk_d3d12_beginRendering/endRendering.
// Compute/Blit open on demand, closing whatever non-render encoder is open;
// asking for one inside a rendering scope is a caller bug (asserts).
struct mtlc_compute_command_encoder RIMTL_ComputeEncoder(struct RICmd &cmd);
struct mtlc_blit_command_encoder RIMTL_BlitEncoder(struct RICmd &cmd);
// Closes an open compute/blit encoder (never the render encoder).
void RIMTL_CloseTransientEncoder(struct RICmd &cmd);

// -- Commands (RIRenderer.cpp forwards each RICmd method here) ---------------
void RIMTL_BeginRendering(struct RIDevice &device, struct RICmd &cmd,
                          const struct RIBeginRenderingDesc &desc);
void RIMTL_EndRendering(struct RIDevice &device, struct RICmd &cmd);
void RIMTL_SetViewport(struct RICmd &cmd, const struct RIViewport &viewport);
void RIMTL_SetScissor(struct RICmd &cmd, const struct RIRect &scissor);
void RIMTL_BindIndexBuffer(struct RICmd &cmd, struct RIBuffer *buffer, uint64_t offset,
                           enum RIIndexType_e indexType);
void RIMTL_Draw(struct RICmd &cmd, uint32_t vertexCount, uint32_t instanceCount,
                uint32_t firstVertex, uint32_t firstInstance);
void RIMTL_DrawIndexed(struct RICmd &cmd, uint32_t indexCount, uint32_t instanceCount,
                       uint32_t firstIndex, int32_t vertexOffset, uint32_t firstInstance);
void RIMTL_DrawIndirect(struct RICmd &cmd, struct RIBuffer *buffer, uint64_t offset,
                        uint32_t drawCount, uint32_t stride);
void RIMTL_DrawIndexedIndirect(struct RICmd &cmd, struct RIBuffer *buffer, uint64_t offset,
                               uint32_t drawCount, uint32_t stride);
void RIMTL_Dispatch(struct RICmd &cmd, uint32_t x, uint32_t y, uint32_t z);
void RIMTL_DispatchIndirect(struct RICmd &cmd, struct RIBuffer *buffer, uint64_t offset);
void RIMTL_CopyBuffer(struct RICmd &cmd, struct RIBuffer *src, uint64_t srcOffset,
                      struct RIBuffer *dst, uint64_t dstOffset, uint64_t size);
void RIMTL_CopyBufferToTexture(struct RICmd &cmd, struct RIBuffer *src, struct RITexture *dst,
                               const struct RIBufferTextureCopyDesc &desc);
void RIMTL_CopyImage(struct RICmd &cmd, struct RITexture *src, struct RITexture *dst,
                     const struct RIImageCopyDesc &desc);
void RIMTL_ClearStorageImage(struct RIDevice &device, struct RICmd &cmd, struct RITexture *image,
                             const float color[4]);
void RIMTL_GenerateMipmaps(struct RICmd &cmd, struct RITexture *texture);

// Push constants: set*Bytes at the program's reflected gPushConstants slot,
// replayed at the next draw/dispatch (RIMTLProgram.cpp).
void RIMTL_SetPushConstants(struct RICmd &cmd, hpl::RIProgram &program, uint32_t offset,
                            uint32_t size, const void *data);

// Occlusion queries (RIQuery.cpp / RIRenderer.cpp).
// Carves queryCount 8-byte slots out of the device visibility buffer. The
// range is bump-allocated and not reclaimed on dispose (pools are long-lived).
bool RIMTL_QueryPoolInit(struct RIDevice &device, struct RIQueryPool &pool, uint32_t queryCount);
void RIMTL_QueryPoolDispose(struct RIDevice &device, struct RIQueryPool &pool);
bool RIMTL_QueryPoolResults(struct RIDevice &device, struct RIQueryPool &pool, uint32_t first,
                            uint32_t count, uint64_t *results);
void RIMTL_ResetQueryPool(struct RICmd &cmd, struct RIQueryPool &pool, uint32_t first,
                          uint32_t count);
void RIMTL_BeginQuery(struct RICmd &cmd, struct RIQueryPool &pool, uint32_t index);
void RIMTL_EndQuery(struct RICmd &cmd, struct RIQueryPool &pool, uint32_t index);

// -- Queues ------------------------------------------------------------------
enum RIResult_e RIMTL_QueueSubmit(struct RIDevice &device, struct RIQueue &queue,
                                  const struct RISubmitDesc &desc);
void RIMTL_QueueWaitIdle(struct RIDevice &device, struct RIQueue &queue);

// -- Conversions ---------------------------------------------------------------
// RI_Format_e -> MTLPixelFormat; MTLC_PIXEL_FORMAT_INVALID when Metal has no
// equivalent (24-bit RGB, L8/LA8 legacy formats, packed-depth variants).
enum mtlc_pixel_format RIFormatToMTL(uint32_t format);
// RI_Format_e -> MTLVertexFormat for vertex-input attributes.
enum mtlc_vertex_format RIFormatToMTLVertexFormat(uint32_t format);
bool RIMTL_FormatHasDepth(enum mtlc_pixel_format format);
bool RIMTL_FormatHasStencil(enum mtlc_pixel_format format);

static inline enum mtlc_blend_factor ri_mtl_RIBlendFactorToMTL(enum RIBlendFactor_e f) {
  switch (f) {
  case RI_BLEND_ZERO: return MTLC_BLEND_FACTOR_ZERO;
  case RI_BLEND_ONE: return MTLC_BLEND_FACTOR_ONE;
  case RI_BLEND_SRC_COLOR: return MTLC_BLEND_FACTOR_SOURCE_COLOR;
  case RI_BLEND_ONE_MINUS_SRC_COLOR: return MTLC_BLEND_FACTOR_ONE_MINUS_SOURCE_COLOR;
  case RI_BLEND_DST_COLOR: return MTLC_BLEND_FACTOR_DESTINATION_COLOR;
  case RI_BLEND_ONE_MINUS_DST_COLOR: return MTLC_BLEND_FACTOR_ONE_MINUS_DESTINATION_COLOR;
  case RI_BLEND_SRC_ALPHA: return MTLC_BLEND_FACTOR_SOURCE_ALPHA;
  case RI_BLEND_ONE_MINUS_SRC_ALPHA: return MTLC_BLEND_FACTOR_ONE_MINUS_SOURCE_ALPHA;
  case RI_BLEND_DST_ALPHA: return MTLC_BLEND_FACTOR_DESTINATION_ALPHA;
  case RI_BLEND_ONE_MINUS_DST_ALPHA: return MTLC_BLEND_FACTOR_ONE_MINUS_DESTINATION_ALPHA;
  case RI_BLEND_CONSTANT_COLOR: return MTLC_BLEND_FACTOR_BLEND_COLOR;
  case RI_BLEND_ONE_MINUS_CONSTANT_COLOR: return MTLC_BLEND_FACTOR_ONE_MINUS_BLEND_COLOR;
  case RI_BLEND_CONSTANT_ALPHA: return MTLC_BLEND_FACTOR_BLEND_ALPHA;
  case RI_BLEND_ONE_MINUS_CONSTANT_ALPHA: return MTLC_BLEND_FACTOR_ONE_MINUS_BLEND_ALPHA;
  case RI_BLEND_SRC_ALPHA_SATURATE: return MTLC_BLEND_FACTOR_SOURCE_ALPHA_SATURATED;
  case RI_BLEND_SRC1_COLOR: return MTLC_BLEND_FACTOR_SOURCE1_COLOR;
  case RI_BLEND_ONE_MINUS_SRC1_COLOR: return MTLC_BLEND_FACTOR_ONE_MINUS_SOURCE1_COLOR;
  case RI_BLEND_SRC1_ALPHA: return MTLC_BLEND_FACTOR_SOURCE1_ALPHA;
  case RI_BLEND_ONE_MINUS_SRC1_ALPHA: return MTLC_BLEND_FACTOR_ONE_MINUS_SOURCE1_ALPHA;
  }
  assert(false);
  return MTLC_BLEND_FACTOR_ZERO;
}

static inline enum mtlc_blend_operation ri_mtl_RIBlendOpToMTL(enum RIBlendOp_e op) {
  switch (op) {
  case RI_BLEND_OP_ADD: return MTLC_BLEND_OPERATION_ADD;
  case RI_BLEND_OP_SUBTRACT: return MTLC_BLEND_OPERATION_SUBTRACT;
  case RI_BLEND_OP_REVERSE_SUBTRACT: return MTLC_BLEND_OPERATION_REVERSE_SUBTRACT;
  case RI_BLEND_OP_MIN: return MTLC_BLEND_OPERATION_MIN;
  case RI_BLEND_OP_MAX: return MTLC_BLEND_OPERATION_MAX;
  }
  assert(false);
  return MTLC_BLEND_OPERATION_ADD;
}

static inline enum mtlc_compare_function ri_mtl_RICompareFuncToMTL(enum RICompareFunc_e f) {
  switch (f) {
  case RI_COMPARE_NONE: // test disabled -> the behavioural equivalent
  case RI_COMPARE_ALWAYS: return MTLC_COMPARE_FUNCTION_ALWAYS;
  case RI_COMPARE_NEVER: return MTLC_COMPARE_FUNCTION_NEVER;
  case RI_COMPARE_EQUAL: return MTLC_COMPARE_FUNCTION_EQUAL;
  case RI_COMPARE_NOT_EQUAL: return MTLC_COMPARE_FUNCTION_NOT_EQUAL;
  case RI_COMPARE_LESS: return MTLC_COMPARE_FUNCTION_LESS;
  case RI_COMPARE_LESS_EQUAL: return MTLC_COMPARE_FUNCTION_LESS_EQUAL;
  case RI_COMPARE_GREATER: return MTLC_COMPARE_FUNCTION_GREATER;
  case RI_COMPARE_GREATER_EQUAL: return MTLC_COMPARE_FUNCTION_GREATER_EQUAL;
  }
  assert(false);
  return MTLC_COMPARE_FUNCTION_ALWAYS;
}

static inline enum mtlc_stencil_operation ri_mtl_RIStencilOpToMTL(enum RIStencilOp_e op) {
  switch (op) {
  case RI_STENCIL_OP_KEEP: return MTLC_STENCIL_OPERATION_KEEP;
  case RI_STENCIL_OP_ZERO: return MTLC_STENCIL_OPERATION_ZERO;
  case RI_STENCIL_OP_REPLACE: return MTLC_STENCIL_OPERATION_REPLACE;
  case RI_STENCIL_OP_INCREMENT_AND_CLAMP: return MTLC_STENCIL_OPERATION_INCREMENT_CLAMP;
  case RI_STENCIL_OP_DECREMENT_AND_CLAMP: return MTLC_STENCIL_OPERATION_DECREMENT_CLAMP;
  case RI_STENCIL_OP_INVERT: return MTLC_STENCIL_OPERATION_INVERT;
  case RI_STENCIL_OP_INCREMENT_AND_WRAP: return MTLC_STENCIL_OPERATION_INCREMENT_WRAP;
  case RI_STENCIL_OP_DECREMENT_AND_WRAP: return MTLC_STENCIL_OPERATION_DECREMENT_WRAP;
  }
  assert(false);
  return MTLC_STENCIL_OPERATION_KEEP;
}

// Metal has no "cull both faces"; RI_CULL_MODE_BOTH is handled by the caller
// skipping rasterization, as on D3D12.
static inline enum mtlc_cull_mode ri_mtl_RICullModeToMTL(enum RICullMode_e mode) {
  switch (mode) {
  case RI_CULL_MODE_NONE: return MTLC_CULL_MODE_NONE;
  case RI_CULL_MODE_FRONT: return MTLC_CULL_MODE_FRONT;
  case RI_CULL_MODE_BACK: return MTLC_CULL_MODE_BACK;
  case RI_CULL_MODE_BOTH: break;
  }
  assert(false);
  return MTLC_CULL_MODE_NONE;
}

static inline enum mtlc_triangle_fill_mode ri_mtl_RIPolygonModeToMTL(enum RIPolygonMode_e mode) {
  return mode == RI_POLYGON_MODE_LINE ? MTLC_TRIANGLE_FILL_MODE_LINES
                                      : MTLC_TRIANGLE_FILL_MODE_FILL;
}

// Front-face winding is stated in framebuffer space. RI's shared viewport is
// Vulkan's Y-flipped form, which D3D12 and Metal express as a positive-height
// top-left viewport without a flip, so the winding carries over unchanged.
static inline enum mtlc_winding ri_mtl_RIFrontFaceToMTL(enum RIFrontFace_e face) {
  return face == RI_FRONT_FACE_COUNTER_CLOCKWISE ? MTLC_WINDING_COUNTER_CLOCKWISE
                                                 : MTLC_WINDING_CLOCKWISE;
}

// Adjacency and patch topologies have no Metal spelling (no geometry or
// tessellation-control stages in the Standard renderer).
static inline enum mtlc_primitive_type ri_mtl_RITopologyToMTL(enum RITopology_e topology) {
  switch (topology) {
  case RI_TOPOLOGY_POINT_LIST: return MTLC_PRIMITIVE_TYPE_POINT;
  case RI_TOPOLOGY_LINE_LIST: return MTLC_PRIMITIVE_TYPE_LINE;
  case RI_TOPOLOGY_LINE_STRIP: return MTLC_PRIMITIVE_TYPE_LINE_STRIP;
  case RI_TOPOLOGY_TRIANGLE_LIST: return MTLC_PRIMITIVE_TYPE_TRIANGLE;
  case RI_TOPOLOGY_TRIANGLE_STRIP: return MTLC_PRIMITIVE_TYPE_TRIANGLE_STRIP;
  default: break;
  }
  assert(false && "topology has no Metal equivalent");
  return MTLC_PRIMITIVE_TYPE_TRIANGLE;
}

static inline enum mtlc_primitive_topology_class
ri_mtl_RITopologyClassToMTL(enum RITopology_e topology) {
  switch (topology) {
  case RI_TOPOLOGY_POINT_LIST: return MTLC_PRIMITIVE_TOPOLOGY_CLASS_POINT;
  case RI_TOPOLOGY_LINE_LIST:
  case RI_TOPOLOGY_LINE_STRIP: return MTLC_PRIMITIVE_TOPOLOGY_CLASS_LINE;
  default: return MTLC_PRIMITIVE_TOPOLOGY_CLASS_TRIANGLE;
  }
}

static inline mtlc_uinteger ri_mtl_RIColorWriteMaskToMTL(enum RIColorWriteMask_e mask) {
  mtlc_uinteger out = 0;
  if (mask & RI_COLOR_WRITE_R) out |= MTLC_COLOR_WRITE_MASK_RED;
  if (mask & RI_COLOR_WRITE_G) out |= MTLC_COLOR_WRITE_MASK_GREEN;
  if (mask & RI_COLOR_WRITE_B) out |= MTLC_COLOR_WRITE_MASK_BLUE;
  if (mask & RI_COLOR_WRITE_A) out |= MTLC_COLOR_WRITE_MASK_ALPHA;
  return out;
}

static inline enum mtlc_vertex_step_function
ri_mtl_RIVertexInputRateToMTL(enum RIVertexInputRate_e rate) {
  return rate == RI_VERTEX_INPUT_RATE_INSTANCE ? MTLC_VERTEX_STEP_FUNCTION_PER_INSTANCE
                                               : MTLC_VERTEX_STEP_FUNCTION_PER_VERTEX;
}

static inline enum mtlc_index_type ri_mtl_RIIndexTypeToMTL(enum RIIndexType_e type) {
  return type == RI_INDEX_TYPE_16 ? MTLC_INDEX_TYPE_UINT16 : MTLC_INDEX_TYPE_UINT32;
}

#endif // DEVICE_IMPL_MTL

#endif // RI_MTL_H
