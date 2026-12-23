/**
 * harness/meshy/test_dm_picker.cpp — Host unit tests for meshy_dm_picker.h.
 *
 * Tests sorting, filtering, self/zero exclusion, key-first ranking, bounding,
 * Meshtastic vs MeshCore label/badge formatting, control-char sanitization,
 * target lookup, button text, max text lengths, and result status strings.
 */
#include "meshy_dm_picker.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_checks = 0;

#define CHECK(cond) do { \
    g_checks++; \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        exit(1); \
    } \
} while (0)

#define CHECK_STREQ(a, b) do { \
    g_checks++; \
    const char *_a = (a); \
    const char *_b = (b); \
    if (strcmp(_a, _b) != 0) { \
        fprintf(stderr, "FAIL %s:%d: \"%s\" != \"%s\"\n", __FILE__, __LINE__, _a, _b); \
        exit(1); \
    } \
} while (0)

static meshy_node_t make_node(uint32_t num, const char *sn, const char *ln,
                              uint32_t seen_ms, float rssi, bool has_key) {
    meshy_node_t n;
    memset(&n, 0, sizeof(n));
    n.node_num = num;
    if (sn) snprintf(n.short_name, sizeof(n.short_name), "%s", sn);
    if (ln) snprintf(n.long_name, sizeof(n.long_name), "%s", ln);
    n.last_seen_ms = seen_ms;
    n.last_rssi = rssi;
    n.public_key_len = has_key ? 32 : 0;
    if (has_key) memset(n.public_key, 0x42, 32);
    return n;
}

static void test_sorting_and_filtering(void) {
    const uint32_t own = 0x11223344u;
    meshy_node_t nodes[] = {
        make_node(0x00000000u, "ZERO", "Invalid",     9000, -50.0f, true),
        make_node(own,         "SELF", "Our Device",  9500, -40.0f, true),
        make_node(0xaaaa0001u, "NOK1", "No Key New",  8000, -70.0f, false),
        make_node(0xaaaa0002u, "KEY1", "Key Older",   5000, -90.0f, true),
        make_node(0xaaaa0003u, "KEY2", "Key Newer",   7000, -85.0f, true),
        make_node(0xaaaa0004u, "NOK2", "No Key Old",  4000, -95.0f, false),
        make_node(0xaaaa0005u, "KEY3", "Key Tie B",   7000, -88.0f, true),
        make_node(0xaaaa0000u, "KEY0", "Key Tie A",   7000, -88.0f, true),
    };

    meshy_dm_candidate_t out[8];
    int with_key = -1;
    int count = meshy_dm_picker_build(nodes, 8, own, false, out, 8, &with_key);

    CHECK(count == 6);
    CHECK(with_key == 4);

    // Key-known nodes first, newest last_seen_ms first, tie-broken by node_num asc
    CHECK(out[0].node_num == 0xaaaa0000u);
    CHECK(out[0].has_key);
    CHECK(out[1].node_num == 0xaaaa0003u);
    CHECK(out[1].has_key);
    CHECK(out[2].node_num == 0xaaaa0005u);
    CHECK(out[2].has_key);
    CHECK(out[3].node_num == 0xaaaa0002u);
    CHECK(out[3].has_key);

    // Then non-key nodes, newest first
    CHECK(out[4].node_num == 0xaaaa0001u);
    CHECK(!out[4].has_key);
    CHECK(out[5].node_num == 0xaaaa0004u);
    CHECK(!out[5].has_key);
}

static void test_max_out_capping(void) {
    meshy_node_t nodes[10];
    for (int i = 0; i < 10; i++) {
        char sn[5];
        snprintf(sn, sizeof(sn), "N%02d", i);
        // Odd indices have keys; higher i = newer
        nodes[i] = make_node(0x20000000u + (uint32_t)i, sn, sn,
                             (uint32_t)(1000 * (i + 1)), -80.0f, (i % 2) == 1);
    }

    meshy_dm_candidate_t out[3];
    int with_key = -1;
    int count = meshy_dm_picker_build(nodes, 10, 0x99999999u, false, out, 3, &with_key);

    CHECK(count == 3);
    CHECK(with_key == 5); // total eligible key-known nodes across entire input
    // Top 3 should be the newest 3 key-known nodes: i=9, 7, 5
    CHECK(out[0].node_num == 0x20000009u);
    CHECK(out[1].node_num == 0x20000007u);
    CHECK(out[2].node_num == 0x20000005u);
}

