#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "trie.h"


struct TrieNode* create_dir_node(const char *name){
    struct TrieNode * node=calloc(1,sizeof(struct TrieNode));
    node->name=strdup(name);
    node->is_file=false;
    pthread_mutex_init(&node->content.dir.lock, NULL);
    return node;
}

struct TrieNode* create_file_node(const char *name, size_t size, const unsigned char * hash ){
    struct TrieNode * node=calloc(1,sizeof(struct TrieNode));
    node->name=strdup(name);
    node->is_file=true;
    node->content.file.size=size;
    if (hash != NULL) {
        memcpy(node->content.file.hash, hash, SHA256_LEN);
    }
    return node;
}
// djb2 hashing algorithm
unsigned long hash_djb2(unsigned char *str) {
    unsigned long hash = 5381;
    unsigned char c;

    while ((c = *str++)) {
        // hash * 33 + c
        hash = ((hash << 5) + hash) + c;
    }

    return hash;
}

struct TrieNode* insert_in_trie(struct TrieNode* global_root , struct TrieNode *node_to_insert){
    char path_copy[4096];  // linux/limits.h -> path_max  
    strncpy(path_copy, node_to_insert->full_path, sizeof(path_copy) - 1); //strcpy 
    path_copy[sizeof(path_copy) - 1] = '\0';
    char *saveptr;
    char *token = strtok_r(path_copy, "/", &saveptr);

    struct TrieNode* current_node=global_root;
    pthread_mutex_lock(&current_node->content.dir.lock);

    while (token!=NULL){
        char *next_token=strtok_r(NULL, "/", &saveptr);
        bool is_last=(next_token==NULL);
        unsigned long hash_value=hash_djb2((unsigned char*)token);
        int bucket_index=(int)(hash_value%NUM_BUCKETS);

        struct TrieNode*child=current_node->content.dir.buckets[bucket_index];
        struct TrieNode*prev=NULL;
        bool found=false;
        while(child !=NULL){
            if(strcmp(child->name, token)==0){
                found=true;
                break;
            }
            prev=child;
            child=child->next_in_bucket;
        }

        if(is_last){
            if(!found){
                if(prev==NULL){
                    current_node->content.dir.buckets[bucket_index]=node_to_insert;
                }else{
                    prev->next_in_bucket=node_to_insert;
                }
            }
            else{
                free(node_to_insert->name);
                free(node_to_insert->full_path);
                free(node_to_insert);
            }
            pthread_mutex_unlock(&current_node->content.dir.lock);
            return global_root;
        }
        
        if(!found){
            child=create_dir_node(token);
            if (prev == NULL) {
                current_node->content.dir.buckets[bucket_index]=child;
            } else {
                prev->next_in_bucket=child;
            }
        }
        pthread_mutex_lock(&child->content.dir.lock);
        pthread_mutex_unlock(&current_node->content.dir.lock);
        current_node=child;
        token=next_token;
        
    }
    return global_root;
}

void free_subtree(struct TrieNode *node) {
    if (node == NULL) return;
    
    if (!node->is_file) {
        for (int i = 0; i < NUM_BUCKETS; i++) {
            struct TrieNode *current = node->content.dir.buckets[i];
            
            while (current != NULL) {
                struct TrieNode *next = current->next_in_bucket;
                // Disconnect to prevent accidental cross-bucket deletions
                current->next_in_bucket = NULL; 
                free_subtree(current);
                current = next;
            }
        }
        // Destroy the OS lock
        pthread_mutex_destroy(&node->content.dir.lock);
    }
    
    if (node->name != NULL) {
        free(node->name);
    }

    if (node->full_path != NULL) {
        free(node->full_path);
    }
    free(node);
}


