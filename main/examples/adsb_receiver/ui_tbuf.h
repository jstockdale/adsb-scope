// ui_tbuf.h - a single-producer, single-consumer triple buffer for large
// snapshots (DESIGN-UI.md §2.1): the ADS-B table, Meshy's messages.
//
// C11 only (stdatomic), no RTOS: harness/test_ui_model.c runs it on the host,
// with ThreadSanitizer too.
//
// Three slots. The producer always has one to write (write_idx), the
// consumer one to read (read_idx), and the third is the latest finished
// snapshot (ready). Publishing swaps the written slot with the ready one;
// reading swaps the read slot with the ready one, but only when the ready one
// is new (the DIRTY bit), so reading twice without a publish keeps the slot.
// Neither side ever waits, and the producer never writes the slot being read.
#ifndef UI_TBUF_H
#define UI_TBUF_H

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
#error "ui_tbuf.h is C11 only"
#endif

#define UI_TBUF_DIRTY 0x4u
#define UI_TBUF_IDX   0x3u

typedef struct {
    void *slot[3];
    size_t size;
    uint32_t write_idx;           // producer only
    uint32_t read_idx;            // consumer only
    bool has_read;                // consumer only: a snapshot was taken once
    _Atomic uint32_t ready;       // index | UI_TBUF_DIRTY
    _Atomic uint32_t gen;         // publishes so far
} ui_tbuf_t;

// Three distinct slots of size bytes each, owned by the caller.
static inline void ui_tbuf_init(ui_tbuf_t *t, void *s0, void *s1, void *s2, size_t size)
{
    t->slot[0] = s0;
    t->slot[1] = s1;
    t->slot[2] = s2;
    t->size = size;
    t->write_idx = 0;
    t->read_idx = 1;
    t->has_read = false;
    atomic_init(&t->ready, 2);
    atomic_init(&t->gen, 0);
}

// Producer: the slot to fill. Stays the same until ui_tbuf_publish().
static inline void *ui_tbuf_write_slot(ui_tbuf_t *t)
{
    return t->slot[t->write_idx];
}

// Producer: the filled slot becomes the latest snapshot.
static inline void ui_tbuf_publish(ui_tbuf_t *t)
{
    uint32_t old = atomic_exchange_explicit(&t->ready, t->write_idx | UI_TBUF_DIRTY,
                                            memory_order_acq_rel);
    t->write_idx = old & UI_TBUF_IDX;
    atomic_fetch_add_explicit(&t->gen, 1, memory_order_release);
}

// Consumer: the latest snapshot, or NULL if none was ever published. *fresh
// (if given) says whether it is newer than the one this returned last time.
static inline const void *ui_tbuf_read(ui_tbuf_t *t, bool *fresh)
{
    bool is_new = false;
    if (atomic_load_explicit(&t->ready, memory_order_acquire) & UI_TBUF_DIRTY) {
        uint32_t old = atomic_exchange_explicit(&t->ready, t->read_idx, memory_order_acq_rel);
        t->read_idx = old & UI_TBUF_IDX;
        is_new = true;
        t->has_read = true;
    }
    if (fresh)
        *fresh = is_new;
    // Not gen: the producer counts gen after the swap, so gen may still be 0
    // when a first snapshot has already been taken (Neon, #33 review)
    if (!t->has_read)
        return NULL;
    return t->slot[t->read_idx];
}

static inline uint32_t ui_tbuf_gen(ui_tbuf_t *t)
{
    return atomic_load_explicit(&t->gen, memory_order_acquire);
}

#endif
