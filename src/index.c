#define _DEFAULT_SOURCE
#define _POSIX_C_SOURCE 200809L

#include "index.h"
#include "hash.h"
#include "walk.h"
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

struct index_ctx {
  struct tree_node *root;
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

  struct tree_node *node = NULL;

  if (S_ISREG(entry->st.st_mode)) {
    unsigned char hash[SHA256_LEN];
    if (sha_fd(entry->dirfd, base, hash) != 0) {
      fprintf(stderr, "Failed to hash file: %s\n", entry->path);
      return;
    }
    printf("[file] %-40s size=%-8lld hash=", relpath,
           (long long)entry->st.st_size);
    print_hash_hex(hash);
    printf("\n");
    node = tree_create_file(base, (size_t)entry->st.st_size, hash);
  } else if (S_ISDIR(entry->st.st_mode)) {
    printf("[dir]  %-40s\n", relpath);
    node = tree_create_dir(base);
  } else {
    printf("[skip] non-regular entry: %s\n", relpath);
    return; // skip symlinks/specials for now
  }

  printf("       -> tree_insert(full_path=\"%s\")\n", relpath);

  // NOTE: tree_insert() may free `node` internally if `relpath` already
  // exists in the tree (e.g. a directory that was auto-created earlier while
  // inserting one of its children). `node` must not be dereferenced after
  // this call.
  tree_insert(ictx->root, node, relpath);
}

struct tree_node *build_index(const char *root_dir) {
  struct index_ctx ctx;

  if (realpath(root_dir, ctx.resolved_root) == NULL) {
    perror("realpath");
    return NULL;
  }
  printf("build_index: root_dir=%s resolved_root=%s\n", root_dir,
         ctx.resolved_root);
  ctx.resolved_root_len = strlen(ctx.resolved_root);

  const char *root_name = strrchr(ctx.resolved_root, '/');
  root_name = (root_name != NULL) ? root_name + 1 : ctx.resolved_root;
  if (*root_name == '\0') {
    root_name = "root";
  }

  ctx.root = tree_create_dir(root_name);
  if (ctx.root == NULL) {
    return NULL;
  }

  printf("build_index: root_dir=%s resolved_root=%s root_name=%s\n", root_dir,
         ctx.resolved_root, root_name);

  struct vfswalk_opts opts = {.follow_symlinks = false};
  vfswalk(root_dir, &opts, index_walk_cb, &ctx);

  return ctx.root;
}
