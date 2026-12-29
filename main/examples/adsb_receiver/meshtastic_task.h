/**
 * meshtastic_task.h — FreeRTOS Meshtastic RX/TX task for T-Display-P4.
 *
 * Bridges the Cpp_Bus_Driver SX1262 with meshtastic-lite.
 * SPI1 (GPIO 2/3/4) is dedicated to SX1262 — no SPI mutex needed.
 * DIO1 routed through XL9535 IO expander — polled, not ISR.
 *
 * Public API:
 *   meshy_start()          — configure SX1262 and start RX/TX tasks
 *   meshy_stop()           — stop tasks and release radio
 *   meshy_send_text()      — queue a text message for TX
 *   meshy_get_messages()   — drain received message queue
 *   meshy_get_nodes()      — get known node table
 *
 * Part of ADS-B Receiver / Meshy — T-Display-P4.
 */
#pragma once

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// ─── Inbound message (pushed to UI) ─────────────────────────────────────────

#define MESHY_MAX_TEXT 240
#define MESHY_MAX_NODES 512

typedef struct {
    uint32_t from;                    // sender NodeNum
    uint32_t to;                      // destination (0xFFFFFFFF = broadcast)
    uint32_t id;                      // packet ID
    int8_t   channel_idx;             // which channel matched
    float    rssi;
    float    snr;
    uint8_t  hop_limit;
    uint8_t  hop_start;

    // Decoded content (port-specific)
    uint16_t portnum;                 // MeshPortNum
    char     text[MESHY_MAX_TEXT];     // for PORT_TEXT_MESSAGE
    size_t   text_len;

    // Position (for PORT_POSITION)
    bool     has_position;
    double   lat;
    double   lon;
    int32_t  altitude;

    // Node info (for PORT_NODEINFO)
    bool     has_nodeinfo;
    char     long_name[40];
    char     short_name[5];

    // Telemetry (for PORT_TELEMETRY)
    bool     has_telemetry;
    uint32_t battery_level;           // 0-100
    float    voltage;
    float    channel_util;
    float    air_util_tx;

    // Timestamp (boot-relative ms)
    uint32_t rx_time_ms;
    uint16_t rx_count;                // number of times this packet was received
    bool     is_pki;                  // true = PKI direct message (not channel)
} meshy_msg_t;

// ─── Known node entry ────────────────────────────────────────────────────────

typedef struct {
    uint32_t node_num;
    char     long_name[40];
    char     short_name[5];
    float    last_rssi;
    float    last_snr;
    uint32_t last_seen_ms;            // esp_log_timestamp() of last packet
    bool     has_position;
    double   lat;
    double   lon;
    int32_t  altitude;
    uint32_t battery_level;           // 0-100, from telemetry
    uint16_t hw_model;
    uint8_t  public_key[32];          // X25519 public key (from NODEINFO)
    uint8_t  public_key_len;          // 0 = not known, 32 = valid
} meshy_node_t;

// ─── Stats ───────────────────────────────────────────────────────────────────

typedef struct {
    uint32_t rx_packets;              // total packets received
    uint32_t rx_decoded;              // successfully decrypted
    uint32_t tx_packets;              // total packets sent
    uint32_t known_nodes;             // nodes in table
    uint32_t rx_crc_errors;           // receptions refused for a bad CRC
    uint32_t rx_duplicates;           // decrypted, but heard before (a relay, a retransmission, our own echo)
    uint32_t tx_acks;                 // acknowledgements sent for messages addressed to us
    uint32_t tx_cad_checks;           // MeshCore: channel activity detections before transmissions
    uint32_t tx_cad_busy;             // MeshCore: of which found the channel busy
    uint32_t tx_cad_failed;           // MeshCore: CAD the radio did not answer (sent without it)
    float    freq_mhz;                // current frequency
    bool     running;                 // true if tasks are active
} meshy_stats_t;

// ─── Public API ──────────────────────────────────────────────────────────────

/**
 * Set hardware references before calling meshy_start().
 * Pass SX1262.get() and XL9535.get() from main.cpp.
 */
void meshy_set_hw(void *sx1262_ptr, void *xl9535_ptr);

/**
 * Start Meshtastic tasks. Reconfigures SX1262 with Meshtastic params.
 * Call after SX1262 is initialized (sx1262 begin success).
 * Returns true on success.
 */
bool meshy_start(void);

/**
 * Stop Meshtastic tasks. Returns SX1262 to standby.
 */