static void test_meshtastic_formatting_and_sanitization(void) {
    meshy_node_t nodes[] = {
        make_node(0x12345678u, "ALIC", "Alice Base",       5000, -72.0f, true),
        make_node(0x23456789u, "BOB",  "BOB",              4000, -80.0f, true),
        make_node(0x3456789au, "ONLY", "",                 3000, -85.0f, true),
        make_node(0x456789abu, "",     "Long Only Node",   2000, -90.0f, true),
        make_node(0x56789abcu, "",     "",                 1000, -95.0f, true),
        make_node(0x6789abcdu, "E\nV", "Bad\x07\r\tName\x7f!", 500, -99.0f, true),
    };

    meshy_dm_candidate_t out[8];
    int count = meshy_dm_picker_build(nodes, 6, 0, false, out, 8, NULL);
    CHECK(count == 6);

    CHECK_STREQ(out[0].label, "ALIC - Alice Base");
    CHECK_STREQ(out[0].badge, "ALIC");

    // Same short & long name should not duplicate "BOB - BOB"
    CHECK_STREQ(out[1].label, "BOB");
    CHECK_STREQ(out[1].badge, "BOB");

    CHECK_STREQ(out[2].label, "ONLY");
    CHECK_STREQ(out[2].badge, "ONLY");

    CHECK_STREQ(out[3].label, "Long Only Node");
    CHECK_STREQ(out[3].badge, "Long Only Node");

    // Empty names fall back to hex node ID
    CHECK_STREQ(out[4].label, "!56789abc");
    CHECK_STREQ(out[4].badge, "!5678");

    // Control characters stripped; \n/\r/\t converted to spaces
    CHECK_STREQ(out[5].label, "E V - Bad  Name!");
    CHECK_STREQ(out[5].badge, "E V");
}

static void test_meshcore_formatting(void) {
    meshy_node_t nodes[] = {
        make_node(0xdeadbeefu, "dead", "Ridge Repeater", 5000, -65.0f, true),
        make_node(0xcafebabeu, "cafe", "",               4000, -75.0f, true),
        make_node(0x01020304u, "",     "",               3000, -85.0f, true),
    };

    meshy_dm_candidate_t out[4];
    int count = meshy_dm_picker_build(nodes, 3, 0, true, out, 4, NULL);
    CHECK(count == 3);

    // MeshCore prefers human long_name for both row label and compact badge
    CHECK_STREQ(out[0].label, "Ridge Repeater");
    CHECK_STREQ(out[0].badge, "Ridge Repeater");

    // Falls back to short_name if long_name missing
    CHECK_STREQ(out[1].label, "cafe");
    CHECK_STREQ(out[1].badge, "cafe");

    // Falls back to hex if both missing
    CHECK_STREQ(out[2].label, "!01020304");
    CHECK_STREQ(out[2].badge, "!0102");
}

