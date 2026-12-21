/*
 * test_meshy - the Meshtastic encryption of direct messages as this
 * application now gets it from meshy (components/meshy), on a PC, against
 * answers from another implementation (gen_pkc_vectors.py: Python
 * 'cryptography', protobuf encoded by hand). Up to coh8 the application had
 * an implementation of its own (meshtastic_pkc.c), checked by test_pkc and
 * test_dm with these same vectors; this replaces both.
 *
 *   ./test_meshy               all checks; exit 0 when none failed
 *   ./test_meshy open <my private key> <their public key> <frame>   (hex)
 *                              what the firmware's receive path makes of one
 *                              frame (MeshSession::processRx)
 *
 * Built with mbedTLS from ESP-IDF's own copy (the version the firmware
 * links), compiled for the host by the Makefile.
 */
#include <cstdio>
#include <cstdlib>
#include <cstring>

#define MESHTASTIC_DM_IMPLEMENTATION
#include "meshtastic_dm.h"
#include "pkc_vectors.h"

static int checks, failed;
#define CHECK(cond, ...) do { checks++; if (!(cond)) { failed++; \
    printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static size_t unhex(const char *s, uint8_t *out, size_t cap) {
    size_t n = 0;
    while (s[0] && s[1]) {
        unsigned v;
        if (n >= cap || sscanf(s, "%2x", &v) != 1) { fprintf(stderr, "bad hex\n"); exit(2); }
        out[n++] = (uint8_t)v;
        s += 2;
    }
    return n;
}

static uint32_t s_extra;
static uint32_t fixed_extra(void) { return s_extra; }

// A session at node `node` holding the key pair (pub, priv) and the peer's
// public key pinned, as the radio task sets one up.
static void session_for(MeshSession &s, uint32_t node, const uint8_t pub[32], const uint8_t priv[32],
                        uint32_t peer, const uint8_t peer_pub[32]) {
    s.init(REGION_US, MODEM_MEDIUM_FAST, ROLE_CLIENT, node);
    s.channels.addDefaultChannel();
    s.pki.load(pub, priv);
    s.node_keys.pinKey(peer, peer_pub);
}

static int cmd_open(char **a) {
    uint8_t priv[32], pub[32], their[32] = { 0 }, frame[256];
    if (unhex(a[0], priv, 32) != 32 || unhex(a[1], their, 32) != 32) { fprintf(stderr, "keys are 32 bytes\n"); return 2; }
    size_t n = unhex(a[2], frame, sizeof frame);
    static MeshRxPacket pkt;
    if (!meshParsePacket(frame, n, &pkt)) { printf("not a packet\n"); return 1; }
    printf("to !%08x  from !%08x  id %08x  hop %d/%d  want_ack %d  channel hash %02x\n",
           (unsigned)pkt.to, (unsigned)pkt.from, (unsigned)pkt.id, pkt.hop_limit, pkt.hop_start, pkt.want_ack, pkt.channel_hash);
    static const uint8_t base[32] = { 9 };
    if (!meshX25519DH(priv, base, pub)) { printf("unusable private key\n"); return 1; }
    static MeshSession s;
    session_for(s, pkt.to, pub, priv, pkt.from, their);
    static MeshRxResult r;
    if (!s.processRx(frame, n, -80, 5, &r) || !r.decrypted || !r.is_pki) {
        printf("does not open (wrong keys, damaged, or not a direct message)\n"); return 1;
    }
    printf("portnum %d, bitfield %u, payload (%zu bytes): \"%.*s\"\n", (int)r.data.portnum, (unsigned)r.data.bitfield,
           r.data.payload_len, (int)r.data.payload_len, (const char *)r.data.payload);
    return 0;
}