void meshy_stop(void);

/**
 * Restart Meshtastic — stop, re-read g_settings, re-init session, start.
 * Call when radio settings (region/preset/power/channel/role) change.
 */
void meshy_restart(void);

// MeshCore mode (g_settings.meshy_protocol == 1)
int         meshy_mc_preset_count(void);                 // MeshCore networks this device knows
const char *meshy_mc_preset_name(int i);                 // "us-ca", ...
void        meshy_mc_preset_info(int i, uint32_t *freq_hz, uint32_t *bw_hz, uint8_t *sf);
bool        meshy_mc_active(void);                       // the radio is speaking MeshCore now
uint32_t    meshy_mc_node_num(void);                     // this node, by the first four bytes of its key
uint32_t    meshy_own_node_num(void);                    // this node's active id (MeshCore or Meshtastic)
bool        meshy_mc_cad_probe(uint32_t seconds, uint32_t *runs, uint32_t *busy, uint32_t *failed);  // `meshy cad`

/**
 * Queue a broadcast text message on channel 0 (default).
 * Non-blocking — TX task handles CSMA/CA and transmission.
 */
bool meshy_send_text(const char *text);

/**
 * Queue a direct message to one node: in Meshtastic mode encrypted for that
 * node (meshy's PKI, meshtastic_dm.h), which needs the public key from its
 * NodeInfo; in MeshCore mode a text message to a contact heard in an ADVERT.
 */
typedef enum {
    MESHY_DM_QUEUED = 0,
    MESHY_DM_NOT_RUNNING,     // the radio is off
    MESHY_DM_UNKNOWN_NODE,    // never heard from that node
    MESHY_DM_NO_KEY,          // heard, but no NodeInfo with a public key yet
    MESHY_DM_NO_OWN_KEY,      // this device has no key pair
    MESHY_DM_TOO_LONG,        // more than MESHY_DM_MAX_TEXT bytes
    MESHY_DM_QUEUE_FULL,
} meshy_dm_result_t;
#define MESHY_DM_MAX_TEXT 220
#define MESHY_MC_MAX_TEXT 160   // a MeshCore message (mcnode::kTextMax)
meshy_dm_result_t meshy_send_dm(uint32_t dest_node, const char *text);

/**
 * Find a node by "!1a2b3c4d", by the same without the "!", or by its short
 * name (letter case ignored). Returns 1 when exactly one node matches, 0
 * when none does, 2 when a short name fits more than one.
 */
int meshy_find_node(const char *who, uint32_t *node_num);

/**
 * Result of the encryption self-test run when the radio starts
 * (mpkc_selftest): 0 passed, -1 not run yet, otherwise the failing step.
 * *key_ok says whether the stored public key belongs to the private key.
 */
int meshy_pkc_status(bool *key_ok, uint8_t public_key[32]);

/**
 * Get the current node table. Caller provides array and max count.
 * Returns number of nodes copied.
 */
int meshy_get_nodes(meshy_node_t *out, int max_count);

/**
 * Get current stats.
 */
meshy_stats_t meshy_get_stats(void);

/**
 * Format node table into text buffer for display.
 * Returns number of nodes written.
 */
int meshy_format_nodes(char *buf, int bufsize);
// MeshCore contacts, one a line (see meshtastic_task.cpp); returns how many,
// -1 when MeshCore mode is off, -2 if there was no memory for it. *with_route: how many have a direct route.
int meshy_format_contacts(char *buf, int bufsize, int *with_route);

/**
 * Format recent messages into text buffer for display.
 * Returns number of messages written.
 */
int meshy_format_messages(char *buf, int bufsize);

/**
 * Format at most the newest max_recent displayable messages (0 = all) into
 * buf (oldest-to-newest among the selected tail). Returns messages written.
 */
int meshy_format_recent_messages(char *buf, int bufsize, int max_recent);

/**
 * Monotonic revision counter bumped whenever s_msg_history changes (new RX,
 * TX echo, or duplicate rx_count increment). Lock-free atomic read.
 */
uint32_t meshy_msg_seq(void);

/**
 * Close the Meshy SD log (flush + mark closed).
 * Call before unmounting SD card (e.g. entering USB MSC mode).
 */
void meshy_sd_close(void);

/**
 * Close current log and create a fresh one with a new timestamp.
 * Call after remounting SD card (e.g. exiting USB MSC mode).
 */
void meshy_sd_create_new(void);

#ifdef __cplusplus
}
#endif