static void test_find_badge_and_ui_helpers(void) {
    meshy_node_t nodes[] = {
        make_node(0x11112222u, "ALIC", "Alice Hill", 5000, -70.0f, true),
        make_node(0x33334444u, "NOKE", "No Key",     4000, -80.0f, false),
    };

    char badge[20] = "";
    CHECK(meshy_dm_picker_find_badge(nodes, 2, 0x11112222u, false, badge, sizeof(badge)) == true);
    CHECK_STREQ(badge, "ALIC");

    CHECK(meshy_dm_picker_find_badge(nodes, 2, 0x11112222u, true, badge, sizeof(badge)) == true);
    CHECK_STREQ(badge, "Alice Hill");

    // Node without key returns false (still formats badge for inspection)
    CHECK(meshy_dm_picker_find_badge(nodes, 2, 0x33334444u, false, badge, sizeof(badge)) == false);
    CHECK_STREQ(badge, "NOKE");

    // Unknown or zero target returns false
    CHECK(meshy_dm_picker_find_badge(nodes, 2, 0x99999999u, false, badge, sizeof(badge)) == false);
    CHECK(meshy_dm_picker_find_badge(nodes, 2, 0u, false, badge, sizeof(badge)) == false);

    // Button pill formatting
    char btn[28];
    meshy_dm_picker_format_btn(0, "", false, btn, sizeof(btn));
    CHECK_STREQ(btn, "All");

    meshy_dm_picker_format_btn(0, "", true, btn, sizeof(btn));
    CHECK_STREQ(btn, "Public");

    meshy_dm_picker_format_btn(0x11112222u, "ALIC", false, btn, sizeof(btn));
    CHECK_STREQ(btn, "DM: ALIC");

    // Long badge truncated to 10 chars so pill stays compact
    meshy_dm_picker_format_btn(0x11112222u, "VeryLongContactName", true, btn, sizeof(btn));
    CHECK_STREQ(btn, "DM: VeryLongCo");

    // Empty badge falls back to 4-hex prefix
    meshy_dm_picker_format_btn(0xabcd1234u, "", false, btn, sizeof(btn));
    CHECK_STREQ(btn, "DM: !abcd");

    // Max text lengths match firmware constants
    CHECK(meshy_dm_picker_max_text(false, false) == 230u);
    CHECK(meshy_dm_picker_max_text(true,  false) == MESHY_DM_MAX_TEXT);
    CHECK(meshy_dm_picker_max_text(false, true)  == MESHY_MC_MAX_TEXT);
    CHECK(meshy_dm_picker_max_text(true,  true)  == MESHY_MC_MAX_TEXT);

    // Result text mapping
    CHECK_STREQ(meshy_dm_picker_result_text(MESHY_DM_QUEUED, false),       "DM queued");
    CHECK_STREQ(meshy_dm_picker_result_text(MESHY_DM_NOT_RUNNING, false),  "Radio is off");
    CHECK_STREQ(meshy_dm_picker_result_text(MESHY_DM_UNKNOWN_NODE, false), "Node not heard");
    CHECK_STREQ(meshy_dm_picker_result_text(MESHY_DM_NO_KEY, false),       "No public key yet");
    CHECK_STREQ(meshy_dm_picker_result_text(MESHY_DM_NO_OWN_KEY, false),   "No device key pair");
    CHECK_STREQ(meshy_dm_picker_result_text(MESHY_DM_TOO_LONG, false),     "Too long (max 220B)");
    CHECK_STREQ(meshy_dm_picker_result_text(MESHY_DM_TOO_LONG, true),      "Too long (max 160B)");
    CHECK_STREQ(meshy_dm_picker_result_text(MESHY_DM_QUEUE_FULL, false),   "TX queue full");
}

static bool is_valid_utf8(const char *s) {
    const unsigned char *p = (const unsigned char *)s;
    while (*p) {
        if (*p < 0x80) {
            p += 1;
        } else if (*p >= 0xC2 && *p <= 0xDF) {
            if ((p[1] & 0xC0) != 0x80) return false;
            p += 2;
        } else if (*p >= 0xE0 && *p <= 0xEF) {
            if ((p[1] & 0xC0) != 0x80 || (p[2] & 0xC0) != 0x80) return false;
            p += 3;
        } else if (*p >= 0xF0 && *p <= 0xF4) {
            if ((p[1] & 0xC0) != 0x80 || (p[2] & 0xC0) != 0x80 || (p[3] & 0xC0) != 0x80) return false;
            p += 4;
        } else {
            return false;
        }
    }
    return true;
}

