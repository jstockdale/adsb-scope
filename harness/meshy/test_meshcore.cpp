/*
 * test_meshcore - this device as a MeshCore node (meshcore_node.h, the code
 * the radio task calls in MeshCore mode), on a PC: two nodes exchanging
 * ADVERTs, group text on the public channel, a text message and its ACK, and
 * what each refuses. The protocol itself is meshy's (components/meshy), whose
 * own conformance vectors come from the specification's author; this checks
 * how the application uses it.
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

static Node A, B, C;

static void init(Node &n, uint8_t fill) {
    uint8_t seed[32];
    memset(seed, fill, sizeof seed);
    CHECK(node_init(n, seed, kPublicChannelPsk, sizeof kPublicChannelPsk) == mc::Status::Ok, "node_init");
}

static size_t unhex(const char *s, uint8_t *out, size_t cap) {
    size_t n = 0;
    for (; s[0] && s[1] && n < cap; s += 2) { unsigned v; sscanf(s, "%2x", &v); out[n++] = (uint8_t)v; }
    return n;
}

static RxEvent rx(Node &n, const uint8_t *f, size_t len) {
    RxEvent ev;
    handle_frame(n, f, len, ev);
    return ev;
}

int main(int argc, char **argv) {
    if (!mc::ed25519_available()) { printf("test_meshcore: this crypto backend has no Ed25519\n"); return 1; }
    if (argc == 3 && !strcmp(argv[1], "frame")) {
        uint8_t f[300]; size_t n = 0;
        for (const char *s = argv[2]; s[0] && s[1] && n < sizeof f; s += 2) { unsigned v; sscanf(s, "%2x", &v); f[n++] = (uint8_t)v; }
        init(A, 0x41);
        RxEvent ev = rx(A, f, n);
        printf("%s (status %s), route %u, type %u, hops %u\n", kind_name(ev.kind), mc::to_string(ev.status),
               ev.route_type, ev.payload_type, ev.hops);
        return 0;
    }

    init(A, 0x41); init(B, 0x42); init(C, 0x43);
    CHECK(mc::identity_hash(A.id.pubkey) != mc::identity_hash(B.id.pubkey), "test seeds share a hash byte");
    CHECK(A.chan_hash == kPublicChannelHash, "public channel hash %02x, the pack says %02x", A.chan_hash, kPublicChannelHash);

    uint8_t f[mc::kMaxFrameSize], g[mc::kMaxFrameSize];
    const uint32_t T0 = 1797800000u;

    // 1. ADVERT: accepted once, with its name; a replay, an older one and a forged one refused
    size_t n = build_advert(A, T0, "Alice scope", f);
    CHECK(n > 0, "advert built");
    RxEvent ev = rx(B, f, n);
    CHECK(ev.kind == Kind::Advert && ev.new_contact && !strcmp(ev.name, "Alice scope") &&
          ev.from == node_num_of(A.id.pubkey) && ev.adv_type == (uint8_t)mc::AdvertType::Chat && !ev.has_pos,
          "advert: %s, name '%s'", kind_name(ev.kind), ev.name);
    CHECK(rx(B, f, n).kind == Kind::Duplicate, "the same advert again is not a duplicate");
    CHECK(rx(A, f, n).kind == Kind::Duplicate, "our own advert coming back is not a duplicate");
    n = build_advert(A, T0 - 10, "Alice scope", g);
    CHECK(rx(B, g, n).kind == Kind::AdvertRefused, "an older advert accepted");
    n = build_advert(A, T0 + 60, "Alice renamed", g);
    ev = rx(B, g, n);
    CHECK(ev.kind == Kind::Advert && !ev.new_contact && !strcmp(B.contacts[ev.contact].name, "Alice renamed"),
          "a newer advert does not update the contact");
    n = build_advert(A, T0 + 120, "Alice scope", g);
    g[n - 20] ^= 0x01;                                // inside the signature or the signed data
    ev = rx(B, g, n);
    CHECK(ev.kind == Kind::AdvertRefused || ev.kind == Kind::Malformed, "a damaged advert accepted: %s", kind_name(ev.kind));
    {   // a 31-character name fits; a longer one is cut, not refused
        char longname[48];
        memset(longname, 'x', sizeof longname); longname[sizeof longname - 1] = 0;
        n = build_advert(C, T0, longname, g);
        ev = rx(B, g, n);
        CHECK(n > 0 && ev.kind == Kind::Advert && strlen(ev.name) == kNameMax - 1, "long name: %zu bytes", strlen(ev.name));
    }

    // 2. group text on the public channel
    n = build_channel_text(A, T0 + 1, "Alice", "hello mesh", f);
    ev = rx(B, f, n);
    CHECK(ev.kind == Kind::ChannelText && !strcmp(ev.name, "Alice") && !strcmp(ev.text, "hello mesh") &&
          ev.timestamp == T0 + 1, "channel text: %s '%s' '%s'", kind_name(ev.kind), ev.name, ev.text);
    CHECK(rx(B, f, n).kind == Kind::Duplicate, "channel text twice");
    CHECK(rx(C, f, n).kind == Kind::ChannelText, "a third node does not read the public channel");
    f[n - 1] ^= 0x01;
    CHECK(rx(C, f, n).kind != Kind::ChannelText, "damaged channel text read");
    {
        char big[200];
        memset(big, 'a', sizeof big); big[sizeof big - 1] = 0;
        CHECK(build_channel_text(A, T0, "Alice", big, f) == 0, "a text too long for one frame built");
    }

    // 3. a text message: read by the addressee, who knows the sender from its advert
    n = build_direct_text(A, -1, T0 + 2, "hi", 1000, f);
    CHECK(n == 0, "a text message to no contact built");
    n = build_advert(B, T0, "Bob", g);
    ev = rx(A, g, n);
    int bob = ev.contact;
    CHECK(ev.kind == Kind::Advert && bob >= 0, "A learns B");
    CHECK(find_contact(A, "bob") == bob && find_contact(A, "BOB") == bob, "find by name");
    char num[12];
    snprintf(num, sizeof num, "!%08x", (unsigned)node_num_of(B.id.pubkey));
    CHECK(find_contact(A, num) == bob && find_contact(A, num + 1) == bob, "find by number");
    CHECK(find_contact(A, "nobody") == -1, "find nobody");

    n = build_direct_text(A, bob, T0 + 3, "meet at the hangar", 1000, f);
    CHECK(n > 0, "text message built");
    ev = rx(B, f, n);
    CHECK(ev.kind == Kind::DirectText && !strcmp(ev.text, "meet at the hangar") && ev.timestamp == T0 + 3 &&
          ev.from == node_num_of(A.id.pubkey) && !strcmp(ev.name, "Alice renamed"),
          "direct text: %s '%s' from '%s'", kind_name(ev.kind), ev.text, ev.name);
    CHECK(rx(B, f, n).kind == Kind::Duplicate, "direct text twice");
    ev = rx(C, f, n);
    CHECK(ev.kind == Kind::NotForUs || ev.kind == Kind::Other, "a third node reads it: %s", kind_name(ev.kind));
    {   // from a sender the addressee has no advert of
        Node D;
        uint8_t seed[32]; memset(seed, 0x44, sizeof seed);
        node_init(D, seed, kPublicChannelPsk, sizeof kPublicChannelPsk);
        size_t m = build_advert(B, T0 + 5, "Bob", g);
        int b2 = rx(D, g, m).contact;
        m = build_direct_text(D, b2, T0 + 4, "who am I", 1000, g);
        ev = rx(B, g, m);
        CHECK(ev.kind == Kind::Other, "a text from an unknown sender read: %s", kind_name(ev.kind));
    }

    // 4. the ACK: built by the addressee over the message as received, matched by the sender
    {
        mc::Frame fr;
        CHECK(mc::decode_frame(mc::const_byte_span{ f, n }, fr) == mc::Status::Ok, "decode");
        uint8_t pt[mc::kMaxPacketPayload]; size_t ptl = 0;
        CHECK(mc::pair_enc_decrypt(B.id.seed, A.id.pubkey, fr.payload, mc::byte_span{ pt, sizeof pt }, &ptl) == mc::Status::Ok, "decrypt");
        mc::TxtMsgPlaintext got;
        CHECK(mc::decode_txt_msg_plaintext(mc::const_byte_span{ pt, ptl }, got) == mc::Status::Ok, "plaintext");
        uint8_t crc[4], ack[mc::kAckPayloadMaxBytes]; size_t al = 0;
        CHECK(mc::compute_ack_crc_txt_plain(got.timestamp, got.flags, got.body, A.id.pubkey, crc) == mc::Status::Ok, "crc");
        CHECK(mc::build_ack_payload(crc, mc::byte_span{ ack, sizeof ack }, &al) == mc::Status::Ok, "ack payload");
        mc::Frame af;
        af.route_type = (uint8_t)mc::RouteType::Flood; af.payload_type = (uint8_t)mc::PayloadType::Ack;
        af.payload_version = 0; af.has_transport_codes = false; af.transport_code_1 = af.transport_code_2 = 0;
        af.path_length_byte = mc::pack_path_length_byte(0, 0); af.path = mc::const_byte_span{ nullptr, 0 };
        af.payload = mc::const_byte_span{ ack, al };
        size_t gl = 0;
        CHECK(mc::encode_frame(af, mc::byte_span{ g, sizeof g }, &gl) == mc::Status::Ok, "ack frame");
        ev = rx(A, g, gl);
        CHECK(ev.kind == Kind::Ack && ev.ack_matched && ev.contact == bob && !strcmp(ev.name, "Bob"),
              "ack: %s matched %d", kind_name(ev.kind), ev.ack_matched);
        CHECK(rx(A, g, gl).kind == Kind::Duplicate, "the same ack twice");
        // an ACK for something else
        crc[0] ^= 1;
        CHECK(mc::build_ack_payload(crc, mc::byte_span{ ack, sizeof ack }, &al) == mc::Status::Ok, "ack payload 2");
        CHECK(mc::encode_frame(af, mc::byte_span{ g, sizeof g }, &gl) == mc::Status::Ok, "ack frame 2");
        ev = rx(A, g, gl);
        CHECK(ev.kind == Kind::Ack && !ev.ack_matched, "a foreign ack matched");
    }

    // 4b. the specification author's known answer (grp_txt_flood_public_channel):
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
        uint8_t h[8];
        CHECK(mc::decode_frame(mc::const_byte_span{ want, wl }, fr) == mc::Status::Ok &&
              mc::packet_hash(fr, h) == mc::Status::Ok && !memcmp(h, hash_want, 8), "known answer: packet hash");
        Node K;
        uint8_t seed[32]; memset(seed, 0x4b, sizeof seed);
        node_init(K, seed, kPublicChannelPsk, sizeof kPublicChannelPsk);
        ev = rx(K, want, wl);
        CHECK(ev.kind == Kind::ChannelText && !strcmp(ev.name, MC_GRP_PUBLIC_NAME) && !strcmp(ev.text, MC_GRP_PUBLIC_TEXT) &&
              ev.timestamp == MC_GRP_PUBLIC_TS, "known answer read: %s '%s' '%s' %u", kind_name(ev.kind), ev.name, ev.text,
              (unsigned)ev.timestamp);
        size_t bl = build_channel_text(A, (uint32_t)MC_GRP_PUBLIC_TS, MC_GRP_PUBLIC_NAME, MC_GRP_PUBLIC_TEXT, built);
        CHECK(bl == wl && !memcmp(built, want, wl), "known answer: our sender builds other bytes (%zu, want %zu)", bl, wl);
    }

    // 5. what is not a frame
    {
        const uint8_t junk[] = { 0xff, 0xff, 0xff };
        CHECK(rx(A, junk, sizeof junk).kind == Kind::Malformed, "junk accepted");
        CHECK(rx(A, f, 0).kind == Kind::Malformed, "an empty frame accepted");
    }

    // 6. time on air, against the Semtech formula worked by hand: us-ca
    //    (SF7, 62.5 kHz: 2.048 ms a symbol), 50 bytes: ceil((400-28+28+16)/28)
    //    = 15 blocks of 5 + 8 = 83 symbols, + 20.25 preamble = 211.5 ms
    CHECK(airtime_ms(preset(0), 50) == 211, "airtime %u", (unsigned)airtime_ms(preset(0), 50));
    CHECK(preset(99).freq_hz == kPresets[0].freq_hz, "an unknown preset is not the first");

    printf("test_meshcore: %d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
