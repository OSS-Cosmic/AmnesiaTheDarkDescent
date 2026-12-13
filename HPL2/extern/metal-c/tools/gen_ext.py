#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Generates include/metal-c/metal_ext.h and src/metal_ext.c -- the bindings the
# HPL2 RI Metal backend adds on top of the original metal-c surface -- from the
# SPEC table below. Each entry spells out one Objective-C selector and the C
# signature that forwards to it; the generator derives the objc_msgSend cast,
# which is the part that is easy to get wrong by hand (see internal.h).
#
#   python3 tools/gen_ext.py        # from HPL2/extern/metal-c
#
# Spec entry: (c_name, receiver, selector, return_type, [(arg_type, arg_name)...], doc)
#   receiver: a handle type name (instance method), "class:Name" (class
#             method), or "alloc:Name" ([[Name alloc] init]; selector ignored).
#   types:    handle names (mtlc_*/ns_*/ca_* declared with MTLC_HANDLE), "id"
#             (raw objc id as void*), "bool", "enum <name>", "uint" (NSUInteger),
#             "int" (NSInteger), "u64", "u32", "float", "double", "ptr" (void*),
#             "cptr" (const void*), "struct <name>" (POD by value), "void".

import os

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)

NEW_HANDLES = [
    "mtlc_compute_command_encoder",
    "mtlc_blit_command_encoder",
    "mtlc_compute_pipeline_state",
    "mtlc_shared_event",
    "mtlc_stencil_descriptor",
    "mtlc_render_pass_stencil_attachment_descriptor",
    "mtlc_heap",
]

EXISTING_HANDLES = [
    "mtlc_device", "mtlc_command_queue", "mtlc_command_buffer",
    "mtlc_render_command_encoder", "mtlc_buffer", "mtlc_texture",
    "mtlc_library", "mtlc_function", "mtlc_render_pipeline_state",
    "mtlc_depth_stencil_state", "mtlc_sampler_state", "mtlc_compile_options",
    "mtlc_render_pipeline_descriptor", "mtlc_vertex_descriptor",
    "mtlc_vertex_attribute_descriptor_array", "mtlc_vertex_attribute_descriptor",
    "mtlc_vertex_buffer_layout_descriptor_array",
    "mtlc_vertex_buffer_layout_descriptor",
    "mtlc_render_pipeline_color_attachment_descriptor_array",
    "mtlc_render_pipeline_color_attachment_descriptor",
    "mtlc_render_pass_descriptor",
    "mtlc_render_pass_color_attachment_descriptor_array",
    "mtlc_render_pass_color_attachment_descriptor",
    "mtlc_render_pass_depth_attachment_descriptor", "mtlc_texture_descriptor",
    "mtlc_depth_stencil_descriptor", "mtlc_sampler_descriptor",
    "mtlc_argument_encoder", "ns_string", "ns_error", "ns_array",
    "ca_metal_layer", "ca_metal_drawable",
]
HANDLES = set(NEW_HANDLES + EXISTING_HANDLES)

S = []  # spec


def m(c, recv, sel, ret="void", args=(), doc=""):
    S.append((c, recv, sel, ret, list(args), doc))


# -- Device ------------------------------------------------------------------
D = "mtlc_device"
m("mtlc_device_registry_id", D, "registryID", "u64", doc="-[MTLDevice registryID]")
m("mtlc_device_recommended_max_working_set_size", D, "recommendedMaxWorkingSetSize", "u64")
m("mtlc_device_current_allocated_size", D, "currentAllocatedSize", "uint")
m("mtlc_device_max_buffer_length", D, "maxBufferLength", "uint")
m("mtlc_device_max_threadgroup_memory_length", D, "maxThreadgroupMemoryLength", "uint")
m("mtlc_device_max_threads_per_threadgroup", D, "maxThreadsPerThreadgroup", "struct mtlc_size",
  doc="-[MTLDevice maxThreadsPerThreadgroup] (MTLSize, 24 bytes -- stret on x86_64)")
