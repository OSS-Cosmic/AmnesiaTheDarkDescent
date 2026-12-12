// Metal backend: renderer, adapter, device, queues, resources and command
// buffers. Commands that record into encoders live in RIMTLCommands.cpp;
// programs, pipelines and binding in RIMTLProgram.cpp.
#include "graphics/RIMTL.h"

#if DEVICE_IMPL_MTL

#include "RIMTLInternal.h"
#include "graphics/RIBuffer.h"
#include "graphics/RICommand.h"
#include "graphics/RICommandRingBuffer.h"
#include "graphics/RIDescriptor.h"
#include "graphics/RIFormat.h"
#include "graphics/RIRenderer.h"
#include "graphics/RITexture.h"
#include "graphics/RITextureView.h"
#include "graphics/RITimeline.h"
#include "system/LowLevelSystem.h"

#include <cstring>
#include <vector>

// =============================================================================
// Formats
// =============================================================================

enum mtlc_pixel_format RIFormatToMTL(uint32_t format) {
  switch (format) {
  case RI_FORMAT_A8_UNORM: return MTLC_PIXEL_FORMAT_A8UNORM;
  // Legacy luminance formats are expanded to R/RG by the uploader on every
  // backend except Vulkan; keep the same single/dual-channel mapping as D3D12.
  case RI_FORMAT_L8_UNORM:
  case RI_FORMAT_R8_UNORM: return MTLC_PIXEL_FORMAT_R8UNORM;
  case RI_FORMAT_L8_A8_UNORM:
  case RI_FORMAT_RG8_UNORM: return MTLC_PIXEL_FORMAT_RG8UNORM;
  case RI_FORMAT_R8_SNORM: return MTLC_PIXEL_FORMAT_R8SNORM;
  case RI_FORMAT_R8_UINT: return MTLC_PIXEL_FORMAT_R8UINT;
  case RI_FORMAT_R8_SINT: return MTLC_PIXEL_FORMAT_R8SINT;
  case RI_FORMAT_RG8_SNORM: return MTLC_PIXEL_FORMAT_RG8SNORM;
  case RI_FORMAT_RG8_UINT: return MTLC_PIXEL_FORMAT_RG8UINT;
  case RI_FORMAT_RG8_SINT: return MTLC_PIXEL_FORMAT_RG8SINT;
  case RI_FORMAT_BGRA8_UNORM: return MTLC_PIXEL_FORMAT_BGRA8UNORM;
  case RI_FORMAT_BGRA8_SRGB: return MTLC_PIXEL_FORMAT_BGRA8UNORM_SRGB;
  case RI_FORMAT_RGBA8_UNORM: return MTLC_PIXEL_FORMAT_RGBA8UNORM;
  case RI_FORMAT_RGBA8_SNORM: return MTLC_PIXEL_FORMAT_RGBA8SNORM;
  case RI_FORMAT_RGBA8_UINT: return MTLC_PIXEL_FORMAT_RGBA8UINT;
  case RI_FORMAT_RGBA8_SINT: return MTLC_PIXEL_FORMAT_RGBA8SINT;
  case RI_FORMAT_RGBA8_SRGB: return MTLC_PIXEL_FORMAT_RGBA8UNORM_SRGB;
  case RI_FORMAT_R16_UNORM: return MTLC_PIXEL_FORMAT_R16UNORM;
  case RI_FORMAT_R16_SNORM: return MTLC_PIXEL_FORMAT_R16SNORM;
  case RI_FORMAT_R16_UINT: return MTLC_PIXEL_FORMAT_R16UINT;
  case RI_FORMAT_R16_SINT: return MTLC_PIXEL_FORMAT_R16SINT;
  case RI_FORMAT_R16_SFLOAT: return MTLC_PIXEL_FORMAT_R16FLOAT;
  case RI_FORMAT_RG16_UNORM: return MTLC_PIXEL_FORMAT_RG16UNORM;
  case RI_FORMAT_RG16_SNORM: return MTLC_PIXEL_FORMAT_RG16SNORM;
  case RI_FORMAT_RG16_UINT: return MTLC_PIXEL_FORMAT_RG16UINT;
  case RI_FORMAT_RG16_SINT: return MTLC_PIXEL_FORMAT_RG16SINT;
  case RI_FORMAT_RG16_SFLOAT: return MTLC_PIXEL_FORMAT_RG16FLOAT;
  case RI_FORMAT_RGBA16_UNORM: return MTLC_PIXEL_FORMAT_RGBA16UNORM;
  case RI_FORMAT_RGBA16_SNORM: return MTLC_PIXEL_FORMAT_RGBA16SNORM;
  case RI_FORMAT_RGBA16_UINT: return MTLC_PIXEL_FORMAT_RGBA16UINT;
  case RI_FORMAT_RGBA16_SINT: return MTLC_PIXEL_FORMAT_RGBA16SINT;
  case RI_FORMAT_RGBA16_SFLOAT: return MTLC_PIXEL_FORMAT_RGBA16FLOAT;
  case RI_FORMAT_R32_UINT: return MTLC_PIXEL_FORMAT_R32UINT;
  case RI_FORMAT_R32_SINT: return MTLC_PIXEL_FORMAT_R32SINT;
  case RI_FORMAT_R32_SFLOAT: return MTLC_PIXEL_FORMAT_R32FLOAT;
  case RI_FORMAT_RG32_UINT: return MTLC_PIXEL_FORMAT_RG32UINT;
  case RI_FORMAT_RG32_SINT: return MTLC_PIXEL_FORMAT_RG32SINT;
  case RI_FORMAT_RG32_SFLOAT: return MTLC_PIXEL_FORMAT_RG32FLOAT;
  case RI_FORMAT_RGBA32_UINT: return MTLC_PIXEL_FORMAT_RGBA32UINT;
  case RI_FORMAT_RGBA32_SINT: return MTLC_PIXEL_FORMAT_RGBA32SINT;
  case RI_FORMAT_RGBA32_SFLOAT: return MTLC_PIXEL_FORMAT_RGBA32FLOAT;
  case RI_FORMAT_R10_G10_B10_A2_UNORM: return MTLC_PIXEL_FORMAT_RGB10A2UNORM;
  case RI_FORMAT_R10_G10_B10_A2_UINT: return MTLC_PIXEL_FORMAT_RGB10A2UINT;
  case RI_FORMAT_R11_G11_B10_UFLOAT: return MTLC_PIXEL_FORMAT_RG11B10FLOAT;
  case RI_FORMAT_R9_G9_B9_E5_UNORM: return MTLC_PIXEL_FORMAT_RGB9E5FLOAT;
  // Packed 16-bit formats exist on Apple GPUs only.
  case RI_FORMAT_R5_G6_B5_UNORM: return MTLC_PIXEL_FORMAT_B5G6R5UNORM;
  case RI_FORMAT_R5_G5_B5_A1_UNORM: return MTLC_PIXEL_FORMAT_BGR5A1UNORM;
  case RI_FORMAT_R4_G4_B4_A4_UNORM: return MTLC_PIXEL_FORMAT_ABGR4UNORM;
  case RI_FORMAT_BC1_RGBA_UNORM: return MTLC_PIXEL_FORMAT_BC1_RGBA;
  case RI_FORMAT_BC1_RGBA_SRGB: return MTLC_PIXEL_FORMAT_BC1_RGBA_SRGB;
  case RI_FORMAT_BC2_RGBA_UNORM: return MTLC_PIXEL_FORMAT_BC2_RGBA;
  case RI_FORMAT_BC2_RGBA_SRGB: return MTLC_PIXEL_FORMAT_BC2_RGBA_SRGB;
  case RI_FORMAT_BC3_RGBA_UNORM: return MTLC_PIXEL_FORMAT_BC3_RGBA;
  case RI_FORMAT_BC3_RGBA_SRGB: return MTLC_PIXEL_FORMAT_BC3_RGBA_SRGB;
  case RI_FORMAT_BC4_R_UNORM: return MTLC_PIXEL_FORMAT_BC4_RUNORM;
  case RI_FORMAT_BC4_R_SNORM: return MTLC_PIXEL_FORMAT_BC4_RSNORM;
  case RI_FORMAT_BC5_RG_UNORM: return MTLC_PIXEL_FORMAT_BC5_RGUNORM;
  case RI_FORMAT_BC5_RG_SNORM: return MTLC_PIXEL_FORMAT_BC5_RGSNORM;
  case RI_FORMAT_BC6H_RGB_UFLOAT: return MTLC_PIXEL_FORMAT_BC6H_RGBUFLOAT;
  case RI_FORMAT_BC6H_RGB_SFLOAT: return MTLC_PIXEL_FORMAT_BC6H_RGBFLOAT;
  case RI_FORMAT_BC7_RGBA_UNORM: return MTLC_PIXEL_FORMAT_BC7_RGBAUNORM;
  case RI_FORMAT_BC7_RGBA_SRGB: return MTLC_PIXEL_FORMAT_BC7_RGBAUNORM_SRGB;
  case RI_FORMAT_ETC1_R8G8B8_OES:
  case RI_FORMAT_ETC2_R8G8B8_UNORM: return MTLC_PIXEL_FORMAT_ETC2_RGB8;
  case RI_FORMAT_ETC2_R8G8B8_SRGB: return MTLC_PIXEL_FORMAT_ETC2_RGB8_SRGB;
  case RI_FORMAT_ETC2_R8G8B8A1_UNORM: return MTLC_PIXEL_FORMAT_ETC2_RGB8A1;
  case RI_FORMAT_ETC2_R8G8B8A1_SRGB: return MTLC_PIXEL_FORMAT_ETC2_RGB8A1_SRGB;
  case RI_FORMAT_ETC2_R8G8B8A8_UNORM: return MTLC_PIXEL_FORMAT_EAC_RGBA8;
  case RI_FORMAT_ETC2_R8G8B8A8_SRGB: return MTLC_PIXEL_FORMAT_EAC_RGBA8_SRGB;
  case RI_FORMAT_ETC2_EAC_R11_UNORM: return MTLC_PIXEL_FORMAT_EAC_R11UNORM;
  case RI_FORMAT_ETC2_EAC_R11_SNORM: return MTLC_PIXEL_FORMAT_EAC_R11SNORM;
  case RI_FORMAT_ETC2_EAC_R11G11_UNORM: return MTLC_PIXEL_FORMAT_EAC_RG11UNORM;
  case RI_FORMAT_ETC2_EAC_R11G11_SNORM: return MTLC_PIXEL_FORMAT_EAC_RG11SNORM;
  case RI_FORMAT_D16_UNORM: return MTLC_PIXEL_FORMAT_DEPTH16UNORM;
  case RI_FORMAT_D32_SFLOAT: return MTLC_PIXEL_FORMAT_DEPTH32FLOAT;
  // Apple GPUs have no 24-bit depth and no D16S8; every combined
  // depth-stencil format becomes Depth32Float_Stencil8.
  case RI_FORMAT_D16_UNORM_S8_UINT:
  case RI_FORMAT_D24_UNORM_S8_UINT:
  case RI_FORMAT_D32_SFLOAT_S8_UINT:
  case RI_FORMAT_D32_SFLOAT_S8_UINT_X24: return MTLC_PIXEL_FORMAT_DEPTH32FLOAT_STENCIL8;
  // Depth-aspect reads of a combined texture sample the combined format;
  // Metal has no depth-only view of a depth-stencil texture.
  case RI_FORMAT_R24_UNORM_X8:
  case RI_FORMAT_R32_SFLOAT_X8_X24: return MTLC_PIXEL_FORMAT_DEPTH32FLOAT_STENCIL8;
  // Stencil-aspect reads.
  case RI_FORMAT_X24_R8_UINT:
  case RI_FORMAT_X32_R8_UINT_X24: return MTLC_PIXEL_FORMAT_X32_STENCIL8;
  // 24/48-bit RGB has no Metal format; Texture.cpp expands these to RGBA via
  // to_image_supported_format before they reach the device.
  default: return MTLC_PIXEL_FORMAT_INVALID;
  }
}

