#include "idx.h"
#include <string.h>

/* Scapegoat balance factor alpha = 3/4. */
#define ALPHA_NUM 3u
#define ALPHA_DEN 4u

#define COMPACT_MIN_TOTAL 8u

static int key_cmp(struct idx_key a, struct idx_key b) {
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

static void hook_begin(const struct idx_ops *ops, void *arg) {
  if (ops->restructure_begin) {
    ops->restructure_begin(arg);
  }
}

static void hook_end(const struct idx_ops *ops, void *arg) {
  if (ops->restructure_end) {
    ops->restructure_end(arg);
  }
}

void idx_init(struct idx *t) {
  atomic_store_explicit(&t->root, 0, memory_order_relaxed);
  t->total = 0;
  t->dead = 0;
}

idx_ref idx_find(const struct idx *t, const struct idx_ops *ops,
                 struct idx_key key) {
  idx_ref r = idx_link_load(&t->root);
  /* The bound only matters while a restructure is in flight. */
  for (unsigned i = 0; i < 2 * IDX_MAX_DEPTH; i++) {
    if (idx_ref_null(r)) {
      return IDX_NULL;
    }
    int c = key_cmp(key, ops->key(r));
    if (c == 0) {
      return idx_ref_dead(r) ? IDX_NULL : r;
    }
    r = idx_link_load(c < 0 ? &idx_ref_node(r)->left
                            : &idx_ref_node(r)->right);
  }
  return IDX_NULL;
}

/* Writer-side: link holding the node with `key` (live or dead), or NULL. */
static idx_link *find_slot(struct idx *t, const struct idx_ops *ops,
                           struct idx_key key) {
  idx_link *slot = &t->root;
  for (unsigned i = 0; i < 2 * IDX_MAX_DEPTH; i++) {
    idx_ref r = idx_link_peek(slot);
    if (idx_ref_null(r)) {
      return NULL;
    }
    int c = key_cmp(key, ops->key(r));
    if (c == 0) {
      return slot;
    }
    slot = c < 0 ? &idx_ref_node(r)->left : &idx_ref_node(r)->right;
  }
  return NULL;
}

/*
 * In-place restructuring. Every step is a rotation, so the shape is a valid
 * search tree after each store and never contains a cycle; the stores are
 * ordered so a concurrent reader can at worst miss a key (never loop), which
 * the caller's sequence check catches.
 */

/* Right-rotate everything onto the right spine. Returns the node count. */
static size_t tree_to_vine(idx_link *root) {
  idx_link *tail = root;
  idx_ref rest = idx_link_peek(tail);
  size_t n = 0;
  while (!idx_ref_null(rest)) {
    struct idx_node *r = idx_ref_node(rest);
    idx_ref left = idx_link_peek(&r->left);
    if (idx_ref_null(left)) {
      n++;
      tail = &r->right;
      rest = idx_link_peek(tail);
    } else {
      struct idx_node *l = idx_ref_node(left);
      idx_link_store(&r->left, idx_link_peek(&l->right));
      idx_link_store(&l->right, rest);
      idx_link_store(tail, left);
      rest = left;
    }
  }
  return n;
}

/* Unlink tombstones from a vine. Returns how many were dropped. */
static size_t vine_purge(idx_link *root, void (*retire)(idx_ref, void *),
                         void *ctx) {
  idx_link *p = root;
  idx_ref cur = idx_link_peek(p);
  size_t dropped = 0;
  while (!idx_ref_null(cur)) {
    idx_ref next = idx_link_peek(&idx_ref_node(cur)->right);
    if (idx_ref_dead(cur)) {
      idx_link_store(p, next);
      dropped++;
      if (retire) {
        retire(idx_ref_alive(cur), ctx);
      }
    } else {
      p = &idx_ref_node(cur)->right;
    }
    cur = next;
  }
  return dropped;
}

static void compress(idx_link *slot, size_t count) {
  for (size_t i = 0; i < count; i++) {
    idx_ref child = idx_link_peek(slot);
    struct idx_node *c = idx_ref_node(child);
    idx_ref grand = idx_link_peek(&c->right);
    struct idx_node *g = idx_ref_node(grand);
    idx_link_store(&c->right, idx_link_peek(&g->left));
    idx_link_store(&g->left, child);
    idx_link_store(slot, grand);
    slot = &g->right;
  }
}

/* Day-Stout-Warren: turn a vine of n nodes into a perfectly balanced tree. */
static void vine_to_tree(idx_link *root, size_t n) {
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

static void rebuild_at(const struct idx_ops *ops, void *arg, idx_link *link) {
  hook_begin(ops, arg);
  size_t n = tree_to_vine(link);
  vine_to_tree(link, n);
  hook_end(ops, arg);
}

static size_t subtree_size(idx_ref r) {
  if (idx_ref_null(r)) {
    return 0;
  }
  struct idx_node *n = idx_ref_node(r);
  return 1 + subtree_size(idx_link_peek(&n->left)) +
         subtree_size(idx_link_peek(&n->right));
}

/* Walk back up the insertion path to the first ancestor that is not
 * alpha-weight-balanced w.r.t. the child we came from, and rebuild it. */
static void rebuild_scapegoat(struct idx *t, const struct idx_ops *ops,
                              void *arg, idx_link *path[], unsigned depth,
                              idx_link *leaf_slot) {
  size_t child_size = 1;
  idx_link *child_slot = leaf_slot;
  for (unsigned i = depth; i-- > 0;) {
    struct idx_node *p = idx_ref_node(idx_link_peek(path[i]));
    idx_ref sibling = idx_link_peek(child_slot == &p->left ? &p->right
                                                           : &p->left);
    size_t parent_size = 1 + child_size + subtree_size(sibling);
    if (child_size * ALPHA_DEN > parent_size * ALPHA_NUM) {
      rebuild_at(ops, arg, path[i]);
      return;
    }
    child_size = parent_size;
    child_slot = path[i];
  }
  /* Unreachable by the scapegoat theorem; stay correct regardless. */
  rebuild_at(ops, arg, &t->root);
}

enum idx_status idx_insert(struct idx *t, const struct idx_ops *ops, void *arg,
                           idx_ref entry, idx_ref *out) {
  entry = idx_ref_alive(entry);
  struct idx_key key = ops->key(entry);
  idx_link *path[IDX_MAX_DEPTH];
  unsigned depth = 0;
  idx_link *slot = &t->root;

  for (;;) {
    idx_ref cur = idx_link_peek(slot);
    if (idx_ref_null(cur)) {
      break;
    }
    int c = key_cmp(key, ops->key(cur));
    if (c == 0) {
      if (!idx_ref_dead(cur)) {
        *out = cur;
        return IDX_EXISTS;
      }
      /* Reuse the tombstone's position; tree shape is unchanged. */
      struct idx_node *n = idx_ref_node(entry);
      struct idx_node *o = idx_ref_node(cur);
      idx_link_store(&n->left, idx_link_peek(&o->left));
      idx_link_store(&n->right, idx_link_peek(&o->right));
      idx_link_store(slot, entry);
      t->dead--;
      *out = idx_ref_alive(cur);
      return IDX_REPLACED_DEAD;
    }
    if (depth == IDX_MAX_DEPTH) {
      return IDX_FULL;
    }
    path[depth++] = slot;
    slot = c < 0 ? &idx_ref_node(cur)->left : &idx_ref_node(cur)->right;
  }

  if (t->total == UINT32_MAX) {
    return IDX_FULL;
  }
  idx_node_init(idx_ref_node(entry));
  idx_link_store(slot, entry);
  t->total++;

  if (depth > height_bound(t->total)) {
    rebuild_scapegoat(t, ops, arg, path, depth, slot);
  }
  return IDX_INSERTED;
}

bool idx_replace(struct idx *t, const struct idx_ops *ops, idx_ref entry,
                 idx_ref *old) {
  entry = idx_ref_alive(entry);
  idx_link *slot = find_slot(t, ops, ops->key(entry));
  if (!slot) {
    return false;
  }
  idx_ref cur = idx_link_peek(slot);
  if (idx_ref_dead(cur)) {
    return false;
  }
  struct idx_node *n = idx_ref_node(entry);
  struct idx_node *o = idx_ref_node(cur);
  idx_link_store(&n->left, idx_link_peek(&o->left));
  idx_link_store(&n->right, idx_link_peek(&o->right));
  idx_link_store(slot, entry);
  *old = cur;
  return true;
}

bool idx_remove(struct idx *t, const struct idx_ops *ops, struct idx_key key) {
  idx_link *slot = find_slot(t, ops, key);
  if (!slot) {
    return false;
  }
  idx_ref cur = idx_link_peek(slot);
  if (idx_ref_dead(cur)) {
    return false;
  }
  idx_link_store(slot, idx_ref_as_dead(cur));
  t->dead++;
  return true;
}

bool idx_needs_compact(const struct idx *t) {
  if (t->dead == 0) {
    return false;
  }
  if (t->dead == t->total) {
    return true;
  }
  return t->total >= COMPACT_MIN_TOTAL && (uint64_t)t->dead * 2 > t->total;
}

size_t idx_compact(struct idx *t, const struct idx_ops *ops, void *arg,
                   void (*retire)(idx_ref r, void *ctx), void *ctx) {
  if (t->dead == 0) {
    return 0;
  }
  hook_begin(ops, arg);
  size_t n = tree_to_vine(&t->root);
  size_t dropped = vine_purge(&t->root, retire, ctx);
  vine_to_tree(&t->root, n - dropped);
  hook_end(ops, arg);
  t->total -= (uint32_t)dropped;
  t->dead = 0;
  return dropped;
}

static void drain_rec(idx_ref r, void (*fn)(idx_ref, void *), void *ctx) {
  if (idx_ref_null(r)) {
    return;
  }
  struct idx_node *n = idx_ref_node(r);
  idx_ref left = idx_link_peek(&n->left);
  idx_ref right = idx_link_peek(&n->right);
  fn(idx_ref_alive(r), ctx);
  drain_rec(left, fn, ctx);
  drain_rec(right, fn, ctx);
}

void idx_drain(struct idx *t, void (*fn)(idx_ref r, void *ctx), void *ctx) {
  idx_ref root = idx_link_peek(&t->root);
  idx_link_store(&t->root, IDX_NULL);
  t->total = 0;
  t->dead = 0;
  drain_rec(root, fn, ctx);
}

static bool foreach_rec(idx_ref r, bool (*fn)(idx_ref, void *), void *ctx) {
  if (idx_ref_null(r)) {
    return true;
  }
  struct idx_node *n = idx_ref_node(r);
  if (!foreach_rec(idx_link_load(&n->left), fn, ctx)) {
    return false;
  }
  if (!idx_ref_dead(r) && !fn(r, ctx)) {
    return false;
  }
  return foreach_rec(idx_link_load(&n->right), fn, ctx);
}

bool idx_foreach(const struct idx *t, bool (*fn)(idx_ref r, void *ctx),
                 void *ctx) {
  return foreach_rec(idx_link_load(&t->root), fn, ctx);
}

struct check_state {
  const struct idx_ops *ops;
  size_t total;
  size_t dead;
  unsigned max_depth;
  bool ok;
};

static void check_rec(struct check_state *cs, idx_ref r, unsigned depth,
                      const struct idx_key *lo, const struct idx_key *hi) {
  if (!cs->ok || idx_ref_null(r)) {
    return;
  }
  if (depth > IDX_MAX_DEPTH) {
    cs->ok = false;
    return;
  }
  struct idx_key k = cs->ops->key(r);
  if ((lo && key_cmp(k, *lo) <= 0) || (hi && key_cmp(k, *hi) >= 0)) {
    cs->ok = false;
    return;
  }
  cs->total++;
  if (idx_ref_dead(r)) {
    cs->dead++;
  }
  if (depth > cs->max_depth) {
    cs->max_depth = depth;
  }
  struct idx_node *n = idx_ref_node(r);
  check_rec(cs, idx_link_peek(&n->left), depth + 1, lo, &k);
  check_rec(cs, idx_link_peek(&n->right), depth + 1, &k, hi);
}

bool idx_check(const struct idx *t, const struct idx_ops *ops) {
  struct check_state cs = {.ops = ops, .ok = true};
  check_rec(&cs, idx_link_peek(&t->root), 0, NULL, NULL);
  if (!cs.ok || cs.total != t->total || cs.dead != t->dead) {
    return false;
  }
  return cs.total == 0 || cs.max_depth <= height_bound(t->total);
}
