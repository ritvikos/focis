#ifndef FOCIS_TEST_ARGS_H
#define FOCIS_TEST_ARGS_H

/*
 * Run the test set w/ a path, passed as argument command line
 * 'opt' is the option to look for; example command: "--vfs=PATH".
 */
int testargs_run(int argc, char *argv[], const char *opt, const char *env);

#endif /* FOCIS_TEST_ARGS_H */
