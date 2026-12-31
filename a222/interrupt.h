#pragma once

typedef struct _A222_ADAPTER A222_ADAPTER;

typedef struct _A222_INTERRUPT
{
    A222_ADAPTER *Adapter;
    WDFINTERRUPT Handle;
    ULONG VectorId; // 0 = Misc, 1..N = Data vector
} A222_INTERRUPT;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(A222_INTERRUPT, A222GetInterruptContext);

NTSTATUS A222CreateInterrupts(
    _In_ A222_ADAPTER *adapter,
    _In_ WDFCMRESLIST resourcesRaw,
    _In_ WDFCMRESLIST resourcesTranslated
);

VOID A222EnableMiscVector(
    _In_ A222_ADAPTER *adapter,
    _In_ BOOLEAN enable
);

VOID A222ConfigureDataVector(
    _In_ A222_ADAPTER *adapter,
    _In_ ULONG vectorId
);

VOID A222SetDataVectorMask(
    _In_ A222_ADAPTER *adapter,
    _In_ ULONG vectorId,
    _In_ BOOLEAN enable
);

VOID A222DisableAllVectors(
    _In_ A222_ADAPTER *adapter
);
