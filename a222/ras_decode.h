// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef A222_RAS_DECODE_H
#define A222_RAS_DECODE_H

/* Pure-C HNS3 v2 (rev 0x21) RAS & MSI-X hardware error decoder and ring log.
 * Compiles cleanly under both WDK kernel mode and user-mode ISO C11. */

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

#include "a222_proto.h"

#ifndef A222_CMD_FLAG_IN
#define A222_CMD_FLAG_IN      (1u << 0)
#endif
#ifndef A222_CMD_FLAG_OUT
#define A222_CMD_FLAG_OUT     (1u << 1)
#endif
#ifndef A222_CMD_FLAG_NEXT
#define A222_CMD_FLAG_NEXT    (1u << 2)
#endif
#ifndef A222_CMD_FLAG_WR
#define A222_CMD_FLAG_WR      (1u << 3)
#endif
#ifndef A222_CMD_FLAG_NO_INTR
#define A222_CMD_FLAG_NO_INTR (1u << 4)
#endif

/* ---------- HNS3 v2 (rev 0x21) RAS & MSI-X MMIO register masks ---------- */

#define A222_VECTOR0_MSIX_ERR_MASK       0x0001FF00u /* in 0x20800 MISC_VECTOR_INT_STS */
#define A222_RAS_NFE_MASK                0x0000FF00u /* in 0x20B00 RAS_PF_OTHER_INT_STS */
#define A222_RAS_ROCEE_ERR_MASK          0x03000000u /* in 0x20B00 RAS_PF_OTHER_INT_STS */
#define A222_RAS_ERR_MASK                (A222_RAS_NFE_MASK | A222_RAS_ROCEE_ERR_MASK)
#define A222_PF_OTHER_ALL_MSIX_ERR_BIT   (1u << 6)   /* in 0x20600 PF_OTHER_INT_REG */

/* ---------- HNS3 v2 RAS & MSI-X CSQ opcodes ---------- */

/* Error interrupt enable opcodes */
#define A222_OPC_MAC_COMMON_INT_EN        0x030Eu
#define A222_OPC_QUERY_MAC_TNL_INT        0x0310u
#define A222_OPC_MAC_TNL_INT_EN           0x0311u
#define A222_OPC_CLEAR_MAC_TNL_INT        0x0312u
#define A222_OPC_TM_SCH_ECC_INT_EN        0x0829u
#define A222_OPC_SSU_ECC_INT_CMD          0x0989u
#define A222_OPC_SSU_COMMON_INT_CMD       0x098Cu
#define A222_OPC_PPU_MPF_ECC_INT_CMD      0x0B40u
#define A222_OPC_PPU_MPF_OTHER_INT_CMD    0x0B41u
#define A222_OPC_PPU_PF_OTHER_INT_CMD     0x0B42u
#define A222_OPC_PPU_PF_OTHER_INT_DFX     0x0B4Au
#define A222_OPC_COMMON_ECC_INT_CFG       0x1505u
#define A222_OPC_IGU_EGU_TNL_INT_EN       0x1803u
#define A222_OPC_IGU_COMMON_INT_EN        0x1806u
#define A222_OPC_TM_QCN_MEM_INT_CFG       0x1A14u
#define A222_OPC_PPP_CMD0_INT_CMD         0x2100u
#define A222_OPC_PPP_CMD1_INT_CMD         0x2101u
#define A222_OPC_NCSI_INT_EN              0x2401u

/* RAS query/clear opcodes (0x1511 / 0x1512 are special bulk opcodes) */
#define A222_OPC_QUERY_RAS_INT_STS_BD_NUM 0x1510u
#define A222_OPC_QUERY_CLEAR_MPF_RAS_INT  0x1511u
#define A222_OPC_QUERY_CLEAR_PF_RAS_INT   0x1512u

/* MSI-X query/clear opcodes (0x1514 / 0x1515 are special bulk opcodes) */
#define A222_OPC_QUERY_MSIX_INT_STS_BD_NUM 0x1513u
#define A222_OPC_QUERY_CLEAR_MPF_MSIX_INT  0x1514u
#define A222_OPC_QUERY_CLEAR_PF_MSIX_INT   0x1515u

/* RoCEE RAS opcodes */
#define A222_OPC_CONFIG_ROCEE_RAS_INT_EN   0x1580u
#define A222_OPC_QUERY_CLEAR_ROCEE_RAS_INT 0x1581u

/* Firmware BD count bounds */
#define A222_RAS_MPF_MIN_BD_NUM           10u
#define A222_RAS_PF_MIN_BD_NUM            4u
#define A222_MSIX_MPF_MIN_BD_NUM          10u
#define A222_MSIX_PF_MIN_BD_NUM           4u
#define A222_RAS_MAX_BD_NUM               64u

/* ---------- Enable bitmasks for HNS3 v2 module error configuration ---------- */

#define A222_IMP_TCM_ECC_INT_EN           0xFFFF0000u
#define A222_IMP_ITCM4_ECC_INT_EN         0x00000300u
#define A222_CMDQ_NIC_ECC_INT_EN          0x0000FFFFu
#define A222_CMDQ_ROCEE_ECC_INT_EN        0xFFFF0000u
#define A222_IMP_RD_POISON_INT_EN         0x00000100u
#define A222_TQP_ECC_INT_EN               0x00000FFFu
#define A222_MSIX_SRAM_ECC_INT_EN         0x0F000000u

#define A222_IGU_ERR_INT_EN               0x0000000Fu
#define A222_IGU_ERR_INT_TYPE             0x00000660u
#define A222_IGU_ERR_INT_EN_MASK          0x0000000Fu
#define A222_IGU_TNL_ERR_INT_EN           0x0002AABFu
#define A222_IGU_TNL_ERR_INT_EN_MASK      0x0000003Fu
#define A222_NCSI_ERR_INT_EN              0x00000003u

#define A222_PPP_MPF_ECC_INT0_EN          0xFFFFFFFFu
#define A222_PPP_MPF_ECC_INT1_EN          0xFFFFFFFFu
#define A222_PPP_PF_ERR_INT_EN            0x00000003u
#define A222_PPP_MPF_ECC_INT2_EN          0x0000003Fu
#define A222_PPP_MPF_ECC_INT3_EN          0x0000003Fu

#define A222_TM_SCH_ECC_ERR_INT_EN        0x00000003u
#define A222_TM_QCN_ERR_INT_TYPE          0x00000029u
#define A222_TM_QCN_FIFO_INT_EN           0x00FFFF00u
#define A222_TM_QCN_MEM_ERR_INT_EN        0x00FFFFFFu

