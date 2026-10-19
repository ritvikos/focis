#define _POSIX_C_SOURCE 200809L

#include "tree.h"
#include "epoch.h"
#include "idx.h"
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

enum { TAG_DIR = 0, TAG_FILE = 1 };

#define NSTRIPES 64
#define SEQ_RETRIES 3
#define CACHELINE 64

/* Entries are immutable once published, except a directory's child index. */
struct file_entry {
  struct idx_node node;
  size_t size;
  unsigned char hash[SHA256_LEN];
  uint8_t name_len;
  char name[];
};

struct dir_entry {
  struct idx_node node;
  struct idx children;
  uint8_t name_len;
  bool dead; /* guarded by the directory's stripe lock */
  char name[];
};

/* A stripe guards the child index of every directory hashing to it. `seq`
 * is odd while one of those indexes is being restructured in place. */
struct stripe {
  pthread_mutex_t mu;
  _Atomic uint32_t seq;
} __attribute__((aligned(CACHELINE)));

struct tree {
  struct dir_entry *root;
  pthread_mutex_t rename_mu; /* serializes renames: no ancestry races */
  struct stripe stripes[NSTRIPES];
} __attribute__((aligned(CACHELINE)));

/* ---- index glue ------------------------------------------------------- */

static struct idx_key entry_key(idx_ref r) {
  if (idx_ref_tag(r) == TAG_FILE) {
    const struct file_entry *f = idx_ref_ptr(r);
    return (struct idx_key){f->name, f->name_len};
  }
  const struct dir_entry *d = idx_ref_ptr(r);
  return (struct idx_key){d->name, d->name_len};
}

static void restructure_begin(void *arg) {
  struct stripe *s = arg;
  uint32_t v = atomic_load_explicit(&s->seq, memory_order_relaxed);
  atomic_store_explicit(&s->seq, v + 1, memory_order_relaxed);
  atomic_thread_fence(memory_order_release);
}

static void restructure_end(void *arg) {
  struct stripe *s = arg;
  uint32_t v = atomic_load_explicit(&s->seq, memory_order_relaxed);
  atomic_store_explicit(&s->seq, v + 1, memory_order_release);
}

static const struct idx_ops OPS = {entry_key, restructure_begin,
                                   restructure_end};

static struct stripe *stripe_of(struct tree *t, const struct dir_entry *d) {
  uint64_t h = (uint64_t)(uintptr_t)d * 0x9E3779B97F4A7C15ull;
  return &t->stripes[h >> 58];
}

/* ---- entries ---------------------------------------------------------- */

static struct file_entry *file_new(struct idx_key name, size_t size,
                                   const unsigned char *hash) {
  struct file_entry *f = calloc(1, offsetof(struct file_entry, name) + name.len + 1);
  if (!f) {
    return NULL;
  }
  f->size = size;
  memcpy(f->hash, hash, SHA256_LEN);
  f->name_len = (uint8_t)name.len;
  memcpy(f->name, name.s, name.len);
  return f;
}

static struct dir_entry *dir_new(struct idx_key name) {
  struct dir_entry *d = calloc(1, offsetof(struct dir_entry, name) + name.len + 1);
  if (!d) {
    return NULL;
  }
  idx_init(&d->children);
  d->name_len = (uint8_t)name.len;
  memcpy(d->name, name.s, name.len);
  return d;
}

static void free_entry(idx_ref r);

static void free_entry_cb(idx_ref r, void *ctx) {
  (void)ctx;
  free_entry(r);
}

/* Frees the entry and, for a directory, everything still below it. */
static void free_entry(idx_ref r) {
  void *p = idx_ref_ptr(r);
  if (idx_ref_tag(r) == TAG_DIR) {
    idx_drain(&((struct dir_entry *)p)->children, free_entry_cb, NULL);
  }
  free(p);
}

static void free_entry_word(void *w) { free_entry((idx_ref){(uintptr_t)w}); }

static void retire_ref(idx_ref r) {
  epoch_retire((void *)idx_ref_alive(r).bits, free_entry_word);
}

