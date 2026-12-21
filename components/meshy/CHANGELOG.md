# Changelog

All notable changes to meshy are documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

<!-- MESHY-MIGRATE-IGNORE -->
## Unreleased

Fixes from a protocol and wire-compatibility audit of 1.0.1 (findings
AUD-01 to AUD-11), one bug found while validating it (VAL-1), the defects
found by running the result on a device and on the air (VAL-2 to VAL-8),
and the findings of a security review of all of that (SEC-01 to SEC-17).
These are on `main` and have no version number yet; `VERSION` still reads
1.0.1. They change bytes on the air and the public API, so the release
that carries them needs at least a minor version bump. Code written for
1.0.x still compiles; see part 3 of
[docs/MIGRATION.md](docs/MIGRATION.md) for what to change.

Also on `main`: a second and third protocol. meshy now carries a MeshCore
side (`meshy::meshcore`) and a Kestrel v1 side (`meshy::kestrel`) beside
the Meshtastic-compatible one, and a front door that says which of the
three a received frame belongs to. Nothing on the Meshtastic-compatible
side moved or was renamed, and it sends and accepts the same bytes as
before this addition. The MeshCore side is a pre-release with its own
changelog, [docs/meshcore/CHANGELOG.md](docs/meshcore/CHANGELOG.md).
429/429 vectors.

### Added: Kestrel v1 (`meshy::kestrel`)

- **The Kestrel v1 side**, `meshy::kestrel`, in `include/meshy/kestrel/`
  with `src/kestrel_impl.cpp` (defaulting to the vendored Monocypher 4.0.3
  backend; OpenSSL 3 and fail-closed NULL backends are also selectable via
  `MESHY_KESTREL_CRYPTO_BACKEND`). Implements the Kestrel v1 specification
  (<https://github.com/kitchensinklabs/kestrel>, RFC-0001..RFC-0006):
  26-byte LoRa wire headers (sync word `0x56` / SX126x `0x5464`),
  Deterministic CBOR validation, BLAKE2s NodeIds, Ed25519 identity beacons
  (rejecting small-order public keys), `Noise_IK` / `Noise_IKpsk2` DM
  sessions with atomic send, crossing DH ratchet reconciliation,
  loss-resilient DH pubkey repetition, and monotonic `ACK_RECEIPT` nonces,
  Mode A (Ed25519 + Sender Keys) and Mode B (monotonic + replay-windowed)
  groups, and RFC-0006 BLE piconet chunking + `GatewayEnvelope` CBOR.
- **Front door updated to three protocols**: `meshy::Protocol::Kestrel`,
  `meshy::kSyncWordKestrel` (`0x56`), `meshy::KestrelBytes`,
  `Identified::fits_kestrel()`, `Identified::kestrel()`, four-handler
  `meshy::dispatch(...)` (existing three-handler `dispatch` stays intact),
  `examples/06_three_protocols.cpp`, 4 Kestrel identification vectors in
  `tests/test_vectors/protocol_identification.json`, checked-in official
  Kestrel conformance packs in `tests/kestrel/vectors/`, 8 Kestrel
  security mutations (`mutation_check.py --backend kestrel`), and mode 11
  Kestrel decoder fuzzing in `tests/fuzz_rx.cpp`.
- **Monocypher linkage note**: because `MESHY_BUILD_KESTREL` defaults to
  `AUTO`, which builds it, and its backend to Monocypher, default builds now
  compile Monocypher 4.0.3 (`src/monocypher/`) even when the MeshCore side
  uses OpenSSL. Pass `-DMESHY_KESTREL_CRYPTO_BACKEND=OPENSSL` (or
  `-DMESHY_BUILD_KESTREL=OFF`) to build without Monocypher.
- **The vector packs are third-party files, recorded as such.** The six in
  `tests/kestrel/vectors/` are six of the specification's nine: the other
  three cover routing and medium access, key envelopes and firmware
  updates, and the companion link, which this side does not implement.
  The directory's README gives the commit they were compared with and the
  SHA-256 of each, `tests/check_third_party.sh` holds them to it, and
  [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) states their licence
  (Apache-2.0 or MIT).
- **`make kestrel-check`** (part of `make check`) runs every backend and
  sanitizer configuration and then the eight Kestrel mutations, each of
  which takes one security check out and must fail the test. CI job
  `kestrel` does the same. The mutations existed before this and were not
  run by `make` or by CI.
- **On a device.** `tests/device/t3_s3_radio` compiles the Kestrel side
  with Monocypher, runs 18 known-answer checks at start-up whose expected
  values the build takes from the specification's packs (identities, a
  beacon and its three forgeries, the Noise_IK handshake, three direct
  messages across a ratchet step, the receipt, both group modes), and can
  listen on the Kestrel default radio setting. 18 of 18 pass on an
  ESP32-S3; see [docs/VALIDATION.md](docs/VALIDATION.md). No Kestrel
  frame has been sent or received on the air.

### Added: MeshCore, and telling the protocols apart

