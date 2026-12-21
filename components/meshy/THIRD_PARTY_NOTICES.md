# Third-party notices

meshy is BSD-3-Clause ([LICENSE](LICENSE)). Two parts of the tree are
someone else's work under their own licences, each kept exactly as its
authors released it: a crypto library that is compiled into some builds,
and a set of test vectors that is not compiled into anything.

## Monocypher

- **What**: Monocypher 4.0.3, <https://monocypher.org/>, five files in
  [src/monocypher/](src/monocypher/README.md), unmodified. That directory's
  README records where they came from and the SHA-256 of each;
  `tests/check_third_party.sh` holds them to it.
- **Used for**:
  1. Ed25519 (RFC 8032) for the MeshCore side when it is built on mbedTLS,
     which has none. Builds of the MeshCore side on OpenSSL, and the
     Meshtastic-compatible side on either library, do not use it.
  2. The Kestrel side's default crypto backend (`MONOCYPHER`): Ed25519,
     X25519 and ChaCha20-Poly1305. (That side's BLAKE2s is meshy's own.)
     Because the Kestrel side is built by default and uses this backend by
     default, a default desktop build and the ESP-IDF component compile
     Monocypher. Configure with `-DMESHY_KESTREL_CRYPTO_BACKEND=OPENSSL`
     (or `-DMESHY_BUILD_KESTREL=OFF`) for a build without it.
- **Licence**: Monocypher is dual-licensed, 2-clause BSD or CC0-1.0, at the
  user's choice. meshy uses it under the 2-clause BSD licence, reproduced
  here as that licence requires of binary distributions:

```
Copyright (c) 2017-2023, Loup Vaillant
Copyright (c) 2017-2019, Michael Savage
Copyright (c) 2017-2023, Fabio Scotoni
All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are
met:

1. Redistributions of source code must retain the above copyright
   notice, this list of conditions and the following disclaimer.

2. Redistributions in binary form must reproduce the above copyright
   notice, this list of conditions and the following disclaimer in the
   documentation and/or other materials provided with the
   distribution.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
"AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
(INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
```

If you ship a binary that includes the MeshCore side built on mbedTLS, or
the Kestrel side on its default backend (any ESP-IDF firmware that uses
either), include the notice above in your documentation or other
materials, as the second condition says.

## Kestrel v1 vector packs

- **What**: six JSON files of test vectors in
  [tests/kestrel/vectors/](tests/kestrel/vectors/README.md), copied
  unmodified from `tests/vectors/` of the Kestrel specification's
  repository, <https://github.com/kitchensinklabs/kestrel>. That
  directory's README records the commit they were compared with and the
  SHA-256 of each; `tests/check_third_party.sh` holds them to it.
- **Used for**: the Kestrel side's tests read their expected values from
  them. They are data for tests. Nothing of them is compiled into the
  library or into a program that uses it.
- **Licence**: Apache-2.0 or MIT, at the user's choice, as that repository
  states in its `Cargo.toml` and in the SPDX line at the top of its files.
  It carries no licence text file of its own.
