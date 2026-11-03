#include "tree.h"
#include <string.h>
#ifdef TREE_STATS
#include "tree_stats.h"
#include <time.h>
struct tree_statistics tree_stats;
#endif

/* Scapegoat balance factor alpha = 3/4. */
#define ALPHA_NUM 3u
#define ALPHA_DEN 4u

static int key_cmp(struct tree_key a, struct tree_key b) {
  size_t n = a.len < b.len ? a.len : b.len;
  int c = n ? memcmp(a.s, b.s, n) : 0;
  if (c != 0) {
    return c;
  }
  return (a.len > b.len) - (a.len < b.len);
}

/*
 * floor(log_{4/3}(n)), computed in 32.32 fixed point. Rounding errs on the
 * high side, which only loosens the bound (a scapegoat is still guaranteed).
 */
static unsigned height_bound(uint32_t n) {
  uint64_t v = (uint64_t)n << 32;
  unsigned h = 0;
  for (;;) {
    v -= v >> 2;
    if (v < ((uint64_t)1 << 32)) {
      return h;
    }
    h++;
  }
}

void tree_init(struct tree *t) {
  t->root = NULL;
  t->total = 0;
  t->dead = 0;
}

/* The link holding the node with `key` (live or dead), or NULL. */
static void **find_slot(struct tree *t, const struct tree_ops *ops,
                        struct tree_key key) {
  void **slot = &t->root;
  while (!tree_ptr_null(*slot)) {
    int c = key_cmp(key, ops->key(*slot));
    if (c == 0) {
      return slot;
    }
    struct tree_node *n = tree_ptr_node(*slot);
    slot = c < 0 ? &n->left : &n->right;
  }
  return NULL;
}

void *tree_find(const struct tree *t, const struct tree_ops *ops,
                struct tree_key key) {
  void *r = t->root;
  while (!tree_ptr_null(r)) {
    int c = key_cmp(key, ops->key(r));
    if (c == 0) {
      return tree_ptr_dead(r) ? NULL : r;
    }
    struct tree_node *n = tree_ptr_node(r);
    r = c < 0 ? n->left : n->right;
  }
  return NULL;
}

/*
 * Rebuilding a subtree in place (Day-Stout-Warren): flatten it into a sorted
 * right-leaning chain (a "vine") with right rotations, then fold the vine
 * back into a perfectly balanced tree with left rotations. No allocation.
 * Every link word is moved whole, so caller tags and DEAD bits travel along.
 */

/* Right-rotate everything onto the right spine. Returns the node count. */
static size_t tree_to_vine(void **root) {
  void **tail = root;
  void *rest = *tail;
  size_t n = 0;
  while (!tree_ptr_null(rest)) {
    struct tree_node *r = tree_ptr_node(rest);
    if (tree_ptr_null(r->left)) {
      n++;
      tail = &r->right;
      rest = *tail;
    } else {
      void *left = r->left;
      struct tree_node *l = tree_ptr_node(left);
      r->left = l->right;
      l->right = rest;
      *tail = left;
      rest = left;
    }
  }
  return n;
}

/* Left-rotate every second node along the vine, `count` times. */
static void compress(void **slot, size_t count) {
  for (size_t i = 0; i < count; i++) {
    void *child = *slot;
    struct tree_node *c = tree_ptr_node(child);
    void *grand = c->right;
    struct tree_node *g = tree_ptr_node(grand);
    c->right = g->left;
    g->left = child;
    *slot = grand;
    slot = &g->right;
  }
}

static void vine_to_tree(void **root, size_t n) {
  if (n == 0) {
    return;
  }
  size_t pow2 = 1;
  while (pow2 * 2 <= n + 1) {
    pow2 *= 2;
  }
  size_t leaves = n + 1 - pow2;
  compress(root, leaves);
  size_t size = n - leaves;
  while (size > 1) {
    size /= 2;
    compress(root, size);
  }
}

static void rebuild_at(void **link) {
#ifdef TREE_STATS
  struct timespec begin, end;
  clock_gettime(CLOCK_MONOTONIC, &begin);
#endif
  size_t n = tree_to_vine(link);
  vine_to_tree(link, n);
#ifdef TREE_STATS
  clock_gettime(CLOCK_MONOTONIC, &end);
  tree_stats.rebuilds++;
  tree_stats.nodes_rebuilt += n;
  tree_stats.rebuild_ns += (uint64_t)(end.tv_sec - begin.tv_sec) * 1000000000 +
                          (uint64_t)end.tv_nsec - (uint64_t)begin.tv_nsec;
  unsigned bucket = 0;
  for (size_t size = n; size > 1; size >>= 1) {
    bucket++;
  }
  tree_stats.rebuild_sizes[bucket]++;
#endif
}

static size_t subtree_size(void *r) {
  if (tree_ptr_null(r)) {
    return 0;
  }
  struct tree_node *n = tree_ptr_node(r);
  return 1 + subtree_size(n->left) + subtree_size(n->right);
}

