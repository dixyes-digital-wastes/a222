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

VOID A222TxQueueNotify(_In_opt_ A222_TX_QUEUE *txQueue);
VOID A222RxQueueNotify(_In_opt_ A222_RX_QUEUE *rxQueue);
USHORT A222RxQueueGetTqpId(_In_ NETPACKETQUEUE queue);
