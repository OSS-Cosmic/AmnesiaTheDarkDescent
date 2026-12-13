#ifndef HPL_WORLD_LIGHT_BINDINGS_H
#define HPL_WORLD_LIGHT_BINDINGS_H

#include "graphics/GlobalManagedSets.h" // PointLight / SpotLight / RectLight / DirectionalLight
#include "graphics/Graphics.h"
#include "graphics/RIProgram.h"
#include "scene/World.h"

#include <algorithm>
#include <vector>

namespace hpl {

// The world's light buffers (set kWorldSet: gPointLights, gSpotLights,
// gAreaLights, gDirectionalLights). One lighting model: every raster pass that
// shades lights binds these, the same buffers the ray-traced renderer reads.
// cWorld::PrepareFrame runs before any renderer draws, so each buffer holds at
// least one element. Before the first bake a buffer can be null; it is pushed
// as an optional empty binding, which callers that reject empty descriptors
// must allow for. Names a program does not reflect are skipped by RIProgram.
inline void AppendWorldLightBindings(std::vector<RIProgram::DescriptorBinding> &bnd,
                                     cWorld *world) {
  if (!world)
    return;
  auto add = [&](const char *name, RIBuffer *buf, uint32_t cnt, size_t stride) {
    if (!buf) {
      bnd.emplace_back(name, RIDescriptor(), 0, true);
      return;
    }
    bnd.emplace_back(name, RIDescriptor::storageBuffer(
                               &Interface<cGraphics>::Get()->device, buf, 0,
                               std::max<uint32_t>(cnt, 1u) * stride,
                               static_cast<uint32_t>(stride), false, true));
  };
  add("gPointLights", world->GetPointLightBuffer(), world->GetPointLightCount(),
      sizeof(PointLight));
  add("gSpotLights", world->GetSpotLightBuffer(), world->GetSpotLightCount(),
      sizeof(SpotLight));
  add("gAreaLights", world->GetAreaLightBuffer(), world->GetAreaLightCount(),
      sizeof(RectLight));
  add("gDirectionalLights", world->GetDirectionalLightBuffer(),
      world->GetDirectionalLightCount(), sizeof(DirectionalLight));
}

} // namespace hpl

#endif // HPL_WORLD_LIGHT_BINDINGS_H
