// Metal backend: command recording (render passes, draws, dispatches, copies,
// queries). RIRenderer.cpp forwards each RICmd method here.
#include "graphics/RIMTL.h"

#if DEVICE_IMPL_MTL

#include "RIMTLInternal.h"
#include "graphics/RIBuffer.h"
#include "graphics/RICommand.h"
#include "graphics/RIFormat.h"
#include "graphics/RIQuery.h"
#include "graphics/RITexture.h"
#include "graphics/RITextureView.h"
#include "system/LowLevelSystem.h"

#include <cmath>
#include <cstring>

static enum mtlc_load_action ri_mtl_load(uint8_t op) {
  switch (op) {
  case RI_ATTACHMENT_LOAD_OP_LOAD: return MTLC_LOAD_ACTION_LOAD;
  case RI_ATTACHMENT_LOAD_OP_CLEAR: return MTLC_LOAD_ACTION_CLEAR;
  default: return MTLC_LOAD_ACTION_DONT_CARE;
  }
}

static enum mtlc_store_action ri_mtl_store(uint8_t op) {
  return op == RI_ATTACHMENT_STORE_OP_STORE ? MTLC_STORE_ACTION_STORE
                                            : MTLC_STORE_ACTION_DONT_CARE;
}

// =============================================================================
// Rendering scope
// =============================================================================

