# Two dongles at once (USB hub step 3)

Draft 1, 2027-01-02. Follows PR #40 (USB hubs: one dongle at a time, the
others queued). Companion to [`ROADMAP-SDR.md`](ROADMAP-SDR.md) §2.2 and
[`DESIGN-GOES-HRIT.md`](DESIGN-GOES-HRIT.md).

## 1. Goal

Stream from two dongles behind one hub at the same time: ADS-B keeps
running on one while the other does something else (GOES HRIT, ACARS, an
`sdr soak` / `sdr rec`, later UAT 978). Today a second dongle waits in the
queue until the first is unplugged, and `sdr tune` takes the only dongle
away from ADS-B.

Not in scope: more than two dongles, two ADS-B decoders (diversity), or
isochronous devices.

## 2. What PR #40 left single-instance

Everything below assumes one dongle. Each item says what it becomes.

| Where | Singleton today | Becomes |
| --- | --- | --- |
| `esp_libusb.c` | `class_adsb_dev *adsbdev`: the pre-allocated control transfer, `response_buf`, the 3 stream transfers, the `is_done` / `stall_detected` flags | one `class_adsb_dev` per device, hung off `class_driver_t` (which `rtlsdr_dev` already carries as `driver_obj`) |
| `esp_libusb.c` | stream state (`stream_running()`, the callback and its `ctx`) | per device, in the same struct |
| `main.cpp` | one 20 kB internal DMA reservation (`g_usb_dma_reservation`) for the 3 × 5632 B bulk transfers | a second reservation for the second dongle's transfers (see §4) |
| `class_driver.c` | `rtldev`, `s_reader_dev_hdl`, one reader task, `s_reader_owns_events` | a slot table `s_slot[2]`, each with its `rtlsdr_dev_t`, device handle and role; one USB event owner (§3) |
| `class_driver.c` | `s_sdr_mode`, `s_sdr_sink`, `s_sdr_req`, `s_sdr_cur_*` (the `sdr` command borrows the one dongle) | per slot: `sdr` works on a chosen slot; borrowing the ADS-B slot stays possible as today |
| `class_driver.c` | the ADS-B pipeline: `s_ring`, decode task, gain loop (`s_gains`, `s_gain_idx`), capture / starved counters | unchanged, but fed only by the slot whose role is ADS-B |
| `class_driver.c` | pending queue `s_pending_devs[4]` | stays, as the list of dongles with no slot |

The ADS-B decoder stays single: there is one ADS-B pipeline and at most one
slot feeds it.

## 3. USB event handling

Today the reader task owns `usb_host_client_handle_events()` while it
streams (`s_reader_owns_events`), and `class_driver_task` owns it
otherwise. With two streams, two tasks must not both call it on the one
client.

**Decision:** one USB task owns the client's events for as long as the
host runs. It submits and resubmits the bulk transfers of every streaming
slot, and each completion callback finds its slot through
`transfer->context`. The callback does what the reader does today: stamp
the time and push the buffer into that slot's sample ring (the ADS-B ring,
the `sdr` job's ring, or a GOES ring).

Control transfers today pump `usb_host_client_handle_events()` on the
caller's thread while they wait (`esp_libusb_control_transfer()`). So
**every `rtlsdr_*` call (open, close, tune, gain, bias-T) runs on the USB
task**, as requests the way `sdr_apply_now()` already works; no other task
calls into `esp_libusb.c`. While one slot's control transfer waits, its
event pumping keeps the other slot's bulk completions flowing. The
completion flags (`is_done`, `is_success`, `stall_detected`) move into the
per-device struct. Within that one task:

- `NEW_DEV` in the client event callback only queues the address; the
  open happens later in the task's loop, never inside the callback (which
  would recurse into `usb_host_client_handle_events()`).
- `esp_libusb_recover_stall()` already pumps events for its 50 ms instead
  of `vTaskDelay()` when a stream runs; with two slots the test becomes
  "any slot streaming", so one dongle's EP0 stall cannot starve the other
  (3 transfers at 2.4 MS/s hold about 3.5 ms of samples).
- `transfer->context` is set to `&driver_obj` today (the address of a
  parameter; nothing reads it yet). It becomes the slot's
  `class_adsb_dev *`, which is how completions find their slot.

This is close to the reader task's loop today, so the change is mostly
moving state into a struct. The per-slot work that is not in a callback
(the gain loop, `sdr` requests, bias-T) runs in this task between polls,
as `sdr_apply_now()` does now.

## 4. Resources

