# Monocypher, as vendored in meshy

These five files are a third-party library, kept exactly as released. They
are not meshy's and are not under meshy's licence.

| | |
|---|---|
| Project | Monocypher, <https://monocypher.org/> |
| Version | 4.0.3 |
| Obtained from | `https://monocypher.org/download/monocypher-4.0.3.tar.gz`, the project's release archive |
| Archive SHA-256 | `8cc9bc341a66249016db9bd70e9142d8d0aef9945973744b1ac05dbc55d8ee66` |
| Licence | BSD-2-Clause OR CC0-1.0, at the user's choice. meshy uses it under **BSD-2-Clause**; the text is in `LICENCE.md` here and in the header of each file. |
| Changes made | **None.** |

| File here | In the archive | SHA-256 |
|---|---|---|
| `monocypher.c` | `src/monocypher.c` | `57eb914fc88136119bd41655cccb8c250048bf54d470540625186f8ab16f64be` |
| `monocypher.h` | `src/monocypher.h` | `c494da712122da7ff679fdcf318a5317e84972b6c950fe9d896212947797facd` |
| `monocypher-ed25519.c` | `src/optional/monocypher-ed25519.c` | `60fce3578fb00b00da96490653d993c4cb427b1e1be38183285c66e04d22cc18` |
| `monocypher-ed25519.h` | `src/optional/monocypher-ed25519.h` | `abc4fad381879f5c29176ebe014b9189956b3dfe0a3e36459b6990bc57212380` |
| `LICENCE.md` | `LICENCE.md` | `5f8360e4c06ddcc584bdb4b210c6af824c4bb301e6a9a521869b6d90795ca4b3` |

`tests/check_third_party.sh` compares the files with these hashes, so an
edit to any of them fails the checks.

## What meshy uses it for

One thing: Ed25519 for the MeshCore side when that side is built on
mbedTLS, which has no Ed25519 of its own (mbedTLS 3.6, including the one in
ESP-IDF v5.4). Three functions are called, all from `monocypher-ed25519.c`,
which is the RFC 8032 Ed25519 with SHA-512: `crypto_ed25519_key_pair`,
`crypto_ed25519_sign` and `crypto_ed25519_check`; and `crypto_wipe`. The
`crypto_eddsa_*` signing functions in `monocypher.c` are a different scheme
(the same curve with BLAKE2b) and are not used.

Builds on OpenSSL do not compile these files: OpenSSL has Ed25519.

## How it is compiled

As C++, through two small files of meshy's, `src/meshcore_monocypher.cpp`
and `src/meshcore_ed25519_monocypher.cpp`, which define
`MONOCYPHER_CPP_NAMESPACE` (a switch Monocypher provides) so that every
symbol lands in namespace `meshy_meshcore_monocypher`. A program that links
its own copy of Monocypher, of any version, does not collide with this one.

## Updating

Replace the five files from a newer release archive, update the version,
the archive hash and the table above, and run `make meshcore-check` with
`MBEDTLS_DIR` set so the mbedTLS configuration is built: `test_ed25519`
holds the result to RFC 8032's vectors and to OpenSSL.
