#pragma once

/* Optional process-local instrumentation, not part of the tree API. */
#include <stdint.h>

struct tree_statistics {
  uint64_t rebuilds, nodes_rebuilt, rebuild_ns;
  uint64_t rebuild_sizes[33]; /* bucket floor(log2(nodes)) */
  uint64_t rotations, recolours, inserts_rotated;
  unsigned max_path;
};

#ifdef TREE_STATS
extern struct tree_statistics tree_stats;
#endif
