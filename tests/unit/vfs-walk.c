#ifndef _GNU_SOURCE
#define _GNU_SOURCE

#include "walk.h"
#include <criterion/criterion.h>
#include <stdio.h>

#ifndef TEST_FIXTURE_DIR
#define TEST_FIXTURE_DIR "./parent"
#endif

static void vfswalk_cb(const struct vfswalk_entry *entry)
{
	printf("Visited: %s\n", entry->path);
}

Test(vfswalk, walk_print_entry)
{
	struct vfswalk_opts opts = {.follow_symlinks = false};
	vfswalk(TEST_FIXTURE_DIR, &opts, vfswalk_cb);
}

#endif /* _GNU_SOURCE */
