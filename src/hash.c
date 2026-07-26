#include "hash.h"
#include <fcntl.h>
#include <openssl/evp.h>
#include <unistd.h>

int sha_fd(int dirfd, const char *name, unsigned char out[SHA256_LEN]) {
  int fd = openat(dirfd, name, O_RDONLY);
  if (fd < 0) {
    return HASH_ERR_OPEN;
  }

  EVP_MD_CTX *mdctx = EVP_MD_CTX_new();
  if (!mdctx) {
    close(fd);
    return HASH_ERR_INIT;
  }

  int ret = HASH_ERR_DIGEST;
  unsigned char buf[65536];
  ssize_t nread;

  if (EVP_DigestInit_ex(mdctx, EVP_sha256(), NULL) != 1) {
    ret = HASH_ERR_INIT;
    goto cleanup;
  }

  while ((nread = read(fd, buf, sizeof(buf))) > 0) {
    if (EVP_DigestUpdate(mdctx, buf, (size_t)nread) != 1) {
      ret = HASH_ERR_DIGEST;
      goto cleanup;
    }
  }
  if (nread < 0) {
    ret = HASH_ERR_READ;
    goto cleanup;
  }

  unsigned int outlen = 0;
  if (EVP_DigestFinal_ex(mdctx, out, &outlen) != 1) {
    ret = HASH_ERR_DIGEST;
    goto cleanup;
  }
  if (outlen != SHA256_LEN) {
    ret = HASH_ERR_SHORT;
    goto cleanup;
  }
  ret = HASH_OK;

cleanup:
  EVP_MD_CTX_free(mdctx);
  close(fd);
  return ret;
}