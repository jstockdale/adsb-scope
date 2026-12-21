// SPDX-License-Identifier: BSD-3-Clause
//
// meshy_radio.h — radio config, airtime/CSMA, packet history,
// and the MeshSession that ties RX/TX state together.

#ifndef MESHY_RADIO_H
#define MESHY_RADIO_H

#include "meshy_config.h"
#include "meshy_packet.h"
#include "meshy_pb.h"
#include "meshy_crypto.h"
#include "meshy_channel.h"
#include "meshy_pki.h"

#include <cstdint>
#include <cstddef>
#include <cstring>
#include <cmath>
#include <chrono>
#include <cstdlib>

#ifndef MESH_CHANNELS_MAX_HISTORY
#define MESH_CHANNELS_MAX_HISTORY 100
#endif

// ---------- Time source (overridable) ---------------------------------------

namespace meshy_detail {

static inline uint32_t now_ms_default() {
#ifdef MESH_NOW_MS_OVERRIDE
    return MESH_NOW_MS_OVERRIDE();
#else
    using clock = std::chrono::steady_clock;
    auto since_epoch = clock::now().time_since_epoch();
    return static_cast<uint32_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(since_epoch).count());
#endif
}

// ---------- Random source ----------------------------------------------------
//
// Everything in the library that needs an unpredictable number that is not
// key material draws it here: the starting packet id and the backoff slots.
//
// [VAL-3]: these used to come from std::rand(), which nothing seeds, so
// every boot produced the same packet ids and the same backoff delays. The
// AES-CTR nonce is the packet id plus the sender, which made a rebooted
// node reuse keystream under the same channel key, and two nodes powered up
// together picked the same relay slots.
//
// Order of preference:
//   1. MESH_RANDOM_U32_OVERRIDE, if the application defines it before
//      including meshy: a function-like name returning uint32_t.
//   2. The library CTR-DRBG, seeded from the mbedtls entropy source (the
//      hardware RNG on ESP-IDF).
//   3. std::rand() stirred with the clock and a call counter. Not
//      cryptographic and not guaranteed to differ between boots.
//
// [SEC-05]: the third source is good enough to spread relay delays and
// nothing else. Packet ids are AES-CTR nonces, and seeding them from it puts
// a rebooted node back on keystream it has already used. So:
//
//   - backoff delays (randomU32) fall back to it when the first two fail;
//   - packet ids (strongRandomU32) do not. If neither of the first two can
//     supply a number, MeshPacketIdGen::init() reports failure and the TX
//     builders refuse to build until the application seeds the ids itself;
//   - a build that has neither, no mbedtls and no override, does not
//     compile, unless MESHY_ALLOW_WEAK_RANDOM is defined to say the weak
//     source is acceptable (a test build, say).

#if !MESH_CRYPTO_USE_MBEDTLS && !MESH_CRYPTO_USE_OPENSSL && !defined(MESH_RANDOM_U32_OVERRIDE) && !defined(MESHY_ALLOW_WEAK_RANDOM)
#error "meshy: no random source for packet ids. This build has no mbedtls (MESH_CRYPTO_USE_MBEDTLS=0) and no MESH_RANDOM_U32_OVERRIDE. Define MESH_RANDOM_U32_OVERRIDE as the name of a function returning uint32_t from a real RNG, or define MESHY_ALLOW_WEAK_RANDOM to accept std::rand() in a test build."
#endif

static inline uint32_t weakRandomU32() {
    static uint32_t stir = 0;
    // One call per statement: inside a single expression the order of the
    // three calls is up to the compiler.
    uint32_t a = static_cast<uint32_t>(std::rand());
    uint32_t b = static_cast<uint32_t>(std::rand());
    uint32_t c = static_cast<uint32_t>(std::rand());
    uint32_t v = (a << 17) ^ (b << 3) ^ c;
    v ^= now_ms_default() * 2654435761u;
    v ^= (++stir) * 0x9E3779B9u;
    return v;
}

// A number from a source fit to seed packet ids: the override, else the
// DRBG. Returns false, leaving *out alone, if neither can supply one.
static inline bool strongRandomU32(uint32_t* out) {
    if (out == nullptr) return false;
#ifdef MESH_RANDOM_U32_OVERRIDE
    *out = static_cast<uint32_t>(MESH_RANDOM_U32_OVERRIDE());
    return true;
#else
    return pkiRandomU32(out);
#endif
}

// A number for backoff: never fails.
static inline uint32_t randomU32() {
    uint32_t v = 0;
    if (strongRandomU32(&v)) return v;
    return weakRandomU32();
}

} // namespace meshy_detail

// ---------- DJB2 hash --------------------------------------------------------

static inline uint32_t meshDjb2Hash(const char* s) {
    uint32_t h = 5381u;
    if (s == nullptr) return h;
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(s); *p != 0; ++p) {
        h = (h * 33u) + static_cast<uint32_t>(*p);
    }
    return h;
}

// ---------- Frequency-slot math ---------------------------------------------

struct MeshFreqConfig {
    float    frequency_mhz;
    uint32_t channel_num;
    uint32_t num_channels;
};

static inline MeshFreqConfig meshCalcFrequency(const RegionDef* region,
                                               MeshModemPreset preset,
                                               const char* channel_name,
                                               int32_t slot_override = -1) {
    MeshFreqConfig out{};
    if (region == nullptr) return out;
    ModemParams pp = meshPresetParams(preset);
    float bw_mhz = pp.bw_khz / 1000.0f;

    // [SEC-14]: a band that is empty or backwards, or a bandwidth that is
    // not positive, has no channels. Converting such a quotient (negative,
    // infinite or NaN) to an unsigned integer is undefined. The comparisons
    // are written so that NaN fails them.
    if (!(bw_mhz > 0.0f) || !(region->freq_end > region->freq_start)) return out;
    float span = (region->freq_end - region->freq_start) / bw_mhz;
    if (!(span < 4.0e9f)) return out;
    uint32_t num_channels = static_cast<uint32_t>(span);
    if (num_channels == 0) num_channels = 1;

    uint32_t channel_num;
    if (slot_override >= 0 && static_cast<uint32_t>(slot_override) < num_channels) {
        channel_num = static_cast<uint32_t>(slot_override);
    } else {
        channel_num = meshDjb2Hash(channel_name) % num_channels;
    }

    out.frequency_mhz = region->freq_start + (bw_mhz / 2.0f) + (channel_num * bw_mhz);
    out.channel_num   = channel_num;
    out.num_channels  = num_channels;
    return out;
}

// ---------- Radio config -----------------------------------------------------

struct MeshRadioConfig {
    float    frequency_mhz;
    float    bandwidth_khz;
    uint8_t  spreading_factor;
    uint8_t  coding_rate;
    uint8_t  sync_word;
    int8_t   tx_power_dbm;
    uint16_t preamble_length;
};