m("mtlc_device_supports_family", D, "supportsFamily:", "bool", [("enum mtlc_gpu_family", "family")])
m("mtlc_device_supports_bc_texture_compression", D, "supportsBCTextureCompression", "bool")
m("mtlc_device_supports_texture_sample_count", D, "supportsTextureSampleCount:", "bool", [("uint", "count")])
m("mtlc_device_supports_shader_barycentric_coordinates", D, "supportsShaderBarycentricCoordinates", "bool")
m("mtlc_device_supports_32bit_float_filtering", D, "supports32BitFloatFiltering", "bool")
m("mtlc_device_is_removable", D, "isRemovable", "bool")
m("mtlc_device_new_compute_pipeline_state", D, "newComputePipelineStateWithFunction:error:",
  "mtlc_compute_pipeline_state", [("mtlc_function", "function"), ("error_out", "out_err")],
  doc="Owned by the caller. out_err as in mtlc_device_new_library_with_source.")
m("mtlc_device_new_shared_event", D, "newSharedEvent", "mtlc_shared_event", doc="Owned by the caller.")
m("mtlc_device_new_command_queue_with_max_command_buffer_count", D,
  "newCommandQueueWithMaxCommandBufferCount:", "mtlc_command_queue", [("uint", "count")],
  doc="Owned by the caller.")
m("mtlc_device_sample_timestamps", D, "sampleTimestamps:gpuTimestamp:", "void",
  [("ptr_u64", "cpu_timestamp"), ("ptr_u64", "gpu_timestamp")])

# -- Buffer ------------------------------------------------------------------
B = "mtlc_buffer"
m("mtlc_buffer_gpu_address", B, "gpuAddress", "u64", doc="-[MTLBuffer gpuAddress] (macOS 13+)")
m("mtlc_buffer_set_label", B, "setLabel:", "void", [("ns_string", "label")])
m("mtlc_buffer_allocated_size", B, "allocatedSize", "uint")

# -- Texture -----------------------------------------------------------------
T = "mtlc_texture"
m("mtlc_texture_gpu_resource_id", T, "gpuResourceID", "struct mtlc_resource_id", doc="macOS 13+")
m("mtlc_texture_set_label", T, "setLabel:", "void", [("ns_string", "label")])
m("mtlc_texture_pixel_format", T, "pixelFormat", "enum mtlc_pixel_format")
m("mtlc_texture_texture_type", T, "textureType", "enum mtlc_texture_type")
m("mtlc_texture_depth", T, "depth", "uint")
m("mtlc_texture_mipmap_level_count", T, "mipmapLevelCount", "uint")
m("mtlc_texture_array_length", T, "arrayLength", "uint")
m("mtlc_texture_sample_count", T, "sampleCount", "uint")
m("mtlc_texture_allocated_size", T, "allocatedSize", "uint")
m("mtlc_texture_new_texture_view", T, "newTextureViewWithPixelFormat:textureType:levels:slices:",
  "mtlc_texture", [("enum mtlc_pixel_format", "format"), ("enum mtlc_texture_type", "type"),
                   ("struct ns_range", "levels"), ("struct ns_range", "slices")],
  doc="Owned by the caller. The view shares the parent's storage.")
m("mtlc_texture_get_bytes", T, "getBytes:bytesPerRow:bytesPerImage:fromRegion:mipmapLevel:slice:",
  "void", [("ptr", "bytes"), ("uint", "bytes_per_row"), ("uint", "bytes_per_image"),
           ("struct mtlc_region", "region"), ("uint", "mip_level"), ("uint", "slice")])

# -- Texture descriptor ------------------------------------------------------
TD = "mtlc_texture_descriptor"
m("mtlc_texture_descriptor_set_depth", TD, "setDepth:", "void", [("uint", "depth")])
m("mtlc_texture_descriptor_set_array_length", TD, "setArrayLength:", "void", [("uint", "length")])
m("mtlc_texture_descriptor_set_sample_count", TD, "setSampleCount:", "void", [("uint", "count")])
m("mtlc_texture_descriptor_set_hazard_tracking_mode", TD, "setHazardTrackingMode:", "void",
  [("enum mtlc_hazard_tracking_mode", "mode")])
m("mtlc_texture_descriptor_set_allow_gpu_optimized_contents", TD, "setAllowGPUOptimizedContents:",
  "void", [("bool", "value")])

# -- Sampler -----------------------------------------------------------------
m("mtlc_sampler_state_gpu_resource_id", "mtlc_sampler_state", "gpuResourceID",
  "struct mtlc_resource_id", doc="macOS 13+; needs supportArgumentBuffers")