void RIMTL_BeginRendering(struct RIDevice &device, struct RICmd &cmd,
                          const struct RIBeginRenderingDesc &desc) {
  (void)device;
  assert(mtlc_render_command_encoder_is_nil(cmd.mtl.render) && "nested beginRendering");
  RIMTL_CloseTransientEncoder(cmd);
  RIMTLAutoreleasePool pool;
  RIMTLCmdState &s = cmd.mtl;

  struct mtlc_render_pass_descriptor rp = mtlc_render_pass_descriptor_new();
  struct mtlc_render_pass_color_attachment_descriptor_array colors =
      mtlc_render_pass_descriptor_color_attachments(rp);
  uint32_t width = 0, height = 0, layers = 1, samples = 1;

  s.colorCount = 0;
  memset(s.colorFormats, 0, sizeof(s.colorFormats));
  const uint32_t colorCount = ri_mtl_min_u32(desc.colorCount, RI_MTL_MAX_COLOR_ATTACHMENTS);
  for (uint32_t i = 0; i < colorCount; ++i) {
    const RIRenderingAttachment &a = desc.colors[i];
    struct mtlc_texture tex = a.view.mtl.texture;
    if (mtlc_texture_is_nil(tex))
      continue;
    struct mtlc_render_pass_color_attachment_descriptor ca =
        mtlc_render_pass_color_attachment_descriptor_array_object(colors, i);
    mtlc_render_pass_color_attachment_descriptor_set_texture(ca, tex);
    if (mtlc_texture_texture_type(tex) == MTLC_TEXTURE_TYPE_3D)
      mtlc_render_pass_color_attachment_descriptor_set_depth_plane(ca, a.view.mtl.baseLayer);
    mtlc_render_pass_color_attachment_descriptor_set_load_action(ca, ri_mtl_load(a.loadOp));
    mtlc_render_pass_color_attachment_descriptor_set_store_action(ca, ri_mtl_store(a.storeOp));
    struct mtlc_clear_color cc = {a.clearValue.color[0], a.clearValue.color[1],
                                  a.clearValue.color[2], a.clearValue.color[3]};
    mtlc_render_pass_color_attachment_descriptor_set_clear_color(ca, cc);
    s.colorFormats[i] = (uint32_t)mtlc_texture_pixel_format(tex);
    s.colorCount = (uint8_t)(i + 1);
    width = (uint32_t)mtlc_texture_width(tex);
    height = (uint32_t)mtlc_texture_height(tex);
    samples = (uint32_t)mtlc_texture_sample_count(tex);
    layers = ri_mtl_max_u32(layers, a.view.mtl.layerNum);
  }

  s.depthFormat = 0;
  s.stencilFormat = 0;
  if (desc.depthStencil && !mtlc_texture_is_nil(desc.depthStencil->view.mtl.texture)) {
    const RIRenderingAttachment &a = *desc.depthStencil;
    struct mtlc_texture tex = a.view.mtl.texture;
    const enum mtlc_pixel_format fmt = mtlc_texture_pixel_format(tex);
    if (RIMTL_FormatHasDepth(fmt)) {
      struct mtlc_render_pass_depth_attachment_descriptor da =
          mtlc_render_pass_descriptor_depth_attachment(rp);
      mtlc_render_pass_depth_attachment_descriptor_set_texture(da, tex);
      mtlc_render_pass_depth_attachment_descriptor_set_load_action(da, ri_mtl_load(a.loadOp));
      mtlc_render_pass_depth_attachment_descriptor_set_store_action(da, ri_mtl_store(a.storeOp));
      mtlc_render_pass_depth_attachment_descriptor_set_clear_depth(da, a.clearValue.depth);
      s.depthFormat = (uint32_t)fmt;
    }
    if (RIMTL_FormatHasStencil(fmt)) {
      // Metal requires the stencil plane to be attached whenever the pipeline
      // names a stencil format, so a combined target always attaches it; a
      // pass that did not declare stencil preserves its contents.
      struct mtlc_render_pass_stencil_attachment_descriptor sa =
          mtlc_render_pass_descriptor_stencil_attachment(rp);
      mtlc_render_pass_stencil_attachment_descriptor_set_texture(sa, tex);
      mtlc_render_pass_stencil_attachment_descriptor_set_load_action(
          sa, a.hasStencil ? ri_mtl_load(a.stencilLoadOp) : MTLC_LOAD_ACTION_LOAD);
      mtlc_render_pass_stencil_attachment_descriptor_set_store_action(
          sa, a.hasStencil ? ri_mtl_store(a.stencilStoreOp) : MTLC_STORE_ACTION_STORE);
      mtlc_render_pass_stencil_attachment_descriptor_set_clear_stencil(sa, a.clearValue.stencil);
      s.stencilFormat = (uint32_t)fmt;
    }
    width = (uint32_t)mtlc_texture_width(tex);
    height = (uint32_t)mtlc_texture_height(tex);
    samples = (uint32_t)mtlc_texture_sample_count(tex);
    layers = ri_mtl_max_u32(layers, a.view.mtl.layerNum);
  }

  if (width == 0 || height == 0) {
    width = desc.renderArea.width;
    height = desc.renderArea.height;
  }
  mtlc_render_pass_descriptor_set_render_target_width(rp, width);
  mtlc_render_pass_descriptor_set_render_target_height(rp, height);
  if (layers > 1)
    mtlc_render_pass_descriptor_set_render_target_array_length(rp, layers);
  if (s.colorCount == 0 && s.depthFormat == 0 && s.stencilFormat == 0)
    mtlc_render_pass_descriptor_set_default_raster_sample_count(rp, 1);
  if (!mtlc_buffer_is_nil(s.visibilityBuffer))
    mtlc_render_pass_descriptor_set_visibility_result_buffer(rp, s.visibilityBuffer);

  s.render = mtlc_command_buffer_render_command_encoder(s.cmdBuffer, rp);
  mtlc_render_command_encoder_retain(s.render);
  ++s.encoderEpoch;
  s.renderWidth = width;
  s.renderHeight = height;
  s.sampleCount = (uint8_t)samples;
  // A new encoder starts with nothing bound.
  for (uint32_t i = 0; i < RI_MTL_MAX_VERTEX_BUFFERS; ++i)
    if (!mtlc_buffer_is_nil(s.vertexBuffers[i]))
      s.vertexDirtyMask |= 1u << i;
  RIMTL_InvalidateBindings(cmd);

  // RI's renderArea limits rendering like a scissor on the other backends'
  // dynamic-rendering paths only by convention; seed the scissor with it so a
  // pass that never calls setScissor still stays inside the area.
  if (desc.renderArea.width && desc.renderArea.height) {
    struct mtlc_scissor_rect rect = {(mtlc_uinteger)ri_mtl_max_u32(0, desc.renderArea.x),
                                     (mtlc_uinteger)ri_mtl_max_u32(0, desc.renderArea.y),
                                     desc.renderArea.width, desc.renderArea.height};
    if (rect.x + rect.width <= width && rect.y + rect.height <= height)
      mtlc_render_command_encoder_set_scissor_rect(s.render, rect);
  }
}

