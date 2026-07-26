#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "tree.h"


struct tree_node* tree_create_dir(const char *name){
    struct tree_node * node=calloc(1,sizeof(struct tree_node));
    if (node == NULL) return NULL;
    node->as.dir=calloc(1,sizeof(struct DirContent));
    if (node->as.dir == NULL) {
        free(node);
        return NULL;
    }
    tree_set_name(node, strdup(name), false);
    pthread_mutex_init(&node->as.dir->lock, NULL);
    return node;
}

struct tree_node* tree_create_file(const char *name, size_t size, const unsigned char * hash ){
    struct tree_node * node=calloc(1,sizeof(struct tree_node));
    tree_set_name(node, strdup(name), true);
    node->as.file.size=size;
    if (hash != NULL) {
        memcpy(node->as.file.hash, hash, SHA256_LEN);
    }
    return node;
}
// djb2 hashing algorithm
unsigned long tree_hash_djb2(unsigned char *str) {
    unsigned long hash = 5381;
    unsigned char c;

    while ((c = *str++)) {
        // hash * 33 + c
        hash = ((hash << 5) + hash) + c;
    }

    return hash;
}

struct tree_node* tree_insert(struct tree_node* global_root , struct tree_node *node_to_insert, const char *full_path){
    char path_copy[4096];  // linux/limits.h -> path_max  
    strncpy(path_copy, full_path, sizeof(path_copy) - 1); //strcpy 
    path_copy[sizeof(path_copy) - 1] = '\0';
    char *saveptr;
    char *token = strtok_r(path_copy, "/", &saveptr);

    struct tree_node* current_node=global_root;
    pthread_mutex_lock(&current_node->as.dir->lock);

    while (token!=NULL){
        char *next_token=strtok_r(NULL, "/", &saveptr);
        bool is_last=(next_token==NULL);
        unsigned long hash_value=tree_hash_djb2((unsigned char*)token);
        int bucket_index=(int)(hash_value%NUM_BUCKETS);

        struct tree_node*child=current_node->as.dir->children[bucket_index];
        struct tree_node*prev=NULL;
        bool found=false;
        while(child !=NULL){
            if(strcmp(tree_name(child), token)==0){
                found=true;
                break;
            }
            prev=child;
            child=child->sibling;
        }

        if(is_last){
            if(!found){
                if(prev==NULL){
                    current_node->as.dir->children[bucket_index]=node_to_insert;
                }else{
                    prev->sibling=node_to_insert;
                }
            }
            else{
                tree_free(node_to_insert);
            }
            pthread_mutex_unlock(&current_node->as.dir->lock);
            return global_root;
        }
        
        if(!found){
            child=tree_create_dir(token);
            if (prev == NULL) {
                current_node->as.dir->children[bucket_index]=child;
            } else {
                prev->sibling=child;
            }
        }
        pthread_mutex_lock(&child->as.dir->lock);
        pthread_mutex_unlock(&current_node->as.dir->lock);
        current_node=child;
        token=next_token;
        
    }
    return global_root;
}

void tree_free(struct tree_node *node) {
    if (node == NULL) return;
    
    if (!tree_is_file(node)) {
        for (int i = 0; i < NUM_BUCKETS; i++) {
            struct tree_node *current = node->as.dir->children[i];
            
            while (current != NULL) {
                struct tree_node *next = current->sibling;
                // Disconnect to prevent accidental cross-bucket deletions
                current->sibling = NULL; 
                tree_free(current);
                current = next;
            }
        }
        // Destroy the OS lock and release the directory content
        pthread_mutex_destroy(&node->as.dir->lock);
        free(node->as.dir);
    }
    
    char *name = tree_name(node);
    if (name != NULL) {
        free(name);
    }

    free(node);
}


