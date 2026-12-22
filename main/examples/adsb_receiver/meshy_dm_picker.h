/**
 * meshy_dm_picker.h — Pure helper logic for the on-device LVGL DM recipient
 * picker (sorting, filtering, label formatting, byte limits, status messages).
 *
 * No ESP-IDF or LVGL dependencies, so harness/meshy/test_dm_picker.cpp can
 * compile and verify it directly on the host.
 */
#pragma once

#include "meshtastic_task.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MESHY_DM_PICKER_MAX 64

typedef struct {
    uint32_t node_num;
    bool     has_key;
    uint32_t last_seen_ms;
    float    last_rssi;
    char     label[48];   // full row title (e.g. "Alice" or "ABCD - Long Name")
    char     badge[20];   // compact chip name (e.g. "Alice", "ABCD", "!1a2b")
} meshy_dm_candidate_t;

static inline void meshy_dm_copy_sanitized(char *dst, size_t dst_sz, const char *src) {
    if (!dst || dst_sz == 0) return;
    size_t o = 0;
    if (src) {
        for (size_t i = 0; src[i] != '\0' && o + 1 < dst_sz; i++) {
            unsigned char c = (unsigned char)src[i];
            if (c < 0x20 || c == 0x7f) {
                if (c == '\n' || c == '\r' || c == '\t') dst[o++] = ' ';
            } else {
                dst[o++] = (char)c;
            }
        }
    }
    dst[o] = '\0';
}

static inline void meshy_dm_format_candidate_names(const meshy_node_t *n, bool mc_mode,
                                                   char *label, size_t label_sz,
                                                   char *badge, size_t badge_sz) {
    char sn[5], ln[40];
    meshy_dm_copy_sanitized(sn, sizeof(sn), n->short_name);
    meshy_dm_copy_sanitized(ln, sizeof(ln), n->long_name);
    int lmax = label_sz > 0 ? (int)(label_sz - 1) : 0;
    int bmax = badge_sz > 0 ? (int)(badge_sz - 1) : 0;

    if (mc_mode) {
        // In MeshCore mode, long_name is the contact's human name and short_name is 4-hex prefix.
        const char *primary = ln[0] ? ln : (sn[0] ? sn : NULL);
        if (primary) {
            if (label && label_sz) snprintf(label, label_sz, "%.*s", lmax, primary);
            if (badge && badge_sz) snprintf(badge, badge_sz, "%.*s", bmax, primary);
        } else {
            if (label && label_sz) snprintf(label, label_sz, "!%08lx", (unsigned long)n->node_num);
            if (badge && badge_sz) snprintf(badge, badge_sz, "!%04lx", (unsigned long)(n->node_num >> 16));
        }
        return;
    }

    // Meshtastic mode: prefer short_name + long_name in the picker list, short_name in chip badge.
    if (sn[0] && ln[0] && strcmp(sn, ln) != 0) {
        if (label && label_sz) snprintf(label, label_sz, "%s - %s", sn, ln);
        if (badge && badge_sz) snprintf(badge, badge_sz, "%.*s", bmax, sn);
    } else if (sn[0]) {
        if (label && label_sz) snprintf(label, label_sz, "%.*s", lmax, sn);
        if (badge && badge_sz) snprintf(badge, badge_sz, "%.*s", bmax, sn);
    } else if (ln[0]) {
        if (label && label_sz) snprintf(label, label_sz, "%.*s", lmax, ln);
        if (badge && badge_sz) snprintf(badge, badge_sz, "%.*s", bmax, ln);
    } else {
        if (label && label_sz) snprintf(label, label_sz, "!%08lx", (unsigned long)n->node_num);
        if (badge && badge_sz) snprintf(badge, badge_sz, "!%04lx", (unsigned long)(n->node_num >> 16));
    }
}

static inline bool meshy_dm_candidate_before(const meshy_dm_candidate_t *a,
                                             const meshy_dm_candidate_t *b) {
    if (a->has_key != b->has_key) return a->has_key;
    if (a->last_seen_ms != b->last_seen_ms) return a->last_seen_ms > b->last_seen_ms;
    return a->node_num < b->node_num;
}

/**
 * Filter, sort, and format candidate DM recipients from a locked copy of the node table.
 * - Excludes node_num == 0 and own_node.
 * - Places key-known nodes first, then most recently heard.
 * - Returns number of entries written into out (<= max_out).
 * - If out_with_key != NULL, stores total count of eligible key-known nodes found.
 */
