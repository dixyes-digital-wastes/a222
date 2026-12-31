// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "a222pll_ioctl.h"

typedef struct _A222_ADAPTER A222_ADAPTER;

typedef struct _A222_PLL_CLIENT {
    WDFWAITLOCK Lock;
    WDFIOTARGET Target;
    PVOID PnpNotificationEntry;
    WDFWORKITEM ReconnectWorkItem;
    BOOLEAN VoteHeld;
    BOOLEAN LastBootWas2G;
    BOOLEAN Removing;
    BOOLEAN Initialized;
} A222_PLL_CLIENT;

NTSTATUS A222PllClientInit(
    _In_ A222_ADAPTER *adapter
);

VOID A222PllClientCleanup(
    _In_ A222_ADAPTER *adapter
);

BOOLEAN A222PllClientIsConnected(
    _In_ A222_ADAPTER *adapter
);

BOOLEAN A222PllClientHasVote(
    _In_ A222_ADAPTER *adapter
);

NTSTATUS A222PllClientQueryState(
    _In_ A222_ADAPTER *adapter,
    _Out_ A222PLL_STATE *state
);

NTSTATUS A222PllClientAcquire2G(
    _In_ A222_ADAPTER *adapter,
    _Out_opt_ BOOLEAN *raisedFrom1G,
    _Out_opt_ BOOLEAN *bootWas2G
);

NTSTATUS A222PllClientRelease2G(
    _In_ A222_ADAPTER *adapter
);
