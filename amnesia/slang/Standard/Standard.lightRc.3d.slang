#define STANDARD_RC 1
#include "StandardLightResolve.h"

[shader("vertex")]
V vsMain(uint id : SV_VertexID) { return standardLightVertex(id); }

[shader("pixel")]
float4 psMain(V v) : SV_TARGET0 { return standardLightPixel(v); }