- **The MeshCore side**, `meshy::meshcore`, in `include/meshy/meshcore/`
  with one compiled file, `src/meshcore_impl.cpp`. It came in with its
  history (the commits of its development outside this repository are in
  the log) at its 0.9.0, and is 0.9.1 here. Frame envelope, encrypted
  payloads, ACK CRCs, dedup and forwarding rules, written from the
  protocol's specification and its author's vectors under the same
  cleanroom rule as the rest of meshy. It has not exchanged a packet with
  a real device yet. Its tests are in `tests/meshcore/`, its tools (a
  frame inspector and a receive-only SDR instrument) in `tools/meshcore/`,
  its documents in `docs/meshcore/`.
- **Ed25519 for the MeshCore side on mbedTLS**, which has none, from
  Monocypher 4.0.3, vendored unchanged in `src/monocypher/` under its
  2-clause BSD licence; the first third-party code in the tree
  ([THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)). An ESP-IDF build can
  now create MeshCore identities and sign and verify ADVERTs. It is not
  compiled into builds that use OpenSSL, and nothing on the
  Meshtastic-compatible side uses it. `tests/check_third_party.sh` holds
  the vendored files to their released hashes.
- **`<meshy/protocol.h>`**: `meshy::Protocol`; the LoRa sync words
  `meshy::kSyncWordMeshtastic` (0x2B) and `meshy::kSyncWordMeshCore`
  (0x12); `protocol_for_sync_word`, `sync_word_for`; and
  `meshy::TaggedBytes<P>`, a view of a frame's bytes that carries its
  protocol in its type, as `meshy::MeshtasticBytes` and
  `meshy::MeshCoreBytes`.
- **`<meshy/identify.h>`**: `meshy::identify(raw, len, sync_word)` answers
  from the sync word the radio was set to. `meshy::identify(raw, len)`
  answers from the bytes: it reports which protocols' framing they
  satisfy and names a protocol only when exactly one does; otherwise
  `ambiguous()` says so. `meshy::dispatch` runs one of three handlers with
  the frame tagged for its protocol.
- **Tagged entry points.** `meshParsePacket`, `MeshSession::processRx` and
  `MeshSession::buildRelay` have overloads taking `meshy::MeshtasticBytes`;
  `meshy::meshcore::decode_frame` has one taking `meshy::MeshCoreBytes`.
  Neither tag converts to the other, so a frame handed to the wrong
  decoder does not compile.
- **`<meshy/meshtastic/meshtastic.h>`**: the Meshtastic-compatible API
  under `meshy::meshtastic`, as aliases of the global names
  (`meshy::meshtastic::Session` is `MeshSession`), with `parse` and
  `process_rx` taking the tag. **`<meshy/protocols.h>`** includes
  everything.
- `<meshy/meshcore/detail/radio.h>`: the LoRa settings every MeshCore node
  shares, and the specification's defaults for the rest.
- 59 conformance vectors in `tests/test_vectors/protocol_identification.json`,
  425 in total, generated with a Python model of both framings that shares
  no code with the headers; 15 mutation entries; an `identify` mode in the
  fuzzer with ten seeds; eleven compile tests, nine of which must fail.
- `examples/05_two_protocols.cpp`.
- `tests/device/t_display_p4_meshcore`: a MeshCore frame sniffer for the
  T-Display-P4. Receive only; it has no transmit code.
- `tests/device/t3_s3_radio`: one firmware for the LilyGO T3-S3 that
  receives on a MeshCore, a Meshtastic or a Kestrel setting and dispatches
  through `meshy::identify`, with an off-network test transmitter behind
  one build flag and, behind another, the means to send one real, signed
  ADVERT on a network (`tests/device/tools/net_advert.py` checks it on the
  desktop first). Its receive loop restarts an SX1262 that has gone deaf,
  which this radio does whenever a node a few metres away transmits on
  another frequency. First run of any side on an ESP32-S3; results in
  [docs/VALIDATION.md](docs/VALIDATION.md).
- **Group messages on the public channel, checked on the device.** Both
  firmwares try the public channel's key on every GRP_TXT frame they hear
  and print a `# GRP_DEC` line with the status, the length and the
  timestamp, never the text; `mc-inspect` has a `channel_public` command
  that registers the same key. The key is the "public" fixture channel of
  the specification author's synthetic pack: the firmwares take it from
  the pack at build time, and a test holds `mc-inspect`'s copy to it. Read
  with it, four group messages captured from a live network decrypt and
  parse as the specification lays them out, the first encrypted traffic
  from real devices this side has read
  (`docs/meshcore/CORRECTIONS.md` has that, and seven frames from the same
  capture whose length the specification does not allow).
- The T3-S3 firmware returns to receive after a transmission through a
  path of its own that keeps the watchdog's learned noise floor, raises
  the radio's current limit before it transmits, runs the radio from its
  DC-DC regulator, and restarts reception when the floor sits high and
  steady. The sniffer has the same watchdog and regulator setting. Key
  `g` on the T3-S3 switches the regulator while it runs, for comparing
  the two, and key `x` logs every restart of the receiver with its time.
  None of this has been run on the T-Display-P4.