SD = "mtlc_sampler_descriptor"
m("mtlc_sampler_descriptor_set_lod_min_clamp", SD, "setLodMinClamp:", "void", [("float", "value")])
m("mtlc_sampler_descriptor_set_border_color", SD, "setBorderColor:", "void",
  [("enum mtlc_sampler_border_color", "color")])
m("mtlc_sampler_descriptor_set_normalized_coordinates", SD, "setNormalizedCoordinates:", "void",
  [("bool", "value")])
m("mtlc_sampler_descriptor_set_label", SD, "setLabel:", "void", [("ns_string", "label")])

# -- Shared event ------------------------------------------------------------
E = "mtlc_shared_event"
m("mtlc_shared_event_signaled_value", E, "signaledValue", "u64")
m("mtlc_shared_event_set_signaled_value", E, "setSignaledValue:", "void", [("u64", "value")],
  doc="CPU-side signal.")
m("mtlc_shared_event_wait_until_signaled_value", E, "waitUntilSignaledValue:timeoutMS:", "bool",
  [("u64", "value"), ("u64", "timeout_ms")], doc="macOS 12+. True if the value was reached.")
m("mtlc_shared_event_set_label", E, "setLabel:", "void", [("ns_string", "label")])

# -- Command buffer ----------------------------------------------------------
CB = "mtlc_command_buffer"
m("mtlc_command_buffer_compute_command_encoder", CB, "computeCommandEncoder",
  "mtlc_compute_command_encoder", doc="Autoreleased.")
m("mtlc_command_buffer_blit_command_encoder", CB, "blitCommandEncoder",
  "mtlc_blit_command_encoder", doc="Autoreleased.")
m("mtlc_command_buffer_encode_signal_event", CB, "encodeSignalEvent:value:", "void",
  [("mtlc_shared_event", "event"), ("u64", "value")])
m("mtlc_command_buffer_encode_wait_for_event", CB, "encodeWaitForEvent:value:", "void",
  [("mtlc_shared_event", "event"), ("u64", "value")])
m("mtlc_command_buffer_set_label", CB, "setLabel:", "void", [("ns_string", "label")])
m("mtlc_command_buffer_status", CB, "status", "enum mtlc_command_buffer_status")
m("mtlc_command_buffer_error", CB, "error", "ns_error", doc="Autoreleased; nil unless status is Error.")
m("mtlc_command_buffer_gpu_start_time", CB, "GPUStartTime", "double")
m("mtlc_command_buffer_gpu_end_time", CB, "GPUEndTime", "double")
m("mtlc_command_buffer_push_debug_group", CB, "pushDebugGroup:", "void", [("ns_string", "label")])
m("mtlc_command_buffer_pop_debug_group", CB, "popDebugGroup")
m("mtlc_command_buffer_enqueue", CB, "enqueue")

# -- Render encoder ----------------------------------------------------------
R = "mtlc_render_command_encoder"
m("mtlc_render_command_encoder_set_vertex_buffer_offset", R, "setVertexBufferOffset:atIndex:",
  "void", [("uint", "offset"), ("uint", "index")])
m("mtlc_render_command_encoder_set_fragment_buffer_offset", R, "setFragmentBufferOffset:atIndex:",
  "void", [("uint", "offset"), ("uint", "index")])
m("mtlc_render_command_encoder_draw_primitives_indirect", R,
  "drawPrimitives:indirectBuffer:indirectBufferOffset:", "void",
  [("enum mtlc_primitive_type", "primitive_type"), ("mtlc_buffer", "indirect_buffer"),
   ("uint", "indirect_buffer_offset")])
m("mtlc_render_command_encoder_draw_indexed_primitives_indirect", R,
  "drawIndexedPrimitives:indexType:indexBuffer:indexBufferOffset:indirectBuffer:indirectBufferOffset:",
  "void", [("enum mtlc_primitive_type", "primitive_type"), ("enum mtlc_index_type", "index_type"),
           ("mtlc_buffer", "index_buffer"), ("uint", "index_buffer_offset"),
           ("mtlc_buffer", "indirect_buffer"), ("uint", "indirect_buffer_offset")])
m("mtlc_render_command_encoder_set_stencil_reference_value", R, "setStencilReferenceValue:",
  "void", [("u32", "value")])
