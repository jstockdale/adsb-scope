// SPDX-License-Identifier: BSD-3-Clause
//
// meshy/kestrel/kestrel.h
//
// Top-level public header for meshy::kestrel (Kestrel v1, RFC-0001..RFC-0006).
// Aggregates the wire, Deterministic CBOR, BLAKE2s/HKDF, self-certifying
// beacon/KeyStore, Mode A/B group channel, forward-secret Noise_IK + Double
// Ratchet DM + ACK_RECEIPT, KS-BLE-1 piconet framing, and RFC-0006
// GatewayEnvelope codecs.
//
// stb-style usage:
//
//   In every translation unit that uses meshy::kestrel:
//     #include <meshy/kestrel/kestrel.h>
//
//   In exactly one translation unit (typically src/kestrel_impl.cpp):
//     #define MESHY_KESTREL_IMPLEMENTATION
//     #define MESHY_KESTREL_CRYPTO_USE_MONOCYPHER  // or OPENSSL, or NULL
//     #include <meshy/kestrel/kestrel.h>

#ifndef MESHY_KESTREL_KESTREL_H
#define MESHY_KESTREL_KESTREL_H

#include "meshy/kestrel/detail/common.h"
#include "meshy/kestrel/detail/blake2s.h"
#include "meshy/kestrel/detail/wire.h"
#include "meshy/kestrel/detail/radio.h"
#include "meshy/kestrel/detail/cbor.h"
#include "meshy/kestrel/detail/piconet.h"
#include "meshy/kestrel/detail/gateway.h"
#include "meshy/kestrel/detail/crypto_backend.h"
#include "meshy/kestrel/detail/crypto_null.h"
#include "meshy/kestrel/detail/crypto_openssl.h"
#include "meshy/kestrel/detail/crypto_monocypher.h"
#include "meshy/kestrel/detail/beacon.h"
#include "meshy/kestrel/detail/group.h"
#include "meshy/kestrel/detail/noise_ik.h"

#if defined(MESHY_KESTREL_IMPLEMENTATION)

  #if defined(MESHY_KESTREL_CRYPTO_USE_MONOCYPHER)
    #define MESHY_KESTREL_BACKEND_MONOCYPHER_ 1
  #else
    #define MESHY_KESTREL_BACKEND_MONOCYPHER_ 0
  #endif
  #if defined(MESHY_KESTREL_CRYPTO_USE_OPENSSL)
    #define MESHY_KESTREL_BACKEND_OPENSSL_ 1
  #else
    #define MESHY_KESTREL_BACKEND_OPENSSL_ 0
  #endif
  #if defined(MESHY_KESTREL_CRYPTO_USE_NULL)
    #define MESHY_KESTREL_BACKEND_NULL_ 1
  #else
    #define MESHY_KESTREL_BACKEND_NULL_ 0
  #endif

  #define MESHY_KESTREL_BACKEND_COUNT_                                   \
      (MESHY_KESTREL_BACKEND_MONOCYPHER_ +                               \
       MESHY_KESTREL_BACKEND_OPENSSL_ +                                  \
       MESHY_KESTREL_BACKEND_NULL_)

  #if MESHY_KESTREL_BACKEND_COUNT_ == 0
    #error "meshy-kestrel: define one of MESHY_KESTREL_CRYPTO_USE_MONOCYPHER, " \
           "MESHY_KESTREL_CRYPTO_USE_OPENSSL, or MESHY_KESTREL_CRYPTO_USE_NULL " \
           "before including <meshy/kestrel/kestrel.h> in the implementation TU."
  #elif MESHY_KESTREL_BACKEND_COUNT_ > 1
    #error "meshy-kestrel: define EXACTLY ONE of MESHY_KESTREL_CRYPTO_USE_MONOCYPHER, " \
           "MESHY_KESTREL_CRYPTO_USE_OPENSSL, or MESHY_KESTREL_CRYPTO_USE_NULL."
  #endif

  #undef MESHY_KESTREL_BACKEND_COUNT_
  #undef MESHY_KESTREL_BACKEND_MONOCYPHER_
  #undef MESHY_KESTREL_BACKEND_OPENSSL_
  #undef MESHY_KESTREL_BACKEND_NULL_

#endif  // MESHY_KESTREL_IMPLEMENTATION

#endif  // MESHY_KESTREL_KESTREL_H
