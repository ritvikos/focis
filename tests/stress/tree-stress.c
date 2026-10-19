/*
 * Concurrency stress test for the tree (plain main so it runs under both
 * ASan and TSan). Invariants checked while threads hammer the same trees:
 *   - "stable" keys are never removed, so a lookup must never miss them, even
 *     while the directory's index is being rebuilt or compacted;
 *   - the "update" key is rewritten continuously and every read must see a
 *     consistent (size, hash) pair, never a torn mix;
 *   - each thread owns a set of churn keys and always sees its own writes;
 *   - directory listings contain every stable file;
 *   - after the threads join, the final contents match exactly;
 *   - a "rebuild storm" phase (one writer forcing constant rebuilds and
 *     compactions, many readers) sees no false miss: this is what the
 *     per-stripe seqlock exists for.
 * Usage: tree-stress [threads] [seconds] [seed] [burst-permille]
 */
#define _POSIX_C_SOURCE 200809L

#include "tree.h"
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define NDIRS 4
#define NSTABLE 300
#define NNESTED 100
#define NCHURN 1024

static struct tree *g_tree;
static _Atomic int g_failures;
static _Atomic unsigned long g_ops;
static double g_deadline;
static unsigned g_burst_permille = 10;

#define CHECK(cond, ...)                                                       \
  do {                                                                         \
    if (!(cond)) {                                                             \
      if (atomic_fetch_add(&g_failures, 1) < 20) {                             \
        fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__);                   \
        fprintf(stderr, __VA_ARGS__);                                          \
        fputc('\n', stderr);                                                   \
      }                                                                        \
    }                                                                          \
  } while (0)