enum mtlc_vertex_format RIFormatToMTLVertexFormat(uint32_t format) {
  switch (format) {
  case RI_FORMAT_R8_UNORM: return MTLC_VERTEX_FORMAT_UCHAR_NORMALIZED;
  case RI_FORMAT_R8_SNORM: return MTLC_VERTEX_FORMAT_CHAR_NORMALIZED;
  case RI_FORMAT_R8_UINT: return MTLC_VERTEX_FORMAT_UCHAR;
  case RI_FORMAT_R8_SINT: return MTLC_VERTEX_FORMAT_CHAR;
  case RI_FORMAT_RG8_UNORM: return MTLC_VERTEX_FORMAT_UCHAR2_NORMALIZED;
  case RI_FORMAT_RG8_SNORM: return MTLC_VERTEX_FORMAT_CHAR2_NORMALIZED;
  case RI_FORMAT_RG8_UINT: return MTLC_VERTEX_FORMAT_UCHAR2;
  case RI_FORMAT_RG8_SINT: return MTLC_VERTEX_FORMAT_CHAR2;
  case RI_FORMAT_RGBA8_UNORM: return MTLC_VERTEX_FORMAT_UCHAR4_NORMALIZED;
  case RI_FORMAT_BGRA8_UNORM: return MTLC_VERTEX_FORMAT_UCHAR4_NORMALIZED_BGRA;
  case RI_FORMAT_RGBA8_SNORM: return MTLC_VERTEX_FORMAT_CHAR4_NORMALIZED;
  case RI_FORMAT_RGBA8_UINT: return MTLC_VERTEX_FORMAT_UCHAR4;
  case RI_FORMAT_RGBA8_SINT: return MTLC_VERTEX_FORMAT_CHAR4;
  case RI_FORMAT_R16_UNORM: return MTLC_VERTEX_FORMAT_USHORT_NORMALIZED;
  case RI_FORMAT_R16_SNORM: return MTLC_VERTEX_FORMAT_SHORT_NORMALIZED;
  case RI_FORMAT_R16_UINT: return MTLC_VERTEX_FORMAT_USHORT;
  case RI_FORMAT_R16_SINT: return MTLC_VERTEX_FORMAT_SHORT;
  case RI_FORMAT_R16_SFLOAT: return MTLC_VERTEX_FORMAT_HALF;
  case RI_FORMAT_RG16_UNORM: return MTLC_VERTEX_FORMAT_USHORT2_NORMALIZED;
  case RI_FORMAT_RG16_SNORM: return MTLC_VERTEX_FORMAT_SHORT2_NORMALIZED;
  case RI_FORMAT_RG16_UINT: return MTLC_VERTEX_FORMAT_USHORT2;
  case RI_FORMAT_RG16_SINT: return MTLC_VERTEX_FORMAT_SHORT2;
  case RI_FORMAT_RG16_SFLOAT: return MTLC_VERTEX_FORMAT_HALF2;
  case RI_FORMAT_RGBA16_UNORM: return MTLC_VERTEX_FORMAT_USHORT4_NORMALIZED;
  case RI_FORMAT_RGBA16_SNORM: return MTLC_VERTEX_FORMAT_SHORT4_NORMALIZED;
  case RI_FORMAT_RGBA16_UINT: return MTLC_VERTEX_FORMAT_USHORT4;
  case RI_FORMAT_RGBA16_SINT: return MTLC_VERTEX_FORMAT_SHORT4;
  case RI_FORMAT_RGBA16_SFLOAT: return MTLC_VERTEX_FORMAT_HALF4;
  case RI_FORMAT_R32_UINT: return MTLC_VERTEX_FORMAT_UINT;
  case RI_FORMAT_R32_SINT: return MTLC_VERTEX_FORMAT_INT;
  case RI_FORMAT_R32_SFLOAT: return MTLC_VERTEX_FORMAT_FLOAT;
  case RI_FORMAT_RG32_UINT: return MTLC_VERTEX_FORMAT_UINT2;
  case RI_FORMAT_RG32_SINT: return MTLC_VERTEX_FORMAT_INT2;
  case RI_FORMAT_RG32_SFLOAT: return MTLC_VERTEX_FORMAT_FLOAT2;
  case RI_FORMAT_RGB32_UINT: return MTLC_VERTEX_FORMAT_UINT3;
  case RI_FORMAT_RGB32_SINT: return MTLC_VERTEX_FORMAT_INT3;
  case RI_FORMAT_RGB32_SFLOAT: return MTLC_VERTEX_FORMAT_FLOAT3;
  case RI_FORMAT_RGBA32_UINT: return MTLC_VERTEX_FORMAT_UINT4;
  case RI_FORMAT_RGBA32_SINT: return MTLC_VERTEX_FORMAT_INT4;
  case RI_FORMAT_RGBA32_SFLOAT: return MTLC_VERTEX_FORMAT_FLOAT4;
  case RI_FORMAT_R10_G10_B10_A2_UNORM: return MTLC_VERTEX_FORMAT_UINT1010102_NORMALIZED;
  case RI_FORMAT_R11_G11_B10_UFLOAT: return MTLC_VERTEX_FORMAT_FLOAT_RG11B10;
  case RI_FORMAT_R9_G9_B9_E5_UNORM: return MTLC_VERTEX_FORMAT_FLOAT_RGB9E5;
  default: return MTLC_VERTEX_FORMAT_INVALID;
  }
}