static void retire_cb(idx_ref r, void *ctx) {
  (void)ctx;
  retire_ref(r);
}

/* A detached child index, retired as a single unit. */
static void free_detached(void *p) {
  struct idx *i = p;
  idx_drain(i, free_entry_cb, NULL);
  free(i);
}

static void idx_copy(struct idx *dst, struct idx *src) {
  idx_link_store(&dst->root, idx_link_peek(&src->root));
  dst->total = src->total;
  dst->dead = src->dead;
}

static void idx_clear(struct idx *i) {
  idx_link_store(&i->root, IDX_NULL);
  i->total = 0;
  i->dead = 0;
}

static void fill_info(idx_ref r, struct tree_info *out) {
  memset(out, 0, sizeof *out);
  if (idx_ref_tag(r) == TAG_FILE) {
    const struct file_entry *f = idx_ref_ptr(r);
    out->size = f->size;
    memcpy(out->hash, f->hash, SHA256_LEN);
  } else {
    out->is_dir = true;
  }
}

/* ---- paths ------------------------------------------------------------ */

static bool path_next(const char **pp, struct idx_key *k) {
  const char *p = *pp;
  while (*p == '/') {
    p++;
  }
  if (*p == '\0') {
    *pp = p;
    return false;
  }
  const char *e = p;
  while (*e != '\0' && *e != '/') {
    e++;
  }
  k->s = p;
  k->len = (size_t)(e - p);
  *pp = e;
  return true;
}

static bool path_is_last(const char *p) {
  while (*p == '/') {
    p++;
  }
  return *p == '\0';
}

static bool path_valid(const char *path) {
  if (!path) {
    return false;
  }
  struct idx_key k;
  while (path_next(&path, &k)) {
    if (k.len > TREE_NAME_MAX) {
      return false;
    }
    if ((k.len == 1 && k.s[0] == '.') ||
        (k.len == 2 && k.s[0] == '.' && k.s[1] == '.')) {
      return false;
    }
  }
  return true;
}

enum relation { REL_NONE, REL_SAME, REL_INSIDE };

/* Is `to` the same as, or below, `from`? */
static enum relation path_relation(const char *from, const char *to) {
  struct idx_key a, b;
  for (;;) {
    bool ha = path_next(&from, &a);
    bool hb = path_next(&to, &b);
    if (!ha) {
      return hb ? REL_INSIDE : REL_SAME;
    }
    if (!hb || a.len != b.len || memcmp(a.s, b.s, a.len) != 0) {
      return REL_NONE;
    }
  }
}

/* ---- lookups (lock-free, caller must be epoch-pinned) ------------------ */

static idx_ref lookup_child(struct tree *t, struct dir_entry *d,
                            struct idx_key k) {
  struct stripe *s = stripe_of(t, d);
  for (int i = 0; i < SEQ_RETRIES; i++) {
    uint32_t s1 = atomic_load_explicit(&s->seq, memory_order_acquire);
    if (s1 & 1u) {
      sched_yield();
      continue;
    }
    idx_ref r = idx_find(&d->children, &OPS, k);
    if (!idx_ref_null(r)) {
      return r; /* a hit is always right */
    }
    atomic_thread_fence(memory_order_acquire);
    if (atomic_load_explicit(&s->seq, memory_order_relaxed) == s1) {
      return IDX_NULL; /* no restructure overlapped: the miss is real */
    }
  }
  pthread_mutex_lock(&s->mu);
  idx_ref r = idx_find(&d->children, &OPS, k);
  pthread_mutex_unlock(&s->mu);
  return r;
}

/* ---- mutation helpers (stripe lock held) ------------------------------- */

static enum tree_status dir_add_locked(struct tree *t, struct dir_entry *d,
                                       idx_ref e, idx_ref *existing) {
  idx_ref out = IDX_NULL;
  switch (idx_insert(&d->children, &OPS, stripe_of(t, d), e, &out)) {
  case IDX_INSERTED:
    return TREE_OK;
  case IDX_REPLACED_DEAD:
    retire_ref(out);
    return TREE_OK;
  case IDX_EXISTS:
    if (existing) {
      *existing = out;
    }
    return TREE_EXISTS;
  case IDX_FULL:
    break;
  }
  return TREE_NOMEM;
}

