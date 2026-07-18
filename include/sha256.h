#pragma once

#define SHA256_LEN 32

int sha256_file(const char *path, unsigned char out[SHA256_LEN]);