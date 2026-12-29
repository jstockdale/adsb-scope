/*
 * harness/test_emoji_pack.c — Host tests for S4d per-sprite LZ4 emoji pack,
 * LZ4 block decompressor edge/corrupt cases, binary search, and 64-slot LRU cache.
 */
#include "emoji_pack.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_pass = 0;
static int g_fail = 0;

#define CHECK(cond, msg) do {                                           \
    if (cond) {                                                         \
        g_pass++;                                                       \
    } else {                                                            \
        fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, msg); \
        g_fail++;                                                       \
    }                                                                   \
} while (0)

/* Standard IEEE 802.3 CRC32 (matches Python zlib.crc32) */
static uint32_t crc32_update(uint32_t crc, const uint8_t *data, size_t len)
{
    uint32_t c = ~crc;
    for (size_t i = 0; i < len; i++) {
        c ^= data[i];
        for (int b = 0; b < 8; b++) {
            c = (c >> 1) ^ (0xEDB88320u & (uint32_t)(-(int32_t)(c & 1u)));
        }
    }
    return ~c;
}

/* ─── Test 1: All 1,148 sprites decode cleanly & match golden CRC32 ─── */
static void test_full_pack_decode_and_crc(void)
{
    CHECK(g_emoji_pack_count == 1148u, "pack contains all 1,148 emoji");
    CHECK(g_emoji_pack_blob_size < 1050000u, "compressed blob stays under 1.05 MB");

    uint32_t crc = 0;
    size_t total_pixels = 0;
    bool sorted = true;
    bool all_decoded = true;
    bool alpha_clean = true;
    bool all_findable = true;

    for (size_t i = 0; i < g_emoji_pack_count; i++) {
        const emoji_pack_entry_t *e = &g_emoji_pack_index[i];
        if (i > 0 && e->codepoint <= g_emoji_pack_index[i - 1].codepoint) {
            sorted = false;
        }
        if (emoji_pack_find(e->codepoint) != e) {
            all_findable = false;
        }

        uint16_t rgb[EMOJI_PACK_MAX_PIXELS];
        uint8_t  alp[EMOJI_PACK_MAX_PIXELS];
        if (!emoji_pack_decode_entry(e, rgb, alp)) {
            all_decoded = false;
            continue;
        }

        size_t px = (size_t)e->w * (size_t)e->h;
        total_pixels += px;

        /* Verify cleaned-alpha invariants (matches emoji_draw.h <32 / >=224 rules) */
        for (size_t p = 0; p < px; p++) {
            if (alp[p] == 0 && rgb[p] != 0) alpha_clean = false;
            if (alp[p] > 0 && alp[p] < 32)  alpha_clean = false;
            if (alp[p] >= 224 && alp[p] < 255) alpha_clean = false;
        }

        /* Feed canonical header + planar LE RGB565 || alpha into aggregate CRC32 */
        uint8_t hdr[6] = {
            (uint8_t)(e->codepoint & 0xFFu),
            (uint8_t)((e->codepoint >> 8) & 0xFFu),
            (uint8_t)((e->codepoint >> 16) & 0xFFu),
            (uint8_t)((e->codepoint >> 24) & 0xFFu),
            e->w,
            e->h
        };
        crc = crc32_update(crc, hdr, sizeof(hdr));
        uint8_t rgb_le[EMOJI_PACK_MAX_PIXELS * 2];
        for (size_t p = 0; p < px; p++) {
            rgb_le[p * 2]     = (uint8_t)(rgb[p] & 0xFFu);
            rgb_le[p * 2 + 1] = (uint8_t)(rgb[p] >> 8);
        }
        crc = crc32_update(crc, rgb_le, px * 2);
        crc = crc32_update(crc, alp, px);
    }

    CHECK(sorted, "index is strictly sorted ascending by codepoint");
    CHECK(all_findable, "binary search finds every single sprite");
    CHECK(all_decoded, "all 1,148 LZ4 sprites decode without error");
    CHECK(alpha_clean, "all 587,754 pixels obey cleaned alpha/RGB invariants");
    CHECK(total_pixels == 587754u, "total pixel count == 587,754");
    /* Pinned CRC32 computed against the original uncompressed emoji_sprites.h */
    CHECK(crc == 0xDB39C208u, "aggregate CRC32 matches pixel-exact reference (0xDB39C208)");
}

