/**
 * meshcore_node.h - this device as a MeshCore node: what it does with a
 * received frame, and the frames it sends. Built on meshy's MeshCore side
 * (components/meshy, <meshy/meshcore/meshcore.h>), which is written from
 * the protocol's specification and is unaffiliated with MeshCore.
 *
 * No radio, no tasks, no storage: the radio task (meshtastic_task.cpp) owns
 * those, and harness/meshy/test_meshcore.cpp runs this same code on a PC.
 *
 * What a node of this kind does (a companion that does not relay):
 *   receives  ADVERTs, whose signatures are checked and whose timestamps
 *             must be newer than the last one accepted for that key; their
 *             name and position make the contact list
 *             group text on the public channel
 *             text messages addressed to this node from a contact (the
 *             sender is named only by one byte of its key, so each contact
 *             with that byte is tried)
 *             ACKs, matched against the text messages this node sent
 *   sends     a signed ADVERT (name, no position), group text on the
 *             public channel, a text message to a contact; all as floods
 *   does not  relay anything (should_forward_flood is never asked: a
 *             companion node does not forward), answer requests, or send
 *             an ACK for a text message it receives: how one goes back is
 *             not in what meshy exposes yet (its ROADMAP, "retry and
 *             ACK-wait policy"). A sender will therefore retry and report
 *             the message as not delivered.
 *
 * The receive sequence follows meshy's pipeline.h (specification section
 * 18) without its forwarding steps.
 */
#pragma once

#include <meshy/meshcore/meshcore.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace mcnode {

namespace mc = meshy::meshcore;

// ── Radio settings ──────────────────────────────────────────────────────────
// Section 5 of the specification fixes the sync word (0x12), the preamble (16
// symbols), the CRC and the explicit header (mc::kLoRa*). Frequency, bandwidth
// and spreading factor are each network's own: the list below is the one
// meshy's T-Display-P4 sniffer uses (tests/device/t_display_p4_meshcore),
// regional settings from public community listings, with the specification's
// default; "us-ca" first because it is the one in use where this was written.
// The coding rate is 4/5 (mc::kDefaultCodingRate).
struct Preset {
    const char *name;
    uint32_t    freq_hz;
    uint32_t    bw_hz;
    uint8_t     sf;
};
inline constexpr Preset kPresets[] = {
    { "us-ca",        910525000u,  62500u,  7 },
    { "spec-default", mc::kDefaultFrequencyHz, mc::kDefaultBandwidthHz, mc::kDefaultSpreadingFactor },
    { "au-narrow",    916575000u,  62500u,  7 },
    { "au-mid",       915075000u, 125000u,  9 },
    { "au-wide",      915800000u, 250000u, 10 },
    { "nz",           917375000u,  62500u,  7 },
    { "eu-uk-narrow", 869618000u,  62500u,  8 },
};
inline constexpr int kPresetCount = (int)(sizeof kPresets / sizeof kPresets[0]);

inline const Preset &preset(int i) { return kPresets[(i >= 0 && i < kPresetCount) ? i : 0]; }

// LoRa time on air in ms (Semtech AN1200.13), for the TX timeout and the
// channel-busy estimate: explicit header, CRC on, coding rate 4/5, low data
// rate optimisation when a symbol lasts 16 ms or more.
inline uint32_t airtime_ms(const Preset &p, size_t len, uint16_t preamble = mc::kLoRaPreambleSymbols) {
    const double tsym = (double)(1u << p.sf) / (double)p.bw_hz * 1000.0;
    const int de = tsym >= 16.0 ? 1 : 0;
    const double num = 8.0 * (double)len - 4.0 * p.sf + 28 + 16;
    double n = num / (4.0 * (p.sf - 2 * de));
    long payload_syms = 8 + (n > 0 ? (long)((n == (long)n ? n : (long)n + 1)) * 5 : 0);
    return (uint32_t)((preamble + 4.25 + payload_syms) * tsym + 0.5);
}

// ── Node state ──────────────────────────────────────────────────────────────

inline constexpr int kMaxContacts   = 64;
inline constexpr int kNameMax       = 32;     // an ADVERT's whole app data is 32 bytes
inline constexpr int kPendingAcks   = 6;
inline constexpr size_t kTextMax    = 160;    // what this device lets one type and keeps

