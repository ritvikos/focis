#ifndef FOCIS_NODE_H
#define FOCIS_NODE_H

#include "index.h"
#include <stdalign.h>
#include <string.h>
#include <sys/tree.h>
#include <sys/types.h>
#include <unistd.h>

#define NODE_HASH_LEN INDEX_HASH_LEN

struct node;
RB_HEAD(node_tree, node);

/*
 * file: [hash][entry][size][mode][name\0]
 * dir:        [entry][kids][mode][name\0]
 * link:       [entry][tlen][mode][name\0][target\0]
 *             |----- struct node * -----|
 */
struct node {
	RB_ENTRY(node) entry;
	union {
		struct node_tree children; // S_ISDIR
		off_t size; // S_ISREG || S_ISLNK
	};
	mode_t mode;
	char name[];
};

_Static_assert(NODE_HASH_LEN % alignof(struct node) == 0,
	       "hash must be struct node aligned");

static int node_cmp(const struct node *const a, const struct node *const b)
{
	return strcmp(a->name, b->name);
}

RB_GENERATE_STATIC(node_tree, node, entry, node_cmp);

struct node *node_alloc(const size_t prefix_len, const mode_t mode,
			const char *const name, const size_t name_len,
			const size_t extra_len);

struct node_args {
	const struct stat *st;
};

struct node *node_new_dir(const char *const name, const size_t name_len,
			  const struct node_args *const args);

struct node_args_file {
	struct node_args base;
	const uint8_t *hash;
};

struct node *node_new_file(const char *const name, const size_t name_len,
			   const struct node_args *const args);

struct node_args_link {
	struct node_args base;
	const char *target;
	size_t tlen;
};

struct node *node_new_link(const char *const name, const size_t name_len,
			   const struct node_args *const args);

void node_free(struct node *node);

#endif /* NODE_H */