bool RIMTL_FormatHasDepth(enum mtlc_pixel_format format) {
  switch (format) {
  case MTLC_PIXEL_FORMAT_DEPTH16UNORM:
  case MTLC_PIXEL_FORMAT_DEPTH32FLOAT:
  case MTLC_PIXEL_FORMAT_DEPTH24UNORM_STENCIL8:
  case MTLC_PIXEL_FORMAT_DEPTH32FLOAT_STENCIL8: return true;
  default: return false;
  }
}

bool RIMTL_FormatHasStencil(enum mtlc_pixel_format format) {
  switch (format) {
  case MTLC_PIXEL_FORMAT_STENCIL8:
  case MTLC_PIXEL_FORMAT_DEPTH24UNORM_STENCIL8:
  case MTLC_PIXEL_FORMAT_DEPTH32FLOAT_STENCIL8:
  case MTLC_PIXEL_FORMAT_X32_STENCIL8:
  case MTLC_PIXEL_FORMAT_X24_STENCIL8: return true;
  default: return false;
  }
}

// =============================================================================
// Renderer / adapters
// =============================================================================

int RIMTL_InitRenderer(struct RIRenderer &renderer, const struct RIBackendInit *init) {
  (void)init;
  RIMTLAutoreleasePool pool;
  renderer.mtl.device = mtlc_create_system_default_device();
  if (mtlc_device_is_nil(renderer.mtl.device)) {
    hpl::Error("RI MTL: MTLCreateSystemDefaultDevice returned nil\n");
    return RI_FAIL;
  }
  hpl::Log("RI MTL: system device %s (API validation: MTL_DEBUG_LAYER=1)\n",
           ns_string_utf8(mtlc_device_name(renderer.mtl.device)));
  return RI_SUCCESS;
}

void RIMTL_ShutdownRenderer(struct RIRenderer &renderer) {
  if (!mtlc_device_is_nil(renderer.mtl.device))
    mtlc_device_release(renderer.mtl.device);
  renderer.mtl.device = mtlc_device_from_id(nullptr);
}

static void ri_mtl_copy_ns_string(char *dst, size_t cap, struct ns_string s) {
  const char *utf8 = ns_string_is_nil(s) ? nullptr : ns_string_utf8(s);
  snprintf(dst, cap, "%s", utf8 ? utf8 : "Apple Metal device");
}

static void ri_mtl_populate_adapter(struct mtlc_device dev, RIPhysicalAdapter &a) {
  ri_mtl_copy_ns_string(a.name, sizeof(a.name), mtlc_device_name(dev));
  a.luid = mtlc_device_registry_id(dev);
  const bool unified = mtlc_device_has_unified_memory(dev);
  const bool apple = mtlc_device_supports_family(dev, MTLC_GPU_FAMILY_APPLE7);
  const bool metal3 = mtlc_device_supports_family(dev, MTLC_GPU_FAMILY_METAL3);
  a.videoMemorySize = mtlc_device_recommended_max_working_set_size(dev);
  a.systemMemorySize = unified ? a.videoMemorySize : 0;
  a.vendor = RI_UNKNOWN;
  a.type = unified ? RI_ADAPTER_TYPE_INTEGRATED_GPU : RI_ADAPTER_TYPE_DISCRETE_GPU;
  a.presetLevel = RI_GPU_PRESET_HIGH;

  a.viewportMaxNum = 16;
  a.viewportBoundsRange[0] = -32768;
  a.viewportBoundsRange[1] = 32767;
  a.attachmentMaxDim = 16384;
  a.attachmentLayerMaxNum = 2048;
  a.colorAttachmentMaxNum = RI_MTL_MAX_COLOR_ATTACHMENTS;
  a.colorSampleMaxNum = a.depthSampleMaxNum = a.stencilSampleMaxNum = 4;
  a.zeroAttachmentsSampleMaxNum = 4;
  a.textureColorSampleMaxNum = a.textureIntegerSampleMaxNum = 4;
  a.textureDepthSampleMaxNum = a.textureStencilSampleMaxNum = 4;
  a.storageTextureSampleMaxNum = 1;
  a.texture1DMaxDim = 16384;
  a.texture2DMaxDim = 16384;
  a.texture3DMaxDim = 2048;
  a.textureArrayLayerMaxNum = 2048;
  a.typedBufferMaxDim = 1u << 26;
  a.bufferMaxSize = mtlc_device_max_buffer_length(dev);
  a.constantBufferMaxRange = 1u << 30;
  a.storageBufferMaxRange = 0xFFFFFFFFu;
  a.memoryAllocationMaxNum = 0xFFFFFFFFu;
  a.samplerAllocationMaxNum = 2048;
  a.bufferTextureGranularity = 1;
  // Blit copies need bytesPerRow to be a multiple of the texel size; 256
  // matches D3D12 and keeps the shared uploader math backend-neutral.
  a.uploadBufferTextureRowAlignment = 256;
  a.uploadBufferOffsetAlignment = 512;
  a.bufferShaderResourceOffsetAlignment = 16;
  a.constantBufferOffsetAlignment = 256;

  a.pipelineLayoutDescriptorSetMaxNum = 4;
  a.pipelineLayoutRootConstantMaxSize = 4096; // set*Bytes limit
  a.pipelineLayoutRootDescriptorMaxNum = 31;
  a.descriptorSetSamplerMaxNum = 2048;
  a.descriptorSetConstantBufferMaxNum = 500000;
  a.descriptorSetStorageBufferMaxNum = 500000;
  a.descriptorSetTextureMaxNum = 500000;
  a.descriptorSetStorageTextureMaxNum = 500000;
  a.perStageDescriptorSamplerMaxNum = 16;
  a.perStageDescriptorConstantBufferMaxNum = 31;
  a.perStageDescriptorStorageBufferMaxNum = 31;
  a.perStageDescriptorTextureMaxNum = 128;
  a.perStageDescriptorStorageTextureMaxNum = 8;
  a.perStageResourceMaxNum = 500000;

  a.vertexShaderAttributeMaxNum = 31;
  a.vertexShaderStreamMaxNum = RI_MTL_MAX_VERTEX_BUFFERS;
  a.vertexShaderOutputComponentMaxNum = 124;
  a.fragmentShaderInputComponentMaxNum = 124;
  a.fragmentShaderOutputAttachmentMaxNum = RI_MTL_MAX_COLOR_ATTACHMENTS;
  a.fragmentShaderDualSourceAttachmentMaxNum = 1;

  const struct mtlc_size tg = mtlc_device_max_threads_per_threadgroup(dev);
  a.computeShaderSharedMemoryMaxSize = (uint32_t)mtlc_device_max_threadgroup_memory_length(dev);
  a.computeShaderWorkGroupMaxNum[0] = a.computeShaderWorkGroupMaxNum[1] =
      a.computeShaderWorkGroupMaxNum[2] = 65535;
  a.computeShaderWorkGroupInvocationMaxNum = 1024;
  a.computeShaderWorkGroupMaxDim[0] = (uint32_t)tg.width;
  a.computeShaderWorkGroupMaxDim[1] = (uint32_t)tg.height;
  a.computeShaderWorkGroupMaxDim[2] = (uint32_t)tg.depth;

  a.viewportPrecisionBits = 8;
  a.subPixelPrecisionBits = 8;
  a.subTexelPrecisionBits = 8;
  a.mipmapPrecisionBits = 8;
  // GPU timestamps are not wired (RIGpuProfiler is off on Metal); report the
  // nanosecond domain MTLCommandBuffer.GPUStartTime is expressed in.
  a.timestampFrequencyHz = 1000000000ull;
  a.drawIndirectMaxNum = 0xFFFFFFFFu;
  a.samplerLodBiasMin = -16.0f;
  a.samplerLodBiasMax = 15.99f;
  a.samplerAnisotropyMax = 16.0f;
  a.texelOffsetMin = -8;
  a.texelOffsetMax = 7;
  a.texelGatherOffsetMin = -8;
  a.texelGatherOffsetMax = 7;
  a.clipDistanceMaxNum = 8;
  a.cullDistanceMaxNum = 0;
  a.combinedClipAndCullDistanceMaxNum = 8;

  // No ray tracing: Slang cannot target Metal RT, so Hybrid stays off.
  a.rayTracingTier = 0;
  // Bindless through tier-2 argument buffers holding MTLResourceIDs.
  const enum mtlc_argument_buffers_tier abTier = mtlc_device_argument_buffers_support(dev);
  a.bindlessTier = (abTier >= MTLC_ARGUMENT_BUFFERS_TIER2 && metal3) ? 1 : 0;

  a.isTextureFilterMinMaxSupported = 0;
  a.isLogicFuncSupported = 0;
  a.isDepthBoundsTestSupported = 0;
  a.isDrawIndirectCountSupported = 0;
  a.isIndependentFrontAndBackStencilReferenceAndMasksSupported = 1;
  a.isCopyQueueTimestampSupported = 0;
  a.isEnchancedBarrierSupported = 1; // no layouts to track
  a.isMemoryTier2Supported = 1;
  a.isDynamicDepthBiasSupported = 1;
  a.isViewportOriginBottomLeftSupported = 0;
  a.isRegionResolveSupported = 0;
  a.isShaderNativeI16Supported = 1;
  a.isShaderNativeF16Supported = 1;
  a.isShaderNativeI32Supported = 1;
  a.isShaderNativeF32Supported = 1;
  a.isShaderNativeI64Supported = 1;
  a.isShaderNativeF64Supported = 0;
  a.isShaderAtomicsI16Supported = 0;
  a.isShaderAtomicsI32Supported = 1;
  a.isShaderAtomicsI64Supported = apple && mtlc_device_supports_family(dev, MTLC_GPU_FAMILY_APPLE8);

  a.isSwapChainSupported = 1;
  a.isBufferDeviceAddressSupported = metal3 ? 1 : 0;
  // Structured buffers and pointers are emitted packed by slangc for Metal,
  // which is the scalar layout the shaders rely on.
  a.isShaderStorageScalarLayoutSupported = 1;
  a.isDynamicRenderingSupported = 1;
  a.isRayTracingSupported = 0;
  a.isRayQuerySupported = 0;
  a.isComputeShaderDerivativesSupported = 1;

  a.mtl.device = dev.obj;
  a.mtl.argumentBuffersTier = (uint8_t)abTier;
  a.mtl.hasUnifiedMemory = unified ? 1 : 0;
  a.mtl.isMetal3 = metal3 ? 1 : 0;
  a.mtl.isAppleGPU = apple ? 1 : 0;
}

