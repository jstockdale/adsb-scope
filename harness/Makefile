# harness/Makefile - host builds of the firmware decoder and its checks.
#   make          build the three decoder variants + unit test
#   make check    table proofs, C-level fixer tests, stream-equivalence test,
#                 (including samples lost mid-stream), MQTT feeder batch
#                 tests, sample ring tests (two threads), the gain loop on
#                 model receivers (gain/check_gain.sh), number text and
#                 distance (test_fmt), the console-speed state machine
#                 (test_link), the USB enumeration watch and the gain
#                 table (test_sdr_logic), console touch gestures
#                 (test_ui_remote), tasks started on demand
#                 (test_ondemand), UI screen router & budget guard
#                 (test_ui_router), LZ4 emoji pack & LRU cache
#                 (test_emoji_pack), the UI data model's seqlock and
#                 triple buffer on two threads, also under ThreadSanitizer
#                 (test_ui_model, test_ui_model_tsan), ADS-B list sorting
#                 and formatting on typed snapshots (test_ui_adsb), Meshy
#                 redraw-on-change-only state machine and line formatting
#                 (test_ui_meshy), GOES HRIT app shell core (test_ui_goes),
#                 the developer `sdr` command's arguments and recordings
#                 through the sample ring (test_sdr_dev), the HackRF receive
#                 backend's protocol arithmetic (test_hackrf), CCSDS 131.0-B
#                 dual-basis RS(255,223) I=4 and CADU sync/PN/NRZ-M
#                 (test_rs_ccsds, test_cadu_sync),
#                 and - against a simulated device on a
#                 pseudo-terminal - the logger (link/check_fastlog.py, 2 min)
#                 and the web app's own serial code (link/check_page.js,
#                 4 min) and its flashing, with the real esptool-js against
#                 an emulated chip (link/check_page_flash.js, 90 s), and the web
#                 app against lines a Meshtastic sender can cause
#                 (link/check_page_inject.js, node or gjs); the two
#                 web app tests need node 18+ and are skipped with a notice
#                 without it, the second also without the esptool-js bundle
#   make esptool-js    fetches that bundle (esptool-js 0.5.4, the version the
#                 web app loads) with npm into .cache/ and checks its sha256
#   make page-profile  the web app under a made-up device log: where its
#                 JavaScript goes (Node) and what a real Chrome spends on it
#                 (page/browser_profile.js; "make page-deps" once, npm)
#   make check-quick   everything in check except the two that take minutes
#   make old_batch_size IDF_PATH=...   size of the pre-r7 feeder's batches,
#                 built with ESP-IDF's own cJSON (optional, not part of check)
#   make bench    fixer micro-benchmark (historical brute force vs syndrome)
APP    := ../main/examples/adsb_receiver
CC     ?= gcc
# Needs numpy (and scipy for the experiments). In a shell where ESP-IDF's
# export.sh has been sourced, python3 is the IDF interpreter, which normally
# lacks them: use  make check PYTHON=/usr/bin/python3  or a fresh shell.
PYTHON ?= python3
CFLAGS := -std=gnu17 -O2 -Wall
LDLIBS := -lm
BINS   := test_fields host_mode_s host_mode_s_plain host_mode_s_df18off host_mode_s_baseline test_fix_c test_batch test_ring sim_gain test_fmt test_link test_wifi_sup test_dm_picker test_tz test_sdr_logic test_ui_remote test_ondemand test_ui_router test_ui_model test_ui_model_tsan test_ui_adsb test_ui_meshy test_ui_goes test_emoji_pack test_sdr_dev test_hackrf test_rs_ccsds test_cadu_sync sim_device

all: $(BINS)

$(APP)/mode_s_syndromes.h: gen_syndrome_tables.py
	$(PYTHON) gen_syndrome_tables.py

