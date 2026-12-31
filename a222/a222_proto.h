#ifndef A222_PROTO_H
#define A222_PROTO_H

#ifdef _KERNEL_MODE
/* WDK kernel mode provides fixed-width types and Rtl* memory helpers via <ntddk.h>;
 * avoid MSVC user-mode <stdint.h>/<stdbool.h> which pull in vcruntime.h and conflict
 * with km/crt/crtdefs.h. */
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

#include "a222_sfp.h"

#ifndef A222_CMQ_DESC_NUM
#define A222_CMQ_DESC_NUM 1024
#endif

#ifndef A222_CMD_FLAG_NEXT
#define A222_CMD_FLAG_NEXT (1 << 2)
#endif

#ifndef A222_MAC_SPEED_1G_BIT
#define A222_MAC_SPEED_1G_BIT          (1 << 0)
#endif
#ifndef A222_MAC_SPEED_10G_BIT
#define A222_MAC_SPEED_10G_BIT         (1 << 1)
#endif
#ifndef A222_MAC_SPEED_25G_BIT
#define A222_MAC_SPEED_25G_BIT         (1 << 2)
#endif
#ifndef A222_MAC_SPEED_50G_R2_BIT
#define A222_MAC_SPEED_50G_R2_BIT      (1 << 3)
#endif
#ifndef A222_MAC_SPEED_100G_R4_BIT
#define A222_MAC_SPEED_100G_R4_BIT     (1 << 4)
#endif
#ifndef A222_MAC_SPEED_40G_BIT
#define A222_MAC_SPEED_40G_BIT         (1 << 5)
#endif
#ifndef A222_MAC_SPEED_100M_BIT
#define A222_MAC_SPEED_100M_BIT        (1 << 6)
#endif
#ifndef A222_MAC_SPEED_10M_BIT
#define A222_MAC_SPEED_10M_BIT         (1 << 7)
#endif
#ifndef A222_MAC_SPEED_200G_R4_EXT_BIT
#define A222_MAC_SPEED_200G_R4_EXT_BIT (1 << 8)
#endif
#ifndef A222_MAC_SPEED_50G_R1_BIT
#define A222_MAC_SPEED_50G_R1_BIT      (1 << 9)
#endif
#ifndef A222_MAC_SPEED_100G_R2_BIT
#define A222_MAC_SPEED_100G_R2_BIT     (1 << 10)
#endif
#ifndef A222_MAC_SPEED_200G_R4_BIT
#define A222_MAC_SPEED_200G_R4_BIT     (1 << 11)
#endif

#pragma pack(push, 1)

typedef struct A222ProtoCmdDesc {
    uint16_t opcode;
    uint16_t flags;
    uint16_t ret;
    uint16_t reserved;
    uint32_t data[6];
} A222ProtoCmdDesc;

typedef struct A222CfgParamRaw {
    uint8_t vmdqVportNum;
    uint8_t tcCount;
    uint16_t tqpDescNum;
    uint8_t phyAddress;
    uint8_t mediaType;
    uint16_t rxBufSize;
    uint8_t macAddr[6];
    uint8_t defaultSpeed;
    uint8_t vfRssSizeMax;
    uint32_t numaNodeMap;
    uint8_t speedAbility;
    uint8_t vlanAndExtSpeed;
    uint16_t umvSpace;
    uint16_t pfRssAndTxSpare;
    uint16_t reserved1;
    uint32_t reserved2;
} A222CfgParamRaw;

#pragma pack(pop)

A222_STATIC_ASSERT(sizeof(A222ProtoCmdDesc) == 32, "A222ProtoCmdDesc must be 32 bytes");
A222_STATIC_ASSERT(sizeof(A222CfgParamRaw) == 32, "A222CfgParamRaw must be 32 bytes");

typedef struct A222ParsedCfg {
    uint8_t MacAddr[6];
    uint32_t NumaNodeMap;
    uint32_t VfRssSizeMax;
    uint32_t PfRssSizeMax;
    uint32_t TxSpareBufSize;
    uint16_t TqpDescNum;
    uint16_t RxBufSize;
    uint16_t UmvSpace;
    uint16_t SpeedAbility;
    uint8_t TcCount;
    uint8_t PhyAddress;
    uint8_t DefaultSpeed;
    uint8_t MediaType;
    uint8_t VlanFilteringCap;
} A222ParsedCfg;

/* ---------- Command Send Queue (CSQ) helpers ---------- */

static inline uint16_t A222CsqNextIndex(
    uint16_t cur,
    uint16_t count,
    uint16_t ringSize
) {
    if (ringSize == 0u) {
        return 0u;
    }
    return (uint16_t)(((uint32_t)cur + (uint32_t)count) % (uint32_t)ringSize);
}

static inline A222Bool A222CsqCopyIn(
    A222ProtoCmdDesc *ring,
    uint16_t ringSize,
    uint16_t start,
    const A222ProtoCmdDesc *src,
    uint16_t count,
    uint16_t *newNtu
) {
    uint32_t tailSpace;

    if (ring == NULL || src == NULL || newNtu == NULL ||
        ringSize == 0u || start >= ringSize ||
        count == 0u || count > ringSize) {
        return A222_FALSE;
    }

    tailSpace = (uint32_t)ringSize - (uint32_t)start;
    if ((uint32_t)count <= tailSpace) {
        A222_MEMCPY(&ring[start], src, (size_t)count * sizeof(A222ProtoCmdDesc));
    } else {
        uint32_t secondChunk = (uint32_t)count - tailSpace;
        A222_MEMCPY(&ring[start], src, (size_t)tailSpace * sizeof(A222ProtoCmdDesc));
        A222_MEMCPY(&ring[0], &src[tailSpace], (size_t)secondChunk * sizeof(A222ProtoCmdDesc));
    }

    *newNtu = A222CsqNextIndex(start, count, ringSize);
    return A222_TRUE;
}

static inline A222Bool A222CsqCopyOut(
    const A222ProtoCmdDesc *ring,
    uint16_t ringSize,
    uint16_t start,
    A222ProtoCmdDesc *dst,
    uint16_t count
) {
    uint32_t tailSpace;

    if (ring == NULL || dst == NULL ||
        ringSize == 0u || start >= ringSize ||
        count == 0u || count > ringSize) {
        return A222_FALSE;
    }

    tailSpace = (uint32_t)ringSize - (uint32_t)start;
    if ((uint32_t)count <= tailSpace) {
        A222_MEMCPY(dst, &ring[start], (size_t)count * sizeof(A222ProtoCmdDesc));
    } else {
        uint32_t secondChunk = (uint32_t)count - tailSpace;
        A222_MEMCPY(dst, &ring[start], (size_t)tailSpace * sizeof(A222ProtoCmdDesc));
        A222_MEMCPY(&dst[tailSpace], &ring[0], (size_t)secondChunk * sizeof(A222ProtoCmdDesc));
    }

    return A222_TRUE;
}

static inline A222Bool A222CsqIsSpecialOpcode(uint16_t opcode) {
    /* Bulk statistics and RAS/MSI-X status opcodes pack raw payload across
     * desc[1..N-1] with no 8-byte header; firmware writes completion status
     * only in desc[0].ret. */
    return (opcode == 0x0030u || opcode == 0x0031u ||
            opcode == 0x0032u || opcode == 0x0034u ||
            opcode == 0x1511u || opcode == 0x1512u ||
            opcode == 0x1514u || opcode == 0x1515u ||
            opcode == 0x1517u)
               ? A222_TRUE
               : A222_FALSE;
}

static inline A222Bool A222CsqSlotCompleted(
    uint16_t oldNtu,
    uint16_t count,
    uint16_t hwHead,
    uint16_t curNtu,
    uint16_t ringSize
) {
    uint32_t distHead;
    uint32_t distCur;

    if (ringSize == 0u || count == 0u || count > ringSize) {
        return A222_FALSE;
    }
    if (hwHead == curNtu) {
        return A222_TRUE;
    }
    distHead = ((uint32_t)hwHead + (uint32_t)ringSize - (uint32_t)oldNtu) % (uint32_t)ringSize;
    distCur = ((uint32_t)curNtu + (uint32_t)ringSize - (uint32_t)oldNtu) % (uint32_t)ringSize;
    if (distCur == 0u) {
        distCur = ringSize;
    }
    return (distHead >= (uint32_t)count && distHead <= distCur) ? A222_TRUE : A222_FALSE;
}

static inline uint16_t A222CsqCheckRetval(
    const A222ProtoCmdDesc *descs,
    uint16_t count,
    A222Bool isChained,
    uint16_t *errorIndex
) {
    uint16_t idx;

    if (descs == NULL || count == 0u) {
        return 0u;
    }
    if (A222CsqIsSpecialOpcode(descs[0].opcode)) {
        if (descs[0].ret != 0u) {
            if (errorIndex != NULL) {
                *errorIndex = 0u;
            }
            return descs[0].ret;
        }
        return 0u;
    }
    if (isChained) {
        /* For chained multi-descriptor commands (NEXT set prior to submission),
         * firmware overwrites intermediate descriptor headers and reports the
         * final completion status in the last descriptor. */
        uint16_t last = (uint16_t)(count - 1u);
        if (descs[last].ret != 0u) {
            if (errorIndex != NULL) {
                *errorIndex = last;
            }
            return descs[last].ret;
        }
        return 0u;
    }
    for (idx = 0u; idx < count; idx++) {
        if (descs[idx].ret != 0u) {
            if (errorIndex != NULL) {
                *errorIndex = idx;
            }
            return descs[idx].ret;
        }
    }
    return 0u;
}

static inline uint16_t A222CsqFirstError(
    const A222ProtoCmdDesc *descs,
    uint16_t count,
    uint16_t *errorIndex
) {
    A222Bool isChained = (descs != NULL && count > 1u &&
                          ((uint32_t)descs[0].flags & (uint32_t)A222_CMD_FLAG_NEXT) != 0u)
                             ? A222_TRUE
                             : A222_FALSE;
    return A222CsqCheckRetval(descs, count, isChained, errorIndex);
}

/* ---------- Firmware config parsing & speed conversion ---------- */

static inline void A222ParseCfgParam(
    const uint32_t desc0Data[6],
    const uint32_t desc1Data[6],
    A222ParsedCfg *out
) {
    A222CfgParamRaw raw;
    uint8_t rawBytes[sizeof(A222CfgParamRaw)];
    uint8_t vlanCap;
    uint8_t extSpeed;
    uint16_t pfRssShift;
    uint16_t txSpare4k;

    if (desc0Data == NULL || desc1Data == NULL || out == NULL) {
        return;
    }

    A222_MEMCPY(rawBytes, &desc0Data[2], 16u);
    A222_MEMCPY(rawBytes + 16u, &desc1Data[2], 16u);
    A222_MEMCPY(&raw, rawBytes, sizeof(raw));

    vlanCap = (uint8_t)(raw.vlanAndExtSpeed & 0x03u);
    extSpeed = (uint8_t)((raw.vlanAndExtSpeed >> 2) & 0x3Fu);
    pfRssShift = (uint16_t)(raw.pfRssAndTxSpare & 0x0Fu);
    txSpare4k = (uint16_t)((raw.pfRssAndTxSpare >> 4) & 0x0FFFu);

    A222_MEMZERO(out, sizeof(*out));
    A222_MEMCPY(out->MacAddr, raw.macAddr, sizeof(out->MacAddr));
    out->NumaNodeMap = raw.numaNodeMap;
    out->VfRssSizeMax = (uint32_t)raw.vfRssSizeMax;
    out->PfRssSizeMax = (pfRssShift != 0u) ? (1u << pfRssShift) : (uint32_t)raw.vfRssSizeMax;
    out->TxSpareBufSize = (uint32_t)txSpare4k * 4096u;
    out->TqpDescNum = raw.tqpDescNum;
    out->RxBufSize = raw.rxBufSize;
    out->UmvSpace = raw.umvSpace;
    out->SpeedAbility = (uint16_t)((uint16_t)raw.speedAbility | (uint16_t)((uint16_t)extSpeed << 8));
    out->TcCount = raw.tcCount;
    out->PhyAddress = raw.phyAddress;
    out->DefaultSpeed = raw.defaultSpeed;
    out->MediaType = raw.mediaType;
    out->VlanFilteringCap = vlanCap;
}

