#ifndef HPL_TONEMAP_BACKEND_PARAMS_H
#define HPL_TONEMAP_BACKEND_PARAMS_H

#include "graphics/GraphicsTypes.h"

namespace hpl {

    //------------------------------------------------------------------------
    // The three tonemap push constants that once depended on the renderer
    // backend. With one lighting model both tiers composite physical scene
    // radiance and resolve to the same values; the backend argument is kept so
    // callers need not change. See kRayTracedExposure / kRayTracedSaturation in
    // amnesia/slang/Constants.h for the reasoning behind each value.

    struct cToneMapBackendParams
    {
        // User display-gamma times kRayTracedGammaBoost.
        float mfGamma = 1.0f;
        // Multiplies the tone map's scene exposure (kRayTracedExposure).
        float mfExposureMul = 1.0f;
        // Chroma scale toward Rec.709 luma. 1 = exact no-op.
        float mfSaturation = 1.0f;
    };

    cToneMapBackendParams ResolveToneMapBackendParams(eRendererBackend aBackend, float afUserGamma);
}

#endif