#define A222_MAC_COMMON_ERR_INT_EN        0x000107FFu
#define A222_MAC_TNL_INT_EN_MASK          0x000003FFu
#define A222_MAC_TNL_INT_CLR_MASK         0x000003FFu

#define A222_PPU_MPF_ABNORMAL_INT0_EN     0xFFFFFFFFu
#define A222_PPU_MPF_ABNORMAL_INT1_EN     0xFFFFFFFFu
#define A222_PPU_MPF_ABNORMAL_INT2_EN     0x3FFF3FFFu
#define A222_PPU_MPF_ABNORMAL_INT2_EN2    0x0000000Bu
#define A222_PPU_MPF_ABNORMAL_INT3_EN     0x000000FFu
#define A222_PPU_MPF_ABNORMAL_INT3_MASK   0x00FF0000u
#define A222_PPU_PF_ABNORMAL_INT_EN       0x0000003Fu

#define A222_SSU_1BIT_ECC_INT_EN          0xFFFFFFFFu
#define A222_SSU_MBIT_ECC_INT_EN          0xFFFFFFFFu
#define A222_SSU_BIT32_ECC_INT_EN         0x00000101u
#define A222_SSU_COMMON_INT_EN            0x000003FFu
#define A222_SSU_PORT_BASED_INT_EN        0x00000BFFu
#define A222_SSU_PORT_BASED_INT_EN_MASK   0x0BFF0000u
#define A222_SSU_FIFO_OVERFLOW_INT_EN     0x00FFFFFFu

#define A222_ROCEE_RAS_NFE_INT_EN         0x0000000Fu
#define A222_ROCEE_RAS_CE_INT_EN          0x00000001u

/* ---------- Status register masks used during decode ---------- */

#define A222_RAS_IMP_TCM_ECC_NONE_MASK        0x0002AAAAu /* bits 1,3,5,7,9,11,13,15,17 */
#define A222_RAS_CMDQ_MEM_ECC_NONE_MASK       0xAAAAAAAAu /* odd bits 1..31 */
#define A222_RAS_IMP_RD_POISON_NONE_MASK      0x00000001u /* bit 0 */
#define A222_RAS_TQP_INT_ECC_NONE_MASK        0x00000FC0u /* bits 6..11 */
#define A222_RAS_MSIX_SRAM_ECC_NONE_MASK      0x0000000Au /* bits 1,3 */

#define A222_RAS_SSU_ECC_MBIT0_GLOBAL_MASK    0xFFFFFFFFu /* bits 0..31 */
#define A222_RAS_SSU_ECC_MBIT1_GLOBAL_MASK    0x00000001u /* bit 0 (mem32) */
#define A222_RAS_SSU_COMMON_VALID_MASK        0x000003FFu /* bits 0..9 */
#define A222_RAS_SSU_COMMON_NONE_MASK         0x00000003u /* bits 0..1 */
#define A222_RAS_SSU_COMMON_GLOBAL_MASK       0x000003FCu /* bits 2..9 */

#define A222_RAS_IGU_INT_VALID_MASK           0x0000000Fu /* bits 0..3 */
#define A222_RAS_IGU_INT_GLOBAL_MASK          0x00000005u /* bits 0,2 */

#define A222_RAS_PPP_MPF_ST1_GLOBAL_MASK      0x7FFFFFFFu /* bits 0..30 */
#define A222_RAS_PPP_MPF_ST3_GLOBAL_MASK      0x0000003Fu /* bits 0..5 */

#define A222_RAS_PPU_MPF_ST1_GLOBAL_MASK      0xFFFFFFFFu /* any bit */
#define A222_RAS_PPU_MPF_ST2_NONE_MASK        0x60000000u /* bits 29,30 */
#define A222_RAS_PPU_MPF_ST2_GLOBAL_MASK      0x9FFFE000u /* bits 13..28,31 */
#define A222_RAS_PPU_MPF_ST2_MSIX_NONE_MASK   0x20000000u /* bit 29 (rx_q_search_miss) */
#define A222_RAS_PPU_MPF_ST3_VALID_MASK       0x000000FFu /* bits 0..7 */
#define A222_RAS_PPU_MPF_ST3_GLOBAL_MASK      0x000000F0u /* bits 4..7 */

#define A222_RAS_TM_SCH_GLOBAL_MASK           0xFFFFFFFEu /* bits 1..31 */
#define A222_RAS_QCN_FIFO_GLOBAL_MASK         0x0003FFFFu /* bits 0..17 */
#define A222_RAS_QCN_ECC_VALID_MASK           0x003FFFFFu /* bits 0..21 */
#define A222_RAS_QCN_ECC_GLOBAL_MASK          0x002AAAAAu /* odd bits 1..21 */
#define A222_RAS_NCSI_ECC_VALID_MASK          0x00000003u /* bits 0..1 */
#define A222_RAS_NCSI_ECC_NONE_MASK           0x00000002u /* bit 1 */

#define A222_RAS_SSU_PORT_FUNC_MASK           0x00000001u /* bit 0 (roc_pkt_without_key_port) */
#define A222_RAS_SSU_PORT_NONE_MASK           0x00000200u /* bit 9 (low_water_line_err_port) */
#define A222_RAS_SSU_PORT_GLOBAL_MASK         0x00007DFEu /* bits 1..8, 10..14 */
#define A222_RAS_SSU_PORT_MSIX_MASK           0x00007BFFu /* bits 0..9, 11..14 */
#define A222_RAS_SSU_FIFO_GLOBAL_MASK         0x00FFFFFFu /* bits 0..23 */
#define A222_RAS_SSU_ETS_TCG_GLOBAL_MASK      0x0000000Fu /* bits 0..3 */

#define A222_RAS_IGU_EGU_TNL_GLOBAL_MASK      0x0000003Fu /* bits 0..5 */

#define A222_RAS_PPU_PF_VALID_MASK            0x0000003Fu /* bits 0..5 */
#define A222_RAS_PPU_PF_NONE_MASK             0x00000026u /* bits 1,2,5 */
#define A222_RAS_PPU_PF_FUNC_MASK             0x00000019u /* bits 0,3,4 */
#define A222_RAS_PPU_PF_MSIX_FUNC_MASK        0x00000001u /* bit 0 (over_8bd_no_fe) */
#define A222_RAS_PPU_PF_OVER_8BD_BIT          0x00000001u /* bit 0 */

#define A222_RAS_MAC_AFIFO_NONE_MASK          0x00000055u /* bits 0,2,4,6 (1-bit ECC) */
#define A222_RAS_MAC_AFIFO_GLOBAL_MASK        0x00003FAAu /* bits 1,3,5,7,8..13 */

