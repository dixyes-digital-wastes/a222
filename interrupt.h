#pragma once


typedef struct _A222_ADAPTER A222_ADAPTER;

typedef struct _A222_INTERRUPT
{
    A222_ADAPTER* Adapter;
    WDFINTERRUPT Handle;

    // // Armed Notifications
    // LONG *RxNotifyArmed;
    // LONG TxNotifyArmed;

} A222_INTERRUPT;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(A222_INTERRUPT, A222GetInterruptContext);


NTSTATUS CreateInterrupt(
    _In_ A222_ADAPTER *adapter
);
