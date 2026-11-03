#define _GNU_SOURCE
#include "tree.h"
#include "tree_stats.h"
#include <errno.h>
#include <inttypes.h>
#include <malloc.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <time.h>
#include <unistd.h>

struct entry {
  struct tree_node node;
  char name[];
};

struct memory {
  uint64_t rss, peak, arena, allocated, mapped;
};

static size_t n, key_bytes, payload, entry_bytes;
static char (*keys)[40];
static unsigned *order;
static uint64_t random_state = UINT64_C(88172645463325252);
static uint64_t *samples;
static size_t sample_count;
static bool latency_pass;
static const char *perf_workload;
static struct tree tree;
static struct entry **entries;
static uint64_t allocated_bytes, checksum;
static void fail(const char *message);

/* perf starts disabled. Acknowledgements exclude setup from hardware counts. */
static void perf_control(const char *command) {
  const char *control = getenv("TREE_PERF_CONTROL");
  const char *ack = getenv("TREE_PERF_ACK");
  if (!control || !ack) {
    return;
  }
  FILE *out = fopen(control, "w");
  if (!out || fprintf(out, "%s\n", command) < 0 || fclose(out)) {
    fail("perf control write failed");
  }
  FILE *in = fopen(ack, "r");
  char line[64];
  if (!in || !fgets(line, sizeof line, in) || fclose(in)) {
    fail("perf acknowledgement failed");
  }
}

