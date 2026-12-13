#define RC_HARDWARE 1
#include "../RcSplit.h"

[shader("compute")]
[numthreads(kRcMaxRays,1,1)]
void rcDepositRays(uint3 group : SV_GroupID, uint lane : SV_GroupIndex)
{
    rcSplitBody(group,lane);
}

[shader("compute")]
[numthreads(128,1,1)]
void rcPixelRays(uint3 id : SV_DispatchThreadID)
{
    rcPixelRaysBody(id.x + id.y * kRcRequestGroupsX * 128u);
}