int RIMTL_EnumerateAdapters(struct RIRenderer &renderer, struct RIPhysicalAdapter *adapters,
                            uint32_t *numAdapters) {
  if (!numAdapters || mtlc_device_is_nil(renderer.mtl.device))
    return RI_FAIL;
  RIMTLAutoreleasePool pool;
  // Only the system default device: Apple Silicon has exactly one GPU, and
  // the engine targets nothing else on macOS.
  if (adapters && *numAdapters >= 1) {
    ri_mtl_populate_adapter(renderer.mtl.device, adapters[0]);
    hpl::Log("RI MTL: adapter '%s' registry=%llx unified=%u metal3=%u apple=%u argbuf-tier=%u "
             "working-set=%llu MiB\n",
             adapters[0].name, (unsigned long long)adapters[0].luid,
             adapters[0].mtl.hasUnifiedMemory,
             adapters[0].mtl.isMetal3, adapters[0].mtl.isAppleGPU,
             adapters[0].mtl.argumentBuffersTier + 1,
             (unsigned long long)(adapters[0].videoMemorySize >> 20));
    *numAdapters = 1;
  } else if (!adapters) {
    *numAdapters = 1;
  } else {
    *numAdapters = 0;
  }
  return RI_SUCCESS;
}

// =============================================================================
// Device / queues
// =============================================================================

static constexpr uint32_t RI_MTL_VISIBILITY_CAPACITY = 64u * 1024u * 8u; // 64K queries

int RIMTL_InitDevice(struct RIDevice &device, const struct RIDeviceDesc *init) {
  if (!init || !init->physicalAdapter || !init->physicalAdapter->mtl.device)
    return RI_INCOMPLETE_DEVICE;
  RIMTLAutoreleasePool pool;
  device.physicalAdapter = *init->physicalAdapter;
  device.mtl.device = mtlc_device_from_id(init->physicalAdapter->mtl.device);
  mtlc_device_retain(device.mtl.device);
  device.mtl.hasUnifiedMemory = device.physicalAdapter.mtl.hasUnifiedMemory;

  // Nothing ray-traced is serviceable; requests are declined, not fatal, so
  // cGraphics falls back to the Standard renderer.
  device.rayTracingEnabled = false;
  device.accelerationStructureEnabled = false;
  device.rayTracingPipelineEnabled = false;
  device.rayQueryEnabled = false;
  device.occlusionQueryPreciseEnabled = true; // counting visibility mode
  device.computeShaderDerivativesEnabled = true;

  // One serial MTLCommandQueue backs every RI queue slot. Metal's automatic
  // hazard tracking then orders work across "queues" the way the engine's
  // timeline waits expect, without cross-queue event round trips. Each slot
  // keeps its own completion event so ring tokens stay per-queue.
  struct mtlc_command_queue queue = mtlc_device_new_command_queue(device.mtl.device);
  if (mtlc_command_queue_is_nil(queue)) {
    RIMTL_DisposeDevice(device);
    return RI_FAIL;
  }
  mtlc_command_queue_set_label(queue, ri_mtl_str("HPL2 RI queue"));
  for (uint32_t i = 0; i < RI_QUEUE_LEN; ++i) {
    if (i > 0)
      mtlc_command_queue_retain(queue);
    device.mtl.queues[i] = queue;
    RIQueue &q = device.queues[i];
    q.mtl.queue = queue;
    q.mtl.event = mtlc_device_new_shared_event(device.mtl.device);
    q.mtl.nextValue = 0;
    q.mtl.flags = RI_QUEUE_GRAPHICS_BIT | RI_QUEUE_COMPUTE_BIT | RI_QUEUE_TRANSFER_BIT;
    if (mtlc_shared_event_is_nil(q.mtl.event)) {
      RIMTL_DisposeDevice(device);
      return RI_FAIL;
    }
  }

  device.mtl.visibilityBuffer = mtlc_device_new_buffer(
      device.mtl.device, RI_MTL_VISIBILITY_CAPACITY, MTLC_RESOURCE_STORAGE_MODE_SHARED);
  if (mtlc_buffer_is_nil(device.mtl.visibilityBuffer)) {
    RIMTL_DisposeDevice(device);
    return RI_FAIL;
  }
  mtlc_buffer_set_label(device.mtl.visibilityBuffer, ri_mtl_str("RI visibility results"));
  device.mtl.visibilityCapacity = RI_MTL_VISIBILITY_CAPACITY;
  device.mtl.residency = new RIMTLResidency();
  device.mtl.visibilityUsed = 0;
  hpl::Log("RI MTL: device ready (single serial queue, unified=%u)\n",
           device.mtl.hasUnifiedMemory);
  return RI_SUCCESS;
}

