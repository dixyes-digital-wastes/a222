// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef A222_SELFTEST_LOGIC_H
#define A222_SELFTEST_LOGIC_H

// Pure C logic for HNS3 v2 port LED identify (0xB000) hold refcounting and
// offline loopback self-test helpers (SSU 0x1033, Copper MDIO BMCR, supported
// mode planning, and 142-byte Ethernet test frame encode/verify). Compiles
// cleanly under both WDK kernel mode and host C11 (Linux GCC / Windows MSVC).

#if defined(_KERNEL_MODE) || defined(_NTDDK_)
#ifndef A222_BOOL_DEFINED
#define A222_BOOL_DEFINED
typedef UINT8   uint8_t;
typedef UINT16  uint16_t;
typedef UINT32  uint32_t;
typedef UINT64  uint64_t;
typedef INT16   int16_t;
typedef INT32   int32_t;
typedef uint8_t A222Bool;
#define A222_TRUE  ((A222Bool)1u)
#define A222_FALSE ((A222Bool)0u)
#define A222_MEMCPY(dst, src, len) RtlCopyMemory((dst), (src), (len))
#define A222_MEMZERO(dst, len)     RtlZeroMemory((dst), (len))
#endif
#else
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#ifndef A222_BOOL_DEFINED
#define A222_BOOL_DEFINED
typedef uint8_t A222Bool;
#define A222_TRUE  ((A222Bool)1u)
#define A222_FALSE ((A222Bool)0u)
#define A222_MEMCPY(dst, src, len) memcpy((dst), (src), (len))
#define A222_MEMZERO(dst, len)     memset((dst), 0, (len))
#endif
#endif

// Firmware command opcodes & field constants
#ifndef A222_OPC_LED_STATUS_CFG
#define A222_OPC_LED_STATUS_CFG        0xB000u
#endif
#define A222_LED_OFF                   0u
#define A222_LED_ON                    1u

#ifndef A222_OPC_MAC_VLAN_SWITCH_PARAM
#define A222_OPC_MAC_VLAN_SWITCH_PARAM 0x1033u
#endif
#define A222_SWITCH_ALW_LPBK_BIT       0x02u
#define A222_SWITCH_ALW_LPBK_MASK      0xFDu

// Common loopback (0x0315) mask & completion result bits
#define A222_LB_MASK_SERDES_SERIAL     0x01u
#define A222_LB_MASK_SERDES_PARALLEL   0x04u
#define A222_LB_RESULT_DONE_BIT        0x01u
#define A222_LB_RESULT_SUCCESS_BIT     0x02u

// IEEE 802.3 Clause-22 MDIO BMCR register bits for copper PHY loopback
#define A222_MDIO_BMCR_SPEED1000       0x0040u
#define A222_MDIO_BMCR_FULLDPLX        0x0100u
#define A222_MDIO_BMCR_ANRESTART       0x0200u
#define A222_MDIO_BMCR_ISOLATE         0x0400u
#define A222_MDIO_BMCR_PDOWN           0x0800u
#define A222_MDIO_BMCR_ANENABLE        0x1000u
#define A222_MDIO_BMCR_SPEED100        0x2000u
#define A222_MDIO_BMCR_LOOPBACK        0x4000u
#define A222_MDIO_BMCR_RESET           0x8000u

// Loopback test Ethernet frame geometry (14B L2 header + 128B 0x00..0x7F payload)
#define A222_SELFTEST_ETH_HDR_LEN      14u
#define A222_SELFTEST_PAYLOAD_LEN      128u
#define A222_SELFTEST_FRAME_LEN        142u
#define A222_SELFTEST_ETHERTYPE        0x0806u

// Minimum valid HNS3 v2 TQP ring descriptor count (multiple of 8, >= 72)
#define A222_SELFTEST_RING_BD_NUM      72u

