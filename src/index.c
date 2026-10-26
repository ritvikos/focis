#include "index.h"
#include "tree.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

enum { INDEX_TAG_DIR = 0, INDEX_TAG_FILE = 1 };

struct file_entry {
  struct tree_node node; /* must be first */
  size_t size;
  unsigned char hash[SHA256_LEN];
  uint8_t name_len;
  char name[];
};

struct dir_entry {
  struct tree_node node; /* must be first */
  struct tree children;  /* this directory's own tree */
  uint8_t name_len;
  char name[];
};

struct index {
  struct dir_entry *root;
};

/* ---- glue to the generic tree ----------------------------------------- */

static struct tree_key entry_key(const void *r) {
  if (tree_ptr_tag(r) == INDEX_TAG_FILE) {
    const struct file_entry *f = tree_ptr_strip(r);
    return (struct tree_key){f->name, f->name_len};
  }
  const struct dir_entry *d = tree_ptr_strip(r);
  return (struct tree_key){d->name, d->name_len};
}

static const struct tree_ops OPS = {.key = entry_key};

/* ---- entries ---------------------------------------------------------- */

static struct file_entry *file_new(struct tree_key name, size_t size,
                                   const unsigned char *hash) {
  struct file_entry *f =
      calloc(1, offsetof(struct file_entry, name) + name.len + 1);
  if (!f) {
    return NULL;
  }
  f->size = size;
  memcpy(f->hash, hash, SHA256_LEN);
  f->name_len = (uint8_t)name.len;
  memcpy(f->name, name.s, name.len);
  return f;
}

static struct dir_entry *dir_new(struct tree_key name) {
  struct dir_entry *d =
      calloc(1, offsetof(struct dir_entry, name) + name.len + 1);
  if (!d) {
    return NULL;
  }
  tree_init(&d->children);
  d->name_len = (uint8_t)name.len;
  memcpy(d->name, name.s, name.len);
  return d;
}

static void free_entry(void *r);

static void free_entry_cb(void *r, void *ctx) {
  (void)ctx;
  free_entry(r);
}

/* Frees the entry and, for a directory, everything below it. */
static void free_entry(void *r) {
  void *p = tree_ptr_strip(r);
  if (tree_ptr_tag(r) == INDEX_TAG_DIR) {
    tree_drain(&((struct dir_entry *)p)->children, free_entry_cb, NULL);
  }
  free(p);
}

/* ---- paths ------------------------------------------------------------ */

/* Next component of `*pp`, without copying. False at the end of the path. */
static bool path_next(const char **pp, struct tree_key *k) {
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
  struct tree_key k;
  while (path_next(&path, &k)) {
    if (k.len > INDEX_NAME_MAX) {
      return false;
    }
    if ((k.len == 1 && k.s[0] == '.') ||
        (k.len == 2 && k.s[0] == '.' && k.s[1] == '.')) {
      return false;
    }
  }
  return true;
}

/* ---- helpers ---------------------------------------------------------- */

static enum index_status add_child(struct dir_entry *dir, void *entry) {
  void *old = NULL;
  switch (tree_insert(&dir->children, &OPS, entry, &old)) {
  case TREE_INSERTED:
    return INDEX_OK;
  case TREE_REPLACED_DEAD:
    free_entry(old);
    return INDEX_OK;
  case TREE_EXISTS:
    return INDEX_EXISTS;
  case TREE_FULL:
    break;
  }
  return INDEX_NOMEM;
}

/* Find `k` under `cur` as a directory, creating it when missing. */
static enum index_status child_dir(struct dir_entry *cur, struct tree_key k,
                                   bool create, struct dir_entry **out) {
  void *r = tree_find(&cur->children, &OPS, k);
  if (tree_ptr_null(r)) {
    if (!create) {
      return INDEX_NOT_FOUND;
    }
    struct dir_entry *nd = dir_new(k);
    if (!nd) {
      return INDEX_NOMEM;
    }
    enum index_status st = add_child(cur, tree_ptr_make(nd, INDEX_TAG_DIR));
    if (st != INDEX_OK) {
      free(nd);
      return st;
    }
    *out = nd;
    return INDEX_OK;
  }
  if (tree_ptr_tag(r) != INDEX_TAG_DIR) {
    return INDEX_NOT_DIR;
  }
  *out = tree_ptr_strip(r);
  return INDEX_OK;
}