static inline uint64_t A222MaxSpeedBps(uint16_t speedAbility) {
    uint32_t mask = (uint32_t)speedAbility;

    if ((mask & ((uint32_t)A222_MAC_SPEED_200G_R4_BIT | (uint32_t)A222_MAC_SPEED_200G_R4_EXT_BIT)) != 0u) {
        return 200000000000ULL;
    }
    if ((mask & ((uint32_t)A222_MAC_SPEED_100G_R4_BIT | (uint32_t)A222_MAC_SPEED_100G_R2_BIT)) != 0u) {
        return 100000000000ULL;
    }
    if ((mask & ((uint32_t)A222_MAC_SPEED_50G_R2_BIT | (uint32_t)A222_MAC_SPEED_50G_R1_BIT)) != 0u) {
        return 50000000000ULL;
    }
    if ((mask & (uint32_t)A222_MAC_SPEED_40G_BIT) != 0u) {
        return 40000000000ULL;
    }
    if ((mask & (uint32_t)A222_MAC_SPEED_25G_BIT) != 0u) {
        return 25000000000ULL;
    }
    if ((mask & (uint32_t)A222_MAC_SPEED_10G_BIT) != 0u) {
        return 10000000000ULL;
    }
    if ((mask & (uint32_t)A222_MAC_SPEED_1G_BIT) != 0u) {
        return 1000000000ULL;
    }
    if ((mask & (uint32_t)A222_MAC_SPEED_100M_BIT) != 0u) {
        return 100000000ULL;
    }
    if ((mask & (uint32_t)A222_MAC_SPEED_10M_BIT) != 0u) {
        return 10000000ULL;
    }
    return 0ULL;
}

static inline uint32_t A222FwSpeedToMbps(uint8_t fwSpeed) {
    switch (fwSpeed) {
    case 0u: return 1000u;
    case 1u: return 10000u;
    case 2u: return 25000u;
    case 3u: return 40000u;
    case 4u: return 50000u;
    case 5u: return 100000u;
    case 6u: return 10u;
    case 7u: return 100u;
    case 8u: return 200000u;
    default: return 0u;
    }
}

static inline uint8_t A222MbpsToFwSpeed(uint32_t mbps) {
    switch (mbps) {
    case 1000u:   return 0u;
    case 10000u:  return 1u;
    case 25000u:  return 2u;
    case 40000u:  return 3u;
    case 50000u:  return 4u;
    case 100000u: return 5u;
    case 10u:     return 6u;
    case 100u:    return 7u;
    case 200000u: return 8u;
    default:      return 0xFFu;
    }
}

static inline uint8_t A222EncodeSpeedDupByte(uint8_t fwSpeed, A222Bool fullDuplex) {
    return (uint8_t)((fwSpeed & 0x3Fu) | (fullDuplex ? 0x80u : 0x00u));
}

#ifndef A222_FW_SPEED_1G
#define A222_FW_SPEED_1G    0u
#endif
#ifndef A222_FW_SPEED_10G
#define A222_FW_SPEED_10G   1u
#endif
#ifndef A222_FW_SPEED_25G
#define A222_FW_SPEED_25G   2u
#endif
#ifndef A222_FW_SPEED_40G
#define A222_FW_SPEED_40G   3u
#endif
#ifndef A222_FW_SPEED_50G
#define A222_FW_SPEED_50G   4u
#endif
#ifndef A222_FW_SPEED_100G
#define A222_FW_SPEED_100G  5u
#endif
#ifndef A222_FW_SPEED_10M
#define A222_FW_SPEED_10M   6u
#endif
#ifndef A222_FW_SPEED_100M
#define A222_FW_SPEED_100M  7u
#endif
#ifndef A222_FW_SPEED_200G
#define A222_FW_SPEED_200G  8u
#endif

#ifndef A222_FEC_AUTO_BIT
#define A222_FEC_AUTO_BIT   0x01u
#endif
#ifndef A222_FEC_MODE_OFF
#define A222_FEC_MODE_OFF   0x00u
#endif
#ifndef A222_FEC_MODE_BASER
#define A222_FEC_MODE_BASER 0x02u
#endif
#ifndef A222_FEC_MODE_RS
#define A222_FEC_MODE_RS    0x04u
#endif

#ifndef A222_REG_FEC_AUTO
#define A222_REG_FEC_AUTO   0u
#endif
#ifndef A222_REG_FEC_OFF
#define A222_REG_FEC_OFF    1u
#endif
#ifndef A222_REG_FEC_BASER
#define A222_REG_FEC_BASER  2u
#endif
#ifndef A222_REG_FEC_RS
#define A222_REG_FEC_RS     3u
#endif

static inline uint16_t A222FwSpeedAbilityMask(uint8_t fwSpeed) {
    switch (fwSpeed) {
    case A222_FW_SPEED_1G:   return (uint16_t)A222_MAC_SPEED_1G_BIT;
    case A222_FW_SPEED_10G:  return (uint16_t)A222_MAC_SPEED_10G_BIT;
    case A222_FW_SPEED_25G:  return (uint16_t)A222_MAC_SPEED_25G_BIT;
    case A222_FW_SPEED_40G:  return (uint16_t)A222_MAC_SPEED_40G_BIT;
    case A222_FW_SPEED_50G:  return (uint16_t)(A222_MAC_SPEED_50G_R2_BIT | A222_MAC_SPEED_50G_R1_BIT);
    case A222_FW_SPEED_100G: return (uint16_t)(A222_MAC_SPEED_100G_R4_BIT | A222_MAC_SPEED_100G_R2_BIT);
    case A222_FW_SPEED_10M:  return (uint16_t)A222_MAC_SPEED_10M_BIT;
    case A222_FW_SPEED_100M: return (uint16_t)A222_MAC_SPEED_100M_BIT;
    case A222_FW_SPEED_200G: return (uint16_t)(A222_MAC_SPEED_200G_R4_BIT | A222_MAC_SPEED_200G_R4_EXT_BIT);
    default:                 return 0u;
    }
}

/* Clamp a firmware speed code (e.g. Config.DefaultSpeed) to the port's
 * SpeedAbility bitmask. Returns fwSpeed if supported, else the highest
 * supported speed in speedAbility, falling back to A222_FW_SPEED_1G when
 * speedAbility is 0 or contains no recognized speed bits. */
static inline uint8_t A222ClampFwSpeedToAbility(
    uint8_t fwSpeed,
    uint16_t speedAbility
) {
    uint32_t mask = (uint32_t)speedAbility;

    if ((mask & (uint32_t)A222FwSpeedAbilityMask(fwSpeed)) != 0u) {
        return fwSpeed;
    }
    if ((mask & ((uint32_t)A222_MAC_SPEED_200G_R4_BIT | (uint32_t)A222_MAC_SPEED_200G_R4_EXT_BIT)) != 0u) {
        return A222_FW_SPEED_200G;
    }
    if ((mask & ((uint32_t)A222_MAC_SPEED_100G_R4_BIT | (uint32_t)A222_MAC_SPEED_100G_R2_BIT)) != 0u) {
        return A222_FW_SPEED_100G;
    }
    if ((mask & ((uint32_t)A222_MAC_SPEED_50G_R2_BIT | (uint32_t)A222_MAC_SPEED_50G_R1_BIT)) != 0u) {
        return A222_FW_SPEED_50G;
    }
    if ((mask & (uint32_t)A222_MAC_SPEED_40G_BIT) != 0u) {
        return A222_FW_SPEED_40G;
    }
    if ((mask & (uint32_t)A222_MAC_SPEED_25G_BIT) != 0u) {
        return A222_FW_SPEED_25G;
    }
    if ((mask & (uint32_t)A222_MAC_SPEED_10G_BIT) != 0u) {
        return A222_FW_SPEED_10G;
    }
    if ((mask & (uint32_t)A222_MAC_SPEED_1G_BIT) != 0u) {
        return A222_FW_SPEED_1G;
    }
    if ((mask & (uint32_t)A222_MAC_SPEED_100M_BIT) != 0u) {
        return A222_FW_SPEED_100M;
    }
    if ((mask & (uint32_t)A222_MAC_SPEED_10M_BIT) != 0u) {
        return A222_FW_SPEED_10M;
    }
    return A222_FW_SPEED_1G;
}

/* Return the highest supported firmware speed <= 10G in speedAbility,
 * falling back to A222_FW_SPEED_10G only if 10G is supported or
 * A222_FW_SPEED_1G otherwise. */
static inline uint8_t A222CapFwSpeedBelow25G(uint16_t speedAbility) {
    uint32_t mask = (uint32_t)speedAbility;

    if ((mask & (uint32_t)A222_MAC_SPEED_10G_BIT) != 0u) {
        return A222_FW_SPEED_10G;
    }
    if ((mask & (uint32_t)A222_MAC_SPEED_1G_BIT) != 0u) {
        return A222_FW_SPEED_1G;
    }
    if ((mask & (uint32_t)A222_MAC_SPEED_100M_BIT) != 0u) {
        return A222_FW_SPEED_100M;
    }
    if ((mask & (uint32_t)A222_MAC_SPEED_10M_BIT) != 0u) {
        return A222_FW_SPEED_10M;
    }
    return A222_FW_SPEED_1G;
}

/* Resolve registry FecMode (0=Auto, 1=Off, 2=Base-R, 3=RS-FEC) to the 0x031A
 * firmware FEC mode byte for the target link speed:
 *   - AUTO:  RS-FEC on 25G, OFF on <=10G
 *   - OFF:   OFF
 *   - RS:    RS-FEC on 25G, OFF on <=10G
 *   - BASER: Base-R on 10G/25G, OFF on 1G (or any speed other than 10G/25G) */
static inline uint8_t A222ResolveFecModeForSpeed(
    uint32_t regFecMode,
    uint8_t fwSpeed
) {
    switch (regFecMode) {
    case A222_REG_FEC_OFF:
        return (uint8_t)A222_FEC_MODE_OFF;
    case A222_REG_FEC_BASER:
        return (fwSpeed == A222_FW_SPEED_10G || fwSpeed == A222_FW_SPEED_25G)
            ? (uint8_t)A222_FEC_MODE_BASER
            : (uint8_t)A222_FEC_MODE_OFF;
    case A222_REG_FEC_RS:
        return (fwSpeed == A222_FW_SPEED_25G)
            ? (uint8_t)A222_FEC_MODE_RS
            : (uint8_t)A222_FEC_MODE_OFF;
    case A222_REG_FEC_AUTO:
    default:
        return (fwSpeed == A222_FW_SPEED_25G)
            ? (uint8_t)A222_FEC_MODE_RS
            : (uint8_t)A222_FEC_MODE_OFF;
    }
}

/* ---------- Packet buffer partitioning & waterline planner ---------- */

typedef struct A222PktBufCfg {
    uint16_t TxBufUnits[8];
    uint16_t RxPrivUnits[8];
    uint16_t RxSharedUnits;
    uint16_t RxPrivWlHigh[8];
    uint16_t RxPrivWlLow[8];
    uint16_t RxComThrdHigh[8];
    uint16_t RxComThrdLow[8];
    uint16_t RxComWlHigh;
    uint16_t RxComWlLow;
    A222Bool SendDcbWl;
} A222PktBufCfg;

static inline uint16_t A222EncodePktBufUnit(uint32_t bytes) {
    /* Hardware expresses buffer sizes and waterlines in 128-byte blocks
     * with bit 15 set as the entry valid flag. */
    return (uint16_t)(((bytes >> 7) & 0x7FFFu) | 0x8000u);
}