static void maybe_compact(struct tree *t, struct dir_entry *d) {
  if (idx_needs_compact(&d->children)) {
    idx_compact(&d->children, &OPS, stripe_of(t, d), retire_cb, NULL);
  }
}

static enum tree_status add_child(struct tree *t, struct dir_entry *parent,
                                  idx_ref e, idx_ref *existing) {
  struct stripe *s = stripe_of(t, parent);
  pthread_mutex_lock(&s->mu);
  enum tree_status st = parent->dead ? TREE_NOT_FOUND
                                     : dir_add_locked(t, parent, e, existing);
  pthread_mutex_unlock(&s->mu);
  return st;
}

/* Find `k` under `cur` as a directory, creating it when missing. */
static enum tree_status child_dir(struct tree *t, struct dir_entry *cur,
                                  struct idx_key k, bool create,
                                  struct dir_entry **out) {
  idx_ref r = lookup_child(t, cur, k);
  if (idx_ref_null(r)) {
    if (!create) {
      return TREE_NOT_FOUND;
    }
    struct dir_entry *nd = dir_new(k);
    if (!nd) {
      return TREE_NOMEM;
    }
    enum tree_status st = add_child(t, cur, idx_ref_make(nd, TAG_DIR), &r);
    if (st == TREE_OK) {
      *out = nd;
      return TREE_OK;
    }
    free(nd);
    if (st != TREE_EXISTS) {
      return st;
    }
  }
  if (idx_ref_tag(r) != TAG_DIR) {
    return TREE_NOT_DIR;
  }
  *out = idx_ref_ptr(r);
  return TREE_OK;
}

/* Resolve every component of `path` but the last. */
static enum tree_status resolve_parent(struct tree *t, const char *path,
                                       bool create, struct dir_entry **parent,
                                       struct idx_key *leaf) {
  struct dir_entry *cur = t->root;
  struct idx_key k;
  if (!path_next(&path, &k)) {
    return TREE_INVAL; /* the root has no parent */
  }
  while (!path_is_last(path)) {
    enum tree_status st = child_dir(t, cur, k, create, &cur);
    if (st != TREE_OK) {
      return st;
    }
    path_next(&path, &k);
  }
  *parent = cur;
  *leaf = k;
  return TREE_OK;
}

/* Resolve a whole path to a ref; the root is returned as a directory. */
static enum tree_status resolve(struct tree *t, const char *path,
                                idx_ref *out) {
  const char *p = path;
  struct idx_key k;
  if (!path_next(&p, &k)) {
    *out = idx_ref_make(t->root, TAG_DIR);
    return TREE_OK;
  }
  struct dir_entry *parent;
  enum tree_status st = resolve_parent(t, path, false, &parent, &k);
  if (st != TREE_OK) {
    return st;
  }
  idx_ref r = lookup_child(t, parent, k);
  if (idx_ref_null(r)) {
    return TREE_NOT_FOUND;
  }
  *out = r;
  return TREE_OK;
}

/* ---- lifecycle -------------------------------------------------------- */

struct tree *tree_new(const char *root_name) {
  struct tree *t = aligned_alloc(CACHELINE, sizeof *t);
  if (!t) {
    return NULL;
  }
  size_t n = root_name ? strlen(root_name) : 0;
  if (n > TREE_NAME_MAX) {
    n = TREE_NAME_MAX;
  }
  t->root = dir_new((struct idx_key){root_name, n});
  if (!t->root) {
    free(t);
    return NULL;
  }
  pthread_mutex_init(&t->rename_mu, NULL);
  for (int i = 0; i < NSTRIPES; i++) {
    pthread_mutex_init(&t->stripes[i].mu, NULL);
    atomic_init(&t->stripes[i].seq, 0);
  }
  return t;
}

