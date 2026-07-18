#include "sha256.h"
#include <fcntl.h>
#include <openssl/evp.h>
#include <unistd.h>

int sha256_file(const char *path, unsigned char out[SHA256_LEN]) {
  int fd = open(path, O_RDONLY);   // see note below re: open_direct_fallback
  if (fd < 0) {
    return -1;
  }

  EVP_MD_CTX *mdctx = EVP_MD_CTX_new();
  if (!mdctx) {
    close(fd);
    return -1;
  }

  int ret = -1;
  unsigned char buf[65536];
  ssize_t nread;

  if (EVP_DigestInit_ex(mdctx, EVP_sha256(), NULL) != 1) {
    goto out;
  }

  while ((nread = read(fd, buf, sizeof(buf))) > 0) {
    if (EVP_DigestUpdate(mdctx, buf, (size_t)nread) != 1) {
      goto out;
    }
  }
  if (nread < 0) {
    goto out;
  }

  unsigned int outlen = 0;
  if (EVP_DigestFinal_ex(mdctx, out, &outlen) != 1) {
    goto out;
  }
  ret = 0;

out:
  EVP_MD_CTX_free(mdctx);
  close(fd);
  return ret;
}