static inline MeshRadioConfig meshBuildRadioConfig(MeshRegion region_id,
                                                   MeshModemPreset preset,
                                                   const char* channel_name,
                                                   int8_t tx_power = 0,
                                                   int32_t slot_override = -1) {
    const RegionDef* region = meshGetRegion(region_id);
    MeshFreqConfig freq = meshCalcFrequency(region, preset, channel_name, slot_override);
    ModemParams pp = meshPresetParams(preset);

    MeshRadioConfig cfg{};
    cfg.frequency_mhz    = freq.frequency_mhz;
    cfg.bandwidth_khz    = pp.bw_khz;
    cfg.spreading_factor = pp.sf;
    cfg.coding_rate      = pp.cr;
    cfg.sync_word        = MESH_SYNC_WORD;
    cfg.tx_power_dbm     = meshResolveTxPower(tx_power, region);
    cfg.preamble_length  = MESH_PREAMBLE_LENGTH;
    return cfg;
}

// ---------- Airtime / CSMA / rebroadcast delay ------------------------------

static inline uint32_t meshSlotTimeMs(MeshModemPreset preset) {
    ModemParams pp = meshPresetParams(preset);
    float t_sym_ms = static_cast<float>(1u << pp.sf) / pp.bw_khz;
    float cad_syms = static_cast<float>(MESH_NUM_SYM_CAD) + 0.5f;
    if (cad_syms < 2.25f) cad_syms = 2.25f;
    float slot = cad_syms * t_sym_ms + 7.6f;
    return static_cast<uint32_t>(slot + 0.5f);
}

static inline uint32_t meshTxDelayMs(MeshModemPreset preset, float channel_util_pct = 0.0f) {
    // [SEC-14]: `!(x <= hi)` is also true for NaN, which every ordinary
    // comparison lets through. An unknown utilization counts as a busy
    // channel, the cautious reading.
    if (!(channel_util_pct <= 100.0f)) channel_util_pct = 100.0f;
    if (channel_util_pct < 0.0f)       channel_util_pct = 0.0f;

    float cw_f = static_cast<float>(MESH_CW_MIN)
               + static_cast<float>(MESH_CW_MAX - MESH_CW_MIN) * (channel_util_pct / 100.0f);
    if (cw_f < MESH_CW_MIN) cw_f = MESH_CW_MIN;
    if (cw_f > MESH_CW_MAX) cw_f = MESH_CW_MAX;
    uint32_t cw = static_cast<uint32_t>(cw_f);

    uint32_t max_slots = 1u << cw;
    uint32_t r = meshy_detail::randomU32() % (max_slots == 0 ? 1u : max_slots);   // [VAL-3]
    return r * meshSlotTimeMs(preset);
}

// Contention-window exponent for a relay that heard the packet at `snr` dB.
// SNR is clamped to [-20, +10] and mapped linearly onto
// [MESH_CW_MIN, MESH_CW_MAX]: a weak (distant) reception gets a small
// window and so tends to relay first. The window itself is 2^cw slots.
//
// [SEC-14]: an SNR that is not a number gets the widest window, as a strong
// reception would: a node that does not know how well it heard a packet
// should not be the one to relay it first. It used to slip through both
// comparisons and reach a float-to-integer conversion, which is undefined
// for NaN.
static inline uint8_t meshRebroadcastCw(float snr) {
    float clamped = snr;
    if (!(clamped <= 10.0f)) clamped =  10.0f;   // also catches NaN
    if (clamped < -20.0f)    clamped = -20.0f;

    float cw_f = static_cast<float>(MESH_CW_MIN)
               + static_cast<float>(MESH_CW_MAX - MESH_CW_MIN) * ((clamped + 20.0f) / 30.0f);
    if (cw_f < MESH_CW_MIN) cw_f = MESH_CW_MIN;
    if (cw_f > MESH_CW_MAX) cw_f = MESH_CW_MAX;
    return static_cast<uint8_t>(cw_f);
}

// Earliest and latest delay meshRebroadcastDelayMs can return for a role.
// Both bounds are inclusive and both lie on the slot grid.
struct MeshDelayWindow {
    uint32_t min_ms;
    uint32_t max_ms;
};

// Relay timing tiers, in slots (slot = meshSlotTimeMs(preset)):
//
//   ROLE_CLIENT       2*CW_MAX              + [0, 2^cw)
//   ROLE_ROUTER_LATE  2*CW_MAX + 2^CW_MAX   + [0, 2^cw)
//   ROLE_CLIENT_MUTE  never relays (UINT32_MAX)
//
// with cw = meshRebroadcastCw(snr). The widest CLIENT window is 2^CW_MAX
// slots, so the CLIENT ceiling at any SNR is 2*CW_MAX + 2^CW_MAX - 1 slots.
//
// [AUD-06]: ROUTER_LATE starts one slot past that ceiling. Every ROUTER_LATE
// delay is therefore later than every CLIENT delay, whatever SNR either node
// saw, which is what lets clients hear each other and stand down before the
// late router fills in. Up to 1.0.1 the two roles drew from the same window.
static inline MeshDelayWindow meshRebroadcastWindowMs(MeshModemPreset preset, MeshRole role, float snr) {
    if (role == ROLE_CLIENT_MUTE) return MeshDelayWindow{ UINT32_MAX, UINT32_MAX };

    uint32_t slot_ms = meshSlotTimeMs(preset);
    uint32_t base_slots = 2u * MESH_CW_MAX;
    if (role == ROLE_ROUTER_LATE) base_slots += (1u << MESH_CW_MAX);

    uint32_t draw_slots = 1u << meshRebroadcastCw(snr);
    return MeshDelayWindow{ base_slots * slot_ms,
                            (base_slots + draw_slots - 1u) * slot_ms };
}

static inline uint32_t meshRebroadcastDelayMs(MeshModemPreset preset, MeshRole role, float snr) {
    if (role == ROLE_CLIENT_MUTE) return UINT32_MAX;

    MeshDelayWindow w = meshRebroadcastWindowMs(preset, role, snr);
    uint32_t slot_ms  = meshSlotTimeMs(preset);
    uint32_t max_slots = 1u << meshRebroadcastCw(snr);
    uint32_t r = meshy_detail::randomU32() % max_slots;   // [VAL-3]
    return w.min_ms + r * slot_ms;
}