bool tree_delete(struct tree_node *global_root, const char *target_path) {
    char path_copy[4096];
    strncpy(path_copy, target_path, sizeof(path_copy) - 1);
    path_copy[sizeof(path_copy) - 1] = '\0';
    
    char *saveptr;
    char *token = strtok_r(path_copy, "/", &saveptr);
    
    struct tree_node *current = global_root;
    pthread_mutex_lock(&current->as.dir->lock);
    
    while (token != NULL) {
        char *next_token = strtok_r(NULL, "/", &saveptr);
        bool is_last = (next_token == NULL);
        
        unsigned long h = tree_hash_djb2((unsigned char *)token);
        int bucket_idx = (int)(h % NUM_BUCKETS);
        
        struct tree_node *child = current->as.dir->children[bucket_idx];
        struct tree_node *prev = NULL;
        
        while (child != NULL) {
            if (strcmp(tree_name(child), token) == 0) {
                break;
            }
            prev = child;
            child = child->sibling;
        }
        
        if (child == NULL) {
            pthread_mutex_unlock(&current->as.dir->lock);
            return false; // Path does not exist
        }
        
        if (is_last) {
           
            // If deleting a directory, lock it first to wait for active threads to leave
            if (!tree_is_file(child)) {
                pthread_mutex_lock(&child->as.dir->lock);
            }
            
            // Unlink it from the parent hash bucket
            if (prev == NULL) {
                current->as.dir->children[bucket_idx] = child->sibling;
            } else {
                prev->sibling = child->sibling;
            }
            
            // Disconnect the target  own bucket chain so we don't drag neighbors down
            child->sibling = NULL;
            
            // Unlock target (if directory) and parent
            if (!tree_is_file(child)) {
                pthread_mutex_unlock(&child->as.dir->lock);
            }
            pthread_mutex_unlock(&current->as.dir->lock);
            
            // Destroy the isolated node (and its contents if it was a folder)
            tree_free(child);
            return true;
        }
        
        if (tree_is_file(child)) {
            // Invalid path traversal
            pthread_mutex_unlock(&current->as.dir->lock);
            return false; 
        }
        
        // Hand-over-hand locking
        pthread_mutex_lock(&child->as.dir->lock);
        pthread_mutex_unlock(&current->as.dir->lock);
        
        current = child;
        token = next_token;
    }
    
    pthread_mutex_unlock(&current->as.dir->lock);
    return false;
}


bool tree_update(struct tree_node *global_root, const char *file_path, size_t new_size, const unsigned char *new_hash) {
    char path_copy[4096];
    strncpy(path_copy, file_path, sizeof(path_copy) - 1);
    path_copy[sizeof(path_copy) - 1] = '\0';
    
    char *saveptr;
    char *token = strtok_r(path_copy, "/", &saveptr);
    
    struct tree_node *current = global_root;
    pthread_mutex_lock(&current->as.dir->lock);
    
    while (token != NULL) {
        char *next_token = strtok_r(NULL, "/", &saveptr);
        bool is_last = (next_token == NULL);
        
        unsigned long h = tree_hash_djb2((unsigned char *)token);
        int bucket_idx = (int)(h % NUM_BUCKETS);
        
        struct tree_node *child = current->as.dir->children[bucket_idx];
        
        while (child != NULL) {
            if (strcmp(tree_name(child), token) == 0) break;
            child = child->sibling;
        }
        
        if (child == NULL) {
            pthread_mutex_unlock(&current->as.dir->lock);
            return false; // File doesn't exist
        }
        
        if (is_last) {
            if (!tree_is_file(child)) {
                pthread_mutex_unlock(&current->as.dir->lock);
                return false; // Cannot update content of a directory
            }
            
            child->as.file.size = new_size;
            memcpy(child->as.file.hash, new_hash, SHA256_LEN);
            
            pthread_mutex_unlock(&current->as.dir->lock);
            return true;
        }
        
        // Hand-over-hand locking
        pthread_mutex_lock(&child->as.dir->lock);
        pthread_mutex_unlock(&current->as.dir->lock);
        
        current = child;
        token = next_token;
    }
    
    pthread_mutex_unlock(&current->as.dir->lock);
    return false;
}