#define A222_RAS_PPP_PF_NONE_MASK             0x00000003u /* bits 0..1 */

#define A222_RAS_ROCEE_AXI_FUNC_MASK          0x00000003u /* bits 0..1 (rresp/bresp) */
#define A222_RAS_ROCEE_ECC_GLOBAL_MASK        0x00000004u /* bit 2 (2-bit ECC) */
#define A222_RAS_ROCEE_OVF_NONE_MASK          0x00000008u /* bit 3 (overflow) */

/* ---------- Enums & shared log structures ---------- */

typedef enum A222RasResetLevel {
    A222_RAS_RESET_NONE   = 0u,
    A222_RAS_RESET_FUNC   = 1u,
    A222_RAS_RESET_GLOBAL = 2u
} A222RasResetLevel;

typedef enum A222RasSource {
    A222_RAS_SRC_MPF_RAS   = 1u,
    A222_RAS_SRC_PF_RAS    = 2u,
    A222_RAS_SRC_MPF_MSIX  = 3u,
    A222_RAS_SRC_PF_MSIX   = 4u,
    A222_RAS_SRC_MAC_TNL   = 5u,
    A222_RAS_SRC_ROCEE_RAS = 6u
} A222RasSource;

typedef enum A222RasModule {
    A222_RAS_MOD_COMMON  = 0u,
    A222_RAS_MOD_IGU_EGU = 1u,
    A222_RAS_MOD_PPP     = 2u,
    A222_RAS_MOD_PPU     = 3u,
    A222_RAS_MOD_SSU     = 4u,
    A222_RAS_MOD_TM_SCH  = 5u,
    A222_RAS_MOD_TM_QCN  = 6u,
    A222_RAS_MOD_MAC     = 7u,
    A222_RAS_MOD_NCSI    = 8u,
    A222_RAS_MOD_ROCEE   = 9u,
    A222_RAS_MOD_COUNT   = 10u
} A222RasModule;

typedef enum A222RasRegId {
    A222_RAS_REG_UNKNOWN          = 0u,
    A222_RAS_REG_IMP_TCM_ECC      = 1u,
    A222_RAS_REG_CMDQ_MEM_ECC     = 2u,
    A222_RAS_REG_IMP_RD_POISON    = 3u,
    A222_RAS_REG_TQP_INT_ECC      = 4u,
    A222_RAS_REG_MSIX_SRAM_ECC    = 5u,
    A222_RAS_REG_SSU_ECC_MBIT_0   = 6u,
    A222_RAS_REG_SSU_ECC_MBIT_1   = 7u,
    A222_RAS_REG_SSU_COMMON_ERR   = 8u,
    A222_RAS_REG_IGU_INT          = 9u,
    A222_RAS_REG_PPP_MPF_ST1      = 10u,
    A222_RAS_REG_PPP_MPF_ST3      = 11u,
    A222_RAS_REG_PPU_MPF_ST1      = 12u,
    A222_RAS_REG_PPU_MPF_ST2      = 13u,
    A222_RAS_REG_PPU_MPF_ST3      = 14u,
    A222_RAS_REG_TM_SCH_RINT      = 15u,
    A222_RAS_REG_QCN_FIFO_RINT    = 16u,
    A222_RAS_REG_QCN_ECC_RINT     = 17u,
    A222_RAS_REG_NCSI_ECC         = 18u,
    A222_RAS_REG_SSU_PORT_BASED   = 19u,
    A222_RAS_REG_SSU_FIFO_OVF     = 20u,
    A222_RAS_REG_SSU_ETS_TCG      = 21u,
    A222_RAS_REG_IGU_EGU_TNL      = 22u,
    A222_RAS_REG_PPU_PF_ST0       = 23u,
    A222_RAS_REG_MAC_AFIFO_TNL    = 24u,
    A222_RAS_REG_PPP_PF_ST0       = 25u,
    A222_RAS_REG_MAC_TNL_INT      = 26u,
    A222_RAS_REG_ROCEE_RAS_STS    = 27u
} A222RasRegId;

#define A222_RAS_LOG_CAPACITY  32u
#define A222_RAS_MODULE_SLOTS  16u

typedef struct A222RasEvent {
    uint64_t Seq;
    uint64_t Timestamp100ns;
    uint8_t  Source;
    uint8_t  Module;
    uint8_t  ResetLevel;
    uint8_t  Reserved;
    uint32_t RegIndex;
    uint32_t RawMask;
    uint32_t BitMask;
} A222RasEvent;

A222_STATIC_ASSERT(sizeof(A222RasEvent) == 32, "A222RasEvent must be 32 bytes");

typedef struct A222RasLog {
    uint64_t TotalEvents;
    uint64_t NonFatalCount;
    uint64_t FuncResetCount;
    uint64_t GlobalResetCount;
    uint64_t ModuleCounts[A222_RAS_MODULE_SLOTS];
    uint32_t LastMpfRasMask;
    uint32_t LastPfRasMask;
    uint32_t LastMsixMask;
    uint32_t Head;
    uint32_t Count;
    uint32_t Reserved;
    A222RasEvent Events[A222_RAS_LOG_CAPACITY];
} A222RasLog;

A222_STATIC_ASSERT(sizeof(A222RasLog) == 1208, "A222RasLog layout must stay fixed");

/* ---------- Helper utilities ---------- */

static inline A222Bool A222RasIsSpecialBulkOpcode(uint16_t opcode) {
    return (opcode == A222_OPC_QUERY_CLEAR_MPF_RAS_INT ||
            opcode == A222_OPC_QUERY_CLEAR_PF_RAS_INT ||
            opcode == A222_OPC_QUERY_CLEAR_MPF_MSIX_INT ||
            opcode == A222_OPC_QUERY_CLEAR_PF_MSIX_INT ||
            opcode == 0x1517u)
               ? A222_TRUE
               : A222_FALSE;
}

static inline uint32_t A222RasClampBdNum(
    uint32_t rawBdNum,
    uint32_t minBdNum,
    uint32_t maxBdNum
) {
    if (rawBdNum < minBdNum || maxBdNum < minBdNum) {
        return 0u;
    }
    return (rawBdNum > maxBdNum) ? maxBdNum : rawBdNum;
}

static inline uint8_t A222RasMergeResetLevel(uint8_t a, uint8_t b) {
    if (a > (uint8_t)A222_RAS_RESET_GLOBAL) {
        a = (uint8_t)A222_RAS_RESET_GLOBAL;
    }
    if (b > (uint8_t)A222_RAS_RESET_GLOBAL) {
        b = (uint8_t)A222_RAS_RESET_GLOBAL;
    }
    return (a >= b) ? a : b;
}