// Standard Semtech LoRa airtime formula (AN1200.13), explicit-header + CRC.
// PL = total LoRa-frame bytes (16-byte mesh header + payload).
static inline uint32_t meshPacketAirtimeMs(MeshModemPreset preset, size_t total_bytes) {
    ModemParams pp = meshPresetParams(preset);
    float t_sym_ms = static_cast<float>(1u << pp.sf) / pp.bw_khz;

    float preamble_syms = static_cast<float>(MESH_PREAMBLE_LENGTH) + 4.25f;
    int de = (pp.bw_khz <= 125.0f && pp.sf >= 11) ? 1 : 0;
    // A LoRa frame carries at most 255 bytes. A longer length is counted as
    // 255, which also keeps the arithmetic below inside an int. [SEC-14]
    if (total_bytes > MESH_MAX_PAYLOAD) total_bytes = MESH_MAX_PAYLOAD;
    int PL = static_cast<int>(total_bytes);
    int num   = 8 * PL - 4 * static_cast<int>(pp.sf) + 28 + 16;   // +16 = CRC
    int denom = 4 * (static_cast<int>(pp.sf) - 2 * de);

    int payload_syms;
    if (num <= 0) {
        payload_syms = 8;
    } else {
        int ceil_div = (num + denom - 1) / denom;
        int term = ceil_div * static_cast<int>(pp.cr);
        if (term < 0) term = 0;
        payload_syms = 8 + term;
    }

    float airtime = (preamble_syms + static_cast<float>(payload_syms)) * t_sym_ms;
    return static_cast<uint32_t>(airtime + 0.5f);
}

// ---------- Packet ID generator ----------------------------------------------
//
// next() guarantees a non-zero return: id == 0 has special meaning (disables
// dedup tracking and request_id matching), so producing 0 from this generator
// would silently bypass both.
//
// A packet id has two jobs. With the sender's node number it is the AES-CTR
// nonce, so a node must never use one twice under the same key. And every
// node on the mesh drops a (sender, id) pair it has seen before, so an id
// that can be guessed ahead of time can be used up by someone else.
//
// [VAL-3]: init() starts from values drawn from the library's random source,
// so a node that reboots does not replay the ids, and with them the nonces,
// of its previous run.
//
// [SEC-03]: ids used to count up from that start. One overheard frame then
// gave away every id that would follow, and a bare 16-byte header carrying
// the next one, sent first, made every node that heard it drop the real
// packet as a duplicate. init() now runs the counter through a keyed
// permutation of the 32-bit values. A permutation never gives the same
// output for two inputs, so the ids still cannot collide with each other
// until 2^32 of them have been used (which independent random ids would do
// after tens of thousands), and without the key the next one cannot be
// worked out from the ones already sent.
//
// reseed(base) switches back to plain counting from `base`. That is for
// tests, which need to know the ids in advance, and for nothing else: an
// application that calls it gives the predictability back.
//
// An application that keeps state across reboots can rule out reuse
// entirely: save perm_key and position() and hand them to restore().

namespace meshy_detail {

// The permutation: an 8-round Feistel network over the two 16-bit halves of
// `x`. The round function is the first two bytes of
// AES-128(key, "id" || round || right half, little-endian || zeros).
// Returns false only if the AES call fails.
static inline bool permuteId(const uint8_t key[16], uint32_t x, uint32_t* out) {
    if (key == nullptr || out == nullptr) return false;
    uint16_t left  = static_cast<uint16_t>(x >> 16);
    uint16_t right = static_cast<uint16_t>(x & 0xFFFFu);
    for (uint8_t round = 0; round < 8; ++round) {
        uint8_t in[16] = { 'i', 'd', round,
                           static_cast<uint8_t>(right & 0xFFu),
                           static_cast<uint8_t>(right >> 8) };
        uint8_t e[16];
        if (!aesBlockEncrypt(key, 128, in, e)) return false;
        uint16_t f    = static_cast<uint16_t>(e[0] | (e[1] << 8));
        uint16_t next = static_cast<uint16_t>(left ^ f);
        left  = right;
        right = next;
    }
    *out = (static_cast<uint32_t>(left) << 16) | right;
    return true;
}

} // namespace meshy_detail

struct MeshPacketIdGen {
    uint32_t counter;
    uint32_t random_base;
    // False until the generator has been seeded from a source fit for
    // nonces. The TX builders refuse to build while it is false. [SEC-05]
    bool     ready;
    // True when ids come from the keyed permutation (after init or
    // restore), false when they simply count up (after reseed). [SEC-03]
    bool     permuted;
    uint8_t  perm_key[16];

    // Seed from the library's random source. Returns false, and leaves the
    // generator not ready, if no source fit for nonces is available; call
    // reseed() or restore() with values of your own, or init() again later.
    // (Returned void up to 1.0.1, when it could not fail because it fell
    // back to std::rand().) [SEC-05]
    bool init() {
        uint32_t w[5];
        bool strong = true;
        for (size_t i = 0; i < 5; ++i) {
            w[i] = 0;
            if (!meshy_detail::strongRandomU32(&w[i])) strong = false;
        }
#ifdef MESHY_ALLOW_WEAK_RANDOM
        if (!strong) {
            for (size_t i = 0; i < 5; ++i) w[i] = meshy_detail::weakRandomU32();
            strong = true;
        }
#endif
        counter     = 0;
        random_base = w[4];
        for (size_t i = 0; i < 4; ++i) meshWriteU32LE(perm_key + 4 * i, w[i]);
        permuted = strong;
        ready    = strong;
        meshy_detail::secureZero(w, sizeof(w));
        return ready;
    }

    // Count up from `base` (1 if base is 0): base, base + 1, ... For tests.
    void reseed(uint32_t base) {
        counter     = 0;
        random_base = (base == 0) ? 1 : base;
        permuted    = false;
        ready       = true;
        meshy_detail::secureZero(perm_key, sizeof(perm_key));
    }

    // Continue a permuted sequence saved from an earlier run: `key` is that
    // run's perm_key and `pos` its position() at the time. Ids then pick up
    // where they left off instead of starting somewhere new.
    void restore(const uint8_t key[16], uint32_t pos) {
        if (key == nullptr) return;
        std::memcpy(perm_key, key, sizeof(perm_key));
        counter     = 0;
        random_base = pos;
        permuted    = true;
        ready       = true;
    }

    // Where the sequence stands: the input the next id will be made from.
    uint32_t position() const { return random_base + counter; }

    uint32_t next() {
        uint32_t id;
        do {
            uint32_t x = random_base + (counter++);
            id = x;
            // If AES cannot be run the ids go back to counting. They stay
            // unique; they stop being unpredictable.
            if (permuted && !meshy_detail::permuteId(perm_key, x, &id)) {
                permuted = false;
                id = x;
            }
        } while (id == 0);
        return id;
    }
};

// ---------- Packet history (dedup) -------------------------------------------

struct MeshPacketHistoryRecord {
    uint32_t sender;
    uint32_t id;
    uint32_t rx_time_ms;
    uint8_t  highest_hop_limit;
    bool     outbound;   // we built this packet ourselves (noteOutbound)  [VAL-4]
};

struct MeshPacketHistory {
    MeshPacketHistoryRecord entries[MESH_CHANNELS_MAX_HISTORY];
    uint16_t count;
    uint16_t cursor;