m("mtlc_render_command_encoder_set_stencil_front_back_reference_value", R,
  "setStencilFrontReferenceValue:backReferenceValue:", "void", [("u32", "front"), ("u32", "back")])
m("mtlc_render_command_encoder_set_blend_color", R, "setBlendColorRed:green:blue:alpha:", "void",
  [("float", "red"), ("float", "green"), ("float", "blue"), ("float", "alpha")])
m("mtlc_render_command_encoder_set_depth_clip_mode", R, "setDepthClipMode:", "void",
  [("enum mtlc_depth_clip_mode", "mode")])
m("mtlc_render_command_encoder_set_visibility_result_mode", R, "setVisibilityResultMode:offset:",
  "void", [("enum mtlc_visibility_result_mode", "mode"), ("uint", "offset")])
m("mtlc_render_command_encoder_use_heap", R, "useHeap:stages:", "void",
  [("mtlc_heap", "heap"), ("uint", "stages")])
m("mtlc_render_command_encoder_memory_barrier_with_scope", R,
  "memoryBarrierWithScope:afterStages:beforeStages:", "void",
  [("uint", "scope"), ("uint", "after_stages"), ("uint", "before_stages")])
m("mtlc_render_command_encoder_set_label", R, "setLabel:", "void", [("ns_string", "label")])
m("mtlc_render_command_encoder_push_debug_group", R, "pushDebugGroup:", "void", [("ns_string", "label")])
m("mtlc_render_command_encoder_pop_debug_group", R, "popDebugGroup")
m("mtlc_render_command_encoder_set_vertex_sampler_states", R, "setVertexSamplerStates:withRange:",
  "void", [("cptr", "samplers"), ("struct ns_range", "range")])

# -- Compute encoder ---------------------------------------------------------
C = "mtlc_compute_command_encoder"
m("mtlc_compute_command_encoder_set_compute_pipeline_state", C, "setComputePipelineState:", "void",
  [("mtlc_compute_pipeline_state", "state")])
m("mtlc_compute_command_encoder_set_buffer", C, "setBuffer:offset:atIndex:", "void",
  [("mtlc_buffer", "buffer"), ("uint", "offset"), ("uint", "index")])
m("mtlc_compute_command_encoder_set_buffer_offset", C, "setBufferOffset:atIndex:", "void",
  [("uint", "offset"), ("uint", "index")])
m("mtlc_compute_command_encoder_set_bytes", C, "setBytes:length:atIndex:", "void",
  [("cptr", "bytes"), ("uint", "length"), ("uint", "index")])
m("mtlc_compute_command_encoder_set_texture", C, "setTexture:atIndex:", "void",
  [("mtlc_texture", "texture"), ("uint", "index")])
m("mtlc_compute_command_encoder_set_sampler_state", C, "setSamplerState:atIndex:", "void",
  [("mtlc_sampler_state", "sampler"), ("uint", "index")])
m("mtlc_compute_command_encoder_dispatch_threadgroups", C,
  "dispatchThreadgroups:threadsPerThreadgroup:", "void",
  [("struct mtlc_size", "threadgroups"), ("struct mtlc_size", "threads_per_threadgroup")])
m("mtlc_compute_command_encoder_dispatch_threadgroups_indirect", C,
  "dispatchThreadgroupsWithIndirectBuffer:indirectBufferOffset:threadsPerThreadgroup:", "void",
  [("mtlc_buffer", "indirect_buffer"), ("uint", "indirect_buffer_offset"),
   ("struct mtlc_size", "threads_per_threadgroup")])
m("mtlc_compute_command_encoder_use_resource", C, "useResource:usage:", "void",
  [("id", "resource"), ("uint", "usage")])
m("mtlc_compute_command_encoder_use_resources", C, "useResources:count:usage:", "void",
  [("cptr", "resources"), ("uint", "count"), ("uint", "usage")])
m("mtlc_compute_command_encoder_use_heap", C, "useHeap:", "void", [("mtlc_heap", "heap")])
m("mtlc_compute_command_encoder_memory_barrier_with_scope", C, "memoryBarrierWithScope:", "void",
  [("uint", "scope")])