// Returns the disconnected node, or NULL if not found
struct tree_node* tree_unlink(struct tree_node *global_root, const char *old_path) {
    char path_copy[4096];
    strncpy(path_copy, old_path, sizeof(path_copy) - 1);
    path_copy[sizeof(path_copy) - 1] = '\0';
    
    char *saveptr;
    char *token = strtok_r(path_copy, "/", &saveptr);
    
    struct tree_node *current = global_root;
    pthread_mutex_lock(&current->as.dir->lock);
    
    while (token != NULL) {
        char *next_token = strtok_r(NULL, "/", &saveptr);
        bool is_last = (next_token == NULL);
        
        unsigned long h = tree_hash_djb2((unsigned char *)token);
        int bucket_idx = (int)(h % NUM_BUCKETS);
        
        struct tree_node *child = current->as.dir->children[bucket_idx];
        struct tree_node *prev = NULL;
        
        while (child != NULL) {
            if (strcmp(tree_name(child), token) == 0) break;
            prev = child;
            child = child->sibling;
        }
        
        if (child == NULL) {
            pthread_mutex_unlock(&current->as.dir->lock);
            return NULL; 
        }
        
        if (is_last) {
            // Unlink from the hash bucket
            if (prev == NULL) {
                current->as.dir->children[bucket_idx] = child->sibling;
            } else {
                prev->sibling = child->sibling;
            }
            
            // Sever the node's ties to the bucket chain
            child->sibling = NULL; 
            
            pthread_mutex_unlock(&current->as.dir->lock);
            return child; // Return the isolated node!
        }
        
        pthread_mutex_lock(&child->as.dir->lock);
        pthread_mutex_unlock(&current->as.dir->lock);
        
        current = child;
        token = next_token;
    }
    
    pthread_mutex_unlock(&current->as.dir->lock);
    return NULL;
}

bool tree_search(struct tree_node *global_root, const char *search_path, size_t *out_size, unsigned char *out_hash) {
    char path_copy[4096];
    strncpy(path_copy, search_path, sizeof(path_copy) - 1);
    path_copy[sizeof(path_copy) - 1] = '\0';
    
    char *saveptr;
    char *token = strtok_r(path_copy, "/", &saveptr);
    
    struct tree_node *current = global_root;
    pthread_mutex_lock(&current->as.dir->lock);
    
    while (token != NULL) {
        char *next_token = strtok_r(NULL, "/", &saveptr);
        bool is_last = (next_token == NULL);
        
        unsigned long h = tree_hash_djb2((unsigned char *)token);
        int bucket_idx = (int)(h % NUM_BUCKETS);
        
        struct tree_node *child = current->as.dir->children[bucket_idx];
        
        while (child != NULL) {
            if (strcmp(tree_name(child), token) == 0) {
                break;
            }
            child = child->sibling;
        }
        
        if (child == NULL) {
            // Not found! Unlock and exit safely
            pthread_mutex_unlock(&current->as.dir->lock);
            return false;
        }
        
        if (is_last) {
            if (!tree_is_file(child)) {
                // It's a directory, but the user asked for a file's hash!
                pthread_mutex_unlock(&current->as.dir->lock);
                return false;
            }
            
            // --- SAFE DATA EXTRACTION ---
            *out_size = child->as.file.size;
            memcpy(out_hash, child->as.file.hash, SHA256_LEN);
            
            pthread_mutex_unlock(&current->as.dir->lock);
            return true;
        }
        
        if (tree_is_file(child)) {
            // Path continues, but we hit a file prematurely. Invalid path.
            pthread_mutex_unlock(&current->as.dir->lock);
            return false;
        }
        
        // Hand-over-hand lock transition
        pthread_mutex_lock(&child->as.dir->lock);
        pthread_mutex_unlock(&current->as.dir->lock);
        
        current = child;
        token = next_token;
    }
    
    pthread_mutex_unlock(&current->as.dir->lock);
    return false;
}
