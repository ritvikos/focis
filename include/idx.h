#pragma once

/*
 * idx: a generic ordered name -> entry index (scapegoat tree, lazy deletion).
 *
 * The index knows nothing about files or directories. It stores tagged
 * references (idx_ref) to caller-allocated entries that embed an idx_node as
 * their first member. It never allocates or frees entries.
 *
 * Ref layout (low bits of the entry pointer, entries must be 8-byte aligned):
 *   bits 0-1  caller tag (opaque to the index, preserved across restructuring)
 *   bit  2    IDX_DEAD  (tombstone; owned by the index)
 *
 * Threading: all mutating calls on one idx must be serialized by the caller.
 * idx_find() may run concurrently with mutators, provided every link access
 * is atomic (it is) and removed entries are not freed until readers are done
 * (epoch reclamation). Because a restructure moves nodes in place, a *miss*
 * observed concurrently with a restructure may be wrong; the caller brackets
 * restructures through the begin/end hooks in struct idx_ops and validates
 * misses (seqlock style). Hits are always correct.
 */

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define IDX_TAG_MASK ((uintptr_t)3)
#define IDX_DEAD ((uintptr_t)4)
#define IDX_BITS_MASK ((uintptr_t)7)

/* Deepest path the index can ever record: log_{4/3}(2^32) < 78. */
#define IDX_MAX_DEPTH 96

typedef struct {
  uintptr_t bits;
} idx_ref;

typedef _Atomic uintptr_t idx_link;

struct idx_node {
  idx_link left;
  idx_link right;
};

struct idx_key {
  const char *s;
  size_t len;
};

struct idx_ops {
  /* Key of an entry. The ref may carry the DEAD bit; use idx_ref_tag/ptr. */
  struct idx_key (*key)(idx_ref r);
  /* Optional: called around every in-place restructure (rebuild/compaction). */
  void (*restructure_begin)(void *arg);
  void (*restructure_end)(void *arg);
};

struct idx {
  idx_link root;
  uint32_t total; /* physical nodes, live + dead */
  uint32_t dead;  /* tombstoned nodes */
};

enum idx_status {
  IDX_INSERTED,      /* linked; entry is now owned by the index structure */
  IDX_EXISTS,        /* live duplicate in *out; entry untouched */
  IDX_REPLACED_DEAD, /* entry took a tombstone's place; old node in *out */
  IDX_FULL           /* cannot insert; entry untouched */
};

#define IDX_NULL ((idx_ref){0})

static inline bool idx_ref_null(idx_ref r) {
  return (r.bits & ~IDX_BITS_MASK) == 0;
}
static inline unsigned idx_ref_tag(idx_ref r) {
  return (unsigned)(r.bits & IDX_TAG_MASK);
}
static inline bool idx_ref_dead(idx_ref r) { return (r.bits & IDX_DEAD) != 0; }
static inline void *idx_ref_ptr(idx_ref r) {
  return (void *)(r.bits & ~IDX_BITS_MASK);
}
static inline struct idx_node *idx_ref_node(idx_ref r) {
  return (struct idx_node *)idx_ref_ptr(r);
}
static inline idx_ref idx_ref_make(void *entry, unsigned tag) {
  return (idx_ref){(uintptr_t)entry | ((uintptr_t)tag & IDX_TAG_MASK)};
}
static inline idx_ref idx_ref_alive(idx_ref r) {
  return (idx_ref){r.bits & ~IDX_DEAD};
}
static inline idx_ref idx_ref_as_dead(idx_ref r) {
  return (idx_ref){r.bits | IDX_DEAD};
}

static inline idx_ref idx_link_load(const idx_link *l) {
  return (idx_ref){atomic_load_explicit(l, memory_order_acquire)};
}
static inline idx_ref idx_link_peek(const idx_link *l) {
  return (idx_ref){atomic_load_explicit(l, memory_order_relaxed)};
}
static inline void idx_link_store(idx_link *l, idx_ref r) {
  atomic_store_explicit(l, r.bits, memory_order_release);
}

static inline void idx_node_init(struct idx_node *n) {
  atomic_store_explicit(&n->left, 0, memory_order_relaxed);
  atomic_store_explicit(&n->right, 0, memory_order_relaxed);
}

void idx_init(struct idx *t);

/* Live entries only (physical nodes minus tombstones). Writer-side. */
static inline size_t idx_count(const struct idx *t) {
  return (size_t)t->total - t->dead;
}

/* Lookup. Returns IDX_NULL if absent or tombstoned. Reader-safe. */
idx_ref idx_find(const struct idx *t, const struct idx_ops *ops,
                 struct idx_key key);

/* `entry` must be fresh (not linked anywhere). `arg` goes to the hooks. */
enum idx_status idx_insert(struct idx *t, const struct idx_ops *ops, void *arg,
                           idx_ref entry, idx_ref *out);

/* Swap a live entry with the same key for `entry`; old one in *old.
 * Returns false (entry untouched) if no live entry has that key. */
bool idx_replace(struct idx *t, const struct idx_ops *ops, idx_ref entry,
                 idx_ref *old);

/* Lazy delete: tombstone the live entry with `key`. Nothing is freed. */
bool idx_remove(struct idx *t, const struct idx_ops *ops, struct idx_key key);

/* Should the caller compact now? (dead*2 > total, or all dead) */
bool idx_needs_compact(const struct idx *t);

/* Purge tombstones and rebuild perfectly balanced. `retire` is called once
 * for every dropped node (DEAD bit cleared, caller tag intact). Returns the
 * number of dropped nodes. */
size_t idx_compact(struct idx *t, const struct idx_ops *ops, void *arg,
                   void (*retire)(idx_ref r, void *ctx), void *ctx);

/* Detach every node (live and dead) and call `fn` on each; the index is left
 * empty. `fn` may free the node: its children are read first. */
void idx_drain(struct idx *t, void (*fn)(idx_ref r, void *ctx), void *ctx);

/* In-order walk over live entries; stops when `fn` returns false. */
bool idx_foreach(const struct idx *t, bool (*fn)(idx_ref r, void *ctx),
                 void *ctx);

/* Debug/test: verify ordering, counters, and the balance bound. */
bool idx_check(const struct idx *t, const struct idx_ops *ops);
