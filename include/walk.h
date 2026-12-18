#ifndef WALK_H
#define WALK_H

#include <limits.h>
#include <linux/limits.h>
#include <stdbool.h>
#include <stdlib.h>
#include <sys/stat.h>

#define MAX_DEPTH PATH_MAX
#define BUF_SIZE (1 << 16)

struct linux_dirent64 {
	unsigned long int d_ino;
	signed long int d_off;
	unsigned short d_reclen;
	unsigned char d_type;
	char d_name[];
};

struct vfswalk_entry {
	char *path;
	int dirfd;
	struct stat st;
};

struct vfswalk_opts {
	bool follow_symlinks;
};

struct pathbuf {
	char buf[MAX_DEPTH];
	size_t len;
};

struct stackframe {
	unsigned int top;
	struct pathbuf cwd; // contains current-working-directory path
	int dirfds[MAX_DEPTH]; // contains 'dirfd'
	char buf[BUF_SIZE]; // contains 'linux_dirent64' entries
};

/*
 * Walk the VFS from the given root path w/ BFS-based approach
 */
void vfswalk(const char *dir, const struct vfswalk_opts *opts,
	     void (*vfswalk_cb)(const struct vfswalk_entry *entry));

struct tarwalk_entry {
	const char *path;
	struct stat st;
};

/*
 * Walk the tar archive from the given archive path
 */
int tarwalk(const char *archive_path,
	    int (*tarwalk_cb)(const struct tarwalk_entry *const entry));

#endif /* WALK_H */
