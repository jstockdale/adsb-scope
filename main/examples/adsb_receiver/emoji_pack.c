/*
 * emoji_pack.c — Pure-C11 LZ4 block decompressor, binary-search index lookup,
 * and 64-slot LRU cache for flash-compressed emoji sprites.
 */
#include "emoji_pack.h"

#include <string.h>

int emoji_lz4_decompress(const uint8_t *src, size_t src_len,
                         uint8_t *dst, size_t dst_cap)
{
    if (!src || !dst) return -1;

    size_t ip = 0;
    size_t op = 0;

    while (ip < src_len) {
        uint8_t token = src[ip++];

        /* 1. Literal length */
        size_t lit_len = (size_t)(token >> 4);
        if (lit_len == 15) {
            uint8_t s;
            do {
                if (ip >= src_len) return -1;
                s = src[ip++];
                if (lit_len > dst_cap - op) return -1;
                lit_len += s;
            } while (s == 255);
        }

        if (lit_len > src_len - ip || lit_len > dst_cap - op) return -1;
        if (lit_len > 0) {
            memcpy(dst + op, src + ip, lit_len);
            ip += lit_len;
            op += lit_len;
        }

        /* End of block is reached right after the last literal sequence */
        if (ip == src_len) break;

        /* 2. Match offset (16-bit little-endian, 1..65535) */
        if (src_len - ip < 2) return -1;
        size_t offset = (size_t)src[ip] | ((size_t)src[ip + 1] << 8);
        ip += 2;
        if (offset == 0 || offset > op) return -1;

        /* 3. Match length (min match = 4) */
        size_t match_len = (size_t)(token & 0x0F) + 4;
        if ((token & 0x0F) == 15) {
            uint8_t s;
            do {
                if (ip >= src_len) return -1;
                s = src[ip++];
                if (match_len > dst_cap - op) return -1;
                match_len += s;
            } while (s == 255);
        }

        if (match_len > dst_cap - op) return -1;

        /* Byte-by-byte copy preserves overlapping RLE matches (offset < match_len) */
        size_t ref = op - offset;
        for (size_t i = 0; i < match_len; i++) {
            dst[op + i] = dst[ref + i];
        }
        op += match_len;
    }

    return (int)op;
}

const emoji_pack_entry_t *emoji_pack_find(uint32_t codepoint)
{
    size_t lo = 0;
    size_t hi = g_emoji_pack_count;

    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        uint32_t cp = g_emoji_pack_index[mid].codepoint;
        if (cp == codepoint) return &g_emoji_pack_index[mid];
        if (cp < codepoint)  lo = mid + 1;
        else                 hi = mid;
    }
    return NULL;
}

bool emoji_pack_decode_entry(const emoji_pack_entry_t *e,
                             uint16_t *out_rgb565,
                             uint8_t *out_alpha)
{
    if (!e || !out_rgb565 || !out_alpha) return false;
    if (e->w == 0 || e->h == 0 ||
        e->w > EMOJI_PACK_MAX_DIM || e->h > EMOJI_PACK_MAX_DIM) {
        return false;
    }

    size_t pixels = (size_t)e->w * (size_t)e->h;
    size_t raw_bytes = pixels * 3;
    if (e->offset > g_emoji_pack_blob_size ||
        e->comp_len > g_emoji_pack_blob_size - e->offset) {
        return false;
    }

    const uint8_t *src = g_emoji_pack_blob + e->offset;
    uint8_t raw[EMOJI_PACK_MAX_PIXELS * 3];

    if (e->comp_len == raw_bytes) {
        /* Stored uncompressed when LZ4 did not shrink this sprite */
        memcpy(raw, src, raw_bytes);
    } else {
        int dec = emoji_lz4_decompress(src, e->comp_len, raw, raw_bytes);
        if (dec != (int)raw_bytes) return false;
    }

    /* Unpack little-endian RGB565 plane + alpha plane */
    for (size_t i = 0; i < pixels; i++) {
        out_rgb565[i] = (uint16_t)((uint16_t)raw[i * 2] | ((uint16_t)raw[i * 2 + 1] << 8));
    }
    memcpy(out_alpha, raw + pixels * 2, pixels);
    return true;
}

void emoji_cache_init(emoji_cache_t *c)
{
    if (!c) return;
    memset(c, 0, sizeof(*c));
}

const emoji_cache_slot_t *emoji_cache_get(emoji_cache_t *c, uint32_t codepoint)
{
    if (!c) return NULL;

    /* Fast path: scan 64 slots for hit */
    size_t free_idx = EMOJI_CACHE_SLOTS;
    size_t lru_idx = 0;
    uint32_t best_age = 0;
    bool have_lru = false;

    for (size_t i = 0; i < EMOJI_CACHE_SLOTS; i++) {
        if (c->slots[i].valid) {
            if (c->slots[i].codepoint == codepoint) {
                c->hits++;
                c->slots[i].last_use = ++c->clock;
                return &c->slots[i];
            }
            /* Unsigned wrap-safe age from current clock */
            uint32_t age = c->clock - c->slots[i].last_use;
            if (!have_lru || age > best_age) {
                best_age = age;
                lru_idx = i;
                have_lru = true;
            }
        } else if (free_idx == EMOJI_CACHE_SLOTS) {
            free_idx = i;
        }
    }

    /* Cache miss — look up in flash index before evicting anything */
    const emoji_pack_entry_t *e = emoji_pack_find(codepoint);
    if (!e) return NULL;

    size_t victim = (free_idx < EMOJI_CACHE_SLOTS) ? free_idx : lru_idx;
    bool was_valid = c->slots[victim].valid;

    emoji_cache_slot_t *slot = &c->slots[victim];
    if (!emoji_pack_decode_entry(e, slot->rgb565, slot->alpha)) {
        return NULL;
    }

    slot->codepoint = e->codepoint;
    slot->w = e->w;
    slot->h = e->h;
    slot->valid = true;
    slot->last_use = ++c->clock;

    c->misses++;
    if (was_valid) c->evictions++;
    return slot;
}

void emoji_cache_stats(const emoji_cache_t *c,
                       uint32_t *hits,
                       uint32_t *misses,
                       uint32_t *evictions)
{
    if (!c) return;
    if (hits) *hits = c->hits;
    if (misses) *misses = c->misses;
    if (evictions) *evictions = c->evictions;
}