- **What makes an SX1262 go deaf, measured.** With that log and an SDR
  timing the neighbours, the receiver's deaf events turn out to follow
  transmissions from other nodes a few metres away on other frequencies:
  24 of 25 from Kestrel nodes 3.65 MHz off, 24 of 24 from a Meshtastic
  relay 2.6 MHz off arriving at -33 dBm, and the receiver stays deaf
  after they end. Earlier notes called it a busy band.
  [docs/VALIDATION.md](docs/VALIDATION.md) has the runs.
- `make meshcore-check` (part of `make check`) and `make meshcore-mutation`;
  CI jobs `meshcore` and `meshcore-mutation`.

### Added: OpenSSL as a crypto library for the Meshtastic-compatible side

- **`MESH_CRYPTO_USE_OPENSSL=1`** builds the Meshtastic-compatible side on
  OpenSSL 3's libcrypto instead of mbedtls, with no mbedtls on the link
  line. CMake: `-DMESHY_CRYPTO_BACKEND=OPENSSL`. With the MeshCore side
  already able to use OpenSSL or mbedTLS, a desktop program can run both
  sides on one library of its choice. mbedtls remains the default and the
  only choice under ESP-IDF, and nothing changes for a build that does not
  define the macro: the three headers that gained OpenSSL branches
  preprocess to exactly the text they did before.
- The same bytes on the air. All 425 vectors pass on the OpenSSL build
  (`make test-openssl`). `make cross-backend` builds one test program
  against each library; each answers 2,859 generated cases (X25519 with
  public keys at and above the field prime, with the top bit set and of
  small order; CCM and CTR at every length; wrong tags) and the other must
  give the same answer to each, refusals included, and open what the first
  encrypted. `make mutation-openssl` puts 13 bugs into the OpenSSL
  branches; a vector catches each. `make check` runs all three where
  OpenSSL's headers are installed.

### Changed by the addition

- **The ESP-IDF component compiles three source files**
  (`src/meshcore_impl.cpp` with the mbedTLS backend, and two that compile
  Monocypher). The
  Meshtastic-compatible side is still header-only, and the linker drops
  their contents from a program that does not use the MeshCore side.
  A component directory made by copying only `include/`, `CMakeLists.txt`
  and `idf_component.yml` is still registered header-only, as before;
  copy `src/` as well to have the MeshCore side.
- CMake: `cmake_minimum_required` is 3.16 (was 3.13). New options
  `MESHY_BUILD_MESHCORE` (`AUTO`, `ON`, `OFF`) and
  `MESHY_MESHCORE_CRYPTO_BACKEND` (`AUTO`, `OPENSSL`, `MBEDTLS`, `NULL`);
  new targets `meshy::meshcore` and `meshy::meshcore_headers`. With `AUTO`
  the MeshCore side is built when OpenSSL 3 or mbedTLS 3.x is found, and a
  build that finds neither is the build it was before. That side's tests
  need Python 3; with `AUTO` a machine without it gets a warning and
  everything else, and with `ON` an error
  (`tests/test_cmake_deps.sh`, `make cmake-deps`).
- The cleanroom rule and its hook now cover MeshCore: see
  [CONTRIBUTING.md](CONTRIBUTING.md).

### Security

- **A failed SHA-256 produced an all-zero PKI key and reported success**
  (SEC-04). `meshDeriveSharedKey` dropped the status of the mbedtls call
  and copied out its own uninitialized buffer, which in practice held the
  zeros the function had wiped it with on the previous call. A hardware
  SHA engine can fail (when it cannot get a DMA buffer, for one), and every
  PKI message built or opened while it did used a key anyone can write
  down. The result is now checked, the key buffer is zeroed, and the
  encrypt and decrypt calls fail.
- **The key store could be locked from outside** (SEC-02). The VAL-5 fix
  below made a learned key permanent once a PKI packet had authenticated
  under it. But that only shows the sender holds the private half of the
  key the store has, and the sender may have announced that key itself: 64
  invented node numbers, a NODEINFO and one valid PKI message from each,
  filled the store with permanent entries, after which no peer could be
  learned and the application could pin nothing. Such keys now rank above
  keys that were only heard, and are evicted last, least recently proven
  first, but only keys the application stores are permanent.
- **A bare 16-byte header could suppress a message** (SEC-03). The packet
  history was written before decryption, by any frame, and packet ids
  counted up. Someone with no key could overhear one frame, send a header
  carrying the sender and the next id, and have the real message flagged a
  duplicate and not delivered. A hundred junk frames emptied the same
  history, so replayed messages read as new and a node's own packets,
  relayed back, looked like new messages from itself. A session now keeps
  three histories (frames heard, frames read, ids issued) and
  `is_duplicate` for a readable packet is decided from the second. Packet
  ids are a keyed permutation of a counter and can no longer be predicted,
  which also stops relays elsewhere being primed against a packet in
  advance.