void RIMTL_EndRendering(struct RIDevice &device, struct RICmd &cmd) {
  (void)device;
  if (mtlc_render_command_encoder_is_nil(cmd.mtl.render))
    return;
  mtlc_render_command_encoder_end_encoding(cmd.mtl.render);
  mtlc_render_command_encoder_release(cmd.mtl.render);
  cmd.mtl.render = mtlc_render_command_encoder_from_id(nullptr);
  cmd.mtl.renderWidth = cmd.mtl.renderHeight = 0;
}

void RIMTL_SetViewport(struct RICmd &cmd, const struct RIViewport &viewport) {
  if (mtlc_render_command_encoder_is_nil(cmd.mtl.render))
    return;
  if (viewport.originBottomLeft || !std::isfinite(viewport.width) ||
      !std::isfinite(viewport.height) || viewport.width <= 0.0f || viewport.height == 0.0f)
    return;
  // Metal, like D3D12, takes a positive extent with a top-left origin; RI's
  // Vulkan-style negative height moves the origin to the lower endpoint.
  const float topLeftY = viewport.height < 0.0f ? viewport.y + viewport.height : viewport.y;
  struct mtlc_viewport vp = {viewport.x, topLeftY, viewport.width, std::fabs(viewport.height),
                             viewport.depthMin, viewport.depthMax};
  mtlc_render_command_encoder_set_viewport(cmd.mtl.render, vp);
}

void RIMTL_SetScissor(struct RICmd &cmd, const struct RIRect &scissor) {
  if (mtlc_render_command_encoder_is_nil(cmd.mtl.render) || !scissor.width || !scissor.height)
    return;
  // Metal rejects a scissor that leaves the render target; clamp it.
  const int64_t w = cmd.mtl.renderWidth, h = cmd.mtl.renderHeight;
  int64_t x0 = scissor.x < 0 ? 0 : scissor.x;
  int64_t y0 = scissor.y < 0 ? 0 : scissor.y;
  int64_t x1 = (int64_t)scissor.x + scissor.width;
  int64_t y1 = (int64_t)scissor.y + scissor.height;
  if (w && x1 > w) x1 = w;
  if (h && y1 > h) y1 = h;
  if (x1 <= x0 || y1 <= y0) {
    // Fully clipped: Metal has no zero-area scissor, so use a 1x1 corner and
    // rely on the caller expecting no visible output.
    x0 = y0 = 0;
    x1 = y1 = 1;
  }
  struct mtlc_scissor_rect rect = {(mtlc_uinteger)x0, (mtlc_uinteger)y0,
                                   (mtlc_uinteger)(x1 - x0), (mtlc_uinteger)(y1 - y0)};
  mtlc_render_command_encoder_set_scissor_rect(cmd.mtl.render, rect);
}

// =============================================================================
// Vertex / index input
// =============================================================================

void RIMTL_BindVertexBuffers(struct RICmd &cmd, uint32_t firstBinding, uint32_t count,
                             struct RIBuffer *const *buffers, const uint64_t *offsets) {
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t slot = firstBinding + i;
    if (slot >= RI_MTL_MAX_VERTEX_BUFFERS) {
      assert(false && "vertex binding beyond Metal slot budget");
      break;
    }
    cmd.mtl.vertexBuffers[slot] =
        buffers && buffers[i] ? buffers[i]->mtl.buffer : mtlc_buffer_from_id(nullptr);
    cmd.mtl.vertexOffsets[slot] = offsets ? offsets[i] : 0;
    cmd.mtl.vertexDirtyMask |= 1u << slot;
  }
}

void RIMTL_BindIndexBuffer(struct RICmd &cmd, struct RIBuffer *buffer, uint64_t offset,
                           enum RIIndexType_e indexType) {
  cmd.mtl.indexBuffer = buffer ? buffer->mtl.buffer : mtlc_buffer_from_id(nullptr);
  cmd.mtl.indexOffset = offset;
  cmd.mtl.indexType = (uint8_t)ri_mtl_RIIndexTypeToMTL(indexType);
}