static void test_utf8_truncation_boundaries(void) {
    // 4-byte emoji U+1F680 ROCKET: \xF0\x9F\x9A\x80
    const char *rocket = "\xF0\x9F\x9A\x80";

    // 1) long_name limit (39 bytes): 37 ASCII + 4-byte emoji = 41 bytes -> must cut at 37
    char raw_ln[48];
    memset(raw_ln, 'a', 37);
    memcpy(raw_ln + 37, rocket, 4);
    raw_ln[41] = '\0';
    char out_ln[40];
    meshy_dm_copy_sanitized(out_ln, sizeof(out_ln), raw_ln);
    CHECK(strlen(out_ln) == 37);
    CHECK(is_valid_utf8(out_ln));

    // Exact fit at 39 bytes: 35 ASCII + 4-byte emoji = 39 bytes -> keeps emoji
    memset(raw_ln, 'b', 35);
    memcpy(raw_ln + 35, rocket, 4);
    raw_ln[39] = '\0';
    meshy_dm_copy_sanitized(out_ln, sizeof(out_ln), raw_ln);
    CHECK(strlen(out_ln) == 39);
    CHECK(is_valid_utf8(out_ln));
    CHECK(memcmp(out_ln + 35, rocket, 4) == 0);

    // 2) badge limit (19 bytes): 17 ASCII + 4-byte emoji = 21 bytes -> must cut at 17
    meshy_node_t mc_node = make_node(0x12340001u, "1234", "", 5000, -70.0f, true);
    memset(mc_node.long_name, 'c', 17);
    memcpy(mc_node.long_name + 17, rocket, 4);
    mc_node.long_name[21] = '\0';
    meshy_dm_candidate_t cands[2];
    CHECK(meshy_dm_picker_build(&mc_node, 1, 0, true, cands, 2, NULL) == 1);
    CHECK(strlen(cands[0].badge) == 17);
    CHECK(is_valid_utf8(cands[0].badge));
    // Full label (47-byte limit) still keeps the emoji
    CHECK(strlen(cands[0].label) == 21);
    CHECK(is_valid_utf8(cands[0].label));

    // Exact fit at badge 19 bytes: 15 ASCII + 4-byte emoji = 19 bytes -> keeps emoji
    memset(mc_node.long_name, 'd', 15);
    memcpy(mc_node.long_name + 15, rocket, 4);
    mc_node.long_name[19] = '\0';
    CHECK(meshy_dm_picker_build(&mc_node, 1, 0, true, cands, 2, NULL) == 1);
    CHECK(strlen(cands[0].badge) == 19);
    CHECK(is_valid_utf8(cands[0].badge));
    CHECK(memcmp(cands[0].badge + 15, rocket, 4) == 0);

    // 3) label limit (47 bytes) with Meshtastic "SHORT - Long":
    // "ABCD - " (7 bytes) + 38 ASCII + 4-byte emoji (straddles 47; raw long_name fits 39?
    // use 35 ASCII + 4-byte emoji = 39 in long_name -> 7 + 39 = 46 fits; test straddling
    // with a 44-byte caller buffer or custom label_sz = 20: "ABCD - " (7) + 10 'e' + rocket (4) = 21 > 19)
    meshy_node_t mt_node = make_node(0x12340002u, "ABCD", "", 5000, -70.0f, true);
    memset(mt_node.long_name, 'e', 10);
    memcpy(mt_node.long_name + 10, rocket, 4);
    mt_node.long_name[14] = '\0';
    char small_lbl[20];
    char small_badge[20];
    meshy_dm_format_candidate_names(&mt_node, false, small_lbl, sizeof(small_lbl),
                                    small_badge, sizeof(small_badge));
    // "ABCD - " (7) + 10 'e' = 17; adding 4-byte rocket would be 21 > 19 -> cut at 17
    CHECK(strlen(small_lbl) == 17);
    CHECK(is_valid_utf8(small_lbl));
    CHECK_STREQ(small_lbl, "ABCD - eeeeeeeeee");

    // And straddling the real 47-byte label limit via a 47-byte buffer with 2-byte/4-byte chars:
    // "ABCD - " (7) + 38 ASCII = 45 bytes? long_name is max 39 bytes, so 7+39=46 <= 47;
    // verify meshy_dm_copy_sanitized straddling 47 directly too:
    char raw_47[52];
    memset(raw_47, 'f', 45);
    memcpy(raw_47 + 45, rocket, 4);
    raw_47[49] = '\0';
    char out_47[48];
    meshy_dm_copy_sanitized(out_47, sizeof(out_47), raw_47);
    CHECK(strlen(out_47) == 45);
    CHECK(is_valid_utf8(out_47));

    // 4) button pill 10-byte badge cap: 8 ASCII + 4-byte emoji = 12 -> must cut at 8
    char badge_12[16];
    memset(badge_12, 'g', 8);
    memcpy(badge_12 + 8, rocket, 4);
    badge_12[12] = '\0';
    char btn[28];
    meshy_dm_picker_format_btn(0x12340003u, badge_12, true, btn, sizeof(btn));
    CHECK_STREQ(btn, "DM: gggggggg");
    CHECK(is_valid_utf8(btn));

    // 5) Pre-truncated / corrupted UTF-8 in source buffer (e.g. packet truncated mid-emoji)
    char broken[12];
    memcpy(broken, "Hi\xF0\x9F", 4);
    broken[4] = '\0';
    char cleaned[12];
    meshy_dm_copy_sanitized(cleaned, sizeof(cleaned), broken);
    CHECK_STREQ(cleaned, "Hi");
    CHECK(is_valid_utf8(cleaned));

    // 6) 4-byte emoji in short_name[5] (max 4 bytes): single emoji fits cleanly!
    meshy_node_t emoji_sn = make_node(0x12340004u, rocket, "Rocket Node", 5000, -70.0f, true);
    CHECK(meshy_dm_picker_build(&emoji_sn, 1, 0, false, cands, 2, NULL) == 1);
    CHECK_STREQ(cands[0].badge, rocket);
    CHECK(is_valid_utf8(cands[0].badge));
    CHECK(is_valid_utf8(cands[0].label));
}

