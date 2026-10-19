#include "idx.h"
#include <criterion/criterion.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct tentry {
  struct idx_node link;
  unsigned id;
  char name[16];
};

static struct idx_key tkey(idx_ref r) {
  const struct tentry *e = idx_ref_ptr(r);
  return (struct idx_key){e->name, strlen(e->name)};
}

static const struct idx_ops OPS = {.key = tkey};

static struct tentry *tnew(unsigned id) {
  struct tentry *e = calloc(1, sizeof *e);
  cr_assert_not_null(e);
  e->id = id;
  snprintf(e->name, sizeof e->name, "k%08u", id);
  return e;
}

static idx_ref tref(struct tentry *e) { return idx_ref_make(e, e->id % 3); }

static struct idx_key kkey(unsigned id, char buf[16]) {
  snprintf(buf, 16, "k%08u", id);
  return (struct idx_key){buf, strlen(buf)};
}

static uint64_t rng_state = 88172645463325252ull;
static uint64_t rng(void) {
  rng_state ^= rng_state << 13;
  rng_state ^= rng_state >> 7;
  rng_state ^= rng_state << 17;
  return rng_state;
}

#define KEYS 1500

enum { ABSENT = 0, LIVE = 1, DEAD = 2 };

static struct {
  struct idx t;
  unsigned char state[KEYS];
  struct tentry *ent[KEYS];
} M;

static void model_reset(void) {
  memset(&M, 0, sizeof M);
  idx_init(&M.t);
}

static void retire_cb(idx_ref r, void *ctx) {
  (void)ctx;
  struct tentry *e = idx_ref_ptr(r);
  cr_assert_eq(M.state[e->id], DEAD, "retired a node that was not a tombstone");
  cr_assert_eq(idx_ref_tag(r), e->id % 3, "caller tag lost");
  M.state[e->id] = ABSENT;
  M.ent[e->id] = NULL;
  free(e);
}

static void free_cb(idx_ref r, void *ctx) {
  (void)ctx;
  free(idx_ref_ptr(r));
}

static void model_crosscheck(void) {
  size_t live = 0, dead = 0;
  for (unsigned id = 0; id < KEYS; id++) {
    char buf[16];
    idx_ref r = idx_find(&M.t, &OPS, kkey(id, buf));
    if (M.state[id] == LIVE) {
      live++;
      cr_assert(!idx_ref_null(r), "live key %u not found", id);
      cr_assert_eq(idx_ref_ptr(r), M.ent[id]);
      cr_assert_eq(idx_ref_tag(r), id % 3);
      cr_assert(!idx_ref_dead(r));
    } else {
      cr_assert(idx_ref_null(r), "absent/dead key %u found", id);
      if (M.state[id] == DEAD) {
        dead++;
      }
    }
  }
  cr_assert_eq(M.t.dead, dead);
  cr_assert_eq(M.t.total, live + dead);
  cr_assert_eq(idx_count(&M.t), live);
  cr_assert(idx_check(&M.t, &OPS));
}