static bool ri_mtl_prepare_draw(RICmd &cmd) {
  RIMTLCmdState &s = cmd.mtl;
  if (mtlc_render_command_encoder_is_nil(s.render)) {
    assert(false && "draw outside a rendering scope");
    return false;
  }
  for (uint32_t mask = s.vertexDirtyMask; mask; mask &= mask - 1) {
    const uint32_t i = (uint32_t)__builtin_ctz(mask);
    if (!mtlc_buffer_is_nil(s.vertexBuffers[i]))
      mtlc_render_command_encoder_set_vertex_buffer(s.render, s.vertexBuffers[i],
                                                    s.vertexOffsets[i],
                                                    RI_MTL_VERTEX_BUFFER_BASE + i);
  }
  s.vertexDirtyMask = 0;
  RIMTL_FlushRenderBindings(cmd);
  return true;
}

static uint32_t ri_mtl_index_size(const RIMTLCmdState &s) {
  return s.indexType == MTLC_INDEX_TYPE_UINT16 ? 2u : 4u;
}

void RIMTL_Draw(struct RICmd &cmd, uint32_t vertexCount, uint32_t instanceCount,
                uint32_t firstVertex, uint32_t firstInstance) {
  if (!vertexCount || !instanceCount || !ri_mtl_prepare_draw(cmd))
    return;
  mtlc_render_command_encoder_draw_primitives(
      cmd.mtl.render, (enum mtlc_primitive_type)cmd.mtl.primitiveType, firstVertex, vertexCount,
      instanceCount, firstInstance);
}

void RIMTL_DrawIndexed(struct RICmd &cmd, uint32_t indexCount, uint32_t instanceCount,
                       uint32_t firstIndex, int32_t vertexOffset, uint32_t firstInstance) {
  if (!indexCount || !instanceCount || mtlc_buffer_is_nil(cmd.mtl.indexBuffer) ||
      !ri_mtl_prepare_draw(cmd))
    return;
  const RIMTLCmdState &s = cmd.mtl;
  mtlc_render_command_encoder_draw_indexed_primitives(
      s.render, (enum mtlc_primitive_type)s.primitiveType, indexCount,
      (enum mtlc_index_type)s.indexType, s.indexBuffer,
      s.indexOffset + (uint64_t)firstIndex * ri_mtl_index_size(s), instanceCount, vertexOffset,
      firstInstance);
}

// The Vulkan indirect argument structs RI writes are layout-identical to
// MTLDraw(Indexed)PrimitivesIndirectArguments and
// MTLDispatchThreadgroupsIndirectArguments.
void RIMTL_DrawIndirect(struct RICmd &cmd, struct RIBuffer *buffer, uint64_t offset,
                        uint32_t drawCount, uint32_t stride) {
  if (!buffer || !drawCount || !ri_mtl_prepare_draw(cmd))
    return;
  if (!stride)
    stride = 16;
  for (uint32_t i = 0; i < drawCount; ++i)
    mtlc_render_command_encoder_draw_primitives_indirect(
        cmd.mtl.render, (enum mtlc_primitive_type)cmd.mtl.primitiveType, buffer->mtl.buffer,
        offset + (uint64_t)i * stride);
}

void RIMTL_DrawIndexedIndirect(struct RICmd &cmd, struct RIBuffer *buffer, uint64_t offset,
                               uint32_t drawCount, uint32_t stride) {
  if (!buffer || !drawCount || mtlc_buffer_is_nil(cmd.mtl.indexBuffer) ||
      !ri_mtl_prepare_draw(cmd))
    return;
  if (!stride)
    stride = 20;
  const RIMTLCmdState &s = cmd.mtl;
  for (uint32_t i = 0; i < drawCount; ++i)
    mtlc_render_command_encoder_draw_indexed_primitives_indirect(
        s.render, (enum mtlc_primitive_type)s.primitiveType, (enum mtlc_index_type)s.indexType,
        s.indexBuffer, s.indexOffset, buffer->mtl.buffer, offset + (uint64_t)i * stride);
}

// =============================================================================
// Compute
// =============================================================================