static inline const char *A222RasModuleName(uint8_t module) {
    switch (module) {
    case A222_RAS_MOD_COMMON:  return "COMMON";
    case A222_RAS_MOD_IGU_EGU: return "IGU_EGU";
    case A222_RAS_MOD_PPP:     return "PPP";
    case A222_RAS_MOD_PPU:     return "PPU";
    case A222_RAS_MOD_SSU:     return "SSU";
    case A222_RAS_MOD_TM_SCH:  return "TM_SCH";
    case A222_RAS_MOD_TM_QCN:  return "TM_QCN";
    case A222_RAS_MOD_MAC:     return "MAC";
    case A222_RAS_MOD_NCSI:    return "NCSI";
    case A222_RAS_MOD_ROCEE:   return "ROCEE";
    default:                   return "UNKNOWN";
    }
}

static inline const char *A222RasResetLevelName(uint8_t level) {
    switch (level) {
    case A222_RAS_RESET_NONE:   return "NONE";
    case A222_RAS_RESET_FUNC:   return "FUNC_RESET";
    case A222_RAS_RESET_GLOBAL: return "GLOBAL_RESET";
    default:                    return "UNKNOWN";
    }
}

static inline const char *A222RasSourceName(uint8_t source) {
    switch (source) {
    case A222_RAS_SRC_MPF_RAS:   return "MPF_RAS";
    case A222_RAS_SRC_PF_RAS:    return "PF_RAS";
    case A222_RAS_SRC_MPF_MSIX:  return "MPF_MSIX";
    case A222_RAS_SRC_PF_MSIX:   return "PF_MSIX";
    case A222_RAS_SRC_MAC_TNL:   return "MAC_TNL";
    case A222_RAS_SRC_ROCEE_RAS: return "ROCEE_RAS";
    default:                     return "UNKNOWN";
    }
}

static inline const char *A222RasRegName(uint32_t regIndex) {
    switch (regIndex) {
    case A222_RAS_REG_IMP_TCM_ECC:    return "IMP_TCM_ECC_INT_STS";
    case A222_RAS_REG_CMDQ_MEM_ECC:   return "CMDQ_MEM_ECC_INT_STS";
    case A222_RAS_REG_IMP_RD_POISON:  return "IMP_RD_POISON_INT_STS";
    case A222_RAS_REG_TQP_INT_ECC:    return "TQP_INT_ECC_INT_STS";
    case A222_RAS_REG_MSIX_SRAM_ECC:  return "MSIX_ECC_INT_STS";
    case A222_RAS_REG_SSU_ECC_MBIT_0: return "SSU_ECC_MULTI_BIT_INT_0";
    case A222_RAS_REG_SSU_ECC_MBIT_1: return "SSU_ECC_MULTI_BIT_INT_1";
    case A222_RAS_REG_SSU_COMMON_ERR: return "SSU_COMMON_ERR_INT";
    case A222_RAS_REG_IGU_INT:        return "IGU_INT_STS";
    case A222_RAS_REG_PPP_MPF_ST1:    return "PPP_MPF_ABNORMAL_INT_ST1";
    case A222_RAS_REG_PPP_MPF_ST3:    return "PPP_MPF_ABNORMAL_INT_ST3";
    case A222_RAS_REG_PPU_MPF_ST1:    return "PPU_MPF_ABNORMAL_INT_ST1";
    case A222_RAS_REG_PPU_MPF_ST2:    return "PPU_MPF_ABNORMAL_INT_ST2";
    case A222_RAS_REG_PPU_MPF_ST3:    return "PPU_MPF_ABNORMAL_INT_ST3";
    case A222_RAS_REG_TM_SCH_RINT:    return "TM_SCH_RINT";
    case A222_RAS_REG_QCN_FIFO_RINT:  return "QCN_FIFO_RINT";
    case A222_RAS_REG_QCN_ECC_RINT:   return "QCN_ECC_RINT";
    case A222_RAS_REG_NCSI_ECC:       return "NCSI_ECC_INT_RPT";
    case A222_RAS_REG_SSU_PORT_BASED: return "SSU_PORT_BASED_ERR_INT";
    case A222_RAS_REG_SSU_FIFO_OVF:   return "SSU_FIFO_OVERFLOW_INT";
    case A222_RAS_REG_SSU_ETS_TCG:    return "SSU_ETS_TCG_INT";
    case A222_RAS_REG_IGU_EGU_TNL:    return "IGU_EGU_TNL_INT_STS";
    case A222_RAS_REG_PPU_PF_ST0:     return "PPU_PF_ABNORMAL_INT_ST0";
    case A222_RAS_REG_MAC_AFIFO_TNL:  return "MAC_AFIFO_TNL_INT_R";
    case A222_RAS_REG_PPP_PF_ST0:     return "PPP_PF_ABNORMAL_INT_ST0";
    case A222_RAS_REG_MAC_TNL_INT:    return "MAC_TNL_INT_STS";
    case A222_RAS_REG_ROCEE_RAS_STS:  return "ROCEE_RAS_INT_STS";
    default:                          return "UNKNOWN_REG";
    }
}

/* Read raw 32-bit word [0..7] from bulk descriptor desc[k] (k >= 1), where the
 * entire 32-byte descriptor carries raw register values with no 8-byte header. */
static inline uint32_t A222RasReadBulkWord(
    const A222ProtoCmdDesc *desc,
    uint32_t wordIndex
) {
    uint32_t rawWords[8];

    if (desc == NULL || wordIndex >= 8u) {
        return 0u;
    }
    A222_MEMCPY(rawWords, desc, sizeof(rawWords));
    return rawWords[wordIndex];
}

/* Write raw 32-bit word [0..7] into bulk descriptor desc[k] (k >= 1). */
static inline void A222RasWriteBulkWord(
    A222ProtoCmdDesc *desc,
    uint32_t wordIndex,
    uint32_t value
) {
    uint32_t rawWords[8];

    if (desc == NULL || wordIndex >= 8u) {
        return;
    }
    A222_MEMCPY(rawWords, desc, sizeof(rawWords));
    rawWords[wordIndex] = value;
    A222_MEMCPY(desc, rawWords, sizeof(rawWords));
}

static inline void A222RasLogInit(A222RasLog *log) {
    if (log != NULL) {
        A222_MEMZERO(log, sizeof(*log));
    }
}