Test(idx, random_ops_match_reference_model) {
  model_reset();
  for (unsigned step = 0; step < 300000; step++) {
    unsigned id = (unsigned)(rng() % KEYS);
    char buf[16];
    switch (rng() % 8) {
    case 0:
    case 1:
    case 2: { /* insert */
      struct tentry *e = tnew(id);
      idx_ref out = IDX_NULL;
      enum idx_status st = idx_insert(&M.t, &OPS, NULL, tref(e), &out);
      if (M.state[id] == ABSENT) {
        cr_assert_eq(st, IDX_INSERTED);
        M.ent[id] = e;
      } else if (M.state[id] == LIVE) {
        cr_assert_eq(st, IDX_EXISTS);
        cr_assert_eq(idx_ref_ptr(out), M.ent[id]);
        free(e);
      } else {
        cr_assert_eq(st, IDX_REPLACED_DEAD);
        cr_assert_eq(idx_ref_ptr(out), M.ent[id]);
        free(M.ent[id]);
        M.ent[id] = e;
      }
      M.state[id] = LIVE;
      break;
    }
    case 3:
    case 4: { /* remove */
      bool ok = idx_remove(&M.t, &OPS, kkey(id, buf));
      cr_assert_eq(ok, M.state[id] == LIVE);
      if (ok) {
        M.state[id] = DEAD;
      }
      break;
    }
    case 5: { /* replace */
      struct tentry *e = tnew(id);
      idx_ref old = IDX_NULL;
      bool ok = idx_replace(&M.t, &OPS, tref(e), &old);
      cr_assert_eq(ok, M.state[id] == LIVE);
      if (ok) {
        cr_assert_eq(idx_ref_ptr(old), M.ent[id]);
        free(M.ent[id]);
        M.ent[id] = e;
      } else {
        free(e);
      }
      break;
    }
    case 6: { /* find */
      idx_ref r = idx_find(&M.t, &OPS, kkey(id, buf));
      cr_assert_eq(!idx_ref_null(r), M.state[id] == LIVE);
      break;
    }
    default: /* compact when advised */
      if (idx_needs_compact(&M.t)) {
        size_t before = M.t.dead;
        size_t dropped = idx_compact(&M.t, &OPS, NULL, retire_cb, NULL);
        cr_assert_eq(dropped, before);
        cr_assert_eq(M.t.dead, 0);
      }
      break;
    }
    if (step % 128 == 0) {
      cr_assert(idx_check(&M.t, &OPS), "invariants broken at step %u", step);
    }
    if (step % 5000 == 0) {
      model_crosscheck();
    }
  }
  model_crosscheck();
  idx_drain(&M.t, free_cb, NULL);
  cr_assert_eq(M.t.total, 0);
}

Test(idx, sequential_inserts_stay_balanced) {
  struct idx t;
  idx_init(&t);
  enum { N = 50000 };
  for (unsigned i = 0; i < N; i++) {
    idx_ref out;
    cr_assert_eq(idx_insert(&t, &OPS, NULL, tref(tnew(i)), &out), IDX_INSERTED);
    if (i % 1024 == 0) {
      cr_assert(idx_check(&t, &OPS));
    }
  }
  cr_assert(idx_check(&t, &OPS));
  cr_assert_eq(t.total, N);
  char buf[16];
  for (unsigned i = 0; i < N; i += 7) {
    cr_assert(!idx_ref_null(idx_find(&t, &OPS, kkey(i, buf))));
  }
  idx_drain(&t, free_cb, NULL);
}

Test(idx, descending_inserts_stay_balanced) {
  struct idx t;
  idx_init(&t);
  for (unsigned i = 40000; i-- > 0;) {
    idx_ref out;
    cr_assert_eq(idx_insert(&t, &OPS, NULL, tref(tnew(i)), &out), IDX_INSERTED);
  }
  cr_assert(idx_check(&t, &OPS));
  idx_drain(&t, free_cb, NULL);
}