static struct mtlc_size ri_mtl_threads(const RICmd &cmd) {
  struct mtlc_size t = {ri_mtl_max_u32(cmd.mtl.threadsPerThreadgroup[0], 1),
                        ri_mtl_max_u32(cmd.mtl.threadsPerThreadgroup[1], 1),
                        ri_mtl_max_u32(cmd.mtl.threadsPerThreadgroup[2], 1)};
  return t;
}

void RIMTL_Dispatch(struct RICmd &cmd, uint32_t x, uint32_t y, uint32_t z) {
  if (!x || !y || !z)
    return;
  struct mtlc_compute_command_encoder enc = RIMTL_ComputeEncoder(cmd);
  RIMTL_FlushComputeBindings(cmd);
  struct mtlc_size groups = {x, y, z};
  mtlc_compute_command_encoder_dispatch_threadgroups(enc, groups, ri_mtl_threads(cmd));
}

void RIMTL_DispatchIndirect(struct RICmd &cmd, struct RIBuffer *buffer, uint64_t offset) {
  if (!buffer)
    return;
  struct mtlc_compute_command_encoder enc = RIMTL_ComputeEncoder(cmd);
  RIMTL_FlushComputeBindings(cmd);
  mtlc_compute_command_encoder_dispatch_threadgroups_indirect(enc, buffer->mtl.buffer, offset,
                                                              ri_mtl_threads(cmd));
}

// Hazards on tracked resources are resolved by Metal between encoders and
// between dispatches of a serial compute encoder. What it cannot see are
// accesses through argument buffers and raw gpuAddress pointers, so an RI
// barrier inside an open compute encoder becomes a memory barrier.
void RIMTL_ResourceBarrier(struct RICmd &cmd, uint32_t memoryBarrierNum,
                           const struct RIMemoryBarrier *memoryBarriers,
                           uint32_t bufferBarrierNum, const struct RIBufferBarrier *bufferBarriers,
                           uint32_t textureBarrierNum,
                           const struct RITextureBarrier *textureBarriers) {
  (void)memoryBarriers;
  (void)bufferBarriers;
  (void)textureBarriers;
  if (memoryBarrierNum + bufferBarrierNum + textureBarrierNum == 0)
    return;
  if (!mtlc_compute_command_encoder_is_nil(cmd.mtl.compute))
    mtlc_compute_command_encoder_memory_barrier_with_scope(
        cmd.mtl.compute, MTLC_BARRIER_SCOPE_BUFFERS | MTLC_BARRIER_SCOPE_TEXTURES);
}

// =============================================================================
// Copies / clears / mips
// =============================================================================

void RIMTL_CopyBuffer(struct RICmd &cmd, struct RIBuffer *src, uint64_t srcOffset,
                      struct RIBuffer *dst, uint64_t dstOffset, uint64_t size) {
  if (!src || !dst || !size)
    return;
  struct mtlc_blit_command_encoder blit = RIMTL_BlitEncoder(cmd);
  mtlc_blit_command_encoder_copy_buffer_to_buffer(blit, src->mtl.buffer, srcOffset,
                                                  dst->mtl.buffer, dstOffset, size);
}

