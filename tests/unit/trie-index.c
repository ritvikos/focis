#define _XOPEN_SOURCE 700

#include "index.h"
#include "sha256.h"
#include <criterion/criterion.h>
#include <ftw.h>
#include <string.h>
#include <sys/stat.h>

#ifndef TEST_FIXTURE_DIR
#define TEST_FIXTURE_DIR "tests/unit/parent"
#endif

Test(trie_index, build_and_search) {
  struct TrieNode *root = build_index(TEST_FIXTURE_DIR);
  cr_assert_not_null(root);

  size_t out_size;
  unsigned char out_hash[SHA256_LEN];
  bool found = search_file(root, "child-1/a.txt", &out_size, out_hash);
  cr_assert(found, "expected to find child-1/a.txt in the trie");

  struct stat st;
  cr_assert_eq(stat(TEST_FIXTURE_DIR "/child-1/a.txt", &st), 0);
  cr_assert_eq(out_size, (size_t)st.st_size);

  unsigned char expected_hash[SHA256_LEN];
  cr_assert_eq(sha256_file(TEST_FIXTURE_DIR "/child-1/a.txt", expected_hash), 0);
  cr_assert_eq(memcmp(out_hash, expected_hash, SHA256_LEN), 0);

  bool missing = search_file(root, "does/not/exist.txt", &out_size, out_hash);
  cr_assert_not(missing);

  free_subtree(root);
}

Test(trie_index, dir_queried_as_file_fails) {
  struct TrieNode *root = build_index(TEST_FIXTURE_DIR);
  cr_assert_not_null(root);

  size_t out_size;
  unsigned char out_hash[SHA256_LEN];
  bool found_dir_as_file = search_file(root, "child-1", &out_size, out_hash);
  cr_assert_not(found_dir_as_file, "a directory must not be returned by search_file");

  bool found_nested = search_file(root, "child-1/grandchild/e.txt", &out_size, out_hash);
  cr_assert(found_nested, "expected to find a deeply nested file in the trie");

  free_subtree(root);
}

/*
 * Exhaustive cross-check: independently walk the fixture tree with nftw()
 * (deliberately NOT vfswalk(), so a bug in vfswalk/build_index can't hide
 * itself from its own verification) and confirm every regular file present
 * on disk is also present in the trie with the correct size + hash.
 */
static struct TrieNode *g_verify_root;
static size_t g_verify_checked;

static int verify_cb(const char *fpath, const struct stat *sb, int typeflag,
                      struct FTW *ftwbuf) {
  (void)ftwbuf;
  if (typeflag != FTW_F) {
    return 0; // only regular files are indexed
  }

  const char *relpath = fpath + strlen(TEST_FIXTURE_DIR);
  while (*relpath == '/') {
    relpath++;
  }

  size_t out_size;
  unsigned char out_hash[SHA256_LEN];
  bool found = search_file(g_verify_root, relpath, &out_size, out_hash);
  cr_assert(found, "trie is missing file: %s", relpath);

  cr_assert_eq(out_size, (size_t)sb->st_size, "size mismatch for %s", relpath);

  unsigned char expected_hash[SHA256_LEN];
  cr_assert_eq(sha256_file(fpath, expected_hash), 0, "failed to hash %s", fpath);
  cr_assert_eq(memcmp(out_hash, expected_hash, SHA256_LEN), 0,
               "hash mismatch for %s", relpath);

  g_verify_checked++;
  return 0;
}

Test(trie_index, exhaustive_verify_against_filesystem) {
  g_verify_root = build_index(TEST_FIXTURE_DIR);
  cr_assert_not_null(g_verify_root);

  g_verify_checked = 0;
  int rc = nftw(TEST_FIXTURE_DIR, verify_cb, 16, FTW_PHYS);
  cr_assert_eq(rc, 0, "nftw() traversal failed");
  cr_assert(g_verify_checked > 0, "expected at least one file to be verified");

  free_subtree(g_verify_root);
}
