#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "test-args.h"
#include "walk.h"
#include <criterion/criterion.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TEST_TAR_OPT "--path"
#define TEST_TAR_ENV "FOCIS_TEST_PATH"

static int tarwalk_cb(const struct tarwalk_entry *const entry)
{
	printf("visited: %s\n", entry->path);
	return 0;
}

Test(tarwalk, tarwalk_print_entry)
{
	const char *archive_path = getenv(TEST_TAR_ENV);
	int ret = tarwalk(archive_path, tarwalk_cb);
	cr_assert_eq(ret, 0, "tarwalk(%s): %s", archive_path, strerror(ret));
}

int main(int argc, char *argv[])
{
	return testargs_run(argc, argv, TEST_TAR_OPT, TEST_TAR_ENV);
}
