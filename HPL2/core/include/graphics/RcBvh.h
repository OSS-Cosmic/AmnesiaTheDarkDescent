#pragma once
#include "RC/RcTypes.h"
#include <algorithm>
#include <vector>

namespace hpl {
// Preorder layout. Interior nodes skip an entire subtree on a miss. A
// triangle leaf advances by one, so traversal has no stack depth limit.
struct RcBvhNode {
  float3 lo;
  uint32_t slotPlusOne;
  float3 hi;
  uint32_t primitiveOrSkip;
};
static_assert(sizeof(RcBvhNode) == 32);

inline void RcBuildTree(std::vector<RcBvhNode>& nodes, RcBvhNode *first, size_t count) {
  if (!count) return;
  if (count == 1) {
    nodes.push_back(*first);
    return;
  }
  RcBvhNode box{first->lo, 0, first->hi, 0};
  for (size_t i = 1; i < count; ++i)
    for (int a = 0; a < 3; ++a) {
      box.lo[a] = std::min(box.lo[a], first[i].lo[a]);
      box.hi[a] = std::max(box.hi[a], first[i].hi[a]);
    }
  int axis = 0;
  for (int a = 1; a < 3; ++a)
    if (box.hi[a] - box.lo[a] > box.hi[axis] - box.lo[axis]) axis = a;
  const size_t index = nodes.size(), mid = count / 2;
  nodes.push_back(box);
  std::nth_element(first, first + mid, first + count, [axis](const auto &a, const auto &b) {
    return a.lo[axis] + a.hi[axis] < b.lo[axis] + b.hi[axis];
  });
  RcBuildTree(nodes, first, mid);
  RcBuildTree(nodes, first + mid, count - mid);
  nodes[index].primitiveOrSkip = static_cast<uint32_t>(nodes.size());
}
}
