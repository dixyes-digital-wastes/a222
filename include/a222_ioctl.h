// SPDX-License-Identifier: MIT
#pragma once

// Shared kernel/user diagnostic IOCTL interface for a222 (HNS3 v2)

#include <guiddef.h>

// {9c8c5e31-3b7d-4e54-8a4a-4e0c8a5a2220}
DEFINE_GUID(
    GUID_DEVINTERFACE_A222_DIAG,
    0x9c8c5e31, 0x3b7d, 0x4e54,
    0x8a, 0x4a, 0x4e, 0x0c, 0x8a, 0x5a, 0x22, 0x20
);

#define A222_DIAG_VERSION        1u
#define A222_DIAG_MAC_STATS_V1   87u
#define A222_DIAG_MAX_MAC_STATS  105u
#define A222_DIAG_MAX_QUEUES     8u
#define A222_DIAG_SFP_MAX_EEPROM 640u

#define A222_DIAG_MEDIA_FIBER     1u
#define A222_DIAG_MEDIA_COPPER    2u
#define A222_DIAG_MEDIA_BACKPLANE 3u

#define A222_DIAG_ITR_OFF      0u
#define A222_DIAG_ITR_MINIMAL  1u
#define A222_DIAG_ITR_LOW      2u
#define A222_DIAG_ITR_MEDIUM   3u
#define A222_DIAG_ITR_HIGH     4u
#define A222_DIAG_ITR_EXTREME  5u
#define A222_DIAG_ITR_ADAPTIVE 6u

#define A222_DIAG_RAS_LOG_CAPACITY  32u
#define A222_DIAG_RAS_MODULE_SLOTS  16u
#define A222_DIAG_RAS_MOD_COUNT     10u

#define A222_DIAG_RAS_RESET_NONE    0u
#define A222_DIAG_RAS_RESET_FUNC    1u
#define A222_DIAG_RAS_RESET_GLOBAL  2u

#define A222_DIAG_RAS_SRC_MPF_RAS   1u
#define A222_DIAG_RAS_SRC_PF_RAS    2u
#define A222_DIAG_RAS_SRC_MPF_MSIX  3u
#define A222_DIAG_RAS_SRC_PF_MSIX   4u
#define A222_DIAG_RAS_SRC_MAC_TNL   5u
#define A222_DIAG_RAS_SRC_ROCEE_RAS 6u

#define A222_DIAG_SELFTEST_MODE_APP             1u
#define A222_DIAG_SELFTEST_MODE_SERDES_SERIAL   2u
#define A222_DIAG_SELFTEST_MODE_SERDES_PARALLEL 4u
#define A222_DIAG_SELFTEST_MODE_PHY             8u
#define A222_DIAG_SELFTEST_MODE_ALL             0x0Fu
#define A222_DIAG_SELFTEST_MODE_COUNT           4u

#define FILE_DEVICE_A222_DIAG 0x8022u

#define IOCTL_A222_GET_INFO \
    CTL_CODE(FILE_DEVICE_A222_DIAG, 0x801, METHOD_BUFFERED, FILE_READ_ACCESS)

#define IOCTL_A222_GET_HW_STATS \
    CTL_CODE(FILE_DEVICE_A222_DIAG, 0x802, METHOD_BUFFERED, FILE_READ_ACCESS)

#define IOCTL_A222_GET_SFP_EEPROM \
    CTL_CODE(FILE_DEVICE_A222_DIAG, 0x803, METHOD_BUFFERED, FILE_READ_ACCESS)

#define IOCTL_A222_GET_RAS_LOG \
    CTL_CODE(FILE_DEVICE_A222_DIAG, 0x804, METHOD_BUFFERED, FILE_READ_ACCESS)

#define IOCTL_A222_SET_LED \
    CTL_CODE(FILE_DEVICE_A222_DIAG, 0x805, METHOD_BUFFERED, FILE_WRITE_ACCESS)

#define IOCTL_A222_RUN_SELFTEST \
    CTL_CODE(FILE_DEVICE_A222_DIAG, 0x806, METHOD_BUFFERED, FILE_READ_ACCESS | FILE_WRITE_ACCESS)

