// SPDX-License-Identifier: MIT
#pragma once

// Shared kernel/user IOCTL interface for a222pll (Hi1620 NIC_PLL1 helper driver)

#include <guiddef.h>

// {6f3b9c42-8d1e-4a75-9c24-3e71b5d09201}
DEFINE_GUID(
    GUID_DEVINTERFACE_A222_NIC_PLL,
    0x6f3b9c42, 0x8d1e, 0x4a75,
    0x9c, 0x24, 0x3e, 0x71, 0xb5, 0xd0, 0x92, 0x01
);

#define A222PLL_ABI_VERSION        1u
#define FILE_DEVICE_A222PLL        0x8023u

#define A222PLL_FLAG_LOCKED        (1u << 0)
#define A222PLL_FLAG_CAN_SWITCH    (1u << 1)
#define A222PLL_FLAG_BOOT_WAS_2G   (1u << 2)
#define A222PLL_FLAG_FORCED_ROOT   (1u << 3)

#define IOCTL_A222PLL_QUERY_STATE \
    CTL_CODE(FILE_DEVICE_A222PLL, 0x800, METHOD_BUFFERED, FILE_READ_ACCESS)

#define IOCTL_A222PLL_ACQUIRE_2G \
    CTL_CODE(FILE_DEVICE_A222PLL, 0x801, METHOD_BUFFERED, FILE_WRITE_ACCESS)

#define IOCTL_A222PLL_RELEASE_2G \
    CTL_CODE(FILE_DEVICE_A222PLL, 0x802, METHOD_BUFFERED, FILE_WRITE_ACCESS)

typedef struct _A222PLL_STATE {
    UINT32 AbiVersion;
    UINT32 Size;
    UINT32 CurrentFreqMHz;
    UINT32 BootFreqMHz;
    UINT32 RawPll1Ctrl;
    UINT32 RawBypass0;
    UINT32 RawLockStatus;
    UINT32 ActiveVotes;
    UINT32 Flags;
} A222PLL_STATE;
