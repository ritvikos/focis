#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "test-args.h"
#include "walk.h"
#include <criterion/criterion.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#define TEST_VFS_OPT "--path"
#define TEST_VFS_ENV "FOCIS_TEST_PATH"

static void vfswalk_cb(const struct vfswalk_entry *entry)
{
	printf("visited: %s\n", entry->path);
}

Test(vfswalk, walk_print_entry)
{
	struct vfswalk_opts opts = {.follow_symlinks = false};
	const char *dir = getenv(TEST_VFS_ENV);

	cr_assert_eq(access(dir, F_OK), 0, "tree missing: %s", dir);

	vfswalk(dir, &opts, vfswalk_cb);
}

int main(int argc, char *argv[])
{
	return testargs_run(argc, argv, TEST_VFS_OPT, TEST_VFS_ENV);
}