struct Contact {
    bool     used;
    uint8_t  pubkey[32];
    uint8_t  type;                // mc::AdvertType
    char     name[kNameMax + 1];
    bool     has_pos;
    double   lat, lon;
    uint32_t advert_ts;           // the sender's clock, from its last ADVERT
};

struct PendingAck {
    bool     used;
    uint8_t  crc[4];
    int      contact;
    uint32_t sent_ms;
};

struct Node {
    bool                             ready;
    mc::Identity                     id;
    uint8_t                          chan_secret[32];
    uint8_t                          chan_hash;
    mc::PacketHashDedup              seen;
    mc::AckCrcDedup                  acks;
    mc::AdvertMonotonicityTable<64>  adverts;
    Contact                          contacts[kMaxContacts];
    PendingAck                       pending[kPendingAcks];
};

// The number this device shows a MeshCore node by: the first four bytes of
// its public key, the prefix MeshCore users quote, in the "!xxxxxxxx" form
// the Meshtastic side uses.
inline uint32_t node_num_of(const uint8_t pk[32]) {
    return (uint32_t)pk[0] << 24 | (uint32_t)pk[1] << 16 | (uint32_t)pk[2] << 8 | pk[3];
}

// seed: this node's 32-byte Ed25519 seed (mc::generate_identity makes one;
// keep it). psk: the public channel's key.
inline mc::Status node_init(Node &n, const uint8_t seed[32], const uint8_t *psk, size_t psk_len) {
    // Field by field: a Node is about 10 kB, too much to build on a task's
    // stack and assign, and its tables are not plain bytes.
    n.ready = false;
    n.seen.clear();
    n.acks.clear();
    n.adverts.clear();
    std::memset(n.contacts, 0, sizeof n.contacts);
    std::memset(n.pending, 0, sizeof n.pending);
    std::memset(n.chan_secret, 0, sizeof n.chan_secret);
    n.chan_hash = 0;
    mc::Status s = mc::identity_from_seed(seed, n.id);
    if (s != mc::Status::Ok) return s;
    s = mc::channel_secret_from_psk(mc::const_byte_span{ psk, psk_len }, n.chan_secret);
    if (s != mc::Status::Ok) return s;
    s = mc::channel_hash_from_psk(mc::const_byte_span{ psk, psk_len }, n.chan_hash);
    if (s != mc::Status::Ok) return s;
    n.ready = true;
    return mc::Status::Ok;
}

// ── Receiving ───────────────────────────────────────────────────────────────

enum class Kind : uint8_t {
    Malformed,        // not a MeshCore frame this implementation accepts
    Duplicate,        // seen before (a relay of something heard, or our own coming back)
    NotForUs,         // a direct-route frame for others, a scoped flood, a TRACE
    Advert,           // a valid, newer ADVERT: contact added or updated
    AdvertRefused,    // signature bad, small-order key, or not newer than the last
    ChannelText,      // group text on the public channel
    DirectText,       // a text message to us from a contact
    Ack,              // an ACK; `ack_matched` when it answers one of ours
    Other,            // well formed, of a kind this node does not handle
};

struct RxEvent {
    Kind     kind;
    uint8_t  route_type, payload_type, hops;
    mc::Status status;            // for Malformed and the refusals
    int      contact;             // index into Node::contacts, or -1
    uint32_t from;                // node_num_of() the sender's key, 0 if unknown
    uint32_t timestamp;           // the sender's clock (ADVERT, text)
    uint8_t  txt_type;
    char     name[kNameMax + 1];  // ADVERT name; for group text the "name: " prefix
    char     text[kTextMax + 1];
    size_t   text_len;
    bool     has_pos;
    double   lat, lon;
    uint8_t  adv_type;
    bool     ack_matched;
    bool     new_contact;
};