    void init() {
        std::memset(entries, 0, sizeof(entries));
        count  = 0;
        cursor = 0;
    }
    void clear() { init(); }

    // id == 0 is "not deduplicable"; always returns false without updating.
    bool wasSeenRecently(uint32_t sender, uint32_t id, uint8_t hop_limit, bool with_update) {
        if (id == 0) return false;

        int found_index = -1;
        for (uint16_t i = 0; i < count; ++i) {
            if (entries[i].sender == sender && entries[i].id == id) {
                found_index = static_cast<int>(i);
                break;
            }
        }
        bool was_seen = (found_index >= 0);

        if (with_update) {
            uint32_t now = meshy_detail::now_ms_default();
            if (was_seen) {
                if (hop_limit > entries[found_index].highest_hop_limit) {
                    entries[found_index].highest_hop_limit = hop_limit;
                }
                entries[found_index].rx_time_ms = now;
            } else {
                entries[cursor].sender             = sender;
                entries[cursor].id                 = id;
                entries[cursor].highest_hop_limit  = hop_limit;
                entries[cursor].rx_time_ms         = now;
                entries[cursor].outbound           = false;
                cursor = (cursor + 1) % MESH_CHANNELS_MAX_HISTORY;
                if (count < MESH_CHANNELS_MAX_HISTORY) ++count;
            }
        }
        return was_seen;
    }

    // Record a packet this node originated, so that hearing it relayed back
    // is recognized as our own packet and not taken for a new one. [VAL-4]
    void noteOutbound(uint32_t our_node, uint32_t id, uint8_t hop_limit) {
        if (id == 0) return;
        wasSeenRecently(our_node, id, hop_limit, /*with_update=*/true);
        for (uint16_t i = 0; i < count; ++i) {
            if (entries[i].sender == our_node && entries[i].id == id) {
                entries[i].outbound = true;
                return;
            }
        }
    }

    // True if (sender, id) is in the history and was recorded by noteOutbound.
    bool isOutbound(uint32_t sender, uint32_t id) const {
        if (id == 0) return false;
        for (uint16_t i = 0; i < count; ++i) {
            if (entries[i].sender == sender && entries[i].id == id) return entries[i].outbound;
        }
        return false;
    }
};

// ---------- Outbound history -------------------------------------------------
//
// The ids of the packets this node originated, most recent
// MESH_MAX_OUTBOUND_HISTORY of them. It is what MeshRxResult::is_own_echo is
// decided from.
//
// [SEC-03]: these used to be flagged entries in the packet history above,
// which every received frame is written into. A hundred junk frames pushed
// them out, and the node's own packets, heard back from a relay, then looked
// like new messages from itself. Nothing received is ever written here.

#ifndef MESH_MAX_OUTBOUND_HISTORY
#define MESH_MAX_OUTBOUND_HISTORY 32
#endif

struct MeshOutboundHistory {
    uint32_t ids[MESH_MAX_OUTBOUND_HISTORY];
    uint16_t count;
    uint16_t cursor;

    void init() {
        std::memset(ids, 0, sizeof(ids));
        count  = 0;
        cursor = 0;
    }

    bool contains(uint32_t id) const {
        if (id == 0) return false;
        for (uint16_t i = 0; i < count; ++i) {
            if (ids[i] == id) return true;
        }
        return false;
    }

    void note(uint32_t id) {
        if (id == 0 || contains(id)) return;
        ids[cursor] = id;
        cursor = static_cast<uint16_t>((cursor + 1) % MESH_MAX_OUTBOUND_HISTORY);
        if (count < MESH_MAX_OUTBOUND_HISTORY) ++count;
    }
};

// Header-and-role-only relay gate; dedup is layered on top at the session level.
static inline bool shouldRebroadcast(const MeshRxPacket* p, MeshRole role, uint32_t our_node) {
    if (p == nullptr) return false;
    if (role == ROLE_CLIENT_MUTE) return false;
    if (p->from == our_node) return false;
    if (p->to   == our_node) return false;
    if (p->hop_limit == 0)   return false;
    if (p->id == 0)          return false;
    return true;
}

namespace meshy_detail {

// Shared body of the meshBuildRelay overloads: copy the frame, take one hop
// off hop_limit, and optionally stamp the relay_node byte.
static inline size_t buildRelayFrame(uint8_t* out_buf,
                                     const uint8_t* received_raw, size_t received_len,
                                     bool stamp_relay_node, uint8_t relay_node) {
    if (out_buf == nullptr || received_raw == nullptr) return 0;
    if (received_len < MESH_HEADER_LEN) return 0;
    if (received_len > MESH_MAX_PAYLOAD) return 0;
    uint8_t old_flags = received_raw[12];
    uint8_t old_hop   = old_flags & MESH_FLAGS_HOP_LIMIT_MASK;
    if (old_hop == 0) return 0;

    // memmove, so relaying a frame in place (out_buf == received_raw) is
    // defined. [SEC-14]
    std::memmove(out_buf, received_raw, received_len);
    out_buf[12] = static_cast<uint8_t>(
        (old_flags & ~MESH_FLAGS_HOP_LIMIT_MASK) | ((old_hop - 1) & MESH_FLAGS_HOP_LIMIT_MASK));
    if (stamp_relay_node) out_buf[15] = relay_node;
    return received_len;
}

} // namespace meshy_detail

// Build the frame to transmit when relaying `received_raw`: a verbatim copy
// with hop_limit decremented by 1 and header byte 15 (relay_node) set to the
// low byte of `our_node_num`. Returns the frame length, or 0 if the frame is
// shorter than a header, longer than MESH_MAX_PAYLOAD, or has no hops left.
// `out_buf` needs received_len bytes.
//
// [AUD-04]: every relaying node stamps relay_node with its own low byte so
// the next node can tell who it heard the packet from. The header is not
// covered by the AES-CTR nonce or the PKI authentication tag, so changing
// this byte in transit does not disturb decryption.
static inline size_t meshBuildRelay(uint8_t* out_buf,
                                    const uint8_t* received_raw, size_t received_len,
                                    uint32_t our_node_num) {
    return meshy_detail::buildRelayFrame(out_buf, received_raw, received_len,
                                         /*stamp_relay_node=*/true,
                                         static_cast<uint8_t>(our_node_num & 0xFFu));
}

// DEPRECATED after 1.0.1: leaves relay_node as received, so downstream nodes
// see the previous hop's byte instead of ours. Use the four-argument
// overload above, or MeshSession::buildRelay(). See docs/MIGRATION.md.
MESHY_DEPRECATED("meshBuildRelay(out, raw, len) does not stamp relay_node; "
                 "use meshBuildRelay(out, raw, len, our_node_num) or MeshSession::buildRelay()")
static inline size_t meshBuildRelay(uint8_t* out_buf,
                                    const uint8_t* received_raw, size_t received_len) {
    return meshy_detail::buildRelayFrame(out_buf, received_raw, received_len,
                                         /*stamp_relay_node=*/false, 0);
}