/* ─── Test 2: Binary search missing codepoint edge cases ────────────── */
static void test_binary_search_missing(void)
{
    CHECK(emoji_pack_find(0u) == NULL, "U+0000 not found");
    CHECK(emoji_pack_find('A') == NULL, "ASCII 'A' not found");
    CHECK(emoji_pack_find(0x2048u) == NULL, "one below first codepoint not found");
    CHECK(emoji_pack_find(0x2049u) != NULL, "first codepoint U+2049 found");
    CHECK(emoji_pack_find(0xFFFFFFFFu) == NULL, "U+FFFFFFFF not found");

    uint32_t last_cp = g_emoji_pack_index[g_emoji_pack_count - 1].codepoint;
    CHECK(emoji_pack_find(last_cp) != NULL, "last codepoint found");
    CHECK(emoji_pack_find(last_cp + 1u) == NULL, "one past last codepoint not found");

    /* Check an interior gap */
    CHECK(emoji_pack_find(0x2050u) == NULL, "interior gap U+2050 not found");
}

/* ─── Test 3: LZ4 block decompressor edge & malformed inputs ────────── */
static void test_lz4_edge_cases(void)
{
    uint8_t dst[64];

    /* 1. Pure literals (5 bytes "hello") */
    const uint8_t lit_only[] = { 0x50, 'h', 'e', 'l', 'l', 'o' };
    memset(dst, 0, sizeof(dst));
    int n = emoji_lz4_decompress(lit_only, sizeof(lit_only), dst, sizeof(dst));
    CHECK(n == 5 && memcmp(dst, "hello", 5) == 0, "LZ4 literal-only block");

    /* 2. Overlapping RLE match (offset == 1: 1 literal 'A' + match len 10 at off 1 -> 11 'A's) */
    const uint8_t rle1[] = { 0x16, 'A', 0x01, 0x00 }; /* lit=1, match=6+4=10, off=1 */
    memset(dst, 0, sizeof(dst));
    n = emoji_lz4_decompress(rle1, sizeof(rle1), dst, sizeof(dst));
    CHECK(n == 11, "LZ4 offset=1 overlap length == 11");
    bool all_a = true;
    for (int i = 0; i < 11; i++) if (dst[i] != 'A') all_a = false;
    CHECK(all_a, "LZ4 offset=1 overlap content all 'A'");

    /* 3. Overlapping 2-byte pattern (offset == 2: "XY" repeated -> "XYXYXYXY") */
    const uint8_t rle2[] = { 0x22, 'X', 'Y', 0x02, 0x00 }; /* lit=2, match=2+4=6, off=2 */
    memset(dst, 0, sizeof(dst));
    n = emoji_lz4_decompress(rle2, sizeof(rle2), dst, sizeof(dst));
    CHECK(n == 8 && memcmp(dst, "XYXYXYXY", 8) == 0, "LZ4 offset=2 repeating pattern");

    /* 4. Extended literal length >= 15 (lit=17) */
    uint8_t ext_lit[1 + 1 + 17];
    ext_lit[0] = 0xF0;
    ext_lit[1] = 2; /* 15 + 2 = 17 */
    for (int i = 0; i < 17; i++) ext_lit[2 + i] = (uint8_t)('a' + i);
    memset(dst, 0, sizeof(dst));
    n = emoji_lz4_decompress(ext_lit, sizeof(ext_lit), dst, sizeof(dst));
    CHECK(n == 17 && memcmp(dst, ext_lit + 2, 17) == 0, "LZ4 extended literal length 17");

    /* 5. Malformed / truncated / overflow inputs MUST return -1 */
    const uint8_t bad_zero_off[] = { 0x10, 'A', 0x00, 0x00 };
    CHECK(emoji_lz4_decompress(bad_zero_off, sizeof(bad_zero_off), dst, sizeof(dst)) == -1,
          "reject zero match offset");

    const uint8_t bad_far_off[] = { 0x10, 'A', 0x05, 0x00 };
    CHECK(emoji_lz4_decompress(bad_far_off, sizeof(bad_far_off), dst, sizeof(dst)) == -1,
          "reject offset > output position");

    const uint8_t bad_trunc_lit[] = { 0x50, 'h', 'e' };
    CHECK(emoji_lz4_decompress(bad_trunc_lit, sizeof(bad_trunc_lit), dst, sizeof(dst)) == -1,
          "reject truncated literal");

    const uint8_t bad_trunc_off[] = { 0x10, 'A', 0x01 };
    CHECK(emoji_lz4_decompress(bad_trunc_off, sizeof(bad_trunc_off), dst, sizeof(dst)) == -1,
          "reject truncated 1-byte offset");

    CHECK(emoji_lz4_decompress(lit_only, sizeof(lit_only), dst, 4) == -1,
          "reject output buffer overflow on literals");

    CHECK(emoji_lz4_decompress(rle1, sizeof(rle1), dst, 10) == -1,
          "reject output buffer overflow on match");
}

