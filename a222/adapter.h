#pragma once

#include "a222_magics.h"
#include "command.h"
#include "dim.h"
#include "pll_client.h"
#include "ras.h"
#include "ring.h"
#include "selftest.h"

#define A222_LED_MAX_HOLDERS 16u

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
    WDFWORKITEM ResetWorkItem;
    WDFWORKITEM RxPoolReapWorkItem;

    // main configuration register base address
    PVOID volatile ConfRegBase;

    // command queue
    A222CmdQueue CSQ;

    // some information
    A222Cfg Config;
    A222Capability Capabilities; // immutable
    ULONG FirmwareVersion; // immutable
    ULONG HardwareRevision; // immutable
    USHORT PciDeviceId; // immutable
    ULONG PktBufSize;
    ULONG TxBufSize;
    ULONG DvBufSize;
    ULONG MacStatRegNum;
    USHORT NICMSICount;
    USHORT ROCEMSICount;
    USHORT MSICount;
    USHORT TQPNum;
    BYTE MACId;
    BOOLEAN IsMainPf;
    BOOLEAN DcbSupported;
    BOOLEAN SupportSfpQuery;
    BOOLEAN SupportFecConfig;
    BOOLEAN SupportCopperPhy;
    BYTE PhyAddress;
    BOOLEAN LinkUp;
    BOOLEAN PhyLinkUp;
    BOOLEAN PhyAutonegEnabled;
    BOOLEAN FullDuplex;
    BOOLEAN TxPauseEnabled;
    BOOLEAN RxPauseEnabled;
    BOOLEAN MacEnabled;
    ULONG CurrentSpeedMbps;

    // Handle to Tx and Rx Queues
    WDFMEMORY TqpArrayMemory;
    A222TQP *TQPs;
    PHYSICAL_ADDRESS DummyRxSinkPa;
    LIST_ENTRY RxPools;
    KSPIN_LOCK RingStateLock;
    KMUTEX MacStateLock;
    A222_TX_QUEUE *TxQueues[A222_MAX_QUEUES];
    A222_RX_QUEUE *RxQueues[A222_MAX_QUEUES];
    USHORT ActiveQueueCount;
    ULONG ActiveQueueStartCount;

    // interrupts (index 0 = misc vector, index 1..N = data vectors)
    A222_INTERRUPT *Interrupts[A222_MAX_INTERRUPTS];
    ULONG ActiveInterruptCount;
    ULONG InterruptCount;
    volatile LONG MiscVectorEnabled;

    // MTU & RX buffer geometry
    ULONG MtuSize;
    USHORT RxBufSize;
    ULONG RxBdLenType;

    // Offload runtime state (written at PASSIVE_LEVEL, read in datapath)
    volatile BOOLEAN TxCsumIPv4Enabled;
    volatile BOOLEAN TxCsumTcpEnabled;
    volatile BOOLEAN TxCsumUdpEnabled;
    volatile BOOLEAN RxCsumIPv4Enabled;
    volatile BOOLEAN RxCsumTcpEnabled;
    volatile BOOLEAN RxCsumUdpEnabled;
    volatile BOOLEAN TxGsoIPv4Enabled;
    volatile BOOLEAN TxGsoIPv6Enabled;
    volatile BOOLEAN RxRscIPv4Enabled;
    volatile BOOLEAN RxRscIPv6Enabled;
    BOOLEAN HwGroEnabled;

    // IEEE 802.1Q VLAN & priority tagging state
    BOOLEAN VlanConfigInitialized;
    BOOLEAN PriorityTaggingEnabled;
    BOOLEAN VlanTaggingEnabled;
    BOOLEAN RxVlanStripEnabled;
    USHORT StaticVlanId;

    // RSS state
    BOOLEAN RssSupported;
    BOOLEAN RssIndirInitialized;
    volatile BOOLEAN RssEnabled;
    volatile ULONG RssProtocolType;
    BYTE RssKey[A222_RSS_KEY_SIZE];
    USHORT RssIndirTable[A222_RSS_INDIR_TABLE_SIZE];
    USHORT RssIndirScratch[A222_RSS_INDIR_TABLE_SIZE];

    // Multicast MAC table & receive filter shadow state (PF vport 0)
    BYTE McAddrList[A222_MAX_MULTICAST_ADDRESSES][6];
    ULONG McAddrCount;
    BOOLEAN McTableOverflow;
    BOOLEAN PromiscUc;
    BOOLEAN PromiscMc;
    BOOLEAN PromiscBc;

    // Power & reset recovery state
    volatile LONG PendingResetBits;
    volatile LONG PendingMiscErrBits;
    volatile LONG PendingRasErrBits;
    volatile LONG ResetInProgress;
    volatile LONG SelftestActive;
    BOOLEAN HardwareInitialized;
    BOOLEAN InD0;
    BOOLEAN Suspended;

    // Dynamic Interrupt Moderation (DIM) state (when IntModerationEnabled && ITR == ADAPTIVE)
    BOOLEAN DimEnabled;
    A222DimState RxDim[A222_MAX_QUEUES];
    A222DimState TxDim[A222_MAX_QUEUES];
    ULONG64 DataVectorEvents[A222_MAX_QUEUES];

    // RAS & MSI-X hardware error state
    A222_RAS_STATE Ras;
    ULONG RasStickyRetryCount;

    // Port LED identify state & active file-object holder table (protected by MacStateLock)
    A222_LED_STATE LedState;
    PFILE_OBJECT LedHolders[A222_LED_MAX_HOLDERS];
    A222LedHandleState LedHandleStates[A222_LED_MAX_HOLDERS];
    volatile LONG LedHolderCount;

    // INF tuning parameters (read before PF init, preserved across D3->D0 resume)
    BOOLEAN RegistryConfigRead;
    ULONG ConfiguredMtu;
    ULONG ConfiguredFlowControl;
    BOOLEAN ConfiguredTxPause;
    BOOLEAN ConfiguredRxPause;
    BOOLEAN IntModerationEnabled;
    ULONG IntModerationRate;
    ULONG IntGlRegVal;
    ULONG ConfiguredSpeedDuplex;
    ULONG ConfiguredFecMode;
    BOOLEAN FiberSpeedForced;
    BOOLEAN Allow25GWithoutPllHelper;
    BOOLEAN Pll25GCapLogged;
    BOOLEAN SpeedCappedByPllPolicy;
    BOOLEAN Pll25GAcquireDenied;
    ULONG Pll25GAcquireRetryCount;
    ULONG SfpCapRetryCount;
    BYTE LastConfiguredFwSpeed;

    // Optional a222pll helper client for Hi1620 NIC_PLL1 1G/2G switching
    A222_PLL_CLIENT PllClient;

    // Cached SFP active info (0x7104)
    ULONG SfpActiveSpeed;
    ULONG SfpSpeedAbility;
    ULONG SfpModuleType;
    BYTE SfpActiveFec;
    BYTE SfpFecAbility;
    BYTE SfpAutoneg;
    BYTE SfpAutonegAbility;
    BYTE SfpLaneNum;
    BOOLEAN SfpInfoLogged;

    // Cumulative HW MAC & TQP stats + diagnostic scratch/cache (protected by MacStateLock)
    UINT64 MacStats[A222_MAC_STATS_MAX_NUM_V2];
    UINT64 TqpTxHwPkts[A222_MAX_QUEUES];
    UINT64 TqpRxHwPkts[A222_MAX_QUEUES];
    A222CmdDesc MacStatsDescs[22];
    ULONG MacStatsCount;
    BOOLEAN UseLegacyMacStats;
    ULONG StatsPollTick;
    ULONGLONG LastHwStatsRefresh100ns;

    BYTE SfpEepromCache[640];
    USHORT SfpEepromCacheLen;
    BOOLEAN SfpEepromCachePresent;
    ULONGLONG LastSfpEepromRead100ns;

    // configuration
    NET_ADAPTER_LINK_LAYER_ADDRESS CurrentAddress;
    BOOLEAN OverrideAddress;
} A222_ADAPTER;