typedef struct _A222_DIAG_INFO {
    UINT32 Version;
    UINT32 Size;
    UINT16 PciDeviceId;
    UINT16 HardwareRevision;
    UINT32 FirmwareVersion;
    UINT8  MacId;
    UINT8  MediaType;
    UINT8  PhyAddress;
    UINT8  DcbSupported;
    UINT8  PermanentMac[6];
    UINT8  CurrentMac[6];
    UINT8  OverrideMac;
    UINT8  LinkUp;
    UINT8  FullDuplex;
    UINT8  TxPauseEnabled;
    UINT8  RxPauseEnabled;
    UINT8  IntModerationEnabled;
    UINT8  IntModerationRate;
    UINT8  HwGroEnabled;
    UINT32 CurrentSpeedMbps;
    UINT32 IntGlRegVal;
    UINT32 ConfiguredFlowControl;
    UINT32 ConfiguredSpeedDuplex;
    UINT32 MtuSize;
    UINT16 SpeedAbility;
    UINT16 TqpNum;
    UINT16 ActiveQueueCount;
    UINT16 RxBufSize;
    UINT32 SfpActiveSpeed;
    UINT32 SfpSpeedAbility;
    UINT32 SfpModuleType;
    UINT8  SfpActiveFec;
    UINT8  SfpFecAbility;
    UINT8  SfpAutoneg;
    UINT8  SfpAutonegAbility;
    UINT8  SfpLaneNum;
    UINT8  DimEnabled;
    UINT16 RxGlReg;
    UINT16 TxGlReg;
    UINT8  Reserved[2];
} A222_DIAG_INFO;

typedef struct _A222_DIAG_HW_STATS {
    UINT32 Version;
    UINT32 Size;
    UINT32 MacStatsCount;
    UINT32 TqpCount;
    UINT64 MacStats[A222_DIAG_MAX_MAC_STATS];
    UINT64 TqpTxHwPkts[A222_DIAG_MAX_QUEUES];
    UINT64 TqpRxHwPkts[A222_DIAG_MAX_QUEUES];
} A222_DIAG_HW_STATS;

typedef struct _A222_DIAG_SFP_EEPROM {
    UINT32 Version;
    UINT32 Size;
    UINT8  MediaType;
    UINT8  Present;
    UINT16 EepromLen;
    UINT32 SfpActiveSpeed;
    UINT32 SfpSpeedAbility;
    UINT32 SfpModuleType;
    UINT8  SfpActiveFec;
    UINT8  SfpFecAbility;
    UINT8  SfpAutoneg;
    UINT8  SfpAutonegAbility;
    UINT8  SfpLaneNum;
    UINT8  Reserved[3];
    UINT8  Eeprom[A222_DIAG_SFP_MAX_EEPROM];
} A222_DIAG_SFP_EEPROM;

typedef struct _A222_DIAG_RAS_EVENT {
    UINT64 Seq;
    UINT64 Timestamp100ns;
    UINT8  Source;
    UINT8  Module;
    UINT8  ResetLevel;
    UINT8  Reserved;
    UINT32 RegIndex;
    UINT32 RawMask;
    UINT32 BitMask;
} A222_DIAG_RAS_EVENT;

typedef struct _A222_DIAG_RAS_LOG {
    UINT32 Version;
    UINT32 Size;
    UINT8  Enabled;
    UINT8  Reserved0[3];
    UINT16 MpfRasBdNum;
    UINT16 PfRasBdNum;
    UINT16 MpfMsixBdNum;
    UINT16 PfMsixBdNum;
    UINT32 Reserved1;
    UINT64 TotalEvents;
    UINT64 NonFatalCount;
    UINT64 FuncResetCount;
    UINT64 GlobalResetCount;
    UINT64 ModuleCounts[A222_DIAG_RAS_MODULE_SLOTS];
    UINT32 LastMpfRasMask;
    UINT32 LastPfRasMask;
    UINT32 LastMsixMask;
    UINT32 Head;
    UINT32 Count;
    UINT32 Reserved2;
    A222_DIAG_RAS_EVENT Events[A222_DIAG_RAS_LOG_CAPACITY];
} A222_DIAG_RAS_LOG;

typedef struct _A222_DIAG_LED_REQ {
    UINT32 Version;
    UINT32 Size;
    UINT8  Enable;
    UINT8  Reserved[3];
} A222_DIAG_LED_REQ;

typedef struct _A222_DIAG_SELFTEST_REQ {
    UINT32 Version;
    UINT32 Size;
    UINT32 ModeMask;
    UINT32 Reserved;
} A222_DIAG_SELFTEST_REQ;

typedef struct _A222_DIAG_SELFTEST_RESP {
    UINT32 Version;
    UINT32 Size;
    UINT32 TestedMask;
    UINT32 PassedMask;
    UINT32 FailedMask;
    UINT32 SkippedMask;
    INT32  Status[A222_DIAG_SELFTEST_MODE_COUNT];
    UINT32 LatencyUs[A222_DIAG_SELFTEST_MODE_COUNT];
} A222_DIAG_SELFTEST_RESP;
