<!-- MESHY-MIGRATE-IGNORE -->
# meshy

A C++17 library for LoRa mesh radio protocols. Each protocol it speaks is
a side of the library with its own headers, namespace and tests. A front
door says which side a received frame belongs to and hands the frame over
tagged for it, so that giving a frame to the wrong decoder does not
compile.

<!-- One row per side. A new side adds: a row here and under "Which header",
     a row under "Crypto", a subsection of "The other sides", its sync word
     and handler in "More than one protocol", a line in "Wire compatibility",
     and its entries in "Layout" and "Documentation". -->

| Side | Speaks | State | LoRa sync word |
|---|---|---|---|
| Meshtastic-compatible | a subset of the Meshtastic® protocol, sufficient to participate as a CLIENT, CLIENT_MUTE, or ROUTER_LATE node | released; validated on a device and on the air | `0x2B` |
| MeshCore | a subset of the MeshCore protocol: the frame envelope, the encrypted payloads, and the receive and forwarding rules | pre-release; passes every vector from the specification's author, runs on an ESP32-S3, reads a live network's frames as the reference parser does, verifies the signatures on its ADVERTs and decrypts group messages on its public channel; it has not yet exchanged a packet with a real device | `0x12` |
| Kestrel | Kestrel v1 as its RFCs 0001 to 0006 specify it: the frame header, CBOR payloads, signed identity beacons, direct messages over a Noise handshake with a ratchet, two kinds of group channel, BLE piconet framing and the gateway envelope | pre-release; passes six of the Kestrel specification's nine vector packs on every crypto backend, the other three being for parts it does not implement; runs on an ESP32-S3, where it has received and verified the identity beacons of three nodes; it has sent nothing on the air | `0x56` |

### Which header

| For | Include | Link | Needs |
|---|---|---|---|
| the Meshtastic-compatible side | `<meshy/meshy.h>` | nothing: header-only | mbedtls, or OpenSSL 3 |
| the MeshCore side | `<meshy/meshcore/meshcore.h>` | `meshy::meshcore` | OpenSSL 3, or mbedTLS 3.x |
| the Kestrel side | `<meshy/kestrel/kestrel.h>` | `meshy::kestrel` | nothing outside this tree by default |
| a program that receives for several | `<meshy/protocols.h>` | the sides it uses | what those sides need |