// Hop budget for the ACK we send in reply to a packet that arrived with the
// given hop_start / hop_limit. The ACK goes out with both of its own hop
// fields set to this value. [AUD-01]
//
//   hop_start > hop_limit        the packet took (hop_start - hop_limit)
//                                hops to reach us; give the ACK the same
//   hop_start == hop_limit != 0  heard direct from the sender: 0
//   hop_start == 0               the sender did not report where it
//                                started: MESH_HOP_RELIABLE
//   hop_start < hop_limit        not a consistent pair: MESH_HOP_RELIABLE
//
// Up to 1.0.1 every ACK went out with 0, so relays dropped it and a sender
// more than one hop away never saw it.
static inline uint8_t meshAckHopBudget(uint8_t hop_start, uint8_t hop_limit) {
    if (hop_start == 0 || hop_start < hop_limit) return MESH_HOP_RELIABLE;
    uint8_t taken = static_cast<uint8_t>(hop_start - hop_limit);
    return (taken > MESH_HOP_MAX) ? MESH_HOP_MAX : taken;
}

// ---------- MeshRxResult -----------------------------------------------------

// Filled by MeshSession::processRx. When processRx returns true, `packet`,
// `is_duplicate`, `is_own_echo` and `should_rebroadcast` are always valid. Everything that
// describes the decoded payload (`data`, `channel_idx`, `is_pki`, the
// routing fields, `key_mismatch`, `pki_downgraded`) is meaningful only when
// `decrypted` is true.
struct MeshRxResult {
    MeshRxPacket     packet;
    MeshData         data;
    int8_t           channel_idx;
    bool             decrypted;
    bool             is_pki;

    // Routing/ACK (§09)
    bool             is_ack_or_nak;
    bool             has_routing_error;
    MeshRoutingError routing_error;
    uint32_t         ack_for_packet_id;

    // Flooding/dedup (§10)
    bool             should_rebroadcast;

    // True when this packet has been here before: a neighbour's rebroadcast
    // of something we heard, or a sender's retransmission. The payload is
    // still decoded, and a want_ack packet addressed to us is still ACKed,
    // but the application should not deliver the message a second time.
    // [AUD-05]
    //
    // [SEC-03]: for a packet we could read, "been here before" means we
    // read this (from, id) before. A frame we could not read, a bare header
    // with the same numbers for instance, does not count against it: anyone
    // can send one, and it used to be enough to have the real message
    // marked a duplicate. For a packet we cannot read, the header is all
    // there is to go by, and any earlier frame with the same (from, id)
    // makes it one.
    bool             is_duplicate;

    // True when this packet is a NODEINFO carrying a public key that
    // differs from the one already pinned for its sender. The pinned key
    // was kept. See MeshNodeKeyStore. [AUD-03]
    bool             key_mismatch;

    // True when this is a packet we built ourselves, heard back from
    // another node: its sender is our node number and its id is one this
    // session issued. is_duplicate is set too, so an application that
    // delivers only non-duplicates will not show a user their own message.
    // Hearing an echo also means at least one node received the packet and
    // relayed it. Valid whenever processRx returns true. [VAL-4]
    bool             is_own_echo;

    // True when this is a message addressed to us that was readable with a
    // channel key, from a sender whose public key we hold as verified. That
    // sender could have used PKI, and a channel key proves only that the
    // author is on the channel, not who they are. The message is delivered
    // and ACKed as usual; whether to trust it is the application's call.
    // [SEC-07]
    bool             pki_downgraded;
};

// ---------- MeshSession ------------------------------------------------------

struct MeshSession {
    MeshRegion        region;
    MeshModemPreset   preset;
    MeshRole          role;
    uint32_t          node_num;
    int32_t           freq_slot;
    MeshChannelTable  channels;
    MeshPacketIdGen   id_gen;
    MeshPkiIdentity   pki;
    MeshNodeKeyStore  node_keys;

    // Three histories, kept apart so that what an outsider can write into
    // one cannot disturb the others. [SEC-03]
    //
    //   packet_history    every (from, id) heard, read or not. Decides
    //                     should_rebroadcast. Anyone can write to it by
    //                     transmitting; that is what a relay's memory is.
    //   rx_history        every (from, id) we have decoded. Decides
    //                     is_duplicate for a packet we can read. Only a
    //                     sender holding a key we accept can write to it.
    //   outbound_history  the ids we issued. Decides is_own_echo. Nothing
    //                     received writes to it.
    MeshPacketHistory   packet_history;
    MeshPacketHistory   rx_history;
    MeshOutboundHistory outbound_history;

    // Pull-model auto-ACK output buffer
    uint8_t pending_ack_buf[MESH_MAX_PAYLOAD];
    size_t  pending_ack_len;

    // If the library has no random source fit for packet ids, init() leaves
    // id_gen.ready false and the TX builders return 0 until the application
    // calls id_gen.reseed() or id_gen.restore(). txReady() reports it.
    // [SEC-05]
    void init(MeshRegion r, MeshModemPreset p, MeshRole rl, uint32_t node, int32_t slot = -1) {
        region    = r;
        preset    = p;
        role      = rl;
        node_num  = node;
        freq_slot = slot;
        channels.init(p);
        id_gen.init();
        pki.init();
        node_keys.init();
        packet_history.init();
        rx_history.init();
        outbound_history.init();
        pending_ack_len = 0;
        std::memset(pending_ack_buf, 0, sizeof(pending_ack_buf));
    }

    // True if the TX builders can issue packet ids. [SEC-05]
    bool txReady() const { return id_gen.ready; }

    MeshRadioConfig radioConfig(int8_t tx_power = 0) const {
        const char* name = (channels.count > 0)
                         ? channels.effectiveName(0)
                         : meshPresetName(preset);
        return meshBuildRadioConfig(region, preset, name, tx_power, freq_slot);
    }

    // ---- TX builders -------------------------------------------------------
    //
    // Every builder writes one complete frame to `out` and returns its
    // length, or 0 if the frame could not be built. `out` must hold
    // MESH_MAX_PAYLOAD (255) bytes. [AUD-07]: a message too large for one
    // frame returns 0; up to 1.0.1 buildTx could write 256 bytes and
    // buildDmTx up to 268.
    //
    // tx_hop_limit above MESH_HOP_MAX (7) is sent as 7. It used to be cut to
    // its low three bits, which turned 8 into 0 hops. [SEC-16]

