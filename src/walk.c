#include "walk.h"
#include <archive.h>
#include <archive_entry.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/syscall.h>
#include <unistd.h>

static bool pathbuf_append(struct pathbuf *pb, const char *name)
{
	size_t namelen = strlen(name);
	if (pb->len + 1 + namelen + 1 > sizeof(pb->buf)) {
		return false;
	}
	pb->buf[pb->len] = '/';
	memcpy(pb->buf + pb->len + 1, name, namelen + 1);
	pb->len += namelen + 1;
	return true;
}

static void pathbuf_truncate(struct pathbuf *pb, size_t saved_len)
{
	pb->buf[saved_len] = '\0';
	pb->len = saved_len;
}

static void pathbuf_set(struct pathbuf *pb, const char *path,
			unsigned long path_len)
{
	memcpy(pb->buf, path, path_len);
	pb->buf[path_len] = '\0';
	pb->len = path_len;
}

static bool stackframe_push(struct stackframe *stack, int dirfd)
{
	if (stack->top >= MAX_DEPTH) {
		return false;
	}
	stack->dirfds[stack->top++] = dirfd;
	return true;
}

static int stackframe_pop(struct stackframe *stack)
{
	if (stack->top == 0) {
		return -1;
	}
	return stack->dirfds[--stack->top];
}

void vfswalk(const char *dir, const struct vfswalk_opts *opts,
	     void (*vfswalk_cb)(const struct vfswalk_entry *entry))
{
	int dirfd = open(dir, O_RDONLY | O_DIRECTORY);
	if (dirfd < 0) {
		perror("unable to open <root-dir>");
		return;
	}

	struct stackframe stack = {
		.buf = "\0",
		.cwd =
			{
				.buf = "\0",
				.len = 0,
			},
		.dirfds = {0},
		.top = 0,
	};
	stackframe_push(&stack, dirfd);

	while (stack.top > 0) {
		int cur_dirfd = stackframe_pop(&stack);

		char proclnk[256];
		snprintf(proclnk, sizeof(proclnk), "/proc/self/fd/%d",
			 cur_dirfd);

		char tmp[PATH_MAX];
		long len = readlink(proclnk, tmp, sizeof(tmp) - 1);
		if (len != -1) {
			pathbuf_set(&stack.cwd, tmp, (unsigned long)len);
		}

		for (;;) {
			long nread = syscall(SYS_getdents64, cur_dirfd,
					     stack.buf, sizeof(stack.buf));
			if (nread <= 0) {
				break;
			}

			long pos = 0;
			while (pos < nread) {
				struct linux_dirent64 *entry =
					(struct linux_dirent64 *)(stack.buf +
								  pos);
				pos += entry->d_reclen;

				const char *name = entry->d_name;
				if (name[0] == '.' &&
				    (name[1] == '\0' ||
				     (name[1] == '.' && name[2] == '\0'))) {
					continue;
				}

				struct stat st;
				int stat_flags = opts->follow_symlinks
							 ? 0
							 : AT_SYMLINK_NOFOLLOW;
				if (fstatat(cur_dirfd, name, &st, stat_flags)) {
					continue;
				}

				size_t saved = stack.cwd.len;
				if (!pathbuf_append(&stack.cwd,
						    entry->d_name)) {
					continue;
				}

				struct vfswalk_entry walk_entry = {
					.path = stack.cwd.buf,
					.dirfd = cur_dirfd,
					.st = st,
				};
				vfswalk_cb(&walk_entry);

				pathbuf_truncate(&stack.cwd, saved);

				if (S_ISDIR(st.st_mode)) {
					int childfd =
						openat(cur_dirfd, name,
						       O_RDONLY | O_DIRECTORY);

					if (childfd < 0) {
						continue;
					}

					if (!stackframe_push(&stack, childfd)) {
						close(childfd);
						continue;
					}
				}
			}
		}
		close(cur_dirfd);
	}
}

static bool tar_status_ok(int status)
{
	return status == ARCHIVE_OK || status == ARCHIVE_WARN;
}

int tarwalk(const char *archive_path,
	    int (*tarwalk_cb)(const struct tarwalk_entry *const entry))
{
	int fd = open(archive_path, O_RDONLY);
	if (fd < 0) {
		return errno > 0 ? errno : EIO;
	}

	struct archive *archive = archive_read_new();
	if (!archive) {
		close(fd);
		return ENOMEM;
	}

	archive_read_support_filter_gzip(archive);
	archive_read_support_filter_zstd(archive);
	archive_read_support_format_tar(archive);

	int ret = 0;
	struct archive_entry *entry;

	int status = archive_read_open_fd(archive, fd, 1 << 16);
	while (tar_status_ok(status)) {
		status = archive_read_next_header(archive, &entry);
		if (!tar_status_ok(status)) {
			break;
		}

		struct tarwalk_entry tar_entry = {
			.path = archive_entry_pathname(entry),
			.st = *archive_entry_stat(entry),
		};

		ret = tarwalk_cb(&tar_entry);
		if (ret) {
			break;
		}
	}

	if (!ret && status != ARCHIVE_EOF) {
		ret = archive_errno(archive);
		ret = ret > 0 ? ret : EIO;
	}

	archive_read_free(archive);
	close(fd);
	return ret;
}