/* Plan the shared RX buffer pool and its waterlines/thresholds given the total
 * RX RAM budget and the bytes already committed to TC0 private storage. */
static inline A222Bool A222PlanSharedRxBuffer(
    uint32_t rxTotalBytes,
    uint32_t rxPriv0Bytes,
    uint32_t dvBufBytes,
    uint32_t alignedMps,
    A222Bool dcbSupported,
    uint32_t *outSharedBytes,
    uint32_t *outComWlHigh,
    uint32_t *outComWlLow,
    uint32_t outComThrdHigh[8],
    uint32_t outComThrdLow[8]
) {
    const uint32_t nonDcbMarginBytes = 5120u;
    uint32_t sharedPool;
    uint32_t minShared;
    uint32_t twoMps;
    uint32_t thrdHigh;
    uint32_t thrdLow;
    uint32_t idx;

    if (outSharedBytes == NULL || outComWlHigh == NULL || outComWlLow == NULL ||
        outComThrdHigh == NULL || outComThrdLow == NULL) {
        return A222_FALSE;
    }

    if (rxTotalBytes < rxPriv0Bytes) {
        return A222_FALSE;
    }

    sharedPool = (rxTotalBytes - rxPriv0Bytes) & ~255u;
    twoMps = 2u * alignedMps;

    if (dcbSupported) {
        uint32_t wlGap;
        uint32_t halfMps;

        minShared = (twoMps + dvBufBytes + 255u) & ~255u;
        if (minShared < twoMps) {
            minShared = twoMps;
        }
        if (sharedPool < minShared || sharedPool <= dvBufBytes) {
            return A222_FALSE;
        }

        halfMps = alignedMps / 2u;
        wlGap = (halfMps + 255u) & ~255u;

        *outSharedBytes = sharedPool;
        *outComWlHigh = sharedPool - dvBufBytes;
        if (*outComWlHigh <= wlGap) {
            return A222_FALSE;
        }
        *outComWlLow = *outComWlHigh - wlGap;

        thrdHigh = (uint32_t)(((uint64_t)(*outComWlHigh) * 90u) / 100u);
        if (thrdHigh < twoMps) {
            thrdHigh = twoMps;
        }
        thrdHigh &= ~127u;
        if (thrdHigh > *outComWlHigh) {
            thrdHigh = (*outComWlHigh) & ~127u;
        }
        thrdLow = (thrdHigh > halfMps) ? ((thrdHigh - halfMps) & ~127u) : 0u;
    } else {
        uint32_t needWithDv;

        thrdLow = alignedMps;
        thrdHigh = alignedMps + nonDcbMarginBytes;
        needWithDv = (thrdHigh + dvBufBytes + 255u) & ~255u;
        minShared = (needWithDv > twoMps) ? needWithDv : twoMps;

        if (sharedPool < minShared || sharedPool <= thrdHigh) {
            return A222_FALSE;
        }

        *outSharedBytes = sharedPool;
        *outComWlHigh = sharedPool - thrdLow;
        *outComWlLow = sharedPool - thrdHigh;
    }

    for (idx = 0u; idx < 8u; idx++) {
        outComThrdHigh[idx] = thrdHigh;
        outComThrdLow[idx] = thrdLow;
    }

    return A222_TRUE;
}

/* Partition on-chip packet RAM for single-TC (TC0, non-PFC) operation. */
static inline A222Bool A222CalcPacketBuffers(
    uint32_t pktBufBytes,
    uint32_t txBufBytes,
    uint32_t dvBufBytes,
    uint32_t mps,
    A222Bool dcbSupported,
    A222PktBufCfg *out
) {
    const uint32_t defaultTxBytes = 0x4000u;
    const uint32_t defaultDvBytes = 0xA000u;
    const uint32_t privHysteresisBytes = 6144u;
    uint32_t txAlloc;
    uint32_t dvAlloc;
    uint32_t rxTotal;
    uint32_t alignedMps;
    uint32_t txBytes[8];
    uint32_t privBytes[8];
    uint32_t privWlHigh[8];
    uint32_t privWlLow[8];
    uint32_t comThrdHigh[8];
    uint32_t comThrdLow[8];
    uint32_t sharedBytes = 0u;
    uint32_t comWlHigh = 0u;
    uint32_t comWlLow = 0u;
    A222Bool planned = A222_FALSE;
    uint32_t idx;

    if (out == NULL || pktBufBytes == 0u || mps == 0u ||
        mps > 0x00FFFFFFu || txBufBytes > 0x0FFFFFFFu || dvBufBytes > 0x0FFFFFFFu) {
        return A222_FALSE;
    }

    A222_MEMZERO(out, sizeof(*out));
    A222_MEMZERO(txBytes, sizeof(txBytes));
    A222_MEMZERO(privBytes, sizeof(privBytes));
    A222_MEMZERO(privWlHigh, sizeof(privWlHigh));
    A222_MEMZERO(privWlLow, sizeof(privWlLow));
    A222_MEMZERO(comThrdHigh, sizeof(comThrdHigh));
    A222_MEMZERO(comThrdLow, sizeof(comThrdLow));

    txAlloc = (txBufBytes != 0u) ? txBufBytes : defaultTxBytes;
    txAlloc = (txAlloc + 255u) & ~255u;

    dvAlloc = (dvBufBytes != 0u) ? dvBufBytes : defaultDvBytes;
    dvAlloc = (dvAlloc + 255u) & ~255u;

    if (pktBufBytes <= txAlloc) {
        return A222_FALSE;
    }

    txBytes[0] = txAlloc;
    rxTotal = pktBufBytes - txAlloc;
    alignedMps = (mps + 255u) & ~255u;

    if (dcbSupported) {
        uint32_t privCandidate = (uint32_t)(((uint64_t)rxTotal * 90u) / 100u) & ~127u;
        uint32_t minPrivOnly = (dvAlloc + 2u * alignedMps + (alignedMps / 2u) +
                                privHysteresisBytes + 127u) & ~127u;

        if (privCandidate >= minPrivOnly) {
            privBytes[0] = privCandidate;
            privWlHigh[0] = privCandidate - dvAlloc;
            privWlLow[0] = privWlHigh[0] - privHysteresisBytes;
            sharedBytes = 0u;
            planned = A222_TRUE;
        } else {
            uint32_t fallbackPriv[3];
            uint32_t step;

            fallbackPriv[0] = 2u * alignedMps + dvAlloc;
            fallbackPriv[1] = alignedMps + dvAlloc;
            fallbackPriv[2] = 0u;

            for (step = 0u; step < 3u; step++) {
                uint32_t cand = fallbackPriv[step];
                if (A222PlanSharedRxBuffer(
                        rxTotal,
                        cand,
                        dvAlloc,
                        alignedMps,
                        A222_TRUE,
                        &sharedBytes,
                        &comWlHigh,
                        &comWlLow,
                        comThrdHigh,
                        comThrdLow)) {
                    privBytes[0] = cand;
                    privWlHigh[0] = (cand > dvAlloc) ? (cand - dvAlloc) : 0u;
                    privWlLow[0] = 0u;
                    planned = A222_TRUE;
                    break;
                }
            }
        }
    } else {
        planned = A222PlanSharedRxBuffer(
            rxTotal,
            0u,
            dvAlloc,
            alignedMps,
            A222_FALSE,
            &sharedBytes,
            &comWlHigh,
            &comWlLow,
            comThrdHigh,
            comThrdLow
        );
    }

    if (!planned) {
        return A222_FALSE;
    }

    for (idx = 0u; idx < 8u; idx++) {
        out->TxBufUnits[idx] = A222EncodePktBufUnit(txBytes[idx]);
        out->RxPrivUnits[idx] = A222EncodePktBufUnit(privBytes[idx]);
        out->RxPrivWlHigh[idx] = A222EncodePktBufUnit(privWlHigh[idx]);
        out->RxPrivWlLow[idx] = A222EncodePktBufUnit(privWlLow[idx]);
        out->RxComThrdHigh[idx] = A222EncodePktBufUnit(comThrdHigh[idx]);
        out->RxComThrdLow[idx] = A222EncodePktBufUnit(comThrdLow[idx]);
    }
    out->RxSharedUnits = A222EncodePktBufUnit(sharedBytes);
    out->RxComWlHigh = A222EncodePktBufUnit(comWlHigh);
    out->RxComWlLow = A222EncodePktBufUnit(comWlLow);
    out->SendDcbWl = dcbSupported ? A222_TRUE : A222_FALSE;

    return A222_TRUE;
}

/* ---------- Token-bucket traffic shaper parameter solver ---------- */

/* Solve hardware token-bucket parameters (irB, irU, irS) for:
 *   achievedRate = (irB * 2^irU * 8000) / (tick * 2^irS)
 * with irB in [1..255], irU in [0..15], irS in [0..15], bsB = 5, bsS = 20.
 * Returns 0 when rateMbps == 0 or tick == 0. */
static inline uint32_t A222CalcShaperParam(uint32_t rateMbps, uint32_t tick) {
    const uint64_t rateBaseClk = 8000ULL;
    const uint64_t maxTarget = 255ULL * rateBaseClk * (1ULL << 15);
    const uint64_t u64Max = ~0ULL;
    const uint32_t burstField = ((5u & 0x1Fu) << 16) | ((20u & 0x1Fu) << 21);
    uint64_t target;
    uint64_t bestScaledErr = u64Max;
    uint32_t bestIrB = 1u;
    uint32_t bestIrU = 0u;
    uint32_t bestIrS = 0u;
    int32_t expDiff;

    if (rateMbps == 0u || tick == 0u) {
        return 0u;
    }

    target = (uint64_t)rateMbps * (uint64_t)tick;
    if (target >= maxTarget) {
        return burstField | (255u << 0) | (15u << 8);
    }

    for (expDiff = -15; expDiff <= 15; expDiff++) {
        uint32_t irU = (expDiff > 0) ? (uint32_t)expDiff : 0u;
        uint32_t irS = (expDiff < 0) ? (uint32_t)(-expDiff) : 0u;
        uint64_t num = target << irS;
        uint64_t den = rateBaseClk << irU;
        uint64_t candB = (num + (den >> 1)) / den;
        uint64_t achievedScaled;
        uint64_t absDiff;
        uint64_t scaledErr;

        if (candB < 1ULL) {
            candB = 1ULL;
        } else if (candB > 255ULL) {
            candB = 255ULL;
        }

        achievedScaled = candB * den;
        absDiff = (achievedScaled >= num) ? (achievedScaled - num) : (num - achievedScaled);

        /* Normalize error to common denominator (target * 2^15) so relative
         * errors across all exponents compare exactly in integer arithmetic. */
        scaledErr = absDiff << (15u - irS);

        if (scaledErr < bestScaledErr ||
            (scaledErr == bestScaledErr && (uint32_t)candB > bestIrB)) {
            bestScaledErr = scaledErr;
            bestIrB = (uint32_t)candB;
            bestIrU = irU;
            bestIrS = irS;
        }
    }

    return burstField |
           ((bestIrB & 0xFFu) << 0) |
           ((bestIrU & 0x0Fu) << 8) |
           ((bestIrS & 0x0Fu) << 12);
}

/* ---------- Vector & RSS encoders ---------- */

static inline uint16_t A222EncodeVectorRingEntry(
    uint8_t ringType,
    uint16_t tqpIdx,
    uint8_t glIdx
) {
    return (uint16_t)(((uint32_t)(ringType & 0x03u)) |
                      (((uint32_t)(tqpIdx & 0x07FFu)) << 2) |
                      (((uint32_t)(glIdx & 0x03u)) << 13));
}

