# MeshCore mode: what it follows, and from where

adsb-scope's MeshCore mode (`main/examples/adsb_receiver/meshcore_node.h`)
is built only on meshy's MeshCore side (`components/meshy`), which is
written from the MeshCore specification under a cleanroom rule: no
MeshCore source, and no other implementation, is read. This file records
every behaviour of this device that the codec alone does not settle, and
its source. The same rule holds here: a change to that behaviour comes
from the specification or its author, not from MeshCore's code.

## Sources

| Name used here | What it is |
| --- | --- |
| meshy | `components/meshy`, pinned in `VENDOR.md` (d33fd14): the codec, the receive pipeline, the crypto |
| the pack | the specification author's synthetic vector pack, `harness/meshy/vectors/meshcore_lite_synthetic_vectors.json`, kept as received (sha256 `e11a852d…c500`) |
| Author Qn | the specification author's answers to adsb-scope's questions of 2026-12-20: `answers-to-adsb-scope-2026-12-20.md`, sha256 `6ad6356068a4296181971375b9f35bb2947592e008d38a4caa51247aa938f105`, held by the project's owner and relayed to the meshy team. The questions are in `meshcore-spec-questions.md` at the repository's root while they are open |
| Follow-up n | the specification author's follow-up answers of 2026-12-21: `answers-to-adsb-scope-followup-2026-12-21.md`, sha256 `960ba8ee7533a85fd41f21515eb05f507158714a79c92e0c76ca8fd84ed79674`, to the questions in `meshcore-spec-followup.md` (repository root, untracked) |
| meshy team | the meshy maintainers' answers to adsb-scope (relayed in the project's chat, 2026-12-21) |

## What the device does, and why

