#pragma once

/*
 * Epoch-based memory reclamation.
 *
 * Readers bracket every access to shared nodes with epoch_enter()/
 * epoch_exit() (nestable, no blocking calls in between). Writers unlink a
 * node first, then epoch_retire() it; the free function runs only after every
 * thread that could still hold a pointer to the node has left its critical
 * section.
 */

#include <stddef.h>

void epoch_enter(void);
void epoch_exit(void);

/* `p` may be any opaque word (e.g. a tagged pointer). */
void epoch_retire(void *p, void (*free_fn)(void *p));

/* Free whatever is already safe to free (caller's and orphaned retirees).
 * Intended for shutdown/tests when no thread is inside a critical section. */
void epoch_flush(void);
