/*
 * test_meshcore - this device as a MeshCore node (meshcore_node.h, the code
 * the radio task calls in MeshCore mode), on a PC: nodes exchanging ADVERTs,
 * group text on the public channel, text messages, their ACKs (as PATH
 * returns and direct ACKs) and repeats, and what each refuses. The protocol
 * itself is meshy's (components/meshy), whose own conformance vectors come
 * from the specification's author; this checks how the application uses it,
 * and the specification author's answers of 2026-12-20 it follows
 * ("Author Qn", docs/MESHCORE.md).
 *
 *   ./test_meshcore            all checks; exit 0 when none failed
 *   ./test_meshcore frame <hex>  what the receive path makes of one frame
 */
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "meshcore_node.h"
#include "meshcore_public_channel.inc"
#include "mc_vectors.h"   // the specification author's known answers (gen_mc_vectors.py)

using namespace mcnode;

static int checks, failed;
#define CHECK(cond, ...) do { checks++; if (!(cond)) { failed++; \
    printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static uint32_t fixed_rand(void) { return 0xA5; }    // the 6-byte ACK's last byte, known in advance

static Node A, B, C, D, E;

static void init(Node &n, uint8_t fill) {
    uint8_t seed[32];
    memset(seed, fill, sizeof seed);
    CHECK(node_init(n, seed, kPublicChannelPsk, sizeof kPublicChannelPsk, fixed_rand) == mc::Status::Ok, "node_init");
}

static size_t unhex(const char *s, uint8_t *out, size_t cap) {
    size_t n = 0;
    for (; s[0] && s[1] && n < cap; s += 2) { unsigned v; sscanf(s, "%2x", &v); out[n++] = (uint8_t)v; }
    return n;
}

static uint32_t now_ms = 1000;
static RxEvent ev;                                   // big (it carries a reply frame): not on the stack
static RxEvent &rx(Node &n, const uint8_t *f, size_t len) {
    handle_frame(n, f, len, now_ms, ev);
    return ev;
}

// The frame with its route type changed (a direct copy of a flood, say).
static size_t reroute(const uint8_t *in, size_t len, mc::RouteType rt, uint8_t *out) {
    mc::Frame f;
    if (mc::decode_frame(mc::const_byte_span{ in, len }, f) != mc::Status::Ok) return 0;
    f.route_type = (uint8_t)rt;
    size_t ol = 0;
    return mc::encode_frame(f, mc::byte_span{ out, mc::kMaxFrameSize }, &ol) == mc::Status::Ok ? ol : 0;
}

// A text message of any type, built by hand (the node builds Plain and CliData only).
static size_t hand_txt(Node &from, const uint8_t to_pk[32], uint32_t ts, uint8_t txt_type, const char *text,
                       const uint8_t prefix[4], uint8_t *out) {
    mc::TxtMsgPlaintext m{};
    m.timestamp = ts; m.txt_type = txt_type; m.attempt = 0;
    if (prefix) memcpy(m.sender_prefix, prefix, 4);
    m.body = mc::const_byte_span{ (const uint8_t *)text, strlen(text) };
    uint8_t pt[mc::kTxtMsgMaxPlaintext], pl[mc::kMaxPacketPayload];
    size_t ptl = 0, pll = 0;
    if (mc::encode_txt_msg_plaintext(m, mc::byte_span{ pt, sizeof pt }, &ptl) != mc::Status::Ok) return 0;
    if (mc::pair_enc_encrypt(from.id.seed, to_pk, mc::identity_hash(to_pk), mc::identity_hash(from.id.pubkey),
                             mc::const_byte_span{ pt, ptl }, mc::byte_span{ pl, sizeof pl }, &pll) != mc::Status::Ok) return 0;
    mc::Frame f;
    f.route_type = (uint8_t)mc::RouteType::Flood; f.payload_type = (uint8_t)mc::PayloadType::TxtMsg;
    f.payload_version = 0; f.has_transport_codes = false; f.transport_code_1 = f.transport_code_2 = 0;
    f.path_length_byte = mc::pack_path_length_byte(0, 0); f.path = mc::const_byte_span{ nullptr, 0 };
    f.payload = mc::const_byte_span{ pl, pll };
    size_t ol = 0;
    return mc::encode_frame(f, mc::byte_span{ out, mc::kMaxFrameSize }, &ol) == mc::Status::Ok ? ol : 0;
}