- **A secondary channel waiting for its primary's key sent in plaintext**
  (SEC-06). A secondary registered with an empty PSK inherits the primary
  channel's key. With no primary registered yet it had no key, and
  `buildTx` took that to mean "unencrypted". It is now marked
  `key_pending`: the builders return 0 for it and received frames are not
  matched against it.
- **Routing error 256 decoded as an ACK** (SEC-12). Enum values were cut
  to the width of the field, so `error_reason` 256 became
  `MESH_ROUTING_NONE` and port number 0x10001 became the text port. Both
  are now rejected. The protobuf readers also reject field number 0, a tag
  wider than 32 bits (field 2^32 + 1 read as field 1) and a varint whose
  tenth byte carries more than bit 63.
- **Without a working RNG, packet ids fell back to `std::rand()`**
  (SEC-05), which is the VAL-3 defect again by another route. Ids are now
  seeded from the DRBG or the application's override, or not at all: the
  TX builders return 0 and `txReady()` is false. A build with no mbedtls
  crypto and no override does not compile.
- A public key of small order is refused by the key store and by
  `meshX25519DH`, and an all-zero shared secret is treated as a failure,
  as RFC 7748 section 6.1 asks (SEC-01). mbedtls 3.x already refused these
  points, so no message could be forged with one on a current build; the
  library no longer depends on that.
- `processRx` no longer ACKs a packet with id 0 (the ACK named no packet
  and was sent again for every copy), a packet from its own address, or a
  packet that is itself an ACK or NAK (SEC-08, SEC-15).
- An SNR or channel utilisation of NaN, and a region whose band is empty
  or backwards, reached a float to integer conversion that is undefined
  behavior (SEC-14). They are clamped or refused first.
- More key material and plaintext is wiped: the output of a channel
  decrypt probe that matched nothing, the plaintext buffers of the TX
  builders and of `processRx`, a private key left by a failed key
  generation, and `MeshPkiIdentity` and `MeshChannelTable` on `init`
  (SEC-10).

- **Packet ids and backoff delays repeated on every boot** (VAL-3). Both
  came from `std::rand()`, which nothing seeds. The AES-CTR nonce is the
  packet id and the sender, so a rebooted node reused keystream under the
  same channel key, and its first packets carried ids its neighbours had
  already seen. Confirmed on an ESP32-P4: three resets, identical ids and a
  byte-identical first frame. Ids now start from a value drawn from the
  library DRBG, and backoff slots are drawn from it too. After the fix,
  five boots of the same firmware gave five different starting ids. (SEC-03
  and SEC-05 above go further: ids are no longer consecutive, and there is
  no fallback to `std::rand()`.)
- **A flood of forged NODEINFO broadcasts could evict a pinned key**
  (VAL-5). The key store evicted its oldest entry for any new key, so 64
  announcements from invented node numbers pushed out a real one, after
  which a forged announcement for that node was a first use. Keys the
  application stored, and learned keys that have since authenticated a PKI
  packet, are now marked verified and outlast keys that were only heard. A
  store full of keys the application stored refuses new ones
  (`MESH_KEY_PIN_FULL`). (As first written this made both kinds permanent;
  see SEC-02 above.)
- **A channel PSK that could not be stored became no PSK** (VAL-6).
  `addChannel` with a PSK longer than 34 bytes, or a null pointer with a
  non-zero length, registered the channel unencrypted. It now returns -1.
- **A single crafted frame could hang any node that received it** (VAL-1).
  Protobuf length checks were written as `pos + length > len`. A length
  varint can be as large as 2^64 - 1, the sum wraps, the check passes and
  the cursor moves backwards, so a 13-byte `Data` message put
  `meshDecodeData` into an endless loop. `processRx` runs that decoder on
  anything arriving on a channel it holds a key for, the public default
  channel included. The same wrap let `readBytes` copy up to 240 bytes
  from past the end of the buffer. All length checks now compare against
  the bytes remaining.
- **A NODEINFO broadcast could replace another node's public key**
  (AUD-03). NODEINFO is not authenticated, and `MeshNodeKeyStore::setKey`
  overwrote whatever was stored, so anyone on a shared channel could
  redirect a node's direct messages to a key of their choosing. The store
  now trusts a key on first use and refuses a different one;
  `MeshRxResult::key_mismatch` reports the attempt.
- `buildDmTx` could write up to 268 bytes and `buildTx` 256 into the
  caller's frame buffer, past the 255-byte frame limit (AUD-07). Oversized
  messages are now refused.
- `meshComputeChannelHash` read past the 32-byte key buffer when given a
  `MeshCryptoKey` whose `length` was larger than 32 (AUD-10).
- Stack copies of the shared secret, the derived key, the clamped private
  scalar and AES-CTR keystream are wiped before the functions that hold
  them return (AUD-11).

### Fixed