m("mtlc_compute_command_encoder_end_encoding", C, "endEncoding")
m("mtlc_compute_command_encoder_set_label", C, "setLabel:", "void", [("ns_string", "label")])
m("mtlc_compute_command_encoder_push_debug_group", C, "pushDebugGroup:", "void", [("ns_string", "label")])
m("mtlc_compute_command_encoder_pop_debug_group", C, "popDebugGroup")

CP = "mtlc_compute_pipeline_state"
m("mtlc_compute_pipeline_state_max_total_threads_per_threadgroup", CP,
  "maxTotalThreadsPerThreadgroup", "uint")
m("mtlc_compute_pipeline_state_thread_execution_width", CP, "threadExecutionWidth", "uint")

# -- Blit encoder ------------------------------------------------------------
BL = "mtlc_blit_command_encoder"
m("mtlc_blit_command_encoder_copy_buffer_to_buffer", BL,
  "copyFromBuffer:sourceOffset:toBuffer:destinationOffset:size:", "void",
  [("mtlc_buffer", "src"), ("uint", "src_offset"), ("mtlc_buffer", "dst"),
   ("uint", "dst_offset"), ("uint", "size")])
m("mtlc_blit_command_encoder_copy_buffer_to_texture", BL,
  "copyFromBuffer:sourceOffset:sourceBytesPerRow:sourceBytesPerImage:sourceSize:"
  "toTexture:destinationSlice:destinationLevel:destinationOrigin:", "void",
  [("mtlc_buffer", "src"), ("uint", "src_offset"), ("uint", "src_bytes_per_row"),
   ("uint", "src_bytes_per_image"), ("struct mtlc_size", "src_size"), ("mtlc_texture", "dst"),
   ("uint", "dst_slice"), ("uint", "dst_level"), ("struct mtlc_origin", "dst_origin")])
m("mtlc_blit_command_encoder_copy_texture_to_texture", BL,
  "copyFromTexture:sourceSlice:sourceLevel:sourceOrigin:sourceSize:"
  "toTexture:destinationSlice:destinationLevel:destinationOrigin:", "void",
  [("mtlc_texture", "src"), ("uint", "src_slice"), ("uint", "src_level"),
   ("struct mtlc_origin", "src_origin"), ("struct mtlc_size", "src_size"), ("mtlc_texture", "dst"),
   ("uint", "dst_slice"), ("uint", "dst_level"), ("struct mtlc_origin", "dst_origin")])
m("mtlc_blit_command_encoder_copy_texture_to_buffer", BL,
  "copyFromTexture:sourceSlice:sourceLevel:sourceOrigin:sourceSize:"
  "toBuffer:destinationOffset:destinationBytesPerRow:destinationBytesPerImage:", "void",
  [("mtlc_texture", "src"), ("uint", "src_slice"), ("uint", "src_level"),
   ("struct mtlc_origin", "src_origin"), ("struct mtlc_size", "src_size"), ("mtlc_buffer", "dst"),
   ("uint", "dst_offset"), ("uint", "dst_bytes_per_row"), ("uint", "dst_bytes_per_image")])
m("mtlc_blit_command_encoder_fill_buffer", BL, "fillBuffer:range:value:", "void",
  [("mtlc_buffer", "buffer"), ("struct ns_range", "range"), ("u8", "value")])
m("mtlc_blit_command_encoder_generate_mipmaps", BL, "generateMipmapsForTexture:", "void",
  [("mtlc_texture", "texture")])
m("mtlc_blit_command_encoder_synchronize_resource", BL, "synchronizeResource:", "void",
  [("id", "resource")], doc="Managed storage: make GPU writes CPU-visible.")
m("mtlc_blit_command_encoder_end_encoding", BL, "endEncoding")
m("mtlc_blit_command_encoder_set_label", BL, "setLabel:", "void", [("ns_string", "label")])

# -- Render pass descriptor --------------------------------------------------
RP = "mtlc_render_pass_descriptor"
m("mtlc_render_pass_descriptor_stencil_attachment", RP, "stencilAttachment",
  "mtlc_render_pass_stencil_attachment_descriptor", doc="Autoreleased; never nil.")
m("mtlc_render_pass_descriptor_set_render_target_array_length", RP, "setRenderTargetArrayLength:",
  "void", [("uint", "length")])
m("mtlc_render_pass_descriptor_set_render_target_width", RP, "setRenderTargetWidth:", "void",
  [("uint", "width")])