static inline void A222RasLogRecord(
    A222RasLog *log,
    uint64_t now100ns,
    uint8_t source,
    uint8_t module,
    uint8_t resetLevel,
    uint32_t regIndex,
    uint32_t rawMask,
    uint32_t bitMask
) {
    A222RasEvent *slot;
    uint32_t idx;

    if (log == NULL || bitMask == 0u) {
        return;
    }

    log->TotalEvents++;
    if (resetLevel == (uint8_t)A222_RAS_RESET_GLOBAL) {
        log->GlobalResetCount++;
    } else if (resetLevel == (uint8_t)A222_RAS_RESET_FUNC) {
        log->FuncResetCount++;
    } else {
        log->NonFatalCount++;
    }

    if (module < A222_RAS_MODULE_SLOTS) {
        log->ModuleCounts[module]++;
    }

    idx = log->Head % A222_RAS_LOG_CAPACITY;
    slot = &log->Events[idx];
    slot->Seq = log->TotalEvents;
    slot->Timestamp100ns = now100ns;
    slot->Source = source;
    slot->Module = module;
    slot->ResetLevel = resetLevel;
    slot->Reserved = 0u;
    slot->RegIndex = regIndex;
    slot->RawMask = rawMask;
    slot->BitMask = bitMask;

    log->Head = (idx + 1u) % A222_RAS_LOG_CAPACITY;
    if (log->Count < A222_RAS_LOG_CAPACITY) {
        log->Count++;
    }
}

/* Retrieve event by chronological index [0 .. log->Count - 1] (0 = oldest). */
static inline const A222RasEvent *A222RasLogGetEvent(
    const A222RasLog *log,
    uint32_t chronologicalIdx
) {
    uint32_t oldestIdx;
    uint32_t count;

    if (log == NULL || log->Count == 0u) {
        return NULL;
    }
    count = (log->Count > A222_RAS_LOG_CAPACITY) ? A222_RAS_LOG_CAPACITY : log->Count;
    if (chronologicalIdx >= count) {
        return NULL;
    }
    oldestIdx = ((log->Head % A222_RAS_LOG_CAPACITY) + A222_RAS_LOG_CAPACITY - count) %
                A222_RAS_LOG_CAPACITY;
    return &log->Events[(oldestIdx + chronologicalIdx) % A222_RAS_LOG_CAPACITY];
}

/* Classify one status register word into NONE / FUNC / GLOBAL buckets and
 * append one event per non-empty bucket. Returns highest reset level seen. */
static inline uint8_t A222RasDecodeRegWord(
    uint32_t rawStatus,
    uint32_t noneMask,
    uint32_t funcMask,
    uint32_t globalMask,
    uint8_t source,
    uint8_t module,
    uint32_t regIndex,
    A222RasLog *log,
    uint64_t now100ns,
    uint32_t *outMatchedBits
) {
    uint8_t level = (uint8_t)A222_RAS_RESET_NONE;
    uint32_t hitNone = rawStatus & noneMask;
    uint32_t hitFunc = rawStatus & funcMask;
    uint32_t hitGlobal = rawStatus & globalMask;
    uint32_t totalMatched = hitNone | hitFunc | hitGlobal;

    if (outMatchedBits != NULL) {
        *outMatchedBits |= totalMatched;
    }

    if (hitNone != 0u) {
        A222RasLogRecord(
            log,
            now100ns,
            source,
            module,
            (uint8_t)A222_RAS_RESET_NONE,
            regIndex,
            rawStatus,
            hitNone
        );
    }
    if (hitFunc != 0u) {
        A222RasLogRecord(
            log,
            now100ns,
            source,
            module,
            (uint8_t)A222_RAS_RESET_FUNC,
            regIndex,
            rawStatus,
            hitFunc
        );
        level = A222RasMergeResetLevel(level, (uint8_t)A222_RAS_RESET_FUNC);
    }
    if (hitGlobal != 0u) {
        A222RasLogRecord(
            log,
            now100ns,
            source,
            module,
            (uint8_t)A222_RAS_RESET_GLOBAL,
            regIndex,
            rawStatus,
            hitGlobal
        );
        level = A222RasMergeResetLevel(level, (uint8_t)A222_RAS_RESET_GLOBAL);
    }

    return level;
}

/* ---------- Clear descriptor preparation (W1C) ---------- */

/* Prepare bulk query response descriptors for write-1-to-clear submission.
 * Overwrites flags cleanly to NO_INTR | IN (clearing WR and any firmware
 * response bits such as OUT) and zeroes ret/reserved on desc[0] while
 * preserving opcode, desc[0].data[0..5], and every raw register byte in
 * desc[1..bdNum-1]. */
static inline void A222RasPrepareClearDescs(
    A222ProtoCmdDesc *descs,
    uint32_t bdNum
) {
    if (descs == NULL || bdNum == 0u) {
        return;
    }

    descs[0].flags = (uint16_t)(A222_CMD_FLAG_NO_INTR | A222_CMD_FLAG_IN);
    descs[0].ret = 0u;
    descs[0].reserved = 0u;
}

/* ---------- Bulk hardware error decoders ---------- */