int main(int argc, char **argv) {
    if (argc == 5 && !strcmp(argv[1], "open")) return cmd_open(argv + 2);

    uint8_t a[64], b[64], c[64], d[300], out[320], out2[320], want[320];

    // 1. X25519 (RFC 7748 and the other implementation's cases)
    for (size_t i = 0; i < sizeof X_CASES / sizeof X_CASES[0]; i++) {
        unhex(X_CASES[i].scalar, a, 32); unhex(X_CASES[i].point, b, 32); unhex(X_CASES[i].out, want, 32);
        CHECK(meshX25519DH(a, b, out) && !memcmp(out, want, 32), "x25519 case %zu", i);
    }
    static const uint8_t base[32] = { 9 };
    for (size_t i = 0; i < sizeof PUB_CASES / sizeof PUB_CASES[0]; i++) {
        unhex(PUB_CASES[i].priv, a, 32); unhex(PUB_CASES[i].pub, want, 32);
        CHECK(meshX25519DH(a, base, out) && !memcmp(out, want, 32), "public key case %zu", i);
    }
    {   // RFC 7748 5.2: 1000 iterations
        uint8_t k[32] = { 9 }, u[32] = { 9 }, r[32];
        bool ok = true;
        for (int i = 0; i < 1000 && ok; i++) { ok = meshX25519DH(k, u, r); memcpy(u, k, 32); memcpy(k, r, 32); }
        unhex(X_ITER_1000, want, 32);
        CHECK(ok && !memcmp(k, want, 32), "x25519 after 1000 iterations");
    }
    {   // a public key of small order is refused, not turned into an all-zero key
        uint8_t zero[32] = { 0 }, priv[32];
        memset(priv, 0x42, sizeof priv);
        CHECK(!meshX25519DH(priv, zero, out), "the all-zero public key accepted");
    }

    // 2. AES-256-CCM with an 8-byte tag and no associated data, as the protocol uses it
    for (size_t i = 0; i < sizeof CCM_CASES / sizeof CCM_CASES[0]; i++) {
        if (CCM_CASES[i].tag_len != 8 || CCM_CASES[i].aad[0] || strlen(CCM_CASES[i].key) != 64) continue;
        uint8_t nonce[16] = { 0 };
        unhex(CCM_CASES[i].key, a, 32); unhex(CCM_CASES[i].nonce, nonce, 13);
        size_t ml = unhex(CCM_CASES[i].msg, d, sizeof d), wl = unhex(CCM_CASES[i].out, want, sizeof want);
        CHECK(wl == ml + 8 && meshCcmEncrypt(a, nonce, d, ml, out, out + ml, 8) && !memcmp(out, want, wl), "ccm case %zu: seal", i);
        CHECK(meshCcmDecrypt(a, nonce, want, ml, want + ml, 8, out2) && !memcmp(out2, d, ml), "ccm case %zu: open", i);
        want[0] ^= 1;
        CHECK(!meshCcmDecrypt(a, nonce, want, ml, want + ml, 8, out2), "ccm case %zu: damaged accepted", i);
    }

    // 3. direct-message payloads: the very bytes the other implementation
    //    produced, and every damaged copy refused
    for (size_t i = 0; i < sizeof DM_CASES / sizeof DM_CASES[0]; i++) {
        uint8_t pa[32], qa[32], pb[32], qb[32], extra[4], plain[300], wire[320];
        unhex(DM_CASES[i].priv_a, pa, 32); unhex(DM_CASES[i].pub_a, qa, 32);
        unhex(DM_CASES[i].priv_b, pb, 32); unhex(DM_CASES[i].pub_b, qb, 32);
        unhex(DM_CASES[i].extra, extra, 4);
        size_t pl = unhex(DM_CASES[i].plain, plain, sizeof plain);
        size_t wl = unhex(DM_CASES[i].wire, wire, sizeof wire);
        uint32_t from = DM_CASES[i].from, id = DM_CASES[i].id;

        s_extra = meshReadU32LE(extra);
        size_t n = meshPkiEncrypt(pa, qb, from, id, plain, pl, out, fixed_extra);
        if (pl > MESH_PKI_MAX_PLAINTEXT) {
            CHECK(n == 0, "dm case %zu: %zu bytes, more than a frame holds, sealed", i, pl);
            continue;
        }
        CHECK(n == wl && n == pl + MESH_PKI_OVERHEAD && !memcmp(out, wire, wl), "dm case %zu: seal", i);
        size_t m = meshPkiDecrypt(pb, qa, from, id, wire, wl, out2);
        CHECK(m == pl && !memcmp(out2, plain, pl), "dm case %zu: open", i);

        CHECK(meshPkiDecrypt(pb, qa, from ^ 1, id, wire, wl, out2) == 0, "dm case %zu: wrong sender accepted", i);
        CHECK(meshPkiDecrypt(pb, qa, from, id + 1, wire, wl, out2) == 0, "dm case %zu: wrong packet id accepted", i);
        CHECK(meshPkiDecrypt(pa, qa, from, id, wire, wl, out2) == 0, "dm case %zu: wrong key accepted", i);
        int bad = 0;
        for (size_t j = 0; j < wl; j++) {
            wire[j] ^= (uint8_t)(1u << (j & 7));
            if (meshPkiDecrypt(pb, qa, from, id, wire, wl, out2) != 0) bad++;
            wire[j] ^= (uint8_t)(1u << (j & 7));
        }
        CHECK(bad == 0, "dm case %zu: %d damaged packets accepted", i, bad);
        CHECK(meshPkiDecrypt(pb, qa, from, id, wire, wl - 1, out2) == 0, "dm case %zu: truncated packet accepted", i);
    }

    // 4. whole frames: built by the application's sender (meshBuildDmFrame)
    //    byte for byte, and opened by the receive path the radio task runs
    //    (MeshSession::processRx) at the addressee only
    for (size_t i = 0; i < sizeof FRAME_CASES / sizeof FRAME_CASES[0]; i++) {
        const auto &fc = FRAME_CASES[i];
        uint8_t pa[32], qa[32], pb[32], qb[32], extra[4], text[256], frame[256], built[256];
        unhex(fc.priv_a, pa, 32); unhex(fc.pub_a, qa, 32); unhex(fc.priv_b, pb, 32); unhex(fc.pub_b, qb, 32);
        unhex(fc.extra, extra, 4);
        size_t tl = unhex(fc.text, text, sizeof text), wl = unhex(fc.frame, frame, sizeof frame);

        size_t n = meshBuildDmFrame(built, fc.to, fc.from, fc.id, (uint8_t)fc.hop, pa, qb, meshReadU32LE(extra),
                                    PORT_TEXT_MESSAGE, text, tl, fc.ok_to_mqtt != 0);
        CHECK(n == wl && !memcmp(built, frame, wl), "frame %zu: built frame differs (%zu bytes, want %zu)", i, n, wl);

        static MeshSession rx;
        static MeshRxResult r;
        session_for(rx, fc.to, qb, pb, fc.from, qa);
        CHECK(rx.processRx(frame, wl, -80, 5, &r) && r.decrypted && r.is_pki && !r.is_duplicate,
              "frame %zu: the addressee does not open it", i);
        CHECK(r.packet.to == fc.to && r.packet.from == fc.from && r.packet.id == fc.id && r.packet.want_ack &&
              r.packet.hop_limit == fc.hop && r.packet.hop_start == fc.hop, "frame %zu: header fields", i);
        CHECK(r.data.portnum == PORT_TEXT_MESSAGE && r.data.payload_len == tl && !memcmp(r.data.payload, text, tl),
              "frame %zu: text differs", i);
        CHECK((r.data.bitfield & 1) == (unsigned)fc.ok_to_mqtt, "frame %zu: bitfield", i);
        CHECK(rx.pendingAckLen() > 0, "frame %zu: no acknowledgement queued for a want_ack message", i);
        CHECK(rx.processRx(frame, wl, -80, 5, &r) && r.decrypted && r.is_duplicate,
              "frame %zu: heard twice and not flagged a duplicate", i);

        // another node, with the sender's key but not the addressee's private key
        static MeshSession other;
        session_for(other, fc.to, qa, pa, fc.from, qa);
        CHECK(other.processRx(frame, wl, -80, 5, &r) && !r.decrypted, "frame %zu: opened with the wrong key", i);
        // a damaged copy
        frame[16 + (wl - 16) / 2] ^= 0x04;
        session_for(rx, fc.to, qb, pb, fc.from, qa);
        CHECK(rx.processRx(frame, wl, -80, 5, &r) && !r.decrypted, "frame %zu: damaged frame opened", i);
    }

    {   // too long for one frame: refused, not truncated
        uint8_t priv[32], pub[32], text[240], frame[256];
        memset(priv, 0x31, sizeof priv);
        CHECK(meshX25519DH(priv, base, pub), "key pair");
        memset(text, 'a', sizeof text);
        CHECK(meshBuildDmFrame(frame, 1, 2, 3, 3, priv, pub, 0, PORT_TEXT_MESSAGE, text, 223, true) == 0, "223 bytes fitted");
        CHECK(meshBuildDmFrame(frame, 1, 2, 3, 3, priv, pub, 0, PORT_TEXT_MESSAGE, text, 222, false) == 255, "222 bytes without bitfield");
        CHECK(meshBuildDmFrame(frame, 1, 2, 3, 3, priv, pub, 0, PORT_TEXT_MESSAGE, text, 220, true) == 255, "220 bytes with bitfield");
        CHECK(meshBuildDmFrame(frame, 1, 2, 3, 3, priv, pub, 0, PORT_TEXT_MESSAGE, text, 221, true) == 0, "221 bytes with bitfield fitted");
    }
    {   // Routing payloads: an acknowledgement and two refusals
        const uint8_t ack[] = { 0x18, 0x00 }, nokey[] = { 0x18, 0x23 }, nochan[] = { 0x18, 0x06 };
        MeshRouting r;
        CHECK(meshDecodeRouting(ack, 2, &r) && r.error == MESH_ROUTING_NONE, "ack");
        CHECK(meshDecodeRouting(nokey, 2, &r) && r.error == MESH_ROUTING_PKI_UNKNOWN_PUBKEY, "PKI_UNKNOWN_PUBKEY");
        CHECK(meshDecodeRouting(nochan, 2, &r) && r.error == MESH_ROUTING_NO_CHANNEL, "NO_CHANNEL");
    }
    (void)c;
    printf("test_meshy: %d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
