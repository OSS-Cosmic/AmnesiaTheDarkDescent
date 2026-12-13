#include "graphics/ToneMapBackendParams.h"

#include "Constants.h" // kRayTracedExposure, kRayTracedGammaBoost, kRayTracedSaturation

namespace hpl {

cToneMapBackendParams ResolveToneMapBackendParams(eRendererBackend aBackend,
                                                  float afUserGamma) {
    // One lighting model: both renderer tiers composite the same physical
    // scene radiance, so they share one tone map. The backend no longer
    // changes it.
    (void)aBackend;
    cToneMapBackendParams params{};
    // Physical radiance (color * intensity / (d^2 + sourceRadiusSq)) lands
    // darker than the retail look, mostly in the shadows. It is lifted with a
    // display-gamma boost (multiplied with the player's slider) plus an
    // optional extra exposure, and clips at display white.
    params.mfGamma = afUserGamma * kRayTracedGammaBoost;
    params.mfExposureMul = kRayTracedExposure;
    // Keep authored chroma; any explicit grading is applied after the encode.
    params.mfSaturation = kRayTracedSaturation;
    return params;
}

} // namespace hpl