/* Decode 0x1511 MPF RAS bulk response (requires bdNum >= 10). */
static inline uint8_t A222RasDecodeMpfRas(
    const A222ProtoCmdDesc *descs,
    uint32_t bdNum,
    A222RasLog *log,
    uint64_t now100ns
) {
    uint8_t level = (uint8_t)A222_RAS_RESET_NONE;
    uint32_t matchedSummary = 0u;
    uint32_t regVal;

    if (descs == NULL || bdNum < A222_RAS_MPF_MIN_BD_NUM) {
        return (uint8_t)A222_RAS_RESET_NONE;
    }

    /* desc[0].data[0..4]: HNS common errors */
    level = A222RasMergeResetLevel(
        level,
        A222RasDecodeRegWord(
            descs[0].data[0],
            A222_RAS_IMP_TCM_ECC_NONE_MASK, 0u, 0u,
            (uint8_t)A222_RAS_SRC_MPF_RAS, (uint8_t)A222_RAS_MOD_COMMON,
            (uint32_t)A222_RAS_REG_IMP_TCM_ECC, log, now100ns, &matchedSummary
        )
    );
    level = A222RasMergeResetLevel(
        level,
        A222RasDecodeRegWord(
            descs[0].data[1],
            A222_RAS_CMDQ_MEM_ECC_NONE_MASK, 0u, 0u,
            (uint8_t)A222_RAS_SRC_MPF_RAS, (uint8_t)A222_RAS_MOD_COMMON,
            (uint32_t)A222_RAS_REG_CMDQ_MEM_ECC, log, now100ns, &matchedSummary
        )
    );
    level = A222RasMergeResetLevel(
        level,
        A222RasDecodeRegWord(
            descs[0].data[2],
            A222_RAS_IMP_RD_POISON_NONE_MASK, 0u, 0u,
            (uint8_t)A222_RAS_SRC_MPF_RAS, (uint8_t)A222_RAS_MOD_COMMON,
            (uint32_t)A222_RAS_REG_IMP_RD_POISON, log, now100ns, &matchedSummary
        )
    );
    level = A222RasMergeResetLevel(
        level,
        A222RasDecodeRegWord(
            descs[0].data[3],
            A222_RAS_TQP_INT_ECC_NONE_MASK, 0u, 0u,
            (uint8_t)A222_RAS_SRC_MPF_RAS, (uint8_t)A222_RAS_MOD_COMMON,
            (uint32_t)A222_RAS_REG_TQP_INT_ECC, log, now100ns, &matchedSummary
        )
    );
    level = A222RasMergeResetLevel(
        level,
        A222RasDecodeRegWord(
            descs[0].data[4],
            A222_RAS_MSIX_SRAM_ECC_NONE_MASK, 0u, 0u,
            (uint8_t)A222_RAS_SRC_MPF_RAS, (uint8_t)A222_RAS_MOD_COMMON,
            (uint32_t)A222_RAS_REG_MSIX_SRAM_ECC, log, now100ns, &matchedSummary
        )
    );

    /* desc[2] raw words 2..4: SSU errors */
    regVal = A222RasReadBulkWord(&descs[2], 2u);
    level = A222RasMergeResetLevel(
        level,
        A222RasDecodeRegWord(
            regVal,
            0u, 0u, A222_RAS_SSU_ECC_MBIT0_GLOBAL_MASK,
            (uint8_t)A222_RAS_SRC_MPF_RAS, (uint8_t)A222_RAS_MOD_SSU,
            (uint32_t)A222_RAS_REG_SSU_ECC_MBIT_0, log, now100ns, &matchedSummary
        )
    );

    regVal = A222RasReadBulkWord(&descs[2], 3u) & A222_RAS_SSU_ECC_MBIT1_GLOBAL_MASK;
    level = A222RasMergeResetLevel(
        level,
        A222RasDecodeRegWord(
            regVal,
            0u, 0u, A222_RAS_SSU_ECC_MBIT1_GLOBAL_MASK,
            (uint8_t)A222_RAS_SRC_MPF_RAS, (uint8_t)A222_RAS_MOD_SSU,
            (uint32_t)A222_RAS_REG_SSU_ECC_MBIT_1, log, now100ns, &matchedSummary
        )
    );

    regVal = A222RasReadBulkWord(&descs[2], 4u) & A222_RAS_SSU_COMMON_VALID_MASK;
    level = A222RasMergeResetLevel(
        level,
        A222RasDecodeRegWord(
            regVal,
            A222_RAS_SSU_COMMON_NONE_MASK, 0u, A222_RAS_SSU_COMMON_GLOBAL_MASK,
            (uint8_t)A222_RAS_SRC_MPF_RAS, (uint8_t)A222_RAS_MOD_SSU,
            (uint32_t)A222_RAS_REG_SSU_COMMON_ERR, log, now100ns, &matchedSummary
        )
    );

    /* desc[3] raw word 0: IGU common errors */
    regVal = A222RasReadBulkWord(&descs[3], 0u) & A222_RAS_IGU_INT_VALID_MASK;
    level = A222RasMergeResetLevel(
        level,
        A222RasDecodeRegWord(
            regVal,
            0u, 0u, A222_RAS_IGU_INT_GLOBAL_MASK,
            (uint8_t)A222_RAS_SRC_MPF_RAS, (uint8_t)A222_RAS_MOD_IGU_EGU,
            (uint32_t)A222_RAS_REG_IGU_INT, log, now100ns, &matchedSummary
        )
    );

    /* desc[4] raw words 1, 3: PPP MPF errors */
    regVal = A222RasReadBulkWord(&descs[4], 1u);
    level = A222RasMergeResetLevel(
        level,
        A222RasDecodeRegWord(
            regVal,
            0u, 0u, A222_RAS_PPP_MPF_ST1_GLOBAL_MASK,
            (uint8_t)A222_RAS_SRC_MPF_RAS, (uint8_t)A222_RAS_MOD_PPP,
            (uint32_t)A222_RAS_REG_PPP_MPF_ST1, log, now100ns, &matchedSummary
        )
    );

    regVal = A222RasReadBulkWord(&descs[4], 3u) & A222_RAS_PPP_MPF_ST3_GLOBAL_MASK;
    level = A222RasMergeResetLevel(
        level,
        A222RasDecodeRegWord(
            regVal,
            0u, 0u, A222_RAS_PPP_MPF_ST3_GLOBAL_MASK,
            (uint8_t)A222_RAS_SRC_MPF_RAS, (uint8_t)A222_RAS_MOD_PPP,
            (uint32_t)A222_RAS_REG_PPP_MPF_ST3, log, now100ns, &matchedSummary
        )
    );

    /* desc[5] raw words 1..3: PPU MPF errors */
    regVal = A222RasReadBulkWord(&descs[5], 1u);
    level = A222RasMergeResetLevel(
        level,
        A222RasDecodeRegWord(
            regVal,
            0u, 0u, A222_RAS_PPU_MPF_ST1_GLOBAL_MASK,
            (uint8_t)A222_RAS_SRC_MPF_RAS, (uint8_t)A222_RAS_MOD_PPU,
            (uint32_t)A222_RAS_REG_PPU_MPF_ST1, log, now100ns, &matchedSummary
        )
    );

    regVal = A222RasReadBulkWord(&descs[5], 2u);
    level = A222RasMergeResetLevel(
        level,
        A222RasDecodeRegWord(
            regVal,
            A222_RAS_PPU_MPF_ST2_NONE_MASK, 0u, A222_RAS_PPU_MPF_ST2_GLOBAL_MASK,
            (uint8_t)A222_RAS_SRC_MPF_RAS, (uint8_t)A222_RAS_MOD_PPU,
            (uint32_t)A222_RAS_REG_PPU_MPF_ST2, log, now100ns, &matchedSummary
        )
    );

    regVal = A222RasReadBulkWord(&descs[5], 3u) & A222_RAS_PPU_MPF_ST3_VALID_MASK;
    level = A222RasMergeResetLevel(
        level,
        A222RasDecodeRegWord(
            regVal,
            0u, 0u, A222_RAS_PPU_MPF_ST3_GLOBAL_MASK,
            (uint8_t)A222_RAS_SRC_MPF_RAS, (uint8_t)A222_RAS_MOD_PPU,
            (uint32_t)A222_RAS_REG_PPU_MPF_ST3, log, now100ns, &matchedSummary
        )
    );

    /* desc[6] raw word 0: TM SCH errors */
    regVal = A222RasReadBulkWord(&descs[6], 0u);
    level = A222RasMergeResetLevel(
        level,
        A222RasDecodeRegWord(
            regVal,
            0u, 0u, A222_RAS_TM_SCH_GLOBAL_MASK,
            (uint8_t)A222_RAS_SRC_MPF_RAS, (uint8_t)A222_RAS_MOD_TM_SCH,
            (uint32_t)A222_RAS_REG_TM_SCH_RINT, log, now100ns, &matchedSummary
        )
    );

    /* desc[7] raw words 0..1: TM QCN errors */
    regVal = A222RasReadBulkWord(&descs[7], 0u) & A222_RAS_QCN_FIFO_GLOBAL_MASK;
    level = A222RasMergeResetLevel(
        level,
        A222RasDecodeRegWord(
            regVal,
            0u, 0u, A222_RAS_QCN_FIFO_GLOBAL_MASK,
            (uint8_t)A222_RAS_SRC_MPF_RAS, (uint8_t)A222_RAS_MOD_TM_QCN,
            (uint32_t)A222_RAS_REG_QCN_FIFO_RINT, log, now100ns, &matchedSummary
        )
    );

    regVal = A222RasReadBulkWord(&descs[7], 1u) & A222_RAS_QCN_ECC_VALID_MASK;
    level = A222RasMergeResetLevel(
        level,
        A222RasDecodeRegWord(
            regVal,
            0u, 0u, A222_RAS_QCN_ECC_GLOBAL_MASK,
            (uint8_t)A222_RAS_SRC_MPF_RAS, (uint8_t)A222_RAS_MOD_TM_QCN,
            (uint32_t)A222_RAS_REG_QCN_ECC_RINT, log, now100ns, &matchedSummary
        )
    );

    /* desc[9] raw word 0: NCSI errors */
    regVal = A222RasReadBulkWord(&descs[9], 0u) & A222_RAS_NCSI_ECC_VALID_MASK;
    level = A222RasMergeResetLevel(
        level,
        A222RasDecodeRegWord(
            regVal,
            A222_RAS_NCSI_ECC_NONE_MASK, 0u, 0u,
            (uint8_t)A222_RAS_SRC_MPF_RAS, (uint8_t)A222_RAS_MOD_NCSI,
            (uint32_t)A222_RAS_REG_NCSI_ECC, log, now100ns, &matchedSummary
        )
    );

    if (log != NULL && matchedSummary != 0u) {
        log->LastMpfRasMask = matchedSummary;
    }

    return level;
}