namespace detail {

inline void copy_text(char *dst, size_t cap, const uint8_t *src, size_t len) {
    // The plaintext is zero-padded to a block: the text ends at the first NUL.
    size_t n = 0;
    while (n < len && src[n] != 0) n++;
    if (n > cap - 1) n = cap - 1;
    std::memcpy(dst, src, n);
    dst[n] = '\0';
}

inline int find_contact(const Node &n, const uint8_t pk[32]) {
    for (int i = 0; i < kMaxContacts; i++)
        if (n.contacts[i].used && std::memcmp(n.contacts[i].pubkey, pk, 32) == 0) return i;
    return -1;
}

inline int add_contact(Node &n, const uint8_t pk[32]) {
    int free_i = -1, oldest = 0;
    for (int i = 0; i < kMaxContacts; i++) {
        if (!n.contacts[i].used) { if (free_i < 0) free_i = i; continue; }
        if (n.contacts[i].advert_ts < n.contacts[oldest].advert_ts) oldest = i;
    }
    int i = free_i >= 0 ? free_i : oldest;     // full: the one heard from least recently
    std::memset(&n.contacts[i], 0, sizeof n.contacts[i]);
    n.contacts[i].used = true;
    std::memcpy(n.contacts[i].pubkey, pk, 32);
    return i;
}

inline void on_advert(Node &n, const mc::Frame &f, RxEvent &ev) {
    mc::Advert adv;
    ev.status = mc::decode_advert(f.payload, adv);
    if (ev.status != mc::Status::Ok) { ev.kind = Kind::Malformed; return; }
    ev.from = node_num_of(adv.pubkey);
    ev.timestamp = adv.timestamp;
    if (std::memcmp(adv.pubkey, n.id.pubkey, 32) == 0) { ev.kind = Kind::Duplicate; return; }   // ours, relayed
    if (!mc::verify_advert(adv)) { ev.kind = Kind::AdvertRefused; ev.status = mc::Status::SignatureInvalid; return; }
    if (!n.adverts.admit(adv.pubkey, adv.timestamp)) { ev.kind = Kind::AdvertRefused; return; }
    mc::AdvertAppData ad;
    if (mc::decode_advert_app_data(adv.app_data, ad) != mc::Status::Ok) ad = mc::AdvertAppData{};

    int c = find_contact(n, adv.pubkey);
    ev.new_contact = c < 0;
    if (c < 0) c = add_contact(n, adv.pubkey);
    Contact &k = n.contacts[c];
    k.type = ad.type;
    k.advert_ts = adv.timestamp;
    if (ad.has_name) copy_text(k.name, sizeof k.name, ad.name.data, ad.name.size);
    if (ad.has_lat_lon && (ad.latitude_e6 != 0 || ad.longitude_e6 != 0)) {
        k.has_pos = true;
        k.lat = ad.latitude_e6 / 1e6;
        k.lon = ad.longitude_e6 / 1e6;
    }
    ev.kind = Kind::Advert;
    ev.contact = c;
    ev.adv_type = k.type;
    std::memcpy(ev.name, k.name, sizeof ev.name);
    ev.has_pos = k.has_pos; ev.lat = k.lat; ev.lon = k.lon;
}

inline void on_group_text(Node &n, const mc::Frame &f, RxEvent &ev) {
    mc::ChanEncEnvelope env;
    ev.status = mc::decode_chan_enc_envelope(f.payload, env);
    if (ev.status != mc::Status::Ok) { ev.kind = Kind::Malformed; return; }
    if (env.channel_hash != n.chan_hash) { ev.kind = Kind::Other; return; }   // another channel
    uint8_t pt[mc::kChanEncMaxCiphertext];
    size_t pt_len = 0;
    ev.status = mc::chan_enc_decrypt(n.chan_secret, f.payload, mc::byte_span{ pt, sizeof pt }, &pt_len);
    if (ev.status != mc::Status::Ok) { ev.kind = Kind::Other; return; }       // same hash, other key
    mc::TxtMsgPlaintext msg;
    ev.status = mc::decode_txt_msg_plaintext(mc::const_byte_span{ pt, pt_len }, msg);
    if (ev.status != mc::Status::Ok) { ev.kind = Kind::Malformed; return; }
    ev.timestamp = msg.timestamp;
    ev.txt_type = msg.txt_type;
    char body[kTextMax + kNameMax + 3];
    copy_text(body, sizeof body, msg.body.data, msg.body.size);
    // A group text names its sender in the text: "name: message".
    const char *sep = std::strstr(body, ": ");
    if (sep && sep - body <= kNameMax) {
        std::memcpy(ev.name, body, (size_t)(sep - body));
        ev.name[sep - body] = '\0';
        sep += 2;
    } else {
        sep = body;
    }
    copy_text(ev.text, sizeof ev.text, (const uint8_t *)sep, std::strlen(sep));
    ev.text_len = std::strlen(ev.text);
    ev.kind = Kind::ChannelText;
}

inline void on_direct_text(Node &n, const mc::Frame &f, RxEvent &ev) {
    mc::PairEncEnvelope env;
    ev.status = mc::decode_pair_enc_envelope(f.payload, env);
    if (ev.status != mc::Status::Ok) { ev.kind = Kind::Malformed; return; }
    if (env.dest_hash != mc::identity_hash(n.id.pubkey)) { ev.kind = Kind::NotForUs; return; }
    uint8_t pt[mc::kMaxPacketPayload];
    size_t pt_len = 0;
    for (int i = 0; i < kMaxContacts; i++) {         // each contact whose key starts with that byte
        if (!n.contacts[i].used || mc::identity_hash(n.contacts[i].pubkey) != env.src_hash) continue;
        if (mc::pair_enc_decrypt(n.id.seed, n.contacts[i].pubkey, f.payload,
                                 mc::byte_span{ pt, sizeof pt }, &pt_len) != mc::Status::Ok) continue;
        mc::TxtMsgPlaintext msg;
        ev.status = mc::decode_txt_msg_plaintext(mc::const_byte_span{ pt, pt_len }, msg);
        if (ev.status != mc::Status::Ok) { ev.kind = Kind::Malformed; return; }
        ev.contact = i;
        ev.from = node_num_of(n.contacts[i].pubkey);
        ev.timestamp = msg.timestamp;
        ev.txt_type = msg.txt_type;
        std::memcpy(ev.name, n.contacts[i].name, sizeof ev.name);
        copy_text(ev.text, sizeof ev.text, msg.body.data, msg.body.size);
        ev.text_len = std::strlen(ev.text);
        ev.kind = Kind::DirectText;
        return;
    }
    ev.kind = Kind::Other;      // for us, from nobody we have an ADVERT of
}

inline void on_ack(Node &n, const mc::Frame &f, RxEvent &ev) {
    mc::AckDecoded ack;
    ev.status = mc::decode_ack_lenient(f.payload, ack);
    if (ev.status != mc::Status::Ok) { ev.kind = Kind::Malformed; return; }
    ev.kind = Kind::Ack;
    for (int i = 0; i < kPendingAcks; i++) {
        if (n.pending[i].used && std::memcmp(n.pending[i].crc, ack.crc, 4) == 0) {
            n.pending[i].used = false;
            ev.ack_matched = true;
            ev.contact = n.pending[i].contact;
            if (ev.contact >= 0) {
                ev.from = node_num_of(n.contacts[ev.contact].pubkey);
                std::memcpy(ev.name, n.contacts[ev.contact].name, sizeof ev.name);
            }
            return;
        }
    }
}

} // namespace detail

