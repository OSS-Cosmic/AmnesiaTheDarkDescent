// SPDX-License-Identifier: GPL-2.0-or-later
//
// Runtime smoke test for the metal_ext.h bindings: exercises the compute,
// blit, texture-view, shared-event and timing selectors on the default GPU.
//   clang -std=gnu11 -Iinclude -Isrc src/*.c tests/ext_smoke.c \
//     -framework Metal -framework QuartzCore -framework Foundation -lobjc -o ext_smoke

#include "metal-c/metal-c.h"

#include <stdio.h>
#include <string.h>

static int g_fail = 0;
#define CHECK(c, ...)                                                          \
  do {                                                                         \
    if (!(c)) {                                                                \
      printf("FAIL %s:%d: ", __FILE__, __LINE__);                              \
      printf(__VA_ARGS__);                                                     \
      printf("\n");                                                            \
      g_fail = 1;                                                              \
    }                                                                          \
  } while (0)

static const char *kSource =
    "#include <metal_stdlib>\n"
    "using namespace metal;\n"
    "kernel void fill(device uint *out [[buffer(0)]],\n"
    "                 constant uint &base [[buffer(1)]],\n"
    "                 uint tid [[thread_position_in_grid]]) {\n"
    "  out[tid] = base + tid;\n"
    "}\n";