static inline uint16_t A222EncodeRssTcMode(
    A222Bool valid,
    uint16_t tcOffset,
    uint16_t rssSize
) {
    uint32_t sizeLog2 = 0u;

    if (rssSize > 1u) {
        uint32_t val = (uint32_t)rssSize - 1u;
        while (val != 0u && sizeLog2 < 15u) {
            val >>= 1;
            sizeLog2++;
        }
    }

    return (uint16_t)((valid ? (1u << 15) : 0u) |
                      ((sizeLog2 & 0x07u) << 12) |
                      (((sizeLog2 >> 3) & 0x01u) << 11) |
                      ((uint32_t)tcOffset & 0x07FFu));
}

/* ---------- TX/RX descriptor & ring math helpers ---------- */

#define A222_TXD_FE_MASK       0x0010u
#define A222_TXD_VLD_MASK      0x0100u
#define A222_RXD_VLD_MASK      0x00000010u
#define A222_RXD_FE_MASK       0x00000100u
#define A222_RXD_L2E_MASK      0x00010000u
#define A222_RXD_TRUNCAT_MASK  0x00080000u
#define A222_RXD_ERR_DROP_MASK (A222_RXD_L2E_MASK | A222_RXD_TRUNCAT_MASK)

static inline uint16_t A222RingAdvance(uint16_t idx, uint16_t delta, uint16_t size) {
    if (size == 0u) {
        return 0u;
    }
    return (uint16_t)(((uint32_t)idx + (uint32_t)delta) % (uint32_t)size);
}

static inline uint16_t A222RingFreeCount(uint16_t ntu, uint16_t ntc, uint16_t size) {
    if (size <= 1u || ntu >= size || ntc >= size) {
        return 0u;
    }
    if (ntu >= ntc) {
        return (uint16_t)(((uint32_t)size - (uint32_t)ntu + (uint32_t)ntc) - 1u);
    }
    return (uint16_t)(((uint32_t)ntc - (uint32_t)ntu) - 1u);
}

static inline uint16_t A222TxBdFlags(A222Bool isLast) {
    return (uint16_t)(A222_TXD_VLD_MASK | (isLast ? A222_TXD_FE_MASK : 0u));
}

static inline A222Bool A222TxBdIsDone(uint16_t bdFlags) {
    return ((bdFlags & A222_TXD_VLD_MASK) == 0u) ? A222_TRUE : A222_FALSE;
}

static inline A222Bool A222RxBdIsValid(uint32_t bdBaseInfo) {
    return ((bdBaseInfo & A222_RXD_VLD_MASK) != 0u) ? A222_TRUE : A222_FALSE;
}

static inline A222Bool A222RxBdIsFe(uint32_t bdBaseInfo) {
    return ((bdBaseInfo & A222_RXD_FE_MASK) != 0u) ? A222_TRUE : A222_FALSE;
}

static inline A222Bool A222RxBdHasError(
    uint32_t l234Info,
    uint16_t pktLen,
    uint16_t maxLen
) {
    if (pktLen == 0u || pktLen > maxLen ||
        (l234Info & A222_RXD_ERR_DROP_MASK) != 0u) {
        return A222_TRUE;
    }
    return A222_FALSE;
}

/* ---------- MTU/MPS, MC bitmap, TX/RX checksum, RSS, RX SG ---------- */

#define A222_MPS_MIN                  1526u
#define A222_MPS_MAX                  9728u
#define A222_MTU_OVERHEAD             26u

#define A222_TXD_L3T_NONE             0u
#define A222_TXD_L3T_IPV6             1u
#define A222_TXD_L3T_IPV4             2u
#define A222_TXD_L4T_UNKNOWN          0u
#define A222_TXD_L4T_TCP              1u
#define A222_TXD_L4T_UDP              2u
#define A222_TXD_L4T_SCTP             3u
#define A222_TXD_L3CS_BIT             (1u << 4)
#define A222_TXD_L4CS_BIT             (1u << 5)

#define A222_RXD_UDP0_MASK            (1u << 5)
#define A222_RXD_L3L4P_MASK           (1u << 11)
#define A222_RXD_L3ID_SHIFT           4u
#define A222_RXD_L3ID_MASK            0x0Fu
#define A222_RXD_L4ID_SHIFT           8u
#define A222_RXD_L4ID_MASK            0x0Fu
#define A222_RXD_FRAG_MASK            (1u << 12)
#define A222_RXD_L3E_MASK             (1u << 17)
#define A222_RXD_L4E_MASK             (1u << 18)
#define A222_RXD_OL3E_MASK            (1u << 22)
#define A222_RXD_OL4E_MASK            (1u << 23)
#define A222_RXD_OL4ID_SHIFT          8u
#define A222_RXD_OL4ID_MASK           0x0Fu

#define A222_RX_L3_IPV4               0u
#define A222_RX_L3_IPV6               1u
#define A222_RX_L3_IPV4_OPT           4u
#define A222_RX_L3_IPV6_EXT           5u

#define A222_RX_L4_UDP                0u
#define A222_RX_L4_TCP                1u

#define A222_CSUM_EVAL_NOT_CHECKED    0u
#define A222_CSUM_EVAL_VALID          1u
#define A222_CSUM_EVAL_INVALID        2u

#define A222_RSS_PROTO_NONE           0x0000u
#define A222_RSS_PROTO_IPV4           0x0001u
#define A222_RSS_PROTO_IPV4_OPTIONS   0x0002u
#define A222_RSS_PROTO_IPV6           0x0004u
#define A222_RSS_PROTO_IPV6_EXT       0x0008u
#define A222_RSS_PROTO_TCP            0x0010u
#define A222_RSS_PROTO_UDP            0x0020u

typedef struct A222RxCsumResult {
    uint8_t L3Eval;
    uint8_t L4Eval;
    uint8_t L3Id;
    uint8_t L4Id;
    A222Bool IsFrag;
} A222RxCsumResult;

typedef struct A222RssTuples {
    uint8_t Ipv4TcpEn;
    uint8_t Ipv4UdpEn;
    uint8_t Ipv4SctpEn;
    uint8_t Ipv4FragmentEn;
    uint8_t Ipv6TcpEn;
    uint8_t Ipv6UdpEn;
    uint8_t Ipv6SctpEn;
    uint8_t Ipv6FragmentEn;
} A222RssTuples;

A222_STATIC_ASSERT(sizeof(A222RssTuples) == 8, "A222RssTuples must be 8 bytes");

static inline uint32_t A222MtuToMps(uint32_t mtu) {
    uint32_t mps;

    if (mtu >= A222_MPS_MAX - A222_MTU_OVERHEAD) {
        return A222_MPS_MAX;
    }
    mps = mtu + A222_MTU_OVERHEAD;
    if (mps < A222_MPS_MIN) {
        return A222_MPS_MIN;
    }
    return mps;
}

static inline A222Bool A222McBitmapUpdate(
    uint32_t desc1Data[6],
    uint32_t desc2Data[6],
    uint16_t vportId,
    A222Bool setBit
) {
    uint32_t wordIdx;
    uint32_t bitMask;
    uint32_t *target;

    if (desc1Data == NULL || desc2Data == NULL || vportId >= 256u) {
        return A222_FALSE;
    }

    if (vportId < 192u) {
        wordIdx = (uint32_t)vportId >> 5;
        bitMask = 1u << ((uint32_t)vportId & 31u);
        target = &desc1Data[wordIdx];
    } else {
        uint32_t rel = (uint32_t)vportId - 192u;
        wordIdx = rel >> 5;
        bitMask = 1u << (rel & 31u);
        target = &desc2Data[wordIdx];
    }

    if (setBit) {
        *target |= bitMask;
    } else {
        *target &= ~bitMask;
    }
    return A222_TRUE;
}

static inline A222Bool A222McBitmapIsEmpty(
    const uint32_t desc1Data[6],
    const uint32_t desc2Data[6]
) {
    uint32_t idx;

    if (desc1Data == NULL || desc2Data == NULL) {
        return A222_FALSE;
    }

    for (idx = 0u; idx < 6u; idx++) {
        if (desc1Data[idx] != 0u || desc2Data[idx] != 0u) {
            return A222_FALSE;
        }
    }
    return A222_TRUE;
}

static inline uint32_t A222TxCsumEncode(
    uint8_t l3Type,
    uint8_t l4Type,
    A222Bool l3Csum,
    A222Bool l4Csum,
    uint16_t l2LenBytes,
    uint16_t l3LenBytes,
    uint16_t l4LenBytes
) {
    A222Bool doL3 = (l3Csum && l3Type == A222_TXD_L3T_IPV4) ? A222_TRUE : A222_FALSE;
    uint32_t val = 0u;

    if (!doL3 && !l4Csum) {
        return 0u;
    }

    val |= (uint32_t)(l3Type & 0x03u);
    if (doL3) {
        val |= A222_TXD_L3CS_BIT;
    }
    if (l4Csum) {
        val |= ((uint32_t)(l4Type & 0x03u)) << 2;
        val |= A222_TXD_L4CS_BIT;
        val |= (((uint32_t)l4LenBytes >> 2) & 0xFFu) << 24;
    }
    val |= (((uint32_t)l2LenBytes >> 1) & 0xFFu) << 8;
    val |= (((uint32_t)l3LenBytes >> 2) & 0xFFu) << 16;
    return val;
}

static inline A222Bool A222IsV2UdpCsumBugPort(uint16_t dstPortHost) {
    return (dstPortHost == 4789u ||
            dstPortHost == 4790u ||
            dstPortHost == 6081u)
               ? A222_TRUE
               : A222_FALSE;
}

/* Accumulate 16-bit big-endian (network byte order) words into an RFC 1071
 * ones'-complement sum. Set oddStart = A222_TRUE when this fragment begins at
 * an odd byte offset relative to the start of the checksummed region. */
static inline uint32_t A222CsumAddBytes(
    uint32_t sum,
    const uint8_t *buf,
    uint32_t len,
    A222Bool oddStart
) {
    uint32_t idx = 0u;

    if (buf == NULL || len == 0u) {
        return sum;
    }

    if (oddStart) {
        sum += (uint32_t)buf[0];
        idx = 1u;
    }

    while (idx + 1u < len) {
        sum += ((uint32_t)buf[idx] << 8) | (uint32_t)buf[idx + 1u];
        idx += 2u;
        if (sum >= 0x80000000u) {
            sum = (sum & 0xFFFFu) + (sum >> 16);
        }
    }

    if (idx < len) {
        sum += (uint32_t)buf[idx] << 8;
    }

    return sum;
}

/* Fold a 32-bit RFC 1071 accumulator into a 16-bit RFC 768 UDP checksum.
 * Returns the network-order 16-bit value in host integer form so the caller
 * stores wire[0] = (uint8_t)(res >> 8), wire[1] = (uint8_t)(res & 0xFFu).
 * Per RFC 768, an all-zero result maps to 0xFFFF. */
static inline uint16_t A222CsumFoldUdp(uint32_t sum) {
    uint16_t res;

    while ((sum >> 16) != 0u) {
        sum = (sum & 0xFFFFu) + (sum >> 16);
    }
    res = (uint16_t)((~sum) & 0xFFFFu);
    return (res == 0u) ? 0xFFFFu : res;
}

