// SPDX-License-Identifier: BSD-3-Clause
//
// meshy_config.h — radio configuration: presets, regions, roles, constants.
//
// This header is part of meshy, a header-only library implementing
// the wire-compatible subset of Meshtastic needed to participate as a CLIENT
// (or CLIENT_MUTE / ROUTER_LATE) on a sub-GHz mesh.
//
// Symbols whose values affect on-air interop are marked NORMATIVE in the spec.
// The tables below are the wire-locked values that other nodes will expect.

#ifndef MESHY_CONFIG_H
#define MESHY_CONFIG_H

#include <cstdint>
#include <cstddef>

// ---------- Deprecation marker -------------------------------------------------
//
// Public symbols that have a replacement are tagged MESHY_DEPRECATED("...").
// The message names the replacement, so the compiler warning doubles as a
// migration hint. docs/MIGRATION.md lists every deprecated symbol.
//
// Define MESHY_NO_DEPRECATION_WARNINGS before including any meshy header to
// silence the warnings, for example while a -Werror build is being migrated.
#ifndef MESHY_DEPRECATED
  #ifdef MESHY_NO_DEPRECATION_WARNINGS
    #define MESHY_DEPRECATED(msg)
  #else
    #define MESHY_DEPRECATED(msg) [[deprecated(msg)]]
  #endif
#endif

// ---------- Modem presets -----------------------------------------------------

enum MeshModemPreset : uint8_t {
    MODEM_LONG_FAST     = 0,
    MODEM_LONG_SLOW     = 1,
    MODEM_LONG_MODERATE = 2,
    MODEM_LONG_TURBO    = 3,
    MODEM_MEDIUM_FAST   = 4,
    MODEM_MEDIUM_SLOW   = 5,
    MODEM_SHORT_FAST    = 6,
    MODEM_SHORT_SLOW    = 7,
    MODEM_SHORT_TURBO   = 8,
    MODEM_PRESET_COUNT  = 9,
};

struct ModemParams {
    float   bw_khz;
    uint8_t sf;
    uint8_t cr;   // denominator of 4/cr (5..8)
};

namespace meshy_detail {

// Order MUST match the MeshModemPreset enum (indexed by the enum value).
static constexpr ModemParams kPresetTable[MODEM_PRESET_COUNT] = {
    /* LONG_FAST     */ { 250.0f, 11, 5 },
    /* LONG_SLOW     */ { 125.0f, 12, 8 },
    /* LONG_MODERATE */ { 125.0f, 11, 8 },
    /* LONG_TURBO    */ { 500.0f, 11, 8 },
    /* MEDIUM_FAST   */ { 250.0f,  9, 5 },
    /* MEDIUM_SLOW   */ { 250.0f, 10, 5 },
    /* SHORT_FAST    */ { 250.0f,  7, 5 },
    /* SHORT_SLOW    */ { 250.0f,  8, 5 },
    /* SHORT_TURBO   */ { 500.0f,  7, 5 },
};

// Canonical preset names. Used as DJB2 input, so they are wire-relevant —
// a typo here puts default channels on the wrong frequency.
//
// Note: LONG_MODERATE is "LongMod", not "LongModerate". Spec calls this out.
static constexpr const char* kPresetNames[MODEM_PRESET_COUNT] = {
    "LongFast",
    "LongSlow",
    "LongMod",
    "LongTurbo",
    "MediumFast",
    "MediumSlow",
    "ShortFast",
    "ShortSlow",
    "ShortTurbo",
};

} // namespace meshy_detail

static inline ModemParams meshPresetParams(MeshModemPreset p) {
    if (p >= MODEM_PRESET_COUNT) p = MODEM_LONG_FAST;
    return meshy_detail::kPresetTable[p];
}

static inline const char* meshPresetName(MeshModemPreset p) {
    if (p >= MODEM_PRESET_COUNT) p = MODEM_LONG_FAST;
    return meshy_detail::kPresetNames[p];
}

// ---------- Regions -----------------------------------------------------------

