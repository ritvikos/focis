#include "hash.h"
#include <criterion/criterion.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static char directory[] = "/tmp/focis-hash-XXXXXX";
static int dirfd;

static void setup(void) {
  cr_assert_not_null(mkdtemp(directory));
  dirfd = open(directory, O_RDONLY | O_DIRECTORY);
  cr_assert_geq(dirfd, 0);
}

static void teardown(void) {
  cr_assert_eq(unlinkat(dirfd, "input", 0), 0);
  cr_assert_eq(close(dirfd), 0);
  cr_assert_eq(rmdir(directory), 0);
}

TestSuite(hash, .init = setup, .fini = teardown);

static void write_all(int fd, const unsigned char *data, size_t size) {
  while (size) {
    ssize_t written = write(fd, data, size);
    if (written < 0 && errno == EINTR) {
      continue;
    }
    cr_assert_gt(written, 0);
    data += (size_t)written;
    size -= (size_t)written;
  }
}

static void make_file(const unsigned char *data, size_t size) {
  int fd = openat(dirfd, "input", O_WRONLY | O_CREAT | O_EXCL, 0600);
  cr_assert_geq(fd, 0);
  write_all(fd, data, size);
  cr_assert_eq(close(fd), 0);
}

static void expect_hash(int basefd, const char *path, const char *expected) {
  unsigned char digest[SHA256_LEN];
  cr_assert_eq(sha_fd(basefd, path, digest), HASH_OK);
  char hex[SHA256_LEN * 2 + 1];
  for (size_t i = 0; i < SHA256_LEN; i++) {
    snprintf(hex + i * 2, 3, "%02x", (unsigned)digest[i]);
  }
  cr_assert_str_eq(hex, expected);
}

Test(hash, empty_file) {
  make_file(NULL, 0);
  expect_hash(dirfd, "input",
              "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
}

Test(hash, abc_and_absolute_path) {
  make_file((const unsigned char *)"abc", 3);
  const char *expected =
      "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
  expect_hash(dirfd, "input", expected);
  char path[sizeof directory + sizeof "/input"];
  snprintf(path, sizeof path, "%s/input", directory);
  expect_hash(AT_FDCWD, path, expected);
  cr_assert_geq(fcntl(dirfd, F_GETFD), 0, "sha_fd must not close caller's dirfd");
}

Test(hash, million_a_spans_read_buffers) {
  unsigned char data[1000];
  memset(data, 'a', sizeof data);
  int fd = openat(dirfd, "input", O_WRONLY | O_CREAT | O_EXCL, 0600);
  cr_assert_geq(fd, 0);
  for (unsigned i = 0; i < 1000; i++) {
    write_all(fd, data, sizeof data);
  }
  cr_assert_eq(close(fd), 0);
  expect_hash(dirfd, "input",
              "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
}

Test(hash, binary_input) {
  unsigned char data[256];
  for (unsigned i = 0; i < sizeof data; i++) {
    data[i] = (unsigned char)i;
  }
  make_file(data, sizeof data);
  expect_hash(dirfd, "input",
              "40aff2e9d2d8922e47afd4648e6967497158785fbd1da870e7110266bf944880");
}

Test(hash, missing_file_and_invalid_directory_fd) {
  make_file(NULL, 0);
  unsigned char digest[SHA256_LEN];
  cr_assert_eq(sha_fd(dirfd, "missing", digest), HASH_ERR_OPEN);
  cr_assert_eq(sha_fd(-1, "input", digest), HASH_ERR_OPEN);
}

Test(hash, directory_read_fails) {
  make_file(NULL, 0);
  unsigned char digest[SHA256_LEN];
  cr_assert_eq(sha_fd(dirfd, ".", digest), HASH_ERR_READ);
  expect_hash(dirfd, "input",
              "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
}