bool delete_path(struct TrieNode *global_root, const char *target_path) {
    char path_copy[4096];
    strncpy(path_copy, target_path, sizeof(path_copy) - 1);
    path_copy[sizeof(path_copy) - 1] = '\0';
    
    char *saveptr;
    char *token = strtok_r(path_copy, "/", &saveptr);
    
    struct TrieNode *current = global_root;
    pthread_mutex_lock(&current->content.dir.lock);
    
    while (token != NULL) {
        char *next_token = strtok_r(NULL, "/", &saveptr);
        bool is_last = (next_token == NULL);
        
        unsigned long h = hash_djb2((unsigned char *)token);
        int bucket_idx = (int)(h % NUM_BUCKETS);
        
        struct TrieNode *child = current->content.dir.buckets[bucket_idx];
        struct TrieNode *prev = NULL;
        
        while (child != NULL) {
            if (strcmp(child->name, token) == 0) {
                break;
            }
            prev = child;
            child = child->next_in_bucket;
        }
        
        if (child == NULL) {
            pthread_mutex_unlock(&current->content.dir.lock);
            return false; // Path does not exist
        }
        
        if (is_last) {
           
            // If deleting a directory, lock it first to wait for active threads to leave
            if (!child->is_file) {
                pthread_mutex_lock(&child->content.dir.lock);
            }
            
            // Unlink it from the parent hash bucket
            if (prev == NULL) {
                current->content.dir.buckets[bucket_idx] = child->next_in_bucket;
            } else {
                prev->next_in_bucket = child->next_in_bucket;
            }
            
            // Disconnect the target  own bucket chain so we don't drag neighbors down
            child->next_in_bucket = NULL;
            
            // Unlock target (if directory) and parent
            if (!child->is_file) {
                pthread_mutex_unlock(&child->content.dir.lock);
            }
            pthread_mutex_unlock(&current->content.dir.lock);
            
            // Destroy the isolated node (and its contents if it was a folder)
            free_subtree(child);
            return true;
        }
        
        if (child->is_file) {
            // Invalid path traversal
            pthread_mutex_unlock(&current->content.dir.lock);
            return false; 
        }
        
        // Hand-over-hand locking
        pthread_mutex_lock(&child->content.dir.lock);
        pthread_mutex_unlock(&current->content.dir.lock);
        
        current = child;
        token = next_token;
    }
    
    pthread_mutex_unlock(&current->content.dir.lock);
    return false;
}


bool update_file_content(struct TrieNode *global_root, const char *file_path, size_t new_size, const unsigned char *new_hash) {
    char path_copy[4096];
    strncpy(path_copy, file_path, sizeof(path_copy) - 1);
    path_copy[sizeof(path_copy) - 1] = '\0';
    
    char *saveptr;
    char *token = strtok_r(path_copy, "/", &saveptr);
    
    struct TrieNode *current = global_root;
    pthread_mutex_lock(&current->content.dir.lock);
    
    while (token != NULL) {
        char *next_token = strtok_r(NULL, "/", &saveptr);
        bool is_last = (next_token == NULL);
        
        unsigned long h = hash_djb2((unsigned char *)token);
        int bucket_idx = (int)(h % NUM_BUCKETS);
        
        struct TrieNode *child = current->content.dir.buckets[bucket_idx];
        
        while (child != NULL) {
            if (strcmp(child->name, token) == 0) break;
            child = child->next_in_bucket;
        }
        
        if (child == NULL) {
            pthread_mutex_unlock(&current->content.dir.lock);
            return false; // File doesn't exist
        }
        
        if (is_last) {
            if (!child->is_file) {
                pthread_mutex_unlock(&current->content.dir.lock);
                return false; // Cannot update content of a directory
            }
            
            child->content.file.size = new_size;
            memcpy(child->content.file.hash, new_hash, SHA256_LEN);
            
            pthread_mutex_unlock(&current->content.dir.lock);
            return true;
        }
        
        // Hand-over-hand locking
        pthread_mutex_lock(&child->content.dir.lock);
        pthread_mutex_unlock(&current->content.dir.lock);
        
        current = child;
        token = next_token;
    }
    
    pthread_mutex_unlock(&current->content.dir.lock);
    return false;
}