m("mtlc_render_pass_descriptor_set_render_target_height", RP, "setRenderTargetHeight:", "void",
  [("uint", "height")])
m("mtlc_render_pass_descriptor_set_default_raster_sample_count", RP,
  "setDefaultRasterSampleCount:", "void", [("uint", "count")])
m("mtlc_render_pass_descriptor_set_visibility_result_buffer", RP, "setVisibilityResultBuffer:",
  "void", [("mtlc_buffer", "buffer")])
RPC = "mtlc_render_pass_color_attachment_descriptor"
m("mtlc_render_pass_color_attachment_descriptor_set_level", RPC, "setLevel:", "void", [("uint", "level")])
m("mtlc_render_pass_color_attachment_descriptor_set_slice", RPC, "setSlice:", "void", [("uint", "slice")])
m("mtlc_render_pass_color_attachment_descriptor_set_depth_plane", RPC, "setDepthPlane:", "void",
  [("uint", "plane")])
m("mtlc_render_pass_color_attachment_descriptor_set_resolve_texture", RPC, "setResolveTexture:",
  "void", [("mtlc_texture", "texture")])
RPD = "mtlc_render_pass_depth_attachment_descriptor"
m("mtlc_render_pass_depth_attachment_descriptor_set_level", RPD, "setLevel:", "void", [("uint", "level")])
m("mtlc_render_pass_depth_attachment_descriptor_set_slice", RPD, "setSlice:", "void", [("uint", "slice")])
RPS = "mtlc_render_pass_stencil_attachment_descriptor"
m("mtlc_render_pass_stencil_attachment_descriptor_set_texture", RPS, "setTexture:", "void",
  [("mtlc_texture", "texture")])
m("mtlc_render_pass_stencil_attachment_descriptor_set_load_action", RPS, "setLoadAction:", "void",
  [("enum mtlc_load_action", "action")])
m("mtlc_render_pass_stencil_attachment_descriptor_set_store_action", RPS, "setStoreAction:", "void",
  [("enum mtlc_store_action", "action")])
m("mtlc_render_pass_stencil_attachment_descriptor_set_clear_stencil", RPS, "setClearStencil:",
  "void", [("u32", "value")])
m("mtlc_render_pass_stencil_attachment_descriptor_set_level", RPS, "setLevel:", "void", [("uint", "level")])
m("mtlc_render_pass_stencil_attachment_descriptor_set_slice", RPS, "setSlice:", "void", [("uint", "slice")])

# -- Render pipeline descriptor ----------------------------------------------
RPL = "mtlc_render_pipeline_descriptor"
m("mtlc_render_pipeline_descriptor_set_stencil_attachment_pixel_format", RPL,
  "setStencilAttachmentPixelFormat:", "void", [("enum mtlc_pixel_format", "format")])
m("mtlc_render_pipeline_descriptor_set_raster_sample_count", RPL, "setRasterSampleCount:", "void",
  [("uint", "count")])
m("mtlc_render_pipeline_descriptor_set_input_primitive_topology", RPL,
  "setInputPrimitiveTopology:", "void", [("enum mtlc_primitive_topology_class", "topology")])
m("mtlc_render_pipeline_descriptor_set_alpha_to_coverage_enabled", RPL,
  "setAlphaToCoverageEnabled:", "void", [("bool", "enabled")])
m("mtlc_render_pipeline_descriptor_set_rasterization_enabled", RPL, "setRasterizationEnabled:",
  "void", [("bool", "enabled")])

# -- Depth/stencil -----------------------------------------------------------
m("mtlc_stencil_descriptor_init", "alloc:MTLStencilDescriptor", "", "mtlc_stencil_descriptor",
  doc="[[MTLStencilDescriptor alloc] init]. Owned by the caller.")
ST = "mtlc_stencil_descriptor"
m("mtlc_stencil_descriptor_set_stencil_compare_function", ST, "setStencilCompareFunction:", "void",
  [("enum mtlc_compare_function", "func")])
m("mtlc_stencil_descriptor_set_stencil_failure_operation", ST, "setStencilFailureOperation:",
  "void", [("enum mtlc_stencil_operation", "op")])
m("mtlc_stencil_descriptor_set_depth_failure_operation", ST, "setDepthFailureOperation:", "void",
  [("enum mtlc_stencil_operation", "op")])
