#pragma once

typedef struct _A222_ADAPTER A222_ADAPTER;
typedef struct _A222_TX_QUEUE A222_TX_QUEUE;
typedef struct _A222_RX_QUEUE A222_RX_QUEUE;

NTSTATUS A222CreateTxQueue(
    _In_ A222_ADAPTER *adapter,
    _Inout_ NETTXQUEUE_INIT *txQueueInit
);

NTSTATUS A222CreateRxQueue(
    _In_ A222_ADAPTER *adapter,
    _Inout_ NETRXQUEUE_INIT *rxQueueInit
);

EVT_NET_ADAPTER_RETURN_RX_BUFFER A222ReturnRxBuffer;
NTSTATUS A222CreateRxPoolReapWorkItem(_In_ A222_ADAPTER *adapter);
VOID A222DeleteRxPoolReapWorkItem(_In_ A222_ADAPTER *adapter);
VOID A222ReapRetiredRxPools(
    _In_ A222_ADAPTER *adapter,
    _In_ BOOLEAN waitForAll
);

VOID A222TxQueueNotify(_In_opt_ A222_TX_QUEUE *txQueue);
VOID A222RxQueueNotify(_In_opt_ A222_RX_QUEUE *rxQueue);
USHORT A222RxQueueGetTqpId(_In_ NETPACKETQUEUE queue);

VOID A222TxQueueGetDimStats(
    _In_opt_ const A222_TX_QUEUE *txQueue,
    _Out_ ULONG64 *outPackets,
    _Out_ ULONG64 *outBytes
);

VOID A222RxQueueGetDimStats(
    _In_opt_ const A222_RX_QUEUE *rxQueue,
    _Out_ ULONG64 *outPackets,
    _Out_ ULONG64 *outBytes
);