// Loopback self-test mode bitmasks and dense indices
#define A222_SELFTEST_MODE_APP             1u
#define A222_SELFTEST_MODE_SERDES_SERIAL   2u
#define A222_SELFTEST_MODE_SERDES_PARALLEL 4u
#define A222_SELFTEST_MODE_PHY             8u
#define A222_SELFTEST_MODE_ALL_MASK        0x0Fu
#define A222_SELFTEST_MODE_COUNT           4u

#define A222_SELFTEST_IDX_APP              0u
#define A222_SELFTEST_IDX_SERDES_SERIAL    1u
#define A222_SELFTEST_IDX_SERDES_PARALLEL  2u
#define A222_SELFTEST_IDX_PHY              3u

#define A222_SELFTEST_MEDIA_FIBER      1u
#define A222_SELFTEST_MEDIA_COPPER     2u

// ---------- Port LED Identify Hold Refcount State Machine ----------

typedef struct _A222LedHoldState {
    uint32_t ActiveHolds;
    uint32_t Generation;
} A222LedHoldState;

typedef struct _A222LedHandleState {
    A222Bool Holding;
    uint8_t Reserved[3];
    uint32_t Generation;
} A222LedHandleState;

static inline uint32_t A222LedNextGeneration(uint32_t curGen) {
    uint32_t next = curGen + 1u;
    return (next == 0u) ? 1u : next;
}

static inline void A222LedStateInit(A222LedHoldState *state) {
    if (state == NULL) {
        return;
    }
    state->ActiveHolds = 0u;
    state->Generation = 1u;
}

static inline void A222LedHandleInit(A222LedHandleState *handle) {
    if (handle == NULL) {
        return;
    }
    handle->Holding = A222_FALSE;
    handle->Reserved[0] = 0u;
    handle->Reserved[1] = 0u;
    handle->Reserved[2] = 0u;
    handle->Generation = 0u;
}

// Acquire an LED identify hold for a file handle.
// - Idempotent if this handle already holds in the current generation.
// - Sets *outNeedHwOn = 1 on the 0 -> 1 active hold transition.
// - Returns A222_FALSE on invalid parameters or refcount saturation.
static inline A222Bool A222LedBeginHold(
    A222LedHoldState *state,
    A222LedHandleState *handle,
    uint8_t *outNeedHwOn
) {
    uint32_t prevHolds;

    if (outNeedHwOn != NULL) {
        *outNeedHwOn = 0u;
    }
    if (state == NULL || handle == NULL || outNeedHwOn == NULL) {
        return A222_FALSE;
    }

    if (state->Generation == 0u) {
        state->Generation = 1u;
    }

    if (handle->Holding && handle->Generation == state->Generation) {
        return A222_TRUE;
    }
    if (handle->Holding && handle->Generation != state->Generation) {
        handle->Holding = A222_FALSE;
        handle->Generation = 0u;
    }

    if (state->ActiveHolds == 0xFFFFFFFFu) {
        return A222_FALSE;
    }

    prevHolds = state->ActiveHolds;
    state->ActiveHolds++;
    handle->Holding = A222_TRUE;
    handle->Generation = state->Generation;

    if (prevHolds == 0u) {
        *outNeedHwOn = 1u;
    }
    return A222_TRUE;
}

// Roll back a hold acquired by A222LedBeginHold if the 0xB000 ON command fails
// or returns NOT_SUPPORTED.
static inline void A222LedRollbackHold(
    A222LedHoldState *state,
    A222LedHandleState *handle
) {
    A222Bool sameGen;

    if (state == NULL || handle == NULL || !handle->Holding) {
        return;
    }

    sameGen = (handle->Generation == state->Generation) ? A222_TRUE : A222_FALSE;
    handle->Holding = A222_FALSE;
    handle->Generation = 0u;

    if (sameGen && state->ActiveHolds > 0u) {
        state->ActiveHolds--;
    }
}

