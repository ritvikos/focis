#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "index.h"
#include "walk.h"
#include <assert.h>
#include <criterion/criterion.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef TEST_FIXTURE_DIR
#define TEST_FIXTURE_DIR "./parent"
#endif

struct index *p_index = NULL;

static void vfswalk_cb(const struct vfswalk_entry *entry)
{
	if (S_ISDIR(entry->st.st_mode)) {
		cr_assert_eq(index_insert_dir(p_index, entry->path, &entry->st),
			     0, "insert_dir failed: %s", entry->path);
	} else if (S_ISREG(entry->st.st_mode)) {
		uint8_t hash[INDEX_HASH_LEN] = {0};
		cr_assert_eq(index_insert_file(p_index, entry->path, &entry->st,
					       hash),
			     0, "insert_file failed: %s", entry->path);
	}
}

Test(index, file_index)
{
	cr_assert_eq(index_new(&p_index), 0, "index_new failed");
	cr_assert_not_null(p_index);
	cr_assert_eq(access(TEST_FIXTURE_DIR, F_OK), 0, "fixture missing: %s",
		     TEST_FIXTURE_DIR);

	struct vfswalk_opts opts = {.follow_symlinks = true};
	vfswalk(TEST_FIXTURE_DIR, &opts, vfswalk_cb);

	// index_print(p_index, TEST_FIXTURE_DIR);
}