static inline void A222RxCsumEval(
    uint32_t bdBaseInfo,
    uint32_t l234Info,
    uint32_t olInfo,
    A222Bool ipv4En,
    A222Bool tcpEn,
    A222Bool udpEn,
    A222RxCsumResult *out
) {
    uint8_t l3Id;
    uint8_t l4Id;
    uint8_t ol4Id;
    A222Bool isFrag;
    A222Bool l3Err;
    A222Bool l4Err;
    A222Bool olErr;

    if (out == NULL) {
        return;
    }

    l3Id = (uint8_t)((l234Info >> A222_RXD_L3ID_SHIFT) & A222_RXD_L3ID_MASK);
    l4Id = (uint8_t)((l234Info >> A222_RXD_L4ID_SHIFT) & A222_RXD_L4ID_MASK);
    isFrag = ((l234Info & A222_RXD_FRAG_MASK) != 0u) ? A222_TRUE : A222_FALSE;

    out->L3Eval = A222_CSUM_EVAL_NOT_CHECKED;
    out->L4Eval = A222_CSUM_EVAL_NOT_CHECKED;
    out->L3Id = l3Id;
    out->L4Id = l4Id;
    out->IsFrag = isFrag;

    ol4Id = (uint8_t)((olInfo >> A222_RXD_OL4ID_SHIFT) & A222_RXD_OL4ID_MASK);
    if ((bdBaseInfo & A222_RXD_L3L4P_MASK) == 0u || ol4Id != 0u) {
        return;
    }

    l3Err = ((l234Info & A222_RXD_L3E_MASK) != 0u) ? A222_TRUE : A222_FALSE;
    l4Err = ((l234Info & A222_RXD_L4E_MASK) != 0u) ? A222_TRUE : A222_FALSE;
    olErr = ((l234Info & (A222_RXD_OL3E_MASK | A222_RXD_OL4E_MASK)) != 0u)
                ? A222_TRUE
                : A222_FALSE;

    if (ipv4En && l3Id == A222_RX_L3_IPV4) {
        out->L3Eval = l3Err ? A222_CSUM_EVAL_INVALID : A222_CSUM_EVAL_VALID;
    }

    if (!isFrag && (l3Id == A222_RX_L3_IPV4 || l3Id == A222_RX_L3_IPV6)) {
        A222Bool l4Enabled = A222_FALSE;
        if (l4Id == A222_RX_L4_TCP) {
            l4Enabled = tcpEn;
        } else if (l4Id == A222_RX_L4_UDP) {
            l4Enabled = udpEn;
        }

        if (l4Enabled) {
            if (l3Err || olErr) {
                out->L4Eval = l4Err ? A222_CSUM_EVAL_INVALID : A222_CSUM_EVAL_NOT_CHECKED;
            } else if (l4Err) {
                out->L4Eval = A222_CSUM_EVAL_INVALID;
            } else if (l4Id == A222_RX_L4_UDP &&
                       (bdBaseInfo & A222_RXD_UDP0_MASK) != 0u) {
                out->L4Eval = A222_CSUM_EVAL_NOT_CHECKED;
            } else {
                out->L4Eval = A222_CSUM_EVAL_VALID;
            }
        }
    }
}

static inline uint16_t A222RxHashProtocolType(
    uint32_t l234Info,
    uint32_t activeRssProto
) {
    uint8_t l3Id = (uint8_t)((l234Info >> A222_RXD_L3ID_SHIFT) & A222_RXD_L3ID_MASK);
    uint8_t l4Id = (uint8_t)((l234Info >> A222_RXD_L4ID_SHIFT) & A222_RXD_L4ID_MASK);
    A222Bool isFrag = ((l234Info & A222_RXD_FRAG_MASK) != 0u) ? A222_TRUE : A222_FALSE;
    uint16_t proto = A222_RSS_PROTO_NONE;

    if (l3Id == A222_RX_L3_IPV4 || l3Id == A222_RX_L3_IPV4_OPT) {
        if ((activeRssProto & A222_RSS_PROTO_IPV4) == 0u) {
            return A222_RSS_PROTO_NONE;
        }
        proto = A222_RSS_PROTO_IPV4;
    } else if (l3Id == A222_RX_L3_IPV6 || l3Id == A222_RX_L3_IPV6_EXT) {
        if ((activeRssProto & A222_RSS_PROTO_IPV6) == 0u) {
            return A222_RSS_PROTO_NONE;
        }
        proto = A222_RSS_PROTO_IPV6;
    } else {
        return A222_RSS_PROTO_NONE;
    }

    if (!isFrag) {
        if (l4Id == A222_RX_L4_TCP && (activeRssProto & A222_RSS_PROTO_TCP) != 0u) {
            proto |= A222_RSS_PROTO_TCP;
        } else if (l4Id == A222_RX_L4_UDP && (activeRssProto & A222_RSS_PROTO_UDP) != 0u) {
            proto |= A222_RSS_PROTO_UDP;
        }
    }

    return proto;
}

static inline void A222RssBuildTuples(
    uint32_t rssProto,
    A222RssTuples *out
) {
    if (out == NULL) {
        return;
    }

    A222_MEMZERO(out, sizeof(*out));

    if ((rssProto & A222_RSS_PROTO_IPV4) != 0u) {
        out->Ipv4TcpEn      = ((rssProto & A222_RSS_PROTO_TCP) != 0u) ? 0x0Fu : 0x0Cu;
        out->Ipv4UdpEn      = ((rssProto & A222_RSS_PROTO_UDP) != 0u) ? 0x0Fu : 0x0Cu;
        out->Ipv4SctpEn     = 0x0Cu;
        out->Ipv4FragmentEn = 0x0Cu;
    }

    if ((rssProto & A222_RSS_PROTO_IPV6) != 0u) {
        out->Ipv6TcpEn      = ((rssProto & A222_RSS_PROTO_TCP) != 0u) ? 0x0Fu : 0x0Cu;
        out->Ipv6UdpEn      = ((rssProto & A222_RSS_PROTO_UDP) != 0u) ? 0x0Fu : 0x0Cu;
        out->Ipv6SctpEn     = 0x0Cu;
        out->Ipv6FragmentEn = 0x0Cu;
    }
}

static inline A222Bool A222RxValidateSgLengths(
    const uint16_t *bdSizes,
    uint16_t bdCount,
    uint16_t pktLen,
    uint16_t rxBufSize,
    uint16_t maxFrameLen
) {
    uint32_t sum = 0u;
    uint16_t idx;

    if (bdSizes == NULL || bdCount == 0u ||
        pktLen == 0u || pktLen > maxFrameLen ||
        rxBufSize == 0u) {
        return A222_FALSE;
    }

    for (idx = 0u; idx < bdCount; idx++) {
        if (bdSizes[idx] == 0u || bdSizes[idx] > rxBufSize) {
            return A222_FALSE;
        }
        sum += (uint32_t)bdSizes[idx];
        if (sum > (uint32_t)pktLen) {
            return A222_FALSE;
        }
    }

    return (sum == (uint32_t)pktLen) ? A222_TRUE : A222_FALSE;
}

/* ---------- TX TSO / GSO helpers (rev2 silicon) ---------- */

#define A222_TXD_TSO_BIT          (1u << 7)
#ifndef A222_TSO_MSS_MIN
#define A222_TSO_MSS_MIN          256u
#endif
#ifndef A222_TSO_MSS_MAX
#define A222_TSO_MSS_MAX          9668u
#endif
#ifndef A222_MAX_NON_TSO_BD_NUM
#define A222_MAX_NON_TSO_BD_NUM   8u
#endif
#ifndef A222_MAX_TSO_BD_NUM
#define A222_MAX_TSO_BD_NUM       63u
#endif
#define A222_MAX_TSO_SIZE         1048576u
#define A222_MAX_TSO_HDR_LEN      480u
#ifndef A222_MAX_BD_SIZE
#define A222_MAX_BD_SIZE          65535u
#endif

static inline A222Bool A222TxTsoEncode(
    uint8_t l3Type,
    uint16_t l2LenBytes,
    uint16_t l3LenBytes,
    uint16_t l4LenBytes,
    uint32_t totalLenBytes,
    uint32_t mssBytes,
    uint32_t *outTypeCsTsoLen,
    uint32_t *outPaylen,
    uint16_t *outMssField
) {
    uint32_t hdrLen;
    uint32_t paylen;
    uint32_t val;

    if (outTypeCsTsoLen == NULL || outPaylen == NULL || outMssField == NULL) {
        return A222_FALSE;
    }

    if (l3Type != A222_TXD_L3T_IPV4 && l3Type != A222_TXD_L3T_IPV6) {
        return A222_FALSE;
    }
    if (l2LenBytes == 0u || l2LenBytes > 510u || (l2LenBytes & 1u) != 0u) {
        return A222_FALSE;
    }
    if (l3LenBytes < 20u || l3LenBytes > 1020u || (l3LenBytes & 3u) != 0u) {
        return A222_FALSE;
    }
    if (l3Type == A222_TXD_L3T_IPV6 && l3LenBytes < 40u) {
        return A222_FALSE;
    }
    if (l4LenBytes < 20u || l4LenBytes > 60u || (l4LenBytes & 3u) != 0u) {
        return A222_FALSE;
    }

    hdrLen = (uint32_t)l2LenBytes + (uint32_t)l3LenBytes + (uint32_t)l4LenBytes;
    if (hdrLen > A222_MAX_TSO_HDR_LEN || totalLenBytes <= hdrLen) {
        return A222_FALSE;
    }

    paylen = totalLenBytes - hdrLen;
    if (paylen == 0u || paylen > A222_MAX_TSO_SIZE) {
        return A222_FALSE;
    }
    if (mssBytes < A222_TSO_MSS_MIN || mssBytes > A222_TSO_MSS_MAX) {
        return A222_FALSE;
    }

    val = (uint32_t)(l3Type & 0x03u);
    val |= ((uint32_t)(A222_TXD_L4T_TCP & 0x03u)) << 2;
    if (l3Type == A222_TXD_L3T_IPV4) {
        val |= A222_TXD_L3CS_BIT;
    }
    val |= A222_TXD_L4CS_BIT;
    val |= A222_TXD_TSO_BIT;
    val |= (((uint32_t)l2LenBytes >> 1) & 0xFFu) << 8;
    val |= (((uint32_t)l3LenBytes >> 2) & 0xFFu) << 16;
    val |= (((uint32_t)l4LenBytes >> 2) & 0xFFu) << 24;

    *outTypeCsTsoLen = val;
    *outPaylen = paylen;
    *outMssField = (uint16_t)(mssBytes & 0x3FFFu);
    return A222_TRUE;
}

/* Check whether a TSO fragment list must be coalesced to satisfy the TX DMA
 * engine's 8-BD descriptor fetch window constraint:
 *   1. Total descriptors <= A222_MAX_TSO_BD_NUM (63) and each in [1..65535].
 *   2. When fragCount > 8, the initial 8-BD fetch covers >= hdrLen + mss.
 *   3. Every subsequent 7-BD resident span fragLens[start..start+6]
 *      (for start in [1 .. fragCount - 8]) covers >= mss bytes. */
static inline A222Bool A222TsoNeedsCoalesce(
    const uint32_t *fragLens,
    uint32_t fragCount,
    uint32_t hdrLen,
    uint32_t mss
) {
    uint32_t idx;
    uint64_t initWindowBytes = 0ULL;
    uint64_t sevenBdSpanBytes;

    if (fragLens == NULL || fragCount == 0u ||
        fragCount > A222_MAX_TSO_BD_NUM || mss == 0u) {
        return A222_TRUE;
    }

    for (idx = 0u; idx < fragCount; idx++) {
        if (fragLens[idx] == 0u || fragLens[idx] > A222_MAX_BD_SIZE) {
            return A222_TRUE;
        }
    }

    if (fragCount <= A222_MAX_NON_TSO_BD_NUM) {
        return A222_FALSE;
    }

    for (idx = 0u; idx < A222_MAX_NON_TSO_BD_NUM; idx++) {
        initWindowBytes += (uint64_t)fragLens[idx];
    }
    if (initWindowBytes < (uint64_t)hdrLen + (uint64_t)mss) {
        return A222_TRUE;
    }

    sevenBdSpanBytes = initWindowBytes - (uint64_t)fragLens[0];
    for (idx = 1u; idx + (A222_MAX_NON_TSO_BD_NUM - 1u) < fragCount; idx++) {
        if (sevenBdSpanBytes < (uint64_t)mss) {
            return A222_TRUE;
        }
        sevenBdSpanBytes = sevenBdSpanBytes - (uint64_t)fragLens[idx] +
                           (uint64_t)fragLens[idx + (A222_MAX_NON_TSO_BD_NUM - 1u)];
    }

    return A222_FALSE;
}