static double now(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

struct rng {
  uint64_t s;
};

static uint64_t rnd(struct rng *r) {
  r->s ^= r->s << 13;
  r->s ^= r->s >> 7;
  r->s ^= r->s << 17;
  return r->s;
}

static size_t stable_size(int d, int i) {
  return 1000 + (size_t)d * 1000 + (size_t)i;
}
static unsigned char stable_byte(int d, int i) {
  return (unsigned char)((d * 31 + i) & 0xff);
}

static void populate(void) {
  unsigned char h[SHA256_LEN];
  char p[64];
  for (int d = 0; d < NDIRS; d++) {
    for (int i = 0; i < NSTABLE; i++) {
      memset(h, stable_byte(d, i), sizeof h);
      snprintf(p, sizeof p, "d%d/s%03d", d, i);
      CHECK(tree_put_file(g_tree, p, stable_size(d, i), h) == TREE_OK, "%s", p);
    }
    for (int i = 0; i < NNESTED; i++) {
      memset(h, stable_byte(d, i), sizeof h);
      snprintf(p, sizeof p, "d%d/sub/s%03d", d, i);
      CHECK(tree_put_file(g_tree, p, stable_size(d, i), h) == TREE_OK, "%s", p);
    }
  }
  memset(h, 0, sizeof h);
  CHECK(tree_put_file(g_tree, "upd/f", 0, h) == TREE_OK, "upd");
}

static void check_stable(struct rng *r) {
  int d = (int)(rnd(r) % NDIRS);
  int i = (int)(rnd(r) % NSTABLE);
  bool nested = (rnd(r) & 1) != 0;
  if (nested) {
    i %= NNESTED;
  }
  char p[64];
  snprintf(p, sizeof p, nested ? "d%d/sub/s%03d" : "d%d/s%03d", d, i);
  size_t size;
  unsigned char h[SHA256_LEN];
  bool found = tree_search(g_tree, p, &size, h);
  CHECK(found, "stable key missing: %s", p);
  if (found) {
    unsigned char want[SHA256_LEN];
    memset(want, stable_byte(d, i), sizeof want);
    CHECK(size == stable_size(d, i) && memcmp(h, want, sizeof h) == 0,
          "stable key corrupt: %s", p);
  }
}

static void check_update_key(void) {
  size_t size;
  unsigned char h[SHA256_LEN];
  if (tree_search(g_tree, "upd/f", &size, h)) {
    for (int i = 0; i < SHA256_LEN; i++) {
      CHECK(h[i] == (unsigned char)(size & 0xff), "torn update read");
    }
  } else {
    CHECK(false, "update key vanished");
  }
}

static bool count_stable(const char *name, size_t len,
                         const struct tree_info *info, void *ctx) {
  (void)info;
  if (len == 4 && name[0] == 's') {
    (*(int *)ctx)++;
  }
  return true;
}

static void check_listing(struct rng *r) {
  char p[16];
  snprintf(p, sizeof p, "d%d", (int)(rnd(r) % NDIRS));
  int n = 0;
  CHECK(tree_foreach_child(g_tree, p, count_stable, &n) == TREE_OK, "list %s",
        p);
  CHECK(n == NSTABLE, "listing of %s saw %d stable files", p, n);
}

struct worker {
  int tid;
  uint64_t seed;
  bool live[NCHURN];
};

static void churn_path(char *p, size_t n, const struct worker *w, int k) {
  snprintf(p, n, "d%d/w%d_%04d", k % NDIRS, w->tid, k);
}

static void churn_step(struct worker *w, struct rng *r) {
  int k = (int)(rnd(r) % NCHURN);
  char p[64];
  unsigned char h[SHA256_LEN];
  memset(h, (unsigned char)k, sizeof h);
  churn_path(p, sizeof p, w, k);
  if (w->live[k]) {
    CHECK(tree_remove(g_tree, p) == TREE_OK, "remove own %s", p);
    CHECK(!tree_search(g_tree, p, NULL, NULL), "still visible: %s", p);
  } else {
    CHECK(tree_put_file(g_tree, p, (size_t)k, h) == TREE_OK, "put own %s", p);
    size_t size;
    CHECK(tree_search(g_tree, p, &size, NULL) && size == (size_t)k,
          "own write invisible: %s", p);
  }
  w->live[k] = !w->live[k];
}

static void churn_burst(struct worker *w) {
  bool insert = true;
  for (int pass = 0; pass < 2; pass++) {
    for (int k = 0; k < NCHURN; k++) {
      char p[64];
      unsigned char h[SHA256_LEN];
      memset(h, (unsigned char)k, sizeof h);
      churn_path(p, sizeof p, w, k);
      if (insert && !w->live[k]) {
        CHECK(tree_put_file(g_tree, p, (size_t)k, h) == TREE_OK, "burst put");
        w->live[k] = true;
      } else if (!insert && w->live[k]) {
        CHECK(tree_remove(g_tree, p) == TREE_OK, "burst remove");
        w->live[k] = false;
      }
    }
    insert = false;
  }
}

static void update_step(uint64_t *counter) {
  unsigned char h[SHA256_LEN];
  uint64_t n = ++*counter;
  memset(h, (unsigned char)(n & 0xff), sizeof h);
  CHECK(tree_update(g_tree, "upd/f", (size_t)n, h) == TREE_OK, "update");
}

static void rename_step(int *state) {
  unsigned char h[SHA256_LEN];
  memset(h, 1, sizeof h);
  if (*state == 0) {
    for (int i = 0; i < 20; i++) {
      char p[32];
      snprintf(p, sizeof p, "rn/a/f%d", i);
      tree_put_file(g_tree, p, (size_t)i, h);
    }
    *state = 1;
  }
  const char *from = (*state == 1) ? "rn/a" : "rn/b";
  const char *to = (*state == 1) ? "rn/b" : "rn/a";
  CHECK(tree_rename(g_tree, from, to) == TREE_OK, "rename %s", from);
  *state = (*state == 1) ? 2 : 1;
  size_t size;
  CHECK(tree_search(g_tree, (*state == 1) ? "rn/a/f3" : "rn/b/f3", &size,
                    NULL) &&
            size == 3,
        "renamed dir lost a file");
}

static void dirchurn_step(struct rng *r) {
  unsigned char h[SHA256_LEN];
  memset(h, 4, sizeof h);
  char p[64];
  for (int i = 0; i < 30; i++) {
    snprintf(p, sizeof p, "tmp/x%d/y/f%d", (int)(rnd(r) % 3), i);
    tree_put_file(g_tree, p, (size_t)i, h);
  }
  size_t size;
  if (tree_search(g_tree, "tmp/x0/y/f5", &size, h)) {
    CHECK(size == 5, "tmp file corrupt");
  }
  tree_remove(g_tree, "tmp");
}

static void *worker_main(void *arg) {
  struct worker *w = arg;
  struct rng r = {w->seed | 1};
  uint64_t upd = 0;
  int rn_state = 0;
  unsigned long ops = 0;
  while (now() < g_deadline) {
    for (int b = 0; b < 64; b++, ops++) {
      if (w->tid >= 3 && rnd(&r) % 1000 < g_burst_permille) {
        churn_burst(w);
        continue;
      }
      unsigned x = (unsigned)(rnd(&r) % 100);
      if (x < 60) {
        check_stable(&r);
      } else if (x < 70) {
        check_update_key();
      } else if (x < 90) {
        churn_step(w, &r);
      } else if (x < 93) {
        check_listing(&r);
      } else if (x < 99) {
        if (w->tid == 0) {
          update_step(&upd);
        } else if (w->tid == 1) {
          rename_step(&rn_state);
        } else if (w->tid == 2) {
          dirchurn_step(&r);
        } else {
          check_stable(&r);
        }
      }
    }
  }
  atomic_fetch_add(&g_ops, ops);
  return NULL;
}

#define NSTORM 64
#define STORM_CHURN 200

static _Atomic bool g_storm_stop;

static void *storm_reader(void *arg) {
  struct rng r = {(uint64_t)(uintptr_t)arg * 0x9E3779B97F4A7C15ull | 1};
  char p[32];
  while (!atomic_load(&g_storm_stop)) {
    snprintf(p, sizeof p, "storm/s%02u", (unsigned)(rnd(&r) % NSTORM));
    CHECK(tree_search(g_tree, p, NULL, NULL), "false miss in storm: %s", p);
  }
  return NULL;
}

static void storm_phase(int nreaders, double secs) {
  unsigned char h[SHA256_LEN] = {0};
  char p[32];
  for (int i = 0; i < NSTORM; i++) {
    snprintf(p, sizeof p, "storm/s%02d", i);
    CHECK(tree_put_file(g_tree, p, 1, h) == TREE_OK, "storm populate");
  }
  atomic_store(&g_storm_stop, false);
  pthread_t *th = calloc((size_t)nreaders, sizeof *th);
  for (int i = 0; i < nreaders; i++) {
    pthread_create(&th[i], NULL, storm_reader, (void *)(uintptr_t)(i + 1));
  }
  double end = now() + secs;
  while (now() < end) {
    for (int i = 0; i < STORM_CHURN; i++) {
      snprintf(p, sizeof p, "storm/x%04d", i);
      CHECK(tree_put_file(g_tree, p, 1, h) == TREE_OK, "storm put");
    }
    for (int i = 0; i < STORM_CHURN; i++) {
      snprintf(p, sizeof p, "storm/x%04d", i);
      CHECK(tree_remove(g_tree, p) == TREE_OK, "storm remove");
    }
  }
  atomic_store(&g_storm_stop, true);
  for (int i = 0; i < nreaders; i++) {
    pthread_join(th[i], NULL);
  }
  free(th);
}

int main(int argc, char **argv) {
  int nthreads = argc > 1 ? atoi(argv[1]) : 8;
  double secs = argc > 2 ? atof(argv[2]) : 5.0;
  uint64_t seed = argc > 3 ? strtoull(argv[3], NULL, 10) : 12345;
  if (argc > 4) {
    g_burst_permille = (unsigned)atoi(argv[4]);
  }
  if (nthreads < 4) {
    nthreads = 4;
  }

  g_tree = tree_new("root");
  CHECK(g_tree != NULL, "tree_new");
  populate();

  g_deadline = now() + secs;
  pthread_t *th = calloc((size_t)nthreads, sizeof *th);
  struct worker *ws = calloc((size_t)nthreads, sizeof *ws);
  for (int i = 0; i < nthreads; i++) {
    ws[i].tid = i;
    ws[i].seed = seed * 0x9E3779B97F4A7C15ull + (uint64_t)i * 7919u + 1;
    pthread_create(&th[i], NULL, worker_main, &ws[i]);
  }
  for (int i = 0; i < nthreads; i++) {
    pthread_join(th[i], NULL);
  }

  storm_phase(nthreads - 1, secs / 2);

  struct rng r = {1};
  for (int d = 0; d < NDIRS; d++) {
    for (int i = 0; i < NSTABLE; i++) {
      check_stable(&r);
    }
  }
  for (int d = 0; d < NDIRS; d++) {
    char p[16];
    int n = 0;
    snprintf(p, sizeof p, "d%d", d);
    tree_foreach_child(g_tree, p, count_stable, &n);
    CHECK(n == NSTABLE, "final listing of %s: %d", p, n);
  }
  for (int i = 0; i < nthreads; i++) {
    for (int k = 0; k < NCHURN; k++) {
      char p[64];
      churn_path(p, sizeof p, &ws[i], k);
      CHECK(tree_search(g_tree, p, NULL, NULL) == ws[i].live[k],
            "final state of %s", p);
    }
  }
  check_update_key();

  tree_destroy(g_tree);
  free(th);
  free(ws);

  int failures = atomic_load(&g_failures);
  printf("tree-stress: threads=%d secs=%.1f ops=%lu failures=%d\n", nthreads,
         secs, atomic_load(&g_ops), failures);
  return failures ? 1 : 0;
}
