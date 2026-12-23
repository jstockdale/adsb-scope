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

/**
 * Copy UTF-8 string into dst (max dst_sz - 1 bytes + NUL), stripping ASCII
 * control characters (turning \n/\r/\t into spaces) and never cutting inside
 * a multi-byte UTF-8 sequence or emitting truncated/stray UTF-8 bytes.
 */
static inline size_t meshy_dm_copy_sanitized(char *dst, size_t dst_sz, const char *src) {
    if (!dst || dst_sz == 0) return 0;
    size_t o = 0;
    if (src) {
        size_t i = 0;
        while (src[i] != '\0' && o + 1 < dst_sz) {
            unsigned char b = (unsigned char)src[i];
            if (b < 0x80) {
                if (b < 0x20 || b == 0x7f) {
                    if (b == '\n' || b == '\r' || b == '\t') dst[o++] = ' ';
                } else {
                    dst[o++] = (char)b;
                }
                i++;
                continue;
            }
            size_t seq = 0;
            if (b >= 0xC2 && b <= 0xDF)      seq = 2;
            else if (b >= 0xE0 && b <= 0xEF) seq = 3;
            else if (b >= 0xF0 && b <= 0xF4) seq = 4;
            else {
                // Stray continuation byte or invalid UTF-8 lead byte
                i++;
                continue;
            }
            bool valid = true;
            for (size_t k = 1; k < seq; k++) {
                unsigned char cont = (unsigned char)src[i + k];
                if (cont == '\0' || (cont & 0xC0) != 0x80) {
                    valid = false;
                    break;
                }
            }
            if (!valid) {
                // Skip invalid/truncated lead byte (don't emit broken sequence)
                i++;
                continue;
            }
            if (o + seq >= dst_sz) {
                // Multi-byte codepoint does not fit cleanly before NUL; stop here
                break;
            }
            for (size_t k = 0; k < seq; k++) {
                dst[o++] = src[i + k];
            }
            i += seq;
        }
    }
    dst[o] = '\0';
    return o;
}

