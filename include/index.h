#pragma once

#include "tree.h"

/*
 * Walk 'root_dir', compute a SHA-256 hash for every regular file, and build
 * an in-memory tree index (paths stored relative to 'root_dir').
 *
 * Returns the tree root on success (caller owns it and must eventually call
 * tree_free()), or NULL on failure (e.g. root_dir doesn't exist).
 */
struct tree_node *build_index(const char *root_dir);