static void fail(const char *message) {
  fprintf(stderr, "benchmark: %s\n", message);
  exit(EXIT_FAILURE);
}
static void *allocate(size_t bytes) {
  void *p = malloc(bytes);
  if (!p) {
    perror("malloc");
    exit(EXIT_FAILURE);
  }
  return p;
}
static uint64_t now(void) {
  struct timespec t;
  if (clock_gettime(CLOCK_MONOTONIC, &t)) {
    perror("clock_gettime");
    exit(EXIT_FAILURE);
  }
  return (uint64_t)t.tv_sec * UINT64_C(1000000000) + (uint64_t)t.tv_nsec;
}
static uint64_t random_next(void) {
  random_state ^= random_state << 13;
  random_state ^= random_state >> 7;
  random_state ^= random_state << 17;
  return random_state;
}
static struct tree_key key(const void *p) {
  const struct entry *e = tree_ptr_strip(p);
  return (struct tree_key){e->name, key_bytes};
}
static const struct tree_ops ops = {.key = key};
static struct tree_key query(unsigned id) {
  return (struct tree_key){keys[id], key_bytes};
}
static void *tagged(struct entry *e, unsigned id) {
  return tree_ptr_make(e, id % 4);
}
static struct entry *new_entry(unsigned id) {
  struct entry *e = aligned_alloc(16, entry_bytes);
  if (!e) {
    perror("aligned_alloc");
    exit(EXIT_FAILURE);
  }
  /* Fault in all pages, including the payload, before timed insertion. */
  memset(e, 0, entry_bytes);
  memcpy(e->name, keys[id], key_bytes + 1);
  return e;
}
static struct memory memory(void) {
  struct memory m = {0};
  FILE *f = fopen("/proc/self/statm", "r");
  unsigned long pages, resident;
  if (!f || fscanf(f, "%lu %lu", &pages, &resident) != 2) {
    fail("cannot read /proc/self/statm");
  }
  fclose(f);
  long page_size = sysconf(_SC_PAGESIZE);
  if (page_size < 0) {
    fail("cannot read page size");
  }
  m.rss = (uint64_t)resident * (uint64_t)page_size;
  struct rusage usage;
  if (getrusage(RUSAGE_SELF, &usage)) {
    perror("getrusage");
    exit(EXIT_FAILURE);
  }
  m.peak = (uint64_t)usage.ru_maxrss * 1024;
  struct mallinfo2 mi = mallinfo2();
  m.arena = mi.arena;
  m.allocated = mi.uordblks;
  m.mapped = mi.hblkhd;
  return m;
}
struct shape {
  size_t live, total;
  unsigned height;
  uint64_t depth_sum;
};
static void inspect(void *r, unsigned depth, struct shape *s) {
  if (tree_ptr_null(r)) {
    return;
  }
  s->total++;
  if (depth > s->height) {
    s->height = depth;
  }
  if (!tree_ptr_dead(r)) {
    s->live++;
    s->depth_sum += depth;
  }
  struct tree_node *node = tree_ptr_node(r);
  inspect(node->left, depth + 1, s);
  inspect(node->right, depth + 1, s);
}
static int compare_u64(const void *a, const void *b) {
  uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
  return (x > y) - (x < y);
}
static uint64_t start_operation(size_t i) {
  return latency_pass || i % 64 == 0 ? now() : 0;
}
static void end_operation(uint64_t begin) {
  if (begin) {
    samples[sample_count++] = now() - begin;
  }
}
static uint64_t begin_workload(void) {
  memset(&tree_stats, 0, sizeof tree_stats);
  sample_count = 0;
  return now();
}
static void report(const char *workload, size_t count, uint64_t elapsed) {
  struct memory m = memory();
  struct shape s = {0};
  inspect(tree.root, 0, &s);
  if (!tree_check(&tree, &ops)) {
    fail("tree_check failed");
  }
  qsort(samples, sample_count, sizeof *samples, compare_u64);
#ifdef TREE_RB
  const char *impl = "rb";
  double bound = tree.total ? 2 * log2((double)tree.total + 1) : 0;
#else
  const char *impl = "scapegoat";
  double bound = tree.total ? floor(log((double)tree.total) / log(4.0 / 3)) : 0;
#endif
  printf("%s,%zu,%zu,%zu,%s,%zu,%" PRIu64 ",%" PRIu64 ",%" PRIu64
         ",%" PRIu64 ",%" PRIu64 ",%zu,%u,%u,%u,%.3f,%.6f,%.6f",
         impl, n, key_bytes, payload, workload, count, elapsed,
         sample_count ? samples[sample_count / 2] : 0,
         sample_count ? samples[(sample_count - 1) * 99 / 100] : 0,
         sample_count ? samples[(sample_count - 1) * 999 / 1000] : 0,
         sample_count ? samples[sample_count - 1] : 0,
         sizeof(struct tree_node), tree.total, tree.dead, s.height, bound,
         s.live ? (double)s.depth_sum / (double)s.live : 0,
         tree.total ? (double)tree.dead / tree.total : 0);
  printf(",%zu,%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64
         ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64
         ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%u,%zu,%zu,",
         entry_bytes, allocated_bytes, m.rss, m.peak, m.arena, m.allocated,
         m.mapped, tree_stats.rebuilds, tree_stats.nodes_rebuilt,
         tree_stats.rebuild_ns, tree_stats.rotations, tree_stats.recolours,
         tree_stats.inserts_rotated, tree_stats.max_path,
         TREE_MAX_DEPTH * sizeof(void **),
         tree_stats.max_path * sizeof(void **));
  for (unsigned i = 0; i < 33; i++) {
    printf("%s%" PRIu64, i ? ";" : "", tree_stats.rebuild_sizes[i]);
  }
  puts("");
}
static void free_entry(void *p, void *ctx) {
  (void)ctx;
  free(tree_ptr_strip(p));
}
static void make_entries(void) {
  allocated_bytes = 0;
  for (unsigned i = 0; i < n; i++) {
    entries[i] = new_entry(i);
    allocated_bytes += malloc_usable_size(entries[i]);
  }
}
static void insert_order(const char *name, unsigned direction) {
  uint64_t begin = begin_workload();
  for (unsigned i = 0; i < n; i++) {
    unsigned id = direction == 0 ? order[i] : direction == 1 ? i :
                  (unsigned)n - i - 1;
    void *out;
    uint64_t stamp = start_operation(i);
    enum tree_status status =
        tree_insert(&tree, &ops, tagged(entries[id], id), &out);
    end_operation(stamp);
    if (status != TREE_INSERTED) {
      fail("unexpected insert result");
    }
  }
  report(name, n, now() - begin);
}
static void finds(const char *name, size_t count, size_t offset, bool absent,
                  bool permuted) {
  if (perf_workload) {
    perf_control("enable");
  }
  uint64_t begin = begin_workload();
  for (unsigned i = 0; i < count; i++) {
    unsigned id = permuted ? order[i + offset] : order[i] + (unsigned)offset;
    uint64_t stamp = start_operation(i);
    void *p = tree_find(&tree, &ops, query(id));
    end_operation(stamp);
    if (tree_ptr_null(p) != absent) {
      fail("incorrect find result");
    }
    checksum += !tree_ptr_null(p);
  }
  uint64_t elapsed = now() - begin;
  if (perf_workload) {
    perf_control("disable");
  }
  report(name, count, elapsed);
}
static void remove_range(const char *name, size_t first, size_t last) {
  uint64_t begin = begin_workload();
  for (size_t i = first; i < last; i++) {
    uint64_t stamp = start_operation(i - first);
    bool removed = tree_remove(&tree, &ops, query(order[i]));
    end_operation(stamp);
    if (!removed) {
      fail("remove failed");
    }
  }
  report(name, last - first, now() - begin);
}
static void reinsert(void) {
  size_t count = n * 9 / 10;
  struct entry **fresh = allocate(count * sizeof *fresh);
  struct entry **old = allocate(count * sizeof *old);
  for (size_t i = 0; i < count; i++) {
    fresh[i] = new_entry(order[i]);
  }
  uint64_t begin = begin_workload();
  for (size_t i = 0; i < count; i++) {
    unsigned id = order[i];
    void *out;
    uint64_t stamp = start_operation(i);
    enum tree_status status =
        tree_insert(&tree, &ops, tagged(fresh[i], id), &out);
    end_operation(stamp);
    if (status != TREE_REPLACED_DEAD) {
      fail("reinsertion did not replace tombstone");
    }
    old[i] = tree_ptr_strip(out);
    entries[id] = fresh[i];
  }
  uint64_t elapsed = now() - begin;
  for (size_t i = 0; i < count; i++) {
    free(old[i]);
  }
  free(old);
  free(fresh);
  report("reinsert", count, elapsed);
}
static void mixed(void) {
  unsigned char *live = calloc(2 * n, 1);
  unsigned *ids = allocate(n * sizeof *ids);
  unsigned char *kinds = allocate(n);
  struct entry **candidates = calloc(n, sizeof *candidates);
  void **garbage = allocate(n * sizeof *garbage);
  if (!live || !candidates) {
    fail("mixed workload allocation failed");
  }
  memset(live, 1, n);
  size_t garbage_count = 0;
  for (size_t i = 0; i < n; i++) {
    /* Exact 70/20/10 split, with pre-generated random keys. */
    kinds[i] = i % 10 < 7 ? 0 : i % 10 < 9 ? 1 : 2;
    ids[i] = (unsigned)(random_next() % (2 * n));
    if (kinds[i] == 1) {
      candidates[i] = new_entry(ids[i]);
    }
  }
  uint64_t begin = begin_workload();
  for (size_t i = 0; i < n; i++) {
    unsigned id = ids[i];
    uint64_t stamp = start_operation(i);
    if (kinds[i] == 0) {
      void *p = tree_find(&tree, &ops, query(id));
      end_operation(stamp);
      if (!tree_ptr_null(p) != live[id]) {
        fail("mixed find disagrees with model");
      }
      checksum += !tree_ptr_null(p);
    } else if (kinds[i] == 1) {
      void *out;
      enum tree_status status =
          tree_insert(&tree, &ops, tagged(candidates[i], id), &out);
      end_operation(stamp);
      if (live[id]) {
        if (status != TREE_EXISTS) {
          fail("mixed duplicate disagrees with model");
        }
        garbage[garbage_count++] = candidates[i];
      } else {
        if (status != TREE_INSERTED && status != TREE_REPLACED_DEAD) {
          fail("mixed insertion failed");
        }
        if (status == TREE_REPLACED_DEAD) {
          allocated_bytes -= malloc_usable_size(tree_ptr_strip(out));
          garbage[garbage_count++] = tree_ptr_strip(out);
        }
        allocated_bytes += malloc_usable_size(candidates[i]);
        live[id] = 1;
      }
    } else {
      bool removed = tree_remove(&tree, &ops, query(id));
      end_operation(stamp);
      if (removed != live[id]) {
        fail("mixed remove disagrees with model");
      }
      live[id] = 0;
    }
  }
  uint64_t elapsed = now() - begin;
  for (size_t i = 0; i < garbage_count; i++) {
    free(garbage[i]);
  }
  report("mixed_70_20_10", n, elapsed);
  free(live);
  free(ids);
  free(kinds);
  free(candidates);
  free(garbage);
}