enum MeshRegion : uint8_t {
    REGION_US       = 0,
    REGION_EU_433   = 1,
    REGION_EU_868   = 2,
    REGION_CN       = 3,
    REGION_JP       = 4,
    REGION_ANZ      = 5,
    REGION_ANZ_433  = 6,
    REGION_KR       = 7,
    REGION_TW       = 8,
    REGION_IN       = 9,
    REGION_NZ_865   = 10,
    REGION_TH       = 11,
    REGION_RU       = 12,
    REGION_UNSET    = 13,
    REGION_COUNT    = 14,
};

struct RegionDef {
    MeshRegion  region;
    float       freq_start;   // MHz
    float       freq_end;     // MHz
    uint8_t     duty_cycle;   // percent (100 = unrestricted)
    uint8_t     power_limit;  // dBm
    const char *name;
};

// Indexed by enum. UNSET is the last slot and the lookup-failure target.
static constexpr RegionDef MESH_REGIONS[REGION_COUNT] = {
    { REGION_US,       902.0f,  928.0f,  100, 30, "US"     },
    { REGION_EU_433,   433.0f,  434.0f,   10, 10, "EU_433" },
    { REGION_EU_868,   869.4f,  869.65f,  10, 27, "EU_868" },
    { REGION_CN,       470.0f,  510.0f,  100, 19, "CN"     },
    { REGION_JP,       920.5f,  923.5f,  100, 13, "JP"     },
    { REGION_ANZ,      915.0f,  928.0f,  100, 30, "ANZ"    },
    { REGION_ANZ_433,  433.05f, 434.79f, 100, 14, "ANZ433" },
    { REGION_KR,       920.0f,  923.0f,  100, 23, "KR"     },
    { REGION_TW,       920.0f,  925.0f,  100, 27, "TW"     },
    { REGION_IN,       865.0f,  867.0f,  100, 30, "IN"     },
    { REGION_NZ_865,   864.0f,  868.0f,  100, 36, "NZ_865" },
    { REGION_TH,       920.0f,  925.0f,  100, 16, "TH"     },
    { REGION_RU,       868.7f,  869.2f,  100, 20, "RU"     },
    { REGION_UNSET,    902.0f,  928.0f,  100, 30, "UNSET"  },
};

static inline const RegionDef* meshGetRegion(MeshRegion r) {
    if (r >= REGION_COUNT) {
        return &MESH_REGIONS[REGION_UNSET];
    }
    return &MESH_REGIONS[r];
}

// ---------- TX power resolution ----------------------------------------------
//
// Caller passes the desired TX power in dBm. Default-arg value 0 is a
// sentinel meaning "use the region's power_limit." Values higher than the
// region cap are also clamped down. If the region itself has no cap (0),
// fall back to 17 dBm hardware default.
//
// Exposed publicly so the test runner can drive it; internally used by
// meshBuildRadioConfig and MeshSession::radioConfig.
static inline int8_t meshResolveTxPower(int8_t caller_tx_power, const RegionDef* region) {
    int8_t resolved = caller_tx_power;
    int8_t cap = region ? (int8_t)region->power_limit : 0;
    if (resolved == 0 || resolved > cap) {
        resolved = cap;
    }
    if (resolved == 0) {
        resolved = 17;
    }
    return resolved;
}

// ---------- Roles -------------------------------------------------------------

enum MeshRole : uint8_t {
    ROLE_CLIENT      = 0,
    ROLE_CLIENT_MUTE = 1,
    ROLE_ROUTER_LATE = 2,
};

// ---------- Wire / radio constants -------------------------------------------

constexpr uint8_t  MESH_SYNC_WORD       = 0x2B;
constexpr uint16_t MESH_PREAMBLE_LENGTH = 16;
constexpr uint8_t  MESH_HOP_MAX         = 7;     // 3-bit field maximum
constexpr uint8_t  MESH_HOP_RELIABLE    = 3;     // default initial hop_limit
constexpr uint16_t MESH_MAX_PAYLOAD     = 255;   // total LoRa frame bytes
constexpr uint8_t  MESH_HEADER_LEN      = 16;    // size of MeshPacketHeader
constexpr uint8_t  MESH_CW_MIN          = 3;     // contention window low
constexpr uint8_t  MESH_CW_MAX          = 8;     // contention window high
constexpr uint8_t  MESH_NUM_SYM_CAD     = 2;     // SX126x CAD symbol count

#endif // MESHY_CONFIG_H
