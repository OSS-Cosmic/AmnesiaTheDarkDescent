// Prepare depth values for ambient occlusion by sampling position texture
// and converting to view-space depth. Outputs a 2D array where each layer
// represents a 4x4 region of the full-resolution image, packed into 16 slices.

#include "../HostDefinitions.h"
#include "../StandardAo.h"
import StandardAmbientOcclusion;
import PerFrame.resource;

[vk::binding(1, 2)]
Texture2D<float4> positionTexture;

[vk::binding(12, 2)]
RWTexture2DArray<float> aoPreparedDepthTexture;

// NOTE: Device depth linearization is NOT applied here, unlike enhanced OpenGL.
// The output is raw view-space linear depth.

[shader("compute")]
[numthreads(16, 16, 1)]
void csMain(uint3 dtid : SV_DispatchThreadID)
{
    uint2 quarterDim = (uint2(gPerFrame.viewportSize) + uint2(3u, 3u)) / 4u;
    // Guard against out-of-bounds threads
    if (dtid.x >= quarterDim.x || dtid.y >= quarterDim.y)
        return;

    // Process each of the 16 slices in the 4x4 block
    for (uint s = 0u; s < 16u; ++s)
    {
        // One shared mapping for all three passes; see StandardAo.h.
        uint2 fullResPix = standardAoSlicePixel(dtid.xy, s);

        // Load position from texture
        float4 pos = positionTexture.Load(int3(fullResPix, 0));

        // Compute view-space depth: -(viewMat * pos).z
        // pos.w <= 0 indicates invalid/out-of-bounds pixel
        float viewDepth;
        if (pos.w <= 0.0f)
        {
            // Invalid position or out-of-bounds; use far plane (large positive depth).
            // The target is R16_SFLOAT: 1e6 is past half's 65504 maximum and
            // stores +inf, which turns AO taps into inf*0 = NaN. Under Metal's
            // fast math saturate(NaN) is not 0, so those NaNs read as full
            // occlusion. 65000 is finite in half and still far beyond RADIUS.
            viewDepth = 65000.0f;
        }
        else
        {
            // Transform world position to view space and extract Z
            float4 viewPos = mul(gPerFrame.viewMat, pos);
            viewDepth = -viewPos.z;
        }

        // Store in the corresponding slice of the output texture array
        aoPreparedDepthTexture[uint3(dtid.xy, s)] = viewDepth;
    }
}