/* Decode 0x1512 PF RAS bulk response (requires bdNum >= 4). */
static inline uint8_t A222RasDecodePfRas(
    const A222ProtoCmdDesc *descs,
    uint32_t bdNum,
    A222RasLog *log,
    uint64_t now100ns
) {
    uint8_t level = (uint8_t)A222_RAS_RESET_NONE;
    uint32_t matchedSummary = 0u;
    uint32_t regVal;

    if (descs == NULL || bdNum < A222_RAS_PF_MIN_BD_NUM) {
        return (uint8_t)A222_RAS_RESET_NONE;
    }

    /* desc[0].data[0..2]: SSU PF errors */
    level = A222RasMergeResetLevel(
        level,
        A222RasDecodeRegWord(
            descs[0].data[0],
            A222_RAS_SSU_PORT_NONE_MASK,
            A222_RAS_SSU_PORT_FUNC_MASK,
            A222_RAS_SSU_PORT_GLOBAL_MASK,
            (uint8_t)A222_RAS_SRC_PF_RAS, (uint8_t)A222_RAS_MOD_SSU,
            (uint32_t)A222_RAS_REG_SSU_PORT_BASED, log, now100ns, &matchedSummary
        )
    );
    level = A222RasMergeResetLevel(
        level,
        A222RasDecodeRegWord(
            descs[0].data[1],
            0u, 0u, A222_RAS_SSU_FIFO_GLOBAL_MASK,
            (uint8_t)A222_RAS_SRC_PF_RAS, (uint8_t)A222_RAS_MOD_SSU,
            (uint32_t)A222_RAS_REG_SSU_FIFO_OVF, log, now100ns, &matchedSummary
        )
    );
    level = A222RasMergeResetLevel(
        level,
        A222RasDecodeRegWord(
            descs[0].data[2],
            0u, 0u, A222_RAS_SSU_ETS_TCG_GLOBAL_MASK,
            (uint8_t)A222_RAS_SRC_PF_RAS, (uint8_t)A222_RAS_MOD_SSU,
            (uint32_t)A222_RAS_REG_SSU_ETS_TCG, log, now100ns, &matchedSummary
        )
    );

    /* desc[1] raw word 0: IGU/EGU TNL errors */
    regVal = A222RasReadBulkWord(&descs[1], 0u) & A222_RAS_IGU_EGU_TNL_GLOBAL_MASK;
    level = A222RasMergeResetLevel(
        level,
        A222RasDecodeRegWord(
            regVal,
            0u, 0u, A222_RAS_IGU_EGU_TNL_GLOBAL_MASK,
            (uint8_t)A222_RAS_SRC_PF_RAS, (uint8_t)A222_RAS_MOD_IGU_EGU,
            (uint32_t)A222_RAS_REG_IGU_EGU_TNL, log, now100ns, &matchedSummary
        )
    );

    /* desc[3] raw word 0: PPU PF errors (bits 0..5) */
    regVal = A222RasReadBulkWord(&descs[3], 0u) & A222_RAS_PPU_PF_VALID_MASK;
    level = A222RasMergeResetLevel(
        level,
        A222RasDecodeRegWord(
            regVal,
            A222_RAS_PPU_PF_NONE_MASK, A222_RAS_PPU_PF_FUNC_MASK, 0u,
            (uint8_t)A222_RAS_SRC_PF_RAS, (uint8_t)A222_RAS_MOD_PPU,
            (uint32_t)A222_RAS_REG_PPU_PF_ST0, log, now100ns, &matchedSummary
        )
    );

    if (log != NULL && matchedSummary != 0u) {
        log->LastPfRasMask = matchedSummary;
    }

    return level;
}