#define A222WriteReg(adapter, offset, value) \
    WRITE_REGISTER_ULONG((PULONG)((uintptr_t)(adapter)->ConfRegBase + (offset)), (value))

#define A222ReadReg(adapter, offset) \
    READ_REGISTER_ULONG((PULONG)((uintptr_t)(adapter)->ConfRegBase + (offset)))

static inline VOID A222ClearLedHoldersLocked(
    _Inout_ A222_ADAPTER *adapter
) {
    RtlZeroMemory(adapter->LedHolders, sizeof(adapter->LedHolders));
    RtlZeroMemory(adapter->LedHandleStates, sizeof(adapter->LedHandleStates));
    InterlockedExchange(&adapter->LedHolderCount, 0);
}

NTSTATUS 
InitializeAdapterContext(
    _In_ A222_ADAPTER *adapter,
    _In_ WDFDEVICE device,
    _In_ NETADAPTER netAdapter
);

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(A222_ADAPTER, A222GetAdapterContext);

EVT_NET_ADAPTER_CREATE_TXQUEUE   EvtAdapterCreateTxQueue;
EVT_NET_ADAPTER_CREATE_RXQUEUE   EvtAdapterCreateRxQueue;

VOID A222ReadRegistryConfig(
    _In_ A222_ADAPTER *adapter
);

NTSTATUS AdapterStart(
    _In_ A222_ADAPTER *adapter
);