void RIMTL_DisposeDevice(struct RIDevice &device) {
  for (uint32_t i = 0; i < RI_QUEUE_LEN; ++i) {
    RIQueue &q = device.queues[i];
    if (!mtlc_shared_event_is_nil(q.mtl.event))
      mtlc_shared_event_release(q.mtl.event);
    q.mtl.event = mtlc_shared_event_from_id(nullptr);
    if (!mtlc_command_queue_is_nil(device.mtl.queues[i]))
      mtlc_command_queue_release(device.mtl.queues[i]);
    device.mtl.queues[i] = mtlc_command_queue_from_id(nullptr);
    q.mtl.queue = mtlc_command_queue_from_id(nullptr);
  }
  delete device.mtl.residency;
  device.mtl.residency = nullptr;
  if (!mtlc_buffer_is_nil(device.mtl.visibilityBuffer))
    mtlc_buffer_release(device.mtl.visibilityBuffer);
  device.mtl.visibilityBuffer = mtlc_buffer_from_id(nullptr);
  if (!mtlc_device_is_nil(device.mtl.device))
    mtlc_device_release(device.mtl.device);
  device.mtl.device = mtlc_device_from_id(nullptr);
}

bool RIMTL_DeviceIsValid(const struct RIDevice &device) {
  return !mtlc_device_is_nil(device.mtl.device);
}

bool RIMTL_QueryMemoryStats(const struct RIDevice &device, struct RIMemoryStats *out) {
  if (!out || mtlc_device_is_nil(device.mtl.device))
    return false;
  memset(out, 0, sizeof(*out));
  out->localUsage = mtlc_device_current_allocated_size(device.mtl.device);
  out->localBudget = mtlc_device_recommended_max_working_set_size(device.mtl.device);
  out->allocatorBlockBytes = out->localUsage;
  out->allocatorAllocationBytes = out->localUsage;
  return true;
}

void RIMTL_QueueWaitIdle(struct RIDevice &device, struct RIQueue &queue) {
  (void)device;
  if (mtlc_command_queue_is_nil(queue.mtl.queue))
    return;
  RIMTLAutoreleasePool pool;
  // The queue is serial: an empty command buffer completes after everything
  // committed before it.
  struct mtlc_command_buffer cb = mtlc_command_queue_command_buffer(queue.mtl.queue);
  mtlc_command_buffer_commit(cb);
  mtlc_command_buffer_wait_until_completed(cb);
}

static struct mtlc_shared_event ri_mtl_timeline_event(const RITimelineOp &op) {
  return op.timeline ? op.timeline->mtl.event : mtlc_shared_event_from_id(nullptr);
}

// Runs on a Metal thread when a submitted command buffer finishes. GPU faults
// and hangs (watchdog timeouts) only surface here, so report them loudly.
static void ri_mtl_cmd_completed(void *ctx) {
  struct mtlc_command_buffer cb = mtlc_command_buffer_from_id(ctx);
  if (mtlc_command_buffer_status(cb) == MTLC_COMMAND_BUFFER_STATUS_ERROR) {
    RIMTLAutoreleasePool pool;
    struct ns_error err = mtlc_command_buffer_error(cb);
    fprintf(stderr, "RI MTL: command buffer failed: %s\n",
            ns_error_is_nil(err) ? "unknown error"
                                 : ns_string_utf8(ns_error_localized_description(err)));
    hpl::Error("RI MTL: command buffer failed: %s\n",
               ns_error_is_nil(err) ? "unknown error"
                                    : ns_string_utf8(ns_error_localized_description(err)));
  }
  mtlc_command_buffer_release(cb);
}

enum RIResult_e RIMTL_QueueSubmit(struct RIDevice &device, struct RIQueue &queue,
                                  const struct RISubmitDesc &desc) {
  (void)device;
  if (mtlc_command_queue_is_nil(queue.mtl.queue))
    return RI_FAIL;
  RIMTLAutoreleasePool pool;

  // Waits must precede the batch's work, but each RICmd's command buffer was
  // recorded long before the waits were known, so they go in a leading
  // command buffer. Values already reached on the CPU-visible event skip it.
  bool needWait = false;
  for (uint32_t i = 0; i < desc.waitCount; ++i) {
    struct mtlc_shared_event ev = ri_mtl_timeline_event(desc.waits[i]);
    if (!mtlc_shared_event_is_nil(ev) &&
        mtlc_shared_event_signaled_value(ev) < desc.waits[i].value)
      needWait = true;
  }
  if (needWait) {
    struct mtlc_command_buffer wcb = mtlc_command_queue_command_buffer(queue.mtl.queue);
    for (uint32_t i = 0; i < desc.waitCount; ++i) {
      struct mtlc_shared_event ev = ri_mtl_timeline_event(desc.waits[i]);
      if (!mtlc_shared_event_is_nil(ev))
        mtlc_command_buffer_encode_wait_for_event(wcb, ev, desc.waits[i].value);
    }
    mtlc_command_buffer_commit(wcb);
  }

  // The last command buffer carries the signals; a batch with none gets an
  // empty one so signals and completion still land in queue order.
  struct mtlc_command_buffer tail = mtlc_command_buffer_from_id(nullptr);
  bool tailOwned = false;
  for (int32_t i = (int32_t)desc.cmdCount - 1; i >= 0; --i) {
    if (desc.cmds[i] && !mtlc_command_buffer_is_nil(desc.cmds[i]->mtl.cmdBuffer)) {
      tail = desc.cmds[i]->mtl.cmdBuffer;
      break;
    }
  }
  if (mtlc_command_buffer_is_nil(tail) && (desc.signalCount > 0 || desc.completion)) {
    tail = mtlc_command_queue_command_buffer(queue.mtl.queue);
    tailOwned = true;
  }

  if (!mtlc_command_buffer_is_nil(tail)) {
    for (uint32_t i = 0; i < desc.signalCount; ++i) {
      struct mtlc_shared_event ev = ri_mtl_timeline_event(desc.signals[i]);
      if (!mtlc_shared_event_is_nil(ev))
        mtlc_command_buffer_encode_signal_event(tail, ev, desc.signals[i].value);
    }
  }
  uint64_t stamped = 0;
  if (desc.completion && !mtlc_command_buffer_is_nil(tail)) {
    stamped = ++queue.mtl.nextValue;
    mtlc_command_buffer_encode_signal_event(tail, queue.mtl.event, stamped);
  }

  for (uint32_t i = 0; i < desc.cmdCount; ++i) {
    RICmd *cmd = desc.cmds[i];
    if (!cmd || mtlc_command_buffer_is_nil(cmd->mtl.cmdBuffer))
      continue;
    // end() closed every encoder; committing transfers the queue's reference,
    // so the retained one from begin() is dropped here.
    mtlc_command_buffer_retain(cmd->mtl.cmdBuffer); // released by the handler
    mtlc_command_buffer_add_completed_handler(cmd->mtl.cmdBuffer, ri_mtl_cmd_completed,
                                              cmd->mtl.cmdBuffer.obj);
    mtlc_command_buffer_commit(cmd->mtl.cmdBuffer);
    mtlc_command_buffer_release(cmd->mtl.cmdBuffer);
    cmd->mtl.cmdBuffer = mtlc_command_buffer_from_id(nullptr);
  }
  if (tailOwned)
    mtlc_command_buffer_commit(tail);

  if (desc.completion && stamped) {
    desc.completion->mtl.event = queue.mtl.event;
    desc.completion->mtl.value = stamped;
    if (desc.completion->mtl.backingEvent)
      *desc.completion->mtl.backingEvent = queue.mtl.event;
    if (desc.completion->mtl.backingValue)
      *desc.completion->mtl.backingValue = stamped;
  }
  return RI_SUCCESS;
}

// =============================================================================
// Buffers
// =============================================================================

