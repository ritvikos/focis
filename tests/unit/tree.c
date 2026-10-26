#include "tree.h"
#include <criterion/criterion.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct tentry {
  struct tree_node link;
  unsigned id;
  char name[16];
};

static struct tree_key tkey(const void *r) {
  const struct tentry *e = tree_ptr_strip(r);
  return (struct tree_key){e->name, strlen(e->name)};
}

static const struct tree_ops OPS = {.key = tkey};

static struct tentry *tnew(unsigned id) {
  struct tentry *e = calloc(1, sizeof *e);
  cr_assert_not_null(e);
  e->id = id;
  snprintf(e->name, sizeof e->name, "k%08u", id);
  return e;
}

static void *tref(struct tentry *e) { return tree_ptr_make(e, e->id % 3); }

static struct tree_key kkey(unsigned id, char buf[16]) {
  snprintf(buf, 16, "k%08u", id);
  return (struct tree_key){buf, strlen(buf)};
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
  struct tree t;
  unsigned char state[KEYS];
  struct tentry *ent[KEYS];
} M;

static void model_reset(void) {
  memset(&M, 0, sizeof M);
  tree_init(&M.t);
}

static void free_cb(void *r, void *ctx) {
  (void)ctx;
  free(tree_ptr_strip(r));
}

static void model_crosscheck(void) {
  size_t live = 0, dead = 0;
  for (unsigned id = 0; id < KEYS; id++) {
    char buf[16];
    void *r = tree_find(&M.t, &OPS, kkey(id, buf));
    if (M.state[id] == LIVE) {
      live++;
      cr_assert(!tree_ptr_null(r), "live key %u not found", id);
      cr_assert_eq(tree_ptr_strip(r), M.ent[id]);
      cr_assert_eq(tree_ptr_tag(r), id % 3);
      cr_assert(!tree_ptr_dead(r));
    } else {
      cr_assert(tree_ptr_null(r), "absent/dead key %u found", id);
      if (M.state[id] == DEAD) {
        dead++;
      }
    }
  }
  cr_assert_eq(M.t.dead, dead);
  cr_assert_eq(M.t.total, live + dead);
  cr_assert_eq(tree_count(&M.t), live);
  cr_assert(tree_check(&M.t, &OPS));
}

Test(tree, random_ops_match_reference_model) {
  model_reset();
  for (unsigned step = 0; step < 300000; step++) {
    unsigned id = (unsigned)(rng() % KEYS);
    char buf[16];
    switch (rng() % 8) {
    case 0:
    case 1:
    case 2: { /* insert */
      struct tentry *e = tnew(id);
      void *out = NULL;
      enum tree_status st = tree_insert(&M.t, &OPS, tref(e), &out);
      if (M.state[id] == ABSENT) {
        cr_assert_eq(st, TREE_INSERTED);
        M.ent[id] = e;
      } else if (M.state[id] == LIVE) {
        cr_assert_eq(st, TREE_EXISTS);
        cr_assert_eq(tree_ptr_strip(out), M.ent[id]);
        free(e);
      } else {
        cr_assert_eq(st, TREE_REPLACED_DEAD);
        cr_assert_eq(tree_ptr_strip(out), M.ent[id]);
        free(M.ent[id]);
        M.ent[id] = e;
      }
      M.state[id] = LIVE;
      break;
    }
    case 3:
    case 4: { /* remove */
      bool ok = tree_remove(&M.t, &OPS, kkey(id, buf));
      cr_assert_eq(ok, M.state[id] == LIVE);
      if (ok) {
        M.state[id] = DEAD;
      }
      break;
    }
    case 6: { /* find */
      void *r = tree_find(&M.t, &OPS, kkey(id, buf));
      cr_assert_eq(!tree_ptr_null(r), M.state[id] == LIVE);
      break;
    }
    default:
      break;
    }
    if (step % 128 == 0) {
      cr_assert(tree_check(&M.t, &OPS), "invariants broken at step %u", step);
    }
    if (step % 5000 == 0) {
      model_crosscheck();
    }
  }
  model_crosscheck();
  tree_drain(&M.t, free_cb, NULL);
  cr_assert_eq(M.t.total, 0);
}

Test(tree, sequential_inserts_stay_balanced) {
  struct tree t;
  tree_init(&t);
  enum { N = 50000 };
  for (unsigned i = 0; i < N; i++) {
    void *out;
    cr_assert_eq(tree_insert(&t, &OPS, tref(tnew(i)), &out), TREE_INSERTED);
    if (i % 1024 == 0) {
      cr_assert(tree_check(&t, &OPS));
    }
  }
  cr_assert(tree_check(&t, &OPS));
  cr_assert_eq(t.total, N);
  char buf[16];
  for (unsigned i = 0; i < N; i += 7) {
    cr_assert(!tree_ptr_null(tree_find(&t, &OPS, kkey(i, buf))));
  }
  tree_drain(&t, free_cb, NULL);
}

Test(tree, descending_inserts_stay_balanced) {
  struct tree t;
  tree_init(&t);
  for (unsigned i = 40000; i-- > 0;) {
    void *out;
    cr_assert_eq(tree_insert(&t, &OPS, tref(tnew(i)), &out), TREE_INSERTED);
  }
  cr_assert(tree_check(&t, &OPS));
  tree_drain(&t, free_cb, NULL);
}

