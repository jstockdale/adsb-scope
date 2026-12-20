/*
 * test_dm - whole direct-message frames (meshtastic_dm.h, the code the radio
 * task calls) on a PC, against frames built by another implementation
 * (gen_pkc_vectors.py: Python 'cryptography', protobuf encoded by hand).
 *
 *   ./test_dm                         all checks; exit 0 when none failed
 *   ./test_dm open <my private key> <their public key> <frame>      (hex)
 *                                     what the firmware makes of one frame
 */
#include <cstdio>
#include <cstdlib>
#include <cstring>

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

static int cmd_open(char **a) {
    uint8_t priv[32], pub[32], frame[256], key[32];
    if (unhex(a[0], priv, 32) != 32 || unhex(a[1], pub, 32) != 32) { fprintf(stderr, "keys are 32 bytes\n"); return 2; }
    size_t n = unhex(a[2], frame, sizeof frame);
    static MeshRxPacket pkt;
    static MeshData data;
    if (!meshParsePacket(frame, n, &pkt)) { printf("not a packet\n"); return 1; }
    printf("to !%08x  from !%08x  id %08x  hop %d/%d  want_ack %d  channel hash %02x\n",
           (unsigned)pkt.to, (unsigned)pkt.from, (unsigned)pkt.id, pkt.hop_limit, pkt.hop_start, pkt.want_ack, pkt.channel_hash);
    if (!meshIsDmFor(&pkt, pkt.to)) { printf("not shaped like a direct message\n"); return 1; }
    if (mpkc_derive_key(priv, pub, key)) { printf("unusable public key\n"); return 1; }
    if (!meshOpenDm(&pkt, key, &data)) { printf("does not open (wrong keys, damaged, or not a Data protobuf)\n"); return 1; }
    printf("portnum %d, bitfield %u, payload (%zu bytes): \"%.*s\"\n", (int)data.portnum, (unsigned)data.bitfield,
           data.payload_len, (int)data.payload_len, (const char *)data.payload);
    return 0;
}

int main(int argc, char **argv) {
    if (argc == 5 && !strcmp(argv[1], "open")) return cmd_open(argv + 2);
    if (argc != 1) { fprintf(stderr, "usage: test_dm | test_dm open <private hex> <public hex> <frame hex>\n"); return 2; }

    static MeshRxPacket pkt;
    static MeshData data;
    (void)X_ITER_1000; (void)X_CASES; (void)PUB_CASES; (void)CCM_CASES; (void)DM_CASES;
    for (size_t i = 0; i < sizeof FRAME_CASES / sizeof FRAME_CASES[0]; i++) {
        const auto &c = FRAME_CASES[i];
        uint8_t pa[32], qa[32], pb[32], qb[32], ka[32], kb[32], extra[4], text[256], want[256], frame[256];
        unhex(c.priv_a, pa, 32); unhex(c.pub_a, qa, 32); unhex(c.priv_b, pb, 32); unhex(c.pub_b, qb, 32);
        unhex(c.extra, extra, 4);
        size_t tl = unhex(c.text, text, sizeof text), wl = unhex(c.frame, want, sizeof want);
        CHECK(mpkc_derive_key(pa, qb, ka) == 0 && mpkc_derive_key(pb, qa, kb) == 0, "frame %zu: keys", i);

        // sending: the same bytes the other implementation put on the air
        size_t n = meshBuildDmFrame(frame, c.to, c.from, c.id, (uint8_t)c.hop, ka, extra,
                                    PORT_TEXT_MESSAGE, text, tl, c.ok_to_mqtt != 0);
        CHECK(n == wl && !memcmp(frame, want, wl), "frame %zu: built frame differs (%zu bytes, want %zu)", i, n, wl);

        // receiving, at the addressee
        CHECK(meshParsePacket(want, wl, &pkt), "frame %zu: parse", i);
        CHECK(pkt.to == c.to && pkt.from == c.from && pkt.id == c.id && pkt.want_ack &&
              pkt.hop_limit == c.hop && pkt.hop_start == c.hop, "frame %zu: header fields", i);
        CHECK(meshIsDmFor(&pkt, c.to), "frame %zu: not taken for a direct message", i);
        CHECK(!meshIsDmFor(&pkt, c.to ^ 1), "frame %zu: taken for another node's", i);
        CHECK(meshOpenDm(&pkt, kb, &data), "frame %zu: does not open", i);
        CHECK(data.portnum == PORT_TEXT_MESSAGE && data.payload_len == tl && !memcmp(data.payload, text, tl),
              "frame %zu: text differs", i);
        CHECK((data.bitfield & 1) == (unsigned)c.ok_to_mqtt, "frame %zu: bitfield", i);

        // a third node, and damage
        CHECK(!meshOpenDm(&pkt, qa, &data), "frame %zu: opened with a wrong key", i);
        pkt.payload[pkt.payload_len / 2] ^= 0x04;
        CHECK(!meshOpenDm(&pkt, kb, &data), "frame %zu: damaged frame opened", i);
    }

    {   // too long for one frame: refused, not truncated
        uint8_t key[32] = { 1 }, extra[4] = { 0 }, text[240], frame[256];
        memset(text, 'a', sizeof text);
        CHECK(meshBuildDmFrame(frame, 1, 2, 3, 3, key, extra, PORT_TEXT_MESSAGE, text, 223, true) == 0, "223 bytes fitted");
        CHECK(meshBuildDmFrame(frame, 1, 2, 3, 3, key, extra, PORT_TEXT_MESSAGE, text, 222, false) == 255, "222 bytes without bitfield");
        CHECK(meshBuildDmFrame(frame, 1, 2, 3, 3, key, extra, PORT_TEXT_MESSAGE, text, 220, true) == 255, "220 bytes with bitfield");
    }
    {   // Routing payloads: what an acknowledgement and two refusals look like
        const uint8_t ack[] = { 0x18, 0x00 }, nokey[] = { 0x18, 0x23 }, nochan[] = { 0x18, 0x06 }, req[] = { 0x0a, 0x00 };
        CHECK(meshRoutingError(ack, 2) == 0, "ack");
        CHECK(meshRoutingError(nokey, 2) == 35, "PKI_UNKNOWN_PUBKEY");
        CHECK(meshRoutingError(nochan, 2) == 6, "NO_CHANNEL");
        CHECK(meshRoutingError(req, 2) == 0, "route request");
        CHECK(meshRoutingError(ack, 0) == 0, "empty");
    }
    printf("test_dm: %d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