- **`Position.precision_bits` was read from the wrong field** (VAL-2).
  `meshDecodePosition` read protobuf field 12. On a live mesh every
  position packet carries its precision in field 23 and none uses field 12
  (171 of 171 packets across the validation captures), so meshy reported 0
  for all of them. It now reads field 23, and field 12 is skipped like any
  other unknown field. The three original position vectors were re-encoded
  with the precision in field 23; nothing else about them changed.
- **A node did not recognize its own packets when they were relayed back**
  (VAL-4). The first copy heard of one's own broadcast arrived as a new
  message from oneself. The TX builders and the auto-ACK now record the
  packets they build, and `processRx` sets `is_own_echo` and
  `is_duplicate` for them.
- `meshParsePacket` truncated a frame longer than 255 bytes and carried on
  (VAL-7). It now returns false, and so does `processRx`.
- If seeding the DRBG failed, every later call re-initialized its contexts
  on top of the old ones without freeing them (VAL-8). A failed seed now
  leaves nothing allocated and is retried on the next call.
- A NODEINFO carrying this node's own address pinned a key under its own
  node number. It is ignored.
- **Auto-ACKs never reached a sender more than one hop away** (AUD-01).
  Every ACK went out with `hop_limit = 0`, so relays dropped it. The ACK's
  `hop_limit` and `hop_start` are now both set to the number of hops the
  packet took to arrive. A packet heard directly is still ACKed with 0;
  when the sender did not report its starting hop count the ACK uses
  `MESH_HOP_RELIABLE`.
- **Frames the node could not decrypt were never relayed** (AUD-02), which
  covers every other channel and every PKI direct message between other
  nodes. `should_rebroadcast` is now decided from the header, the role and
  the packet history, before decryption is attempted.
- Relayed frames kept the previous hop's `relay_node` byte (AUD-04). The
  relaying node's low byte is now written to header byte 15.
- `ROLE_ROUTER_LATE` relayed in the same window as `ROLE_CLIENT` (AUD-06).
  It now starts one slot after the widest `ROLE_CLIENT` window closes, at
  any SNR on either side.
- `meshDecodeData` and `meshDecodeUser` silently truncated an oversized
  `payload` or `public_key` (AUD-08). A 64-byte `public_key` became 32
  bytes that passed for a valid key. Both are now rejected.
- A secondary channel with the explicit no-encryption PSK `{0x00}` was
  given the primary channel's key (AUD-09). Only an empty PSK inherits.
  Inheritance also no longer depends on the order channels are added.
- `meshCryptCtr` ran AES-128 for any unrecognized positive key length and
  treated a negative length as "no encryption" (AUD-10). A length other
  than 0, 16 or 32 now returns false and leaves the data untouched, and
  the TX builders refuse to send rather than fall back to plaintext.
- The auto-ACK's PKI nonce used 0 as an in-band error value from the RNG
  adapter and nothing checked it (AUD-11). The adapter now reports failure
  separately and the ACK is not sent if the draw fails. A `rand_fn` that
  returns 0 is a normal draw.
- `meshBuildPacket` returned a length covering unwritten bytes when given
  a null payload with a non-zero length. It now returns 0.

### Changed

- **Packet ids differ from one boot to the next and are not consecutive.**
  Code that relied on a fixed id sequence (tests, mostly) should call
  `id_gen.reseed(base)`. Assigning `id_gen.counter` and
  `id_gen.random_base` no longer selects ids after `init()`.
- **`MeshNodeKeyStore` no longer evicts keys the application stored.**
  `setKey`, `pinKey` and `replaceKey` can now fail when the node is new and
  every slot holds such a key; remove one with `removeKey` first. A key the
  application did not store can be evicted, even a proven one.
- TX builders return 0 when there is no source for packet ids
  (`txReady()` is false) and for a channel whose inherited key is pending.
- `is_duplicate` on a packet the session can read no longer counts an
  earlier frame it could not read.
- `meshSHA256`, `meshSHA256InPlace`, `MeshPkiIdentity::load` and
  `MeshPacketIdGen::init` return bool instead of void.
- The key store refuses the broadcast address as a node number and public
  keys of small order (`MESH_KEY_PIN_INVALID`).
- The program has one DRBG instead of one per source file that included
  meshy (about 1.3 kB each), and `MESHY_RNG_LOCK()` / `MESHY_RNG_UNLOCK()`
  can be defined to guard it (SEC-09).
- A `tx_hop_limit` above 7 is sent as 7; it was cut to three bits, which
  made 8 into 0 (SEC-16). `meshPacketAirtimeMs` counts a length above 255
  as 255. `meshBuildRelay` accepts the same buffer for input and output.
  `MeshUser::role` and `hw_model` saturate instead of wrapping.
- Public functions that take buffers report failure for a null pointer
  where they used to dereference it: the message decoders, `PbCursor`,
  `tryDecrypt`, the x25519, CCM and PKI functions (SEC-13).
- `MeshSession` is about 2 kB larger (7.4 kB on a 64-bit build) for the two
  additional histories.
