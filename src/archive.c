#include "archive.h"
#include "unpack.h"
#include "util.h"
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define MAX_MAGIC_LEN 8
#define ARRAY_SIZE(arr) (sizeof(arr) / sizeof((arr)[0]))

static bool match_gzip(int fd) {
  uint8_t buf[2];
  if (pread(fd, buf, sizeof(buf), 0) != sizeof(buf)) {
    return false;
  }
  return buf[0] == 0x1F && buf[1] == 0x8B;
}

static bool match_tar(int fd) {
  uint8_t buf[5];
  if (pread(fd, buf, sizeof(buf), 257) != sizeof(buf)) {
    return false;
  }
  return memcmp(buf, "ustar", 5) == 0;
}

static const struct archive_handler handlers[] = {
    {ARCHIVE_FORMAT_GZIP, match_gzip, unpack_gzip},
    {ARCHIVE_FORMAT_TAR, match_tar, unpack_tar},
};

// precondition: the format must be valid.
// currently, it'll try to unpack invalid formats such as 'gzip.tar'.
static int archive_unpack_recursive(const char *path, const char *unpack_dir) {
  struct stat path_stat;
  if (stat(path, &path_stat) != 0) {
    printf("Failed to stat path: %s\n", path);
    return 1;
  }

  if (S_ISDIR(path_stat.st_mode))
    return 0;

  struct archive_ctx ctx = archive_open(path);
  if (ctx.archive == ARCHIVE_FORMAT_UNKNOWN || !ctx.unpack) {
    printf("Unsupported archive format for file: %s\n", path);
    return 1;
  }

  const char *outp = NULL;

  switch (ctx.archive) {
  case ARCHIVE_FORMAT_GZIP:
    outp = "decompressed-gzip";
    break;
  case ARCHIVE_FORMAT_TAR:
    outp = "extracted-tar";
    break;
  default:
    printf("Unsupported archive format for file: %s\n", path);
    return 1;
  }

  char *unpacked_path = NULL;
  if (asprintf(&unpacked_path, "%s/%s", unpack_dir, outp) < 0) {
    printf("Failed to allocate memory for unpacked path\n");
    return 1;
  }

  printf("Unpacking file: %s to %s\n", path, unpacked_path);

  if (ctx.unpack(path, unpacked_path) != 0) {
    printf("Failed to unpack file: %s\n", path);
    free(unpacked_path);
    return 1;
  }

  int result = archive_unpack_recursive(unpacked_path, unpack_dir);
  free(unpacked_path);
  return result;
}

struct archive_ctx archive_open(const char *src_path) {
  int fd = open_direct_fallback(src_path);
  if (fd < 0) {
    return (struct archive_ctx){0};
  }

  struct archive_ctx ctx = {ARCHIVE_FORMAT_UNKNOWN, NULL};

  for (size_t i = 0; i < ARRAY_SIZE(handlers); i++) {
    if (handlers[i].match(fd)) {
      printf("Detected archive format: %d\n", handlers[i].archive);
      ctx.archive = handlers[i].archive;
      ctx.unpack = handlers[i].unpack;
      break;
    }
  }

  close(fd);
  return ctx;
}

int archive_unpack(const char *archive_path, const char *decompressed_path,
                   const char *extracted_dir) {
  // TODO:
  // - archive_path exists as regular-file
  // - 'decompressed_dir' and 'extracted_dir' exist as dirs

  if (archive_unpack_recursive(archive_path, extracted_dir) != 0) {
    printf("Failed to unpack archive: %s\n", archive_path);
    return 1;
  }
  return 0;
}