    size_t buildTx(uint8_t channel_idx, uint32_t to,
                   MeshPortNum portnum, const uint8_t* payload, size_t plen,
                   bool want_ack, bool ok_to_mqtt, uint8_t* out,
                   uint8_t tx_hop_limit = MESH_HOP_RELIABLE) {
        if (channel_idx >= channels.count || out == nullptr) return 0;
        if (!id_gen.ready) return 0;                                  // [SEC-05]
        const MeshChannel& ch = channels.channels[channel_idx];
        // [SEC-06]: an inheriting channel with no primary yet has no key.
        // Sending on it would send in the clear what was meant to go out
        // under the primary's key.
        if (ch.key_pending) return 0;

        // AES-CTR adds no bytes, so the encoded Data may fill the frame.
        uint8_t data_buf[MESH_MAX_FRAME_PAYLOAD];
        meshy_detail::WipeOnExit wipe_data(data_buf, sizeof(data_buf));   // [SEC-10]
        size_t data_len = meshEncodeData(data_buf, sizeof(data_buf),
                                         portnum, payload, plen,
                                         /*want_response=*/false,
                                         ok_to_mqtt,
                                         /*request_id=*/0);
        if (data_len == 0) return 0;

        uint32_t pkt_id = id_gen.next();
        // `!= 0`, not `> 0`: a key whose length is not 0, 16 or 32 makes
        // meshEncrypt fail, and the frame is then not built at all rather
        // than sent in the clear. [AUD-10]
        if (ch.key.length != 0) {
            if (!meshEncrypt(&ch.key, node_num, pkt_id, data_buf, data_len)) return 0;
        }

        uint8_t hop = clampHops(tx_hop_limit);
        size_t n = meshBuildPacket(out, to, node_num, pkt_id,
                                   hop, hop, want_ack, /*via_mqtt=*/false,
                                   ch.hash, /*next_hop=*/0, /*relay_node=*/0,
                                   data_buf, data_len);
        if (n > 0) noteOutboundPacket(pkt_id, hop);
        return n;
    }

    // PKI direct message. The extra nonce comes from rand_fn, which cannot
    // report failure; it must be a working RNG. Prefer the overload below
    // unless the nonce has to be injected.
    size_t buildDmTx(uint32_t to_node, MeshPortNum portnum,
                     const uint8_t* payload, size_t plen,
                     bool want_ack, uint8_t* out,
                     uint32_t (*rand_fn)(void),
                     uint8_t tx_hop_limit = MESH_HOP_RELIABLE) {
        if (rand_fn == nullptr) return 0;
        return buildDmWithNonce(to_node, portnum, payload, plen, want_ack, out,
                                /*have_nonce=*/false, 0, rand_fn, tx_hop_limit);
    }

    // PKI direct message with the extra nonce drawn from the library DRBG.
    // Returns 0 if that draw fails. [SEC-11]
    size_t buildDmTx(uint32_t to_node, MeshPortNum portnum,
                     const uint8_t* payload, size_t plen,
                     bool want_ack, uint8_t* out,
                     uint8_t tx_hop_limit = MESH_HOP_RELIABLE) {
        uint32_t extra_nonce = 0;
        if (!meshy_detail::pkiRandomU32(&extra_nonce)) return 0;
        return buildDmWithNonce(to_node, portnum, payload, plen, want_ack, out,
                                /*have_nonce=*/true, extra_nonce, nullptr, tx_hop_limit);
    }

    size_t buildTextTx(uint8_t channel_idx, uint32_t to,
                       const char* text, bool want_ack, bool ok_to_mqtt,
                       uint8_t* out, uint8_t tx_hop_limit = MESH_HOP_RELIABLE) {
        if (text == nullptr) return 0;
        return buildTx(channel_idx, to, PORT_TEXT_MESSAGE,
                       reinterpret_cast<const uint8_t*>(text), std::strlen(text),
                       want_ack, ok_to_mqtt, out, tx_hop_limit);
    }

    size_t buildTextDm(uint32_t to_node, const char* text,
                       bool want_ack, uint8_t* out, uint32_t (*rand_fn)(void),
                       uint8_t tx_hop_limit = MESH_HOP_RELIABLE) {
        if (text == nullptr) return 0;
        return buildDmTx(to_node, PORT_TEXT_MESSAGE,
                         reinterpret_cast<const uint8_t*>(text), std::strlen(text),
                         want_ack, out, rand_fn, tx_hop_limit);
    }

    // The same, with the extra nonce drawn from the library DRBG. [SEC-11]
    size_t buildTextDm(uint32_t to_node, const char* text,
                       bool want_ack, uint8_t* out,
                       uint8_t tx_hop_limit = MESH_HOP_RELIABLE) {
        if (text == nullptr) return 0;
        return buildDmTx(to_node, PORT_TEXT_MESSAGE,
                         reinterpret_cast<const uint8_t*>(text), std::strlen(text),
                         want_ack, out, tx_hop_limit);
    }

    size_t buildNodeInfoTx(uint8_t channel_idx, uint32_t to,
                           const char* id, const char* long_name,
                           const char* short_name, uint16_t hw_model,
                           bool want_ack, bool ok_to_mqtt, uint8_t* out,
                           const uint8_t* public_key = nullptr,
                           uint8_t public_key_len = 0,
                           uint8_t tx_hop_limit = MESH_HOP_RELIABLE) {
        uint8_t inner[240];
        size_t ilen = meshEncodeUser(inner, sizeof(inner),
                                     id, long_name, short_name, hw_model,
                                     public_key, public_key_len);
        if (ilen == 0) return 0;
        return buildTx(channel_idx, to, PORT_NODEINFO,
                       inner, ilen, want_ack, ok_to_mqtt, out, tx_hop_limit);
    }

    // ---- Outbound bookkeeping ---------------------------------------------

    // Tell the session that this node originated a packet with this id.
    // The TX builders above and the auto-ACK do it themselves; call it for
    // frames built with meshBuildPacket directly. It is what lets processRx
    // recognize the packet when another node relays it back
    // (MeshRxResult::is_own_echo). [VAL-4]
    void noteOutboundPacket(uint32_t packet_id, uint8_t hop_limit = 0) {
        outbound_history.note(packet_id);
        packet_history.noteOutbound(node_num, packet_id, hop_limit);
    }

    // ---- Relay ------------------------------------------------------------

    // Frame to transmit when relaying a received frame, stamped with this
    // node's relay_node byte. Call it when processRx set
    // result.should_rebroadcast, with the same raw bytes processRx was
    // given, and transmit after meshRebroadcastDelayMs(preset, role, snr).
    // Returns the frame length, or 0 if the frame cannot be relayed. `out`
    // needs raw_len bytes, and may be the same buffer as `raw`. [AUD-04]
    size_t buildRelay(uint8_t* out, const uint8_t* raw, size_t raw_len) const {
        return meshBuildRelay(out, raw, raw_len, node_num);
    }