- `meshParsePacket` and `processRx` return false for a frame longer than
  255 bytes. `addChannel` returns -1 for a PSK it cannot store.
- **`MeshSession::processRx` returns true for any frame that parses**, not
  only for frames it decrypted, so that undecryptable frames can be
  relayed. Check `result.decrypted` before reading `result.data`.
- **`MeshNodeKeyStore::setKey` no longer overwrites a different key.** It
  returns false and leaves the store alone. Use `replaceKey` to overwrite.
- TX builders, `meshBuildPacket` and `meshPkiEncrypt` return 0 for input
  that does not fit in one frame (239 bytes of payload; 227 bytes of PKI
  plaintext). `meshPkiDecrypt` returns 0 for input longer than one frame's
  payload. `meshBuildRelay` returns 0 for a frame longer than 255 bytes.
- A duplicate `want_ack` packet addressed to this node is still ACKed
  (unchanged, now documented and locked by a vector). The audit proposed
  suppressing it; that was declined because a sender that missed the first
  ACK retransmits under the same packet id and would never get an answer.
- The conformance runner fails on a vector file it has no handler for, on
  a run that executed no vectors, and on a region, preset or role string
  it does not recognize. All three used to pass quietly. It also checks
  fields in `pki_end_to_end.json`, `ack_round_trip.json` and
  `packet_history.json` that restated values without being compared.

### Added

- `MeshSession::buildDmTx`, `buildTextDm` and `meshPkiEncrypt` without the
  `rand_fn` argument: the PKI nonce is drawn from the library DRBG, and a
  failed draw is reported, which a callback cannot do (SEC-11).
- `MeshRxResult::pki_downgraded`: a message for this node that arrived
  under a channel key from a sender whose key is verified (SEC-07).
- `MeshSession::txReady`, `rx_history` and `outbound_history`;
  `struct MeshOutboundHistory`; `MeshPacketIdGen::restore`, `position`,
  `ready`, `permuted` and `perm_key`; `MeshNodeKeyStore::isPinned`;
  `MeshNodeKey::pinned` and `last_used`; `MeshChannel::key_pending`,
  `MeshChannelTable::usable` and `wipe`; `MeshPkiIdentity::wipe`; the
  `MESHY_RNG_LOCK`, `MESHY_RNG_UNLOCK` and `MESHY_ALLOW_WEAK_RANDOM`
  configuration macros.
- 92 conformance vectors in `tests/test_vectors/security_findings.json`,
  366 in total. The key store vectors carry the results of an independent
  model of the eviction policy, and the packet id vectors those of an
  independent AES.
- 51 entries in `tests/mutation_check.py` (88 in all), six checks in
  `tests/test_headers.sh` (one DRBG, balanced lock hooks, a failing
  SHA-256, three build configurations without mbedtls crypto), and two
  fuzz modes in `tests/fuzz_rx.cpp`: a script of frames fed to one
  long-lived session, and the numeric functions with arbitrary floats. The
  fuzz and sanitizer builds add `-fsanitize=float-cast-overflow`.
- `MeshSession::buildRelay`, and a four-argument
  `meshBuildRelay(out, raw, len, our_node_num)`.
- `MeshRxResult::is_duplicate`, `key_mismatch` and `is_own_echo`.
- `MeshNodeKeyStore::pinKey`, `learnKey`, `replaceKey`, `removeKey`,
  `hasKey`, `markVerified`, `isVerified`, and `enum MeshKeyPinResult`.
- `MeshPacketIdGen::reseed`, `MeshSession::noteOutboundPacket`,
  `MeshPacketHistory::noteOutbound` and `isOutbound`, and the
  `MESH_RANDOM_U32_OVERRIDE` hook for supplying the random source.
- `meshAckHopBudget`, `meshRebroadcastWindowMs`, `meshRebroadcastCw`,
  `struct MeshDelayWindow`, `meshKeyLengthValid`,
  `PbCursor::readBytesStrict`, `MeshChannelTable::resolveInheritedKeys`,
  `MeshChannel::inherits_primary`, `MESH_MAX_FRAME_PAYLOAD`,
  `MESH_PKI_MAX_PLAINTEXT`, `MESHY_DEPRECATED`.
- `docs/MIGRATION.md`: how to upgrade from the pre-release name and
  repository, from 1.0.0 and from 1.0.1, with a checklist for coding
  agents; and an "Upgrading" section in the README.
- `examples/04_relay.cpp`.
- 138 conformance vectors before the security review:
  `tests/test_vectors/audit_findings.json` (106),
  `validation_findings.json` (27), three in `protobuf_position.json`, one
  in `packet_header.json` and one in `pki_end_to_end.json`. Expected bytes
  were computed independently of the library. One of them pins a frame
  built by `buildTextTx` byte for byte.
- Test tooling, all run by CI and by `make check`:
  `tests/tamper_sweep.py` (every `expected...` value in every vector must
  be load-bearing), `tests/mutation_check.py` (putting each fixed bug back
  must fail a vector), `tests/test_headers.sh` (standalone includes,
  multi-file linking, deprecation behavior), `tests/test_runner.sh`,
  `tests/check_docs.sh`, and a libFuzzer target `tests/fuzz_rx.cpp` with a
  seed corpus.