/* Decode 0x1514 MPF MSI-X bulk response (requires bdNum >= 10). */
static inline uint8_t A222RasDecodeMpfMsix(
    const A222ProtoCmdDesc *descs,
    uint32_t bdNum,
    A222RasLog *log,
    uint64_t now100ns
) {
    uint8_t level = (uint8_t)A222_RAS_RESET_NONE;
    uint32_t matchedSummary = 0u;
    uint32_t regVal;

    if (descs == NULL || bdNum < A222_MSIX_MPF_MIN_BD_NUM) {
        return (uint8_t)A222_RAS_RESET_NONE;
    }

    /* desc[1] raw word 0: MAC AFIFO TNL errors */
    regVal = A222RasReadBulkWord(&descs[1], 0u);
    level = A222RasMergeResetLevel(
        level,
        A222RasDecodeRegWord(
            regVal,
            A222_RAS_MAC_AFIFO_NONE_MASK, 0u, A222_RAS_MAC_AFIFO_GLOBAL_MASK,
            (uint8_t)A222_RAS_SRC_MPF_MSIX, (uint8_t)A222_RAS_MOD_MAC,
            (uint32_t)A222_RAS_REG_MAC_AFIFO_TNL, log, now100ns, &matchedSummary
        )
    );

    /* desc[5] raw word 2: PPU MPF rx_q_search_miss (bit 29) */
    regVal = A222RasReadBulkWord(&descs[5], 2u) & A222_RAS_PPU_MPF_ST2_MSIX_NONE_MASK;
    level = A222RasMergeResetLevel(
        level,
        A222RasDecodeRegWord(
            regVal,
            A222_RAS_PPU_MPF_ST2_MSIX_NONE_MASK, 0u, 0u,
            (uint8_t)A222_RAS_SRC_MPF_MSIX, (uint8_t)A222_RAS_MOD_PPU,
            (uint32_t)A222_RAS_REG_PPU_MPF_ST2, log, now100ns, &matchedSummary
        )
    );

    if (log != NULL && matchedSummary != 0u) {
        log->LastMsixMask = matchedSummary;
    }

    return level;
}

/* Decode 0x1515 PF MSI-X bulk response (requires bdNum >= 4). */
static inline uint8_t A222RasDecodePfMsix(
    const A222ProtoCmdDesc *descs,
    uint32_t bdNum,
    A222RasLog *log,
    uint64_t now100ns
) {
    uint8_t level = (uint8_t)A222_RAS_RESET_NONE;
    uint32_t matchedSummary = 0u;
    uint32_t regVal;

    if (descs == NULL || bdNum < A222_MSIX_PF_MIN_BD_NUM) {
        return (uint8_t)A222_RAS_RESET_NONE;
    }

    /* desc[0].data[0]: SSU PF port-based MSI-X errors (masked by 0x7BFF) */
    regVal = descs[0].data[0] & A222_RAS_SSU_PORT_MSIX_MASK;
    level = A222RasMergeResetLevel(
        level,
        A222RasDecodeRegWord(
            regVal,
            A222_RAS_SSU_PORT_NONE_MASK, A222_RAS_SSU_PORT_FUNC_MASK, 0u,
            (uint8_t)A222_RAS_SRC_PF_MSIX, (uint8_t)A222_RAS_MOD_SSU,
            (uint32_t)A222_RAS_REG_SSU_PORT_BASED, log, now100ns, &matchedSummary
        )
    );

    /* desc[2] raw word 0: PPP PF abnormal interrupts */
    regVal = A222RasReadBulkWord(&descs[2], 0u);
    level = A222RasMergeResetLevel(
        level,
        A222RasDecodeRegWord(
            regVal,
            A222_RAS_PPP_PF_NONE_MASK, 0u, 0u,
            (uint8_t)A222_RAS_SRC_PF_MSIX, (uint8_t)A222_RAS_MOD_PPP,
            (uint32_t)A222_RAS_REG_PPP_PF_ST0, log, now100ns, &matchedSummary
        )
    );

    /* desc[3] raw word 0: PPU PF MSI-X errors (bits 0,1,2,5) */
    regVal = A222RasReadBulkWord(&descs[3], 0u) &
             (A222_RAS_PPU_PF_NONE_MASK | A222_RAS_PPU_PF_MSIX_FUNC_MASK);
    level = A222RasMergeResetLevel(
        level,
        A222RasDecodeRegWord(
            regVal,
            A222_RAS_PPU_PF_NONE_MASK, A222_RAS_PPU_PF_MSIX_FUNC_MASK, 0u,
            (uint8_t)A222_RAS_SRC_PF_MSIX, (uint8_t)A222_RAS_MOD_PPU,
            (uint32_t)A222_RAS_REG_PPU_PF_ST0, log, now100ns, &matchedSummary
        )
    );

    if (log != NULL && matchedSummary != 0u) {
        log->LastMsixMask = matchedSummary;
    }

    return level;
}

/* Decode 0x0310 MAC TNL interrupt status word. */
static inline uint8_t A222RasDecodeMacTnl(
    uint32_t status,
    A222RasLog *log,
    uint64_t now100ns
) {
    uint32_t matched = 0u;
    uint32_t masked = status & A222_MAC_TNL_INT_EN_MASK;

    if (masked == 0u) {
        return (uint8_t)A222_RAS_RESET_NONE;
    }
    return A222RasDecodeRegWord(
        masked,
        A222_MAC_TNL_INT_EN_MASK, 0u, 0u,
        (uint8_t)A222_RAS_SRC_MAC_TNL, (uint8_t)A222_RAS_MOD_MAC,
        (uint32_t)A222_RAS_REG_MAC_TNL_INT, log, now100ns, &matched
    );
}

/* Decode 0x1581 RoCEE RAS interrupt status word. */
static inline uint8_t A222RasDecodeRoceeRas(
    uint32_t status,
    A222RasLog *log,
    uint64_t now100ns
) {
    uint32_t matched = 0u;

    if (status == 0u) {
        return (uint8_t)A222_RAS_RESET_NONE;
    }
    return A222RasDecodeRegWord(
        status,
        A222_RAS_ROCEE_OVF_NONE_MASK,
        A222_RAS_ROCEE_AXI_FUNC_MASK,
        A222_RAS_ROCEE_ECC_GLOBAL_MASK,
        (uint8_t)A222_RAS_SRC_ROCEE_RAS, (uint8_t)A222_RAS_MOD_ROCEE,
        (uint32_t)A222_RAS_REG_ROCEE_RAS_STS, log, now100ns, &matched
    );
}

#endif /* A222_RAS_DECODE_H */
