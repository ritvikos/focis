#pragma once

/*
 * In-memory index of a directory hierarchy: files (size + SHA-256) and
 * directories. Each directory keeps its children in its own generic tree
 * (tree.h); this layer owns the {dir,file} entry types and paths, and the
 * tree knows nothing about them.
 *
 * Paths are '/'-separated and relative to the index root. Empty components are
 * ignored; "." and ".." and components longer than INDEX_NAME_MAX are rejected.
 *
 * Not thread-safe: callers must serialize all access to one index.
 */

#include "hash.h"
#include <stdbool.h>
#include <stddef.h>

#define INDEX_NAME_MAX 255

struct index;

enum index_status {
  INDEX_OK,
  INDEX_EXISTS,
  INDEX_NOT_FOUND,
  INDEX_NOT_DIR,
  INDEX_IS_DIR,
  INDEX_NOMEM,
  INDEX_INVAL
};

struct index *index_new(const char *root_name);
void index_destroy(struct index *ix);

/* Insert a file, creating missing parent directories. EXISTS if taken. */
enum index_status index_insert(struct index *ix, const char *path, size_t size,
                               const unsigned char hash[SHA256_LEN]);

/* Replace the size and hash of an existing file. */
enum index_status index_update(struct index *ix, const char *path, size_t size,
                             const unsigned char hash[SHA256_LEN]);

/* Delete a file or a whole directory. Only marks it deleted (a tombstone);
 * inserting the same path again brings it back. */
enum index_status index_delete(struct index *ix, const char *path);

/* Files only: true and fills the outputs (either may be NULL) if found. */
bool index_search(struct index *ix, const char *path, size_t *out_size,
                  unsigned char *out_hash);
