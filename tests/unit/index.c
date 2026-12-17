#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "index.h"
#include "test-args.h"
#include "walk.h"
#include <assert.h>
#include <criterion/criterion.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#define TEST_INDEX_OPT "--path"
#define TEST_INDEX_ENV "FOCIS_TEST_PATH"

struct index *idx = NULL;

static void vfswalk_cb(const struct vfswalk_entry *entry)
{
	if (S_ISDIR(entry->st.st_mode)) {
		cr_assert_eq(index_insert_dir(idx, entry->path, &entry->st), 0,
			     "insert_dir failed: %s", entry->path);
	} else if (S_ISREG(entry->st.st_mode)) {
		uint8_t hash[INDEX_HASH_LEN] = {0};
		cr_assert_eq(
			index_insert_file(idx, entry->path, &entry->st, hash),
			0, "insert_file failed: %s", entry->path);
	}
}

Test(index, create)
{
	const char *dir = getenv(TEST_INDEX_ENV);

	cr_assert_eq(index_new(&idx), 0, "index_new failed");
	cr_assert_not_null(idx);
	cr_assert_eq(access(dir, F_OK), 0, "tree missing: %s", dir);

	struct vfswalk_opts opts = {.follow_symlinks = true};
	vfswalk(dir, &opts, vfswalk_cb);

	// int32_t index_remove_result = index_remove(idx, "<rel-path>");
	// printf("index_remove result: %d\n", index_remove_result);

	// index_print(idx, "");
}

int main(int argc, char *argv[])
{
	return testargs_run(argc, argv, TEST_INDEX_OPT, TEST_INDEX_ENV);
}