Test(idx, tombstone_lifecycle_and_compaction_thresholds) {
  model_reset();
  for (unsigned id = 0; id < 16; id++) {
    idx_ref out;
    struct tentry *e = tnew(id);
    cr_assert_eq(idx_insert(&M.t, &OPS, NULL, tref(e), &out), IDX_INSERTED);
    M.ent[id] = e;
    M.state[id] = LIVE;
  }
  char buf[16];

  /* 8 of 16 dead is exactly half: not yet. */
  for (unsigned id = 0; id < 8; id++) {
    cr_assert(idx_remove(&M.t, &OPS, kkey(id, buf)));
    M.state[id] = DEAD;
    cr_assert(idx_ref_null(idx_find(&M.t, &OPS, kkey(id, buf))));
  }
  cr_assert_not(idx_needs_compact(&M.t));
  cr_assert_not(idx_remove(&M.t, &OPS, kkey(0, buf)), "double remove");

  cr_assert(idx_remove(&M.t, &OPS, kkey(8, buf)));
  M.state[8] = DEAD;
  cr_assert(idx_needs_compact(&M.t));

  cr_assert_eq(idx_compact(&M.t, &OPS, NULL, retire_cb, NULL), 9);
  cr_assert_eq(M.t.total, 7);
  cr_assert_eq(M.t.dead, 0);
  model_crosscheck();

  /* Resurrection reuses the tombstone's slot without growing the tree. */
  cr_assert(idx_remove(&M.t, &OPS, kkey(9, buf)));
  M.state[9] = DEAD;
  uint32_t total = M.t.total;
  idx_ref out;
  struct tentry *e = tnew(9);
  cr_assert_eq(idx_insert(&M.t, &OPS, NULL, tref(e), &out), IDX_REPLACED_DEAD);
  free(M.ent[9]);
  M.ent[9] = e;
  M.state[9] = LIVE;
  cr_assert_eq(M.t.total, total);
  model_crosscheck();

  /* Everything dead: compaction empties the tree. */
  for (unsigned id = 9; id < 16; id++) {
    cr_assert(idx_remove(&M.t, &OPS, kkey(id, buf)));
    M.state[id] = DEAD;
  }
  cr_assert(idx_needs_compact(&M.t));
  idx_compact(&M.t, &OPS, NULL, retire_cb, NULL);
  cr_assert_eq(M.t.total, 0);
  cr_assert(idx_check(&M.t, &OPS));
}

struct order_ctx {
  unsigned last;
  size_t seen;
  bool first;
};

static bool order_cb(idx_ref r, void *ctx) {
  struct order_ctx *o = ctx;
  const struct tentry *e = idx_ref_ptr(r);
  cr_assert(o->first || e->id > o->last, "foreach out of order");
  o->first = false;
  o->last = e->id;
  o->seen++;
  return true;
}

static bool stop_cb(idx_ref r, void *ctx) {
  (void)r;
  size_t *n = ctx;
  return ++*n < 3;
}

Test(idx, foreach_is_ordered_skips_dead_and_can_stop) {
  model_reset();
  for (unsigned id = 0; id < 100; id++) {
    unsigned k = (id * 37) % 100;
    idx_ref out;
    struct tentry *e = tnew(k);
    cr_assert_eq(idx_insert(&M.t, &OPS, NULL, tref(e), &out), IDX_INSERTED);
    M.ent[k] = e;
    M.state[k] = LIVE;
  }
  char buf[16];
  for (unsigned k = 0; k < 100; k += 3) {
    cr_assert(idx_remove(&M.t, &OPS, kkey(k, buf)));
    M.state[k] = DEAD;
  }
  struct order_ctx o = {.first = true};
  cr_assert(idx_foreach(&M.t, order_cb, &o));
  cr_assert_eq(o.seen, idx_count(&M.t));

  size_t n = 0;
  cr_assert_not(idx_foreach(&M.t, stop_cb, &n));
  cr_assert_eq(n, 3);
  idx_drain(&M.t, free_cb, NULL);
}

static void hook_begin(void *arg) { (*(int *)arg)++; }
static void hook_end(void *arg) { (*(int *)arg)++; }

Test(idx, restructure_hooks_are_balanced_pairs) {
  static const struct idx_ops hooked = {
      .key = tkey, .restructure_begin = hook_begin, .restructure_end = hook_end};
  struct idx t;
  idx_init(&t);
  int calls = 0;
  for (unsigned i = 0; i < 2000; i++) {
    idx_ref out;
    idx_insert(&t, &hooked, &calls, tref(tnew(i)), &out);
    cr_assert_eq(calls % 2, 0, "begin/end must be paired");
  }
  cr_assert_gt(calls, 0, "sequential inserts must trigger rebuilds");
  idx_drain(&t, free_cb, NULL);
}
