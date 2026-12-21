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
| meshy team | the meshy maintainers' answers to adsb-scope (relayed in the project's chat, 2026-12-21) |

## What the device does, and why

| Behaviour | Source |
| --- | --- |
| Sync word 0x12, preamble 16, CRC on, explicit header | meshy `radio.h` (specification section 5) |
| Network settings (us-ca 910.525 MHz, 62.5 kHz, SF7 by default; coding rate 4/5) are per network, not in the specification | Author Q14; the list is meshy's T-Display-P4 sniffer's |
| Public channel key | the pack, through meshy's `make_public_channel.py` (`meshcore_public_channel.inc`); checked against the pack's `grp_txt_flood_public_channel` frame in `test_meshcore` |
| A plain text message received by **flood** is answered with a PATH return (section 11.11), by flood, carrying the path the flood took and the 6-byte ACK (`extra_type` 0x03) | Author Q1, Q4; meshy team answer 1 |
| One received **direct** is answered with a direct ACK (6-byte) along the route back: the reversed path of the last flood from that node, or the path of a PATH return from it. With no route known, it is not answered | Author Q1 |
| 6-byte ACK: the 4-byte checksum, 0x00, one random byte | Author Q1 (gotcha 2), Q4; R6.Q2 |
| A signed text message: 4-byte ACK, checksum over the receiver's key. A CLI message: no ACK | Author Q1, Q4 |
| The ACK checksum covers the text to its first zero byte, no terminator | Author Q1 (gotcha 4). meshy's decoder already ends the text there |
| The answer goes out 200 ms after the message arrived, without the random wait, once | Author Q2 |
| A non-relaying node still acknowledges | Author Q3 |
| Our text messages: repeated with the next `attempt` when no ACK comes, after 12 s, 3 s longer each time, until attempt 7; an ACK of any attempt ends it | Author Q5 (policy, not specification: "roughly 10-15 seconds", "give up after attempt = 7 or so") |
| A PATH return addressed to us gives the route to its sender, and its ACK is matched like a standalone one | Author Q1 (what the other side sends) |
| A text message from a sender with no ADVERT yet is held for 300 s and opened when the ADVERT comes | Author Q12 |
| Scoped floods (TransportFlood) are received like floods; the transport code is a forwarding filter | Author Q13 |
| Group text under another key with the same channel byte is dropped without a log line (except with `meshy undecoded on`) | Author Q11 |
| Group text without ": " is shown whole, without a sender | Author Q10 |
| Names in ADVERTs and as group-text senders: without `[ ] \ : , ? *`, cut at a UTF-8 character boundary, at most 31 bytes in an ADVERT with no position | Author Q8, Q10 |
| ADVERT only with a clock GPS, NTP or PPS has set | Author Q7 |
| ADVERTs: by flood at start and every 12 hours; zero-hop (direct, no hops) in between, every 90 to 240 minutes (the NodeInfo period setting, held to that range) | Author Q9 |
| A random wait of 100 ms to 1 s before a frame this node originates | Author Q15 |
| Our own frames are marked seen when built, so relayed copies show as `[ECHO]` | meshy team answer 5 (specification section 19 step 4) |

## Not done, or open

- **Channel activity detection** before transmitting (Author Q15: stock
  devices check the channel after the random wait, and wait 120-360 ms
  while it is busy). Not done: the radio driver's CAD is not wired up.
- **One duplicate history** (Author Q6, R7.Q4: one ring for all packets,
  ACKs included). meshy at d33fd14 keeps two; its maintainers will change
  what is behind `already_seen` / `mark_seen` when the ruling lands
  (meshy team answer 2). This device calls only those two.
- **PATH-return plaintext.** Author Q1 gives it as path byte, path,
  extra type, extra data, which is meshy's layout and what this device
  sends; gotcha 3 in the same answer speaks of a timestamp in its first
  four bytes. Asked back; meshy's layout is followed until answered.
- **Not yet tried against a stock device:** none of the answers above has
  been seen accepted by one. The author offers to read a captured
  PATH return byte by byte.