int RIMTL_CreateBuffer(struct RIDevice &device, const struct RIBufferDesc &desc,
                       struct RIBuffer &out) {
  RIMTLAutoreleasePool pool;
  mtlc_uinteger options = 0;
  enum mtlc_storage_mode mode = MTLC_STORAGE_MODE_PRIVATE;
  switch (desc.location) {
  case RI_MEMORY_DEVICE:
    mode = MTLC_STORAGE_MODE_PRIVATE;
    options = MTLC_RESOURCE_STORAGE_MODE_PRIVATE;
    break;
  case RI_MEMORY_HOST_UPLOAD:
    // Shared is coherent on unified memory; discrete GPUs would want
    // Managed + didModifyRange, which FlushBufferRange already handles.
    mode = device.mtl.hasUnifiedMemory ? MTLC_STORAGE_MODE_SHARED : MTLC_STORAGE_MODE_MANAGED;
    options = (device.mtl.hasUnifiedMemory ? MTLC_RESOURCE_STORAGE_MODE_SHARED
                                           : MTLC_RESOURCE_STORAGE_MODE_MANAGED) |
              MTLC_RESOURCE_CPU_CACHE_MODE_WRITE_COMBINED;
    break;
  case RI_MEMORY_HOST_READBACK:
    mode = MTLC_STORAGE_MODE_SHARED;
    options = MTLC_RESOURCE_STORAGE_MODE_SHARED;
    break;
  }
  // Metal rejects zero-length buffers.
  const uint64_t size = desc.size ? desc.size : 4;
  out.mtl.buffer = mtlc_device_new_buffer(device.mtl.device, (mtlc_uinteger)size, options);
  if (mtlc_buffer_is_nil(out.mtl.buffer)) {
    hpl::Error("RI MTL: newBufferWithLength(%llu) failed\n", (unsigned long long)size);
    return RI_FAIL;
  }
  out.mtl.storageMode = (uint8_t)mode;
  out.mtl.location = (uint8_t)desc.location;
  out.mtl.gpuAddress = device.physicalAdapter.mtl.isMetal3 ? mtlc_buffer_gpu_address(out.mtl.buffer) : 0;
  out.mappedAddress =
      mode == MTLC_STORAGE_MODE_PRIVATE ? nullptr : mtlc_buffer_contents(out.mtl.buffer);
  // Anything a shader may reach by address rather than through a bound slot.
  if (desc.usage & (RI_BUFFER_USAGE_DEVICE_ADDRESS | RI_BUFFER_USAGE_SHADER_RESOURCE |
                    RI_BUFFER_USAGE_SHADER_RESOURCE_STORAGE | RI_BUFFER_USAGE_VERTEX_BUFFER |
                    RI_BUFFER_USAGE_INDEX_BUFFER)) {
    RIMTL_ResidencyAdd(device, out.mtl.buffer.obj);
    out.mtl.resident = 1;
  }
  return RI_SUCCESS;
}

void RIMTL_ResidencyAdd(struct RIDevice &device, void *obj) {
  RIMTLResidency *r = device.mtl.residency;
  if (!r || !obj || r->index.count(obj))
    return;
  r->index[obj] = (uint32_t)r->objects.size();
  r->objects.push_back(obj);
}

void RIMTL_ResidencyRemove(struct RIDevice &device, void *obj) {
  RIMTLResidency *r = device.mtl.residency;
  if (!r || !obj)
    return;
  auto it = r->index.find(obj);
  if (it == r->index.end())
    return;
  // Swap-remove keeps the flat array dense.
  const uint32_t pos = it->second;
  void *last = r->objects.back();
  r->objects[pos] = last;
  r->index[last] = pos;
  r->objects.pop_back();
  r->index.erase(obj);
}

void RIMTL_DisposeBuffer(struct RIDevice &device, struct RIBuffer &buffer) {
  if (buffer.mtl.resident)
    RIMTL_ResidencyRemove(device, buffer.mtl.buffer.obj);
  buffer.mtl.resident = 0;
  if (!mtlc_buffer_is_nil(buffer.mtl.buffer))
    mtlc_buffer_release(buffer.mtl.buffer);
  buffer.mtl.buffer = mtlc_buffer_from_id(nullptr);
  buffer.mtl.gpuAddress = 0;
  buffer.mappedAddress = nullptr;
}

void RIMTL_SetBufferDebugName(struct RIDevice &device, struct RIBuffer &buffer, const char *name) {
  (void)device;
  if (mtlc_buffer_is_nil(buffer.mtl.buffer) || !name)
    return;
  RIMTLAutoreleasePool pool;
  mtlc_buffer_set_label(buffer.mtl.buffer, ri_mtl_str(name));
}

void RIMTL_FlushBufferRange(struct RIDevice &device, struct RIBuffer &buffer, uint64_t offset,
                            uint64_t size) {
  (void)device;
  if (buffer.mtl.storageMode != MTLC_STORAGE_MODE_MANAGED || mtlc_buffer_is_nil(buffer.mtl.buffer))
    return;
  const uint64_t length = mtlc_buffer_length(buffer.mtl.buffer);
  if (offset >= length)
    return;
  if (size == UINT64_MAX || offset + size > length)
    size = length - offset;
  struct ns_range range = {(mtlc_uinteger)offset, (mtlc_uinteger)size};
  mtlc_buffer_did_modify_range(buffer.mtl.buffer, range);
}

void RIMTL_InvalidateBufferRange(struct RIDevice &device, struct RIBuffer &buffer,
                                 uint64_t offset, uint64_t size) {
  // Readback buffers are Shared: coherent once the producing command buffer
  // has completed, which callers already wait for.
  (void)device;
  (void)buffer;
  (void)offset;
  (void)size;
}

// =============================================================================
// Textures / views / samplers
// =============================================================================

static enum mtlc_texture_type ri_mtl_resource_type(const RITextureDesc &desc) {
  const uint32_t layers = desc.layerNum ? desc.layerNum : 1;
  const uint32_t samples = desc.sampleCount ? desc.sampleCount : 1;
  switch (desc.type) {
  case RI_TEXTURE_1D: return layers > 1 ? MTLC_TEXTURE_TYPE_1D_ARRAY : MTLC_TEXTURE_TYPE_1D;
  case RI_TEXTURE_3D: return MTLC_TEXTURE_TYPE_3D;
  case RI_TEXTURE_2D:
  default:
    if (samples > 1)
      return layers > 1 ? MTLC_TEXTURE_TYPE_2D_MULTISAMPLE_ARRAY : MTLC_TEXTURE_TYPE_2D_MULTISAMPLE;
    // Cube-compatible images are created as cubes so a 2D-array view of the
    // faces and a cube view are both legal (Metal derives views from cubes in
    // either direction, but not cube views from a plain 2D array before
    // macOS 14 on every family).
    if ((desc.flags & RI_TEXTURE_FLAG_CUBE_COMPATIBLE) && layers % 6 == 0)
      return layers == 6 ? MTLC_TEXTURE_TYPE_CUBE : MTLC_TEXTURE_TYPE_CUBE_ARRAY;
    return layers > 1 ? MTLC_TEXTURE_TYPE_2D_ARRAY : MTLC_TEXTURE_TYPE_2D;
  }
}