The Meshtastic-compatible side is the original library, and it has not
moved: a program that includes `<meshy/meshy.h>` and uses `MeshSession`
builds and behaves as before. The sections from
[What's implemented](#whats-implemented) to
[Use OpenSSL instead of mbedtls](#use-openssl-instead-of-mbedtls) are about
it. [The other sides](#the-other-sides) and
[More than one protocol](#more-than-one-protocol) follow.

> **Not affiliated with, endorsed by, or sponsored by the Meshtastic
> project or Meshtastic LLC.** "Meshtastic" is a registered trademark of
> Meshtastic LLC; it is used here only to name the protocol with which
> this library is wire-compatible (nominative use).
>
> **Not affiliated with, endorsed by, or sponsored by the MeshCore project
> either.** "MeshCore" is used here only to name the protocol. Both sides
> are written from wire-format specifications, not from either project's
> source ([CONTRIBUTING.md](CONTRIBUTING.md)).
>
> Kestrel is specified in the open: its RFCs and vector packs are at
> <https://github.com/kitchensinklabs/kestrel>, under Apache-2.0 or MIT.

- **Status**: 1.0.1 is the latest tagged release. `main` also carries the
  audit and on-device validation fixes made since, the MeshCore side, the
  Kestrel side, and the protocol front door, none of which are in a tagged
  release yet. **429 / 429 conformance vectors pass.** Coming from the
  pre-release name, 1.0.0 or 1.0.1? See [Upgrading](#upgrading).
- **Target**: ESP-IDF v5.4.1 on ESP32-P4 and ESP32-S3. Off-target builds
  (Linux, gcc and clang) are supported for validation and unit testing.
- **Crypto**: each side reaches its crypto library on its own, so a
  program pays only for the sides it uses.

  | Side | Crypto library |
  |---|---|
  | Meshtastic-compatible | mbedtls 3.x under ESP-IDF, 2.28+ elsewhere through a compat shim, or OpenSSL 3 on a desktop (`-DMESH_CRYPTO_USE_OPENSSL=1`) |
  | MeshCore | OpenSSL 3, or mbedTLS 3.x with Monocypher for Ed25519, which mbedTLS does not have |
  | Kestrel | Monocypher by default, OpenSSL 3, or none (`NULL`: the codecs work and every crypto call reports failure) |

  Monocypher 4.0.3 is vendored unchanged under its 2-clause BSD licence
  ([THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)). Because the Kestrel
  side uses it by default, a default CMake build and the ESP-IDF component
  compile it. A desktop program can run every side on OpenSSL alone:
  see [Use from desktop CMake](#use-from-desktop-cmake).
- **License**: BSD-3-Clause for everything of meshy's. Two things in the
  tree are not meshy's: Monocypher (2-clause BSD), and the Kestrel vector
  packs in `tests/kestrel/vectors/` (Apache-2.0 or MIT).

## What's implemented

This is the Meshtastic-compatible side. The other sides list theirs under
[The other sides](#the-other-sides).

| Layer | Coverage |
|---|---|
| 16-byte LoRa frame header | parse + build, all flag combinations |
| Channel-PSK encryption | AES-128 / AES-256 CTR with 4-byte counter |
| PKI for unicast DMs | x25519 ECDH + SHA-256 + AES-256-CCM (M=8) |
| Channel hash + PSK expansion | full upstream-compatible behavior |
| Protobuf wire format | varint, zigzag, fixed32/64, length-delimited |
| Data envelope + portnum messages | Text, NodeInfo (User), Position, Telemetry, Routing |
| Routing port (ACK/NAK) | encode + decode, request_id plumbing |
| Flooding / dedup | packet history, duplicate flag, relay of traffic the node cannot decrypt, `relay_node` stamping |
| Frequency-slot math | DJB2-driven channel slot selection |
| Airtime / CSMA | Semtech AN1200.13 formula, SNR-weighted backoff, per-role relay windows |
| MeshSession | full RX→decrypt→ACK pipeline, hop-aware auto-ACK, trust-on-first-use key learning, unpredictable non-repeating packet ids |

For features deferred to follow-up passes (full ReliableRouter,
NextHopRouter, traceroute, MQTT bridge, etc.) see [ROADMAP.md](ROADMAP.md).

## Quick start

### Integrate into your project

The library is header-only. Drop `include/meshy/` somewhere on your
include path, link against mbedtls, and you're done.

```cpp
#include <meshy/meshy.h>

MeshSession session;
session.init(REGION_US, MODEM_LONG_FAST, ROLE_CLIENT, /*node_num=*/0x12345678);
session.channels.addDefaultChannel();   // adds the well-known LongFast channel

// Build a text broadcast. A frame is at most MESH_MAX_PAYLOAD (255) bytes.
uint8_t frame[MESH_MAX_PAYLOAD];
size_t  n = session.buildTextTx(/*channel_idx=*/0, MESH_ADDR_BROADCAST,
                                "hello mesh", /*want_ack=*/false,
                                /*ok_to_mqtt=*/false, frame);
if (n > 0) {
    // TX `frame[0..n)` over your LoRa driver of choice.
}   // n == 0: the message does not fit in one frame, or the channel is bad.
```

For receiving:

```cpp
MeshRxResult rx{};
if (session.processRx(raw, raw_len, rssi, snr, &rx)) {
    // 1. The auto-ACK, if this frame needed one. It is a single slot that
    //    the next processRx call empties, so send it now.
    if (const uint8_t* ack = session.pendingAckBytes()) {
        // TX `ack[0..session.pendingAckLen())` over your radio.
        session.clearPendingAck();
    }

    // 2. The message, if we could read it and have not seen it before.
    if (rx.decrypted && !rx.is_duplicate) {
        if (rx.data.portnum == PORT_TEXT_MESSAGE) {
            // rx.data.payload[..rx.data.payload_len] is the UTF-8 text
        }
    }

    // 3. The relay. This does not depend on step 2: a mesh node passes on
    //    traffic it cannot decrypt.
    if (rx.should_rebroadcast) {
        uint8_t relay[MESH_MAX_PAYLOAD];
        size_t  rn = session.buildRelay(relay, raw, raw_len);
        uint32_t delay_ms = meshRebroadcastDelayMs(session.preset, session.role, snr);
        // TX `relay[0..rn)` after delay_ms.
    }
}
```

`processRx` returns true for any frame that parses. Check `rx.decrypted`
before reading `rx.data`.

See [examples/](examples/) for runnable programs.

### Build the test runner (optional)

```sh
make test
```

Requires `g++` (C++17), `libmbedtls-dev`, and `nlohmann-json3-dev`. On
Ubuntu 24.04:

```sh
apt-get install -y g++ libmbedtls-dev nlohmann-json3-dev
make test
```

`make test` runs the Meshtastic-compatible side's vectors and the vectors
of the front door. `make check` runs everything for every side and is what
to run before a pull request; it also needs `cmake`, and OpenSSL 3 for the
configurations that use it. Each of the other sides can be run alone with
`make meshcore-check` and `make kestrel-check`.

### Use from ESP-IDF

The repo root is an ESP-IDF component. Put it under your project's
`components/` directory:

```sh
git submodule add https://github.com/jstockdale/meshy.git components/meshy
```

or pull it through the component manager in `main/idf_component.yml`:

```yaml
dependencies:
  meshy:
    git: https://github.com/jstockdale/meshy.git
    version: v1.0.1
```

Then add `meshy` to `REQUIRES` (or `PRIV_REQUIRES`) in the
`idf_component_register()` call of whichever component includes it.
It pulls in IDF's own mbedtls. The Meshtastic-compatible side is
header-only. The component also compiles six source files: three for the
MeshCore side (its implementation, and Monocypher for Ed25519) and three
for the Kestrel side (its implementation, and Monocypher for all of its
crypto). The linker leaves out of a program whatever belongs to a side it
does not use.

### Use from desktop CMake

As a subdirectory:

```cmake
add_subdirectory(meshy)
target_link_libraries(your_app PRIVATE meshy::meshy)
```

Or install it (`cmake -S . -B build && cmake --install build`) and use
`find_package(meshy REQUIRED)` with the same `meshy::meshy` target.
The target carries the include path, C++17, and the mbedtls link.

The other sides are targets of their own, each carrying its compiled part
and its crypto library:

```cmake
target_link_libraries(your_app PRIVATE meshy::meshy meshy::meshcore meshy::kestrel)
```

They exist when meshy is added as a subdirectory. An installed meshy
exports `meshy::meshy` and every header, and not yet those two targets.

| Option | Values | Default |
|---|---|---|
| `MESHY_CRYPTO_BACKEND` | `MBEDTLS`, `OPENSSL` | `MBEDTLS`. The Meshtastic-compatible side's library. |
| `MESHY_BUILD_MESHCORE` | `AUTO`, `ON`, `OFF` | `AUTO`: built when OpenSSL 3 or mbedTLS 3.x is found. |
| `MESHY_MESHCORE_CRYPTO_BACKEND` | `AUTO`, `OPENSSL`, `MBEDTLS`, `NULL` | `AUTO`: OpenSSL if found, else mbedTLS. |
| `MESHY_BUILD_KESTREL` | `AUTO`, `ON`, `OFF` | `AUTO`: always built, since its default crypto is in the tree. |
| `MESHY_KESTREL_CRYPTO_BACKEND` | `AUTO`, `MONOCYPHER`, `OPENSSL`, `NULL` | `AUTO`: Monocypher. |

For a desktop build with no crypto library but OpenSSL:

```sh
cmake -S . -B build -DMESHY_CRYPTO_BACKEND=OPENSSL \
      -DMESHY_MESHCORE_CRYPTO_BACKEND=OPENSSL -DMESHY_KESTREL_CRYPTO_BACKEND=OPENSSL
```

### Use OpenSSL instead of mbedtls

On a desktop the Meshtastic-compatible side can take its crypto from
OpenSSL 3. Define `MESH_CRYPTO_USE_OPENSSL=1` for every source file that
includes meshy and link `-lcrypto`; no mbedtls is needed:

```sh
g++ -std=c++17 -DMESH_CRYPTO_USE_OPENSSL=1 -I include app.cpp -o app -lcrypto
```

With CMake, configure meshy with `-DMESHY_CRYPTO_BACKEND=OPENSSL` and the
`meshy::meshy` target carries the definition and the link.

The bytes on the air are the same from either library: all 429 conformance
vectors pass on both, and `make cross-backend` has each library answer a
few thousand generated cases and the other agree with every one. mbedtls
stays the default, and the only choice under ESP-IDF.

## The other sides

### MeshCore

`meshy::meshcore`, in `<meshy/meshcore/meshcore.h>`. It covers the frame
envelope with its three path-hash sizes, the pairwise, anonymous and
channel encryption, ADVERTs and their signatures, text messages and their
acknowledgements, and the decisions a node makes on receiving and
forwarding a packet. It is written from a wire-format specification and
checked against that specification's author's vectors and reference
parser, never against the MeshCore source.

It has its own documentation, with its own API reference, status and
record of every ruling from the specification's author:
[docs/meshcore/](docs/meshcore/README.md). What it has done on real radios
is in [docs/VALIDATION.md](docs/VALIDATION.md).

### Kestrel

`meshy::kestrel`, in `<meshy/kestrel/kestrel.h>`. It implements Kestrel v1
from its RFCs:

| Layer | Coverage |
|---|---|
| Frame header (RFC-0002) | 26 bytes: 6 that a relay rewrites and 20 that are authenticated. Parse, build, strict validation before any crypto, and the relay's hop decrement |
| Payloads (RFC-0002) | deterministic CBOR: a validator, a reader and a writer, and the text payload |
| Identity (RFC-0003) | an Ed25519 and an X25519 key pair from separate seeds, a node id derived from the signing key, signed identity beacons that prove their own node id, and a fixed-size key store of pinned and observed peers |
| Direct messages (RFC-0003) | Noise_IK and Noise_IKpsk2 handshakes, a six-digit code for the two people to compare, a ratchet that rides out lost and reordered frames within a bounded window, and authenticated ACK receipts |
| Groups (RFC-0003) | Mode A: a sender key per member, every message signed by its sender. Mode B: one shared secret, with a replay window |
| Link probes (RFC-0004) | signed one-hop probes |
| BLE piconet (RFC-0006) | chunk framing and reassembly, and the discovery record |
| Gateway envelope (RFC-0006) | the CBOR codec, with the rules that stop a message from outside claiming to be native |

Three parts of Kestrel v1 are not here, and the specification's vector
packs for them are not in the tree: routing and the medium-access rules of
RFC-0004 (beyond the link probe), encrypted key envelopes and signed
firmware updates, and the Noise_XX link to a companion app.

What is here is codecs and session state. When to relay and to whom,
timers, and storage are the caller's, and two of those matter for
security. Ephemeral and ratchet keys are passed in by the caller, who
must draw them from `meshy::kestrel::random_bytes`: the example passes
fixed bytes, and a real program must not. And a node must store its
`epoch` and raise it after every restart before it starts `seq` again at
1, because the two together are what keeps a key from being used twice
with one nonce.

Start from [examples/kestrel/01_kestrel_session.cpp](examples/kestrel/01_kestrel_session.cpp):
two identities, a beacon, a handshake, a direct message and its receipt.
The front door's part of this side is in [docs/API.md](docs/API.md); the
vector packs and where they come from are in
[tests/kestrel/vectors/](tests/kestrel/vectors/README.md); the protocol
itself is in the RFCs at <https://github.com/kitchensinklabs/kestrel>.

## More than one protocol

A program that receives for several networks includes
`<meshy/protocols.h>` and asks `meshy::identify` which protocol each frame
is:

```cpp
#include <meshy/protocols.h>

void onFrame(const uint8_t* raw, size_t len, uint8_t sync_word, float rssi, float snr) {
    meshy::dispatch(meshy::identify(raw, len, sync_word),
        [&](meshy::MeshtasticBytes frame) {
            MeshRxResult rx{};
            if (session.processRx(frame, rssi, snr, &rx) && rx.decrypted) { /* ... */ }
        },
        [&](meshy::MeshCoreBytes frame) {
            meshy::meshcore::Frame f;
            if (meshy::meshcore::decode_frame(frame, f) == meshy::meshcore::Status::Ok) { /* ... */ }
        },
        [&](meshy::KestrelBytes frame) {
            meshy::kestrel::Frame f;
            if (meshy::kestrel::decode_frame(frame, f) == meshy::kestrel::Status::Ok) { /* ... */ }
        },
        [&](const meshy::Identified&) { /* no network's frame */ });
}
```

None of the protocols puts its name in a frame. What separates them on the
air is the LoRa sync word:

| Protocol | Sync word | Constant |
|---|---|---|
| Meshtastic | `0x2B` | `meshy::kSyncWordMeshtastic` |
| MeshCore | `0x12` | `meshy::kSyncWordMeshCore` |
| Kestrel | `0x56` | `meshy::kSyncWordKestrel` |

A radio delivers only frames sent with the sync word it is set to, so the
caller knows it, and `identify(raw, len, sync_word)` answers from it. For
bytes with no such history (a log, a capture file) `identify(raw, len)`
reports which protocols' framing the bytes satisfy and names one only when
exactly one does. It often cannot tell, and says so with `ambiguous()`: a
Meshtastic-compatible frame is a 16-byte header and a payload with no fixed
values, so any 16 to 255 bytes satisfy it, including every MeshCore and
Kestrel frame of that length.

The frame comes back tagged with its protocol. `MeshSession::processRx`
and `meshParsePacket` take `meshy::MeshtasticBytes`,
`meshy::meshcore::decode_frame` takes `meshy::MeshCoreBytes`, and
`meshy::kestrel::decode_frame` takes `meshy::KestrelBytes`. No tag converts
to another. Handing a frame to the wrong decoder is a compile error, not a
frame that happens to parse.

`dispatch` also has the three-handler form it began with, for a program
that handles the first two: there a Kestrel frame goes to the last handler
with the rest.

The Meshtastic-compatible API keeps its global names. For code that handles
several protocols and wants each call to say which one it is for,
`<meshy/meshtastic/meshtastic.h>` gives the same types a second spelling:
`meshy::meshtastic::Session` is `MeshSession`.

Linking: identifying frames and decoding any side's envelope is
header-only. Anything that uses a key on the MeshCore or the Kestrel side
needs that side's compiled part: link `meshy::meshcore` or `meshy::kestrel`
from CMake. Runnable versions of the code above are
[examples/05_two_protocols.cpp](examples/05_two_protocols.cpp) and
[examples/06_three_protocols.cpp](examples/06_three_protocols.cpp).

## Wire compatibility

The library produces byte-identical output to the upstream Meshtastic
protocol on all tested code paths. Conformance is locked by 429 test
vectors covering every normative behavior. See
[STATUS.md](STATUS.md#fix-n-items-all-five-locked-tamper-verified) for
the corrected behaviors that this library implements (and that earlier
implementations got wrong).

That paragraph is the Meshtastic-compatible side, the only one that has
exchanged traffic with other implementations in both directions. For the
others:

- **MeshCore**: every vector from the specification's author passes on
  both crypto backends, frames received from a live network decode as
  the author's reference parser decodes them, the signatures on its
  ADVERTs verify, and group messages on its public channel decrypt.
  Nothing has yet been exchanged with a real device. The evidence and its
  limits are in
  [docs/meshcore/STATUS.md](docs/meshcore/STATUS.md) and
  [docs/VALIDATION.md](docs/VALIDATION.md).
- **Kestrel**: six of the specification's nine vector packs pass byte for
  byte on every backend, and the copies in the tree are identical to the
  specification repository's. The other three cover parts this side does
  not implement. On an ESP32-S3 it passes 18 known-answer checks drawn
  from those packs, and it has received the identity beacons of three
  nodes on the air and verified every one. It has sent nothing, and
  nothing but beacons has been received; what is and is not shown by
  that is in [docs/VALIDATION.md](docs/VALIDATION.md).

## Upgrading

[docs/MIGRATION.md](docs/MIGRATION.md) is the full guide, with before and
after code for each change and a step-by-step checklist written for coding
agents. Where to start depends on what your project uses now.

### From the pre-release name and repository

Before 1.0.0 this library was developed under a working name that
referenced the Meshtastic trademark. It was renamed to `meshy` and its
repository is <https://github.com/jstockdale/meshy>. Only the library's own
name moved: the repository, the include path (`<meshy/meshy.h>`), the CMake
package and target (`meshy::meshy`) and the `MESHY_` build options. Public
API symbols (`MeshSession`, `meshBuildPacket`, etc.) are unchanged.

First replace your copy of the library (a submodule, copied headers or a
dependency URL) with one from the new repository. Then run the rename
codemod on your own source tree:

<!-- MESHY-MIGRATE-IGNORE -->
```sh
scripts/migrate_from_meshtastic_lite.sh --dry-run path/to/your/code
scripts/migrate_from_meshtastic_lite.sh path/to/your/code
```

The dry run lists what it would change and what it would leave for you to
review. Part 1 of the guide has the steps in full, and
[scripts/README.md](scripts/README.md) says what the script rewrites and
how to exclude files.

### From 1.0.0 to 1.0.1

1.0.1 changed no wire format and no public API, so application code needs
no edits. It is the first release that builds against mbedtls 3.x, which
ESP-IDF 5.4 ships. The CMake options became `MESHY_BUILD_TESTS` and
`MESHY_BUILD_EXAMPLES`, and `find_package(meshy)` works from an installed
prefix. Part 2 of the guide lists what to check in your build.

### From 1.0.1 to the current `main`

`main` has fixes made after 1.0.1, from a protocol and wire-compatibility
audit and from testing on a device and on the air. They are listed under
"Unreleased" in [CHANGELOG.md](CHANGELOG.md) and are not in a tagged
release yet, so this part applies if you build from `main` and not if you
use the `v1.0.1` tag. Nothing was removed and code written for 1.0.x still
compiles, but one function is deprecated and several behaviors changed.
Part 3 of the guide covers each one. The short version:

| If your code... | Do this |
|---|---|
| calls `meshBuildRelay(out, raw, len)` | **Deprecated.** Use `session.buildRelay(out, raw, len)`, or add your node number as a fourth argument. The old form does not set the `relay_node` byte. |
| treats a true return from `processRx` as "decrypted" | Check `rx.decrypted` before reading `rx.data`. `processRx` now returns true for any frame that parses, so that frames the node cannot read can still be relayed. |
| relays only inside `if (rx.decrypted)` | Move the relay out. `rx.should_rebroadcast` is valid whether or not the frame decrypted. |
| delivers every decoded message to the user | Skip it when `rx.is_duplicate` is set. That also covers your own messages relayed back to you (`rx.is_own_echo`). |
| calls `node_keys.setKey()` to change a peer's key | Use `replaceKey()`. `setKey()` now keeps the first key it was given and returns false for a different one. Watch `rx.key_mismatch`. |
| ignores the return value of a TX builder | Handle 0. Oversized messages are refused instead of overflowing the frame. |
| fills a `MeshCryptoKey` by hand | `length` must be 0, 16 or 32; anything else now fails. |
| seeds `rand()` so packet ids differ per boot | No longer needed. Ids and backoff delays now come from the library's RNG. Tests that expect fixed ids call `id_gen.reseed()`. |
| stores more than 64 peer keys | `setKey` can now return false: keys you store are never evicted. Use `removeKey` to make room. |
| relies on a peer's key staying known | Store it with `pinKey` or `setKey`. A key that was only learned from the air can be evicted. |
| sets `id_gen.counter` and `id_gen.random_base` to choose packet ids | Call `id_gen.reseed(base)`. Ids are no longer consecutive unless you do. |
| passes a `rand_fn` to `buildDmTx` or `buildTextDm` | Drop the argument; the library draws the PKI nonce itself and reports a failed draw. |
| builds with `MESH_CRYPTO_USE_MBEDTLS=0` | Define `MESH_RANDOM_U32_OVERRIDE`. Without a random source the build stops. |
| calls meshy from more than one thread | Define `MESHY_RNG_LOCK()` and `MESHY_RNG_UNLOCK()`. The DRBG is shared by all sessions. |

To silence the deprecation warning while you migrate, define
`MESHY_NO_DEPRECATION_WARNINGS` before including meshy.

If you are a coding agent integrating or upgrading meshy in another
project: read [docs/MIGRATION.md](docs/MIGRATION.md) and follow its
"Checklist for coding agents" section, which starts by working out which
of the three cases above applies, then build with warnings enabled.
[docs/API.md](docs/API.md) lists every public symbol and marks the
deprecated ones. Do not edit files under `include/meshy/` in the
integrating project.

## Cleanroom

The Meshtastic-compatible side and the MeshCore side are cleanroom
implementations. Each was written from a wire-format specification
document; no source of either project, or of any other implementation of
its protocol, was consulted. The Kestrel side is a different case: its
protocol is specified in public RFCs under a permissive licence, and it is
written to those. See [CONTRIBUTING.md](CONTRIBUTING.md) before submitting
changes: what may be read differs from side to side.

## Layout

```
include/meshy/           public headers: the Meshtastic-compatible side and the front door
include/meshy/meshcore/  the MeshCore side
include/meshy/kestrel/   the Kestrel side
src/                     the compiled parts of the MeshCore and Kestrel sides; src/monocypher is third-party
tests/                   conformance test runner + JSON vectors; tests/device runs on hardware
tests/meshcore/          the MeshCore side's tests and vector packs
tests/kestrel/           the Kestrel side's tests and vector packs
examples/                minimal usage examples; meshcore/ and kestrel/ for those sides alone
tools/meshcore/          a frame inspector and a receive-only SDR test instrument
scripts/                 rename codemod for pre-1.0 users
docs/                    API reference, upgrade guide, validation report; docs/meshcore for that side
```

## Documentation

- [STATUS.md](STATUS.md) – what's implemented, key decisions
- [ROADMAP.md](ROADMAP.md) – what's deferred
- [CHANGELOG.md](CHANGELOG.md) – version history
- [docs/API.md](docs/API.md) – public API reference
- [docs/MIGRATION.md](docs/MIGRATION.md) – upgrading from the pre-release name, 1.0.0 or 1.0.1, for people and coding agents
- [docs/VALIDATION.md](docs/VALIDATION.md) – on-device and on-air test results
- [CONTRIBUTING.md](CONTRIBUTING.md) – cleanroom contribution rules
- [docs/meshcore/](docs/meshcore/README.md) – the MeshCore side: API, status, roadmap, and every ruling from the specification's author
- [tests/kestrel/vectors/](tests/kestrel/vectors/README.md) – the Kestrel side's vector packs and where they come from
- [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) – the licence of what is in the tree and not meshy's
