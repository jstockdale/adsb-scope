/**
 * meshcore_node.h - this device as a MeshCore node: what it does with a
 * received frame, and the frames it sends. Built on meshy's MeshCore side
 * (components/meshy, <meshy/meshcore/meshcore.h>), which is written from
 * the protocol's specification and is unaffiliated with MeshCore.
 *
 * No radio, no tasks, no storage: the radio task (meshtastic_task.cpp) owns
 * those, and harness/meshy/test_meshcore.cpp runs this same code on a PC.
 *
 * What a node of this kind does (a companion that does not relay). "Author
 * Qn" is an answer of the specification's author to adsb-scope's questions
 * of 2026-12-20 (docs/MESHCORE.md):
 *   receives  ADVERTs: signature checked, a timestamp not newer than the
 *             last for that key refused; name and position make the
 *             contact list
 *             group text on the public channel
 *             text messages addressed to this node from a contact (the
 *             sender is named by one byte of its key, so each contact with
 *             that byte is tried); one from a sender with no ADVERT yet is
 *             held for 300 s and opened when its ADVERT comes (Author Q12)
 *             ACKs, and PATH returns carrying an ACK, matched against the
 *             text messages this node sent; a PATH return also gives the
 *             route to that contact
 *             scoped floods are processed like floods: the transport code
 *             is a forwarding filter (Author Q13)
 *   answers  a plain text message with the 6-byte ACK (checksum, 0x00, a
 *             random byte), a signed one with the 4-byte ACK, a CLI one
 *             not at all (Author Q1, Q4). One that came by flood is
 *             answered with a PATH return (section 11.11) carrying the
 *             path it took and the ACK, by flood; one that came direct
 *             with a direct ACK along the stored route back. The caller
 *             sends it 200 ms after the message arrived (Author Q2)
 *   sends     a signed ADVERT (name, no position), zero-hop or by flood;
 *             group text on the public channel; text messages to a
 *             contact, direct along its route when one is known (Follow-up
 *             2), else by flood, repeated with the next `attempt` when no
 *             ACK comes, until attempt 7 (Author Q5)
 *   remembers 160 packet hashes, every type, ACKs included (Author Q6)
 *   does not  relay anything (should_forward_flood is never asked)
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
inline constexpr int kAdvertNameMax = 31;     // with only the type byte beside it (Author Q8)
inline constexpr int kOutMsgs       = 4;      // our text messages waiting for an ACK
inline constexpr int kMaxAttempt    = 7;      // the last attempt sent (Author Q5)
inline constexpr int kHeld          = 4;      // messages from senders with no ADVERT yet
inline constexpr uint32_t kHoldMs   = 300000; // how long one is held (Author Q12)
inline constexpr uint32_t kAckDelayMs = 200;  // after the message arrived (Author Q2)
inline constexpr size_t kTextMax    = 160;    // what this device lets one type and keeps

struct Contact {
    bool     used;
    uint8_t  pubkey[32];
    uint8_t  type;                // mc::AdvertType
    char     name[kNameMax + 1];
    bool     has_pos;
    double   lat, lon;
    uint32_t advert_ts;           // the sender's clock, from its last ADVERT
    bool     has_route;           // a direct route to it is known (from a flood it sent, or a PATH return)
    uint8_t  route_len_byte;      // section 6.4 packing: hash size code and hop count
    uint8_t  route[mc::kMaxPath]; // first hop (nearest us) first
};

// One of our text messages, until its ACK comes or the last attempt is spent.
struct OutMsg {
    bool     used;
    int      contact;
    uint32_t timestamp;           // the same in every attempt
    uint8_t  attempt;             // the last one sent
    uint8_t  crc[kMaxAttempt + 1][4];   // the ACK checksum of each attempt sent
    uint32_t next_ms;             // when the next attempt is due
    bool     direct;              // sent along the contact's route, not by flood
    char     text[kTextMax + 1];
};

// The one history of packets seen (Author Q6, R7.Q4; specification section
// 7.1): 160 packet hashes of 8 bytes, every packet type, ACKs included,
// replaced oldest first, a hit not reordering anything. meshy at our pin
// keeps two (packet hashes, and ACK checksums apart); its maintainers will
// change that when the ruling lands there. This one follows the author.
inline constexpr int kSeenSlots = 160;
struct SeenRing {
    uint8_t  hash[kSeenSlots][8];
    uint16_t count;               // slots filled, up to kSeenSlots
    uint16_t next;                // the slot the next hash goes into
    void clear() { std::memset(this, 0, sizeof *this); }
    bool contains(const uint8_t h[8]) const {
        for (int i = 0; i < count; i++)
            if (std::memcmp(hash[i], h, 8) == 0) return true;
        return false;
    }
    // Returns true if it was there already (and then adds nothing).
    bool check_and_add(const uint8_t h[8]) {
        if (contains(h)) return true;
        std::memcpy(hash[next], h, 8);
        next = (uint16_t)((next + 1) % kSeenSlots);
        if (count < kSeenSlots) count++;
        return false;
    }
};

struct Held {
    bool     used;
    uint32_t at_ms;
    uint8_t  len;
    uint8_t  frame[mc::kMaxFrameSize];
};

struct Node {
    bool                             ready;
    mc::Identity                     id;
    uint8_t                          chan_secret[32];
    uint8_t                          chan_hash;
    SeenRing                         seen;
    mc::AdvertMonotonicityTable<64>  adverts;
    Contact                          contacts[kMaxContacts];
    OutMsg                           out[kOutMsgs];
    Held                             held[kHeld];
    uint32_t                       (*rand32)(void);   // random numbers: the 6-byte ACK's last byte
};

// The number this device shows a MeshCore node by: the first four bytes of
// its public key, the prefix MeshCore users quote, in the "!xxxxxxxx" form
// the Meshtastic side uses.
inline uint32_t node_num_of(const uint8_t pk[32]) {
    return (uint32_t)pk[0] << 24 | (uint32_t)pk[1] << 16 | (uint32_t)pk[2] << 8 | pk[3];
}

// seed: this node's 32-byte Ed25519 seed (mc::generate_identity makes one;
// keep it). psk: the public channel's key. rand32: a source of random
// numbers (the hardware RNG on the device).
inline mc::Status node_init(Node &n, const uint8_t seed[32], const uint8_t *psk, size_t psk_len,
                            uint32_t (*rand32)(void)) {
    // Field by field: a Node is about 13 kB, too much to build on a task's
    // stack and assign, and its tables are not plain bytes.
    n.ready = false;
    n.seen.clear();
    n.adverts.clear();
    std::memset(n.contacts, 0, sizeof n.contacts);
    std::memset(n.out, 0, sizeof n.out);
    std::memset(n.held, 0, sizeof n.held);
    std::memset(n.chan_secret, 0, sizeof n.chan_secret);
    n.chan_hash = 0;
    n.rand32 = rand32;
    if (!rand32) return mc::Status::InvalidArgument;
    mc::Status s = mc::identity_from_seed(seed, n.id);
    if (s != mc::Status::Ok) return s;
    s = mc::channel_secret_from_psk(mc::const_byte_span{ psk, psk_len }, n.chan_secret);
    if (s != mc::Status::Ok) return s;
    s = mc::channel_hash_from_psk(mc::const_byte_span{ psk, psk_len }, n.chan_hash);
    if (s != mc::Status::Ok) return s;
    n.ready = true;
    return mc::Status::Ok;
}

// A name as MeshCore nodes accept it (Author Q8, Q10): without the
// characters [ ] \ : , ? * (receivers may refuse a name with one), and cut
// to `max_bytes` at a UTF-8 character boundary, never inside a character.
inline size_t clean_name(const char *in, char *out, size_t max_bytes) {
    size_t o = 0;
    for (size_t i = 0; in && in[i] && o < max_bytes; ) {
        const unsigned char c = (unsigned char)in[i];
        if (std::strchr("[]\\:,?*", c) && c < 0x80) { i++; continue; }
        size_t n = c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 1;
        if (n > 1) {                                   // a whole, well-formed character or nothing
            size_t k = 1;
            while (k < n && in[i + k] && ((unsigned char)in[i + k] & 0xC0) == 0x80) k++;
            if (k != n) { i += k; continue; }
        }
        if (o + n > max_bytes) break;
        std::memcpy(out + o, in + i, n);
        o += n; i += n;
    }
    out[o] = '\0';
    while (o > 0 && out[o - 1] == ' ') out[--o] = '\0';
    return o;
}

// ── Receiving ───────────────────────────────────────────────────────────────

enum class Kind : uint8_t {
    Malformed,        // not a MeshCore frame this implementation accepts
    Duplicate,        // seen before (a relay of something heard, or our own coming back)
    NotForUs,         // a direct-route frame for others, a TRACE
    Advert,           // a valid, newer ADVERT: contact added or updated
    AdvertRefused,    // signature bad, small-order key, or not newer than the last
    ChannelText,      // group text on the public channel
    DirectText,       // a text message to us from a contact
    Held,             // a text message to us from a sender with no ADVERT yet: kept for kHoldMs
    Ack,              // an ACK (alone or in a PATH return); `ack_matched` when it answers one of ours
    Route,            // a PATH return without an ACK: the route to a contact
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
    uint8_t  attempt;             // text: the sender's attempt; ACK: which of ours it answered
    char     name[kNameMax + 1];  // ADVERT name; for group text the "name: " prefix
    char     text[kTextMax + 1];
    size_t   text_len;
    bool     has_pos;
    double   lat, lon;
    uint8_t  adv_type;
    bool     ack_matched;
    bool     new_contact;
    // The answer to send kAckDelayMs after this frame arrived, if any (an
    // ACK for a text message): reply_len bytes of reply. reply_how says
    // which kind ("path return" / "direct ACK"); no_reply_why, when there
    // is none for a text message, says why.
    size_t      reply_len;
    uint8_t     reply[mc::kMaxFrameSize];
    const char *reply_how;
    const char *no_reply_why;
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

// The text as the ACK checksum covers it: to the first zero byte or the end,
// no terminator (Author Q1, gotcha 4). meshy's decoder at d33fd14 already
// ends the body at the zero byte, so this changes nothing there; it keeps
// the rule if a later decoder hands over the padding too.
inline mc::const_byte_span text_bytes(mc::const_byte_span body) {
    size_t n = 0;
    while (n < body.size && body.data[n] != 0) n++;
    return mc::const_byte_span{ body.data, n };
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
    for (int k = 0; k < kOutMsgs; k++)          // our messages to the one replaced are moot
        if (n.out[k].used && n.out[k].contact == i) n.out[k].used = false;
    std::memset(&n.contacts[i], 0, sizeof n.contacts[i]);
    n.contacts[i].used = true;
    std::memcpy(n.contacts[i].pubkey, pk, 32);
    return i;
}

// A frame we built is marked seen, so its copies relayed back count as
// duplicates (specification section 19 step 4).
inline void mark_own(Node &n, const uint8_t *frame, size_t len) {
    mc::Frame g;
    uint8_t h[8];
    if (mc::decode_frame(mc::const_byte_span{ frame, len }, g) == mc::Status::Ok &&
        mc::packet_hash(g, h) == mc::Status::Ok)
        n.seen.check_and_add(h);
}

inline size_t finish(Node &n, mc::RouteType route, mc::PayloadType type, uint8_t path_len_byte,
                     const uint8_t *path, size_t path_size, const uint8_t *payload, size_t plen, uint8_t *out) {
    mc::Frame f;
    f.route_type = (uint8_t)route;
    f.payload_type = (uint8_t)type;
    f.payload_version = 0;
    f.has_transport_codes = false;
    f.transport_code_1 = f.transport_code_2 = 0;
    f.path_length_byte = path_len_byte;
    f.path = mc::const_byte_span{ path, path_size };
    f.payload = mc::const_byte_span{ payload, plen };
    size_t len = 0;
    if (mc::encode_frame(f, mc::byte_span{ out, mc::kMaxFrameSize }, &len) != mc::Status::Ok) return 0;
    mark_own(n, out, len);
    return len;
}

// The path a flood took, sender first, reversed: the direct route back to
// the sender, first hop (nearest us) first. Hash size kept.
inline void store_route_from_flood(Contact &k, const mc::Frame &f) {
    const uint8_t hops = mc::hop_count_from_path_byte(f.path_length_byte);
    const uint8_t code = mc::size_code_from_path_byte(f.path_length_byte);
    const uint8_t hs = mc::hash_size_for_code(code);
    if (hs == 0 || (size_t)hops * hs != f.path.size || f.path.size > sizeof k.route) return;
    for (uint8_t i = 0; i < hops; i++)
        std::memcpy(k.route + (size_t)i * hs, f.path.data + (size_t)(hops - 1 - i) * hs, hs);
    k.route_len_byte = f.path_length_byte;
    k.has_route = true;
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
    if (ev.status != mc::Status::Ok) { ev.kind = Kind::Other; return; }       // same hash, other key: silent (Author Q11)
    mc::TxtMsgPlaintext msg;
    ev.status = mc::decode_txt_msg_plaintext(mc::const_byte_span{ pt, pt_len }, msg);
    if (ev.status != mc::Status::Ok) { ev.kind = Kind::Malformed; return; }
    ev.timestamp = msg.timestamp;
    ev.txt_type = msg.txt_type;
    char body[kTextMax + kNameMax + 3];
    copy_text(body, sizeof body, msg.body.data, msg.body.size);
    // A group text names its sender in the text: "name: message". Without
    // ": " it is shown whole, with no sender (Author Q10).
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

// The answer to a text message from contact c: the ACK, as a PATH return
// by flood when the message came by flood, as a direct ACK along the route
// back when it came direct (Author Q1, Q4).
inline void answer_text(Node &n, const mc::Frame &f, int c, const mc::TxtMsgPlaintext &msg, RxEvent &ev) {
    Contact &k = n.contacts[c];
    uint8_t ack[6];
    size_t ack_len = 0;
    const mc::const_byte_span text = text_bytes(msg.body);
    if (msg.txt_type == (uint8_t)mc::TxtType::Plain) {
        if (mc::compute_ack_crc_txt_plain(msg.timestamp, msg.flags, text, k.pubkey, ack) != mc::Status::Ok) {
            ev.no_reply_why = "the ACK checksum could not be computed"; return;
        }
        ack[4] = 0x00;                                  // reserved
        ack[5] = (uint8_t)n.rand32();                   // random
        ack_len = 6;
    } else if (msg.txt_type == (uint8_t)mc::TxtType::SignedPlain) {
        if (mc::compute_ack_crc_txt_signed(msg.timestamp, msg.flags, msg.sender_prefix, text, n.id.pubkey, ack) != mc::Status::Ok) {
            ev.no_reply_why = "the ACK checksum could not be computed"; return;
        }
        ack_len = 4;
    } else {
        ev.no_reply_why = "a CLI message is not acknowledged"; return;
    }

    if (mc::is_flood((mc::RouteType)f.route_type)) {
        store_route_from_flood(k, f);
        mc::PathReturnPlaintext pr;
        pr.path_length_byte = f.path_length_byte;      // the path the flood took, as it arrived
        pr.path = f.path;
        pr.extra_type = (uint8_t)mc::PayloadType::Ack;
        pr.extra_data = mc::const_byte_span{ ack, ack_len };
        uint8_t pt[mc::kPathReturnMaxPlaintext], payload[mc::kMaxPacketPayload];
        size_t pt_len = 0, plen = 0;
        if (mc::encode_path_return_plaintext(pr, mc::byte_span{ pt, sizeof pt }, &pt_len) != mc::Status::Ok ||
            mc::pair_enc_encrypt(n.id.seed, k.pubkey, mc::identity_hash(k.pubkey), mc::identity_hash(n.id.pubkey),
                                 mc::const_byte_span{ pt, pt_len }, mc::byte_span{ payload, sizeof payload },
                                 &plen) != mc::Status::Ok) {
            ev.no_reply_why = "the PATH return could not be built"; return;
        }
        ev.reply_len = finish(n, mc::RouteType::Flood, mc::PayloadType::Path, mc::pack_path_length_byte(0, 0),
                              nullptr, 0, payload, plen, ev.reply);
        ev.reply_how = "path return";
    } else {
        if (!k.has_route) { ev.no_reply_why = "no route back to that node is known yet"; return; }
        const uint8_t hs = mc::hash_size_for_code(mc::size_code_from_path_byte(k.route_len_byte));
        ev.reply_len = finish(n, mc::RouteType::Direct, mc::PayloadType::Ack, k.route_len_byte, k.route,
                              (size_t)mc::hop_count_from_path_byte(k.route_len_byte) * hs, ack, ack_len, ev.reply);
        ev.reply_how = "direct ACK";
    }
    if (ev.reply_len == 0) { ev.reply_how = nullptr; ev.no_reply_why = "the ACK frame could not be built"; }
}

inline void on_direct_text(Node &n, const mc::Frame &f, RxEvent &ev, bool may_hold, uint32_t now_ms,
                           const uint8_t *raw, size_t raw_len) {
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
        ev.attempt = msg.attempt;
        std::memcpy(ev.name, n.contacts[i].name, sizeof ev.name);
        copy_text(ev.text, sizeof ev.text, msg.body.data, msg.body.size);
        ev.text_len = std::strlen(ev.text);
        ev.kind = Kind::DirectText;
        answer_text(n, f, i, msg, ev);
        return;
    }
    ev.kind = Kind::Other;      // for us, but from nobody we have an ADVERT of
    if (!may_hold) return;
    int slot = -1;                                      // a free slot, else the oldest
    for (int i = 0; i < kHeld; i++) {
        if (!n.held[i].used) { slot = i; break; }
        if (slot < 0 || (int32_t)(n.held[i].at_ms - n.held[slot].at_ms) < 0) slot = i;
    }
    n.held[slot].used = true;
    n.held[slot].at_ms = now_ms;
    n.held[slot].len = (uint8_t)raw_len;
    std::memcpy(n.held[slot].frame, raw, raw_len);
    ev.kind = Kind::Held;
}

inline bool match_ack(Node &n, const uint8_t crc[4], RxEvent &ev) {
    for (int i = 0; i < kOutMsgs; i++) {
        if (!n.out[i].used) continue;
        for (int a = 0; a <= n.out[i].attempt; a++) {
            if (std::memcmp(n.out[i].crc[a], crc, 4) != 0) continue;
            n.out[i].used = false;
            ev.ack_matched = true;
            ev.attempt = (uint8_t)a;
            ev.contact = n.out[i].contact;
            if (ev.contact >= 0) {
                ev.from = node_num_of(n.contacts[ev.contact].pubkey);
                std::memcpy(ev.name, n.contacts[ev.contact].name, sizeof ev.name);
            }
            return true;
        }
    }
    return false;
}

inline void on_ack(Node &n, const mc::Frame &f, RxEvent &ev) {
    mc::AckDecoded ack;
    ev.status = mc::decode_ack_lenient(f.payload, ack);
    if (ev.status != mc::Status::Ok) { ev.kind = Kind::Malformed; return; }
    ev.kind = Kind::Ack;
    match_ack(n, ack.crc, ev);
}

// A PATH return addressed to us: the route to its sender (our flood's path
// to it), and maybe an ACK for one of our messages.
inline void on_path(Node &n, const mc::Frame &f, RxEvent &ev) {
    mc::PairEncEnvelope env;
    ev.status = mc::decode_pair_enc_envelope(f.payload, env);
    if (ev.status != mc::Status::Ok) { ev.kind = Kind::Malformed; return; }
    if (env.dest_hash != mc::identity_hash(n.id.pubkey)) { ev.kind = Kind::NotForUs; return; }
    uint8_t pt[mc::kMaxPacketPayload];
    size_t pt_len = 0;
    for (int i = 0; i < kMaxContacts; i++) {
        if (!n.contacts[i].used || mc::identity_hash(n.contacts[i].pubkey) != env.src_hash) continue;
        if (mc::pair_enc_decrypt(n.id.seed, n.contacts[i].pubkey, f.payload,
                                 mc::byte_span{ pt, sizeof pt }, &pt_len) != mc::Status::Ok) continue;
        mc::PathReturnPlaintext pr;
        ev.status = mc::decode_path_return_plaintext(mc::const_byte_span{ pt, pt_len }, pr);
        if (ev.status != mc::Status::Ok) { ev.kind = Kind::Malformed; return; }
        Contact &k = n.contacts[i];
        if (pr.path.size <= sizeof k.route) {
            std::memcpy(k.route, pr.path.data, pr.path.size);
            k.route_len_byte = pr.path_length_byte;
            k.has_route = true;
        }
        ev.contact = i;
        ev.from = node_num_of(k.pubkey);
        std::memcpy(ev.name, k.name, sizeof ev.name);
        ev.hops = mc::hop_count_from_path_byte(pr.path_length_byte);
        ev.kind = Kind::Route;
        if (mc::path_extra_type_masked(pr.extra_type) == (uint8_t)mc::PayloadType::Ack && pr.extra_data.size >= 4) {
            ev.kind = Kind::Ack;
            int keep = ev.contact;
            if (!match_ack(n, pr.extra_data.data, ev)) ev.contact = keep;
        }
        return;
    }
    ev.kind = Kind::Other;
}

} // namespace detail

// One received frame (the radio's bytes, CRC good), at now_ms. Fills `ev`;
// ev.reply_len > 0 means: send ev.reply kAckDelayMs after the frame arrived.
inline void handle_frame(Node &n, const uint8_t *buf, size_t len, uint32_t now_ms, RxEvent &ev) {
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
    // A scoped flood is processed like a flood: the transport code decides
    // forwarding, not reception (Author Q13). This node forwards nothing.
    if (n.seen.check_and_add(h)) { ev.kind = Kind::Duplicate; return; }

    switch ((mc::PayloadType)f.payload_type) {
        case mc::PayloadType::Advert: detail::on_advert(n, f, ev);                          break;
        case mc::PayloadType::GrpTxt: detail::on_group_text(n, f, ev);                      break;
        case mc::PayloadType::TxtMsg: detail::on_direct_text(n, f, ev, true, now_ms, buf, len); break;
        case mc::PayloadType::Ack:    detail::on_ack(n, f, ev);                             break;
        case mc::PayloadType::Path:   detail::on_path(n, f, ev);                            break;
        default:                      ev.kind = Kind::Other;                                break;
    }
}

// After an ADVERT: a held message its sender can now be found for. Call
// until it returns false; each true fills `ev` as handle_frame would (a
// DirectText with its reply). Messages held longer than kHoldMs are dropped.
inline bool next_held(Node &n, uint32_t now_ms, RxEvent &ev) {
    for (int i = 0; i < kHeld; i++) {
        if (!n.held[i].used) continue;
        if ((int32_t)(now_ms - n.held[i].at_ms) > (int32_t)kHoldMs) { n.held[i].used = false; continue; }
        mc::Frame f;
        if (mc::decode_frame(mc::const_byte_span{ n.held[i].frame, n.held[i].len }, f) != mc::Status::Ok) {
            n.held[i].used = false; continue;
        }
        std::memset(&ev, 0, sizeof ev);
        ev.contact = -1;
        ev.route_type = f.route_type;
        ev.payload_type = f.payload_type;
        ev.hops = mc::hop_count_from_path_byte(f.path_length_byte);
        detail::on_direct_text(n, f, ev, false, now_ms, nullptr, 0);
        if (ev.kind == Kind::DirectText) { n.held[i].used = false; return true; }
    }
    return false;
}

// ── Sending ─────────────────────────────────────────────────────────────────
// Each returns the frame's length (out: mc::kMaxFrameSize bytes), or 0. The
// frame is marked seen, so its copies relayed back count as duplicates.

// A signed ADVERT: this node's key, `timestamp` (seconds since 1970, from a
// set clock: receivers refuse one not newer than the last; Author Q7), type
// Chat, and `name` as clean_name makes it. No position. `flood`: by flood,
// to be heard beyond the neighbours; else zero-hop (direct, no hops).
inline size_t build_advert(Node &n, uint32_t timestamp, const char *name, bool flood, uint8_t *out) {
    if (!n.ready) return 0;
    char clean[kAdvertNameMax + 1];
    const size_t name_len = clean_name(name, clean, kAdvertNameMax);
    mc::AdvertAppData ad{};
    ad.type = (uint8_t)mc::AdvertType::Chat;
    ad.has_name = name_len > 0;
    ad.name = mc::const_byte_span{ (const uint8_t *)clean, name_len };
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
    return detail::finish(n, flood ? mc::RouteType::Flood : mc::RouteType::Direct, mc::PayloadType::Advert,
                          mc::pack_path_length_byte(0, 0), nullptr, 0, payload, plen, out);
}

// Group text on the public channel, sent as "name: text", the name as
// clean_name makes it.
inline size_t build_channel_text(Node &n, uint32_t timestamp, const char *name, const char *text, uint8_t *out) {
    if (!n.ready || !text) return 0;
    char clean[kNameMax + 1];
    if (clean_name(name, clean, kNameMax) == 0) std::strcpy(clean, "?");
    char body[mc::kChanEncMaxCiphertext];
    int bl = std::snprintf(body, sizeof body, "%s: %s", clean, text);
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
    return detail::finish(n, mc::RouteType::Flood, mc::PayloadType::GrpTxt, mc::pack_path_length_byte(0, 0),
                          nullptr, 0, payload, plen, out);
}

namespace detail {
// One attempt of a text message to contact c: direct along its route when
// `direct` (the route must be known), else by flood. Its ACK checksum in crc.
inline size_t build_txt(Node &n, int c, uint32_t timestamp, uint8_t txt_type, uint8_t attempt, const char *text,
                        bool direct, uint8_t crc[4], uint8_t *out) {
    const uint8_t *peer = n.contacts[c].pubkey;
    mc::TxtMsgPlaintext msg{};
    msg.timestamp = timestamp;
    msg.txt_type = txt_type;
    msg.attempt = attempt;
    msg.body = mc::const_byte_span{ (const uint8_t *)text, std::strlen(text) };
    uint8_t pt[mc::kTxtMsgMaxPlaintext];
    size_t pt_len = 0;
    if (mc::encode_txt_msg_plaintext(msg, mc::byte_span{ pt, sizeof pt }, &pt_len) != mc::Status::Ok) return 0;
    uint8_t payload[mc::kMaxPacketPayload];
    size_t plen = 0;
    if (mc::pair_enc_encrypt(n.id.seed, peer, mc::identity_hash(peer), mc::identity_hash(n.id.pubkey),
                             mc::const_byte_span{ pt, pt_len }, mc::byte_span{ payload, sizeof payload },
                             &plen) != mc::Status::Ok) return 0;
    // The ACK names the message by a checksum over it as sent, with our key.
    if (mc::compute_ack_crc_txt_plain(timestamp, mc::txt_wire_flags(txt_type, attempt), msg.body,
                                      n.id.pubkey, crc) != mc::Status::Ok) return 0;
    const Contact &k = n.contacts[c];
    if (direct && k.has_route) {
        // The route's first entry is our next hop (Follow-up 2).
        const uint8_t hs = mc::hash_size_for_code(mc::size_code_from_path_byte(k.route_len_byte));
        return finish(n, mc::RouteType::Direct, mc::PayloadType::TxtMsg, k.route_len_byte, k.route,
                      (size_t)mc::hop_count_from_path_byte(k.route_len_byte) * hs, payload, plen, out);
    }
    return finish(n, mc::RouteType::Flood, mc::PayloadType::TxtMsg, mc::pack_path_length_byte(0, 0),
                  nullptr, 0, payload, plen, out);
}

// The wait for an ACK after attempt a: by flood 12 s, 3 s longer each time;
// direct 6 s, 2 s longer each time (Author Q5: "roughly 10-15 seconds for
// flood, shorter for direct", growing modestly; policy, not specification).
inline uint32_t ack_wait_ms(uint8_t a, bool direct) { return direct ? 6000u + 2000u * a : 12000u + 3000u * a; }
} // namespace detail

// A text message to contact `c` (attempt 0): direct along the contact's
// route when one is known (from its PATH return, or the path of its last
// flood), else by flood. It is repeated the same way by next_retry until its
// ACK comes (handle_frame: Kind::Ack, ack_matched) or attempt kMaxAttempt has
// had its wait. txt_type: Plain normally (CliData is never acknowledged, so
// it is not repeated).
inline size_t build_direct_text(Node &n, int c, uint32_t timestamp, const char *text, uint32_t now_ms, uint8_t *out,
                                uint8_t txt_type = (uint8_t)mc::TxtType::Plain) {
    if (!n.ready || !text || c < 0 || c >= kMaxContacts || !n.contacts[c].used || std::strlen(text) > kTextMax) return 0;
    uint8_t crc[4];
    const bool direct = n.contacts[c].has_route;
    size_t len = detail::build_txt(n, c, timestamp, txt_type, 0, text, direct, crc, out);
    if (len == 0 || txt_type != (uint8_t)mc::TxtType::Plain) return len;
    int slot = 0;                                      // a free slot, else the oldest
    for (int i = 0; i < kOutMsgs; i++) {
        if (!n.out[i].used) { slot = i; break; }
        if ((int32_t)(n.out[i].next_ms - n.out[slot].next_ms) < 0) slot = i;
    }
    OutMsg &m = n.out[slot];
    std::memset(&m, 0, sizeof m);
    m.used = true;
    m.contact = c;
    m.timestamp = timestamp;
    m.attempt = 0;
    std::memcpy(m.crc[0], crc, 4);
    m.direct = direct;
    m.next_ms = now_ms + detail::ack_wait_ms(0, direct);
    std::snprintf(m.text, sizeof m.text, "%s", text);
    return len;
}

// The next attempt of one of our messages whose wait is over: its frame in
// out (length returned), the contact and attempt in *contact, *attempt, and
// whether it goes direct in *direct. When the last attempt's wait is over
// the message is given up: 0 is returned with *gave_up set and *contact
// naming it. A message given up that went direct also drops the contact's
// route, which may be stale, so the next message to it goes by flood; the
// message itself is not sent again by flood (meshy notes R4.Q5: no
// automatic flood fallback). 0 with nothing set: nothing due.
inline size_t next_retry(Node &n, uint32_t now_ms, uint8_t *out, int *contact, uint8_t *attempt, bool *gave_up,
                         bool *direct) {
    *gave_up = false; *contact = -1; *attempt = 0; *direct = false;
    for (int i = 0; i < kOutMsgs; i++) {
        OutMsg &m = n.out[i];
        if (!m.used || (int32_t)(now_ms - m.next_ms) < 0) continue;
        *contact = m.contact;
        *direct = m.direct;
        const bool can_go_on = m.attempt < kMaxAttempt && (!m.direct || n.contacts[m.contact].has_route);
        uint8_t a = (uint8_t)(m.attempt + 1);
        size_t len = can_go_on ? detail::build_txt(n, m.contact, m.timestamp, (uint8_t)mc::TxtType::Plain, a, m.text,
                                                   m.direct, m.crc[a], out) : 0;
        if (len == 0) {
            m.used = false; *gave_up = true; *attempt = m.attempt;
            if (m.direct) n.contacts[m.contact].has_route = false;
            return 0;
        }
        m.attempt = a;
        m.next_ms = now_ms + detail::ack_wait_ms(a, m.direct);
        *attempt = a;
        return len;
    }
    return 0;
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
        case Kind::DirectText: return "direct text"; case Kind::Held: return "held";
        case Kind::Ack: return "ack"; case Kind::Route: return "route";
        case Kind::Other: return "other";
    }
    return "?";
}

} // namespace mcnode