// Release an LED identify hold (called on explicit OFF IOCTL and EvtFileCleanup).
// Sets *outNeedHwOff = 1 on the 1 -> 0 active hold transition.
static inline void A222LedReleaseHold(
    A222LedHoldState *state,
    A222LedHandleState *handle,
    uint8_t *outNeedHwOff
) {
    A222Bool sameGen;

    if (outNeedHwOff != NULL) {
        *outNeedHwOff = 0u;
    }
    if (state == NULL || handle == NULL || outNeedHwOff == NULL) {
        return;
    }
    if (!handle->Holding) {
        return;
    }

    sameGen = (handle->Generation == state->Generation) ? A222_TRUE : A222_FALSE;
    handle->Holding = A222_FALSE;
    handle->Generation = 0u;

    if (!sameGen) {
        return;
    }

    if (state->ActiveHolds > 0u) {
        state->ActiveHolds--;
    }
    if (state->ActiveHolds == 0u) {
        *outNeedHwOff = 1u;
    }
}

// Force-clear all LED holds on D0Exit / ReleaseHardware and advance generation
// so late cleanup of stale handles cannot underflow future generations.
static inline void A222LedResetOnTeardown(
    A222LedHoldState *state,
    uint8_t *outNeedHwOff
) {
    if (outNeedHwOff != NULL) {
        *outNeedHwOff = 0u;
    }
    if (state == NULL || outNeedHwOff == NULL) {
        return;
    }

    if (state->ActiveHolds > 0u) {
        *outNeedHwOff = 1u;
    }
    state->ActiveHolds = 0u;
    state->Generation = A222LedNextGeneration(state->Generation);
}

// ---------- Firmware Command Payload & PHY Register Helpers ----------

// Encode 0xB000 (LED_STATUS_CFG) 24-byte command payload:
// bytes [0..2] = 0, byte [3] = locate_led_config (0=OFF, 1=ON), bytes [4..23] = 0.
static inline void A222BuildLedStatusCmd(
    uint8_t ledOn,
    uint32_t outData[6]
) {
    uint8_t *raw;

    if (outData == NULL) {
        return;
    }

    A222_MEMZERO(outData, 6u * sizeof(uint32_t));
    raw = (uint8_t *)outData;
    raw[3] = (ledOn != 0u) ? (uint8_t)A222_LED_ON : (uint8_t)A222_LED_OFF;
}

// RMW helper for 0x1033 (MAC_VLAN_SWITCH_PARAM) switch_param byte:
// toggles BIT(1) (ALW_LPBK) while preserving all other switch parameter bits.
static inline uint8_t A222PatchSsuLoopbackParam(
    uint8_t curParam,
    uint8_t allowSsuLpbk
) {
    uint8_t masked = (uint8_t)(curParam & (uint8_t)A222_SWITCH_ALW_LPBK_MASK);

    if (allowSsuLpbk != 0u) {
        return (uint8_t)(masked | (uint8_t)A222_SWITCH_ALW_LPBK_BIT);
    }
    return masked;
}

// RMW helper for IEEE 802.3 Clause-22 MDIO BMCR loopback control (RTL8211F / genphy):
// - When enabling: clears ANENABLE, ANRESTART, PDOWN, ISOLATE, RESET, SPEED100,
//   and sets LOOPBACK (0x4000) | SPEED1000 (0x0040) | FULLDPLX (0x0100) so digital
//   loopback brings up a 1000M Full link cleanly even without an external cable.
// - When disabling: clears LOOPBACK (0x4000) while preserving all other bits.
static inline uint16_t A222PatchBmcrLoopback(
    uint16_t curBmcr,
    uint8_t enable
) {
    if (enable != 0u) {
        uint16_t clearMask = (uint16_t)(
            A222_MDIO_BMCR_RESET |
            A222_MDIO_BMCR_ANENABLE |
            A222_MDIO_BMCR_PDOWN |
            A222_MDIO_BMCR_ISOLATE |
            A222_MDIO_BMCR_ANRESTART |
            A222_MDIO_BMCR_SPEED100
        );
        uint16_t setMask = (uint16_t)(
            A222_MDIO_BMCR_LOOPBACK |
            A222_MDIO_BMCR_SPEED1000 |
            A222_MDIO_BMCR_FULLDPLX
        );
        return (uint16_t)((curBmcr & (uint16_t)(0xFFFFu ^ clearMask)) | setMask);
    }
    return (uint16_t)(curBmcr & (uint16_t)(0xFFFFu ^ A222_MDIO_BMCR_LOOPBACK));
}