    // ---- RX path -----------------------------------------------------------
    //
    // Returns true if `raw` parsed as a mesh frame, false if it is too short
    // to be one (or `result` is null). A true return does NOT mean the
    // payload was decrypted: check result->decrypted before reading
    // result->data.
    //
    // [AUD-02]: relaying does not depend on decryption. A flooding mesh only
    // works if nodes pass on traffic they cannot read: channels they are not
    // on, and PKI DMs between other nodes, which only the recipient can
    // open. result->should_rebroadcast is therefore decided from the header,
    // our role and the packet history alone, and is valid whenever this
    // returns true. Up to 1.0.1 an undecryptable frame returned false with
    // should_rebroadcast left at false, so it was never relayed.
    //
    // Any ACK still waiting in the pending-ACK slot is discarded on entry;
    // drain it after every call (see the accessors below).
    bool processRx(const uint8_t* raw, size_t raw_len, float rssi, float snr,
                   MeshRxResult* result) {
        if (result == nullptr) return false;
        std::memset(result, 0, sizeof(*result));
        result->channel_idx = -1;

        // Discard any previously-queued ACK.
        pending_ack_len = 0;

        // 1. Parse header.
        if (!meshParsePacket(raw, raw_len, &result->packet)) return false;
        result->packet.rssi = rssi;
        result->packet.snr  = snr;

        // 2. What the header alone says. The relay history is written by
        //    every frame, read or not: a relay cannot tell them apart.
        bool heard = packet_history.wasSeenRecently(result->packet.from,
                                                    result->packet.id,
                                                    result->packet.hop_limit,
                                                    /*with_update=*/true);
        // Ours, heard back from a relay. The address alone is not enough:
        // anyone can put our node number in a header, so the id must be one
        // this session issued. [VAL-4]
        bool own = result->packet.from == node_num
                && outbound_history.contains(result->packet.id);
        result->is_own_echo  = own;
        result->is_duplicate = heard || own;

        // 3. Rebroadcast eligibility: header, role and history only. [AUD-02]
        result->should_rebroadcast =
            !heard && !own
            && shouldRebroadcast(&result->packet, role, node_num);

        // 4. Decrypt — try PKI when the addressing pattern fits, else channel-PSK probe.
        uint8_t plaintext_buf[240];
        meshy_detail::WipeOnExit wipe_plaintext(plaintext_buf, sizeof(plaintext_buf));   // [SEC-10]

        if (pki.initialized && meshIsPkiCandidate(&result->packet, node_num)) {
            size_t pn = meshTryPkiDecrypt(&result->packet, &pki, &node_keys, plaintext_buf);
            // The packet passed authentication under the key we hold for its
            // sender, which only the holder of the matching private key can
            // arrange. That raises the key above ones that were only heard.
            // It is not proof of who the sender is: see MeshNodeKeyStore.
            // [VAL-5] [SEC-02]
            if (pn > 0) node_keys.markVerified(result->packet.from);
            if (pn > 0 && meshDecodeData(plaintext_buf, pn, &result->data)) {
                result->decrypted   = true;
                result->is_pki      = true;
                result->channel_idx = -1;
            }
        }

        // A PKI candidate that did not open as PKI is still tried against
        // the channels. A channel whose hash byte happens to be 0 carries
        // unicast frames with exactly a PKI DM's header, and this is the
        // only way they are delivered. [SEC-07]
        if (!result->decrypted) {
            int ch_idx = channels.tryDecrypt(result->packet.payload,
                                             result->packet.payload_len,
                                             result->packet.channel_hash,
                                             result->packet.from,
                                             result->packet.id,
                                             plaintext_buf,
                                             /*out_key=*/nullptr,
                                             meshValidateData);
            if (ch_idx >= 0) {
                if (meshDecodeData(plaintext_buf, result->packet.payload_len,
                                   &result->data)) {
                    result->decrypted              = true;
                    result->channel_idx            = static_cast<int8_t>(ch_idx);
                    result->packet.channel_index   = static_cast<int8_t>(ch_idx);
                }
            }
        }

        // A frame we cannot read is still a frame: the caller relays it if
        // should_rebroadcast says so. Nothing below applies to it.
        if (!result->decrypted) return true;

        // 5. Now that the packet has been read, decide is_duplicate from
        //    what we have read before, not from what we have merely heard.
        //    [SEC-03]
        bool read_before = rx_history.wasSeenRecently(result->packet.from,
                                                      result->packet.id,
                                                      result->packet.hop_limit,
                                                      /*with_update=*/true);
        result->is_duplicate = read_before || own;
        if (result->is_duplicate) result->should_rebroadcast = false;

        // [SEC-07]: a message for us under a channel key, from a sender we
        // hold a verified public key for.
        result->pki_downgraded = !result->is_pki
                              && result->packet.to == node_num
                              && pki.initialized
                              && node_keys.isVerified(result->packet.from);

        // 6. Auto-learn keys from NODEINFO broadcasts (trust on first use).
        //    Never under our own node number: we hold our own key, and a
        //    NODEINFO claiming to be us is either our echo or a forgery.
        if (result->packet.from != node_num) {
            meshLearnNodeKey(&result->packet, &result->data, &node_keys,
                             &result->key_mismatch);
        }

        // 7. Surface ACK/NAK info.
        if (result->data.portnum == PORT_ROUTING) {
            MeshRouting r{};
            if (meshDecodeRouting(result->data.payload, result->data.payload_len, &r)) {
                result->is_ack_or_nak     = true;
                result->has_routing_error = r.has_error;
                result->routing_error     = r.error;
            }
            result->ack_for_packet_id = result->data.request_id;
        }

        // 8. Auto-ACK if asked. A duplicate is ACKed again on purpose: the
        //    sender retransmits under the same packet id when it missed our
        //    first ACK, and staying silent would leave it reporting a
        //    delivered message as failed. [AUD-05]
        //
        //    Three kinds of packet are never ACKed, whatever want_ack says.
        //    [SEC-08] [SEC-15]
        //      id 0             the ACK names the packet by its id, and 0
        //                       means "no id": such an ACK answers nothing,
        //                       and since id 0 is never deduplicated it
        //                       would be sent again for every copy.
        //      from ourselves   a frame carrying our own address as sender
        //                       and as destination; the ACK would be
        //                       addressed to us.
        //      an ACK or NAK    a routing packet that answers a request id.
        //                       Acknowledging those has two nodes that both
        //                       do it answering each other without end.
        bool answers_a_request = result->data.portnum == PORT_ROUTING
                              && result->data.request_id != 0;
        if (result->packet.to       == node_num
         && result->packet.from     != node_num
         && result->packet.id       != 0
         && result->packet.want_ack
         && !result->packet.via_mqtt
         && !answers_a_request) {
            buildAckFrame(*result);
        }
        return true;
    }

    // The same, for a frame that has been identified as Meshtastic
    // (meshy/identify.h). Only a frame carrying that tag converts: a
    // MeshCore frame does not compile here.
    bool processRx(meshy::MeshtasticBytes frame, float rssi, float snr,
                   MeshRxResult* result) {
        return processRx(frame.data(), frame.size(), rssi, snr, result);
    }

