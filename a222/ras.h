// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "ras_decode.h"

typedef struct _A222_ADAPTER A222_ADAPTER;

typedef struct _A222_RAS_STATE
{
    KSPIN_LOCK Lock;
    A222RasLog Log;
    USHORT MpfRasBdNum;
    USHORT PfRasBdNum;
    USHORT MpfMsixBdNum;
    USHORT PfMsixBdNum;
    BOOLEAN Enabled;
} A222_RAS_STATE;

VOID A222RasInitState(
    _Out_ A222_RAS_STATE *ras
);

_IRQL_requires_(PASSIVE_LEVEL)
NTSTATUS A222RasEnableHwErrors(
    _In_ A222_ADAPTER *adapter,
    _Inout_ A222_RAS_STATE *ras
);

_IRQL_requires_(PASSIVE_LEVEL)
NTSTATUS A222RasDisableHwErrors(
    _In_ A222_ADAPTER *adapter,
    _Inout_ A222_RAS_STATE *ras
);

_IRQL_requires_(PASSIVE_LEVEL)
NTSTATUS A222RasHandleInterrupt(
    _In_ A222_ADAPTER *adapter,
    _Inout_ A222_RAS_STATE *ras,
    _In_ ULONG miscIntSts,
    _In_ ULONG rasIntSts,
    _Out_ UCHAR *outResetLevel
);

_IRQL_requires_(PASSIVE_LEVEL)
NTSTATUS A222RasTriggerGlobalReset(
    _In_ A222_ADAPTER *adapter
);

VOID A222RasCopySnapshot(
    _In_ A222_RAS_STATE *ras,
    _Out_ A222RasLog *outLog
);
