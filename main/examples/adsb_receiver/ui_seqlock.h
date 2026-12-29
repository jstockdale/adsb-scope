// ui_seqlock.h - a single-writer seqlock for small snapshots (DESIGN-UI.md §2.1).
//
// C11 only (stdatomic), no RTOS: harness/test_ui_model.c runs it on the host,
// with ThreadSanitizer too. C++ code goes through ui_model.h instead.
//
// The writer never waits. A reader never blocks: it retries a bounded number
// of times while a write is in progress and otherwise reports "nothing new"
// for this round. Every payload word is an atomic, so a reader that sees a
// write half done (and then discards it) has no data race.
//
//   writer:  seq odd (relaxed) -> words (release) -> seq even (release)
//   reader:  seq (acquire) -> words (acquire) -> seq again; even and the
//            same both times -> a whole snapshot
// Release on each word, not a fence (Boehm, "Can seqlocks get along with
// programming language memory models?", 2012): a reader that sees any word
// of a newer write also sees that write's odd seq on its second look.
// ThreadSanitizer does not model fences; this form it checks.
#ifndef UI_SEQLOCK_H
#define UI_SEQLOCK_H

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
#error "ui_seqlock.h is C11 only; use ui_model.h from C++"
#endif

#define UI_SEQLOCK_READ_TRIES 16

typedef struct {
    _Atomic uint32_t seq;        // even: stable; odd: a write in progress; 0: never written
    _Atomic uint32_t *words;
    size_t nwords;
} ui_seqlock_t;

#define UI_SEQLOCK_WORDS(bytes) (((bytes) + 3) / 4)

static inline void ui_seqlock_init(ui_seqlock_t *l, _Atomic uint32_t *words, size_t nwords)
{
    atomic_init(&l->seq, 0);
    l->words = words;
    l->nwords = nwords;
    for (size_t i = 0; i < nwords; i++)
        atomic_init(&words[i], 0);
}

// The one writer. bytes <= 4 * nwords.
static inline void ui_seqlock_write(ui_seqlock_t *l, const void *src, size_t bytes)
{
    uint32_t w[UI_SEQLOCK_WORDS(bytes) ? UI_SEQLOCK_WORDS(bytes) : 1];
    memset(w, 0, sizeof(w));
    memcpy(w, src, bytes);
    uint32_t s = atomic_load_explicit(&l->seq, memory_order_relaxed);
    atomic_store_explicit(&l->seq, s + 1, memory_order_relaxed);
    for (size_t i = 0; i < UI_SEQLOCK_WORDS(bytes); i++)
        atomic_store_explicit(&l->words[i], w[i], memory_order_release);
    atomic_store_explicit(&l->seq, s + 2, memory_order_release);
}

// Any reader. Copies the snapshot into dst and returns true when one newer
// than *last_seq is there (and updates *last_seq). False: nothing written yet,
// nothing new since *last_seq, or a write kept being in progress.
static inline bool ui_seqlock_read(ui_seqlock_t *l, void *dst, size_t bytes, uint32_t *last_seq)
{
    uint32_t w[UI_SEQLOCK_WORDS(bytes) ? UI_SEQLOCK_WORDS(bytes) : 1];
    for (int t = 0; t < UI_SEQLOCK_READ_TRIES; t++) {
        uint32_t s1 = atomic_load_explicit(&l->seq, memory_order_acquire);
        if (s1 == 0 || s1 == *last_seq)
            return false;
        if (s1 & 1)
            continue;
        for (size_t i = 0; i < UI_SEQLOCK_WORDS(bytes); i++)
            w[i] = atomic_load_explicit(&l->words[i], memory_order_acquire);
        uint32_t s2 = atomic_load_explicit(&l->seq, memory_order_relaxed);
        if (s1 != s2)
            continue;
        memcpy(dst, w, bytes);
        *last_seq = s1;
        return true;
    }
    return false;
}

#endif
