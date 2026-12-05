#ifndef UNPACK_H
#define UNPACK_H

int unpack_gzip(const char *src_path, const char *dst_dir);
int unpack_tar(const char *src_path, const char *dst_path);

#endif /* UNPACK_H */
