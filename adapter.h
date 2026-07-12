#pragma once

#include "command.h"
#include "ring.h"

typedef struct _A222Capability
{
    UINT64 E25G : 1;
    UINT64 RoCESupport : 1;
    UINT64 MACSecSupport : 1;
    UINT64 Reserved : 61;
} A222Capability;

// typedef struct _A222DevSpec 
// {
//     ULONG MACEntryNumber;
//     ULONG MngEntryNumber;
//     ULONG MaxTMRate;
//     USHORT RSSIndirectionTableSize;
//     USHORT RSSKeySize;

// } A222DevSpec;

typedef struct _A222_INTERRUPT A222_INTERRUPT;

typedef struct _A222_ADAPTER
{
    // WDF handles associated with this context
    NETADAPTER NetAdapter;
    WDFDEVICE WdfDevice;
    WDFDMAENABLER DmaEnabler;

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
    ULONG MacStatRegNum; // 这东西挺迷惑的，每种硬件REV只有一种可能性，V1 87 V2 105
    USHORT NICMSICount;
    USHORT ROCEMSICount;
    USHORT MSICount;
    USHORT TQPNum;
    BYTE MACId;

    // Handle to Tx and Rx Queues
    A222TQP *TQPs;
    NETPACKETQUEUE *TxQueues;
    NETPACKETQUEUE *RxQueues;

    // interrupt
    A222_INTERRUPT *Interrupt;
    ULONG InterruptCount;

    // configuration
    NET_ADAPTER_LINK_LAYER_ADDRESS CurrentAddress;
    BOOLEAN OverrideAddress;

    //ULONG NumTcb;             // Total number of TCBs

    //// spin locks
    //WDFSPINLOCK Lock;

    //// Packet Filter and look ahead size.
    //NET_PACKET_FILTER_FLAGS PacketFilter;
    //USHORT LinkSpeed;
    //NET_IF_MEDIA_DUPLEX_STATE DuplexMode;

    //// multicast list
    //UINT MCAddressCount;
    //NET_ADAPTER_LINK_LAYER_ADDRESS MCList[RT_MAX_MCAST_LIST];

    //// Packet counts
    //ULONG64 InUcastOctets;
    //ULONG64 InMulticastOctets;
    //ULONG64 InBroadcastOctets;
    //ULONG64 OutUCastPkts;
    //ULONG64 OutMulticastPkts;
    //ULONG64 OutBroadcastPkts;
    //ULONG64 OutUCastOctets;
    //ULONG64 OutMulticastOctets;
    //ULONG64 OutBroadcastOctets;

    //ULONG64 TotalTxErr;
    //ULONG   TotalRxErr;

    //ULONG64 HwTotalRxMatchPhy;
    //ULONG64 HwTotalRxBroadcast;
    //ULONG64 HwTotalRxMulticast;

    //// Count of transmit errors
    //ULONG TxAbortExcessCollisions;
    //ULONG TxDmaUnderrun;
    //ULONG TxOneRetry;
    //ULONG TxMoreThanOneRetry;

    //// Count of receive errors
    //ULONG RcvResourceErrors;

    //RT_MAC* volatile CSRAddress;

    //// user "*SpeedDuplex"  setting
    //RT_SPEED_DUPLEX_MODE SpeedDuplex;

    //WDFCOMMONBUFFER HwTallyMemAlloc;
    //PHYSICAL_ADDRESS TallyPhy;
    //RT_TALLY* GTally;

    //RT_CHIP_TYPE ChipType;

    //bool LinkAutoNeg;

    //USHORT ReceiveBuffers;
    //USHORT TransmitBuffers;

    //BOOLEAN IpHwChkSum;
    //BOOLEAN TcpHwChkSum;
    //BOOLEAN UdpHwChkSum;

    //ULONG ChksumErrRxIpv4Cnt;
    //ULONG ChksumErrRxTcpIpv6Cnt;
    //ULONG ChksumErrRxTcpIpv4Cnt;
    //ULONG ChksumErrRxUdpIpv6Cnt;
    //ULONG ChksumErrRxUdpIpv4Cnt;

    //// Tracks *WakeOnLan Keyword
    //bool WakeOnMagicPacketEnabled;

    //// Hardware capability, managed by INF keyword
    //RT_IM_MODE InterruptModerationMode;
    //// Moderation Degree, managed by INF keyword
    //RT_IM_LEVEL InterruptModerationLevel;
    //// Runtime disablement, controlled by OID
    //bool InterruptModerationDisabled;

    //// basic detection of concurrent EEPROM use
    //bool EEPROMSupported;
    //bool EEPROMInUse;

    //// ReceiveScaling
    //UINT32 RssIndirectionTable[RT_INDIRECTION_TABLE_SIZE];

    //RT_FLOW_CONTROL FlowControl;

    //RT_LSO_OFFLOAD LSOv4;
    //RT_LSO_OFFLOAD LSOv6;
    //bool RssEnabled;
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
