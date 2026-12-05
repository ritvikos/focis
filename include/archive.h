#ifndef ARCHIVE_H
#define ARCHIVE_H

#include <stdbool.h>
#include <stddef.h>

/*
 * We have a finite-set of archive/compression formats as-per-the OCI-spec,
 * so we can maintain a simple mapping, and recursively unpack from caller side.
 * See: https://specs.opencontainers.org/image-spec/layer/
 */
enum archive_format {
	ARCHIVE_FORMAT_TAR,
	ARCHIVE_FORMAT_GZIP,
	ARCHIVE_FORMAT_ZSTD,
	ARCHIVE_FORMAT_UNKNOWN
};

struct archive_ctx {
	enum archive_format archive;
	int (*unpack)(const char *src_path, const char *dst_path);
};

struct archive_handler {
	enum archive_format archive;
	bool (*match)(int fd);
	int (*unpack)(const char *src_path, const char *dst_path);
};

struct archive_ctx archive_open(const char *path);

int archive_unpack(const char *archive_path, const char *decompressed_path,
		   const char *extracted_path);

#endif /* ARCHIVE_H */