// Return bitmask of loopback self-test modes supported for this port's media.
static inline uint32_t A222SelftestSupportedModes(
    uint8_t mediaType,
    uint8_t hasCopperPhy
) {
    uint32_t mask = A222_SELFTEST_MODE_APP;

    if (mediaType == A222_SELFTEST_MEDIA_FIBER) {
        mask |= (A222_SELFTEST_MODE_SERDES_SERIAL |
                 A222_SELFTEST_MODE_SERDES_PARALLEL);
    } else if (mediaType == A222_SELFTEST_MEDIA_COPPER && hasCopperPhy != 0u) {
        mask |= A222_SELFTEST_MODE_PHY;
    }
    return mask;
}

// ---------- 142-Byte Loopback Test Frame Builder & Verifier ----------

// Build a 142-byte Ethernet loopback test frame:
// - Bytes [0..5]   : DMAC = hostMac
// - Bytes [6..11]  : SMAC = 00:00:00:00:00:00
// - Bytes [12..13] : EtherType = 0x0806 (big-endian)
// - Bytes [14..141]: 128-byte ramp 0x00..0x7F
static inline A222Bool A222SelftestBuildFrame(
    const uint8_t hostMac[6],
    uint8_t *buf,
    uint32_t bufLen
) {
    uint32_t idx;

    if (hostMac == NULL || buf == NULL || bufLen < A222_SELFTEST_FRAME_LEN) {
        return A222_FALSE;
    }

    A222_MEMCPY(buf, hostMac, 6u);
    A222_MEMZERO(buf + 6u, 6u);
    buf[12] = (uint8_t)((A222_SELFTEST_ETHERTYPE >> 8) & 0xFFu);
    buf[13] = (uint8_t)(A222_SELFTEST_ETHERTYPE & 0xFFu);

    for (idx = 0u; idx < A222_SELFTEST_PAYLOAD_LEN; idx++) {
        buf[A222_SELFTEST_ETH_HDR_LEN + idx] = (uint8_t)(idx & 0xFFu);
    }
    return A222_TRUE;
}

// Verify a received loopback test frame. Allows rxLen >= 142 (e.g. 146 with FCS)
// and validates exact DMAC, zero SMAC, EtherType 0x0806, and all 128 payload bytes.
static inline A222Bool A222SelftestVerifyFrame(
    const uint8_t hostMac[6],
    const uint8_t *rxBuf,
    uint32_t rxLen
) {
    uint32_t idx;

    if (hostMac == NULL || rxBuf == NULL || rxLen < A222_SELFTEST_FRAME_LEN) {
        return A222_FALSE;
    }

    for (idx = 0u; idx < 6u; idx++) {
        if (rxBuf[idx] != hostMac[idx]) {
            return A222_FALSE;
        }
        if (rxBuf[6u + idx] != 0u) {
            return A222_FALSE;
        }
    }

    if (rxBuf[12] != (uint8_t)((A222_SELFTEST_ETHERTYPE >> 8) & 0xFFu) ||
        rxBuf[13] != (uint8_t)(A222_SELFTEST_ETHERTYPE & 0xFFu)) {
        return A222_FALSE;
    }

    for (idx = 0u; idx < A222_SELFTEST_PAYLOAD_LEN; idx++) {
        if (rxBuf[A222_SELFTEST_ETH_HDR_LEN + idx] != (uint8_t)(idx & 0xFFu)) {
            return A222_FALSE;
        }
    }
    return A222_TRUE;
}

#endif /* A222_SELFTEST_LOGIC_H */
