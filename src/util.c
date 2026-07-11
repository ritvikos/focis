#include "util.h"
#include <errno.h>
#include <fcntl.h>

#ifndef O_DIRECT
#define O_DIRECT 0
#endif

int open_direct_fallback(const char *src_path) {
  int fd = open(src_path, O_RDONLY | O_DIRECT);

  if (fd < 0 && errno == EINVAL && O_DIRECT != 0) {
    fd = open(src_path, O_RDONLY);
  }

  return fd;
}