int main(int argc, char **argv) {
  if (argc != 5 && argc != 6) {
    fail("usage: tree-bench N KEY_BYTES PAYLOAD_BYTES LATENCY_PASS [find_hits|find_misses]");
  }
  char *end;
  errno = 0;
  n = strtoul(argv[1], &end, 10);
  if (errno || *end || n < 10 || n > UINT32_MAX / 2 || n % 10) {
    fail("N must be a multiple of 10 between 10 and UINT32_MAX/2");
  }
  key_bytes = (size_t)strtoul(argv[2], &end, 10);
  if (*end || (key_bytes != 8 && key_bytes != 30)) {
    fail("key size must be 8 or 30");
  }
  payload = (size_t)strtoul(argv[3], &end, 10);
  if (*end || (payload != 0 && payload != 64)) {
    fail("payload size must be 0 or 64");
  }
  latency_pass = strcmp(argv[4], "1") == 0;
  if (argc == 6) {
    perf_workload = argv[5];
    if (strcmp(perf_workload, "find_hits") && strcmp(perf_workload, "find_misses")) {
      fail("perf workload must be find_hits or find_misses");
    }
  }
  entry_bytes = (sizeof(struct entry) + key_bytes + 1 + payload + 15) &
                ~(size_t)15;
  keys = allocate(2 * n * sizeof *keys);
  order = allocate(n * sizeof *order);
  entries = allocate(n * sizeof *entries);
  samples = allocate(n * sizeof *samples);
  for (unsigned i = 0; i < 2 * n; i++) {
    unsigned value = i < n ? i * 2 : (i - (unsigned)n) * 2 + 1;
    if (key_bytes == 8) {
      snprintf(keys[i], sizeof keys[i], "%08x", value);
    } else {
      snprintf(keys[i], sizeof keys[i], "root/dir/subdir/group/%08x", value);
    }
  }
  for (unsigned i = 0; i < n; i++) {
    order[i] = i;
  }
  for (size_t i = n - 1; i; i--) {
    size_t j = random_next() % (i + 1);
    unsigned tmp = order[i];
    order[i] = order[j];
    order[j] = tmp;
  }
  tree_init(&tree);
  make_entries();
  report("allocated_before_insert", 0, 0);
  insert_order("insert_random", 0);
  if (perf_workload) {
    bool miss = strcmp(perf_workload, "find_misses") == 0;
    finds(perf_workload, n, miss ? n : 0, miss, !miss);
    tree_drain(&tree, free_entry, NULL);
    free(samples);
    free(entries);
    free(order);
    free(keys);
    return 0;
  }
  finds("find_hits", n, 0, false, true);
  finds("find_misses", n, n, true, false);
  remove_range("remove_to_50", 0, n / 2);
  finds("find_live_after_50", n / 2, n / 2, false, true);
  finds("find_deleted_after_50", n / 2, 0, true, true);
  remove_range("remove_to_90", n / 2, n * 9 / 10);
  reinsert();
  mixed();
  size_t total = tree.total;
  uint64_t begin = begin_workload();
  tree_drain(&tree, free_entry, NULL);
  uint64_t elapsed = now() - begin;
  samples[sample_count++] = elapsed;
  allocated_bytes = 0;
  report("drain", total, elapsed);
  for (unsigned direction = 1; direction <= 2; direction++) {
    make_entries();
    insert_order(direction == 1 ? "insert_ascending" : "insert_descending",
                 direction);
    tree_drain(&tree, free_entry, NULL);
  }
  fprintf(stderr, "checksum=%" PRIu64 "\n", checksum);
  free(samples);
  free(entries);
  free(order);
  free(keys);
  return 0;
}