// One received frame (the radio's bytes, CRC good). Fills `ev`.
inline void handle_frame(Node &n, const uint8_t *buf, size_t len, RxEvent &ev) {
    std::memset(&ev, 0, sizeof ev);
    ev.contact = -1;
    mc::Frame f;
    ev.status = mc::decode_frame(mc::const_byte_span{ buf, len }, f);
    if (ev.status != mc::Status::Ok) { ev.kind = Kind::Malformed; return; }
    ev.route_type = f.route_type;
    ev.payload_type = f.payload_type;
    ev.hops = mc::hop_count_from_path_byte(f.path_length_byte);
    if (mc::is_flood_trace_drop(f)) { ev.kind = Kind::NotForUs; return; }
    uint8_t h[8];
    if (mc::packet_hash(f, h) != mc::Status::Ok) { ev.kind = Kind::Malformed; return; }
    if (f.payload_type == (uint8_t)mc::PayloadType::Trace) { ev.kind = Kind::NotForUs; return; }

    const mc::DirectRouteRole role = mc::direct_route_role(f, n.id.pubkey);
    if (role == mc::DirectRouteRole::Drop) { ev.kind = Kind::NotForUs; return; }
    if (role == mc::DirectRouteRole::Relay || role == mc::DirectRouteRole::OffPath) {
        // A direct ACK passing by goes to the application whatever dedup says.
        if (mc::is_direct_ack_early_delivery(f)) detail::on_ack(n, f, ev);
        if (ev.kind != Kind::Ack || !ev.ack_matched) ev.kind = Kind::NotForUs;
        return;
    }
    if (!mc::matches_any_transport_scope(f, nullptr, 0)) { ev.kind = Kind::NotForUs; return; }
    const bool dup = mc::already_seen(f, h, n.seen, n.acks);
    mc::mark_seen(f, h, n.seen, n.acks);
    if (dup) { ev.kind = Kind::Duplicate; return; }

    switch ((mc::PayloadType)f.payload_type) {
        case mc::PayloadType::Advert: detail::on_advert(n, f, ev);      break;
        case mc::PayloadType::GrpTxt: detail::on_group_text(n, f, ev);  break;
        case mc::PayloadType::TxtMsg: detail::on_direct_text(n, f, ev); break;
        case mc::PayloadType::Ack:    detail::on_ack(n, f, ev);         break;
        default:                      ev.kind = Kind::Other;            break;
    }
}