/* ---------- Clause-22 MDIO PHY helpers ---------- */

#define A222_MDIO_CTRL_WRITE      0x0Bu /* START(1) | ST_C22(1<<1) | OP_WR(1<<3) */
#define A222_MDIO_CTRL_READ       0x13u /* START(1) | ST_C22(1<<1) | OP_RD(2<<3) */
#define A222_MDIO_MAX_PHY_ADDR    32u

#define A222_PHY_REG_BMCR         0x00u
#define A222_PHY_REG_BMSR         0x01u
#define A222_PHY_REG_PHYSID1      0x02u
#define A222_PHY_REG_PHYSID2      0x03u
#define A222_PHY_REG_ANAR         0x04u
#define A222_PHY_REG_ANLPAR       0x05u
#define A222_PHY_REG_GBCR         0x09u
#define A222_PHY_REG_GBSR         0x0Au

#define A222_BMCR_SPEED1000       0x0040u
#define A222_BMCR_FULLDPLX        0x0100u
#define A222_BMCR_ANRESTART       0x0200u
#define A222_BMCR_PDOWN           0x0800u
#define A222_BMCR_ANENABLE        0x1000u
#define A222_BMCR_SPEED100        0x2000u
#define A222_BMCR_LOOPBACK        0x4000u
#define A222_BMCR_RESET           0x8000u

#define A222_BMSR_LSTATUS         0x0004u
#define A222_BMSR_ANEGCOMPLETE    0x0020u

#define A222_ANAR_10HALF          0x0020u
#define A222_ANAR_10FULL          0x0040u
#define A222_ANAR_100HALF         0x0080u
#define A222_ANAR_100FULL         0x0100u
#define A222_ANAR_PAUSE_CAP       0x0400u
#define A222_ANAR_PAUSE_ASYM      0x0800u

#define A222_GBCR_1000HALF        0x0100u
#define A222_GBCR_1000FULL        0x0200u
#define A222_GBSR_1000HALF        0x0400u
#define A222_GBSR_1000FULL        0x0800u

typedef struct A222PhyLink {
    A222Bool LinkUp;
    uint32_t SpeedMbps;
    A222Bool FullDuplex;
    A222Bool TxPause;
    A222Bool RxPause;
} A222PhyLink;

static inline uint8_t A222MdioCtrlByte(A222Bool isRead) {
    return isRead ? A222_MDIO_CTRL_READ : A222_MDIO_CTRL_WRITE;
}

static inline A222Bool A222PhyIdValid(uint16_t id1, uint16_t id2) {
    if (id1 == 0xFFFFu && id2 == 0xFFFFu) {
        return A222_FALSE;
    }
    if (id1 == 0u && id2 == 0u) {
        return A222_FALSE;
    }
    return A222_TRUE;
}

static inline void A222PhyResolveLink(
    uint16_t bmcr,
    uint16_t bmsr,
    uint16_t anar,
    uint16_t anlpar,
    uint16_t gbcr,
    uint16_t gbsr,
    A222PhyLink *out
) {
    if (out == NULL) {
        return;
    }

    A222_MEMZERO(out, sizeof(*out));

    if ((bmsr & A222_BMSR_LSTATUS) == 0u) {
        return;
    }

    if ((bmcr & A222_BMCR_ANENABLE) != 0u) {
        if ((bmsr & A222_BMSR_ANEGCOMPLETE) == 0u) {
            return;
        }
        out->LinkUp = A222_TRUE;
        if ((gbcr & A222_GBCR_1000FULL) != 0u && (gbsr & A222_GBSR_1000FULL) != 0u) {
            out->SpeedMbps = 1000u;
            out->FullDuplex = A222_TRUE;
        } else if ((gbcr & A222_GBCR_1000HALF) != 0u && (gbsr & A222_GBSR_1000HALF) != 0u) {
            out->SpeedMbps = 1000u;
            out->FullDuplex = A222_FALSE;
        } else {
            uint16_t common = (uint16_t)(anar & anlpar);
            if ((common & A222_ANAR_100FULL) != 0u) {
                out->SpeedMbps = 100u;
                out->FullDuplex = A222_TRUE;
            } else if ((common & A222_ANAR_100HALF) != 0u) {
                out->SpeedMbps = 100u;
                out->FullDuplex = A222_FALSE;
            } else if ((common & A222_ANAR_10FULL) != 0u) {
                out->SpeedMbps = 10u;
                out->FullDuplex = A222_TRUE;
            } else if ((common & A222_ANAR_10HALF) != 0u) {
                out->SpeedMbps = 10u;
                out->FullDuplex = A222_FALSE;
            } else {
                out->SpeedMbps = 10u;
                out->FullDuplex = A222_FALSE;
            }
        }

        /* IEEE 802.3 Table 28B-3 pause resolution (full duplex only). */
        if (out->FullDuplex) {
            A222Bool localPause = ((anar & A222_ANAR_PAUSE_CAP) != 0u) ? A222_TRUE : A222_FALSE;
            A222Bool localAsym = ((anar & A222_ANAR_PAUSE_ASYM) != 0u) ? A222_TRUE : A222_FALSE;
            A222Bool peerPause = ((anlpar & A222_ANAR_PAUSE_CAP) != 0u) ? A222_TRUE : A222_FALSE;
            A222Bool peerAsym = ((anlpar & A222_ANAR_PAUSE_ASYM) != 0u) ? A222_TRUE : A222_FALSE;

            if (localPause && peerPause) {
                out->TxPause = A222_TRUE;
                out->RxPause = A222_TRUE;
            } else if (localAsym && peerAsym) {
                if (localPause && !peerPause) {
                    out->RxPause = A222_TRUE;
                } else if (!localPause && peerPause) {
                    out->TxPause = A222_TRUE;
                }
            }
        }
    } else {
        out->LinkUp = A222_TRUE;
        if ((bmcr & A222_BMCR_SPEED1000) != 0u && (bmcr & A222_BMCR_SPEED100) == 0u) {
            out->SpeedMbps = 1000u;
        } else if ((bmcr & A222_BMCR_SPEED100) != 0u && (bmcr & A222_BMCR_SPEED1000) == 0u) {
            out->SpeedMbps = 100u;
        } else {
            out->SpeedMbps = 10u;
        }
        out->FullDuplex = ((bmcr & A222_BMCR_FULLDPLX) != 0u) ? A222_TRUE : A222_FALSE;
    }
}

/* ---------- Misc Vector Reset Classification ---------- */

#define A222_RESET_NONE   0u
#define A222_RESET_CORE   1u
#define A222_RESET_GLOBAL 2u
#define A222_RESET_IMP    3u

static inline uint32_t A222MiscResetClassify(uint32_t intSts) {
    if ((intSts & (1u << 7)) != 0u) {
        return A222_RESET_IMP;
    }
    if ((intSts & (1u << 5)) != 0u) {
        return A222_RESET_GLOBAL;
    }
    if ((intSts & (1u << 6)) != 0u) {
        return A222_RESET_CORE;
    }
    return A222_RESET_NONE;
}

/* ---------- IEEE 802.1Q VLAN / Priority Tagging helpers (rev2 silicon) ---------- */

#define A222_TXD_VLAN_BIT            (1u << 6)
#define A222_TXD_OVLAN_BIT           (1u << 2)

#define A222_RXD_STRP_TAGP_SHIFT     13u
#define A222_RXD_STRP_TAGP_MASK      0x03u
#define A222_RXD_STRP_NONE           0u
#define A222_RXD_STRP_OUTER          1u
#define A222_RXD_STRP_INNER          2u
#define A222_RXD_STRP_BOTH           3u

#define A222_VLAN_VID_MASK           0x0FFFu
#define A222_VLAN_PCP_SHIFT          13u
#define A222_VLAN_PCP_MASK           0x07u
#define A222_VLAN_DEI_BIT            (1u << 12)
#define A222_VLAN_MAX_VALID_VID      4094u

/* Matches NetAdapterCx IEEE 802.1Q TX action bit flags. */
#define A222_TX_VLAN_FLAG_PRIORITY   0x01u
#define A222_TX_VLAN_FLAG_VLAN       0x02u

#define A222_VPORT_TX_CFG_DEF        0xE3u
#define A222_VPORT_RX_STRIP_TAG2     0x02u
#define A222_VLAN_FILTER_TYPE_VF     0u
#define A222_VLAN_FILTER_TYPE_PORT   1u
#define A222_VLAN_FILTER_FE_INGRESS  0x05u
#define A222_VLAN_FILTER_FE_EGRESS   0x0Au

static inline uint16_t A222VlanTciEncode(
    uint8_t pcp,
    uint8_t dei,
    uint16_t vid
) {
    return (uint16_t)((((uint16_t)(pcp & A222_VLAN_PCP_MASK)) << A222_VLAN_PCP_SHIFT) |
                      (((uint16_t)(dei & 1u)) << 12) |
                      (vid & A222_VLAN_VID_MASK));
}

/* TX VLAN resolution result codes */
#define A222_TX_VLAN_NONE    0u /* transmit untagged */
#define A222_TX_VLAN_INSERT  1u /* insert *outTci via hardware descriptor */
#define A222_TX_VLAN_DROP    2u /* invalid/reserved VID (e.g. 4095): drop packet */

/* Encode host little-endian 802.1Q TCI for rev2 TX descriptor (vlanTag / outerVlanTag).
 * Supports both per-packet NetAdapterCx IEEE 802.1Q offload (staticVid == 0) and
 * static adapter VlanID mode (staticVid in 1..4094). */
static inline uint32_t A222TxVlanResolve(
    uint8_t txTagging,
    uint8_t pcp,
    uint16_t vid,
    A222Bool prioEn,
    A222Bool vlanEn,
    uint16_t staticVid,
    uint16_t *outTci
) {
    A222Bool wantPrio;
    A222Bool wantPktVlan;
    A222Bool wantStaticVlan;
    uint8_t effPcp;
    uint16_t effVid;

    if (outTci == NULL) {
        return A222_TX_VLAN_DROP;
    }

    *outTci = 0u;
    wantPrio = (((txTagging & A222_TX_VLAN_FLAG_PRIORITY) != 0u) && prioEn)
                   ? A222_TRUE
                   : A222_FALSE;
    wantPktVlan = (((txTagging & A222_TX_VLAN_FLAG_VLAN) != 0u) && vlanEn)
                      ? A222_TRUE
                      : A222_FALSE;
    wantStaticVlan = (!wantPktVlan && vlanEn &&
                      staticVid > 0u && staticVid <= A222_VLAN_MAX_VALID_VID)
                         ? A222_TRUE
                         : A222_FALSE;

    /* IEEE 802.1Q reserves VID 0xFFF (4095); drop instead of leaking untagged. */
    if (wantPktVlan && vid > A222_VLAN_MAX_VALID_VID) {
        return A222_TX_VLAN_DROP;
    }

    if (!wantPrio && !wantPktVlan && !wantStaticVlan) {
        return A222_TX_VLAN_NONE;
    }

    effPcp = wantPrio ? (uint8_t)(pcp & A222_VLAN_PCP_MASK) : 0u;
    if (wantPktVlan) {
        effVid = (uint16_t)(vid & A222_VLAN_VID_MASK);
    } else if (wantStaticVlan) {
        effVid = (uint16_t)(staticVid & A222_VLAN_VID_MASK);
    } else {
        effVid = 0u;
    }

    *outTci = A222VlanTciEncode(effPcp, 0u, effVid);
    return A222_TX_VLAN_INSERT;
}

/* Decide whether an RX frame should be accepted and what PCP/VID to report to OS.
 * Prevents cross-VLAN leakage in priority-only mode (*PriorityVLANTag == 1) and
 * enforces static adapter VlanID filtering when staticVid in 1..4094. */
