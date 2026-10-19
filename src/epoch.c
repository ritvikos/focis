#define _POSIX_C_SOURCE 200809L

#include "epoch.h"
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>

#define CACHELINE 64
#define RECLAIM_EVERY 32u

/* One per participating thread; never freed, reused after thread exit. */
struct slot {
  _Atomic uint64_t local; /* epoch this thread is pinned at; 0 = not pinned */
  atomic_bool in_use;
  struct slot *next; /* immutable once published */
} __attribute__((aligned(CACHELINE)));

struct retired {
  void *p;
  void (*fn)(void *);
  uint64_t epoch;
  struct retired *next;
};

struct tstate {
  struct slot *slot;
  unsigned depth;
  unsigned since_reclaim;
  struct retired *head;
  struct retired *tail;
};

/* Starts at 2 so that 0 can mean "not pinned" and epoch+2 never wraps. */
static _Atomic uint64_t g_epoch = 2;
static _Atomic(struct slot *) g_slots;

static pthread_mutex_t g_orphan_mu = PTHREAD_MUTEX_INITIALIZER;
static _Atomic(struct retired *) g_orphans; /* writes under g_orphan_mu */

static pthread_once_t g_key_once = PTHREAD_ONCE_INIT;
static pthread_key_t g_key;
static _Thread_local struct tstate t_state;

static void thread_exit(void *arg);

static void make_key(void) { pthread_key_create(&g_key, thread_exit); }

static struct slot *slot_acquire(void) {
  for (struct slot *s = atomic_load(&g_slots); s; s = s->next) {
    bool expected = false;
    if (atomic_compare_exchange_strong(&s->in_use, &expected, true)) {
      return s;
    }
  }
  struct slot *s = aligned_alloc(CACHELINE, sizeof *s);
  if (!s) {
    abort();
  }
  atomic_init(&s->local, 0);
  atomic_init(&s->in_use, true);
  struct slot *head = atomic_load(&g_slots);
  do {
    s->next = head;
  } while (!atomic_compare_exchange_weak(&g_slots, &head, s));
  return s;
}

static struct tstate *state(void) {
  struct tstate *s = &t_state;
  if (!s->slot) {
    pthread_once(&g_key_once, make_key);
    s->slot = slot_acquire();
    pthread_setspecific(g_key, s);
  }
  return s;
}

/* Advance the global epoch if every pinned thread has caught up with it. */
static void try_advance(void) {
  uint64_t e = atomic_load(&g_epoch);
  for (struct slot *s = atomic_load(&g_slots); s; s = s->next) {
    uint64_t l = atomic_load(&s->local);
    if (l != 0 && l != e) {
      return;
    }
  }
  atomic_compare_exchange_strong(&g_epoch, &e, e + 1);
}

static void reclaim_own(struct tstate *s) {
  try_advance();
  uint64_t e = atomic_load(&g_epoch);
  while (s->head && s->head->epoch + 2 <= e) {
    struct retired *r = s->head;
    s->head = r->next;
    if (!s->head) {
      s->tail = NULL;
    }
    r->fn(r->p);
    free(r);
  }
}

static void reclaim_orphans(void) {
  if (!atomic_load_explicit(&g_orphans, memory_order_relaxed) ||
      pthread_mutex_trylock(&g_orphan_mu) != 0) {
    return;
  }
  uint64_t e = atomic_load(&g_epoch);
  struct retired *keep = NULL, *keep_tail = NULL;
  struct retired *r = atomic_load_explicit(&g_orphans, memory_order_relaxed);
  atomic_store_explicit(&g_orphans, NULL, memory_order_relaxed);
  while (r) {
    struct retired *next = r->next;
    if (r->epoch + 2 <= e) {
      r->fn(r->p);
      free(r);
    } else {
      r->next = NULL;
      if (keep_tail) {
        keep_tail->next = r;
      } else {
        keep = r;
      }
      keep_tail = r;
    }
    r = next;
  }
  atomic_store_explicit(&g_orphans, keep, memory_order_relaxed);
  pthread_mutex_unlock(&g_orphan_mu);
}

static void thread_exit(void *arg) {
  struct tstate *s = arg;
  if (!s->slot) {
    return;
  }
  reclaim_own(s);
  if (s->head) {
    pthread_mutex_lock(&g_orphan_mu);
    s->tail->next = atomic_load_explicit(&g_orphans, memory_order_relaxed);
    atomic_store_explicit(&g_orphans, s->head, memory_order_relaxed);
    pthread_mutex_unlock(&g_orphan_mu);
    s->head = s->tail = NULL;
  }
  atomic_store(&s->slot->local, 0);
  atomic_store(&s->slot->in_use, false);
  s->slot = NULL;
  s->depth = 0;
}

void epoch_enter(void) {
  struct tstate *s = state();
  if (s->depth++ > 0) {
    return;
  }
  atomic_store(&s->slot->local, atomic_load(&g_epoch));
  /* The pin must be visible before any shared node is read. */
  atomic_thread_fence(memory_order_seq_cst);
}

void epoch_exit(void) {
  struct tstate *s = state();
  if (--s->depth == 0) {
    atomic_store_explicit(&s->slot->local, 0, memory_order_release);
  }
}

void epoch_retire(void *p, void (*free_fn)(void *)) {
  struct tstate *s = state();
  struct retired *r = malloc(sizeof *r);
  if (!r) {
    /* Waiting for a grace period here could deadlock against a lock the
     * caller holds, and freeing now could be a use-after-free. Leak. */
    return;
  }
  /* The node is already unlinked; order that before sampling the epoch. */
  atomic_thread_fence(memory_order_seq_cst);
  r->p = p;
  r->fn = free_fn;
  r->epoch = atomic_load(&g_epoch);
  r->next = NULL;
  if (s->tail) {
    s->tail->next = r;
  } else {
    s->head = r;
  }
  s->tail = r;

  if (++s->since_reclaim >= RECLAIM_EVERY) {
    s->since_reclaim = 0;
    reclaim_own(s);
    reclaim_orphans();
  }
}

void epoch_flush(void) {
  struct tstate *s = state();
  for (int i = 0; i < 4; i++) {
    try_advance();
  }
  reclaim_own(s);
  reclaim_orphans();
}
