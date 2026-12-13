/* CPU/GPU ABI for the raster renderer's opaque resolve. */
#ifndef HPL_STANDARD_LIGHT_DATA_H
#define HPL_STANDARD_LIGHT_DATA_H

#include <cstdint>

namespace hpl {

// Opaque resolve constants shared with StandardLighting.slang.
struct StandardLightCounts {
  float diffuseColorExposure;
  float specularIntensity; // global scale on the resolve's specular (1 = authored)
  uint32_t padding[2];
};
static_assert(sizeof(StandardLightCounts) == 16);

class cWorld;
class iRenderable;

// Per-object light level for AffectedByLightLevel translucent meshes and
// particles: the CPU twin of Scene.slang lightLevelAt. Defined in
// StandardTranslucentPass.cpp.
float StandardTranslucentLightLevel(cWorld *world, iRenderable *object);

} // namespace hpl

#endif
