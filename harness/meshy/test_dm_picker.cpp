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
    test_empty_and_null_inputs();
    printf("test_dm_picker: %d checks, 0 failed\n", g_checks);
    return 0;
}
