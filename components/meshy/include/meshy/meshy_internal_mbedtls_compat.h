// SPDX-License-Identifier: BSD-3-Clause
//
// Internal: mbedtls compatibility across v2.x and v3.x.
//
// ESP-IDF v5.4.1 ships mbedtls 3.x where the one-shot SHA-256 entry point
// is plain mbedtls_sha256(). mbedtls 2.x exposes the same function as
// mbedtls_sha256_ret(). The library targets the 3.x name; this shim
// remaps it for older mbedtls so off-target validation builds succeed.

#ifndef MESHY_MBEDTLS_COMPAT_H
#define MESHY_MBEDTLS_COMPAT_H

#include <mbedtls/version.h>

#if MBEDTLS_VERSION_MAJOR < 3
  #include <mbedtls/sha256.h>
  static inline int mesh_sha256_oneshot(const unsigned char* in, size_t ilen,
                                        unsigned char out[32]) {
      return mbedtls_sha256_ret(in, ilen, out, 0);
  }
#else
  #include <mbedtls/sha256.h>
  static inline int mesh_sha256_oneshot(const unsigned char* in, size_t ilen,
                                        unsigned char out[32]) {
      return mbedtls_sha256(in, ilen, out, 0);
  }
#endif

#endif // MESHY_MBEDTLS_COMPAT_H
