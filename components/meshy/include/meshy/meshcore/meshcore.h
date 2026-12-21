// SPDX-License-Identifier: BSD-3-Clause
//
// meshcore.h
//
// Top-level public header for the meshy-meshcore library.  Aggregates the
// detail headers that make up the codec core, and -- when the user has
// `#define`d MESHY_MESHCORE_IMPLEMENTATION before including this file -- pulls
// in the implementation block of the selected crypto backend.
//
// stb-style usage:
//
//   In every translation unit that uses meshy-meshcore:
//     #include <meshy/meshcore/meshcore.h>
//
//   In exactly one translation unit (typically src/meshcore_impl.cpp):
//     #define MESHY_MESHCORE_IMPLEMENTATION
//     #define MESHY_MESHCORE_CRYPTO_USE_OPENSSL    // or MBEDTLS, or NULL
//     #include <meshy/meshcore/meshcore.h>
//
// CMake (and the IDF component) define MESHY_MESHCORE_CRYPTO_USE_* as a
// compile flag for the implementation TU, so users typically don't
// have to set it themselves.

#ifndef MESHY_MESHCORE_MESHCORE_H
#define MESHY_MESHCORE_MESHCORE_H

#include "meshy/meshcore/detail/common.h"
#include "meshy/meshcore/detail/endian.h"
#include "meshy/meshcore/detail/hex.h"
#include "meshy/meshcore/detail/base64.h"
#include "meshy/meshcore/detail/crypto_backend.h"

// Include the chosen backend header.  These headers contribute *no* code
// to the user's TU unless MESHY_MESHCORE_IMPLEMENTATION is defined; the
// inline-only utilities they provide are always safe to include.
#include "meshy/meshcore/detail/crypto_null.h"
#include "meshy/meshcore/detail/crypto_openssl.h"
#include "meshy/meshcore/detail/crypto_mbedtls.h"

// §3 encrypt-then-MAC composite helper.  Inline-only; depends on the
// crypto-backend abstraction, not on any specific backend.
#include "meshy/meshcore/detail/composite.h"

// §4 Identity (seed + pubkey, first-byte rejection rule, bounded keygen).
#include "meshy/meshcore/detail/identity.h"

// §6 Wire format (frame envelope, header byte, path-length byte,
// route/payload-type enums, decode/encode pair) and §7 packet hash.
#include "meshy/meshcore/detail/wire.h"

// §11.7 / §13 ADVERT codec.
#include "meshy/meshcore/detail/payload_advert.h"

// §11.1 PAIR-ENC envelope wrapping the §3 composite.
#include "meshy/meshcore/detail/payload_pair_enc.h"

// §11.5 TXT_MSG plaintext + §14 ACK CRC formulas.
#include "meshy/meshcore/detail/payload_txt_msg.h"

// §11.6 ACK 4-byte CRC payload.
#include "meshy/meshcore/detail/payload_ack.h"

// §11.1 / §12 CHAN-ENC envelope + channel-key derivation.
#include "meshy/meshcore/detail/payload_chan_enc.h"

// §11.9 GRP_DATA plaintext codec.  GRP_TXT reuses
// TxtMsgPlaintext from payload_txt_msg.h since §11.8 says it has the
// same plaintext shape.
#include "meshy/meshcore/detail/payload_grp_data.h"

// §11.1 / §11.10 ANON-ENC envelope + ANON_REQ plaintext layouts.
#include "meshy/meshcore/detail/payload_anon_enc.h"

// §11.11 PATH plaintext codec.
#include "meshy/meshcore/detail/payload_path.h"

// §11.12 TRACE codec -- payload + path-field SNR cursor mutation.
#include "meshy/meshcore/detail/payload_trace.h"

// §11.14 CONTROL codecs (DISCOVER_REQ / DISCOVER_RESP).
#include "meshy/meshcore/detail/payload_control.h"

// §11.13 MULTIPART sub-header codec.
#include "meshy/meshcore/detail/payload_multipart.h"

// §10 transport-code derivation.
#include "meshy/meshcore/detail/transport_code.h"

// §7 packet-hash and ACK-CRC dedup tables.
#include "meshy/meshcore/detail/dedup.h"

// §11.7 ADVERT strict-monotonicity replay guard.
#include "meshy/meshcore/detail/advert_monotonicity.h"

// §18 receive-pipeline decision helpers.
#include "meshy/meshcore/detail/pipeline.h"

// §5 radio parameters, and decode_frame for a frame tagged as MeshCore by
// meshy/identify.h.
#include "meshy/meshcore/detail/radio.h"

// ---------------------------------------------------------------------------
// Backend-selection sanity check.  Triggered only inside the
// implementation TU, where exactly one backend macro must be set.
//
// We can't use `defined()` inside a macro substitution (-Wexpansion-to-defined),
// so we map each MESHY_MESHCORE_CRYPTO_USE_* presence to a 0/1 contribution via a
// chain of #if blocks and sum them at the preprocessor.
// ---------------------------------------------------------------------------
#if defined(MESHY_MESHCORE_IMPLEMENTATION)

  #if defined(MESHY_MESHCORE_CRYPTO_USE_OPENSSL)
    #define MESHY_MESHCORE_BACKEND_OPENSSL_ 1
  #else
    #define MESHY_MESHCORE_BACKEND_OPENSSL_ 0
  #endif
  #if defined(MESHY_MESHCORE_CRYPTO_USE_MBEDTLS)
    #define MESHY_MESHCORE_BACKEND_MBEDTLS_ 1
  #else
    #define MESHY_MESHCORE_BACKEND_MBEDTLS_ 0
  #endif
  #if defined(MESHY_MESHCORE_CRYPTO_USE_NULL)
    #define MESHY_MESHCORE_BACKEND_NULL_ 1
  #else
    #define MESHY_MESHCORE_BACKEND_NULL_ 0
  #endif

  #define MESHY_MESHCORE_BACKEND_COUNT_                                    \
      (MESHY_MESHCORE_BACKEND_OPENSSL_ +                                   \
       MESHY_MESHCORE_BACKEND_MBEDTLS_ +                                   \
       MESHY_MESHCORE_BACKEND_NULL_)

  #if MESHY_MESHCORE_BACKEND_COUNT_ == 0
    #error "meshy-meshcore: define one of MESHY_MESHCORE_CRYPTO_USE_OPENSSL, "   \
           "MESHY_MESHCORE_CRYPTO_USE_MBEDTLS, or MESHY_MESHCORE_CRYPTO_USE_NULL "    \
           "before including <meshy/meshcore/meshcore.h> in the implementation TU."
  #elif MESHY_MESHCORE_BACKEND_COUNT_ > 1
    #error "meshy-meshcore: define EXACTLY ONE of MESHY_MESHCORE_CRYPTO_USE_OPENSSL, " \
           "MESHY_MESHCORE_CRYPTO_USE_MBEDTLS, or MESHY_MESHCORE_CRYPTO_USE_NULL."
  #endif

  #undef MESHY_MESHCORE_BACKEND_COUNT_
  #undef MESHY_MESHCORE_BACKEND_OPENSSL_
  #undef MESHY_MESHCORE_BACKEND_MBEDTLS_
  #undef MESHY_MESHCORE_BACKEND_NULL_

#endif  // MESHY_MESHCORE_IMPLEMENTATION

#endif  // MESHY_MESHCORE_MESHCORE_H
