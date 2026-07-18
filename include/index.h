#pragma once

#include "trie.h"

/*
 * Walk 'root_dir', compute a SHA-256 hash for every regular file, and build
 * an in-memory Trie index (paths stored relative to 'root_dir').
 *
 * Returns the trie root on success (caller owns it and must eventually call
 * free_subtree()), or NULL on failure (e.g. root_dir doesn't exist).
 */
struct TrieNode *build_index(const char *root_dir);