- CI: an ESP-IDF v5.4.1 build of `tests/idf_smoke` for esp32p4 and
  esp32s3, the checks above, C++20 and C++23 builds, and
  `.github/workflows/release.yml`, which runs the whole suite on a version
  tag and checks the tag against `VERSION`, `idf_component.yml` and this
  file.

- Hardware tests in `tests/device/`: `vectors/` runs the whole conformance
  suite on an ESP32 from the firmware image; `t_display_p4_radio/` feeds
  live LoRa frames from a LilyGO T-Display-P4 to `processRx` (receive-only
  unless built with `-DMESHY_DEVICE_ALLOW_TX=1`); `tools/` captures the
  console, replays a capture through the desktop build and compares the two.
  CI builds all of it for esp32p4 in a new `device-tests-build` job.
- `docs/VALIDATION.md`: results of the first on-device and on-air run. 243
  of 243 vectors pass on an ESP32-P4; 363 live frames from 108 nodes decode
  identically on the device and on a desktop; four transmitted messages
  were rebroadcast by other stations.
- `tests/run_vectors.cpp` can be embedded: with `RUN_VECTORS_NO_MAIN`
  defined it provides the handlers and `dispatchVectors()` without `main`
  or `<filesystem>`.

### Deprecated

- `meshBuildRelay(out, raw, len)`. It does not set `relay_node`. Use
  `MeshSession::buildRelay` or the four-argument overload. Define
  `MESHY_NO_DEPRECATION_WARNINGS` to silence the warning while migrating.

## [1.0.1] — 2026-11-30

Fixes building against mbedtls 3.x, finishes the rename, and fixes
packaging. No wire-format or public API changes; 136/136 vectors
unchanged.

### Fixed

- **meshy 1.0.0 didn't compile against mbedtls 3.x**, which includes
  ESP-IDF 5.4. `meshGenerateKeyPair` read the private `X` field of an
  `mbedtls_ecp_point`; it now uses `mbedtls_ecp_point_write_binary`.
  The `MBEDTLS_ALLOW_PRIVATE_ACCESS` define that was meant to cover this
  never took effect and is gone. Key generation is now checked against
  the RFC 7748 public keys, and CI builds against mbedtls 3.6.
- Leftover uppercase names from the rename: include guards are now
  `MESHY_*_H` and the CMake options are `MESHY_BUILD_TESTS` and
  `MESHY_BUILD_EXAMPLES` (previously `MESHTASTIC_LITE_*`). Build scripts
  that pass `-DMESHTASTIC_LITE_BUILD_*` need updating; the codemod
  handles it.
- `find_package(meshy)` now works from an installed prefix. 1.0.0
  installed the targets and version files but no `meshyConfig.cmake`.
- The installed CMake target links mbedtls by name instead of a path
  baked in at configure time.
- Codemod (`scripts/migrate_from_meshtastic_lite.sh`): handles
  `MESHTASTIC_LITE_*`; works with macOS's BSD sed (1.0.0 left `file-e`
  backups); rewrites build/config files (`.sh`, `platformio.ini`, CI
  YAML, ...) conservatively, renaming only unambiguous old-library
  references and listing the rest for review; skips `.git` and nested
  repositories such as submodules; never renames the target directory
  itself; reports leftovers by file and line.

### Added

- ESP-IDF component support: the repo root registers as a header-only
  component (`REQUIRES mbedtls`), plus `idf_component.yml` for the
  component manager.
- CI: gcc and clang with `-Werror`, ASan/UBSan, CMake install plus
  `find_package` consumer, runner tamper test, codemod and cleanroom-hook
  tests, version-sync and upstream-identifier checks.
- Claude Code project setup: `CLAUDE.md`, a cleanroom hook that blocks
  fetching upstream Meshtastic source, `/new-vector` and `/release`
  commands.
- Issue and PR templates, `.gitignore`, `.editorconfig`.

## [1.0.0] — 2026-11-29

First public release.

Project was developed under the working name **m‑lite** (`m‑e‑s‑h‑t‑a‑s‑t‑i‑c-lite`,
spelled out in text to protect this file from the migration script); at
release it was renamed to **meshy** to respect the "Meshtastic" trademark.
Any pre-release code against an earlier **m‑lite** checkout can be migrated
with the included script:

```sh
scripts/migrate_from_meshtastic_lite.sh <path-to-your-source-tree>
```

The migration is a global `s/m-e-s-h-t-a-s-t-i-c/meshy/g` (without the
hyphens) across source files, with three special fixups:

- namespace `<old>_lite_detail` → `meshy_detail`
- CMake target `<old>::lite` → `meshy::meshy`
- package name `<old>-lite` → `meshy`

Public API symbols (`MeshSession`, `meshBuildPacket`, `MESH_SYNC_WORD`,
etc.) are **unchanged** — "Mesh" alone is a generic networking term.

