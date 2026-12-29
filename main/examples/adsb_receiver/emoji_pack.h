/*
 * emoji_pack.h — Per-sprite LZ4-compressed flash emoji pack + 64-slot LRU cache.
 *
 * Pure C11 (zero LVGL or ESP-IDF headers) so the LZ4 decompressor, binary-search
 * index, and 64-slot LRU cache compile and run identically on ESP32-P4 and on
 * the host in harness/test_emoji_pack.c.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define EMOJI_PACK_MAX_DIM    24
#define EMOJI_PACK_MAX_PIXELS (EMOJI_PACK_MAX_DIM * EMOJI_PACK_MAX_DIM)
#define EMOJI_CACHE_SLOTS     64

typedef struct {
    uint32_t codepoint;  /* Unicode codepoint (sorted ascending) */
    uint32_t offset;     /* byte offset into g_emoji_pack_blob */
    uint16_t comp_len;   /* compressed length; if == w*h*3, stored uncompressed */
    uint8_t  w;
    uint8_t  h;
} emoji_pack_entry_t;

typedef struct {
    uint32_t codepoint;
    uint32_t last_use;
    uint8_t  w;
    uint8_t  h;
    bool     valid;
    uint16_t rgb565[EMOJI_PACK_MAX_PIXELS];
    uint8_t  alpha[EMOJI_PACK_MAX_PIXELS];
} emoji_cache_slot_t;

typedef struct {
    emoji_cache_slot_t slots[EMOJI_CACHE_SLOTS];
    uint32_t clock;
    uint32_t hits;
    uint32_t misses;
    uint32_t evictions;
} emoji_cache_t;

/* Compiled-in flash pack (.rodata in emoji_pack_data.c, 0 B RAM) */
extern const emoji_pack_entry_t g_emoji_pack_index[];
extern const size_t             g_emoji_pack_count;
extern const uint8_t            g_emoji_pack_blob[];
extern const size_t             g_emoji_pack_blob_size;

/*
 * Standard raw LZ4 block decompressor (bounds-checked).
 * Returns decompressed byte count on success, or -1 on malformed/overflow input.
 */
int emoji_lz4_decompress(const uint8_t *src, size_t src_len,
                         uint8_t *dst, size_t dst_cap);

/* O(log N) binary search in g_emoji_pack_index. Returns NULL if not found. */
const emoji_pack_entry_t *emoji_pack_find(uint32_t codepoint);

/*
 * Decode one entry from g_emoji_pack_blob into caller-provided buffers.
 * out_rgb565 must hold at least e->w * e->h uint16_t elements;
 * out_alpha must hold at least e->w * e->h uint8_t elements.
 */
bool emoji_pack_decode_entry(const emoji_pack_entry_t *e,
                             uint16_t *out_rgb565,
                             uint8_t *out_alpha);

/* Initialize / clear a 64-slot LRU cache (caller owns allocation, e.g. PSRAM). */
void emoji_cache_init(emoji_cache_t *c);

/*
 * Look up a codepoint in the 64-slot LRU cache, decoding on miss.
 * Returns pointer to the cache slot (valid until a subsequent miss evicts it),
 * or NULL if codepoint is not in the pack or decode fails.
 */
const emoji_cache_slot_t *emoji_cache_get(emoji_cache_t *c, uint32_t codepoint);

void emoji_cache_stats(const emoji_cache_t *c,
                       uint32_t *hits,
                       uint32_t *misses,
                       uint32_t *evictions);

#ifdef __cplusplus
}
#endif