static inline A222Bool A222RxVlanFilter(
    A222Bool rxHasVlan,
    uint8_t rxPcp,
    uint16_t rxVid,
    A222Bool prioEn,
    A222Bool vlanEn,
    uint16_t staticVid,
    A222Bool promiscUc,
    uint8_t *outPcp,
    uint16_t *outVid
) {
    if (outPcp == NULL || outVid == NULL) {
        return A222_FALSE;
    }

    *outPcp = 0u;
    *outVid = 0u;

    /* Priority-only mode: drop foreign non-zero VLANs so hardware stripping
     * does not silently leak them into native/untagged traffic. */
    if (rxHasVlan && !vlanEn && rxVid != 0u) {
        return A222_FALSE;
    }

    /* Static adapter VlanID mode (1..4094): accept only matching VID (unless UC promisc),
     * and clear reported VID to 0 for matching frames so bare host TCP/IP accepts them. */
    if (vlanEn && staticVid > 0u && staticVid <= A222_VLAN_MAX_VALID_VID) {
        if (!rxHasVlan || rxVid != staticVid) {
            if (!promiscUc) {
                return A222_FALSE;
            }
            if (rxHasVlan) {
                *outPcp = prioEn ? (uint8_t)(rxPcp & A222_VLAN_PCP_MASK) : 0u;
                *outVid = (uint16_t)(rxVid & A222_VLAN_VID_MASK);
            }
            return A222_TRUE;
        }
        *outPcp = prioEn ? (uint8_t)(rxPcp & A222_VLAN_PCP_MASK) : 0u;
        *outVid = 0u;
        return A222_TRUE;
    }

    if (rxHasVlan) {
        *outPcp = prioEn ? (uint8_t)(rxPcp & A222_VLAN_PCP_MASK) : 0u;
        *outVid = vlanEn ? (uint16_t)(rxVid & A222_VLAN_VID_MASK) : 0u;
    }
    return A222_TRUE;
}

/* Decode hardware-stripped 802.1Q tag from rev2 (0x21) RX descriptor.
 * Gates on stripped-tag position bits [14:13] of l234Info so priority-only
 * frames (VID=0, PCP!=0) are decoded accurately. */
static inline A222Bool A222RxVlanDecode(
    uint32_t l234Info,
    uint16_t rxVlanTag,
    uint32_t olInfo,
    uint8_t *outPcp,
    uint16_t *outVid
) {
    uint32_t strpTagp;
    uint16_t tci;

    if (outPcp == NULL || outVid == NULL) {
        return A222_FALSE;
    }

    *outPcp = 0u;
    *outVid = 0u;

    strpTagp = (l234Info >> A222_RXD_STRP_TAGP_SHIFT) & A222_RXD_STRP_TAGP_MASK;
    switch (strpTagp) {
    case A222_RXD_STRP_OUTER:
    case A222_RXD_STRP_BOTH:
        /* Outer VLAN TCI occupies the upper 16 bits of olInfo (host LE). */
        tci = (uint16_t)((olInfo >> 16) & 0xFFFFu);
        break;
    case A222_RXD_STRP_INNER:
        tci = rxVlanTag;
        break;
    default:
        return A222_FALSE;
    }

    *outPcp = (uint8_t)((tci >> A222_VLAN_PCP_SHIFT) & A222_VLAN_PCP_MASK);
    *outVid = (uint16_t)(tci & A222_VLAN_VID_MASK);
    return A222_TRUE;
}

/* Compute 0x1101 (VLAN filter PF config) offset, byte index, and bit mask for a VID. */
static inline A222Bool A222VlanPfFilterPos(
    uint16_t vid,
    uint8_t *outOffset,
    uint8_t *outByteIdx,
    uint8_t *outBitMask
) {
    uint16_t rem;

    if (vid >= 4096u || outOffset == NULL || outByteIdx == NULL || outBitMask == NULL) {
        return A222_FALSE;
    }

    *outOffset = (uint8_t)(vid / 160u);
    rem = (uint16_t)(vid % 160u);
    *outByteIdx = (uint8_t)(rem / 8u);
    *outBitMask = (uint8_t)(1u << (rem % 8u));
    return A222_TRUE;
}

/* ---------- Hardware GRO / RSC RX helpers (rev2 silicon) ---------- */

#define A222_RXD_GRO_COUNT_SHIFT 24u
#define A222_RXD_GRO_COUNT_MASK  0x3Fu
#define A222_RXD_GRO_FIXID_BIT   (1u << 30)
#define A222_RXD_GRO_ECN_BIT     (1u << 31)
#define A222_RXD_GRO_SIZE_SHIFT  16u
#define A222_RXD_GRO_SIZE_MASK   0x3FFFu
#define A222_MAX_GRO_PKT_LEN     65535u

typedef struct A222RxGroInfo {
    A222Bool IsGro;
    uint16_t GroSize;
    uint16_t GroCount;
    A222Bool IsFixId;
    A222Bool IsEcn;
} A222RxGroInfo;

/* Decode rev2 hardware GRO metadata from the final (FE=1) RX descriptor.
 * A positive GroSize with GroCount > 1 indicates a hardware-coalesced TCP segment. */
static inline void A222RxGroDecode(
    uint32_t bdBaseInfo,
    uint32_t l234Info,
    A222RxGroInfo *out
) {
    uint16_t groSize;
    uint16_t groCount;

    if (out == NULL) {
        return;
    }

    A222_MEMZERO(out, sizeof(*out));
    groSize = (uint16_t)((bdBaseInfo >> A222_RXD_GRO_SIZE_SHIFT) & A222_RXD_GRO_SIZE_MASK);
    groCount = (uint16_t)((l234Info >> A222_RXD_GRO_COUNT_SHIFT) & A222_RXD_GRO_COUNT_MASK);

    out->GroSize = groSize;
    out->GroCount = groCount;
    out->IsFixId = ((l234Info & A222_RXD_GRO_FIXID_BIT) != 0u) ? A222_TRUE : A222_FALSE;
    out->IsEcn = ((l234Info & A222_RXD_GRO_ECN_BIT) != 0u) ? A222_TRUE : A222_FALSE;
    out->IsGro = (groSize > 0u && groCount > 1u) ? A222_TRUE : A222_FALSE;
}

/* ---------- INF Tuning, HW MAC Stats & SFP EEPROM/DDM helpers ---------- */

#define A222_FLOW_CTRL_DISABLED 0u
#define A222_FLOW_CTRL_TX_ONLY  1u
#define A222_FLOW_CTRL_RX_ONLY  2u
#define A222_FLOW_CTRL_RX_TX    3u

#define A222_SPEED_DUPLEX_AUTO       0u
#define A222_SPEED_DUPLEX_10M_HALF   1u
#define A222_SPEED_DUPLEX_10M_FULL   2u
#define A222_SPEED_DUPLEX_100M_HALF  3u
#define A222_SPEED_DUPLEX_100M_FULL  4u
#define A222_SPEED_DUPLEX_1G_FULL    6u
#define A222_SPEED_DUPLEX_10G_FULL   7u
#define A222_SPEED_DUPLEX_25G_FULL   8u

#define A222_MEDIA_FIBER  1u
#define A222_MEDIA_COPPER 2u

#define A222_ITR_OFF     0u
#define A222_ITR_MINIMAL 1u /* 20 us (50K ints/s) -> rev2 reg 0x0A */
#define A222_ITR_LOW     2u /* 50 us (20K ints/s) -> rev2 reg 0x19 */
#define A222_ITR_MEDIUM  3u /* 100 us (10K ints/s) -> rev2 reg 0x32 */
#define A222_ITR_HIGH    4u /* 124 us (~8K ints/s) -> rev2 reg 0x3E */
#define A222_ITR_EXTREME 5u /* 250 us (4K ints/s) -> rev2 reg 0x7D */
#ifndef A222_ITR_ADAPTIVE
#define A222_ITR_ADAPTIVE 6u /* Adaptive (DIM, starts at 20 us -> rev2 reg 0x0A) */
#endif

#define A222_MAC_STATS_MAX_V1    87u
#define A222_MAC_STATS_MAX_V2    105u
#define A222_MAC_STATS_LEGACY_V1 83u

#define A222_SFP_CMD_DESC_NUM     6u
#define A222_SFP_BD0_DATA_LEN     20u
#define A222_SFP_BDX_DATA_LEN     24u
#define A222_SFP_MAX_CHUNK_LEN    140u

static inline A222Bool A222MacAddrIsValidUnicast(const uint8_t mac[6]) {
    uint8_t allOr;

    if (mac == NULL) {
        return A222_FALSE;
    }
    if ((mac[0] & 0x01u) != 0u) {
        return A222_FALSE;
    }
    allOr = (uint8_t)(mac[0] | mac[1] | mac[2] | mac[3] | mac[4] | mac[5]);
    return (allOr != 0u) ? A222_TRUE : A222_FALSE;
}

static inline void A222FlowControlDecode(
    uint32_t fcCfg,
    A222Bool *outTxEn,
    A222Bool *outRxEn
) {
    uint32_t eff = (fcCfg <= A222_FLOW_CTRL_RX_TX) ? fcCfg : A222_FLOW_CTRL_RX_TX;

    if (outTxEn != NULL) {
        *outTxEn = ((eff & 1u) != 0u) ? A222_TRUE : A222_FALSE;
    }
    if (outRxEn != NULL) {
        *outRxEn = ((eff & 2u) != 0u) ? A222_TRUE : A222_FALSE;
    }
}

/* IEEE 802.3 Table 28B-2 ANAR pause advertisement bits:
 * PAUSE_CAP = rxEn, PAUSE_ASYM = rxEn ^ txEn. */
static inline uint16_t A222PhyAnarPauseBits(
    A222Bool txEn,
    A222Bool rxEn
) {
    uint16_t bits = 0u;

    if (rxEn) {
        bits |= A222_ANAR_PAUSE_CAP;
    }
    if (((rxEn ? 1u : 0u) ^ (txEn ? 1u : 0u)) != 0u) {
        bits |= A222_ANAR_PAUSE_ASYM;
    }
    return bits;
}

/* Convert *InterruptModeration + ITR level into rev2 GL register value (2us units). */
static inline uint32_t A222IntGlRegValV2(
    A222Bool modEnabled,
    uint32_t itrLevel
) {
    if (!modEnabled) {
        return 0u;
    }
    switch (itrLevel) {
    case A222_ITR_OFF:     return 0u;
    case A222_ITR_MINIMAL: return 0x0Au; /* 20 us */
    case A222_ITR_LOW:     return 0x19u; /* 50 us */
    case A222_ITR_MEDIUM:  return 0x32u; /* 100 us */
    case A222_ITR_HIGH:     return 0x3Eu; /* 124 us */
    case A222_ITR_EXTREME:  return 0x7Du; /* 250 us */
    case A222_ITR_ADAPTIVE: return 0x0Au; /* 20 us initial for DIM */
    default:                return 0x0Au;
    }
}

typedef struct A222SpeedDuplexPlan {
    A222Bool Valid;
    A222Bool Autoneg;
    A222Bool Forced;
    A222Bool FullDuplex;
    uint32_t SpeedMbps;
    uint8_t FwSpeed;
} A222SpeedDuplexPlan;

