
#include "precomp.h"

#include <netadaptercx.h>

#include "a222_magics.h"
#include "trace.h"
#include "device.h"
#include "hw_init.h"
#include "queue.h"
#include "hns3_proto.h"

EVT_NET_ADAPTER_SET_RECEIVE_FILTER EvtSetReceiveFilter;

NTSTATUS 
InitializeAdapterContext(
    _In_ A222_ADAPTER *adapter,
    _In_ WDFDEVICE device,
    _In_ NETADAPTER netAdapter
) {
    NTSTATUS status = STATUS_SUCCESS;

    adapter->NetAdapter = netAdapter;
    adapter->WdfDevice = device;
    KeInitializeSpinLock(&adapter->RingStateLock);

    A222GetDeviceContext(device)->Adapter = adapter;

    return status;
}

_Use_decl_annotations_
NTSTATUS
EvtAdapterCreateTxQueue(
    _In_ NETADAPTER netAdapter,
    _Inout_ NETTXQUEUE_INIT * txQueueInit
) {
    TraceEntry(
        TraceLoggingNetAdapter(netAdapter)
    );

    A222_ADAPTER *adapter = A222GetAdapterContext(netAdapter);
    NTSTATUS status = A222CreateTxQueue(adapter, txQueueInit);

    TraceExitResult(status);
    return status;
}

_Use_decl_annotations_
NTSTATUS
EvtAdapterCreateRxQueue(
    _In_ NETADAPTER netAdapter,
    _Inout_ NETRXQUEUE_INIT * rxQueueInit
) {
    TraceEntry(
        TraceLoggingNetAdapter(netAdapter)
    );

    A222_ADAPTER *adapter = A222GetAdapterContext(netAdapter);
    NTSTATUS status = A222CreateRxQueue(adapter, rxQueueInit);

    TraceExitResult(status);
    return status;
}

_Use_decl_annotations_
VOID EvtSetReceiveFilter(
    _In_ NETADAPTER netAdapter,
    _In_ NETRECEIVEFILTER Handle
) {
    TraceEntry(
        TraceLoggingNetAdapter(netAdapter),
        TraceLoggingPointer(Handle, "ReceiveFilter")
    );

    A222_ADAPTER *adapter = A222GetAdapterContext(netAdapter);
    NET_PACKET_FILTER_FLAGS flags = NetReceiveFilterGetPacketFilter(Handle);
    BOOLEAN promisc = (flags & NetPacketFilterFlagPromiscuous) != 0 ? TRUE : FALSE;
    BOOLEAN mc = (promisc || (flags & (NetPacketFilterFlagMulticast | NetPacketFilterFlagAllMulticast)) != 0) ? TRUE : FALSE;
    BOOLEAN bc = (promisc || (flags & NetPacketFilterFlagBroadcast) != 0) ? TRUE : FALSE;

    NTSTATUS status = A222SetPromiscMode(adapter, promisc, mc, bc);
    if (!NT_SUCCESS(status)) {
        A222LogError("EvtSetReceiveFilter failed (flags=0x%x): 0x%08lx\n", flags, status);
    } else {
        A222LogInfo("ReceiveFilter updated: flags=0x%x (uc=%u mc=%u bc=%u)\n", flags, promisc, mc, bc);
    }
}

static inline ULONG64 GetMaxSpeedBps(
    _In_ A222_ADAPTER *adapter
) {
    return hns3_max_speed_bps(adapter->Config.SpeedAbility);
}