// ── Sending ─────────────────────────────────────────────────────────────────
// Each returns the frame's length (out: mc::kMaxFrameSize bytes), or 0. The
// frame is marked seen, so its copies relayed back count as duplicates.

namespace detail {
inline size_t finish_flood(Node &n, mc::PayloadType type, const uint8_t *payload, size_t plen, uint8_t *out) {
    mc::Frame f;
    f.route_type = (uint8_t)mc::RouteType::Flood;
    f.payload_type = (uint8_t)type;
    f.payload_version = 0;
    f.has_transport_codes = false;
    f.transport_code_1 = f.transport_code_2 = 0;
    f.path_length_byte = mc::pack_path_length_byte(0, 0);   // no hops yet, 1-byte hashes
    f.path = mc::const_byte_span{ nullptr, 0 };
    f.payload = mc::const_byte_span{ payload, plen };
    size_t len = 0;
    if (mc::encode_frame(f, mc::byte_span{ out, mc::kMaxFrameSize }, &len) != mc::Status::Ok) return 0;
    mc::Frame g;
    uint8_t h[8];
    if (mc::decode_frame(mc::const_byte_span{ out, len }, g) == mc::Status::Ok &&
        mc::packet_hash(g, h) == mc::Status::Ok)
        mc::mark_seen(g, h, n.seen, n.acks);
    return len;
}
} // namespace detail

// A signed ADVERT: this node's key, `timestamp` (seconds since 1970, from a
// clock that only goes forward: receivers refuse one not newer than the last),
// type Chat, and `name`. No position.
inline size_t build_advert(Node &n, uint32_t timestamp, const char *name, uint8_t *out) {
    if (!n.ready) return 0;
    mc::AdvertAppData ad{};
    ad.type = (uint8_t)mc::AdvertType::Chat;
    ad.has_name = name && *name;
    size_t name_len = name ? std::strlen(name) : 0;
    if (name_len > kNameMax - 1) name_len = kNameMax - 1;      // the flags byte takes one of the 32
    ad.name = mc::const_byte_span{ (const uint8_t *)name, name_len };
    uint8_t app[mc::kAdvertMaxAppData];
    size_t app_len = 0;
    if (mc::encode_advert_app_data(ad, mc::byte_span{ app, sizeof app }, &app_len) != mc::Status::Ok) return 0;
    mc::Advert adv;
    std::memcpy(adv.pubkey, n.id.pubkey, 32);
    adv.timestamp = timestamp;
    adv.app_data = mc::const_byte_span{ app, app_len };
    if (mc::sign_advert(n.id.seed, adv) != mc::Status::Ok) return 0;
    uint8_t payload[mc::kMaxPacketPayload];
    size_t plen = 0;
    if (mc::encode_advert(adv, mc::byte_span{ payload, sizeof payload }, &plen) != mc::Status::Ok) return 0;
    return detail::finish_flood(n, mc::PayloadType::Advert, payload, plen, out);
}

// Group text on the public channel, sent as "name: text".
inline size_t build_channel_text(Node &n, uint32_t timestamp, const char *name, const char *text, uint8_t *out) {
    if (!n.ready || !text) return 0;
    char body[mc::kChanEncMaxCiphertext];
    int bl = std::snprintf(body, sizeof body, "%s: %s", name && *name ? name : "?", text);
    if (bl < 0 || (size_t)bl >= sizeof body) return 0;
    mc::TxtMsgPlaintext msg{};
    msg.timestamp = timestamp;
    msg.txt_type = (uint8_t)mc::TxtType::Plain;
    msg.attempt = 0;
    msg.body = mc::const_byte_span{ (const uint8_t *)body, (size_t)bl };
    uint8_t pt[mc::kChanEncMaxCiphertext];
    size_t pt_len = 0;
    if (mc::encode_txt_msg_plaintext(msg, mc::byte_span{ pt, sizeof pt }, &pt_len) != mc::Status::Ok) return 0;
    uint8_t payload[mc::kMaxPacketPayload];
    size_t plen = 0;
    if (mc::chan_enc_encrypt(n.chan_secret, n.chan_hash, mc::const_byte_span{ pt, pt_len },
                             mc::byte_span{ payload, sizeof payload }, &plen) != mc::Status::Ok) return 0;
    return detail::finish_flood(n, mc::PayloadType::GrpTxt, payload, plen, out);
}

