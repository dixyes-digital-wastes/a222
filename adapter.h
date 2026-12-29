#pragma once

#include "a222_magics.h"
#include "command.h"
#include "ring.h"

typedef struct _A222Capability
{
    UINT64 E25G : 1;
    UINT64 RoCESupport : 1;
    UINT64 MACSecSupport : 1;
    UINT64 Reserved : 61;
} A222Capability;

typedef struct _A222_INTERRUPT A222_INTERRUPT;
typedef struct _A222_TX_QUEUE A222_TX_QUEUE;
typedef struct _A222_RX_QUEUE A222_RX_QUEUE;

typedef struct _A222_ADAPTER
{
    // WDF handles associated with this context
    NETADAPTER NetAdapter;
    WDFDEVICE WdfDevice;
    WDFDMAENABLER DmaEnabler;
    WDFTIMER LinkTimer;

    // main configuration register base address
    PVOID volatile ConfRegBase;

    // command queue
    A222CmdQueue CSQ;

    // some information
    A222Cfg Config;
    A222Capability Capabilities; // immutable
    ULONG FirmwareVersion; // immutable
    ULONG HardwareRevision; // immutable
    ULONG PktBufSize;
    ULONG TxBufSize;
    ULONG DvBufSize;
    ULONG MacStatRegNum;
    USHORT NICMSICount;
    USHORT ROCEMSICount;
    USHORT MSICount;
    USHORT TQPNum;
    BYTE MACId;
    BOOLEAN DcbSupported;
    BOOLEAN SupportSfpQuery;
    BOOLEAN LinkUp;
    BOOLEAN MacEnabled;
    ULONG CurrentSpeedMbps;

    // Handle to Tx and Rx Queues
    A222TQP *TQPs;
    KSPIN_LOCK RingStateLock;
    A222_TX_QUEUE *TxQueue0;
    A222_RX_QUEUE *RxQueue0;

    // interrupts (index 0 = misc vector, index 1..N = data vectors)
    A222_INTERRUPT *Interrupts[A222_MAX_INTERRUPTS];
    ULONG ActiveInterruptCount;
    ULONG InterruptCount;

    // configuration
    NET_ADAPTER_LINK_LAYER_ADDRESS CurrentAddress;
    BOOLEAN OverrideAddress;
} A222_ADAPTER;

#define A222WriteReg(adapter, offset, value) \
    WRITE_REGISTER_ULONG((PULONG)((uintptr_t)(adapter)->ConfRegBase + (offset)), (value))

#define A222ReadReg(adapter, offset) \
    READ_REGISTER_ULONG((PULONG)((uintptr_t)(adapter)->ConfRegBase + (offset)))

NTSTATUS 
InitializeAdapterContext(
    _In_ A222_ADAPTER *adapter,
    _In_ WDFDEVICE device,
    _In_ NETADAPTER netAdapter
);

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(A222_ADAPTER, A222GetAdapterContext);

EVT_NET_ADAPTER_CREATE_TXQUEUE   EvtAdapterCreateTxQueue;
EVT_NET_ADAPTER_CREATE_RXQUEUE   EvtAdapterCreateRxQueue;

NTSTATUS AdapterStart(
    _In_ A222_ADAPTER *adapter
);