| Behaviour | Source |
| --- | --- |
| Sync word 0x12, preamble 16, CRC on, explicit header | meshy `radio.h` (specification section 5) |
| Network settings (us-ca 910.525 MHz, 62.5 kHz, SF7 by default; coding rate 4/5) are per network, not in the specification | Author Q14; the list is meshy's T-Display-P4 sniffer's |
| Public channel key | the pack, through meshy's `make_public_channel.py` (`meshcore_public_channel.inc`); checked against the pack's `grp_txt_flood_public_channel` frame in `test_meshcore` |
| A plain text message received by **flood** is answered with a PATH return (section 11.11), by flood, carrying the path the flood took and the 6-byte ACK (`extra_type` 0x03) | Author Q1, Q4; meshy team answer 1. The device's PATH return was checked byte by byte by the author and found correct, its ACK checksum recomputed independently (Follow-up 3) |
| The PATH-return plaintext is path byte, path, extra type, extra data: **no timestamp** | Follow-up 1 (Q1's gotcha 3 is withdrawn). With no extra data a sender would add type 0xFF and 4 random bytes; this device always carries the ACK, so never does |
| Path orientation: a path's first entry is the next hop of whoever transmits. The PATH return carries the flood's path **as it arrived** (nearest the original sender first); the route kept for a contact from its flood is that path **reversed** (nearest us first); the route kept from a PATH return it sent us is its path **unchanged** | Follow-up 2 |
| One received **direct** is answered with a direct ACK (6-byte) along the route kept for that contact: the reversed path of its last flood, or the path of a PATH return from it. With no route known, it is not answered (a direct frame arrives with its path used up, so there is nothing else to reverse) | Author Q1, Follow-up 2 |
| 6-byte ACK: the 4-byte checksum, 0x00, one random byte | Author Q1 (gotcha 2), Q4; R6.Q2 |
| A signed text message: 4-byte ACK, checksum over the receiver's key. A CLI message: no ACK | Author Q1, Q4 |
| The ACK checksum covers the text to its first zero byte, no terminator | Author Q1 (gotcha 4). meshy's decoder already ends the text there |
| The answer goes out 200 ms after the message arrived, without the random wait, once | Author Q2 |
| A non-relaying node still acknowledges | Author Q3 |
| Our text messages: repeated with the next `attempt` when no ACK comes, after 12 s, 3 s longer each time, until attempt 7; an ACK of any attempt ends it, and a later one is ignored | Author Q5 (policy, not specification: "roughly 10-15 seconds", "give up after attempt = 7 or so"); Follow-up 4.1 (the ACK of any attempt, a late one included) |
| A PATH return addressed to us gives the route to its sender, and its ACK is matched like a standalone one | Author Q1 (what the other side sends) |
| A text message from a sender with no ADVERT yet is held for 300 s and opened when the ADVERT comes | Author Q12 |
| Scoped floods (TransportFlood) are received like floods; the transport code is a forwarding filter | Author Q13 |
| Group text under another key with the same channel byte is dropped without a log line (except with `meshy undecoded on`) | Author Q11 |
| Group text without ": " is shown whole, without a sender | Author Q10 |
| Names in ADVERTs and as group-text senders: without `[ ] \ : , ? *`, cut at a UTF-8 character boundary, at most 31 bytes in an ADVERT with no position | Author Q8, Q10 |
| ADVERT only with a clock GPS, NTP or PPS has set. ADS-B (1090 MHz Mode S) carries no absolute time and is not a clock source | Author Q7; Follow-up 4.3 |
| ADVERTs: zero-hop (direct, no hops) at start-up and every 90 to 240 minutes (the NodeInfo period setting, held to that range); by flood every 12 hours, the first 12 hours after start, never at start-up | Author Q9; Follow-up 4.2 |
| A text message is sent only to a contact this device has an ADVERT from, so a stock receiver can match the answer's source hash to a contact | Follow-up 3 (a stock receiver drops a PAIR-ENC frame from a sender it has no ADVERT of, without decrypting it) |
| A random wait of 100 ms to 1 s before a frame this node originates | Author Q15 |
| Then channel activity detection before every frame (answers included): busy, back to receiving, again in 120 to 360 ms; busy for 15 s, the frame is dropped. CAD settings per spreading factor from Semtech AN1200.48 Rev 2.1, Table 1 "CAD/PER Best Settings" (section 4.1.1.1, 125 kHz; checked against the note 2026-12-22: SF7-8 2 symbols, peak 22; SF9-12 4 symbols, peak 23, 24, 25, 28; min 10). The note covers 125 and 500 kHz only, so at 62.5 kHz they are an extrapolation; `meshy cad <s>` measures what they detect. On the board (2026-12-21): us-ca 2.1-3.3 % of back-to-back checks find activity, au-narrow (same SF7 / 62.5 kHz, a frequency nobody here uses) 0.8 %: it detects traffic, with about 1 % false detections, which cost at most a 120-360 ms wait | Author Q15 |
| One history of packets seen: 160 packet hashes, every type, ACKs included, oldest replaced first, a hit not reordering it. Ahead of meshy at our pin, which keeps two; adsb-scope keeps its own ring and no longer calls `already_seen` / `mark_seen` | Author Q6 (R7.Q4) |
| A text message goes direct along the contact's route when one is known (from its PATH return, or its last flood), else by flood; direct, the wait for its ACK is 6 s, 2 s longer each attempt. A direct message given up drops the route, so the next goes by flood; it is not itself sent again by flood | Follow-up 2; Author Q5 ("shorter for direct"); meshy notes R4.Q5 (no automatic flood fallback) |
| Our own frames are marked seen when built, so relayed copies show as `[ECHO]` | meshy team answer 5 (specification section 19 step 4) |

## Not done, or open

- **meshy and R7.Q4.** This device keeps its own 160-slot ring now; when
  meshy's `already_seen` / `mark_seen` change to one ring (meshy team
  answer 2), the two can be compared and the local one dropped.
- **Settled by the follow-up:** the PATH-return plaintext has no
  timestamp (Follow-up 1), and the path orientation is as described above
  (Follow-up 2).
- **Not yet tried against a stock device:** none of the answers above has
  been seen accepted by one. The author checked a PATH return this device
  builds byte by byte and found it correct (Follow-up 3); if a stock
  device refuses one, his order of suspects is: the receiver has no
  contact for us (no ADVERT of ours heard), the X25519 shared secret,
  the AES key (bytes 0..15 of the shared secret), then the application
  layer.