    // The relay of a tagged frame; see buildRelay above.
    size_t buildRelay(uint8_t* out, meshy::MeshtasticBytes frame) const {
        return meshBuildRelay(out, frame.data(), frame.size(), node_num);
    }

    // ---- Pending-ACK accessors --------------------------------------------
    //
    // The auto-ACK is a single slot, not a queue. processRx fills it when
    // the frame it just handled needs an ACK, and every processRx call
    // starts by emptying it, whether or not the new frame parses. Read and
    // transmit the pending ACK after each processRx call, before the next
    // one, or it is lost. [AUD-05]

    const uint8_t* pendingAckBytes() const {
        return pending_ack_len > 0 ? pending_ack_buf : nullptr;
    }
    size_t pendingAckLen() const { return pending_ack_len; }
    void   clearPendingAck()    { pending_ack_len = 0; }

private:
    static uint8_t clampHops(uint8_t hops) {
        return (hops > MESH_HOP_MAX) ? MESH_HOP_MAX : hops;
    }

    // Shared body of the buildDmTx overloads. The extra nonce is either
    // given (have_nonce) or drawn from rand_fn once everything else that can
    // fail has been checked.
    size_t buildDmWithNonce(uint32_t to_node, MeshPortNum portnum,
                            const uint8_t* payload, size_t plen,
                            bool want_ack, uint8_t* out,
                            bool have_nonce, uint32_t extra_nonce,
                            uint32_t (*rand_fn)(void), uint8_t tx_hop_limit) {
        if (out == nullptr) return 0;
        if (!have_nonce && rand_fn == nullptr) return 0;
        if (!pki.initialized) return 0;
        if (!id_gen.ready) return 0;                                  // [SEC-05]
        const uint8_t* their_pub = node_keys.getKey(to_node);
        if (their_pub == nullptr) return 0;

        // PKI adds MESH_PKI_OVERHEAD bytes, so the encoded Data is capped
        // 12 bytes short of the frame payload.
        uint8_t data_buf[MESH_PKI_MAX_PLAINTEXT];
        meshy_detail::WipeOnExit wipe_data(data_buf, sizeof(data_buf));   // [SEC-10]
        size_t data_len = meshEncodeData(data_buf, sizeof(data_buf),
                                         portnum, payload, plen,
                                         /*want_response=*/false,
                                         /*ok_to_mqtt=*/false,
                                         /*request_id=*/0);
        if (data_len == 0) return 0;

        uint8_t enc_buf[MESH_MAX_FRAME_PAYLOAD];
        uint32_t pkt_id = id_gen.next();
        if (!have_nonce) extra_nonce = rand_fn();
        size_t enc_len = meshy_detail::pkiEncryptWithExtraNonce(
                             pki.private_key, their_pub,
                             node_num, pkt_id,
                             data_buf, data_len,
                             enc_buf, extra_nonce);
        if (enc_len == 0) return 0;

        uint8_t hop = clampHops(tx_hop_limit);
        size_t n = meshBuildPacket(out, to_node, node_num, pkt_id,
                                   hop, hop, want_ack, /*via_mqtt=*/false,
                                   /*channel_hash=*/0, 0, 0,
                                   enc_buf, enc_len);
        if (n > 0) noteOutboundPacket(pkt_id, hop);
        return n;
    }

    // Build the auto-ACK frame for a successfully-decrypted want_ack packet
    // addressed to us. Writes into pending_ack_buf / pending_ack_len.
    bool buildAckFrame(const MeshRxResult& result) {
        if (!id_gen.ready) return false;                              // [SEC-05]

        // Inner Routing(NONE) → 0x18 0x00.
        MeshRouting r{ true, MESH_ROUTING_NONE };
        uint8_t routing_buf[8];
        size_t routing_len = meshEncodeRouting(routing_buf, sizeof(routing_buf), &r);
        if (routing_len == 0) return false;

        uint8_t data_buf[MESH_PKI_MAX_PLAINTEXT];
        bool ok_to_mqtt = (result.data.bitfield & 1u) != 0u;
        size_t data_len = meshEncodeData(data_buf, sizeof(data_buf),
                                         PORT_ROUTING,
                                         routing_buf, routing_len,
                                         /*want_response=*/false,
                                         ok_to_mqtt,
                                         /*request_id=*/result.packet.id);
        if (data_len == 0) return false;

        // [AUD-01]: give the ACK enough hops to retrace the path the packet
        // took. hop_limit and hop_start are both set to the budget so nodes
        // along the way can tell how far the ACK has travelled.
        uint8_t ack_hops = meshAckHopBudget(result.packet.hop_start,
                                            result.packet.hop_limit);

        if (result.is_pki) {
            const uint8_t* their_pub = node_keys.getKey(result.packet.from);
            if (their_pub == nullptr || !pki.initialized) return false;

            // [AUD-11]: no ACK at all is better than one encrypted under a
            // nonce the RNG did not actually produce.
            uint32_t extra_nonce = 0;
            if (!meshy_detail::pkiRandomU32(&extra_nonce)) return false;

            uint32_t ack_id = id_gen.next();
            uint8_t enc_buf[MESH_MAX_FRAME_PAYLOAD];
            size_t enc_len = meshy_detail::pkiEncryptWithExtraNonce(
                                 pki.private_key, their_pub,
                                 node_num, ack_id,
                                 data_buf, data_len,
                                 enc_buf, extra_nonce);
            if (enc_len == 0) return false;

            pending_ack_len = meshBuildPacket(pending_ack_buf,
                                              result.packet.from, node_num, ack_id,
                                              ack_hops, ack_hops,
                                              /*want_ack=*/false, /*via_mqtt=*/false,
                                              /*channel_hash=*/0,
                                              0, 0,
                                              enc_buf, enc_len);
            if (pending_ack_len != 0) noteOutboundPacket(ack_id, ack_hops);
            return pending_ack_len != 0;
        } else {
            // Channel-PSK path.
            int8_t ci = result.channel_idx;
            if (ci < 0 || static_cast<uint8_t>(ci) >= channels.count) return false;
            const MeshChannel& ch = channels.channels[ci];
            if (ch.key_pending) return false;                         // [SEC-06]

            uint32_t ack_id = id_gen.next();
            if (ch.key.length != 0) {
                if (!meshEncrypt(&ch.key, node_num, ack_id, data_buf, data_len)) return false;
            }

            pending_ack_len = meshBuildPacket(pending_ack_buf,
                                              result.packet.from, node_num, ack_id,
                                              ack_hops, ack_hops,
                                              /*want_ack=*/false, /*via_mqtt=*/false,
                                              ch.hash,
                                              0, 0,
                                              data_buf, data_len);
            if (pending_ack_len != 0) noteOutboundPacket(ack_id, ack_hops);
            return pending_ack_len != 0;
        }
    }
};

#endif // MESHY_RADIO_H
