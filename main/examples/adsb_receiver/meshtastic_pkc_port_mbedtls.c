/*
 * The two primitives meshtastic_pkc.c takes from its platform, on mbedTLS
 * as ESP-IDF ships it (hardware AES and SHA on the ESP32-P4).
 */
#include "meshtastic_pkc.h"

#include "mbedtls/aes.h"
#include "mbedtls/sha256.h"

void mpkc_port_sha256(const uint8_t *data, size_t len, uint8_t out[32])
{
    mbedtls_sha256(data, len, out, 0);            /* 0: SHA-256, not SHA-224 */
}

int mpkc_port_aes_encrypt(const uint8_t *key, int key_bits,
                          const uint8_t in[16], uint8_t out[16])
{
    mbedtls_aes_context ctx;
    mbedtls_aes_init(&ctx);
    int r = mbedtls_aes_setkey_enc(&ctx, key, (unsigned)key_bits);
    if (r == 0) r = mbedtls_aes_crypt_ecb(&ctx, MBEDTLS_AES_ENCRYPT, in, out);
    mbedtls_aes_free(&ctx);
    return r;
}