static inline int meshy_dm_picker_build(const meshy_node_t *nodes, int node_count,
                                        uint32_t own_node, bool mc_mode,
                                        meshy_dm_candidate_t *out, int max_out,
                                        int *out_with_key) {
    if (out_with_key) *out_with_key = 0;
    if (!nodes || node_count <= 0 || !out || max_out <= 0) return 0;

    int kept = 0;
    int with_key = 0;

    for (int i = 0; i < node_count; i++) {
        const meshy_node_t *n = &nodes[i];
        if (n->node_num == 0 || n->node_num == own_node) continue;

        meshy_dm_candidate_t cand;
        memset(&cand, 0, sizeof(cand));
        cand.node_num = n->node_num;
        cand.has_key = (n->public_key_len == 32);
        cand.last_seen_ms = n->last_seen_ms;
        cand.last_rssi = n->last_rssi;
        meshy_dm_format_candidate_names(n, mc_mode,
                                        cand.label, sizeof(cand.label),
                                        cand.badge, sizeof(cand.badge));
        if (cand.has_key) with_key++;

        // Insertion-sort into bounded top-max_out buffer
        int pos = kept;
        while (pos > 0 && meshy_dm_candidate_before(&cand, &out[pos - 1])) {
            if (pos < max_out) out[pos] = out[pos - 1];
            pos--;
        }
        if (pos < max_out) {
            out[pos] = cand;
            if (kept < max_out) kept++;
        }
    }

    if (out_with_key) *out_with_key = with_key;
    return kept;
}

/**
 * Find the compact badge name for a specific target node in a node snapshot.
 * Returns true if found with a valid 32-byte public key, false otherwise.
 */
static inline bool meshy_dm_picker_find_badge(const meshy_node_t *nodes, int node_count,
                                              uint32_t target_node, bool mc_mode,
                                              char *badge, size_t badge_sz) {
    if (!nodes || node_count <= 0 || target_node == 0) return false;
    for (int i = 0; i < node_count; i++) {
        if (nodes[i].node_num == target_node) {
            char tmp_label[48];
            meshy_dm_format_candidate_names(&nodes[i], mc_mode,
                                            tmp_label, sizeof(tmp_label),
                                            badge, badge_sz);
            return nodes[i].public_key_len == 32;
        }
    }
    return false;
}

/**
 * Format the compact recipient pill label on the TX bar.
 */
static inline void meshy_dm_picker_format_btn(uint32_t target_node, const char *target_badge,
                                              bool mc_mode, char *buf, size_t buf_sz) {
    if (!buf || buf_sz == 0) return;
    if (target_node == 0) {
        snprintf(buf, buf_sz, "%s", mc_mode ? "Public" : "All");
        return;
    }
    if (target_badge && target_badge[0]) {
        snprintf(buf, buf_sz, "DM: %.10s", target_badge);
    } else {
        snprintf(buf, buf_sz, "DM: !%04lx", (unsigned long)(target_node >> 16));
    }
}

/**
 * Maximum text length (bytes) accepted for the current mode and target.
 */
static inline uint32_t meshy_dm_picker_max_text(bool is_dm, bool mc_mode) {
    if (mc_mode) return MESHY_MC_MAX_TEXT;
    return is_dm ? MESHY_DM_MAX_TEXT : 230u;
}

/**
 * Short, user-facing status text for meshy_send_dm() outcomes.
 */
static inline const char *meshy_dm_picker_result_text(meshy_dm_result_t r, bool mc_mode) {
    switch (r) {
        case MESHY_DM_QUEUED:       return "DM queued";
        case MESHY_DM_NOT_RUNNING:  return "Radio is off";
        case MESHY_DM_UNKNOWN_NODE: return "Node not heard";
        case MESHY_DM_NO_KEY:       return "No public key yet";
        case MESHY_DM_NO_OWN_KEY:   return "No device key pair";
        case MESHY_DM_TOO_LONG:     return mc_mode ? "Too long (max 160B)" : "Too long (max 220B)";
        case MESHY_DM_QUEUE_FULL:   return "TX queue full";
        default:                    return "DM send failed";
    }
}

#ifdef __cplusplus
}
#endif
