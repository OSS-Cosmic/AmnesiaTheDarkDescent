#define RC_HARDWARE 1
#include "../RcShadowCommon.h"
[shader("compute")]
[numthreads(kRcTileSize, kRcTileSize, 1)]
void rcShadow(uint3 id : SV_DispatchThreadID, uint lane : SV_GroupIndex)
{
    rcShadowBody(id, lane);
}
