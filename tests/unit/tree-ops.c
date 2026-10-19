#include "tree.h"
#include <criterion/criterion.h>
#include <stdio.h>
#include <string.h>

static void fill(unsigned char h[SHA256_LEN], unsigned char v) {
  memset(h, v, SHA256_LEN);
}

static bool has_file(struct tree *t, const char *p, size_t size,
                     unsigned char v) {
  size_t s;
  unsigned char h[SHA256_LEN], e[SHA256_LEN];
  fill(e, v);
  return tree_search(t, p, &s, h) && s == size && memcmp(h, e, SHA256_LEN) == 0;
}

Test(tree_ops, put_search_and_parents) {
  struct tree *t = tree_new("root");
  unsigned char h[SHA256_LEN];
  fill(h, 7);
  cr_assert_eq(tree_put_file(t, "a/b/c.txt", 42, h), TREE_OK);
  cr_assert(has_file(t, "a/b/c.txt", 42, 7));
  cr_assert(has_file(t, "//a///b/c.txt/", 42, 7));
  cr_assert_not(tree_search(t, "a/b", NULL, NULL), "dir is not a file");
  cr_assert_not(tree_search(t, "a/b/zzz", NULL, NULL));
  cr_assert_not(tree_search(t, "a/b/c.txt/x", NULL, NULL));
  cr_assert_eq(tree_put_file(t, "a/b/c.txt", 1, h), TREE_EXISTS);
  cr_assert(has_file(t, "a/b/c.txt", 42, 7), "EXISTS must not clobber");
  cr_assert_eq(tree_put_file(t, "a/b/c.txt/d", 1, h), TREE_NOT_DIR);
  struct tree_info info;
  cr_assert_eq(tree_stat(t, "a/b", &info), TREE_OK);
  cr_assert(info.is_dir);
  cr_assert_eq(tree_stat(t, "", &info), TREE_OK);
  cr_assert(info.is_dir);
  tree_destroy(t);
}

Test(tree_ops, invalid_paths) {
  struct tree *t = tree_new("root");
  unsigned char h[SHA256_LEN];
  fill(h, 1);
  char big[300];
  memset(big, 'x', sizeof big - 1);
  big[sizeof big - 1] = 0;
  cr_assert_eq(tree_put_file(t, "a/../b", 1, h), TREE_INVAL);
  cr_assert_eq(tree_put_file(t, "./b", 1, h), TREE_INVAL);
  cr_assert_eq(tree_put_file(t, big, 1, h), TREE_INVAL);
  cr_assert_eq(tree_put_file(t, "", 1, h), TREE_INVAL);
  cr_assert_eq(tree_mkdir(t, ""), TREE_EXISTS);
  cr_assert_eq(tree_remove(t, ""), TREE_INVAL);
  cr_assert_eq(tree_put_file(NULL, "a", 1, h), TREE_INVAL);
  tree_destroy(t);
}

Test(tree_ops, mkdir_and_exists) {
  struct tree *t = tree_new("root");
  cr_assert_eq(tree_mkdir(t, "x/y"), TREE_OK);
  cr_assert_eq(tree_mkdir(t, "x/y"), TREE_EXISTS);
  cr_assert_eq(tree_mkdir(t, "x"), TREE_EXISTS);
  unsigned char h[SHA256_LEN];
  fill(h, 1);
  cr_assert_eq(tree_put_file(t, "x/y", 1, h), TREE_EXISTS);
  tree_destroy(t);
}

Test(tree_ops, update) {
  struct tree *t = tree_new("root");
  unsigned char h[SHA256_LEN];
  fill(h, 1);
  cr_assert_eq(tree_update(t, "f", 1, h), TREE_NOT_FOUND);
  tree_put_file(t, "d/f", 1, h);
  fill(h, 2);
  cr_assert_eq(tree_update(t, "d/f", 99, h), TREE_OK);
  cr_assert(has_file(t, "d/f", 99, 2));
  cr_assert_eq(tree_update(t, "d", 1, h), TREE_IS_DIR);
  cr_assert_eq(tree_update(t, "d/nope", 1, h), TREE_NOT_FOUND);
  tree_destroy(t);
}

Test(tree_ops, remove_file_and_recreate) {
  struct tree *t = tree_new("root");
  unsigned char h[SHA256_LEN];
  fill(h, 1);
  tree_put_file(t, "d/f", 1, h);
  cr_assert_eq(tree_remove(t, "d/f"), TREE_OK);
  cr_assert_not(tree_search(t, "d/f", NULL, NULL));
  cr_assert_eq(tree_remove(t, "d/f"), TREE_NOT_FOUND);
  fill(h, 5);
  cr_assert_eq(tree_put_file(t, "d/f", 3, h), TREE_OK);
  cr_assert(has_file(t, "d/f", 3, 5));
  tree_destroy(t);
}

