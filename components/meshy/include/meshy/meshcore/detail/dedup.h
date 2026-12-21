// SPDX-License-Identifier: BSD-3-Clause
//
// meshy/meshcore/detail/dedup.h
//
// §7 deduplication tables.  Two independent rings:
//
//   - 8-byte packet hashes for non-ACK packets (depth 128, §20)
//   - 4-byte ACK CRC values for ACK payloads     (depth  64, §20)
//
// Implemented here as a single templated POD ring buffer
// `PodDedupTable<KEY_SIZE, CAPACITY>`.  Both rings need:
//
//   - O(1) mark   (the oldest entry is evicted when full)
//   - O(N) lookup (linear scan; CAPACITY is small enough that this
//                  is preferable to a hash map for an embedded target)
//   - allocation-free
//
// Which ring a given frame belongs in, and under which key, is decided
// by `already_seen()` / `mark_seen()` in pipeline.h; use those rather
// than choosing a ring by hand.
//
// Concurrency note: instances are NOT thread-safe.  In a multi-task
// environment the caller serializes access (typically via the radio
// driver's task or a single dedicated network task).
//
// Behavioral details from §7 / §18:
//
//   - Packet-hash dedup applies to all non-ACK packets.  ACKs use the
//     separate ACK CRC table.
//   - When a node transmits its own packet it MUST mark that packet's
//     key as seen too, to suppress its own bounceback (§7, §19 step 4).
//   - The ACK CRC ring is consulted for the *forwarding* decision only.
//     A direct-routed ACK with hop_count > 0 is delivered to the local
//     application unconditionally, before and regardless of dedup
//     (§18 step 5, R1.E1, R3.Q1).
//
// Eviction and its cost (§21 "FIFO seen-table"):
//
//   Eviction is FIFO by insertion order: once CAPACITY distinct keys
//   have been marked, marking one more overwrites the oldest one,
//   whether or not that entry was looked up recently.  An attacker who
//   can transmit CAPACITY distinct frames therefore evicts any entry
//   and can then replay the evicted frame, which this node will treat
//   as new (process it locally again and, for a flood, re-forward it).
//   The cheapest way to do that is:
//
//     - packet-hash ring: 128 short frames.  Any 3-byte frame (header,
//       path-length 0x00, one payload byte) has its own packet hash,
//       so 128 of them, about 384 bytes on air, flush the ring.
//     - ACK-CRC ring: 64 flood ACKs with distinct 4-byte CRCs, 6 bytes
//       each on air (about 384 bytes in total).
//
//   The protocol accepts this (§21 "Repeater anti-loop quirk"); the
//   tables bound memory, not adversarial replay.  A caller that needs
//   replay protection for a specific message keeps its own state (for
//   ADVERT, see advert_monotonicity.h; for messages, application-level
//   dedup on content, R2.5).

#ifndef MESHY_MESHCORE_DETAIL_DEDUP_H
#define MESHY_MESHCORE_DETAIL_DEDUP_H

#include "meshy/meshcore/detail/common.h"

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace meshy::meshcore {

inline constexpr std::size_t kPacketHashDedupCapacity = 128;
inline constexpr std::size_t kAckCrcDedupCapacity     =  64;
inline constexpr std::size_t kPacketHashKeySize       =   8;
inline constexpr std::size_t kAckCrcKeySize           =   4;

// Generic fixed-size POD ring buffer with O(N) lookup.
//
// `CAPACITY` slots, each holding a `KEY_SIZE`-byte key.  Used slots
// are tracked by a separate counter so we don't need a sentinel value
// in the key bytes themselves (any 8-byte hash is a valid key).
//
// `key` must point to KEY_SIZE readable bytes; it is never null in any
// call the pipeline helpers make.
template <std::size_t KEY_SIZE, std::size_t CAPACITY>
class PodDedupTable {
    static_assert(KEY_SIZE > 0, "dedup key must be at least one byte");
    static_assert(CAPACITY > 0, "dedup ring must have at least one slot");

public:
    constexpr PodDedupTable() noexcept = default;

    // Returns true iff `key` is present in the table.  Never modifies
    // the table.
    bool contains(const std::uint8_t* key) const noexcept {
        for (std::size_t i = 0; i < used_; ++i) {
            if (std::memcmp(slots_[i], key, KEY_SIZE) == 0) return true;
        }
        return false;
    }

    // Test-and-set.  Returns true if `key` was already present (a
    // duplicate), in which case the table is left unchanged.  Otherwise
    // records `key`, evicting the oldest entry if the table is full
    // (FIFO, see the header comment), and returns false.
    //
    // Note the polarity: true means "seen before", the opposite of what
    // std::set::insert reports.
    bool check_and_mark(const std::uint8_t* key) noexcept {
        if (contains(key)) return true;
        std::memcpy(slots_[write_idx_], key, KEY_SIZE);
        write_idx_ = (write_idx_ + 1) % CAPACITY;
        if (used_ < CAPACITY) ++used_;
        return false;
    }

    // Forget all entries.  Useful for tests, role changes, or after
    // a long sleep where stale dedup keys would suppress legitimate
    // retransmissions.
    void clear() noexcept {
        used_ = 0;
        write_idx_ = 0;
    }

    constexpr std::size_t size()     const noexcept { return used_; }
    constexpr std::size_t capacity() const noexcept { return CAPACITY; }

private:
    std::uint8_t slots_[CAPACITY][KEY_SIZE] = {};
    std::size_t  used_      = 0;
    std::size_t  write_idx_ = 0;
};

// Concrete instantiations.
using PacketHashDedup = PodDedupTable<kPacketHashKeySize,
                                       kPacketHashDedupCapacity>;
using AckCrcDedup     = PodDedupTable<kAckCrcKeySize,
                                       kAckCrcDedupCapacity>;

}  // namespace meshy::meshcore

#endif  // MESHY_MESHCORE_DETAIL_DEDUP_H
