#include "tree.h"
#include <assert.h>
#include <string.h>
#ifdef TREE_STATS
#include "tree_stats.h"
struct tree_statistics tree_stats;
#endif

#define RED ((uintptr_t)8)
_Static_assert(sizeof(struct tree_node) == 2 * sizeof(void *),
               "RB nodes must contain only two links");
_Static_assert(_Alignof(max_align_t) >= 16,
               "RB entries require an allocator with 16-byte alignment");

static bool red(const void *p) { return ((uintptr_t)p & RED) != 0; }
static void *colour(void *p, bool is_red) {
  return (void *)(((uintptr_t)p & ~RED) | (is_red ? RED : 0));
}
static void *public_entry(void *p) { return colour(p, false); }
static void paint(void **slot, bool is_red) {
#ifdef TREE_STATS
  tree_stats.recolours += red(*slot) != is_red;
#endif
  *slot = colour(*slot, is_red);
}

static int key_cmp(struct tree_key a, struct tree_key b) {
  size_t n = a.len < b.len ? a.len : b.len;
  int c = n ? memcmp(a.s, b.s, n) : 0;
  return c ? c : (a.len > b.len) - (a.len < b.len);
}

void tree_init(struct tree *t) {
  t->root = NULL;
  t->total = t->dead = 0;
}

static void **find_slot(struct tree *t, const struct tree_ops *ops,
                       struct tree_key key) {
  void **slot = &t->root;
  while (!tree_ptr_null(*slot)) {
    int c = key_cmp(key, ops->key(*slot));
    if (!c) {
      return slot;
    }
    struct tree_node *n = tree_ptr_node(*slot);
    slot = c < 0 ? &n->left : &n->right;
  }
  return NULL;
}

void *tree_find(const struct tree *t, const struct tree_ops *ops,
                struct tree_key key) {
  void *p = t->root;
  while (!tree_ptr_null(p)) {
    int c = key_cmp(key, ops->key(p));
    if (!c) {
      return tree_ptr_dead(p) ? NULL : public_entry(p);
    }
    struct tree_node *n = tree_ptr_node(p);
    p = c < 0 ? n->left : n->right;
  }
  return NULL;
}

/* The incoming link (including colour, tag and tombstone) follows its node. */
static void rotate(void **slot, bool left) {
#ifdef TREE_STATS
  tree_stats.rotations++;
#endif
  void *p = *slot;
  struct tree_node *n = tree_ptr_node(p);
  void *q = left ? n->right : n->left;
  struct tree_node *m = tree_ptr_node(q);
  if (left) {
    n->right = m->left;
    m->left = p;
  } else {
    n->left = m->right;
    m->right = p;
  }
  *slot = q;
}

enum tree_status tree_insert(struct tree *t, const struct tree_ops *ops,
                             void *entry, void **out) {
  /* Do not strip bit 3 before checking: an 8-aligned caller is invalid. */
  assert(((uintptr_t)entry & ~(uintptr_t)7) % 16 == 0);
  entry = public_entry(tree_ptr_clear_dead(entry));
  struct tree_key key = ops->key(entry);
  void **path[TREE_MAX_DEPTH];
  unsigned depth = 0;
  void **slot = &t->root;
  while (!tree_ptr_null(*slot)) {
    void *cur = *slot;
    int c = key_cmp(key, ops->key(cur));
    if (!c) {
      if (!tree_ptr_dead(cur)) {
        *out = public_entry(cur);
        return TREE_EXISTS;
      }
      struct tree_node *n = tree_ptr_node(entry);
      *n = *tree_ptr_node(cur);
      *slot = colour(entry, red(cur));
      t->dead--;
      *out = public_entry(tree_ptr_clear_dead(cur));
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
  *tree_ptr_node(entry) = (struct tree_node){NULL, NULL};
  *slot = colour(entry, true);
  t->total++;

  while (depth >= 2 && red(*path[depth - 1])) {
    void **gs = path[depth - 2];
    void **ps = path[depth - 1];
    struct tree_node *g = tree_ptr_node(*gs);
    bool parent_left = ps == &g->left;
    void **us = parent_left ? &g->right : &g->left;
    if (red(*us)) {
      paint(ps, false);
      paint(us, false);
      paint(gs, true);
      slot = gs;
      depth -= 2;
      continue;
    }
    struct tree_node *p = tree_ptr_node(*ps);
    if (slot == (parent_left ? &p->right : &p->left)) {
      rotate(ps, parent_left);
    }
    paint(ps, false);
    paint(gs, true);
    rotate(gs, !parent_left);
#ifdef TREE_STATS
    tree_stats.inserts_rotated++;
#endif
    break;
  }
  paint(&t->root, false);
  return TREE_INSERTED;
}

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

static void drain(void *p, void (*fn)(void *, void *), void *ctx) {
  if (tree_ptr_null(p)) {
    return;
  }
  struct tree_node *n = tree_ptr_node(p);
  void *left = n->left, *right = n->right;
  fn(public_entry(tree_ptr_clear_dead(p)), ctx);
  drain(left, fn, ctx);
  drain(right, fn, ctx);
}

void tree_drain(struct tree *t, void (*fn)(void *, void *), void *ctx) {
  void *root = t->root;
  tree_init(t);
  drain(root, fn, ctx);
}

struct check {
  const struct tree_ops *ops;
  uint64_t total, dead;
  bool ok;
};

static unsigned check_node(struct check *s, void *p, unsigned depth,
                           const struct tree_key *lo,
                           const struct tree_key *hi) {
  if (tree_ptr_null(p)) {
    if (p != NULL) {
      s->ok = false;
    }
    return 1;
  }
  if (!s->ok || depth > TREE_MAX_DEPTH) {
    s->ok = false;
    return 0;
  }
  struct tree_key k = s->ops->key(p);
  struct tree_node *n = tree_ptr_node(p);
  if ((lo && key_cmp(k, *lo) <= 0) || (hi && key_cmp(k, *hi) >= 0) ||
      (red(p) && (red(n->left) || red(n->right)))) {
    s->ok = false;
    return 0;
  }
  s->total++;
  s->dead += tree_ptr_dead(p);
  unsigned l = check_node(s, n->left, depth + 1, lo, &k);
  unsigned r = check_node(s, n->right, depth + 1, &k, hi);
  if (l != r) {
    s->ok = false;
  }
  return l + !red(p);
}

bool tree_check(const struct tree *t, const struct tree_ops *ops) {
  struct check s = {.ops = ops, .ok = !red(t->root)};
  check_node(&s, t->root, 0, NULL, NULL);
  return s.ok && s.total == t->total && s.dead == t->dead;
}