void tree_destroy(struct tree *t) {
  if (!t) {
    return;
  }
  free_entry(idx_ref_make(t->root, TAG_DIR));
  epoch_flush();
  for (int i = 0; i < NSTRIPES; i++) {
    pthread_mutex_destroy(&t->stripes[i].mu);
  }
  pthread_mutex_destroy(&t->rename_mu);
  free(t);
}

/* ---- mutations -------------------------------------------------------- */

enum tree_status tree_mkdir(struct tree *t, const char *path) {
  if (!t || !path_valid(path)) {
    return TREE_INVAL;
  }
  struct dir_entry *parent;
  struct idx_key leaf;
  epoch_enter();
  enum tree_status st = resolve_parent(t, path, true, &parent, &leaf);
  if (st == TREE_INVAL) {
    st = TREE_EXISTS; /* the root */
  } else if (st == TREE_OK) {
    struct dir_entry *nd = dir_new(leaf);
    st = nd ? add_child(t, parent, idx_ref_make(nd, TAG_DIR), NULL)
            : TREE_NOMEM;
    if (st != TREE_OK) {
      free(nd);
    }
  }
  epoch_exit();
  return st;
}

enum tree_status tree_put_file(struct tree *t, const char *path, size_t size,
                               const unsigned char hash[SHA256_LEN]) {
  if (!t || !hash || !path_valid(path)) {
    return TREE_INVAL;
  }
  struct dir_entry *parent;
  struct idx_key leaf;
  epoch_enter();
  enum tree_status st = resolve_parent(t, path, true, &parent, &leaf);
  if (st == TREE_OK) {
    struct file_entry *f = file_new(leaf, size, hash);
    st = f ? add_child(t, parent, idx_ref_make(f, TAG_FILE), NULL)
           : TREE_NOMEM;
    if (st != TREE_OK) {
      free(f);
    }
  }
  epoch_exit();
  return st;
}

enum tree_status tree_update(struct tree *t, const char *path, size_t size,
                             const unsigned char hash[SHA256_LEN]) {
  if (!t || !hash || !path_valid(path)) {
    return TREE_INVAL;
  }
  struct dir_entry *parent;
  struct idx_key leaf;
  epoch_enter();
  enum tree_status st = resolve_parent(t, path, false, &parent, &leaf);
  if (st == TREE_OK) {
    struct file_entry *f = file_new(leaf, size, hash);
    if (!f) {
      st = TREE_NOMEM;
    } else {
      struct stripe *s = stripe_of(t, parent);
      pthread_mutex_lock(&s->mu);
      idx_ref cur = parent->dead ? IDX_NULL
                                 : idx_find(&parent->children, &OPS, leaf);
      idx_ref old;
      if (idx_ref_null(cur)) {
        st = TREE_NOT_FOUND;
      } else if (idx_ref_tag(cur) == TAG_DIR) {
        st = TREE_IS_DIR;
      } else if (idx_replace(&parent->children, &OPS,
                             idx_ref_make(f, TAG_FILE), &old)) {
        retire_ref(old);
      } else {
        st = TREE_NOT_FOUND;
      }
      pthread_mutex_unlock(&s->mu);
      if (st != TREE_OK) {
        free(f);
      }
    }
  }
  epoch_exit();
  return st;
}

/* Hand a removed directory's contents to the reclaimer. */
static void release_dir_contents(struct tree *t, struct dir_entry *d) {
  struct idx *detached = malloc(sizeof *detached);
  struct stripe *s = stripe_of(t, d);
  pthread_mutex_lock(&s->mu);
  d->dead = true;
  if (detached) {
    idx_init(detached);
    idx_copy(detached, &d->children);
    idx_clear(&d->children);
  } else {
    idx_drain(&d->children, retire_cb, NULL);
  }
  pthread_mutex_unlock(&s->mu);
  if (detached) {
    epoch_retire(detached, free_detached);
  }
}