// Open a PATH return from `sender` at `receiver` and give its extra data.
static bool open_path(Node &receiver, const uint8_t sender_pk[32], const uint8_t *frame, size_t len,
                      uint8_t *extra_type, uint8_t extra[8], size_t *extra_len, uint8_t *path_len_byte) {
    mc::Frame f;
    if (mc::decode_frame(mc::const_byte_span{ frame, len }, f) != mc::Status::Ok) return false;
    if (f.payload_type != (uint8_t)mc::PayloadType::Path) return false;
    uint8_t pt[mc::kMaxPacketPayload]; size_t ptl = 0;
    if (mc::pair_enc_decrypt(receiver.id.seed, sender_pk, f.payload, mc::byte_span{ pt, sizeof pt }, &ptl) != mc::Status::Ok) return false;
    mc::PathReturnPlaintext pr;
    if (mc::decode_path_return_plaintext(mc::const_byte_span{ pt, ptl }, pr) != mc::Status::Ok) return false;
    *extra_type = pr.extra_type;
    *path_len_byte = pr.path_length_byte;
    *extra_len = pr.extra_data.size < 8 ? pr.extra_data.size : 8;
    memcpy(extra, pr.extra_data.data, *extra_len);
    return true;
}

int main(int argc, char **argv) {
    if (!mc::ed25519_available()) { printf("test_meshcore: this crypto backend has no Ed25519\n"); return 1; }
    if (argc == 3 && !strcmp(argv[1], "frame")) {
        uint8_t f[300];
        size_t n = unhex(argv[2], f, sizeof f);
        init(A, 0x41);
        rx(A, f, n);
        printf("%s (status %s), route %u, type %u, hops %u\n", kind_name(ev.kind), mc::to_string(ev.status),
               ev.route_type, ev.payload_type, ev.hops);
        return 0;
    }

    init(A, 0x41); init(B, 0x42); init(C, 0x43); init(D, 0x44); init(E, 0x45);
    CHECK(mc::identity_hash(A.id.pubkey) != mc::identity_hash(B.id.pubkey), "test seeds share a hash byte");
    CHECK(A.chan_hash == kPublicChannelHash, "public channel hash %02x, the pack says %02x", A.chan_hash, kPublicChannelHash);
    {
        Node X; uint8_t seed[32] = { 1 };
        CHECK(node_init(X, seed, kPublicChannelPsk, sizeof kPublicChannelPsk, nullptr) != mc::Status::Ok, "no random source accepted");
    }

    static uint8_t f[mc::kMaxFrameSize], g[mc::kMaxFrameSize], h[mc::kMaxFrameSize];
    const uint32_t T0 = 1797800000u;
    size_t n;

    // 0. names as MeshCore nodes accept them (Author Q8, Q10)
    {
        char out[40];
        CHECK(clean_name("a[b]c\\d:e,f?g*h", out, 31) == 8 && !strcmp(out, "abcdefgh"), "forbidden characters: '%s'", out);
        CHECK(clean_name("ADS-B Scope b417", out, 31) == 16 && !strcmp(out, "ADS-B Scope b417"), "a clean name changed");
        char in[40];
        memset(in, 'x', 30); strcpy(in + 30, "\xc3\xa9");                 // 30 bytes, then a 2-byte character
        CHECK(clean_name(in, out, 31) == 30, "a character cut in two: %zu bytes", strlen(out));
        strcpy(in, "ab\xf0\x9f\x9b\xab");                                 // 2 bytes, then a 4-byte character
        CHECK(clean_name(in, out, 5) == 2 && clean_name(in, out, 6) == 6, "4-byte character at the limit");
        strcpy(in, "ok\xe2\x82");                                         // a character cut short in the input
        CHECK(clean_name(in, out, 31) == 2 && !strcmp(out, "ok"), "a broken character kept: '%s'", out);
        CHECK(clean_name("name ", out, 31) == 4 && !strcmp(out, "name"), "trailing space kept");
        CHECK(clean_name(nullptr, out, 31) == 0 && out[0] == 0, "null name");
    }

    // 1. ADVERT: accepted once, with its name; a replay, an older one and a forged one refused
    n = build_advert(A, T0, "Alice scope", true, f);
    CHECK(n > 0, "advert built");
    rx(B, f, n);
    CHECK(ev.kind == Kind::Advert && ev.new_contact && !strcmp(ev.name, "Alice scope") &&
          ev.from == node_num_of(A.id.pubkey) && ev.adv_type == (uint8_t)mc::AdvertType::Chat && !ev.has_pos &&
          ev.route_type == (uint8_t)mc::RouteType::Flood,
          "advert: %s, name '%s'", kind_name(ev.kind), ev.name);
    CHECK(rx(B, f, n).kind == Kind::Duplicate, "the same advert again is not a duplicate");
    CHECK(rx(A, f, n).kind == Kind::Duplicate, "our own advert coming back is not a duplicate");
    n = build_advert(A, T0 - 10, "Alice scope", true, g);
    CHECK(rx(B, g, n).kind == Kind::AdvertRefused, "an older advert accepted");
    n = build_advert(A, T0 + 60, "Alice renamed", false, g);          // zero-hop this time
    rx(B, g, n);
    CHECK(ev.kind == Kind::Advert && !ev.new_contact && !strcmp(B.contacts[ev.contact].name, "Alice renamed") &&
          ev.route_type == (uint8_t)mc::RouteType::Direct && ev.hops == 0,
          "a newer zero-hop advert: %s route %u", kind_name(ev.kind), ev.route_type);
    n = build_advert(A, T0 + 120, "Alice scope", true, g);
    g[n - 20] ^= 0x01;                                // inside the signature or the signed data
    rx(B, g, n);
    CHECK(ev.kind == Kind::AdvertRefused || ev.kind == Kind::Malformed, "a damaged advert accepted: %s", kind_name(ev.kind));
    {   // a 31-byte name fits; a longer one is cut, not refused; forbidden characters do not go out
        char longname[48];
        memset(longname, 'x', sizeof longname); longname[sizeof longname - 1] = 0;
        n = build_advert(C, T0, longname, true, g);
        rx(B, g, n);
        CHECK(n > 0 && ev.kind == Kind::Advert && strlen(ev.name) == kAdvertNameMax, "long name: %zu bytes", strlen(ev.name));
        n = build_advert(C, T0 + 1, "Carol: [base]", true, g);
        rx(B, g, n);
        CHECK(ev.kind == Kind::Advert && !strcmp(ev.name, "Carol base"), "name sent as '%s'", ev.name);
    }

    // 2. group text on the public channel
    n = build_channel_text(A, T0 + 1, "Alice", "hello mesh", f);
    rx(B, f, n);
    CHECK(ev.kind == Kind::ChannelText && !strcmp(ev.name, "Alice") && !strcmp(ev.text, "hello mesh") &&
          ev.timestamp == T0 + 1 && ev.reply_len == 0, "channel text: %s '%s' '%s'", kind_name(ev.kind), ev.name, ev.text);
    CHECK(rx(B, f, n).kind == Kind::Duplicate, "channel text twice");
    CHECK(rx(C, f, n).kind == Kind::ChannelText, "a third node does not read the public channel");
    f[n - 1] ^= 0x01;
    CHECK(rx(C, f, n).kind != Kind::ChannelText, "damaged channel text read");
    {
        char big[200];
        memset(big, 'a', sizeof big); big[sizeof big - 1] = 0;
        CHECK(build_channel_text(A, T0, "Alice", big, f) == 0, "a text too long for one frame built");
    }
    n = build_channel_text(A, T0 + 2, "Al:ice", "colon in the name", f);   // the name is cleaned
    rx(B, f, n);
    CHECK(ev.kind == Kind::ChannelText && !strcmp(ev.name, "Alice"), "sender name sent as '%s'", ev.name);

    // 3. a scoped flood (TransportFlood, with transport codes no key here
    //    matches) is received like a flood (Author Q13)
    {
        n = build_channel_text(A, T0 + 3, "Alice", "scoped", g);
        mc::Frame fr;
        CHECK(mc::decode_frame(mc::const_byte_span{ g, n }, fr) == mc::Status::Ok, "decode");
        fr.route_type = (uint8_t)mc::RouteType::TransportFlood;
        fr.has_transport_codes = true; fr.transport_code_1 = 0x1234; fr.transport_code_2 = 0x5678;
        size_t sl = 0;
        CHECK(mc::encode_frame(fr, mc::byte_span{ f, sizeof f }, &sl) == mc::Status::Ok, "scoped frame");
        rx(C, f, sl);
        CHECK(ev.kind == Kind::ChannelText && !strcmp(ev.text, "scoped"), "scoped flood: %s", kind_name(ev.kind));
    }

    // 4. a text message by flood: read by the addressee only, and answered
    //    with a PATH return carrying the 6-byte ACK (Author Q1, Q4)
    n = build_direct_text(A, -1, T0 + 2, "hi", now_ms, f);
    CHECK(n == 0, "a text message to no contact built");
    n = build_advert(B, T0, "Bob", true, g);
    rx(A, g, n);
    const int bob = ev.contact;
    CHECK(ev.kind == Kind::Advert && bob >= 0, "A learns B");
    CHECK(find_contact(A, "bob") == bob && find_contact(A, "BOB") == bob, "find by name");
    char num[12];
    snprintf(num, sizeof num, "!%08x", (unsigned)node_num_of(B.id.pubkey));
    CHECK(find_contact(A, num) == bob && find_contact(A, num + 1) == bob, "find by number");
    CHECK(find_contact(A, "nobody") == -1, "find nobody");
    const int alice_at_b = find_contact(B, "Alice renamed");
    CHECK(alice_at_b >= 0, "B knows A");

    n = build_direct_text(A, bob, T0 + 3, "meet at the hangar", now_ms, f);
    CHECK(n > 0, "text message built");
    rx(B, f, n);
    CHECK(ev.kind == Kind::DirectText && !strcmp(ev.text, "meet at the hangar") && ev.timestamp == T0 + 3 &&
          ev.from == node_num_of(A.id.pubkey) && !strcmp(ev.name, "Alice renamed") && ev.attempt == 0,
          "direct text: %s '%s' from '%s'", kind_name(ev.kind), ev.text, ev.name);
    CHECK(ev.reply_len > 0 && ev.reply_how && !strcmp(ev.reply_how, "path return"), "no PATH return: %s",
          ev.no_reply_why ? ev.no_reply_why : "?");
    static uint8_t reply[mc::kMaxFrameSize];
    size_t reply_len = ev.reply_len;
    memcpy(reply, ev.reply, reply_len);
    {   // what is in it: the flood's path (none: it came straight), ACK type, the 6 bytes
        uint8_t et = 0, extra[8], plb = 0; size_t el = 0;
        CHECK(open_path(A, B.id.pubkey, reply, reply_len, &et, extra, &el, &plb), "A cannot open the PATH return");
        // the checksum over the text exactly, no terminator, with the sender's key (Author Q1 gotcha 4)
        uint8_t want[4];
        const char *t = "meet at the hangar";
        CHECK(mc::compute_ack_crc_txt_plain(T0 + 3, mc::txt_wire_flags(0, 0),
                                            mc::const_byte_span{ (const uint8_t *)t, strlen(t) }, A.id.pubkey, want) == mc::Status::Ok, "crc");
        CHECK(et == (uint8_t)mc::PayloadType::Ack && plb == mc::pack_path_length_byte(0, 0) && el >= 6 &&
              !memcmp(extra, want, 4) && extra[4] == 0x00 && extra[5] == 0xA5,
              "PATH return contents: type %02x path %02x len %zu", et, plb, el);
        mc::Frame rf;
        CHECK(mc::decode_frame(mc::const_byte_span{ reply, reply_len }, rf) == mc::Status::Ok &&
              rf.route_type == (uint8_t)mc::RouteType::Flood, "the PATH return is not a flood");
    }
    CHECK(rx(B, f, n).kind == Kind::Duplicate, "direct text twice");
    rx(C, f, n);
    CHECK(ev.kind == Kind::NotForUs || ev.kind == Kind::Other, "a third node reads it: %s", kind_name(ev.kind));
    CHECK(B.contacts[alice_at_b].has_route && mc::hop_count_from_path_byte(B.contacts[alice_at_b].route_len_byte) == 0,
          "the route back to A was not kept");

    // 4b. one that came through two relays (1-byte hashes 0x11, then 0x22):
    //     the PATH return carries that path as it arrived, and the route kept
    //     for direct ACKs is the same path reversed (0x22 first, nearest B)
    {
        size_t m = build_direct_text(A, bob, T0 + 30, "two hops", now_ms, g);
        mc::Frame fr;
        CHECK(mc::decode_frame(mc::const_byte_span{ g, m }, fr) == mc::Status::Ok, "decode");
        const uint8_t path[2] = { 0x11, 0x22 };
        fr.path_length_byte = mc::pack_path_length_byte(2, 0);
        fr.path = mc::const_byte_span{ path, 2 };
        size_t hl = 0;
        CHECK(mc::encode_frame(fr, mc::byte_span{ h, sizeof h }, &hl) == mc::Status::Ok, "two-hop frame");
        rx(B, h, hl);
        CHECK(ev.kind == Kind::DirectText && ev.hops == 2 && ev.reply_len > 0, "two-hop text: %s", kind_name(ev.kind));
        mc::Frame rf;
        uint8_t pt[mc::kMaxPacketPayload]; size_t ptl = 0;
        mc::PathReturnPlaintext pr;
        CHECK(mc::decode_frame(mc::const_byte_span{ ev.reply, ev.reply_len }, rf) == mc::Status::Ok &&
              mc::pair_enc_decrypt(A.id.seed, B.id.pubkey, rf.payload, mc::byte_span{ pt, sizeof pt }, &ptl) == mc::Status::Ok &&
              mc::decode_path_return_plaintext(mc::const_byte_span{ pt, ptl }, pr) == mc::Status::Ok &&
              pr.path_length_byte == mc::pack_path_length_byte(2, 0) && pr.path.size == 2 &&
              pr.path.data[0] == 0x11 && pr.path.data[1] == 0x22, "the PATH return's path is not the flood's");
        const Contact &k = B.contacts[alice_at_b];
        CHECK(k.has_route && k.route_len_byte == mc::pack_path_length_byte(2, 0) && k.route[0] == 0x22 && k.route[1] == 0x11,
              "route back kept as %02x %02x", k.route[0], k.route[1]);
        // and a direct text then goes back that way: a direct ACK with path 22 11
        m = build_direct_text(A, bob, T0 + 31, "now direct", now_ms, g);
        m = reroute(g, m, mc::RouteType::Direct, h);
        rx(B, h, m);
        CHECK(ev.kind == Kind::DirectText && ev.reply_len > 0 && !strcmp(ev.reply_how, "direct ACK") &&
              mc::decode_frame(mc::const_byte_span{ ev.reply, ev.reply_len }, rf) == mc::Status::Ok &&
              rf.path.size == 2 && rf.path.data[0] == 0x22 && rf.path.data[1] == 0x11, "direct ACK path");
        // put B's route back to "straight", as the later steps expect
        memset(&B.contacts[alice_at_b].route, 0, sizeof B.contacts[alice_at_b].route);
        B.contacts[alice_at_b].route_len_byte = mc::pack_path_length_byte(0, 0);
    }

    // 5. the sender takes the PATH return: its ACK matches, and the route to B is kept
    rx(A, reply, reply_len);
    CHECK(ev.kind == Kind::Ack && ev.ack_matched && ev.contact == bob && ev.attempt == 0 && !strcmp(ev.name, "Bob"),
          "PATH return at A: %s matched %d", kind_name(ev.kind), ev.ack_matched);
    CHECK(A.contacts[bob].has_route, "A did not keep the route to B");
    {   // a text message to a contact with a route goes direct, its path the
        // route with our next hop first (Follow-up 2): a two-hop route 33 44
        Contact &k = A.contacts[bob];
        const Contact saved = k;
        k.route_len_byte = mc::pack_path_length_byte(2, 0); k.route[0] = 0x33; k.route[1] = 0x44;
        size_t m = build_direct_text(A, bob, T0 + 40, "along the route", now_ms, g);
        mc::Frame fr;
        CHECK(mc::decode_frame(mc::const_byte_span{ g, m }, fr) == mc::Status::Ok &&
              fr.route_type == (uint8_t)mc::RouteType::Direct && fr.path.size == 2 &&
              fr.path.data[0] == 0x33 && fr.path.data[1] == 0x44, "direct text message's path");
        k = saved;
        memset(A.out, 0, sizeof A.out);
    }
    CHECK(rx(A, reply, reply_len).kind == Kind::Duplicate, "the same PATH return twice");
    {   // a standalone ACK still matches, a foreign one does not
        uint8_t crc[4], ack[6]; size_t al = 0;
        build_direct_text(A, bob, T0 + 4, "standalone", now_ms, f);
        const char *t = "standalone";
        mc::compute_ack_crc_txt_plain(T0 + 4, mc::txt_wire_flags(0, 0), mc::const_byte_span{ (const uint8_t *)t, strlen(t) },
                                      A.id.pubkey, crc);
        mc::build_ack_payload(crc, mc::byte_span{ ack, sizeof ack }, &al);
        mc::Frame af;
        af.route_type = (uint8_t)mc::RouteType::Flood; af.payload_type = (uint8_t)mc::PayloadType::Ack;
        af.payload_version = 0; af.has_transport_codes = false; af.transport_code_1 = af.transport_code_2 = 0;
        af.path_length_byte = mc::pack_path_length_byte(0, 0); af.path = mc::const_byte_span{ nullptr, 0 };
        af.payload = mc::const_byte_span{ ack, al };
        size_t gl = 0;
        mc::encode_frame(af, mc::byte_span{ g, sizeof g }, &gl);
        rx(A, g, gl);
        CHECK(ev.kind == Kind::Ack && ev.ack_matched && ev.contact == bob, "standalone ack: matched %d", ev.ack_matched);
        crc[0] ^= 1;
        mc::build_ack_payload(crc, mc::byte_span{ ack, sizeof ack }, &al);
        mc::encode_frame(af, mc::byte_span{ g, sizeof g }, &gl);
        rx(A, g, gl);
        CHECK(ev.kind == Kind::Ack && !ev.ack_matched, "a foreign ack matched");
    }

    // 6. a text message that came direct is answered with a direct 6-byte ACK
    //    along the route back; without a route, not at all (Author Q1)
    n = build_direct_text(A, bob, T0 + 5, "direct one", now_ms, g);
    n = reroute(g, n, mc::RouteType::Direct, f);
    CHECK(n > 0, "reroute");
    rx(B, f, n);
    CHECK(ev.kind == Kind::DirectText && ev.reply_len > 0 && ev.reply_how && !strcmp(ev.reply_how, "direct ACK"),
          "direct text: %s reply %s", kind_name(ev.kind), ev.reply_how ? ev.reply_how : ev.no_reply_why);
    {
        mc::Frame rf;
        CHECK(mc::decode_frame(mc::const_byte_span{ ev.reply, ev.reply_len }, rf) == mc::Status::Ok &&
              rf.route_type == (uint8_t)mc::RouteType::Direct && rf.payload_type == (uint8_t)mc::PayloadType::Ack &&
              rf.payload.size == 6 && rf.payload.data[4] == 0 && rf.payload.data[5] == 0xA5, "direct ACK frame");
        memcpy(reply, ev.reply, ev.reply_len); reply_len = ev.reply_len;
        rx(A, reply, reply_len);
        CHECK(ev.kind == Kind::Ack && ev.ack_matched, "direct ACK at A: %s matched %d", kind_name(ev.kind), ev.ack_matched);
    }
    {
        size_t m = build_advert(A, T0 + 200, "Alice", true, g);
        rx(E, g, m);                                   // E knows A, but no route to it
        m = build_direct_text(A, -1, 0, "x", now_ms, g);
        int e_at_a = -1;
        m = build_advert(E, T0, "Eve", true, g);
        rx(A, g, m); e_at_a = ev.contact;
        m = build_direct_text(A, e_at_a, T0 + 6, "no route", now_ms, g);
        m = reroute(g, m, mc::RouteType::Direct, h);
        rx(E, h, m);
        CHECK(ev.kind == Kind::DirectText && ev.reply_len == 0 && ev.no_reply_why, "direct text with no route answered");
    }

    // 7. other kinds: a CLI message is not acknowledged; a signed one gets the
    //    4-byte ACK over the receiver's key (Author Q1, Q4)
    {
        size_t m = build_direct_text(A, bob, T0 + 7, "status", now_ms, f, (uint8_t)mc::TxtType::CliData);
        rx(B, f, m);
        CHECK(ev.kind == Kind::DirectText && ev.txt_type == 1 && ev.reply_len == 0 && ev.no_reply_why &&
              strstr(ev.no_reply_why, "CLI"), "CLI message: reply %zu", ev.reply_len);
        uint8_t prefix[4]; memcpy(prefix, A.id.pubkey, 4);
        m = hand_txt(A, B.id.pubkey, T0 + 8, (uint8_t)mc::TxtType::SignedPlain, "signed hello", prefix, f);
        rx(B, f, m);
        uint8_t et = 0, extra[8], plb = 0; size_t el = 0, want_len = 4;
        uint8_t want[4];
        const char *t = "signed hello";
        mc::compute_ack_crc_txt_signed(T0 + 8, mc::txt_wire_flags(2, 0), prefix,
                                       mc::const_byte_span{ (const uint8_t *)t, strlen(t) }, B.id.pubkey, want);
        CHECK(ev.kind == Kind::DirectText && ev.txt_type == 2 && ev.reply_len > 0 &&
              open_path(A, B.id.pubkey, ev.reply, ev.reply_len, &et, extra, &el, &plb) &&
              el >= want_len && !memcmp(extra, want, 4), "signed message's ACK");
    }

    // 8. our message repeated with the next attempt until its ACK comes;
    //    the ACK of any attempt ends it; after attempt 7, given up (Author Q5)
    {
        int c = -1; uint8_t att = 0; bool gave = false, dir = false;
        // the earlier steps leave messages of A's unanswered (the one to E
        // with no route back); this step starts with none
        memset(A.out, 0, sizeof A.out);
        n = build_direct_text(A, bob, T0 + 9, "are you there", now_ms, f);
        CHECK(next_retry(A, now_ms + 1000, g, &c, &att, &gave, &dir) == 0 && !gave, "repeated before its wait");
        now_ms += 12000;
        n = next_retry(A, now_ms, g, &c, &att, &gave, &dir);
        CHECK(n > 0 && c == bob && att == 1 && !gave && dir, "first repeat (direct, A having B's route): %zu bytes attempt %u dir %d", n, att, dir);
        rx(B, g, n);
        CHECK(ev.kind == Kind::DirectText && ev.attempt == 1 && !strcmp(ev.text, "are you there") && ev.reply_len > 0,
              "repeat at B: %s attempt %u", kind_name(ev.kind), ev.attempt);
        memcpy(reply, ev.reply, ev.reply_len); reply_len = ev.reply_len;
        rx(A, reply, reply_len);
        CHECK(ev.kind == Kind::Ack && ev.ack_matched && ev.attempt == 1, "ACK of attempt 1: matched %d attempt %u",
              ev.ack_matched, ev.attempt);
        CHECK(next_retry(A, now_ms + 100000, g, &c, &att, &gave, &dir) == 0 && !gave, "repeated after its ACK");

        // a late ACK: attempt 1 has gone out when the ACK of attempt 0 comes
        n = build_direct_text(A, bob, T0 + 20, "late ack", now_ms, f);
        now_ms += 12000;
        CHECK(next_retry(A, now_ms, g, &c, &att, &gave, &dir) > 0 && att == 1, "late-ack repeat");
        rx(B, f, n);                                   // attempt 0, heard by B only now
        memcpy(reply, ev.reply, ev.reply_len); reply_len = ev.reply_len;
        rx(A, reply, reply_len);
        CHECK(ev.kind == Kind::Ack && ev.ack_matched && ev.attempt == 0, "a late ACK of attempt 0: matched %d attempt %u",
              ev.ack_matched, ev.attempt);
        CHECK(next_retry(A, now_ms + 100000, g, &c, &att, &gave, &dir) == 0 && !gave, "repeated after a late ACK");

        // A has a route to B by now (from B's PATH return), so these went
        // direct: 6 s waits, not 12
        CHECK(A.contacts[bob].has_route, "A lost its route to B");
        n = build_direct_text(A, bob, T0 + 21, "short wait", now_ms, f);
        CHECK(next_retry(A, now_ms + 5000, g, &c, &att, &gave, &dir) == 0, "a direct message repeated before 6 s");
        CHECK(next_retry(A, now_ms + 6000, g, &c, &att, &gave, &dir) > 0 && dir && att == 1, "a direct message not repeated at 6 s");
        memset(A.out, 0, sizeof A.out);

        n = build_direct_text(A, bob, T0 + 10, "nobody hears", now_ms, f);
        int sent = 0;
        for (int k = 0; k < 20; k++) {
            now_ms += 40000;
            size_t m = next_retry(A, now_ms, g, &c, &att, &gave, &dir);
            if (m) sent++;
            if (gave) break;
        }
        CHECK(sent == kMaxAttempt && gave && att == kMaxAttempt, "given up after %d repeats (attempt %u, gave %d)", sent, att, gave);
        // a direct message given up drops the route, which may be stale: the
        // next message to that contact goes by flood
        CHECK(dir && !A.contacts[bob].has_route, "the stale route was kept");
        n = build_direct_text(A, bob, T0 + 22, "by flood again", now_ms, f);
        {
            mc::Frame fr;
            CHECK(mc::decode_frame(mc::const_byte_span{ f, n }, fr) == mc::Status::Ok &&
                  fr.route_type == (uint8_t)mc::RouteType::Flood, "after a dropped route, not by flood");
        }
        memset(A.out, 0, sizeof A.out);
        CHECK(next_retry(A, now_ms + 100000, g, &c, &att, &gave, &dir) == 0 && !gave, "repeated after giving up");
    }

    // 9. a message from a sender with no ADVERT yet is held, and opened when
    //    the ADVERT comes; one held longer than kHoldMs is dropped (Author Q12)
    {
        size_t m = build_advert(B, T0 + 300, "Bob", true, g);
        int b_at_d = (rx(D, g, m), ev.contact);
        m = build_direct_text(D, b_at_d, T0 + 11, "who am I", now_ms, f);
        rx(B, f, m);
        CHECK(ev.kind == Kind::Held, "unknown sender: %s", kind_name(ev.kind));
        CHECK(!next_held(B, now_ms, ev), "opened before its sender's ADVERT");
        m = build_advert(D, T0 + 12, "Dave", true, g);
        rx(B, g, m);
        CHECK(ev.kind == Kind::Advert, "B learns D");
        CHECK(next_held(B, now_ms + 1000, ev) && ev.kind == Kind::DirectText && !strcmp(ev.text, "who am I") &&
              !strcmp(ev.name, "Dave") && ev.reply_len > 0, "held message after the ADVERT: %s", kind_name(ev.kind));
        CHECK(!next_held(B, now_ms + 1000, ev), "the held message opened twice");

        Node F; uint8_t seed[32]; memset(seed, 0x46, sizeof seed);
        node_init(F, seed, kPublicChannelPsk, sizeof kPublicChannelPsk, fixed_rand);
        m = build_advert(B, T0 + 400, "Bob", true, g);
        int b_at_f = (rx(F, g, m), ev.contact);
        m = build_direct_text(F, b_at_f, T0 + 13, "too late", now_ms, f);
        rx(B, f, m);
        CHECK(ev.kind == Kind::Held, "held");
        m = build_advert(F, T0 + 14, "Fay", true, g);
        now_ms += kHoldMs + 1000;
        rx(B, g, m);
        CHECK(!next_held(B, now_ms, ev), "a message held too long opened");
    }

    // 9b. one history of 160 packet hashes, every type, oldest out first, a hit
    //     not reordering it (Author Q6)
    {
        SeenRing r; r.clear();
        uint8_t h[8] = { 0 };
        for (int i = 0; i < kSeenSlots; i++) { h[0] = (uint8_t)i; h[1] = (uint8_t)(i >> 8); CHECK(!r.check_and_add(h), "new hash %d seen", i); }
        auto has = [&](int i) { uint8_t k[8] = { (uint8_t)i, (uint8_t)(i >> 8) }; return r.contains(k); };
        h[0] = 0; h[1] = 0;
        CHECK(r.check_and_add(h), "the first hash forgotten too early");   // a hit: must not move it
        h[0] = 0xEE; h[1] = 0xEE;
        CHECK(!r.check_and_add(h), "a new hash seen");
        // the 161st pushed out hash 0, the oldest, though it had just been hit
        CHECK(!has(0) && has(1) && has(159), "not oldest-first (a hit reordered the ring?)");
        h[0] = 0; h[1] = 0;
        CHECK(!r.check_and_add(h), "an evicted hash still seen");
        CHECK(!has(1) && has(2), "hash 1 not next out");
        // two 6-byte ACKs for the same message differ in their random byte, so
        // the second is not a duplicate; the same ACK twice is
        Node X, Y; uint8_t sx[32], sy[32]; memset(sx, 0x58, 32); memset(sy, 0x59, 32);
        node_init(X, sx, kPublicChannelPsk, sizeof kPublicChannelPsk, fixed_rand);
        node_init(Y, sy, kPublicChannelPsk, sizeof kPublicChannelPsk, fixed_rand);
        uint8_t ack[6] = { 1, 2, 3, 4, 0, 0x10 };
        mc::Frame af;
        af.route_type = (uint8_t)mc::RouteType::Flood; af.payload_type = (uint8_t)mc::PayloadType::Ack;
        af.payload_version = 0; af.has_transport_codes = false; af.transport_code_1 = af.transport_code_2 = 0;
        af.path_length_byte = mc::pack_path_length_byte(0, 0); af.path = mc::const_byte_span{ nullptr, 0 };
        af.payload = mc::const_byte_span{ ack, 6 };
        size_t al = 0;
        mc::encode_frame(af, mc::byte_span{ g, sizeof g }, &al);
        CHECK(rx(X, g, al).kind == Kind::Ack, "first ACK");
        CHECK(rx(X, g, al).kind == Kind::Duplicate, "the same ACK twice not a duplicate");
        ack[5] = 0x11;
        mc::encode_frame(af, mc::byte_span{ g, sizeof g }, &al);
        CHECK(rx(X, g, al).kind == Kind::Ack, "an ACK with another random byte taken for a duplicate");
        (void)Y;
    }

    // 9c. the ACK checksum of the sample sent to the author (meshcore-spec-followup.md),
    //     which he recomputed (Follow-up 3), as did Python's hashlib: 18e823c9
    {
        Node P; uint8_t sp[32]; memset(sp, 0x41, 32);
        node_init(P, sp, kPublicChannelPsk, sizeof kPublicChannelPsk, fixed_rand);
        uint8_t crc[4];
        const char *t = "hello from adsb-scope";
        CHECK(mc::compute_ack_crc_txt_plain(1797840100u, 0, mc::const_byte_span{ (const uint8_t *)t, strlen(t) },
                                            P.id.pubkey, crc) == mc::Status::Ok &&
              crc[0] == 0x18 && crc[1] == 0xe8 && crc[2] == 0x23 && crc[3] == 0xc9, "sample checksum %02x%02x%02x%02x",
              crc[0], crc[1], crc[2], crc[3]);
    }

    // 10. the specification author's known answer (grp_txt_flood_public_channel):
    //     the public channel's key is the pack's, the receive path reads the
    //     frame, its packet hash is the pack's, and our sender, given the same
    //     timestamp, name and text, builds the very same bytes (group text
    //     has no random nonce)
    {
        uint8_t psk[16], want[mc::kMaxFrameSize], hash_want[8], built[mc::kMaxFrameSize];
        CHECK(unhex(MC_GRP_PUBLIC_PSK, psk, sizeof psk) == sizeof kPublicChannelPsk &&
              !memcmp(psk, kPublicChannelPsk, sizeof psk) && kPublicChannelHash == MC_GRP_PUBLIC_CHAN_HASH,
              "the firmware's public channel key is not the pack's");
        size_t wl = unhex(MC_GRP_PUBLIC_FRAME, want, sizeof want);
        unhex(MC_GRP_PUBLIC_HASH, hash_want, sizeof hash_want);
        mc::Frame fr;
        uint8_t hh[8];
        CHECK(mc::decode_frame(mc::const_byte_span{ want, wl }, fr) == mc::Status::Ok &&
              mc::packet_hash(fr, hh) == mc::Status::Ok && !memcmp(hh, hash_want, 8), "known answer: packet hash");
        Node K;
        uint8_t seed[32]; memset(seed, 0x4b, sizeof seed);
        node_init(K, seed, kPublicChannelPsk, sizeof kPublicChannelPsk, fixed_rand);
        rx(K, want, wl);
        CHECK(ev.kind == Kind::ChannelText && !strcmp(ev.name, MC_GRP_PUBLIC_NAME) && !strcmp(ev.text, MC_GRP_PUBLIC_TEXT) &&
              ev.timestamp == MC_GRP_PUBLIC_TS, "known answer read: %s '%s' '%s' %u", kind_name(ev.kind), ev.name, ev.text,
              (unsigned)ev.timestamp);
        size_t bl = build_channel_text(A, (uint32_t)MC_GRP_PUBLIC_TS, MC_GRP_PUBLIC_NAME, MC_GRP_PUBLIC_TEXT, built);
        CHECK(bl == wl && !memcmp(built, want, wl), "known answer: our sender builds other bytes (%zu, want %zu)", bl, wl);
    }

    // 11. what is not a frame
    {
        const uint8_t junk[] = { 0xff, 0xff, 0xff };
        CHECK(rx(A, junk, sizeof junk).kind == Kind::Malformed, "junk accepted");
        CHECK(rx(A, f, 0).kind == Kind::Malformed, "an empty frame accepted");
    }

    // 12. time on air, against the Semtech formula worked by hand: us-ca
    //     (SF7, 62.5 kHz: 2.048 ms a symbol), 50 bytes: ceil((400-28+28+16)/28)
    //     = 15 blocks of 5 + 8 = 83 symbols, + 20.25 preamble = 211.5 ms
    CHECK(airtime_ms(preset(0), 50) == 211, "airtime %u", (unsigned)airtime_ms(preset(0), 50));
    CHECK(preset(99).freq_hz == kPresets[0].freq_hz, "an unknown preset is not the first");

    printf("test_meshcore: %d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