m("mtlc_stencil_descriptor_set_depth_stencil_pass_operation", ST, "setDepthStencilPassOperation:",
  "void", [("enum mtlc_stencil_operation", "op")])
m("mtlc_stencil_descriptor_set_read_mask", ST, "setReadMask:", "void", [("u32", "mask")])
m("mtlc_stencil_descriptor_set_write_mask", ST, "setWriteMask:", "void", [("u32", "mask")])
DS = "mtlc_depth_stencil_descriptor"
m("mtlc_depth_stencil_descriptor_set_front_face_stencil", DS, "setFrontFaceStencil:", "void",
  [("mtlc_stencil_descriptor", "stencil")])
m("mtlc_depth_stencil_descriptor_set_back_face_stencil", DS, "setBackFaceStencil:", "void",
  [("mtlc_stencil_descriptor", "stencil")])

# -- Library / functions / compile options -----------------------------------
m("mtlc_compile_options_set_language_version", "mtlc_compile_options", "setLanguageVersion:",
  "void", [("enum mtlc_language_version", "version")])
m("mtlc_compile_options_set_fast_math_enabled", "mtlc_compile_options", "setFastMathEnabled:",
  "void", [("bool", "enabled")])
m("mtlc_library_function_names", "mtlc_library", "functionNames", "ns_array",
  doc="Autoreleased NSArray<NSString*>.")
m("mtlc_function_name", "mtlc_function", "name", "ns_string")

# -- CAMetalLayer ------------------------------------------------------------
L = "ca_metal_layer"
m("ca_metal_layer_set_framebuffer_only", L, "setFramebufferOnly:", "void", [("bool", "value")])
m("ca_metal_layer_set_maximum_drawable_count", L, "setMaximumDrawableCount:", "void",
  [("uint", "count")])
m("ca_metal_layer_set_display_sync_enabled", L, "setDisplaySyncEnabled:", "void",
  [("bool", "value")], doc="macOS 10.13+; false disables vsync.")
m("ca_metal_layer_set_allows_next_drawable_timeout", L, "setAllowsNextDrawableTimeout:", "void",
  [("bool", "value")])


# ----------------------------------------------------------------------------

def ctype(t):
    if t in HANDLES:
        return "struct " + t
    return {
        "void": "void", "bool": "bool", "uint": "mtlc_uinteger", "int": "mtlc_integer",
        "u64": "uint64_t", "u32": "uint32_t", "u8": "uint8_t", "float": "float",
        "double": "double", "ptr": "void *", "cptr": "const void *", "id": "void *",
        "ptr_u64": "uint64_t *", "error_out": "struct ns_error *",
    }.get(t, t)  # "enum x" / "struct x" pass through


def msgtype(t):
    if t in HANDLES or t == "id":
        return "id"
    if t == "bool":
        return "__mtlc_bool"
    if t.startswith("enum "):
        return "mtlc_uinteger"
    if t == "error_out":
        return "id *"
    return ctype(t)


def argexpr(t, n):
    if t in HANDLES:
        return "(id)%s.obj" % n
    if t == "id":
        return "(id)%s" % n
    if t == "bool":
        return "__MTLC_TO_BOOL(%s)" % n
    if t.startswith("enum "):
        return "(mtlc_uinteger)%s" % n
    if t == "error_out":
        return "&__err"
    return n


def is_stret(t):
    # Structs returned in memory on x86_64: larger than 16 bytes.
    return t == "struct mtlc_size"


def decl(c, ret, args, recv):
    params = []
    if not recv.startswith(("class:", "alloc:")):
        params.append("struct %s self" % recv)
    params += ["%s %s" % (ctype(t), n) for t, n in args]
    return "MTLC_EXTERN_C %s %s(%s)" % (ctype(ret), c, ", ".join(params) or "void")


