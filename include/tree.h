#pragma once

/*
 * In-memory directory tree of files (size + SHA-256), built on the generic
 * scapegoat index (idx.h) with epoch-based reclamation (epoch.h).
 *
 * Paths are '/'-separated and relative to the tree root. Empty components are
 * ignored; "." and ".." and components longer than TREE_NAME_MAX are rejected.
 *
 * Thread safety: every function may be called concurrently from any thread
 * on the same tree, except tree_destroy(), which must be the last call.
 * Lookups are lock-free; mutations lock one directory stripe at a time
 * (rename: up to three, plus a tree-wide rename mutex).
 *
 * Known limits: a rename of a directory is not atomic with respect to
 * lookups already in flight below it, and an insert racing with the removal
 * of its parent directory may be lost (the call then reports NOT_FOUND or
 * succeeds and the entry is dropped with the directory).
 */

#include "hash.h"
#include <stdbool.h>
#include <stddef.h>

#define TREE_NAME_MAX 255

struct tree;

enum tree_status {
  TREE_OK,
  TREE_EXISTS,
  TREE_NOT_FOUND,
  TREE_NOT_DIR,
  TREE_IS_DIR,
  TREE_NOMEM,
  TREE_INVAL
};

struct tree_info {
  bool is_dir;
  size_t size;                    /* files only */
  unsigned char hash[SHA256_LEN]; /* files only */
};

struct tree *tree_new(const char *root_name);
void tree_destroy(struct tree *t);

/* Create a directory, creating missing parents. EXISTS if the name is taken. */
enum tree_status tree_mkdir(struct tree *t, const char *path);

/* Create a file, creating missing parent directories. EXISTS if taken. */
enum tree_status tree_put_file(struct tree *t, const char *path, size_t size,
                               const unsigned char hash[SHA256_LEN]);

/* Replace the size and hash of an existing file. */
enum tree_status tree_update(struct tree *t, const char *path, size_t size,
                             const unsigned char hash[SHA256_LEN]);

/* Remove a file or a whole directory subtree. */
enum tree_status tree_remove(struct tree *t, const char *path);

/* Move a file or directory; the destination's parent must exist and the
 * destination itself must not. */
enum tree_status tree_rename(struct tree *t, const char *from, const char *to);

/* Info for a file or directory ("" or "/" is the root). */
enum tree_status tree_stat(struct tree *t, const char *path,
                           struct tree_info *out);

/* Files only: true and fills the outputs (either may be NULL) if found. */
bool tree_search(struct tree *t, const char *path, size_t *out_size,
                 unsigned char *out_hash);

/* Visit the entries of a directory (name is valid only during the call).
 * Takes a snapshot first, so `fn` may call back into the tree. Stops when
 * `fn` returns false. */
typedef bool (*tree_child_fn)(const char *name, size_t name_len,
                              const struct tree_info *info, void *ctx);
enum tree_status tree_foreach_child(struct tree *t, const char *dir_path,
                                    tree_child_fn fn, void *ctx);