// Cube textures address faces as slices; cube arrays as cube*6+face, which
// is exactly RI's flat layer index.
void RIMTL_CopyBufferToTexture(struct RICmd &cmd, struct RIBuffer *src, struct RITexture *dst,
                               const struct RIBufferTextureCopyDesc &desc) {
  if (!src || !dst || mtlc_texture_is_nil(dst->mtl.texture))
    return;
  const struct RIFormatProps *props = GetRIFormatProps(dst->format);
  const uint32_t blockW = props->blockWidth ? props->blockWidth : 1;
  const uint32_t blockH = props->blockHeight ? props->blockHeight : 1;
  uint32_t bytesPerRow = desc.bytesPerRow;
  if (!bytesPerRow) {
    const uint32_t rowTexels = desc.bufferRowLength ? desc.bufferRowLength : desc.width;
    bytesPerRow = RIFormatBlockCount(rowTexels, blockW) * props->stride;
  }
  const bool is3D = dst->mtl.textureType == MTLC_TEXTURE_TYPE_3D;
  uint32_t bytesPerImage = 0;
  if (is3D) {
    bytesPerImage = desc.bytesPerImage;
    if (!bytesPerImage) {
      const uint32_t rows = desc.bufferImageHeight ? desc.bufferImageHeight : desc.height;
      bytesPerImage = RIFormatBlockCount(rows, blockH) * bytesPerRow;
    }
  }
  struct mtlc_size size = {desc.width, desc.height ? desc.height : 1u,
                           is3D ? (desc.depth ? desc.depth : 1u) : 1u};
  struct mtlc_origin origin = {(mtlc_uinteger)desc.x, (mtlc_uinteger)desc.y,
                               is3D ? (mtlc_uinteger)desc.z : 0u};
  struct mtlc_blit_command_encoder blit = RIMTL_BlitEncoder(cmd);
  mtlc_blit_command_encoder_copy_buffer_to_texture(blit, src->mtl.buffer, desc.bufferOffset,
                                                   bytesPerRow, bytesPerImage, size,
                                                   dst->mtl.texture, is3D ? 0 : desc.arrayLayer,
                                                   desc.mipLevel, origin);
}

void RIMTL_CopyImage(struct RICmd &cmd, struct RITexture *src, struct RITexture *dst,
                     const struct RIImageCopyDesc &desc) {
  if (!src || !dst || mtlc_texture_is_nil(src->mtl.texture) || mtlc_texture_is_nil(dst->mtl.texture))
    return;
  const bool src3D = src->mtl.textureType == MTLC_TEXTURE_TYPE_3D;
  const bool dst3D = dst->mtl.textureType == MTLC_TEXTURE_TYPE_3D;
  struct mtlc_origin so = {(mtlc_uinteger)desc.srcX, (mtlc_uinteger)desc.srcY,
                           src3D ? (mtlc_uinteger)desc.srcZ : 0u};
  struct mtlc_origin dO = {(mtlc_uinteger)desc.dstX, (mtlc_uinteger)desc.dstY,
                           dst3D ? (mtlc_uinteger)desc.dstZ : 0u};
  struct mtlc_size size = {desc.width, desc.height ? desc.height : 1u,
                           (src3D && dst3D) ? (desc.depth ? desc.depth : 1u) : 1u};
  struct mtlc_blit_command_encoder blit = RIMTL_BlitEncoder(cmd);
  mtlc_blit_command_encoder_copy_texture_to_texture(
      blit, src->mtl.texture, src3D ? 0 : desc.srcArrayLayer, desc.srcMipLevel, so, size,
      dst->mtl.texture, dst3D ? 0 : desc.dstArrayLayer, desc.dstMipLevel, dO);
}

void RIMTL_ClearStorageImage(struct RIDevice &device, struct RICmd &cmd, struct RITexture *image,
                             const float color[4]) {
  (void)device;
  if (!image || mtlc_texture_is_nil(image->mtl.texture))
    return;
  assert(mtlc_render_command_encoder_is_nil(cmd.mtl.render) &&
         "clearStorageImage inside a rendering scope");
  RIMTL_CloseTransientEncoder(cmd);
  RIMTLAutoreleasePool pool;
  // Storage textures carry RenderTarget usage (see RIMTL_CreateTexture) so a
  // load-action clear of mip 0 / layer 0 stands in for a UAV clear.
  struct mtlc_render_pass_descriptor rp = mtlc_render_pass_descriptor_new();
  struct mtlc_render_pass_color_attachment_descriptor ca =
      mtlc_render_pass_color_attachment_descriptor_array_object(
          mtlc_render_pass_descriptor_color_attachments(rp), 0);
  mtlc_render_pass_color_attachment_descriptor_set_texture(ca, image->mtl.texture);
  mtlc_render_pass_color_attachment_descriptor_set_load_action(ca, MTLC_LOAD_ACTION_CLEAR);
  mtlc_render_pass_color_attachment_descriptor_set_store_action(ca, MTLC_STORE_ACTION_STORE);
  struct mtlc_clear_color cc = {color[0], color[1], color[2], color[3]};
  mtlc_render_pass_color_attachment_descriptor_set_clear_color(ca, cc);
  struct mtlc_render_command_encoder enc = mtlc_command_buffer_render_command_encoder(cmd.mtl.cmdBuffer, rp);
  mtlc_render_command_encoder_end_encoding(enc);
  ++cmd.mtl.encoderEpoch;
}

