#pragma once

/*
 * tree: a generic ordered name -> entry tree (build-selected balance, lazy deletion).
 *
 * The tree knows nothing about what it stores. Entries are opaque `void *`
 * allocated by the caller, who embeds a struct tree_node as the *first*
 * member so the tree can keep its links inside the entry. The tree never
 * allocates or frees entries; a key() callback in struct tree_ops tells it
 * how to read an entry's name.
 *
 * Entry pointers must be 8-byte aligned, because the tree uses their low
 * bits:
 *   bits 0-1  caller tag: OR one in with tree_ptr_make(); it is preserved
 *             across every restructure and handed back as given
 *   bit  2    TREE_DEAD: tombstone, owned by the tree. The API hands out
 *             pointers with it cleared; only key() may see it, so strip
 *             with tree_ptr_strip() and read the tag with tree_ptr_tag().
 *   RB build: entries must instead be 16-byte aligned; bit 3 is an internal
 *             colour bit. It is stripped from entries returned by the API.
 *             All consumers must use the same TREE_RB build setting.
 *
 * Not thread-safe: callers must serialize all access to one tree.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define TREE_TAG_MASK ((uintptr_t)3)
#define TREE_DEAD ((uintptr_t)4)
#ifdef TREE_RB
#define TREE_BITS_MASK ((uintptr_t)15)
#else
#define TREE_BITS_MASK ((uintptr_t)7)
#endif

/* Deepest path the tree can ever record: log_{4/3}(2^32) < 78. */
#define TREE_MAX_DEPTH 96

/* Embed as the first member of every entry. Links are tagged entry pointers. */
struct tree_node {
  void *left;
  void *right;
};

struct tree_key {
  const char *s;
  size_t len;
};

struct tree_ops {
  /* Key of an entry. `entry` may carry tag, DEAD and internal colour bits;
   * use tree_ptr_strip() before accessing the caller's entry. */
  struct tree_key (*key)(const void *entry);
};

struct tree {
  void *root;
  uint32_t total; /* physical nodes, live + dead */
  uint32_t dead;  /* tombstoned nodes */
};

enum tree_status {
  TREE_INSERTED,      /* linked into the tree */
  TREE_EXISTS,        /* live duplicate in *out; entry untouched */
  TREE_REPLACED_DEAD, /* entry took a tombstone's place; old node in *out */
  TREE_FULL           /* cannot insert; entry untouched */
};

/* ---- tagged-pointer helpers ------------------------------------------- */

static inline void *tree_ptr_make(void *entry, unsigned tag) {
  return (void *)((uintptr_t)entry | ((uintptr_t)tag & TREE_TAG_MASK));
}
/* The entry itself, with every flag bit stripped. */
static inline void *tree_ptr_strip(const void *p) {
  return (void *)((uintptr_t)p & ~TREE_BITS_MASK);
}
static inline unsigned tree_ptr_tag(const void *p) {
  return (unsigned)((uintptr_t)p & TREE_TAG_MASK);
}
static inline bool tree_ptr_null(const void *p) {
  return ((uintptr_t)p & ~TREE_BITS_MASK) == 0;
}
static inline bool tree_ptr_dead(const void *p) {
  return ((uintptr_t)p & TREE_DEAD) != 0;
}
static inline void *tree_ptr_clear_dead(const void *p) {
  return (void *)((uintptr_t)p & ~TREE_DEAD);
}
static inline void *tree_ptr_set_dead(const void *p) {
  return (void *)((uintptr_t)p | TREE_DEAD);
}
static inline struct tree_node *tree_ptr_node(const void *p) {
  return (struct tree_node *)tree_ptr_strip(p);
}

/* ---- API --------------------------------------------------------------- */

void tree_init(struct tree *t);

/* Live entries only (physical nodes minus tombstones). */
static inline size_t tree_count(const struct tree *t) {
  return (size_t)t->total - t->dead;
}

/* Returns the live entry with `key`, or NULL if absent or tombstoned. */
void *tree_find(const struct tree *t, const struct tree_ops *ops,
                struct tree_key key);

/* `entry` must be fresh (not linked anywhere). */
enum tree_status tree_insert(struct tree *t, const struct tree_ops *ops,
                             void *entry, void **out);

/* Delete: tombstone the live entry with `key`. Nothing is unlinked or freed;
 * inserting the same key later takes over the tombstone's position. */
bool tree_remove(struct tree *t, const struct tree_ops *ops,
                 struct tree_key key);

/* Empty the tree (live and dead) and call `fn` on each entry. `fn` may free
 * the entry. */
void tree_drain(struct tree *t, void (*fn)(void *entry, void *ctx), void *ctx);

/* Debug/test: verify ordering, counters, and the balance bound. */
bool tree_check(const struct tree *t, const struct tree_ops *ops);
