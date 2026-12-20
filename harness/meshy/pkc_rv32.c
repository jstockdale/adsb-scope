/* The PKC checks built with the firmware's own compiler for RV32 and run under
 * qemu-riscv32: no C library I/O, results through raw Linux system calls. */
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "meshtastic_pkc.h"
#include "pkc_vectors.h"

static long sys(long n, long a, long b, long c)
{
    register long a7 __asm__("a7") = n, a0 __asm__("a0") = a, a1 __asm__("a1") = b, a2 __asm__("a2") = c;
    __asm__ volatile("ecall" : "+r"(a0) : "r"(a7), "r"(a1), "r"(a2) : "memory");
    return a0;
}
static void say(const char *s) { sys(64, 1, (long)s, (long)strlen(s)); }
static void num(unsigned v) { char b[12]; int i = 11; b[i] = 0; do { b[--i] = (char)('0' + v % 10); v /= 10; } while (v); say(b + i); }
static int hv(char c) { return c <= '9' ? c - '0' : c - 'a' + 10; }
static size_t unhex(const char *s, uint8_t *o) { size_t n = 0; while (s[0] && s[1]) { o[n++] = (uint8_t)(hv(s[0]) << 4 | hv(s[1])); s += 2; } return n; }

int main(void)
{
    static uint8_t a[600], b[600], c[600], d[600], out[600], want[600];
    unsigned checks = 0, failed = 0;
#define CK(x) do { checks++; if (!(x)) { failed++; say("FAIL line "); num(__LINE__); say("\n"); } } while (0)
    int st = mpkc_selftest();
    say("mpkc_selftest = "); num((unsigned)st); say("\n");
    CK(st == 0);
    for (size_t i = 0; i < sizeof X_CASES / sizeof X_CASES[0]; i++) {
        unhex(X_CASES[i].scalar, a); unhex(X_CASES[i].point, b); unhex(X_CASES[i].out, c);
        mpkc_x25519(out, a, b); CK(!memcmp(out, c, 32));
    }
    for (size_t i = 0; i < sizeof PUB_CASES / sizeof PUB_CASES[0]; i++) {
        unhex(PUB_CASES[i].priv, a); unhex(PUB_CASES[i].pub, c);
        mpkc_public_key(out, a); CK(!memcmp(out, c, 32));
    }
    {
        uint8_t k[32] = { 9 }, u[32] = { 9 }, r[32];
        for (int i = 0; i < 1000; i++) { mpkc_x25519(r, k, u); memcpy(u, k, 32); memcpy(k, r, 32); }
        unhex(X_ITER_1000, c); CK(!memcmp(k, c, 32));
    }
    for (size_t i = 0; i < sizeof CCM_CASES / sizeof CCM_CASES[0]; i++) {
        size_t kl = unhex(CCM_CASES[i].key, a); unhex(CCM_CASES[i].nonce, b);
        size_t al = unhex(CCM_CASES[i].aad, c), ml = unhex(CCM_CASES[i].msg, d), tl = (size_t)CCM_CASES[i].tag_len;
        size_t wl = unhex(CCM_CASES[i].out, want);
        CK(mpkc_ccm_seal(a, (int)kl * 8, b, al ? c : NULL, al, d, ml, out, out + ml, tl) == 0 && wl == ml + tl && !memcmp(out, want, wl));
        CK(mpkc_ccm_open(a, (int)kl * 8, b, al ? c : NULL, al, want, ml, want + ml, tl, out) == 0 && !memcmp(out, d, ml));
    }
    for (size_t i = 0; i < sizeof DM_CASES / sizeof DM_CASES[0]; i++) {
        uint8_t pa[32], qa[32], pb[32], qb[32], ka[32], kb[32], extra[4];
        unhex(DM_CASES[i].priv_a, pa); unhex(DM_CASES[i].pub_a, qa); unhex(DM_CASES[i].priv_b, pb); unhex(DM_CASES[i].pub_b, qb);
        unhex(DM_CASES[i].extra, extra);
        size_t pl = unhex(DM_CASES[i].plain, d), wl = unhex(DM_CASES[i].wire, want);
        CK(mpkc_derive_key(pa, qb, ka) == 0 && mpkc_derive_key(pb, qa, kb) == 0 && !memcmp(ka, kb, 32));
        CK(mpkc_seal(ka, DM_CASES[i].from, DM_CASES[i].id, extra, d, pl, out) == wl && !memcmp(out, want, wl));
        CK(mpkc_open(kb, DM_CASES[i].from, DM_CASES[i].id, want, wl, out) == (int)pl && !memcmp(out, d, pl));
        want[0] ^= 1;
        CK(mpkc_open(kb, DM_CASES[i].from, DM_CASES[i].id, want, wl, out) == -1);
    }
    say("rv32: "); num(checks); say(" checks, "); num(failed); say(" failed\n");
    return failed ? 1 : 0;
}
void _start(void) { sys(93, main(), 0, 0); for (;;) { } }