Files you want the migration script to skip can be marked with a
`MESHY-MIGRATE-IGNORE` comment anywhere in the file; this CHANGELOG uses
that marker to preserve its own historical references.

Targets ESP-IDF v5.4.1 on ESP32-P4. Implements a wire-compatible subset
of the Meshtastic® protocol needed for CLIENT, CLIENT_MUTE, and
ROUTER_LATE participation on a sub-GHz mesh.

### Added

- **Wire framing**: 16-byte LoRa frame header parse + build, all flag
  combinations (`MeshPacketHeader`, `meshParsePacket`, `meshBuildPacket`).
- **Channel-PSK encryption**: AES-128 / AES-256 CTR with explicit 4-byte
  counter discipline (`meshEncrypt`, `meshDecrypt`, `meshBuildNonce`).
  PSK expansion handles all six length cases including the short-index
  default-PSK shortcut (`meshExpandPsk`).
- **PKI for unicast DMs**: x25519 ECDH + SHA-256 key derivation +
  AES-256-CCM (M=8, L=2) with the
  `[ciphertext][tag(8)][extra_nonce(4 LE)]` wire layout (`meshPkiEncrypt`,
  `meshPkiDecrypt`, `MeshPkiIdentity`, `MeshNodeKeyStore`).
- **Channel hash and table**: XOR-byte channel hash with name-only
  computation when no PSK is set, multi-channel decrypt probe with
  `meshValidateData` filter to reject false-positive decrypts
  (`MeshChannelTable::tryDecrypt`).
- **Protobuf wire format**: varint, zigzag-32, tag, fixed32/64,
  length-delimited primitives (`PbCursor`, `PbWriter`).
- **Application messages**: encode/decode for `Data`, `User`, `Position`,
  `Telemetry`/`DeviceMetrics`, `Routing`. `request_id` field plumbed
  through `meshEncodeData` for the routing-ACK path.
- **Flooding / dedup**: `MeshPacketHistory` with id=0 sentinel + ring
  eviction. `shouldRebroadcast` predicate gates on role and header.
  `meshBuildRelay` decrements `hop_limit` for relay frames.
- **Frequency math and airtime**: DJB2 hash, region/preset/slot resolution
  (`meshCalcFrequency`), Semtech AN1200.13 airtime formula
  (`meshPacketAirtimeMs`), SNR-weighted CSMA backoff
  (`meshTxDelayMs`, `meshRebroadcastDelayMs`).
- **MeshSession integration**: full RX path with channel-PSK and PKI
  decrypt branches, automatic NodeInfo key learning, ACK/NAK surfacing,
  pull-model auto-ACK that PKI-encrypts the response when the original
  was PKI-arrived (`MeshSession::processRx`,
  `MeshSession::pendingAckBytes`).
- **TX builders**: text broadcast, text DM, NodeInfo, generic Data
  (`buildTx`, `buildDmTx`, `buildTextTx`, `buildTextDm`,
  `buildNodeInfoTx`).
- **Conformance test suite**: 136 vectors covering every normative
  behavior. Runner is structurally strong — every `[FIX-N]`-locking
  field is required, not optional, and tamper-tests confirm precise
  failure messages.

### Fixed (relative to the prior `meshy` implementation)

- **[FIX-1]**: `Position.altitude` is now decoded as plain int32 varint,
  not zigzag-encoded sint32. Locked by `protobuf_position` vectors and
  tamper-verified.
- **[FIX-2]**: `Position.altitude_hae` is now read from field 9 as sint32
  (zigzag), not field 13 as uint32. Locked by `protobuf_position` and
  tamper-verified.
- **[FIX-3]**: AES-CTR counter increment is restricted to bytes [12..15]
  (4 big-endian bytes), not the full 16-byte block. Forward-compatible
  with future larger payloads. Locked by 15-block keystream vector.
- **[FIX-4]**: Channel hash for plaintext channels (`key.length == 0`) is
  computed from the channel name only — key bytes do not contribute.
  Locked by no-PSK vector cases.
- **[FIX-5]**: `User` decoder now reads field 4 (`macaddr`, 6 bytes),
  field 6 (`is_licensed`, bool), field 7 (`role`, varint enum), and
  field 9 (`is_unmessagable`, bool). Previously skipped. Locked by
  `decode_full_upstream_user` and tamper-verified.

### Notes

- Single-threaded by contract. Caller serializes externally.
- Memory: zero heap allocation in any hot path. All buffers are inline
  or caller-owned.
- mbedtls 2.28 (off-target validation) requires explicit RFC 7748
  scalar clamping before x25519; mbedtls 3.x (ESP-IDF) handles this
  internally. The clamp is idempotent on already-clamped scalars, so
  the same code is correct on both versions.

[1.0.1]: https://github.com/jstockdale/meshy/releases/tag/v1.0.1
[1.0.0]: https://github.com/jstockdale/meshy/releases/tag/v1.0.0
