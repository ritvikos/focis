#include "node.h"
#include <stdalign.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/tree.h>

/* file only */
static uint8_t *node_hash(struct node *const node)
{
	return (uint8_t *)node - NODE_HASH_LEN;
}

/* Allocate [prefix][node][name\0][extra], set mode & name */
struct node *node_alloc(const size_t prefix_len, const mode_t mode,
			const char *const name, const size_t name_len,
			const size_t extra_len)
{
	struct node *node = NULL;

	uint8_t *const base = malloc(prefix_len + offsetof(struct node, name) +
				     name_len + 1U + extra_len);

	if (base) {
		node = (void *)&base[prefix_len];
		node->mode = mode;
		(void)memcpy(node->name, name, name_len);
		node->name[name_len] = '\0';
	}

	return node;
}

struct node *node_new_dir(const char *const name, const size_t name_len,
			  const struct node_args *const args)
{
	struct node_args *const _arg = (struct node_args *)args;
	struct node *const node =
		node_alloc(0U, _arg->st->st_mode, name, name_len, 0U);

	if (node) {
		RB_INIT(&node->children);
	}

	return node;
}

struct node *node_new_file(const char *const name, const size_t name_len,
			   const struct node_args *const args)
{
	const struct node_args_file *const _arg =
		(const struct node_args_file *)args;
	const struct stat *const st = _arg->base.st;

	struct node *const node =
		node_alloc(NODE_HASH_LEN, st->st_mode, name, name_len, 0U);

	if (node) {
		node->size = st->st_size;
		(void)memcpy(node_hash(node), _arg->hash, NODE_HASH_LEN);
	}

	return node;
}

struct node *node_new_link(const char *const name, const size_t name_len,
			   const struct node_args *const args)
{
	const struct node_args_link *const _arg =
		(const struct node_args_link *)args;
	const struct stat *const st = _arg->base.st;
	const size_t tlen = _arg->tlen + 1U;

	struct node *const node =
		node_alloc(0U, st->st_mode, name, name_len, _arg->tlen);

	if (node) {
		node->size = st->st_size;
		(void)memcpy(&node->name[name_len + 1U], _arg->target, tlen);
		node->name[name_len + tlen] = '\0';
	}

	return node;
}

// todo: if dir, free children
void node_free(struct node *node)
{
	if (S_ISREG(node->mode)) {
		free(node_hash(node));
	} else {
		free(node);
	}
}
