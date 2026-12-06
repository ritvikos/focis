#ifndef FOCIS_INDEX_H
#define FOCIS_INDEX_H

#include <stddef.h>
#include <stdint.h>
#include <sys/stat.h>

#define INDEX_HASH_LEN (16U)
#define INDEX_NAME_LEN (255U)

struct index;

int32_t index_new(struct index **const pindex);

int32_t index_insert_dir(struct index *const index, const char *const path,
			 const struct stat *const st);

int32_t index_insert_file(struct index *const index, const char *const path,
			  const struct stat *const st,
			  const uint8_t hash[INDEX_HASH_LEN]);

int32_t index_insert_link(struct index *const index, const char *const path,
			  const struct stat *const st, const char *const target,
			  const size_t tlen);

// TODO: roughly implemented locally, cleanup, push upstream
void index_print(struct index *const index, const char *const path);

// TODO
int32_t index_readlink(struct index *const index, const char *const path,
		       char *const buf, size_t const buf_size);

// TODO
int32_t index_remove(struct index *const index, const char *const path);

// TODO
int32_t index_remove_tree(struct index *const index, const char *const path);

// TODO
void index_free(struct index **const pindex);

#endif /* INDEX_H */
