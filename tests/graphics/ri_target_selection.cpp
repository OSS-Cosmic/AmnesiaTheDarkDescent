#include "graphics/RIDevice.h"
#include "utest.h"

// RIIsTargetSelected answers "is this backend the active one?" by comparing
// against the renderer's live choice, in every build.
//
// It used to be a compile-time constant in single-backend builds, written as
// `assert(match); return true;`. NDEBUG deletes an assert, so a release
// Vulkan-only build said yes to every backend, including ones it cannot
// possibly be running. RIProgram::loadShaderArtifact asks exactly this question
// to choose between ".spv" and ".dxil", so the Linux build went looking for
// gui.vert.dxil and died at startup with "Couldn't find shader artifact".
//
// A source-text contract test cannot catch that: only evaluating the predicate
// does. RIActiveBackendApi() lives in RIRenderer.cpp; this project links no
// engine sources (that would drag in the whole renderer), so the TU supplies
// the definition itself and drives it.
static uint8_t g_fakeActiveApi = RI_DEVICE_API_UNKNOWN;
uint8_t RIActiveBackendApi() { return g_fakeActiveApi; }

UTEST(RITargetSelection, SelectsOnlyTheActiveApi) {
  const uint8_t apis[] = {RI_DEVICE_API_VK, RI_DEVICE_API_D3D11,
                          RI_DEVICE_API_D3D12, RI_DEVICE_API_MTL};
  for (uint8_t active : apis) {
    g_fakeActiveApi = active;
    for (uint8_t target : apis) {
      ASSERT_EQ(RIIsTargetSelected(target), target == active);
    }
    ASSERT_FALSE(RIIsTargetSelected(RI_DEVICE_API_UNKNOWN));
  }
  g_fakeActiveApi = RI_DEVICE_API_UNKNOWN;
}

// Before InitRIRenderer (and after a failed one) nothing is selected, so no
// backend-specific path runs against an uninitialised renderer.
UTEST(RITargetSelection, NothingSelectedBeforeInit) {
  g_fakeActiveApi = RI_DEVICE_API_UNKNOWN;
  ASSERT_FALSE(RIIsTargetSelected(RI_DEVICE_API_VK));
  ASSERT_FALSE(RIIsTargetSelected(RI_DEVICE_API_D3D12));
  ASSERT_FALSE(RIIsTargetSelected(RI_DEVICE_API_MTL));
}