/* Resolve every component of `path` but the last. */
static enum index_status resolve_parent(struct index *ix, const char *path,
                                        bool create, struct dir_entry **parent,
                                        struct tree_key *leaf) {
  struct dir_entry *cur = ix->root;
  struct tree_key k;
  if (!path_next(&path, &k)) {
    return INDEX_INVAL; /* the root has no parent */
  }
  while (!path_is_last(path)) {
    enum index_status st = child_dir(cur, k, create, &cur);
    if (st != INDEX_OK) {
      return st;
    }
    path_next(&path, &k);
  }
  *parent = cur;
  *leaf = k;
  return INDEX_OK;
}

/* Resolve a whole path to an entry; the root is returned as a directory. */
static enum index_status resolve(struct index *ix, const char *path,
                                 void **out) {
  const char *p = path;
  struct tree_key k;
  if (!path_next(&p, &k)) {
    *out = tree_ptr_make(ix->root, INDEX_TAG_DIR);
    return INDEX_OK;
  }
  struct dir_entry *parent;
  enum index_status st = resolve_parent(ix, path, false, &parent, &k);
  if (st != INDEX_OK) {
    return st;
  }
  void *r = tree_find(&parent->children, &OPS, k);
  if (tree_ptr_null(r)) {
    return INDEX_NOT_FOUND;
  }
  *out = r;
  return INDEX_OK;
}

/* ---- lifecycle -------------------------------------------------------- */

struct index *index_new(const char *root_name) {
  struct index *ix = malloc(sizeof *ix);
  if (!ix) {
    return NULL;
  }
  size_t n = root_name ? strlen(root_name) : 0;
  if (n > INDEX_NAME_MAX) {
    n = INDEX_NAME_MAX;
  }
  ix->root = dir_new((struct tree_key){root_name, n});
  if (!ix->root) {
    free(ix);
    return NULL;
  }
  return ix;
}

void index_destroy(struct index *ix) {
  if (!ix) {
    return;
  }
  free_entry(tree_ptr_make(ix->root, INDEX_TAG_DIR));
  free(ix);
}

/* ---- mutations -------------------------------------------------------- */

enum index_status index_insert(struct index *ix, const char *path,
                                 size_t size,
                                 const unsigned char hash[SHA256_LEN]) {
  if (!ix || !hash || !path_valid(path)) {
    return INDEX_INVAL;
  }
  struct dir_entry *parent;
  struct tree_key leaf;
  enum index_status st = resolve_parent(ix, path, true, &parent, &leaf);
  if (st != INDEX_OK) {
    return st;
  }
  struct file_entry *f = file_new(leaf, size, hash);
  if (!f) {
    return INDEX_NOMEM;
  }
  st = add_child(parent, tree_ptr_make(f, INDEX_TAG_FILE));
  if (st != INDEX_OK) {
    free(f);
  }
  return st;
}

enum index_status index_update(struct index *ix, const char *path, size_t size,
                               const unsigned char hash[SHA256_LEN]) {
  if (!ix || !hash || !path_valid(path)) {
    return INDEX_INVAL;
  }
  void *r;
  enum index_status st = resolve(ix, path, &r);
  if (st != INDEX_OK) {
    return st;
  }
  if (tree_ptr_tag(r) == INDEX_TAG_DIR) {
    return INDEX_IS_DIR;
  }
  struct file_entry *f = tree_ptr_strip(r);
  f->size = size;
  memcpy(f->hash, hash, SHA256_LEN);
  return INDEX_OK;
}

enum index_status index_delete(struct index *ix, const char *path) {
  if (!ix || !path_valid(path)) {
    return INDEX_INVAL;
  }
  struct dir_entry *parent;
  struct tree_key leaf;
  enum index_status st = resolve_parent(ix, path, false, &parent, &leaf);
  if (st != INDEX_OK) {
    return st;
  }
  void *cur = tree_find(&parent->children, &OPS, leaf);
  if (tree_ptr_null(cur)) {
    return INDEX_NOT_FOUND;
  }
  /* Only a tombstone: the entry (and a directory's contents) stay in memory
   * until the same name is inserted again or the index is destroyed. */
  tree_remove(&parent->children, &OPS, leaf);
  return INDEX_OK;
}

/* ---- queries ---------------------------------------------------------- */

bool index_search(struct index *ix, const char *path, size_t *out_size,
                  unsigned char *out_hash) {
  if (!ix || !path_valid(path)) {
    return false;
  }
  void *r;
  if (resolve(ix, path, &r) != INDEX_OK || tree_ptr_tag(r) != INDEX_TAG_FILE) {
    return false;
  }
  const struct file_entry *f = tree_ptr_strip(r);
  if (out_size) {
    *out_size = f->size;
  }
  if (out_hash) {
    memcpy(out_hash, f->hash, SHA256_LEN);
  }
  return true;
}