// Returns the disconnected node, or NULL if not found
struct TrieNode* unlink_path(struct TrieNode *global_root, const char *old_path) {
    char path_copy[4096];
    strncpy(path_copy, old_path, sizeof(path_copy) - 1);
    path_copy[sizeof(path_copy) - 1] = '\0';
    
    char *saveptr;
    char *token = strtok_r(path_copy, "/", &saveptr);
    
    struct TrieNode *current = global_root;
    pthread_mutex_lock(&current->content.dir.lock);
    
    while (token != NULL) {
        char *next_token = strtok_r(NULL, "/", &saveptr);
        bool is_last = (next_token == NULL);
        
        unsigned long h = hash_djb2((unsigned char *)token);
        int bucket_idx = (int)(h % NUM_BUCKETS);
        
        struct TrieNode *child = current->content.dir.buckets[bucket_idx];
        struct TrieNode *prev = NULL;
        
        while (child != NULL) {
            if (strcmp(child->name, token) == 0) break;
            prev = child;
            child = child->next_in_bucket;
        }
        
        if (child == NULL) {
            pthread_mutex_unlock(&current->content.dir.lock);
            return NULL; 
        }
        
        if (is_last) {
            // Unlink from the hash bucket
            if (prev == NULL) {
                current->content.dir.buckets[bucket_idx] = child->next_in_bucket;
            } else {
                prev->next_in_bucket = child->next_in_bucket;
            }
            
            // Sever the node's ties to the bucket chain
            child->next_in_bucket = NULL; 
            
            pthread_mutex_unlock(&current->content.dir.lock);
            return child; // Return the isolated node!
        }
        
        pthread_mutex_lock(&child->content.dir.lock);
        pthread_mutex_unlock(&current->content.dir.lock);
        
        current = child;
        token = next_token;
    }
    
    pthread_mutex_unlock(&current->content.dir.lock);
    return NULL;
}

bool search_file(struct TrieNode *global_root, const char *search_path, size_t *out_size, unsigned char *out_hash) {
    char path_copy[4096];
    strncpy(path_copy, search_path, sizeof(path_copy) - 1);
    path_copy[sizeof(path_copy) - 1] = '\0';
    
    char *saveptr;
    char *token = strtok_r(path_copy, "/", &saveptr);
    
    struct TrieNode *current = global_root;
    pthread_mutex_lock(&current->content.dir.lock);
    
    while (token != NULL) {
        char *next_token = strtok_r(NULL, "/", &saveptr);
        bool is_last = (next_token == NULL);
        
        unsigned long h = hash_djb2((unsigned char *)token);
        int bucket_idx = (int)(h % NUM_BUCKETS);
        
        struct TrieNode *child = current->content.dir.buckets[bucket_idx];
        
        while (child != NULL) {
            if (strcmp(child->name, token) == 0) {
                break;
            }
            child = child->next_in_bucket;
        }
        
        if (child == NULL) {
            // Not found! Unlock and exit safely
            pthread_mutex_unlock(&current->content.dir.lock);
            return false;
        }
        
        if (is_last) {
            if (!child->is_file) {
                // It's a directory, but the user asked for a file's hash!
                pthread_mutex_unlock(&current->content.dir.lock);
                return false;
            }
            
            // --- SAFE DATA EXTRACTION ---
            *out_size = child->content.file.size;
            memcpy(out_hash, child->content.file.hash, SHA256_LEN);
            
            pthread_mutex_unlock(&current->content.dir.lock);
            return true;
        }
        
        if (child->is_file) {
            // Path continues, but we hit a file prematurely. Invalid path.
            pthread_mutex_unlock(&current->content.dir.lock);
            return false;
        }
        
        // Hand-over-hand lock transition
        pthread_mutex_lock(&child->content.dir.lock);
        pthread_mutex_unlock(&current->content.dir.lock);
        
        current = child;
        token = next_token;
    }
    
    pthread_mutex_unlock(&current->content.dir.lock);
    return false;
}
