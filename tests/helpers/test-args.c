#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "test-args.h"
#include <criterion/criterion.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void testargs_usage(const char *prog, const char *opt, const char *env)
{
	fprintf(stderr,
		"%s: no path given\n"
		"usage: %s %s=PATH [criterion options]\n"
		"   or: %s=PATH %s [criterion options]\n",
		prog, prog, opt, env, prog);
}

int testargs_run(int argc, char *argv[], const char *opt, const char *env)
{
	const char *path = getenv(env);
	size_t optlen = strlen(opt);
	int kept = 1;

	for (int i = 1; i < argc; i++) {
		if (!strncmp(argv[i], opt, optlen) && argv[i][optlen] == '=') {
			path = argv[i] + optlen + 1;
		} else {
			argv[kept++] = argv[i];
		}
	}
	argv[kept] = NULL;

	struct criterion_test_set *tests = criterion_initialize();
	int ret = 0;

	if (criterion_handle_args(kept, argv, true)) {
		if (!path || !*path) {
			testargs_usage(argv[0], opt, env);
			criterion_finalize(tests);
			return 1;
		}

		setenv(env, path, 1);
		ret = !criterion_run_all_tests(tests);
	}

	criterion_finalize(tests);
	return ret;
}