static inline void A222SpeedDuplexResolve(
    uint32_t speedDuplexCfg,
    uint8_t mediaType,
    uint16_t speedAbility,
    uint8_t defaultFwSpeed,
    A222SpeedDuplexPlan *out
) {
    uint32_t mask = (uint32_t)speedAbility;

    if (out == NULL) {
        return;
    }
    A222_MEMZERO(out, sizeof(*out));
    out->Autoneg = A222_TRUE;
    out->Forced = A222_FALSE;
    out->FullDuplex = A222_TRUE;
    out->FwSpeed = defaultFwSpeed;
    out->SpeedMbps = A222FwSpeedToMbps(defaultFwSpeed);
    if (out->SpeedMbps == 0u) {
        out->SpeedMbps = 1000u;
        out->FwSpeed = 0u;
    }
    out->Valid = A222_TRUE;

    if (speedDuplexCfg == A222_SPEED_DUPLEX_AUTO) {
        return;
    }

    if (mediaType == A222_MEDIA_FIBER) {
        if (speedDuplexCfg == A222_SPEED_DUPLEX_1G_FULL &&
            (mask & (uint32_t)A222_MAC_SPEED_1G_BIT) != 0u) {
            out->Autoneg = A222_FALSE;
            out->Forced = A222_TRUE;
            out->FullDuplex = A222_TRUE;
            out->SpeedMbps = 1000u;
            out->FwSpeed = 0u;
            return;
        }
        if (speedDuplexCfg == A222_SPEED_DUPLEX_10G_FULL &&
            (mask & (uint32_t)A222_MAC_SPEED_10G_BIT) != 0u) {
            out->Autoneg = A222_FALSE;
            out->Forced = A222_TRUE;
            out->FullDuplex = A222_TRUE;
            out->SpeedMbps = 10000u;
            out->FwSpeed = 1u;
            return;
        }
        if (speedDuplexCfg == A222_SPEED_DUPLEX_25G_FULL &&
            (mask & (uint32_t)A222_MAC_SPEED_25G_BIT) != 0u) {
            out->Autoneg = A222_FALSE;
            out->Forced = A222_TRUE;
            out->FullDuplex = A222_TRUE;
            out->SpeedMbps = 25000u;
            out->FwSpeed = 2u;
            return;
        }
        out->Valid = A222_FALSE;
        return;
    }

    if (mediaType == A222_MEDIA_COPPER) {
        switch (speedDuplexCfg) {
        case A222_SPEED_DUPLEX_10M_HALF:
            if ((mask & (uint32_t)A222_MAC_SPEED_10M_BIT) != 0u) {
                out->Autoneg = A222_FALSE;
                out->Forced = A222_TRUE;
                out->FullDuplex = A222_FALSE;
                out->SpeedMbps = 10u;
                out->FwSpeed = 6u;
                return;
            }
            break;
        case A222_SPEED_DUPLEX_10M_FULL:
            if ((mask & (uint32_t)A222_MAC_SPEED_10M_BIT) != 0u) {
                out->Autoneg = A222_FALSE;
                out->Forced = A222_TRUE;
                out->FullDuplex = A222_TRUE;
                out->SpeedMbps = 10u;
                out->FwSpeed = 6u;
                return;
            }
            break;
        case A222_SPEED_DUPLEX_100M_HALF:
            if ((mask & (uint32_t)A222_MAC_SPEED_100M_BIT) != 0u) {
                out->Autoneg = A222_FALSE;
                out->Forced = A222_TRUE;
                out->FullDuplex = A222_FALSE;
                out->SpeedMbps = 100u;
                out->FwSpeed = 7u;
                return;
            }
            break;
        case A222_SPEED_DUPLEX_100M_FULL:
            if ((mask & (uint32_t)A222_MAC_SPEED_100M_BIT) != 0u) {
                out->Autoneg = A222_FALSE;
                out->Forced = A222_TRUE;
                out->FullDuplex = A222_TRUE;
                out->SpeedMbps = 100u;
                out->FwSpeed = 7u;
                return;
            }
            break;
        case A222_SPEED_DUPLEX_1G_FULL:
            if ((mask & (uint32_t)A222_MAC_SPEED_1G_BIT) != 0u) {
                /* 1000BASE-T requires autoneg for Master/Slave training; restrict advert to 1G Full. */
                out->Autoneg = A222_TRUE;
                out->Forced = A222_TRUE;
                out->FullDuplex = A222_TRUE;
                out->SpeedMbps = 1000u;
                out->FwSpeed = 0u;
                return;
            }
            break;
        default:
            break;
        }
        out->Valid = A222_FALSE;
        return;
    }

    out->Valid = A222_FALSE;
}

typedef struct A222PhyRegPlan {
    uint16_t Bmcr;
    uint16_t Anar;
    uint16_t Gbcr;
    A222Bool WriteAnar;
    A222Bool WriteGbcr;
} A222PhyRegPlan;

static inline void A222PhyBuildSpeedRegs(
    uint16_t curBmcr,
    uint16_t curAnar,
    uint16_t curGbcr,
    uint32_t speedDuplexCfg,
    uint16_t speedAbility,
    A222Bool txPauseEn,
    A222Bool rxPauseEn,
    A222PhyRegPlan *out
) {
    A222SpeedDuplexPlan plan;
    uint32_t mask = (uint32_t)speedAbility;
    uint16_t anarMask = (uint16_t)(A222_ANAR_10HALF | A222_ANAR_10FULL |
                                   A222_ANAR_100HALF | A222_ANAR_100FULL |
                                   A222_ANAR_PAUSE_CAP | A222_ANAR_PAUSE_ASYM);
    uint16_t gbcrMask = (uint16_t)(A222_GBCR_1000HALF | A222_GBCR_1000FULL);
    uint16_t pauseBits = A222PhyAnarPauseBits(txPauseEn, rxPauseEn);
    uint16_t bmcr;

    if (out == NULL) {
        return;
    }
    A222_MEMZERO(out, sizeof(*out));

    A222SpeedDuplexResolve(speedDuplexCfg, A222_MEDIA_COPPER, speedAbility, 0u, &plan);
    bmcr = (uint16_t)(curBmcr & (0xFFFFu ^ (A222_BMCR_LOOPBACK | A222_BMCR_PDOWN | A222_BMCR_RESET)));

    if (!plan.Valid || !plan.Forced) {
        /* Full Auto-Negotiation */
        uint16_t newAnar = (uint16_t)((curAnar & (0xFFFFu ^ anarMask)) | pauseBits);
        uint16_t newGbcr = (uint16_t)(curGbcr & (0xFFFFu ^ gbcrMask));
        if ((mask & (uint32_t)A222_MAC_SPEED_10M_BIT) != 0u) {
            newAnar |= (uint16_t)(A222_ANAR_10HALF | A222_ANAR_10FULL);
        }
        if ((mask & (uint32_t)A222_MAC_SPEED_100M_BIT) != 0u) {
            newAnar |= (uint16_t)(A222_ANAR_100HALF | A222_ANAR_100FULL);
        }
        if ((mask & (uint32_t)A222_MAC_SPEED_1G_BIT) != 0u) {
            newGbcr |= A222_GBCR_1000FULL;
        }
        out->Anar = newAnar;
        out->Gbcr = newGbcr;
        out->WriteAnar = (newAnar != curAnar) ? A222_TRUE : A222_FALSE;
        out->WriteGbcr = (newGbcr != curGbcr) ? A222_TRUE : A222_FALSE;
        bmcr |= A222_BMCR_ANENABLE;
        if (out->WriteAnar || out->WriteGbcr || (curBmcr & A222_BMCR_ANENABLE) == 0u) {
            bmcr |= A222_BMCR_ANRESTART;
        }
        out->Bmcr = bmcr;
        return;
    }

    if (plan.Autoneg && plan.SpeedMbps == 1000u) {
        /* Restricted Auto-Negotiation: 1000BASE-T Full only */
        uint16_t newAnar = (uint16_t)((curAnar & (0xFFFFu ^ anarMask)) | pauseBits);
        uint16_t newGbcr = (uint16_t)((curGbcr & (0xFFFFu ^ gbcrMask)) | A222_GBCR_1000FULL);
        out->Anar = newAnar;
        out->Gbcr = newGbcr;
        out->WriteAnar = (newAnar != curAnar) ? A222_TRUE : A222_FALSE;
        out->WriteGbcr = (newGbcr != curGbcr) ? A222_TRUE : A222_FALSE;
        bmcr |= A222_BMCR_ANENABLE;
        if (out->WriteAnar || out->WriteGbcr || (curBmcr & A222_BMCR_ANENABLE) == 0u) {
            bmcr |= A222_BMCR_ANRESTART;
        }
        out->Bmcr = bmcr;
        return;
    }

    /* Forced 10M / 100M Half/Full */
    bmcr &= (uint16_t)(0xFFFFu ^ (A222_BMCR_ANENABLE | A222_BMCR_ANRESTART |
                                  A222_BMCR_SPEED1000 | A222_BMCR_SPEED100 | A222_BMCR_FULLDPLX));
    if (plan.SpeedMbps == 100u) {
        bmcr |= A222_BMCR_SPEED100;
    }
    if (plan.FullDuplex) {
        bmcr |= A222_BMCR_FULLDPLX;
    }
    out->Bmcr = bmcr;
    out->Anar = curAnar;
    out->Gbcr = curGbcr;
}

/* Unpack special-opcode 0x0034 / 0x0032 response descriptors into cumulative 64-bit
 * MAC stats counters. Returns number of counters accumulated. */
static inline uint16_t A222MacStatsUnpackAccumulate(
    const A222ProtoCmdDesc *descs,
    uint16_t descCount,
    uint64_t *accum,
    uint16_t maxRegs
) {
    uint16_t idx = 0u;
    uint16_t descIdx;
    uint16_t slot;

    if (descs == NULL || accum == NULL || descCount == 0u || maxRegs == 0u) {
        return 0u;
    }

    /* desc[0] holds 3 LE u64s in data[0..5]. */
    for (slot = 0u; slot < 3u && idx < maxRegs; slot++, idx++) {
        uint64_t val = (uint64_t)descs[0].data[slot * 2u] |
                       ((uint64_t)descs[0].data[slot * 2u + 1u] << 32);
        accum[idx] += val;
    }

    /* desc[1..descCount-1] have no 8-byte header: 32 bytes = 4 LE u64s each. */
    for (descIdx = 1u; descIdx < descCount && idx < maxRegs; descIdx++) {
        uint64_t raw[4];
        A222_MEMCPY(raw, &descs[descIdx], sizeof(raw));
        for (slot = 0u; slot < 4u && idx < maxRegs; slot++, idx++) {
            accum[idx] += raw[slot];
        }
    }

    return idx;
}

static inline uint16_t A222SfpEepromUnpackChunk(
    const A222ProtoCmdDesc descs[A222_SFP_CMD_DESC_NUM],
    uint8_t *dst,
    uint16_t dstCap,
    uint16_t chunkLen
) {
    uint16_t copied = 0u;
    uint16_t toCopy;
    uint16_t descIdx;

    if (descs == NULL || dst == NULL || dstCap == 0u || chunkLen == 0u) {
        return 0u;
    }
    if (chunkLen > A222_SFP_MAX_CHUNK_LEN) {
        chunkLen = A222_SFP_MAX_CHUNK_LEN;
    }
    if (chunkLen > dstCap) {
        chunkLen = dstCap;
    }

    /* desc[0].data: +0..1 offset, +2..3 readLen, +4..23 payload (20 bytes) */
    toCopy = (chunkLen < A222_SFP_BD0_DATA_LEN) ? chunkLen : A222_SFP_BD0_DATA_LEN;
    A222_MEMCPY(dst, ((const uint8_t *)descs[0].data) + 4u, toCopy);
    copied = (uint16_t)(copied + toCopy);

    for (descIdx = 1u; descIdx < A222_SFP_CMD_DESC_NUM && copied < chunkLen; descIdx++) {
        uint16_t rem = (uint16_t)(chunkLen - copied);
        toCopy = (rem < A222_SFP_BDX_DATA_LEN) ? rem : A222_SFP_BDX_DATA_LEN;
        A222_MEMCPY(dst + copied, (const uint8_t *)descs[descIdx].data, toCopy);
        copied = (uint16_t)(copied + toCopy);
    }

    return copied;
}

#endif /* A222_PROTO_H */