host_mode_s: host_mode_s.c $(APP)/mode-s.c $(APP)/mode_s_2400.c $(APP)/mode_s_coh.c $(APP)/mode-s.h $(APP)/mode_s_syndromes.h
	$(CC) $(CFLAGS) -I$(APP) -o $@ host_mode_s.c $(APP)/mode-s.c $(APP)/mode_s_2400.c $(APP)/mode_s_coh.c $(LDLIBS)

# The 2.4 Msps demodulator with its chip sums in the plain form (loops over
# the position tables) instead of written out: check_stream.py holds the two
# to identical output.
host_mode_s_plain: host_mode_s.c $(APP)/mode-s.c $(APP)/mode_s_2400.c $(APP)/mode_s_coh.c $(APP)/mode-s.h $(APP)/mode_s_syndromes.h
	$(CC) $(CFLAGS) -I$(APP) -DMODE_S_2400_PLAIN -o $@ host_mode_s.c $(APP)/mode-s.c $(APP)/mode_s_2400.c $(APP)/mode_s_coh.c $(LDLIBS)

# The firmware's gain loop against a model receiver (gain/README in sim_gain.c)
sim_gain: gain/sim_gain.c $(APP)/gain_ctl.c $(APP)/gain_ctl.h
	$(CC) $(CFLAGS) -Wextra -I$(APP) -o $@ gain/sim_gain.c $(APP)/gain_ctl.c $(LDLIBS)

host_mode_s_df18off: host_mode_s.c $(APP)/mode-s.c $(APP)/mode-s.h $(APP)/mode_s_syndromes.h
	$(CC) $(CFLAGS) -I$(APP) -DMODE_S_DF18_FIX=0 -o $@ host_mode_s.c $(APP)/mode-s.c $(APP)/mode_s_2400.c $(APP)/mode_s_coh.c $(LDLIBS)

host_mode_s_baseline: host_mode_s.c baseline/mode-s.c baseline/mode-s.h
	$(CC) $(CFLAGS) -include time.h -Ibaseline -DBASELINE -o $@ host_mode_s.c baseline/mode-s.c $(LDLIBS)

# The decoder's fields (speed, track, heading, altitude, callsign, CPR
# position, the known-address cache) against published examples and built
# frames: mode_s_decode() and adsb_cpr.c as the firmware has them.
test_fields: fields/test_fields.c $(APP)/mode-s.c $(APP)/mode-s.h $(APP)/mode_s_syndromes.h $(APP)/adsb_cpr.c $(APP)/adsb_cpr.h
	$(CC) $(CFLAGS) -Wextra -I$(APP) -o $@ fields/test_fields.c $(APP)/mode-s.c $(APP)/mode_s_2400.c $(APP)/mode_s_coh.c $(APP)/adsb_cpr.c $(LDLIBS)

test_fix_c: test_fix_c.c $(APP)/mode-s.c $(APP)/mode-s.h $(APP)/mode_s_syndromes.h
	$(CC) $(CFLAGS) -I$(APP) -o $@ test_fix_c.c $(APP)/mode-s.c $(APP)/mode_s_2400.c $(APP)/mode_s_coh.c $(LDLIBS)

test_batch: feeder/test_batch.c $(APP)/mqtt_batch.c $(APP)/mqtt_batch.h $(APP)/mqtt_feeder.h
	$(CC) $(CFLAGS) -Wextra -I$(APP) -o $@ feeder/test_batch.c $(APP)/mqtt_batch.c $(LDLIBS)

test_ring: ring/test_ring.c $(APP)/sample_ring.c $(APP)/sample_ring.h
	$(CC) $(CFLAGS) -Wextra -pthread -I$(APP) -o $@ ring/test_ring.c $(APP)/sample_ring.c $(LDLIBS)

# Number text and great-circle distance without double arithmetic (adsb_fmt.c)
test_fmt: fmt/test_fmt.c $(APP)/adsb_fmt.c $(APP)/adsb_fmt.h
	$(CC) $(CFLAGS) -Wextra -I$(APP) -o $@ fmt/test_fmt.c $(APP)/adsb_fmt.c $(LDLIBS)

