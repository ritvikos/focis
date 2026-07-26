#pragma once

#include <stdbool.h>
#include <pthread.h>
#include <stddef.h>
#include <stdint.h>

#define SHA256_LEN 32
#define NUM_BUCKETS 16

struct DirContent {
    struct tree_node *children[NUM_BUCKETS];
    pthread_mutex_t lock;
};

struct tree_node {
    // Low bit of `name` is a tag: 1 => file, 0 => directory.
    // Never dereference `name` directly; go through tree_name()/tree_is_file().
    char *name;
    struct tree_node *sibling;

    union {
        struct DirContent *dir;
        struct {
            size_t size;
            unsigned char hash[SHA256_LEN];
        } file;
    } as;
};

#define TREE_TAG_FILE ((uintptr_t)0x1)

static inline bool tree_is_file(const struct tree_node *node) {
    return ((uintptr_t)node->name & TREE_TAG_FILE) != 0;
}

static inline char *tree_name(const struct tree_node *node) {
    return (char *)((uintptr_t)node->name & ~TREE_TAG_FILE);
}

static inline void tree_set_name(struct tree_node *node, char *name, bool is_file) {
    node->name = (char *)((uintptr_t)name | (is_file ? TREE_TAG_FILE : (uintptr_t)0));
}

struct tree_node* tree_create_dir(const char *name);
struct tree_node* tree_create_file(const char *name, size_t size, const unsigned char *hash);
unsigned long tree_hash_djb2(unsigned char *str);
struct tree_node* tree_insert(struct tree_node *global_root, struct tree_node *node_to_insert, const char *full_path);
bool tree_delete(struct tree_node *global_root, const char *path);
void tree_free(struct tree_node *node);
bool tree_update(struct tree_node *global_root, const char *file_path, size_t new_size, const unsigned char *new_hash);
struct tree_node* tree_unlink(struct tree_node *global_root, const char *old_path);
bool tree_search(struct tree_node *global_root, const char *file_path, size_t *out_size, unsigned char *out_hash);