// A text message to contact `c`. Its ACK, when one comes, is matched by
// handle_frame (Kind::Ack, ack_matched).
inline size_t build_direct_text(Node &n, int c, uint32_t timestamp, const char *text, uint32_t now_ms, uint8_t *out) {
    if (!n.ready || !text || c < 0 || c >= kMaxContacts || !n.contacts[c].used) return 0;
    const uint8_t *peer = n.contacts[c].pubkey;
    mc::TxtMsgPlaintext msg{};
    msg.timestamp = timestamp;
    msg.txt_type = (uint8_t)mc::TxtType::Plain;
    msg.attempt = 0;
    msg.body = mc::const_byte_span{ (const uint8_t *)text, std::strlen(text) };
    uint8_t pt[mc::kTxtMsgMaxPlaintext];
    size_t pt_len = 0;
    if (mc::encode_txt_msg_plaintext(msg, mc::byte_span{ pt, sizeof pt }, &pt_len) != mc::Status::Ok) return 0;
    uint8_t payload[mc::kMaxPacketPayload];
    size_t plen = 0;
    if (mc::pair_enc_encrypt(n.id.seed, peer, mc::identity_hash(peer), mc::identity_hash(n.id.pubkey),
                             mc::const_byte_span{ pt, pt_len }, mc::byte_span{ payload, sizeof payload },
                             &plen) != mc::Status::Ok) return 0;
    // The ACK names the message by a CRC over it as sent, with our key.
    uint8_t crc[4];
    if (mc::compute_ack_crc_txt_plain(timestamp, mc::txt_wire_flags(msg.txt_type, msg.attempt), msg.body,
                                      n.id.pubkey, crc) != mc::Status::Ok) return 0;
    size_t len = detail::finish_flood(n, mc::PayloadType::TxtMsg, payload, plen, out);
    if (len) {
        int slot = 0;                                  // a free slot, else the oldest
        for (int i = 0; i < kPendingAcks; i++) {
            if (!n.pending[i].used) { slot = i; break; }
            if ((int32_t)(n.pending[i].sent_ms - n.pending[slot].sent_ms) < 0) slot = i;
        }
        n.pending[slot].used = true;
        std::memcpy(n.pending[slot].crc, crc, 4);
        n.pending[slot].contact = c;
        n.pending[slot].sent_ms = now_ms;
    }
    return len;
}

// Contact by its "!xxxxxxxx" number or by name (case-insensitive). Returns
// the index, -1 for none, -2 when several names match.
inline int find_contact(const Node &n, const char *who) {
    if (!who || !*who) return -1;
    const char *hex = who[0] == '!' ? who + 1 : who;
    if (std::strlen(hex) == 8) {
        char *end = nullptr;
        unsigned long v = std::strtoul(hex, &end, 16);
        if (end && *end == '\0')
            for (int i = 0; i < kMaxContacts; i++)
                if (n.contacts[i].used && node_num_of(n.contacts[i].pubkey) == (uint32_t)v) return i;
    }
    if (who[0] == '!') return -1;
    int found = -1;
    for (int i = 0; i < kMaxContacts; i++) {
        if (!n.contacts[i].used || !n.contacts[i].name[0]) continue;
        const char *a = n.contacts[i].name, *b = who;
        while (*a && *b && (*a | 0x20) == (*b | 0x20)) { a++; b++; }
        if (*a || *b) continue;
        if (found >= 0) return -2;
        found = i;
    }
    return found;
}

inline const char *kind_name(Kind k) {
    switch (k) {
        case Kind::Malformed: return "malformed"; case Kind::Duplicate: return "duplicate";
        case Kind::NotForUs: return "not for us"; case Kind::Advert: return "advert";
        case Kind::AdvertRefused: return "advert refused"; case Kind::ChannelText: return "channel text";
        case Kind::DirectText: return "direct text"; case Kind::Ack: return "ack";
        case Kind::Other: return "other";
    }
    return "?";
}

} // namespace mcnode