static inline void meshy_dm_format_candidate_names(const meshy_node_t *n, bool mc_mode,
                                                   char *label, size_t label_sz,
                                                   char *badge, size_t badge_sz) {
    char sn[5], ln[40];
    meshy_dm_copy_sanitized(sn, sizeof(sn), n->short_name);
    meshy_dm_copy_sanitized(ln, sizeof(ln), n->long_name);

    if (mc_mode) {
        // In MeshCore mode, long_name is the contact's human name and short_name is 4-hex prefix.
        const char *primary = ln[0] ? ln : (sn[0] ? sn : NULL);
        if (primary) {
            meshy_dm_copy_sanitized(label, label_sz, primary);
            meshy_dm_copy_sanitized(badge, badge_sz, primary);
        } else {
            if (label && label_sz) snprintf(label, label_sz, "!%08lx", (unsigned long)n->node_num);
            if (badge && badge_sz) snprintf(badge, badge_sz, "!%04lx", (unsigned long)(n->node_num >> 16));
        }
        return;
    }

    // Meshtastic mode: prefer short_name + long_name in the picker list, short_name in chip badge.
    if (sn[0] && ln[0] && strcmp(sn, ln) != 0) {
        if (label && label_sz) {
            size_t p = meshy_dm_copy_sanitized(label, label_sz, sn);
            if (p + 3 < label_sz) {
                memcpy(label + p, " - ", 3);
                p += 3;
                label[p] = '\0';
                meshy_dm_copy_sanitized(label + p, label_sz - p, ln);
            }
        }
        meshy_dm_copy_sanitized(badge, badge_sz, sn);
    } else if (sn[0]) {
        meshy_dm_copy_sanitized(label, label_sz, sn);
        meshy_dm_copy_sanitized(badge, badge_sz, sn);
    } else if (ln[0]) {
        meshy_dm_copy_sanitized(label, label_sz, ln);
        meshy_dm_copy_sanitized(badge, badge_sz, ln);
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
    char chip[11];
    meshy_dm_copy_sanitized(chip, sizeof(chip), target_badge);
    if (chip[0]) {
        snprintf(buf, buf_sz, "DM: %s", chip);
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

/**
 * Format MeshCore RF parameters (frequency, bandwidth, spreading factor) using
 * pure ASCII so LVGL's built-in Montserrat fonts render every glyph cleanly.
 */
static inline void meshy_format_mc_rf_summary(uint32_t freq_hz, uint32_t bw_hz, uint8_t sf,
                                              char *buf, size_t buf_sz) {
    if (!buf || buf_sz == 0) return;
    if (bw_hz % 1000u == 0u) {
        snprintf(buf, buf_sz, "%.3f MHz  %luk  SF%u",
                 (double)freq_hz / 1e6, (unsigned long)(bw_hz / 1000u), (unsigned)sf);
    } else {
        snprintf(buf, buf_sz, "%.3f MHz  %.1fk  SF%u",
                 (double)freq_hz / 1e6, (double)bw_hz / 1e3, (unsigned)sf);
    }
}

typedef struct {
    bool        mc_mode;
    bool        running;
    float       freq_mhz;
    uint32_t    rx_decoded;
    uint32_t    known_nodes;
    uint32_t    tx_packets;
    uint8_t     tx_power;
    // MeshCore fields (used when mc_mode == true)
    const char *mc_net_name;
    uint32_t    mc_freq_hz;
    uint32_t    mc_bw_hz;
    uint8_t     mc_sf;
    // Meshtastic fields (used when mc_mode == false)
    const char *mt_region;
    const char *mt_preset;
    const char *mt_role;
    uint8_t     mt_freq_slot;
    int         mt_extra_channels;
} meshy_ui_stats_info_t;

/**
 * Format the 3-line Meshy screen stats header for either MeshCore or Meshtastic mode.
 */
static inline int meshy_format_ui_stats(const meshy_ui_stats_info_t *info, char *buf, size_t buf_sz) {
    if (!info || !buf || buf_sz == 0) return 0;
    const char *state = info->running ? "ACTIVE" : "STOPPED";
    if (info->mc_mode) {
        const char *net = (info->mc_net_name && info->mc_net_name[0]) ? info->mc_net_name : "us-ca";
        double f_mhz = info->freq_mhz > 0.0f ? (double)info->freq_mhz : ((double)info->mc_freq_hz / 1e6);
        char bw_buf[16];
        if (info->mc_bw_hz % 1000u == 0u) {
            snprintf(bw_buf, sizeof(bw_buf), "%luk", (unsigned long)(info->mc_bw_hz / 1000u));
        } else {
            snprintf(bw_buf, sizeof(bw_buf), "%.1fk", (double)info->mc_bw_hz / 1e3);
        }
        return snprintf(buf, buf_sz,
            "MeshCore | %s | %udBm\n%.3f MHz  %s SF%u  %s\nRX: %lu  Contacts: %lu  TX: %lu",
            net, (unsigned)info->tx_power,
            f_mhz, bw_buf, (unsigned)info->mc_sf, state,
            (unsigned long)info->rx_decoded,
            (unsigned long)info->known_nodes,
            (unsigned long)info->tx_packets);
    }

    const char *reg = (info->mt_region && info->mt_region[0]) ? info->mt_region : "US";
    const char *pre = (info->mt_preset && info->mt_preset[0]) ? info->mt_preset : "LongFast";
    const char *rol = (info->mt_role   && info->mt_role[0])   ? info->mt_role   : "CLIENT";
    char slot_buf[16] = "";
    if (info->mt_freq_slot > 0) {
        snprintf(slot_buf, sizeof(slot_buf), " slot:%u", (unsigned)info->mt_freq_slot);
    }
    return snprintf(buf, buf_sz,
        "Meshtastic | %s %s %s %udBm%s\n%.3f MHz  %s  +%d ch\nRX: %lu  Nodes: %lu  TX: %lu",
        reg, pre, rol, (unsigned)info->tx_power, slot_buf,
        (double)info->freq_mhz, state, info->mt_extra_channels,
        (unsigned long)info->rx_decoded,
        (unsigned long)info->known_nodes,
        (unsigned long)info->tx_packets);
}

#ifdef __cplusplus
}
#endif
