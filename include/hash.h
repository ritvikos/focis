#pragma once

#define SHA256_LEN 32

enum hash_status {
  HASH_OK = 0,
  HASH_ERR_OPEN,   // openat() failed
  HASH_ERR_INIT,   // EVP context alloc / DigestInit failed
  HASH_ERR_READ,   // read() failed mid-stream
  HASH_ERR_DIGEST, // DigestUpdate / DigestFinal failed
  HASH_ERR_SHORT,  // produced digest length != SHA256_LEN
};

int sha_fd(int dirfd, const char *name, unsigned char out[SHA256_LEN]);