enum tree_status tree_remove(struct tree *t, const char *path) {
  if (!t || !path_valid(path)) {
    return TREE_INVAL;
  }
  struct dir_entry *parent;
  struct idx_key leaf;
  epoch_enter();
  enum tree_status st = resolve_parent(t, path, false, &parent, &leaf);
  if (st == TREE_OK) {
    struct stripe *s = stripe_of(t, parent);
    struct dir_entry *removed_dir = NULL;
    pthread_mutex_lock(&s->mu);
    idx_ref cur =
        parent->dead ? IDX_NULL : idx_find(&parent->children, &OPS, leaf);
    if (idx_ref_null(cur)) {
      st = TREE_NOT_FOUND;
    } else {
      if (idx_ref_tag(cur) == TAG_DIR) {
        removed_dir = idx_ref_ptr(cur);
      }
      idx_remove(&parent->children, &OPS, leaf);
      maybe_compact(t, parent);
    }
    pthread_mutex_unlock(&s->mu);
    if (removed_dir) {
      release_dir_contents(t, removed_dir);
    }
  }
  epoch_exit();
  return st;
}

/* Lock up to three stripes in a global order (address) to avoid deadlock. */
static size_t lock_stripes(struct stripe *in[3], size_t n) {
  for (size_t i = 1; i < n; i++) {
    for (size_t j = i; j > 0 && in[j] < in[j - 1]; j--) {
      struct stripe *tmp = in[j];
      in[j] = in[j - 1];
      in[j - 1] = tmp;
    }
  }
  size_t m = 0;
  for (size_t i = 0; i < n; i++) {
    if (m == 0 || in[m - 1] != in[i]) {
      in[m++] = in[i];
    }
  }
  for (size_t i = 0; i < m; i++) {
    pthread_mutex_lock(&in[i]->mu);
  }
  return m;
}

static void unlock_stripes(struct stripe *const *held, size_t m) {
  for (size_t i = m; i > 0; i--) {
    pthread_mutex_unlock(&held[i - 1]->mu);
  }
}

static enum tree_status rename_locked(struct tree *t, const char *from,
                                      const char *to) {
  struct dir_entry *sp, *dp;
  struct idx_key sk, dk;
  enum tree_status st = resolve_parent(t, from, false, &sp, &sk);
  if (st != TREE_OK) {
    return st;
  }
  st = resolve_parent(t, to, false, &dp, &dk);
  if (st != TREE_OK) {
    return st;
  }

  for (;;) {
    idx_ref sref = lookup_child(t, sp, sk);
    if (idx_ref_null(sref)) {
      return TREE_NOT_FOUND;
    }
    bool is_dir = idx_ref_tag(sref) == TAG_DIR;

    struct stripe *held[3];
    size_t n = 0;
    held[n++] = stripe_of(t, sp);
    held[n++] = stripe_of(t, dp);
    if (is_dir) {
      held[n++] = stripe_of(t, idx_ref_ptr(sref));
    }
    n = lock_stripes(held, n);

    idx_ref cur = idx_find(&sp->children, &OPS, sk);
    if (sp->dead || dp->dead || idx_ref_null(cur)) {
      unlock_stripes(held, n);
      return TREE_NOT_FOUND;
    }
    if (idx_ref_ptr(cur) != idx_ref_ptr(sref)) {
      unlock_stripes(held, n); /* replaced under us (e.g. update): retry */
      continue;
    }
    if (!idx_ref_null(idx_find(&dp->children, &OPS, dk))) {
      unlock_stripes(held, n);
      return TREE_EXISTS;
    }

    idx_ref fresh;
    if (is_dir) {
      struct dir_entry *od = idx_ref_ptr(cur);
      struct dir_entry *nd = dir_new(dk);
      if (nd) {
        idx_copy(&nd->children, &od->children);
      }
      fresh = idx_ref_make(nd, TAG_DIR);
    } else {
      const struct file_entry *of = idx_ref_ptr(cur);
      fresh = idx_ref_make(file_new(dk, of->size, of->hash), TAG_FILE);
    }
    if (idx_ref_null(fresh)) {
      unlock_stripes(held, n);
      return TREE_NOMEM;
    }

    st = dir_add_locked(t, dp, fresh, NULL);
    if (st != TREE_OK) {
      if (is_dir) {
        idx_clear(&((struct dir_entry *)idx_ref_ptr(fresh))->children);
      }
      free(idx_ref_ptr(fresh));
      unlock_stripes(held, n);
      return st;
    }

    idx_remove(&sp->children, &OPS, sk);
    if (is_dir) {
      struct dir_entry *od = idx_ref_ptr(cur);
      od->dead = true;
      idx_clear(&od->children);
    }
    maybe_compact(t, sp);
    unlock_stripes(held, n);
    return TREE_OK;
  }
}