int RIMTL_CreateTexture(struct RIDevice &device, const struct RITextureDesc &desc,
                        struct RITexture &out) {
  RIMTLAutoreleasePool pool;
  const enum mtlc_pixel_format format = RIFormatToMTL(desc.format);
  if (format == MTLC_PIXEL_FORMAT_INVALID) {
    hpl::Error("RI MTL: texture format %u (%s) has no Metal equivalent\n", desc.format,
               GetRIFormatProps(desc.format)->name);
    return RI_FAIL;
  }
  const enum mtlc_texture_type type = ri_mtl_resource_type(desc);
  const uint32_t layers = desc.layerNum ? desc.layerNum : 1;
  const uint32_t mips = desc.mipNum ? desc.mipNum : 1;
  const uint32_t samples = desc.sampleCount ? desc.sampleCount : 1;

  struct mtlc_texture_descriptor td = mtlc_texture_descriptor_init();
  mtlc_texture_descriptor_set_texture_type(td, type);
  mtlc_texture_descriptor_set_pixel_format(td, format);
  mtlc_texture_descriptor_set_width(td, desc.width ? desc.width : 1);
  mtlc_texture_descriptor_set_height(td, desc.height ? desc.height : 1);
  mtlc_texture_descriptor_set_depth(td, type == MTLC_TEXTURE_TYPE_3D && desc.depth ? desc.depth : 1);
  mtlc_texture_descriptor_set_mipmap_level_count(td, mips);
  const bool isCube = type == MTLC_TEXTURE_TYPE_CUBE || type == MTLC_TEXTURE_TYPE_CUBE_ARRAY;
  // Cube textures count cubes, not faces.
  mtlc_texture_descriptor_set_array_length(td, isCube ? layers / 6 : (type == MTLC_TEXTURE_TYPE_3D ? 1 : layers));
  mtlc_texture_descriptor_set_sample_count(td, samples);
  mtlc_texture_descriptor_set_storage_mode(td, MTLC_STORAGE_MODE_PRIVATE);

  mtlc_uinteger usage = 0;
  if (desc.usage & (RI_USAGE_SHADER_RESOURCE | RI_USAGE_TRANSFER_SRC))
    usage |= MTLC_TEXTURE_USAGE_SHADER_READ;
  if (desc.usage & RI_USAGE_SHADER_RESOURCE_STORAGE)
    usage |= MTLC_TEXTURE_USAGE_SHADER_READ | MTLC_TEXTURE_USAGE_SHADER_WRITE;
  // Storage images are also render targets so clearStorageImage can clear
  // them with a load action (Metal has no UAV clear).
  if (desc.usage & (RI_USAGE_COLOR_ATTACHMENT | RI_USAGE_DEPTH_STENCIL_ATTACHMENT |
                    RI_USAGE_SHADER_RESOURCE_STORAGE))
    usage |= MTLC_TEXTURE_USAGE_RENDER_TARGET;
  // Views may reinterpret the format (sRGB/linear, stencil-aspect reads), as
  // Vulkan's MUTABLE_FORMAT images allow. This costs lossless compression on
  // Apple GPUs; narrow it once the engine's view formats are audited.
  usage |= MTLC_TEXTURE_USAGE_PIXEL_FORMAT_VIEW;
  if (usage == MTLC_TEXTURE_USAGE_PIXEL_FORMAT_VIEW)
    usage |= MTLC_TEXTURE_USAGE_SHADER_READ;
  mtlc_texture_descriptor_set_usage(td, usage);

  out.mtl.texture = mtlc_device_new_texture(device.mtl.device, td);
  mtlc_texture_descriptor_release(td);
  if (mtlc_texture_is_nil(out.mtl.texture)) {
    hpl::Error("RI MTL: newTextureWithDescriptor failed (%ux%u fmt %u)\n", desc.width,
               desc.height, desc.format);
    return RI_FAIL;
  }
  out.mtl.width = desc.width;
  out.mtl.height = desc.height;
  out.mtl.depth = (uint16_t)(desc.depth ? desc.depth : 1);
  out.mtl.mipNum = (uint16_t)mips;
  out.mtl.layerNum = (uint16_t)layers;
  out.mtl.sampleCount = (uint16_t)samples;
  out.mtl.usage = desc.usage;
  out.mtl.textureType = (uint8_t)type;
  out.mtl.borrowed = 0;
  return RI_SUCCESS;
}

void RIMTL_DisposeTexture(struct RIDevice &device, struct RITexture &texture) {
  (void)device;
  if (!mtlc_texture_is_nil(texture.mtl.texture) && !texture.mtl.borrowed)
    mtlc_texture_release(texture.mtl.texture);
  texture.mtl.texture = mtlc_texture_from_id(nullptr);
}

void RIMTL_SetTextureDebugName(struct RIDevice &device, struct RITexture &texture,
                               const char *name) {
  (void)device;
  if (mtlc_texture_is_nil(texture.mtl.texture) || !name)
    return;
  RIMTLAutoreleasePool pool;
  mtlc_texture_set_label(texture.mtl.texture, ri_mtl_str(name));
}

static enum mtlc_texture_type ri_mtl_view_type(const RITexture &tex, const RITextureViewDesc &desc,
                                               uint32_t layerCount) {
  const enum mtlc_texture_type parent = (enum mtlc_texture_type)tex.mtl.textureType;
  if (parent == MTLC_TEXTURE_TYPE_3D)
    return MTLC_TEXTURE_TYPE_3D;
  if (parent == MTLC_TEXTURE_TYPE_2D_MULTISAMPLE || parent == MTLC_TEXTURE_TYPE_2D_MULTISAMPLE_ARRAY)
    return layerCount > 1 ? MTLC_TEXTURE_TYPE_2D_MULTISAMPLE_ARRAY : MTLC_TEXTURE_TYPE_2D_MULTISAMPLE;
  switch (desc.viewType) {
  case RI_VIEWTYPE_SHADER_RESOURCE_1D:
  case RI_VIEWTYPE_SHADER_RESOURCE_STORAGE_1D: return MTLC_TEXTURE_TYPE_1D;
  case RI_VIEWTYPE_SHADER_RESOURCE_1D_ARRAY:
  case RI_VIEWTYPE_SHADER_RESOURCE_STORAGE_1D_ARRAY: return MTLC_TEXTURE_TYPE_1D_ARRAY;
  case RI_VIEWTYPE_SHADER_RESOURCE_2D:
  case RI_VIEWTYPE_SHADER_RESOURCE_STORAGE_2D: return MTLC_TEXTURE_TYPE_2D;
  case RI_VIEWTYPE_SHADER_RESOURCE_2D_ARRAY:
  case RI_VIEWTYPE_SHADER_RESOURCE_STORAGE_2D_ARRAY: return MTLC_TEXTURE_TYPE_2D_ARRAY;
  case RI_VIEWTYPE_SHADER_RESOURCE_CUBE: return MTLC_TEXTURE_TYPE_CUBE;
  case RI_VIEWTYPE_SHADER_RESOURCE_CUBE_ARRAY: return MTLC_TEXTURE_TYPE_CUBE_ARRAY;
  case RI_VIEWTYPE_SHADER_RESOURCE_3D:
  case RI_VIEWTYPE_SHADER_RESOURCE_STORAGE_3D: return MTLC_TEXTURE_TYPE_3D;
  default:
    // Attachment views: one slice renders as 2D, several as a layered target.
    if (parent == MTLC_TEXTURE_TYPE_1D || parent == MTLC_TEXTURE_TYPE_1D_ARRAY)
      return layerCount > 1 ? MTLC_TEXTURE_TYPE_1D_ARRAY : MTLC_TEXTURE_TYPE_1D;
    return layerCount > 1 ? MTLC_TEXTURE_TYPE_2D_ARRAY : MTLC_TEXTURE_TYPE_2D;
  }
}

int RIMTL_CreateTextureView(struct RIDevice &device, const struct RITexture &tex,
                            const struct RITextureViewDesc &desc, struct RITextureView &out) {
  (void)device;
  if (mtlc_texture_is_nil(tex.mtl.texture))
    return RI_FAIL;
  RIMTLAutoreleasePool pool;
  const enum mtlc_pixel_format parentFormat = mtlc_texture_pixel_format(tex.mtl.texture);
  enum mtlc_pixel_format format = RIFormatToMTL(desc.format ? desc.format : tex.format);
  // A depth texture is only ever viewed with its own format, or with the
  // stencil-aspect format of a combined one; a colour reinterpretation of
  // depth (the D3D12 typeless idiom) is not expressible on Metal.
  if (RIMTL_FormatHasDepth(parentFormat) && format != MTLC_PIXEL_FORMAT_X32_STENCIL8 &&
      format != MTLC_PIXEL_FORMAT_X24_STENCIL8)
    format = parentFormat;
  if (format == MTLC_PIXEL_FORMAT_INVALID)
    format = parentFormat;

  const uint32_t mipCount = desc.mipNum ? desc.mipNum : (uint32_t)tex.mtl.mipNum - desc.baseMip;
  const bool parent3D = tex.mtl.textureType == MTLC_TEXTURE_TYPE_3D;
  const uint32_t layerCount =
      parent3D ? 1 : (desc.layerNum ? desc.layerNum : (uint32_t)tex.mtl.layerNum - desc.baseLayer);
  const enum mtlc_texture_type type = ri_mtl_view_type(tex, desc, layerCount);

  out.mtl.parent = tex.mtl.texture;
  out.mtl.baseMip = desc.baseMip;
  out.mtl.baseLayer = desc.baseLayer;
  out.mtl.layerNum = layerCount;
  out.mtl.borrowed = 0;

  const bool whole = format == parentFormat && type == (enum mtlc_texture_type)tex.mtl.textureType &&
                     desc.baseMip == 0 && mipCount == tex.mtl.mipNum &&
                     (parent3D || (desc.baseLayer == 0 && layerCount == tex.mtl.layerNum));
  if (whole) {
    mtlc_texture_retain(tex.mtl.texture);
    out.mtl.texture = tex.mtl.texture;
    return RI_SUCCESS;
  }
  struct ns_range levels = {desc.baseMip, mipCount};
  struct ns_range slices = {parent3D ? 0u : desc.baseLayer, parent3D ? 1u : layerCount};
  out.mtl.texture = mtlc_texture_new_texture_view(tex.mtl.texture, format, type, levels, slices);
  if (mtlc_texture_is_nil(out.mtl.texture)) {
    hpl::Error("RI MTL: newTextureView failed (fmt %u type %u mips %u+%u layers %u+%u)\n",
               (unsigned)format, (unsigned)type, desc.baseMip, mipCount, desc.baseLayer,
               layerCount);
    return RI_FAIL;
  }
  return RI_SUCCESS;
}

