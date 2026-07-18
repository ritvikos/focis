#pragma once

#include <stdbool.h>
#include <pthread.h>
#include <stddef.h>

#define SHA256_LEN 32
#define NUM_BUCKETS 16

struct TrieNode {
    char *name;
    char *full_path;
    bool is_file;
    struct TrieNode *next_in_bucket;

    union {
        struct {
            struct TrieNode *buckets[NUM_BUCKETS];
            pthread_mutex_t lock;
        } dir;
        struct {
            size_t size;
            unsigned char hash[SHA256_LEN];
        } file;
    } content;
};

struct TrieNode* create_dir_node(const char *name);
struct TrieNode* create_file_node(const char *name, size_t size, const unsigned char *hash);
unsigned long hash_djb2(unsigned char *str);
struct TrieNode* insert_in_trie(struct TrieNode *global_root, struct TrieNode *node_to_insert);
bool delete_path(struct TrieNode *global_root, const char *path);
void free_subtree(struct TrieNode *node);
bool update_file_content(struct TrieNode *global_root, const char *file_path, size_t new_size, const unsigned char *new_hash);
struct TrieNode* unlink_path(struct TrieNode *global_root, const char *old_path);
bool search_file(struct TrieNode *global_root, const char *file_path, size_t *out_size, unsigned char *out_hash);