Test(tree_ops, remove_directory_subtree) {
  struct tree *t = tree_new("root");
  unsigned char h[SHA256_LEN];
  fill(h, 1);
  for (int i = 0; i < 200; i++) {
    char p[64];
    snprintf(p, sizeof p, "d/sub%d/f%d", i % 7, i);
    tree_put_file(t, p, (size_t)i, h);
  }
  cr_assert_eq(tree_remove(t, "d"), TREE_OK);
  cr_assert_not(tree_search(t, "d/sub0/f0", NULL, NULL));
  struct tree_info info;
  cr_assert_eq(tree_stat(t, "d", &info), TREE_NOT_FOUND);
  cr_assert_eq(tree_put_file(t, "d/sub0/new", 1, h), TREE_OK);
  cr_assert(tree_search(t, "d/sub0/new", NULL, NULL));
  cr_assert_not(tree_search(t, "d/sub0/f0", NULL, NULL));
  tree_destroy(t);
}

Test(tree_ops, many_removes_trigger_compaction) {
  struct tree *t = tree_new("root");
  unsigned char h[SHA256_LEN];
  fill(h, 3);
  for (int i = 0; i < 2000; i++) {
    char p[32];
    snprintf(p, sizeof p, "d/k%04d", i);
    cr_assert_eq(tree_put_file(t, p, (size_t)i, h), TREE_OK);
  }
  for (int i = 0; i < 2000; i++) {
    if (i % 10 != 0) {
      char p[32];
      snprintf(p, sizeof p, "d/k%04d", i);
      cr_assert_eq(tree_remove(t, p), TREE_OK);
    }
  }
  for (int i = 0; i < 2000; i++) {
    char p[32];
    snprintf(p, sizeof p, "d/k%04d", i);
    cr_assert_eq(tree_search(t, p, NULL, NULL), i % 10 == 0, "key %d", i);
  }
  tree_destroy(t);
}

Test(tree_ops, rename_file_and_dir) {
  struct tree *t = tree_new("root");
  unsigned char h[SHA256_LEN];
  fill(h, 9);
  tree_put_file(t, "a/f", 11, h);
  tree_put_file(t, "a/sub/g", 22, h);
  tree_mkdir(t, "b");

  cr_assert_eq(tree_rename(t, "a/f", "b/f2"), TREE_OK);
  cr_assert(has_file(t, "b/f2", 11, 9));
  cr_assert_not(tree_search(t, "a/f", NULL, NULL));

  cr_assert_eq(tree_rename(t, "a", "b/moved"), TREE_OK);
  cr_assert(has_file(t, "b/moved/sub/g", 22, 9));
  cr_assert_not(tree_search(t, "a/sub/g", NULL, NULL));

  cr_assert_eq(tree_rename(t, "b/moved", "b/moved/inside"), TREE_INVAL);
  cr_assert_eq(tree_rename(t, "nope", "x"), TREE_NOT_FOUND);
  cr_assert_eq(tree_rename(t, "b/f2", "b/moved"), TREE_EXISTS);
  cr_assert_eq(tree_rename(t, "b/f2", "missing/x"), TREE_NOT_FOUND);
  cr_assert_eq(tree_rename(t, "b/f2", "b/f2"), TREE_OK);
  cr_assert_eq(tree_rename(t, "b/f2", "b/f3"), TREE_OK);
  cr_assert(has_file(t, "b/f3", 11, 9));

  /* The moved directory is fully usable under its new name. */
  cr_assert_eq(tree_put_file(t, "b/moved/sub/h", 5, h), TREE_OK);
  cr_assert_eq(tree_remove(t, "b/moved/sub/g"), TREE_OK);
  cr_assert(has_file(t, "b/moved/sub/h", 5, 9));
  tree_destroy(t);
}

struct collect {
  int files, dirs;
  char names[16][32];
  int n;
};

static bool collect_cb(const char *name, size_t len, const struct tree_info *i,
                       void *ctx) {
  struct collect *c = ctx;
  (void)len;
  if (i->is_dir) {
    c->dirs++;
  } else {
    c->files++;
  }
  if (c->n < 16) {
    snprintf(c->names[c->n++], 32, "%s", name);
  }
  return true;
}

Test(tree_ops, foreach_child_sorted_and_live_only) {
  struct tree *t = tree_new("root");
  unsigned char h[SHA256_LEN];
  fill(h, 1);
  tree_put_file(t, "d/b", 1, h);
  tree_put_file(t, "d/a", 1, h);
  tree_put_file(t, "d/c", 1, h);
  tree_mkdir(t, "d/z");
  tree_remove(t, "d/c");

  struct collect c = {0};
  cr_assert_eq(tree_foreach_child(t, "d", collect_cb, &c), TREE_OK);
  cr_assert_eq(c.files, 2);
  cr_assert_eq(c.dirs, 1);
  cr_assert_str_eq(c.names[0], "a");
  cr_assert_str_eq(c.names[1], "b");
  cr_assert_str_eq(c.names[2], "z");
  cr_assert_eq(tree_foreach_child(t, "d/a", collect_cb, &c), TREE_NOT_DIR);
  cr_assert_eq(tree_foreach_child(t, "nope", collect_cb, &c), TREE_NOT_FOUND);
  tree_destroy(t);
}
