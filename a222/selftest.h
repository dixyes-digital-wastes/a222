// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "selftest_logic.h"

typedef struct _A222_ADAPTER A222_ADAPTER;

// Per-adapter port LED identify hold state (embed in A222_ADAPTER during integration)
typedef struct _A222_LED_STATE {
    A222LedHoldState Hold;
} A222_LED_STATE;

// Offline loopback self-test result summary (per-mode status & latency)
typedef struct _A222_SELFTEST_RESULT {
    ULONG TestedMask;
    ULONG PassedMask;
    ULONG FailedMask;
    ULONG SkippedMask;
    NTSTATUS Status[A222_SELFTEST_MODE_COUNT];
    ULONG LatencyUs[A222_SELFTEST_MODE_COUNT];
} A222_SELFTEST_RESULT;

VOID A222LedStateInitKernel(
    _Out_ A222_LED_STATE *ledState
);

_IRQL_requires_(PASSIVE_LEVEL)
NTSTATUS A222LedAcquireLocked(
    _In_ A222_ADAPTER *adapter,
    _Inout_ A222_LED_STATE *ledState,
    _Inout_ A222LedHandleState *handleState
);

_IRQL_requires_(PASSIVE_LEVEL)
NTSTATUS A222LedReleaseLocked(
    _In_ A222_ADAPTER *adapter,
    _Inout_ A222_LED_STATE *ledState,
    _Inout_ A222LedHandleState *handleState
);

_IRQL_requires_(PASSIVE_LEVEL)
NTSTATUS A222LedAcquire(
    _In_ A222_ADAPTER *adapter,
    _Inout_ A222_LED_STATE *ledState,
    _Inout_ A222LedHandleState *handleState
);

_IRQL_requires_(PASSIVE_LEVEL)
NTSTATUS A222LedRelease(
    _In_ A222_ADAPTER *adapter,
    _Inout_ A222_LED_STATE *ledState,
    _Inout_ A222LedHandleState *handleState
);

_IRQL_requires_(PASSIVE_LEVEL)
VOID A222LedForceOffLocked(
    _In_ A222_ADAPTER *adapter,
    _Inout_ A222_LED_STATE *ledState
);

_IRQL_requires_(PASSIVE_LEVEL)
VOID A222LedForceOff(
    _In_ A222_ADAPTER *adapter,
    _Inout_ A222_LED_STATE *ledState
);

_IRQL_requires_(PASSIVE_LEVEL)
NTSTATUS A222RunLoopbackSelftest(
    _In_ A222_ADAPTER *adapter,
    _In_ ULONG requestedModeMask,
    _Out_ A222_SELFTEST_RESULT *result
);