def body(c, recv, sel, ret, args):
    lines = []
    if recv.startswith("alloc:"):
        cls = recv.split(":", 1)[1]
        return ["  return %s_from_id((void *)__mtlc_alloc_init(\"%s\"));" % (ret, cls)]
    if recv.startswith("class:"):
        rcv = "(id)__mtlc_class(\"%s\")" % recv.split(":", 1)[1]
    else:
        rcv = "(id)self.obj"
    has_err = any(t == "error_out" for t, _ in args)
    if has_err:
        lines.append("  id __err = NULL;")
    mt = ", ".join([msgtype(ret)] + [msgtype(t) for t, _ in args])
    macro = "__MTLC_MSG_STRET" if is_stret(ret) else "__MTLC_MSG"
    call = "%s(%s)(%s, __MTLC_SEL(\"%s\")%s)" % (
        macro, mt, rcv, sel, "".join(", " + argexpr(t, n) for t, n in args))
    if ret == "void":
        lines.append("  %s;" % call)
    elif ret in HANDLES:
        lines.append("  id __r = %s;" % call)
    elif ret == "bool":
        lines.append("  __mtlc_bool __r = %s;" % call)
    elif ret.startswith("enum "):
        lines.append("  mtlc_uinteger __r = %s;" % call)
    else:
        lines.append("  %s __r = %s;" % (ctype(ret), call))
    if has_err:
        en = [n for t, n in args if t == "error_out"][0]
        lines.append("  if (%s != NULL)" % en)
        lines.append("    *%s = ns_error_from_id((void *)__err);" % en)
    if ret == "void":
        pass
    elif ret in HANDLES:
        lines.append("  return %s_from_id((void *)__r);" % ret)
    elif ret == "bool":
        lines.append("  return __MTLC_FROM_BOOL(__r);")
    elif ret.startswith("enum "):
        lines.append("  return (%s)__r;" % ret)
    else:
        lines.append("  return __r;")
    return lines


def main():
    h = ["// SPDX-License-Identifier: GPL-2.0-or-later",
         "//",
         "// GENERATED by tools/gen_ext.py -- do not edit; change the SPEC table and",
         "// re-run. Bindings added for the HPL2 RI Metal backend on top of metal.h.",
         "// Ownership follows the same Cocoa rules as metal.h.",
         "",
         "#ifndef MTLC_METAL_EXT_H",
         "#define MTLC_METAL_EXT_H",
         "",
         "#include \"metal-c/foundation.h\"",
         "#include \"metal-c/metal.h\"",
         "#include \"metal-c/quartzcore.h\"",
         "#include \"metal-c/types.h\"",
         "",
         "#include <stdint.h>",
         ""]
    for t in NEW_HANDLES:
        h.append("MTLC_HANDLE(%s);" % t)
    h.append("")
    h.append("// objc_autoreleasePoolPush/Pop: drain the autoreleased Metal objects")
    h.append("// (drawables, command buffers, encoders) created each frame.")
    h.append("MTLC_EXTERN_C void *mtlc_autorelease_pool_push(void);")
    h.append("MTLC_EXTERN_C void mtlc_autorelease_pool_pop(void *pool);")
    h.append("")
    c = ["// SPDX-License-Identifier: GPL-2.0-or-later",
         "//",
         "// GENERATED by tools/gen_ext.py -- do not edit; change the SPEC table and",
         "// re-run.",
         "",
         "#include \"metal-c/metal_ext.h\"",
         "",
         "#include \"internal.h\"",
         ""]
    for t in NEW_HANDLES:
        c.append("__MTLC_HANDLE_IMPL(%s);" % t)
    c += ["",
          "extern void *objc_autoreleasePoolPush(void);",
          "extern void objc_autoreleasePoolPop(void *pool);",
          "void *mtlc_autorelease_pool_push(void) { return objc_autoreleasePoolPush(); }",
          "void mtlc_autorelease_pool_pop(void *pool) { objc_autoreleasePoolPop(pool); }",
          ""]
    for (cn, recv, sel, ret, args, doc) in S:
        d = decl(cn, ret, args, recv)
        if doc:
            h.append("// " + doc)
        elif not recv.startswith("alloc:"):
            h.append("// -[%s %s]" % (recv, sel))
        h.append(d + ";")
        h.append("")
        c.append(d.replace("MTLC_EXTERN_C ", "") + " {")
        c += body(cn, recv, sel, ret, args)
        c.append("}")
        c.append("")
    h.append("#endif // MTLC_METAL_EXT_H")
    open(os.path.join(ROOT, "include/metal-c/metal_ext.h"), "w").write("\n".join(h) + "\n")
    open(os.path.join(ROOT, "src/metal_ext.c"), "w").write("\n".join(c))
    print("generated %d bindings" % len(S))


if __name__ == "__main__":
    main()