static void test_meshcore_and_meshtastic_ui_stats(void) {
    char buf[192];

    // 1) MeshCore RF summaries: fractional kHz (62.5k) and whole kHz (125k, 250k)
    meshy_format_mc_rf_summary(910525000u, 62500u, 7, buf, sizeof(buf));
    CHECK_STREQ(buf, "910.525 MHz  62.5k  SF7");

    meshy_format_mc_rf_summary(915075000u, 125000u, 9, buf, sizeof(buf));
    CHECK_STREQ(buf, "915.075 MHz  125k  SF9");

    meshy_format_mc_rf_summary(915800000u, 250000u, 10, buf, sizeof(buf));
    CHECK_STREQ(buf, "915.800 MHz  250k  SF10");

    // 2) MeshCore active stats header (Bay Area us-ca)
    meshy_ui_stats_info_t info;
    memset(&info, 0, sizeof(info));
    info.mc_mode     = true;
    info.running     = true;
    info.freq_mhz    = 910.525f;
    info.rx_decoded  = 12;
    info.known_nodes = 4;
    info.tx_packets  = 3;
    info.tx_power    = 22;
    info.mc_net_name = "us-ca";
    info.mc_freq_hz  = 910525000u;
    info.mc_bw_hz    = 62500u;
    info.mc_sf       = 7;
    meshy_format_ui_stats(&info, buf, sizeof(buf));
    CHECK_STREQ(buf, "MeshCore | us-ca | 22dBm\n910.525 MHz  62.5k SF7  ACTIVE\nRX: 12  Contacts: 4  TX: 3");

    // 3) MeshCore stopped: freq_mhz == 0 falls back to mc_freq_hz, whole kHz BW
    info.running     = false;
    info.freq_mhz    = 0.0f;
    info.mc_net_name = "au-mid";
    info.mc_freq_hz  = 915075000u;
    info.mc_bw_hz    = 125000u;
    info.mc_sf       = 9;
    meshy_format_ui_stats(&info, buf, sizeof(buf));
    CHECK_STREQ(buf, "MeshCore | au-mid | 22dBm\n915.075 MHz  125k SF9  STOPPED\nRX: 12  Contacts: 4  TX: 3");

    // 4) Meshtastic active stats header without freq slot override
    memset(&info, 0, sizeof(info));
    info.mc_mode           = false;
    info.running           = true;
    info.freq_mhz          = 906.875f;
    info.rx_decoded        = 55;
    info.known_nodes       = 9;
    info.tx_packets        = 2;
    info.tx_power          = 22;
    info.mt_region         = "US";
    info.mt_preset         = "MediumFast";
    info.mt_role           = "CLIENT";
    info.mt_freq_slot      = 0;
    info.mt_extra_channels = 1;
    meshy_format_ui_stats(&info, buf, sizeof(buf));
    CHECK_STREQ(buf, "Meshtastic | US MediumFast CLIENT 22dBm\n906.875 MHz  ACTIVE  +1 ch\nRX: 55  Nodes: 9  TX: 2");

    // 5) Meshtastic with explicit freq slot override
    info.mt_freq_slot = 20;
    info.running = false;
    meshy_format_ui_stats(&info, buf, sizeof(buf));
    CHECK_STREQ(buf, "Meshtastic | US MediumFast CLIENT 22dBm slot:20\n906.875 MHz  STOPPED  +1 ch\nRX: 55  Nodes: 9  TX: 2");

    // 6) Null/zero safety
    CHECK(meshy_format_ui_stats(NULL, buf, sizeof(buf)) == 0);
    CHECK(meshy_format_ui_stats(&info, NULL, 10) == 0);
    CHECK(meshy_format_ui_stats(&info, buf, 0) == 0);
}

static void test_empty_and_null_inputs(void) {
    meshy_dm_candidate_t out[4];
    int with_key = 99;
    CHECK(meshy_dm_picker_build(NULL, 5, 0, false, out, 4, &with_key) == 0);
    CHECK(with_key == 0);
    CHECK(meshy_dm_picker_build(NULL, 0, 0, true, out, 4, NULL) == 0);
    meshy_node_t n = make_node(0x1234u, "A", "B", 10, -80.0f, true);
    CHECK(meshy_dm_picker_build(&n, 1, 0, false, out, 0, &with_key) == 0);
    CHECK(with_key == 0);
}

int main(void) {
    test_sorting_and_filtering();
    test_max_out_capping();
    test_meshtastic_formatting_and_sanitization();
    test_meshcore_formatting();
    test_find_badge_and_ui_helpers();
    test_utf8_truncation_boundaries();
    test_meshcore_and_meshtastic_ui_stats();
    test_empty_and_null_inputs();
    printf("test_dm_picker: %d checks, 0 failed\n", g_checks);
    return 0;
}
