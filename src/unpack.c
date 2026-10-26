#include "util.h"
#include "zlib.h"
#include <fcntl.h>
#include <stdio.h>
#include <unistd.h>

int unpack_gzip(const char *src_path, const char *dst_path) {
  printf("source path: %s\n", src_path);
  printf("destination path: %s\n", dst_path);

  int fd = open_direct_fallback(src_path);
  if (fd < 0) {
    printf("Failed to open file: %s\n", src_path);
    return -1;
  }

  gzFile gzf = gzdopen(fd, "rb");
  if (!gzf) {
    printf("Failed to open gz stream for file: %s\n", src_path);
    close(fd);
    return -1;
  }

  FILE *out_file = fopen(dst_path, "wb");
  if (!out_file) {
    gzclose(gzf);
    return -1;
  }

  char *buffer[8192];
  unsigned long bytes_read;

  while ((bytes_read = gzread(gzf, buffer, sizeof(buffer))) > 0) {
    if (fwrite(buffer, 1, bytes_read, out_file) != bytes_read) {
      fclose(out_file);
      gzclose(gzf);
      return -1;
    }
  }

  if (bytes_read < 0) {
    fclose(out_file);
    gzclose(gzf);
    return -1;
  }

  fclose(out_file);
  gzclose(gzf);
  return 0;
}

int unpack_tar(const char *src_path, const char *dst_path) {
  printf("source path: %s\n", src_path);
  printf("destination path: %s\n", dst_path);

  //
  return 0;
}