NTSTATUS AdapterStart(
    _In_ A222_ADAPTER *adapter
) {
    TraceEntry(
        TraceLoggingPointer(adapter, "Adapter")
    );

    NTSTATUS status = STATUS_SUCCESS;
    const ULONG mtuSize = 1500;
    const ULONG maxFrameSize = mtuSize + ETH_LENGTH_OF_HEADER;
    ULONG64 maxLinkSpeed = GetMaxSpeedBps(adapter);

    // setup link layer capabilities
    {
        NET_ADAPTER_LINK_LAYER_CAPABILITIES linkLayerCapabilities;
        NET_ADAPTER_LINK_LAYER_CAPABILITIES_INIT(
            &linkLayerCapabilities,
            maxLinkSpeed,
            maxLinkSpeed);

        NetAdapterSetLinkLayerCapabilities(adapter->NetAdapter, &linkLayerCapabilities);
        NetAdapterSetLinkLayerMtuSize(adapter->NetAdapter, mtuSize);
        NetAdapterSetPermanentLinkLayerAddress(adapter->NetAdapter, &adapter->Config.MACAddress);
        NetAdapterSetCurrentLinkLayerAddress(adapter->NetAdapter, &adapter->CurrentAddress);
    }

    // setup link layer state
    {
        NET_ADAPTER_LINK_STATE linkState;
        NET_ADAPTER_LINK_STATE_INIT(
            &linkState,
            NDIS_LINK_SPEED_UNKNOWN,
            MediaConnectStateDisconnected,
            MediaDuplexStateUnknown,
            NetAdapterPauseFunctionTypeUnknown,
            NetAdapterAutoNegotiationFlagNone);
        NetAdapterSetLinkState(adapter->NetAdapter, &linkState);
    }

    // setup receive filter capabilities
    {
        // FUCKSTUBONLY
        NET_ADAPTER_RECEIVE_FILTER_CAPABILITIES rxFilterCaps;
        NET_ADAPTER_RECEIVE_FILTER_CAPABILITIES_INIT(&rxFilterCaps, EvtSetReceiveFilter);
        rxFilterCaps.SupportedPacketFilters = NetPacketFilterFlagDirected |
            NetPacketFilterFlagMulticast |
            NetPacketFilterFlagBroadcast |
            NetPacketFilterFlagPromiscuous |
            NetPacketFilterFlagAllMulticast;
        rxFilterCaps.MaximumMulticastAddresses = 32;
        NetAdapterSetReceiveFilterCapabilities(adapter->NetAdapter, &rxFilterCaps);
    }

    // setup datapath capabilities
    {
        // FUCKSTUBONLY
        NET_ADAPTER_DMA_CAPABILITIES txDmaCapabilities;
        NET_ADAPTER_DMA_CAPABILITIES_INIT(&txDmaCapabilities, adapter->DmaEnabler);

        NET_ADAPTER_TX_CAPABILITIES txCapabilities;
        NET_ADAPTER_TX_CAPABILITIES_INIT_FOR_DMA(
            &txCapabilities,
            &txDmaCapabilities,
            1);

        txCapabilities.FragmentRingNumberOfElementsHint = 1024;
        txCapabilities.MaximumNumberOfFragments = A222_MAX_NON_TSO_BD_NUM - 1;

        NET_ADAPTER_DMA_CAPABILITIES rxDmaCapabilities;
        NET_ADAPTER_DMA_CAPABILITIES_INIT(&rxDmaCapabilities, adapter->DmaEnabler);

        // Programmed HW RX BD buffer size is 2048B (A222_BD_SIZE_2048_TYPE);
        // ensure NetAdapterCx allocates >= 2048B fragments to prevent RX DMA overrun.
        const ULONG rxBufferSize = 2048;
        NET_ADAPTER_RX_CAPABILITIES rxCapabilities;
        NET_ADAPTER_RX_CAPABILITIES_INIT_SYSTEM_MANAGED_DMA(
            &rxCapabilities,
            &rxDmaCapabilities,
            rxBufferSize,
            1);

        rxCapabilities.FragmentBufferAlignment = 8;
        rxCapabilities.FragmentRingNumberOfElementsHint = 1024;

        NetAdapterSetDataPathCapabilities(adapter->NetAdapter, &txCapabilities, &rxCapabilities);
    }

    A222LogInfo(
        "AdapterStart: MAC=%02x:%02x:%02x:%02x:%02x:%02x MaxSpeed=%llu bps MTU=%lu MaxFrame=%lu\n",
        adapter->CurrentAddress.Address[0],
        adapter->CurrentAddress.Address[1],
        adapter->CurrentAddress.Address[2],
        adapter->CurrentAddress.Address[3],
        adapter->CurrentAddress.Address[4],
        adapter->CurrentAddress.Address[5],
        maxLinkSpeed,
        mtuSize,
        maxFrameSize
    );

    status = NetAdapterStart(adapter->NetAdapter);
    if (!NT_SUCCESS(status)) {
        A222LogError("NetAdapterStart failed: 0x%08lx\n", status);
        TraceError(
            TraceLoggingPointer(adapter, "Adapter"),
            TraceLoggingString("Failed to start adapter", "Error"),
            TraceLoggingNTStatus(status, "Status")
        );
        goto out;
    }

out:
    TraceExitResult(status);
    return status;
}