void RIMTL_GenerateMipmaps(struct RICmd &cmd, struct RITexture *texture) {
  if (!texture || mtlc_texture_is_nil(texture->mtl.texture) || texture->mtl.mipNum <= 1)
    return;
  struct mtlc_blit_command_encoder blit = RIMTL_BlitEncoder(cmd);
  mtlc_blit_command_encoder_generate_mipmaps(blit, texture->mtl.texture);
}

// =============================================================================
// Occlusion queries
// =============================================================================

bool RIMTL_QueryPoolInit(struct RIDevice &device, struct RIQueryPool &pool, uint32_t queryCount) {
  const uint64_t bytes = (uint64_t)queryCount * sizeof(uint64_t);
  if (mtlc_buffer_is_nil(device.mtl.visibilityBuffer) || !queryCount ||
      device.mtl.visibilityUsed + bytes > device.mtl.visibilityCapacity) {
    hpl::Warning("RI MTL: visibility buffer exhausted (%u queries requested)\n", queryCount);
    return false;
  }
  pool.mtl.base = device.mtl.visibilityUsed;
  device.mtl.visibilityUsed += (uint32_t)bytes;
  memset((uint8_t *)mtlc_buffer_contents(device.mtl.visibilityBuffer) + pool.mtl.base, 0, bytes);
  return true;
}

void RIMTL_QueryPoolDispose(struct RIDevice &device, struct RIQueryPool &pool) {
  (void)device;
  pool.mtl.base = UINT32_MAX;
}

bool RIMTL_QueryPoolResults(struct RIDevice &device, struct RIQueryPool &pool, uint32_t first,
                            uint32_t count, uint64_t *results) {
  if (pool.mtl.base == UINT32_MAX || mtlc_buffer_is_nil(device.mtl.visibilityBuffer) || !results)
    return false;
  const uint8_t *base = (const uint8_t *)mtlc_buffer_contents(device.mtl.visibilityBuffer);
  memcpy(results, base + pool.mtl.base + (uint64_t)first * sizeof(uint64_t),
         (size_t)count * sizeof(uint64_t));
  return true;
}

void RIMTL_ResetQueryPool(struct RICmd &cmd, struct RIQueryPool &pool, uint32_t first,
                          uint32_t count) {
  if (pool.mtl.base == UINT32_MAX || mtlc_buffer_is_nil(cmd.mtl.visibilityBuffer))
    return;
  struct mtlc_blit_command_encoder blit = RIMTL_BlitEncoder(cmd);
  struct ns_range range = {pool.mtl.base + (mtlc_uinteger)first * sizeof(uint64_t),
                           (mtlc_uinteger)count * sizeof(uint64_t)};
  mtlc_blit_command_encoder_fill_buffer(blit, cmd.mtl.visibilityBuffer, range, 0);
}

void RIMTL_BeginQuery(struct RICmd &cmd, struct RIQueryPool &pool, uint32_t index) {
  if (mtlc_render_command_encoder_is_nil(cmd.mtl.render) || pool.mtl.base == UINT32_MAX)
    return;
  mtlc_render_command_encoder_set_visibility_result_mode(
      cmd.mtl.render,
      pool.isPrecise() ? MTLC_VISIBILITY_RESULT_MODE_COUNTING : MTLC_VISIBILITY_RESULT_MODE_BOOLEAN,
      pool.mtl.base + (mtlc_uinteger)index * sizeof(uint64_t));
}

void RIMTL_EndQuery(struct RICmd &cmd, struct RIQueryPool &pool, uint32_t index) {
  (void)pool;
  (void)index;
  if (mtlc_render_command_encoder_is_nil(cmd.mtl.render))
    return;
  mtlc_render_command_encoder_set_visibility_result_mode(cmd.mtl.render,
                                                         MTLC_VISIBILITY_RESULT_MODE_DISABLED, 0);
}

#endif // DEVICE_IMPL_MTL