enum tree_status tree_rename(struct tree *t, const char *from,
                             const char *to) {
  if (!t || !path_valid(from) || !path_valid(to)) {
    return TREE_INVAL;
  }
  enum relation rel = path_relation(from, to);
  if (rel == REL_INSIDE) {
    return TREE_INVAL; /* cannot move a directory into itself */
  }
  pthread_mutex_lock(&t->rename_mu);
  epoch_enter();
  enum tree_status st;
  if (rel == REL_SAME) {
    idx_ref r;
    st = resolve(t, from, &r);
  } else {
    st = rename_locked(t, from, to);
  }
  epoch_exit();
  pthread_mutex_unlock(&t->rename_mu);
  return st;
}

/* ---- queries ---------------------------------------------------------- */

enum tree_status tree_stat(struct tree *t, const char *path,
                           struct tree_info *out) {
  if (!t || !out || !path_valid(path)) {
    return TREE_INVAL;
  }
  epoch_enter();
  idx_ref r;
  enum tree_status st = resolve(t, path, &r);
  if (st == TREE_OK) {
    fill_info(r, out);
  }
  epoch_exit();
  return st;
}

bool tree_search(struct tree *t, const char *path, size_t *out_size,
                 unsigned char *out_hash) {
  struct tree_info info;
  if (tree_stat(t, path, &info) != TREE_OK || info.is_dir) {
    return false;
  }
  if (out_size) {
    *out_size = info.size;
  }
  if (out_hash) {
    memcpy(out_hash, info.hash, SHA256_LEN);
  }
  return true;
}

struct snapshot {
  idx_ref *refs;
  size_t n;
};

static bool snapshot_cb(idx_ref r, void *ctx) {
  struct snapshot *s = ctx;
  s->refs[s->n++] = r;
  return true;
}

enum tree_status tree_foreach_child(struct tree *t, const char *dir_path,
                                    tree_child_fn fn, void *ctx) {
  if (!t || !fn || !path_valid(dir_path)) {
    return TREE_INVAL;
  }
  epoch_enter();
  idx_ref r;
  enum tree_status st = resolve(t, dir_path, &r);
  if (st == TREE_OK && idx_ref_tag(r) != TAG_DIR) {
    st = TREE_NOT_DIR;
  }
  if (st == TREE_OK) {
    struct dir_entry *d = idx_ref_ptr(r);
    struct stripe *s = stripe_of(t, d);
    struct snapshot snap = {NULL, 0};

    pthread_mutex_lock(&s->mu);
    size_t cap = idx_count(&d->children);
    snap.refs = cap ? malloc(cap * sizeof *snap.refs) : NULL;
    if (cap && !snap.refs) {
      st = TREE_NOMEM;
    } else {
      idx_foreach(&d->children, snapshot_cb, &snap);
    }
    pthread_mutex_unlock(&s->mu);

    /* Entries stay valid while we are pinned, even if removed meanwhile. */
    for (size_t i = 0; st == TREE_OK && i < snap.n; i++) {
      struct idx_key k = entry_key(snap.refs[i]);
      struct tree_info info;
      fill_info(snap.refs[i], &info);
      if (!fn(k.s, k.len, &info, ctx)) {
        break;
      }
    }
    free(snap.refs);
  }
  epoch_exit();
  return st;
}