void RIMTL_DisposeTextureView(struct RIDevice &device, struct RITextureView &view) {
  (void)device;
  if (!mtlc_texture_is_nil(view.mtl.texture) && !view.mtl.borrowed)
    mtlc_texture_release(view.mtl.texture);
  view.mtl.texture = mtlc_texture_from_id(nullptr);
  view.mtl.parent = mtlc_texture_from_id(nullptr);
}

void RIMTL_DisposeSampler(struct RIDevice &device, struct RISampler &sampler) {
  (void)device;
  if (!mtlc_sampler_state_is_nil(sampler.mtl.sampler))
    mtlc_sampler_state_release(sampler.mtl.sampler);
  sampler.mtl.sampler = mtlc_sampler_state_from_id(nullptr);
}

// =============================================================================
// Pools / command buffers / encoders
// =============================================================================

void RIMTL_PoolInit(struct RIDevice &device, struct RIPool &pool, struct RIQueue &queue) {
  (void)device;
  pool.mtl.queue = queue.mtl.queue;
}

void RIMTL_PoolReset(struct RIDevice &device, struct RIPool &pool) {
  // Metal command buffers are transient: nothing to recycle.
  (void)device;
  (void)pool;
}

void RIMTL_PoolDispose(struct RIDevice &device, struct RIPool &pool) {
  (void)device;
  pool.mtl.queue = mtlc_command_queue_from_id(nullptr);
}

void RIMTL_CmdInit(struct RIDevice &device, struct RICmd &cmd, struct RIPool &pool) {
  memset(&cmd.mtl, 0, sizeof(cmd.mtl));
  cmd.mtl.queue = pool.mtl.queue;
  cmd.mtl.device = &device;
  cmd.mtl.visibilityBuffer = device.mtl.visibilityBuffer;
  cmd.mtl.binding = RIMTL_CreateBindingState();
}

static void ri_mtl_reset_draw_state(RICmd &cmd) {
  RIMTLCmdState &s = cmd.mtl;
  s.renderWidth = s.renderHeight = 0;
  memset(s.colorFormats, 0, sizeof(s.colorFormats));
  s.depthFormat = s.stencilFormat = 0;
  s.colorCount = 0;
  s.sampleCount = 1;
  s.primitiveType = MTLC_PRIMITIVE_TYPE_TRIANGLE;
  s.indexType = MTLC_INDEX_TYPE_UINT32;
  s.indexBuffer = mtlc_buffer_from_id(nullptr);
  s.indexOffset = 0;
  memset(s.vertexBuffers, 0, sizeof(s.vertexBuffers));
  memset(s.vertexOffsets, 0, sizeof(s.vertexOffsets));
  s.vertexDirtyMask = 0;
  s.threadsPerThreadgroup[0] = s.threadsPerThreadgroup[1] = s.threadsPerThreadgroup[2] = 1;
}

void RIMTL_CmdBegin(struct RIDevice &device, struct RICmd &cmd) {
  (void)device;
  RIMTLAutoreleasePool pool;
  if (!mtlc_command_buffer_is_nil(cmd.mtl.cmdBuffer)) {
    // Recorded but never submitted: drop it.
    RIMTL_CloseTransientEncoder(cmd);
    mtlc_command_buffer_release(cmd.mtl.cmdBuffer);
  }
  cmd.mtl.cmdBuffer = mtlc_command_queue_command_buffer(cmd.mtl.queue);
  mtlc_command_buffer_retain(cmd.mtl.cmdBuffer);
  ri_mtl_reset_draw_state(cmd);
  RIMTL_ResetBindingState(cmd.mtl.binding);
}

void RIMTL_CmdEnd(struct RIDevice &device, struct RICmd &cmd) {
  (void)device;
  RIMTLAutoreleasePool pool;
  if (!mtlc_render_command_encoder_is_nil(cmd.mtl.render)) {
    hpl::Warning("RI MTL: command buffer ended inside a rendering scope\n");
    mtlc_render_command_encoder_end_encoding(cmd.mtl.render);
    mtlc_render_command_encoder_release(cmd.mtl.render);
    cmd.mtl.render = mtlc_render_command_encoder_from_id(nullptr);
  }
  RIMTL_CloseTransientEncoder(cmd);
}

void RIMTL_CmdDispose(struct RIDevice &device, struct RICmd &cmd) {
  RIMTL_CmdEnd(device, cmd);
  if (!mtlc_command_buffer_is_nil(cmd.mtl.cmdBuffer))
    mtlc_command_buffer_release(cmd.mtl.cmdBuffer);
  RIMTL_DestroyBindingState(cmd.mtl.binding);
  memset(&cmd.mtl, 0, sizeof(cmd.mtl));
}

void RIMTL_CloseTransientEncoder(struct RICmd &cmd) {
  if (!mtlc_compute_command_encoder_is_nil(cmd.mtl.compute)) {
    mtlc_compute_command_encoder_end_encoding(cmd.mtl.compute);
    mtlc_compute_command_encoder_release(cmd.mtl.compute);
    cmd.mtl.compute = mtlc_compute_command_encoder_from_id(nullptr);
  }
  if (!mtlc_blit_command_encoder_is_nil(cmd.mtl.blit)) {
    mtlc_blit_command_encoder_end_encoding(cmd.mtl.blit);
    mtlc_blit_command_encoder_release(cmd.mtl.blit);
    cmd.mtl.blit = mtlc_blit_command_encoder_from_id(nullptr);
  }
}

struct mtlc_compute_command_encoder RIMTL_ComputeEncoder(struct RICmd &cmd) {
  assert(mtlc_render_command_encoder_is_nil(cmd.mtl.render) &&
         "compute work recorded inside a rendering scope");
  if (!mtlc_compute_command_encoder_is_nil(cmd.mtl.compute))
    return cmd.mtl.compute;
  RIMTL_CloseTransientEncoder(cmd);
  RIMTLAutoreleasePool pool;
  cmd.mtl.compute = mtlc_command_buffer_compute_command_encoder(cmd.mtl.cmdBuffer);
  mtlc_compute_command_encoder_retain(cmd.mtl.compute);
  ++cmd.mtl.encoderEpoch;
  RIMTL_InvalidateBindings(cmd);
  return cmd.mtl.compute;
}

struct mtlc_blit_command_encoder RIMTL_BlitEncoder(struct RICmd &cmd) {
  assert(mtlc_render_command_encoder_is_nil(cmd.mtl.render) &&
         "blit work recorded inside a rendering scope");
  if (!mtlc_blit_command_encoder_is_nil(cmd.mtl.blit))
    return cmd.mtl.blit;
  RIMTL_CloseTransientEncoder(cmd);
  RIMTLAutoreleasePool pool;
  cmd.mtl.blit = mtlc_command_buffer_blit_command_encoder(cmd.mtl.cmdBuffer);
  mtlc_blit_command_encoder_retain(cmd.mtl.blit);
  ++cmd.mtl.encoderEpoch;
  return cmd.mtl.blit;
}

#endif // DEVICE_IMPL_MTL