Test(tree, tombstone_lifecycle) {
  model_reset();
  for (unsigned id = 0; id < 16; id++) {
    void *out;
    struct tentry *e = tnew(id);
    cr_assert_eq(tree_insert(&M.t, &OPS, tref(e), &out), TREE_INSERTED);
    M.ent[id] = e;
    M.state[id] = LIVE;
  }
  char buf[16];

  for (unsigned id = 0; id < 8; id++) {
    cr_assert(tree_remove(&M.t, &OPS, kkey(id, buf)));
    M.state[id] = DEAD;
    cr_assert(tree_ptr_null(tree_find(&M.t, &OPS, kkey(id, buf))));
  }
  cr_assert_not(tree_remove(&M.t, &OPS, kkey(0, buf)), "double remove");
  cr_assert_not(tree_remove(&M.t, &OPS, kkey(99, buf)), "remove of absent key");
  cr_assert_eq(M.t.total, 16);
  cr_assert_eq(M.t.dead, 8);
  cr_assert_eq(tree_count(&M.t), 8);
  model_crosscheck();

  /* Re-inserting reuses the tombstone's slot without growing the tree. */
  void *out;
  struct tentry *e = tnew(3);
  cr_assert_eq(tree_insert(&M.t, &OPS, tref(e), &out), TREE_REPLACED_DEAD);
  cr_assert_eq(tree_ptr_strip(out), M.ent[3]);
  free(M.ent[3]);
  M.ent[3] = e;
  M.state[3] = LIVE;
  cr_assert_eq(M.t.total, 16);
  cr_assert_eq(M.t.dead, 7);
  model_crosscheck();
  tree_drain(&M.t, free_cb, NULL);
}

/* Renders the shape as name(left,right); an empty child is "-". */
static void shape(void *r, char *out, size_t cap) {
  if (tree_ptr_null(r)) {
    strncat(out, "-", cap - strlen(out) - 1);
    return;
  }
  const struct tentry *e = tree_ptr_strip(r);
  struct tree_node *n = tree_ptr_node(r);
  void *l = n->left;
  void *rt = n->right;
  strncat(out, e->name, cap - strlen(out) - 1);
  if (tree_ptr_null(l) && tree_ptr_null(rt)) {
    return;
  }
  strncat(out, "(", cap - strlen(out) - 1);
  shape(l, out, cap);
  strncat(out, ",", cap - strlen(out) - 1);
  shape(rt, out, cap);
  strncat(out, ")", cap - strlen(out) - 1);
}

static void insert_named(struct tree *t, char name) {
  struct tentry *e = tnew(0);
  e->name[0] = name;
  e->name[1] = '\0';
  void *out;
  cr_assert_eq(tree_insert(t, &OPS, e, &out), TREE_INSERTED);
}

/*
 * Sorted inserts a..i. Nothing restructures until `i` lands at depth 8 in a
 * 9-node tree (bound 7). Walking up from `i`, the first ancestor holding more
 * than 3/4 of its parent's nodes is `e` (4 of 5), so only e..i is rebuilt.
 * Set TREE_SHOW=1 to print the shapes.
 */
Test(tree, sorted_inserts_rebuild_only_the_scapegoat_subtree) {
  struct tree t;
  tree_init(&t);
  char s[128];

  for (char c = 'a'; c <= 'h'; c++) {
    insert_named(&t, c);
  }
  s[0] = '\0';
  shape(t.root, s, sizeof s);
  cr_assert_str_eq(s, "a(-,b(-,c(-,d(-,e(-,f(-,g(-,h)))))))");
  if (getenv("TREE_SHOW")) {
    fprintf(stderr, "before i: %s\n", s);
  }

  insert_named(&t, 'i');
  s[0] = '\0';
  shape(t.root, s, sizeof s);
  if (getenv("TREE_SHOW")) {
    fprintf(stderr, "after  i: %s\n", s);
  }
  /* a..d untouched; e..i rebuilt into h(f(e,g),i) */
  cr_assert_str_eq(s, "a(-,b(-,c(-,d(-,h(f(e,g),i)))))");
  cr_assert(tree_check(&t, &OPS));
  tree_drain(&t, free_cb, NULL);
}

/* Deleting only tombstones a node: the shape does not change. */
Test(tree, delete_keeps_shape) {
  struct tree t;
  tree_init(&t);
  for (char c = 'a'; c <= 'h'; c++) {
    insert_named(&t, c);
  }
  char before[128] = "";
  shape(t.root, before, sizeof before);

  for (const char *k = "bdfgh"; *k; k++) {
    cr_assert(tree_remove(&t, &OPS, (struct tree_key){k, 1}));
  }
  char after[128] = "";
  shape(t.root, after, sizeof after);
  cr_assert_str_eq(after, before, "delete must not change the shape");
  cr_assert_eq(t.total, 8u);
  cr_assert_eq(t.dead, 5u);
  cr_assert(tree_check(&t, &OPS));
  tree_drain(&t, free_cb, NULL);
}