int main(void) {
  void *pool = mtlc_autorelease_pool_push();
  struct mtlc_device dev = mtlc_create_system_default_device();
  if (mtlc_device_is_nil(dev)) {
    printf("no Metal device\n");
    return 1;
  }
  printf("device: %s registry=%llu unified=%d metal3=%d apple7=%d bc=%d\n",
         ns_string_utf8(mtlc_device_name(dev)),
         (unsigned long long)mtlc_device_registry_id(dev),
         mtlc_device_has_unified_memory(dev),
         mtlc_device_supports_family(dev, MTLC_GPU_FAMILY_METAL3),
         mtlc_device_supports_family(dev, MTLC_GPU_FAMILY_APPLE7),
         mtlc_device_supports_bc_texture_compression(dev));
  struct mtlc_size maxT = mtlc_device_max_threads_per_threadgroup(dev);
  printf("maxThreadsPerThreadgroup=%lu,%lu,%lu workingSet=%llu tier=%lu\n",
         maxT.width, maxT.height, maxT.depth,
         (unsigned long long)mtlc_device_recommended_max_working_set_size(dev),
         (unsigned long)mtlc_device_argument_buffers_support(dev));
  CHECK(maxT.width >= 256, "max threads");

  struct mtlc_command_queue q = mtlc_device_new_command_queue(dev);

  // Compute: fill a private buffer, blit it to a shared one, read back.
  struct ns_error err;
  struct mtlc_library lib = mtlc_device_new_library_with_source(
      dev, ns_string_from_utf8(kSource), mtlc_compile_options_from_id(NULL),
      &err);
  CHECK(!mtlc_library_is_nil(lib), "library");
  struct mtlc_function fn =
      mtlc_library_new_function(lib, ns_string_from_utf8("fill"));
  struct mtlc_compute_pipeline_state cps =
      mtlc_device_new_compute_pipeline_state(dev, fn, &err);
  CHECK(!mtlc_compute_pipeline_state_is_nil(cps) && ns_error_is_nil(err),
        "compute pso");
  printf("compute: maxTotal=%lu simd=%lu\n",
         mtlc_compute_pipeline_state_max_total_threads_per_threadgroup(cps),
         mtlc_compute_pipeline_state_thread_execution_width(cps));

  enum { N = 1024 };
  struct mtlc_buffer gpuBuf =
      mtlc_device_new_buffer(dev, N * 4, MTLC_RESOURCE_STORAGE_MODE_PRIVATE);
  struct mtlc_buffer readBuf =
      mtlc_device_new_buffer(dev, N * 4, MTLC_RESOURCE_STORAGE_MODE_SHARED);
  CHECK(mtlc_buffer_gpu_address(gpuBuf) != 0, "gpuAddress");
  mtlc_buffer_set_label(gpuBuf, ns_string_from_utf8("gpuBuf"));

  struct mtlc_shared_event ev = mtlc_device_new_shared_event(dev);
  CHECK(mtlc_shared_event_signaled_value(ev) == 0, "event initial");

  struct mtlc_command_buffer cb = mtlc_command_queue_command_buffer(q);
  mtlc_command_buffer_set_label(cb, ns_string_from_utf8("smoke"));
  struct mtlc_compute_command_encoder ce =
      mtlc_command_buffer_compute_command_encoder(cb);
  mtlc_compute_command_encoder_set_compute_pipeline_state(ce, cps);
  mtlc_compute_command_encoder_set_buffer(ce, gpuBuf, 0, 0);
  uint32_t base = 1000;
  mtlc_compute_command_encoder_set_bytes(ce, &base, sizeof(base), 1);
  struct mtlc_size groups = {N / 64, 1, 1}, threads = {64, 1, 1};
  mtlc_compute_command_encoder_dispatch_threadgroups(ce, groups, threads);
  mtlc_compute_command_encoder_end_encoding(ce);

  struct mtlc_blit_command_encoder be =
      mtlc_command_buffer_blit_command_encoder(cb);
  mtlc_blit_command_encoder_copy_buffer_to_buffer(be, gpuBuf, 0, readBuf, 0,
                                                  N * 4);
  mtlc_blit_command_encoder_end_encoding(be);
  mtlc_command_buffer_encode_signal_event(cb, ev, 7);
  mtlc_command_buffer_commit(cb);
  CHECK(mtlc_shared_event_wait_until_signaled_value(ev, 7, 5000),
        "event wait");
  mtlc_command_buffer_wait_until_completed(cb);
  CHECK(mtlc_command_buffer_status(cb) == MTLC_COMMAND_BUFFER_STATUS_COMPLETED,
        "status %lu", (unsigned long)mtlc_command_buffer_status(cb));
  const uint32_t *r = (const uint32_t *)mtlc_buffer_contents(readBuf);
  CHECK(r[0] == 1000 && r[N - 1] == 1000 + N - 1, "compute result %u %u", r[0],
        r[N - 1]);
  double t0 = mtlc_command_buffer_gpu_start_time(cb);
  double t1 = mtlc_command_buffer_gpu_end_time(cb);
  CHECK(t1 >= t0 && t0 > 0, "gpu times %f %f", t0, t1);
  printf("gpu time: %.3f ms\n", (t1 - t0) * 1000.0);

  // Textures: 2D array + cube view + resource ids + upload/readback via blit.
  struct mtlc_texture_descriptor td = mtlc_texture_descriptor_init();
  mtlc_texture_descriptor_set_texture_type(td, MTLC_TEXTURE_TYPE_2D_ARRAY);
  mtlc_texture_descriptor_set_pixel_format(td, MTLC_PIXEL_FORMAT_RGBA8UNORM);
  mtlc_texture_descriptor_set_width(td, 16);
  mtlc_texture_descriptor_set_height(td, 16);
  mtlc_texture_descriptor_set_array_length(td, 6);
  mtlc_texture_descriptor_set_mipmap_level_count(td, 5);
  mtlc_texture_descriptor_set_usage(
      td, MTLC_TEXTURE_USAGE_SHADER_READ | MTLC_TEXTURE_USAGE_PIXEL_FORMAT_VIEW);
  mtlc_texture_descriptor_set_storage_mode(td, MTLC_STORAGE_MODE_PRIVATE);
  struct mtlc_texture tex = mtlc_device_new_texture(dev, td);
  CHECK(!mtlc_texture_is_nil(tex), "texture");
  CHECK(mtlc_texture_array_length(tex) == 6 &&
            mtlc_texture_mipmap_level_count(tex) == 5,
        "texture props");
  struct ns_range levels = {0, 5}, slices = {0, 6};
  struct mtlc_texture cube = mtlc_texture_new_texture_view(
      tex, MTLC_PIXEL_FORMAT_RGBA8UNORM, MTLC_TEXTURE_TYPE_CUBE, levels,
      slices);
  CHECK(!mtlc_texture_is_nil(cube) &&
            mtlc_texture_texture_type(cube) == MTLC_TEXTURE_TYPE_CUBE,
        "cube view");
  struct ns_range mip2 = {2, 1}, slice3 = {3, 1};
  struct mtlc_texture mipView = mtlc_texture_new_texture_view(
      tex, MTLC_PIXEL_FORMAT_RGBA8UNORM, MTLC_TEXTURE_TYPE_2D, mip2, slice3);
  CHECK(mtlc_texture_width(mipView) == 4, "mip view width %lu",
        mtlc_texture_width(mipView));
  CHECK(mtlc_texture_gpu_resource_id(tex).impl != 0, "texture resource id");

  struct mtlc_sampler_descriptor sd = mtlc_sampler_descriptor_init();
  mtlc_sampler_descriptor_set_support_argument_buffers(sd, true);
  mtlc_sampler_descriptor_set_border_color(
      sd, MTLC_SAMPLER_BORDER_COLOR_OPAQUE_WHITE);
  struct mtlc_sampler_state ss = mtlc_device_new_sampler_state(dev, sd);
  CHECK(mtlc_sampler_state_gpu_resource_id(ss).impl != 0,
        "sampler resource id");

  // Upload texel data to slice 3 mip 2, read it back through a buffer.
  uint32_t texels[16];
  for (int i = 0; i < 16; ++i)
    texels[i] = 0xff000000u | (uint32_t)i;
  struct mtlc_buffer up = mtlc_device_new_buffer_with_bytes(
      dev, texels, sizeof(texels), MTLC_RESOURCE_STORAGE_MODE_SHARED);
  struct mtlc_buffer down =
      mtlc_device_new_buffer(dev, sizeof(texels), MTLC_RESOURCE_STORAGE_MODE_SHARED);
  cb = mtlc_command_queue_command_buffer(q);
  be = mtlc_command_buffer_blit_command_encoder(cb);
  struct mtlc_size sz = {4, 4, 1};
  struct mtlc_origin o = {0, 0, 0};
  mtlc_blit_command_encoder_copy_buffer_to_texture(be, up, 0, 16, 64, sz, tex,
                                                   3, 2, o);
  mtlc_blit_command_encoder_copy_texture_to_buffer(be, tex, 3, 2, o, sz, down,
                                                   0, 16, 64);
  struct ns_range fr = {0, 4};
  mtlc_blit_command_encoder_fill_buffer(be, readBuf, fr, 0xab);
  mtlc_blit_command_encoder_end_encoding(be);
  mtlc_command_buffer_commit(cb);
  mtlc_command_buffer_wait_until_completed(cb);
  CHECK(memcmp(mtlc_buffer_contents(down), texels, sizeof(texels)) == 0,
        "texture roundtrip");
  CHECK(((const uint8_t *)mtlc_buffer_contents(readBuf))[3] == 0xab,
        "fill buffer");

  mtlc_shared_event_set_signaled_value(ev, 42);
  CHECK(mtlc_shared_event_signaled_value(ev) == 42, "cpu signal");

  struct mtlc_stencil_descriptor st = mtlc_stencil_descriptor_init();
  mtlc_stencil_descriptor_set_stencil_compare_function(
      st, MTLC_COMPARE_FUNCTION_EQUAL);
  mtlc_stencil_descriptor_set_depth_stencil_pass_operation(
      st, MTLC_STENCIL_OPERATION_REPLACE);
  struct mtlc_depth_stencil_descriptor dsd = mtlc_depth_stencil_descriptor_init();
  mtlc_depth_stencil_descriptor_set_front_face_stencil(dsd, st);
  mtlc_depth_stencil_descriptor_set_back_face_stencil(dsd, st);
  struct mtlc_depth_stencil_state dss = mtlc_device_new_depth_stencil_state(dev, dsd);
  CHECK(!mtlc_depth_stencil_state_is_nil(dss), "depth stencil");

  mtlc_depth_stencil_state_release(dss);
  mtlc_depth_stencil_descriptor_release(dsd);
  mtlc_stencil_descriptor_release(st);
  mtlc_buffer_release(up);
  mtlc_buffer_release(down);
  mtlc_sampler_state_release(ss);
  mtlc_sampler_descriptor_release(sd);
  mtlc_texture_release(mipView);
  mtlc_texture_release(cube);
  mtlc_texture_release(tex);
  mtlc_texture_descriptor_release(td);
  mtlc_shared_event_release(ev);
  mtlc_buffer_release(readBuf);
  mtlc_buffer_release(gpuBuf);
  mtlc_compute_pipeline_state_release(cps);
  mtlc_function_release(fn);
  mtlc_library_release(lib);
  mtlc_command_queue_release(q);
  mtlc_device_release(dev);
  mtlc_autorelease_pool_pop(pool);
  printf(g_fail ? "ext_smoke: FAILED\n" : "ext_smoke: OK\n");
  return g_fail;
}
