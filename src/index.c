#include "index.h"
#include "node.h"
#include <assert.h>
#include <cwalk.h>
#include <errno.h>
#include <limits.h>
#include <stdalign.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/tree.h>

struct index {
	struct node_tree root;
};

int32_t index_new(struct index **const index)
{
	if (!index || *index) {
		return EINVAL;
	}

	struct index *_index = malloc(sizeof(struct index));
	if (!_index) {
		return ENOMEM;
	}

	RB_INIT(&_index->root);
	*index = _index;
	return 0;
}

union node_key {
	struct node node;
	char raw[sizeof(struct node) + NAME_MAX + 1U];
};

// nit: relevant fn name
typedef struct node *node_leaf_fn(const char *const name, const size_t len,
				  const struct node_args *const args);

static struct node *node_upsert(struct node_tree *const node_root,
				union node_key *const key,
				const struct cwk_segment *const segment,
				node_leaf_fn *const leaf_node,
				const struct node_args *const node_args)
{
	assert(cwk_path_get_segment_type(segment) == CWK_NORMAL);
	assert(segment->size <= NAME_MAX);

	(void)memcpy(key->node.name, segment->begin, segment->size);
	key->node.name[segment->size] = '\0';

	struct node *node_current = RB_FIND(node_tree, node_root, &key->node);
	if (!node_current &&
	    (node_current =
		     leaf_node(key->node.name, segment->size, node_args))) {
		// TODO: handle error
		RB_INSERT(node_tree, node_root, node_current);
	}

	return node_current;
}

static int32_t index_insert(struct index *const index, const char *const path,
			    node_leaf_fn *const leaf_node_fn,
			    const struct node_args *const args)
{
	struct cwk_segment segment = {0};
	if (!cwk_path_get_first_segment(path, &segment)) {
		return EINVAL;
	}

	struct node *node_current = NULL;
	struct node_tree *node_root = &index->root;
	union node_key key = {0};

	do {
		node_current = node_upsert(node_root, &key, &segment,
					   leaf_node_fn, args);
		if (!node_current) {
			return ENOMEM;
		}

		node_root = &node_current->children;
	} while (cwk_path_get_next_segment(&segment));

	return 0;
}

int32_t index_insert_dir(struct index *const index, const char *const path,
			 const struct stat *const st)
{
	if (!index | !path | !st) {
		return EINVAL;
	}

	const struct node_args args = {.st = st};
	return index_insert(index, path, node_new_dir, &args);
}

int32_t index_insert_file(struct index *const index, const char *const path,
			  const struct stat *const st,
			  const uint8_t hash[INDEX_HASH_LEN])
{
	if (!index | !path | !st | !hash) {
		return EINVAL;
	}

	const struct node_args_file args = {.base = {.st = st}, .hash = hash};
	return index_insert(index, path, node_new_file, &args.base);
}

int32_t index_insert_link(struct index *const index, const char *const path,
			  const struct stat *const st, const char *const target,
			  const size_t tlen)
{
	if (!index | !path | !st | !target) {
		return EINVAL;
	}

	const struct node_args_link args = {
		.base = {.st = st}, .target = target, .tlen = tlen};
	return index_insert(index, path, node_new_link, &args.base);
}
