#define _DEFAULT_SOURCE
#define _POSIX_C_SOURCE 200809L

#include "index.h"
#include "sha256.h"
#include "walk.h"
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

struct index_ctx {
  struct TrieNode *root;
  char resolved_root[PATH_MAX];
  size_t resolved_root_len;
};

static void print_hash_hex(const unsigned char *hash) {
  for (int i = 0; i < SHA256_LEN; i++) {
    printf("%02x", hash[i]);
  }
}

static void index_walk_cb(const struct vfswalk_entry *entry, void *ctx) {
  struct index_ctx *ictx = ctx;

  if (strncmp(entry->path, ictx->resolved_root, ictx->resolved_root_len) != 0) {
    printf("[skip] outside root: %s\n", entry->path);
    return;
  }

  const char *relpath = entry->path + ictx->resolved_root_len;
  while (*relpath == '/') {
    relpath++;
  }
  if (*relpath == '\0') {
    return;
  }

  const char *base = strrchr(entry->path, '/');
  base = (base != NULL) ? base + 1 : entry->path;

  struct TrieNode *node = NULL;

  if (S_ISREG(entry->st.st_mode)) {
    unsigned char hash[SHA256_LEN];
    if (sha256_file(entry->path, hash) != 0) {
      fprintf(stderr, "Failed to hash file: %s\n", entry->path);
      return;
    }
    printf("[file] %-40s size=%-8lld hash=", relpath,
           (long long)entry->st.st_size);
    print_hash_hex(hash);
    printf("\n");
    node = create_file_node(base, (size_t)entry->st.st_size, hash);
  } else if (S_ISDIR(entry->st.st_mode)) {
    printf("[dir]  %-40s\n", relpath);
    node = create_dir_node(base);
  } else {
    printf("[skip] non-regular entry: %s\n", relpath);
    return; // skip symlinks/specials for now
  }

  node->full_path = strdup(relpath);
  printf("       -> insert_in_trie(full_path=\"%s\")\n", node->full_path);

  // NOTE: insert_in_trie() may free `node` internally if `relpath` already
  // exists in the trie (e.g. a directory that was auto-created earlier while
  // inserting one of its children). `node` must not be dereferenced after
  // this call.
  insert_in_trie(ictx->root, node);
}

struct TrieNode *build_index(const char *root_dir) {
  struct index_ctx ctx;

  if (realpath(root_dir, ctx.resolved_root) == NULL) {
    perror("realpath");
    return NULL;
  }
  ctx.resolved_root_len = strlen(ctx.resolved_root);

  const char *root_name = strrchr(ctx.resolved_root, '/');
  root_name = (root_name != NULL) ? root_name + 1 : ctx.resolved_root;
  if (*root_name == '\0') {
    root_name = "root";
  }

  ctx.root = create_dir_node(root_name);
  if (ctx.root == NULL) {
    return NULL;
  }

  printf("build_index: root_dir=%s resolved_root=%s root_name=%s\n", root_dir,
         ctx.resolved_root, root_name);

  struct vfswalk_opts opts = {.follow_symlinks = false};
  vfswalk(root_dir, &opts, index_walk_cb, &ctx);

  return ctx.root;
}