/* ─── Test 4: 64-slot LRU cache eviction & hit-rate invariants ──────── */
static void test_lru_cache(void)
{
    emoji_cache_t *c = (emoji_cache_t *)malloc(sizeof(emoji_cache_t));
    CHECK(c != NULL, "allocate emoji_cache_t");
    emoji_cache_init(c);

    /* Fill all 64 slots with distinct emoji -> 64 misses, 0 hits, 0 evictions */
    for (size_t i = 0; i < EMOJI_CACHE_SLOTS; i++) {
        uint32_t cp = g_emoji_pack_index[i].codepoint;
        const emoji_cache_slot_t *s = emoji_cache_get(c, cp);
        CHECK(s != NULL && s->codepoint == cp, "fill slot");
    }
    uint32_t hits = 0, misses = 0, evictions = 0;
    emoji_cache_stats(c, &hits, &misses, &evictions);
    CHECK(hits == 0 && misses == EMOJI_CACHE_SLOTS && evictions == 0,
          "after filling 64 slots: 0 hits, 64 misses, 0 evictions");

    /* Verify cached data matches direct decode bit-for-bit on slot 0 */
    {
        const emoji_pack_entry_t *e0 = &g_emoji_pack_index[0];
        uint16_t ref_rgb[EMOJI_PACK_MAX_PIXELS];
        uint8_t  ref_alp[EMOJI_PACK_MAX_PIXELS];
        CHECK(emoji_pack_decode_entry(e0, ref_rgb, ref_alp), "direct decode entry 0");
        const emoji_cache_slot_t *s0 = emoji_cache_get(c, e0->codepoint);
        size_t px = (size_t)e0->w * (size_t)e0->h;
        CHECK(s0 != NULL &&
              memcmp(s0->rgb565, ref_rgb, px * sizeof(uint16_t)) == 0 &&
              memcmp(s0->alpha, ref_alp, px) == 0,
              "cached pixels match direct decode bit-for-bit");
    }

    /* Missing codepoint must return NULL and must NOT evict any slot */
    CHECK(emoji_cache_get(c, 0x0041u) == NULL, "missing codepoint returns NULL");
    emoji_cache_stats(c, &hits, &misses, &evictions);
    CHECK(hits == 1 && misses == EMOJI_CACHE_SLOTS && evictions == 0,
          "missing codepoint does not bump misses or evictions");

    /*
     * Slot 0 was just touched (now MRU!), so slot 1 is now the true LRU!
     * Inserting the 65th distinct sprite must evict slot 1 and keep slot 0!
     */
    uint32_t cp64 = g_emoji_pack_index[EMOJI_CACHE_SLOTS].codepoint;
    const emoji_cache_slot_t *s64 = emoji_cache_get(c, cp64);
    CHECK(s64 != NULL && s64->codepoint == cp64, "insert 65th sprite");
    emoji_cache_stats(c, &hits, &misses, &evictions);
    CHECK(evictions == 1 && misses == EMOJI_CACHE_SLOTS + 1, "exactly 1 eviction");

    /* Re-query slot 0 -> MUST BE A HIT (was refreshed above!) */
    uint32_t hits_before = hits;
    const emoji_cache_slot_t *s0_again = emoji_cache_get(c, g_emoji_pack_index[0].codepoint);
    emoji_cache_stats(c, &hits, &misses, &evictions);
    CHECK(s0_again != NULL && hits == hits_before + 1, "refreshed entry 0 stayed cached (hit)");

    /* Re-query entry 1 -> MUST BE A MISS (was evicted as LRU!) */
    uint32_t misses_before = misses;
    const emoji_cache_slot_t *s1_again = emoji_cache_get(c, g_emoji_pack_index[1].codepoint);
    emoji_cache_stats(c, &hits, &misses, &evictions);
    CHECK(s1_again != NULL && misses == misses_before + 1 && evictions == 2,
          "LRU entry 1 was evicted (miss on re-query)");

    /* Realistic chat working set: 24 distinct emoji drawn 10 times -> 90%+ hit rate */
    emoji_cache_init(c);
    for (int round = 0; round < 10; round++) {
        for (int k = 0; k < 24; k++) {
            const emoji_cache_slot_t *sk = emoji_cache_get(c, g_emoji_pack_index[100 + k * 7].codepoint);
            CHECK(sk != NULL, "chat working-set lookup");
        }
    }
    emoji_cache_stats(c, &hits, &misses, &evictions);
    CHECK(misses == 24 && hits == 216 && evictions == 0,
          "24-emoji chat working set: 24 misses, 216 hits (90%), 0 evictions");

    free(c);
}

int main(void)
{
    test_full_pack_decode_and_crc();
    test_binary_search_missing();
    test_lz4_edge_cases();
    test_lru_cache();

    printf("test_emoji_pack: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
