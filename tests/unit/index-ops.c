#include "index.h"
#include <criterion/criterion.h>
#include <stdio.h>
#include <string.h>

static void fill(unsigned char h[SHA256_LEN], unsigned char v) {
  memset(h, v, SHA256_LEN);
}

static bool has_file(struct index *ix, const char *p, size_t size,
                     unsigned char v) {
  size_t s;
  unsigned char h[SHA256_LEN], e[SHA256_LEN];
  fill(e, v);
  return index_search(ix, p, &s, h) && s == size &&
         memcmp(h, e, SHA256_LEN) == 0;
}

Test(index_ops, insert_and_search) {
  struct index *ix = index_new("root");
  unsigned char h[SHA256_LEN];
  fill(h, 7);
  cr_assert_eq(index_insert(ix, "a/b/c.txt", 42, h), INDEX_OK);
  cr_assert(has_file(ix, "a/b/c.txt", 42, 7));
  cr_assert(has_file(ix, "//a///b/c.txt/", 42, 7));
  cr_assert_not(index_search(ix, "a/b", NULL, NULL), "dir is not a file");
  cr_assert_not(index_search(ix, "a/b/zzz", NULL, NULL));
  cr_assert_not(index_search(ix, "a/b/c.txt/x", NULL, NULL));
  cr_assert_not(index_search(ix, "", NULL, NULL), "the root is not a file");
  cr_assert_eq(index_insert(ix, "a/b/c.txt", 1, h), INDEX_EXISTS);
  cr_assert(has_file(ix, "a/b/c.txt", 42, 7), "EXISTS must not clobber");
  cr_assert_eq(index_insert(ix, "a/b/c.txt/d", 1, h), INDEX_NOT_DIR);
  cr_assert_eq(index_insert(ix, "a/b", 1, h), INDEX_EXISTS);
  index_destroy(ix);
}

Test(index_ops, invalid_paths) {
  struct index *ix = index_new("root");
  unsigned char h[SHA256_LEN];
  fill(h, 1);
  char big[300];
  memset(big, 'x', sizeof big - 1);
  big[sizeof big - 1] = 0;
  cr_assert_eq(index_insert(ix, "a/../b", 1, h), INDEX_INVAL);
  cr_assert_eq(index_insert(ix, "./b", 1, h), INDEX_INVAL);
  cr_assert_eq(index_insert(ix, big, 1, h), INDEX_INVAL);
  cr_assert_eq(index_insert(ix, "", 1, h), INDEX_INVAL);
  cr_assert_eq(index_delete(ix, ""), INDEX_INVAL);
  cr_assert_eq(index_insert(NULL, "a", 1, h), INDEX_INVAL);
  cr_assert_not(index_search(ix, "a/../b", NULL, NULL));
  index_destroy(ix);
}

Test(index_ops, update) {
  struct index *ix = index_new("root");
  unsigned char h[SHA256_LEN];
  fill(h, 1);
  cr_assert_eq(index_update(ix, "f", 1, h), INDEX_NOT_FOUND);
  index_insert(ix, "d/f", 1, h);
  fill(h, 2);
  cr_assert_eq(index_update(ix, "d/f", 99, h), INDEX_OK);
  cr_assert(has_file(ix, "d/f", 99, 2));
  cr_assert_eq(index_update(ix, "d", 1, h), INDEX_IS_DIR);
  cr_assert_eq(index_update(ix, "d/nope", 1, h), INDEX_NOT_FOUND);
  index_destroy(ix);
}

Test(index_ops, delete_file_and_reinsert) {
  struct index *ix = index_new("root");
  unsigned char h[SHA256_LEN];
  fill(h, 1);
  index_insert(ix, "d/f", 1, h);
  cr_assert_eq(index_delete(ix, "d/f"), INDEX_OK);
  cr_assert_not(index_search(ix, "d/f", NULL, NULL));
  cr_assert_eq(index_delete(ix, "d/f"), INDEX_NOT_FOUND);
  cr_assert_eq(index_update(ix, "d/f", 1, h), INDEX_NOT_FOUND);
  fill(h, 5);
  cr_assert_eq(index_insert(ix, "d/f", 3, h), INDEX_OK);
  cr_assert(has_file(ix, "d/f", 3, 5));
  index_destroy(ix);
}

Test(index_ops, delete_directory_and_reinsert) {
  struct index *ix = index_new("root");
  unsigned char h[SHA256_LEN];
  fill(h, 1);
  for (int i = 0; i < 200; i++) {
    char p[64];
    snprintf(p, sizeof p, "d/sub%d/f%d", i % 7, i);
    index_insert(ix, p, (size_t)i, h);
  }
  cr_assert_eq(index_delete(ix, "d"), INDEX_OK);
  cr_assert_not(index_search(ix, "d/sub0/f0", NULL, NULL));
  cr_assert_eq(index_delete(ix, "d"), INDEX_NOT_FOUND);
  cr_assert_eq(index_insert(ix, "d/sub0/new", 1, h), INDEX_OK);
  cr_assert(index_search(ix, "d/sub0/new", NULL, NULL));
  cr_assert_not(index_search(ix, "d/sub0/f0", NULL, NULL),
                "old contents must not come back");
  index_destroy(ix);
}

Test(index_ops, many_deletes_keep_lookups_correct) {
  struct index *ix = index_new("root");
  unsigned char h[SHA256_LEN];
  fill(h, 3);
  for (int i = 0; i < 2000; i++) {
    char p[32];
    snprintf(p, sizeof p, "d/k%04d", i);
    cr_assert_eq(index_insert(ix, p, (size_t)i, h), INDEX_OK);
  }
  for (int i = 0; i < 2000; i++) {
    if (i % 10 != 0) {
      char p[32];
      snprintf(p, sizeof p, "d/k%04d", i);
      cr_assert_eq(index_delete(ix, p), INDEX_OK);
    }
  }
  for (int i = 0; i < 2000; i++) {
    char p[32];
    snprintf(p, sizeof p, "d/k%04d", i);
    cr_assert_eq(index_search(ix, p, NULL, NULL), i % 10 == 0, "key %d", i);
  }
  index_destroy(ix);
}