/* Walk back up the insertion path to the first ancestor that is not
 * alpha-weight-balanced w.r.t. the child we came from, and rebuild it. */
static void rebuild_scapegoat(struct tree *t, void **path[], unsigned depth,
                              void **leaf_slot) {
  size_t child_size = 1;
  void **child_slot = leaf_slot;
  for (unsigned i = depth; i-- > 0;) {
    struct tree_node *p = tree_ptr_node(*path[i]);
    void *sibling = child_slot == &p->left ? p->right : p->left;
    size_t parent_size = 1 + child_size + subtree_size(sibling);
    if (child_size * ALPHA_DEN > parent_size * ALPHA_NUM) {
      rebuild_at(path[i]);
      return;
    }
    child_size = parent_size;
    child_slot = path[i];
  }
  /* Unreachable by the scapegoat theorem; stay correct regardless. */
  rebuild_at(&t->root);
}

enum tree_status tree_insert(struct tree *t, const struct tree_ops *ops,
                             void *entry, void **out) {
  entry = tree_ptr_clear_dead(entry);
  struct tree_key key = ops->key(entry);
  void **path[TREE_MAX_DEPTH];
  unsigned depth = 0;
  void **slot = &t->root;

  while (!tree_ptr_null(*slot)) {
    void *cur = *slot;
    int c = key_cmp(key, ops->key(cur));
    if (c == 0) {
      if (!tree_ptr_dead(cur)) {
        *out = cur;
        return TREE_EXISTS;
      }
      /* Take over the tombstone's position; the tree shape is unchanged. */
      struct tree_node *n = tree_ptr_node(entry);
      struct tree_node *o = tree_ptr_node(cur);
      n->left = o->left;
      n->right = o->right;
      *slot = entry;
      t->dead--;
      *out = tree_ptr_clear_dead(cur);
      return TREE_REPLACED_DEAD;
    }
    if (depth == TREE_MAX_DEPTH) {
      return TREE_FULL;
    }
    path[depth++] = slot;
#ifdef TREE_STATS
    if (depth > tree_stats.max_path) {
      tree_stats.max_path = depth;
    }
#endif
    struct tree_node *n = tree_ptr_node(cur);
    slot = c < 0 ? &n->left : &n->right;
  }

  if (t->total == UINT32_MAX) {
    return TREE_FULL;
  }
  struct tree_node *n = tree_ptr_node(entry);
  n->left = NULL;
  n->right = NULL;
  *slot = entry;
  t->total++;

  if (depth > height_bound(t->total)) {
    rebuild_scapegoat(t, path, depth, slot);
  }
  return TREE_INSERTED;
}

/* Delete is logical: the node stays in place, so it still routes searches. */
bool tree_remove(struct tree *t, const struct tree_ops *ops,
                 struct tree_key key) {
  void **slot = find_slot(t, ops, key);
  if (!slot || tree_ptr_dead(*slot)) {
    return false;
  }
  *slot = tree_ptr_set_dead(*slot);
  t->dead++;
  return true;
}

static void drain_rec(void *r, void (*fn)(void *, void *), void *ctx) {
  if (tree_ptr_null(r)) {
    return;
  }
  /* Read the children first: `fn` may free the entry. */
  struct tree_node *n = tree_ptr_node(r);
  void *left = n->left;
  void *right = n->right;
  fn(tree_ptr_clear_dead(r), ctx);
  drain_rec(left, fn, ctx);
  drain_rec(right, fn, ctx);
}

void tree_drain(struct tree *t, void (*fn)(void *entry, void *ctx), void *ctx) {
  void *root = t->root;
  tree_init(t);
  drain_rec(root, fn, ctx);
}

struct check_state {
  const struct tree_ops *ops;
  size_t total;
  size_t dead;
  unsigned max_depth;
  bool ok;
};

static void check_rec(struct check_state *cs, void *r, unsigned depth,
                      const struct tree_key *lo, const struct tree_key *hi) {
  if (!cs->ok || tree_ptr_null(r)) {
    return;
  }
  if (depth > TREE_MAX_DEPTH) {
    cs->ok = false;
    return;
  }
  struct tree_key k = cs->ops->key(r);
  if ((lo && key_cmp(k, *lo) <= 0) || (hi && key_cmp(k, *hi) >= 0)) {
    cs->ok = false;
    return;
  }
  cs->total++;
  if (tree_ptr_dead(r)) {
    cs->dead++;
  }
  if (depth > cs->max_depth) {
    cs->max_depth = depth;
  }
  struct tree_node *n = tree_ptr_node(r);
  check_rec(cs, n->left, depth + 1, lo, &k);
  check_rec(cs, n->right, depth + 1, &k, hi);
}

bool tree_check(const struct tree *t, const struct tree_ops *ops) {
  struct check_state cs = {.ops = ops, .ok = true};
  check_rec(&cs, t->root, 0, NULL, NULL);
  if (!cs.ok || cs.total != t->total || cs.dead != t->dead) {
    return false;
  }
  return cs.total == 0 || cs.max_depth <= height_bound(t->total);
}