# The console's speed as a session property (console_link.c): its unit test,
# and a stand-in for the device on a pseudo-terminal that runs the same code
test_link: link/test_link.c $(APP)/console_link.c $(APP)/console_link.h
	$(CC) $(CFLAGS) -Wextra -I$(APP) -o $@ link/test_link.c $(APP)/console_link.c

test_wifi_sup: wifi/test_wifi_sup.c $(APP)/wifi_sup.c $(APP)/wifi_sup.h
	$(CC) $(CFLAGS) -Wextra -I$(APP) -o $@ wifi/test_wifi_sup.c $(APP)/wifi_sup.c

test_dm_picker: meshy/test_dm_picker.cpp $(APP)/meshy_dm_picker.h $(APP)/meshtastic_task.h
	$(CXX) -std=gnu++17 -O2 -Wall -Wextra -I$(APP) -o $@ meshy/test_dm_picker.cpp

# The encryption of Meshtastic direct messages, which the firmware takes from
# meshy (components/meshy), and the application's own direct-message frame
# builder (meshtastic_dm.h), against answers from another implementation
# (meshy/pkc_vectors.h, committed), and the receive path the radio task runs.
# meshy needs mbedTLS: built here for the host from ESP-IDF's own copy (the
# version the firmware links), at MBEDTLS_SRC. Without it test_meshy is
# skipped with a notice. Up to coh8 the application had an implementation of
# its own (meshtastic_pkc.c, checked by test_pkc and test_dm).
CXX ?= g++
IDF_DIR ?= $(if $(IDF_PATH),$(IDF_PATH),$(HOME)/esp/esp-idf-v5.4.1)
MBEDTLS_SRC ?= $(IDF_DIR)/components/mbedtls/mbedtls
MESHY_INC := ../components/meshy/include
.cache/mbedtls/libmbedcrypto.a:
	@test -f "$(MBEDTLS_SRC)/library/aes.c" || { echo "no mbedTLS source at $(MBEDTLS_SRC): set IDF_PATH or MBEDTLS_SRC"; exit 1; }
	mkdir -p .cache/mbedtls/obj
	cd .cache/mbedtls/obj && for f in $(abspath $(MBEDTLS_SRC))/library/*.c; do $(CC) -O2 -I$(abspath $(MBEDTLS_SRC))/include -I$(abspath $(MBEDTLS_SRC))/library -c $$f -o $$(basename $$f .c).o || exit 1; done
	ar rcs $@ .cache/mbedtls/obj/*.o
test_meshy: meshy/test_meshy.cpp meshy/pkc_vectors.h $(APP)/meshtastic_dm.h .cache/mbedtls/libmbedcrypto.a $(wildcard $(MESHY_INC)/meshy/*.h)
	$(CXX) -std=gnu++17 -O2 -Wall -Wextra -I$(APP) -I$(MESHY_INC) -I$(MBEDTLS_SRC)/include -Imeshy -o $@ meshy/test_meshy.cpp .cache/mbedtls/libmbedcrypto.a
# This device as a MeshCore node (meshcore_node.h, MeshCore mode): two nodes
# exchanging ADVERTs, public-channel text, a text message and its ACK, and
# what each refuses. meshy's MeshCore side is compiled with its mbedTLS
# backend and Monocypher's Ed25519, as on the device.
MESHCORE_SRC := ../components/meshy/src/meshcore_impl.cpp ../components/meshy/src/meshcore_monocypher.cpp ../components/meshy/src/meshcore_ed25519_monocypher.cpp
.cache/meshcore/libmeshcore.a: $(MESHCORE_SRC) $(wildcard $(MESHY_INC)/meshy/meshcore/*.h $(MESHY_INC)/meshy/meshcore/detail/*.h)
	mkdir -p .cache/meshcore
	for f in $(MESHCORE_SRC); do $(CXX) -std=gnu++17 -O2 -DMESHY_MESHCORE_CRYPTO_USE_MBEDTLS -I$(MESHY_INC) -I$(MBEDTLS_SRC)/include -c $$f -o .cache/meshcore/$$(basename $$f .cpp).o || exit 1; done
	ar rcs $@ .cache/meshcore/*.o
test_meshcore: meshy/test_meshcore.cpp meshy/mc_vectors.h $(APP)/meshcore_node.h $(APP)/meshcore_public_channel.inc .cache/meshcore/libmeshcore.a .cache/mbedtls/libmbedcrypto.a
	$(CXX) -std=gnu++17 -O2 -Wall -Wextra -I$(APP) -I$(MESHY_INC) -I$(MBEDTLS_SRC)/include -o $@ meshy/test_meshcore.cpp .cache/meshcore/libmeshcore.a .cache/mbedtls/libmbedcrypto.a
# check runs them when they can be built
run-test-meshy:
	@if test -f "$(MBEDTLS_SRC)/library/aes.c"; then $(MAKE) --no-print-directory test_meshy test_meshcore && ./test_meshy && ./test_meshcore; \
	else echo "SKIPPED: test_meshy and test_meshcore (meshy) - no mbedTLS source at $(MBEDTLS_SRC); set IDF_PATH"; fi

# Regenerate meshy/mc_vectors.h from the specification author's pack
# (meshy/vectors/, kept as received; the script checks its sha256).
mc-vectors:
	$(PYTHON) meshy/gen_mc_vectors.py > meshy/mc_vectors.h.new
	mv meshy/mc_vectors.h.new meshy/mc_vectors.h

# Regenerate meshy/pkc_vectors.h (needs the Python 'cryptography' package;
# the output is reproducible, so this should change nothing).
pkc-vectors:
	@$(PYTHON) -c "import cryptography" 2>/dev/null || { echo "pkc-vectors needs the 'cryptography' package: $(PYTHON) -m pip install cryptography"; exit 1; }
	$(PYTHON) meshy/gen_pkc_vectors.py > meshy/pkc_vectors.h.new
	mv meshy/pkc_vectors.h.new meshy/pkc_vectors.h

test_tz: test_tz.c $(APP)/tz_lookup.c $(APP)/tz_lookup.h $(APP)/timezone_data.h
	$(CC) $(CFLAGS) -Wextra -Werror -I$(APP) -o $@ test_tz.c $(APP)/tz_lookup.c $(LDLIBS)

# The dongle code's decisions: the USB enumeration watch and the gain table
test_sdr_logic: test_sdr_logic.c $(APP)/sdr_logic.c $(APP)/sdr_logic.h
	$(CC) $(CFLAGS) -Wextra -Werror -I$(APP) -o $@ test_sdr_logic.c $(APP)/sdr_logic.c

# Touch gestures from the serial console (`ui tap`, `ui swipe`, ...)
test_ui_remote: test_ui_remote.c $(APP)/ui_remote.c $(APP)/ui_remote.h
	$(CC) $(CFLAGS) -Wextra -Werror -I$(APP) -o $@ test_ui_remote.c $(APP)/ui_remote.c

# Tasks that exist only while they have work (speaker, mic, haptics, ...)
test_ondemand: test_ondemand.c $(APP)/ondemand.h
	$(CC) $(CFLAGS) -Wextra -Werror -I$(APP) -o $@ test_ondemand.c

# Pure-C11 screen registry, navigation stack, and memory budget guard
test_ui_router: test_ui_router.c $(APP)/ui_router.c $(APP)/ui_router.h
	$(CC) $(CFLAGS) -Wextra -Werror -I$(APP) -o $@ test_ui_router.c $(APP)/ui_router.c

# Per-sprite LZ4 emoji flash pack, decompressor, and 64-slot LRU cache
test_emoji_pack: test_emoji_pack.c $(APP)/emoji_pack.c $(APP)/emoji_pack_data.c $(APP)/emoji_pack.h
	$(CC) $(CFLAGS) -Wextra -Werror -I$(APP) -o $@ test_emoji_pack.c $(APP)/emoji_pack.c $(APP)/emoji_pack_data.c

# The UI data model (plan S4a): seqlock and triple buffer, two threads
UI_MODEL_SRC := test_ui_model.c $(APP)/ui_model.c
UI_MODEL_DEP := $(UI_MODEL_SRC) $(APP)/ui_model.h $(APP)/ui_seqlock.h $(APP)/ui_tbuf.h
test_ui_model: $(UI_MODEL_DEP)
	$(CC) $(CFLAGS) -Wextra -Werror -I$(APP) -o $@ $(UI_MODEL_SRC) -lpthread
# ThreadSanitizer fails to start on kernels with the newer, wider address
# randomisation (some CI runners): run it with randomisation off.
TSAN_RUN := $(shell command -v setarch >/dev/null 2>&1 && echo "setarch $$(uname -m) -R")
test_ui_model_tsan: $(UI_MODEL_DEP)
	$(CC) -std=gnu17 -O1 -g -Wall -Wextra -Werror -fsanitize=thread -I$(APP) -o $@ $(UI_MODEL_SRC) -lpthread

# ADS-B list screen sorting & formatting on typed snapshots (plan S4b)
test_ui_adsb: test_ui_adsb.c $(APP)/ui_adsb_fmt.c $(APP)/ui_adsb_fmt.h $(APP)/adsb_fmt.c $(APP)/adsb_fmt.h $(APP)/ui_model.c $(APP)/ui_model.h $(APP)/ui_seqlock.h $(APP)/ui_tbuf.h
	$(CC) $(CFLAGS) -Wextra -Werror -I$(APP) -o $@ test_ui_adsb.c $(APP)/ui_adsb_fmt.c $(APP)/adsb_fmt.c $(APP)/ui_model.c $(LDLIBS)

# Meshy chat screen redraw-on-change-only & line formatting (plan S4d)
test_ui_meshy: test_ui_meshy.c $(APP)/ui_meshy_fmt.c $(APP)/ui_meshy_fmt.h $(APP)/ui_model.c $(APP)/ui_model.h $(APP)/ui_seqlock.h $(APP)/ui_tbuf.h
	$(CC) $(CFLAGS) -Wextra -Werror -I$(APP) -o $@ test_ui_meshy.c $(APP)/ui_meshy_fmt.c $(APP)/ui_model.c

# GOES HRIT app shell core, constellation/disk renderers, and model (plan G1)
test_ui_goes: test_ui_goes.c $(APP)/ui_goes_core.c $(APP)/ui_goes_core.h $(APP)/ui_model.c $(APP)/ui_model.h $(APP)/ui_seqlock.h $(APP)/ui_tbuf.h
	$(CC) $(CFLAGS) -Wextra -Werror -I$(APP) -o $@ test_ui_goes.c $(APP)/ui_goes_core.c $(APP)/ui_model.c $(LDLIBS)

# The developer `sdr` command's pure part: arguments, limits, and a
# recording through the real sample ring that keeps its timing across drops
test_sdr_dev: test_sdr_dev.c $(APP)/sdr_dev_core.c $(APP)/sdr_dev_core.h $(APP)/sample_ring.c $(APP)/sample_ring.h
	$(CC) $(CFLAGS) -Wextra -Werror -I$(APP) -o $@ test_sdr_dev.c $(APP)/sdr_dev_core.c $(APP)/sample_ring.c -lm

# The HackRF receive backend's pure part: IDs, receive-only modes, request
# payloads, sample rate and filter, the gain split, the sample conversion
test_hackrf: test_hackrf.c $(APP)/hackrf_proto.c $(APP)/hackrf_proto.h
	$(CC) $(CFLAGS) -Wextra -Werror -I$(APP) -o $@ test_hackrf.c $(APP)/hackrf_proto.c

# CCSDS 131.0-B dual-basis RS(255,223) I=4 outer FEC (GOES HRIT / LRPT)
test_rs_ccsds: goes/test_rs_ccsds.c $(APP)/ccsds_rs.c $(APP)/ccsds_rs.h
	$(CC) $(CFLAGS) -Wextra -Werror -I$(APP) -o $@ goes/test_rs_ccsds.c $(APP)/ccsds_rs.c

# CCSDS 131.0-B CADU frame synchronizer, PN derandomizer, and NRZ-M codec
test_cadu_sync: goes/test_cadu_sync.c $(APP)/ccsds_cadu.c $(APP)/ccsds_cadu.h $(APP)/ccsds_rs.c $(APP)/ccsds_rs.h
	$(CC) $(CFLAGS) -Wextra -Werror -I$(APP) -o $@ goes/test_cadu_sync.c $(APP)/ccsds_cadu.c $(APP)/ccsds_rs.c

sim_device: link/sim_device.c $(APP)/console_link.c $(APP)/console_link.h
	$(CC) $(CFLAGS) -Wextra -I$(APP) -o $@ link/sim_device.c $(APP)/console_link.c

CJSON := $(IDF_PATH)/components/json/cJSON
old_batch_size: feeder/old_batch_size.c $(APP)/mqtt_batch.c $(APP)/mqtt_batch.h
	@test -n "$(IDF_PATH)" || { echo "STOP: IDF_PATH is not set. Use: make old_batch_size IDF_PATH=/path/to/esp-idf"; exit 1; }
	@test -f "$(CJSON)/cJSON.c" || { echo "STOP: $(CJSON)/cJSON.c not found - IDF_PATH must point at an ESP-IDF v5.4.1 checkout"; exit 1; }
	$(CC) $(CFLAGS) -I$(APP) -I$(CJSON) -o $@ feeder/old_batch_size.c $(APP)/mqtt_batch.c $(CJSON)/cJSON.c $(LDLIBS)

check: all
	$(PYTHON) gen_syndrome_tables.py /tmp/mode_s_syndromes.check.h
	cmp /tmp/mode_s_syndromes.check.h $(APP)/mode_s_syndromes.h
	./test_fix_c
	./test_fields
	$(PYTHON) check_stream.py
	$(PYTHON) feeder/check_feeder.py ./test_batch
	./test_ring
	sh gain/check_gain.sh
	./test_fmt
	./test_link
	./test_wifi_sup
	./test_dm_picker
	./test_tz
	./test_sdr_logic
	./test_ui_remote
	./test_ondemand
	./test_ui_router
	./test_emoji_pack
	./test_sdr_dev
	./test_hackrf
	./test_rs_ccsds
	./test_cadu_sync
	./test_ui_model
	$(TSAN_RUN) ./test_ui_model_tsan
	./test_ui_adsb
	./test_ui_meshy
	./test_ui_goes
	$(MAKE) --no-print-directory run-test-meshy
	@if command -v node >/dev/null 2>&1; then node link/check_page_inject.js; \
	 elif command -v gjs >/dev/null 2>&1; then gjs link/check_page_inject.js; \
	 else echo "SKIPPED: link/check_page_inject.js (the web app against lines a Meshtastic sender can cause) - neither node nor gjs is installed"; fi
	$(PYTHON) link/check_fastlog.py
	@if command -v node >/dev/null 2>&1; then node link/check_page_flash.js && node link/check_page.js; \
	 else echo "SKIPPED: link/check_page_flash.js and link/check_page.js (the web app's own code) - node 18 or later is not installed"; fi

check-quick: all
	$(PYTHON) gen_syndrome_tables.py /tmp/mode_s_syndromes.check.h
	cmp /tmp/mode_s_syndromes.check.h $(APP)/mode_s_syndromes.h
	./test_fix_c
	./test_fields
	$(PYTHON) check_stream.py
	$(PYTHON) feeder/check_feeder.py ./test_batch
	./test_ring
	sh gain/check_gain.sh
	./test_fmt
	./test_link
	./test_wifi_sup
	./test_dm_picker
	./test_tz
	./test_sdr_logic
	./test_ui_remote
	./test_ondemand
	./test_ui_router
	./test_emoji_pack
	./test_sdr_dev
	./test_hackrf
	./test_rs_ccsds
	./test_cadu_sync
	./test_ui_model
	$(TSAN_RUN) ./test_ui_model_tsan
	./test_ui_adsb
	./test_ui_meshy
	./test_ui_goes
	$(MAKE) --no-print-directory run-test-meshy
	@if command -v node >/dev/null 2>&1; then node link/check_page_inject.js; \
	 elif command -v gjs >/dev/null 2>&1; then gjs link/check_page_inject.js; \
	 else echo "SKIPPED: link/check_page_inject.js (the web app against lines a Meshtastic sender can cause) - neither node nor gjs is installed"; fi
	@if command -v node >/dev/null 2>&1; then ONLY=1,2,3,4,5,6,10,11 node link/check_page_flash.js; \
	 else echo "SKIPPED: link/check_page_flash.js (the web app's flashing code) - node 18 or later is not installed"; fi

bench: all
	$(PYTHON) bench_fix.py

# The esptool-js bundle the web app loads from unpkg.com, for link/check_page_flash.js.
# Not in the repository: fetched from the npm registry, checked against a pinned sha256.
ESPTOOL_JS_VERSION := 0.5.4
ESPTOOL_JS_SHA256  := 2a896d5e520ea9b6ea9900223c2460df797c3b2287f441daa4e50168a50b17e6
ESPTOOL_JS_DIR     := .cache/esptool-js-$(ESPTOOL_JS_VERSION)
esptool-js:
	@command -v npm >/dev/null 2>&1 || { echo "esptool-js: npm is not installed (it comes with Node.js: https://nodejs.org, or your distribution's nodejs/npm packages)"; exit 1; }
	@command -v sha256sum >/dev/null 2>&1 || { echo "esptool-js: sha256sum is not installed (coreutils)"; exit 1; }
	@mkdir -p $(ESPTOOL_JS_DIR) && cd $(ESPTOOL_JS_DIR) && rm -rf package && \
	 npm pack --silent esptool-js@$(ESPTOOL_JS_VERSION) >/dev/null && tar -xzf esptool-js-$(ESPTOOL_JS_VERSION).tgz && \
	 echo "$(ESPTOOL_JS_SHA256)  package/bundle.js" | sha256sum -c --quiet - && \
	 echo "esptool-js $(ESPTOOL_JS_VERSION): harness/$(ESPTOOL_JS_DIR)/package/bundle.js, sha256 as pinned"

# What page/browser_profile.js needs besides a Chrome or Chromium: the driver and
# local copies of the libraries the web app loads from CDNs. Not in the repository.
page-deps:
	@command -v npm >/dev/null 2>&1 || { echo "page-deps: npm is not installed (it comes with Node.js: https://nodejs.org, or your distribution's nodejs/npm packages)"; exit 1; }
	@mkdir -p .cache/web && npm install --silent --no-audit --no-fund --prefix .cache/web puppeteer-core leaflet@1.9.4 three@0.128.0 mqtt@5.3.0 && \
	 echo "page-deps: harness/.cache/web/node_modules (puppeteer-core, leaflet 1.9.4, three 0.128.0, mqtt 5.3.0)"

# The web app under a made-up device log: its own JavaScript in Node, then the
# whole page in a headless Chrome (needs page-deps and a Chrome; says so if not there)
page-profile:
	@command -v node >/dev/null 2>&1 || { echo "page-profile: node 18 or later is not installed"; exit 1; }
	node page/profile_page.js
	node page/browser_profile.js

clean:
	rm -f $(BINS) test_meshy test_meshcore old_batch_size *.so

.PHONY: all check check-quick bench clean esptool-js page-deps page-profile pkc-vectors mc-vectors run-test-meshy