| Resource | One dongle | Two dongles | Note |
| --- | --- | --- | --- |
| USB bandwidth | 4.8 MB/s (2.4 MS/s) | 9.6 MB/s worst case | HS hub, both devices HS: no transaction translator involved. Well under the ~35–40 MB/s practical. |
| Internal DMA RAM | 3 × 5632 B + 1 kB control + alignment ≈ 18–19 kB | ≈ 38 kB | Both slots' control and stream transfers are allocated at boot from one early reservation (about 40 kB, in place of today's 20 kB) and kept across unplug and replug, as slot 0's are today. Nothing is allocated from a fragmented heap at hot-plug. `response_buf` is not DMA and moves to PSRAM. If 40 kB is too much, a slow second role (ACARS at 256 ksps) can use 2 × 4 kB. |
| PSRAM rings | ADS-B ring (existing) | + the second role's ring | Plenty (32 MB). |
| CPU (USB callbacks) | RTL 9%, HackRF 15.5% | ≈ 18–25% of core 0 | Measured per dongle on unit 3. The ADS-B decoder stays on core 1. |
| Host channels | 2 pipes (EP0 + bulk IN) | 4 + the hub's interrupt pipe | The P4's DWC host has enough channels. |
| VBUS power | one dongle | two dongles, plus LNA if bias-T | M4 is still unmeasured. See §6. |

## 5. Which dongle does what

Each slot has a role: `adsb`, `sdr` (the developer job), later `goes`,
`acars`. Default assignment, in this order:

1. A role saved in settings for that dongle's USB serial string (the
   NESDR and the XTR have distinct serials; HackRF has its serial number).
   Stock dongles often share a default serial (`00000001`). When two
   attached dongles have the same serial, saved roles are not applied to
   either, they fall back to plug order, and `sdr list` says so.
2. Otherwise the first dongle to enumerate takes `adsb`, and the second is
   left idle and listed (`sdr list`) until asked for. Idle means opened,
   not streaming.

Later, the roles can pick tuners: an E4000 (XTR) is the GOES dongle and
an R820T is the ADS-B dongle. That is a default in settings, not
hard-coded.

On unplug, the slot is freed and its role goes with it. ADS-B does not
move to the other dongle unless that dongle's saved role says so. The
queue from #40 still takes a third dongle when a slot frees.

## 6. Power policy

We cannot measure VBUS current from firmware. The hub's descriptor says
whether it is self-powered (PR #40 logs it). Policy:

- Behind a self-powered hub: allow two streaming slots. Some cheap
  bus-powered hubs report themselves self-powered, so this is a heuristic,
  and the override below exists for both directions.
- Directly on the board, or behind a bus-powered hub: allow the second
  slot to open, but only stream it after a console/Settings override, and
  say why in the status.
- Bias-T on a second dongle is never turned on automatically.

M4 (VBUS draw with the XTR + SAWbird+) still needs measuring before the
second case is relaxed.

## 7. Console and UI

- `sdr list`: slots, role, tuner, serial, rate, streaming or idle, and
  per-slot drop / gap / starved counters.
- `sdr use <slot>`: which slot the following `sdr tune` / `soak` / `rec`
  act on. With one dongle it is slot 0 and behaves exactly as today,
  borrowing it from ADS-B.
- `sdr role <slot> <role>`: saved by serial.
- Status bar: the dongle status (today `rtlsdr_connected` in the
  ADS-B status) also shows when a second dongle streams. Settings gets a small dongle list with the role picker. Both go through
  `ui_model`, not straight from the USB task.

## 8. Steps

Each step is a PR that is device-tested before it merges.

| Step | What | Done when |
| --- | --- | --- |
| **3a** | Per-device `class_adsb_dev` and stream state in `esp_libusb.c`; `class_driver.c` uses a slot table with one slot. No behaviour change. | Host tests still pass; unit 3 ADS-B unchanged (capture, CPU, 2 h with no drops); hub queue and HackRF handover still work. |
| **3b** | One USB event task owns the client; completions dispatch by `transfer->context`. Still one slot. | Same as 3a, plus a 2 h M3b soak, with no drops and no more starved endpoints than today. |
| **3c** | Second slot: open, role `sdr`, second DMA reservation; `sdr list` / `use`. | NESDR on ADS-B plus H4M on `sdr soak` at 2.4 MS/s for 2 h together: 0 drops on both, ADS-B capture ≥ 99%. |
| **3d** | Roles saved by serial, power policy, status bar and Settings. | Replug in either order gives the saved roles; bus-powered case refuses to stream the second slot without the override. |
| **3e** | GOES / ACARS consumers plug into a slot role. | With the GOES DSP from `harness/goes/`. |

**CPU placement for 3e.** The Mode-S decoder takes about 55% of core 1
(unit 3, live traffic). DESIGN-GOES-HRIT budgets core 1 < 75% for the GOES
DSP alone (demod + Viterbi + RS). Both at once do not fit on core 1, so
3e either puts the GOES chain on core 0 (next to USB, LVGL and Wi-Fi,
after M6 measures its real cost on the P4), or lightens ADS-B decoding
while GOES runs. ACARS at 256 ksps is small enough for either core.

Host tests: the slot assignment and role rules are pure C (like
`sdr_dev_core.c`) and get a `harness/` test covering plug order, unplug,
saved roles, the queue, and the power policy.

## 9. Open questions

1. Is the 4-port self-powered hub the field setup, or should two dongles
   also work directly from the board (needs M4)?
2. Default role for the second dongle when nothing is saved: idle (this
   draft), or GOES when it is an E4000?
3. Should `sdr tune` with two dongles default to the non-ADS-B dongle, so
   ADS-B is never interrupted unless asked for by slot?
