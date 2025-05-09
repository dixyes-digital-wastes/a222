
#include "precomp.h"

#include <netadaptercx.h>

#include "a222_magics.h"
#include "trace.h"
#include "device.h"

EVT_NET_ADAPTER_SET_RECEIVE_FILTER EvtSetReceiveFilter;

NTSTATUS 
InitializeAdapterContext(
    _In_ A222_ADAPTER *adapter,
    _In_ WDFDEVICE device,
    _In_ NETADAPTER netAdapter
) {
    UNREFERENCED_PARAMETER(adapter);
    UNREFERENCED_PARAMETER(device);
    UNREFERENCED_PARAMETER(netAdapter);

    NTSTATUS status = STATUS_SUCCESS;

    adapter->NetAdapter = netAdapter;
    adapter->WdfDevice = device;

    A222GetDeviceContext(device)->Adapter = adapter;

    return status;
}


_Use_decl_annotations_
NTSTATUS
EvtAdapterCreateTxQueue(
    _In_ NETADAPTER netAdapter,
    _Inout_ NETTXQUEUE_INIT * txQueueInit
) {
    UNREFERENCED_PARAMETER(netAdapter);
    UNREFERENCED_PARAMETER(txQueueInit);

    TraceEntry(
        TraceLoggingNetAdapter(netAdapter)
    );

    NTSTATUS status = STATUS_SUCCESS;

    // Initialize the Tx queue here

    return status;
}

_Use_decl_annotations_
NTSTATUS
EvtAdapterCreateRxQueue(
    _In_ NETADAPTER netAdapter,
    _Inout_ NETRXQUEUE_INIT * rxQueueInit
) {
    UNREFERENCED_PARAMETER(netAdapter);
    UNREFERENCED_PARAMETER(rxQueueInit);

    TraceEntry(
        TraceLoggingNetAdapter(netAdapter)
    );

    NTSTATUS status = STATUS_SUCCESS;

    // Initialize the Rx queue here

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
    // stub noly
}

static const struct {
    ULONG64 Bps;
    ULONG64 A222LinkSpeedBit;
} SpeedBitMap[] = {
    { 10'000'000, A222_MAC_SPEED_10M_BIT },
    { 100'000'000, A222_MAC_SPEED_100M_BIT },
    { 1'000'000'000, A222_MAC_SPEED_1G_BIT },
    { 10'000'000'000, A222_MAC_SPEED_10G_BIT },
    { 25'000'000'000, A222_MAC_SPEED_25G_BIT },
    { 40'000'000'000, A222_MAC_SPEED_40G_BIT },
    { 50'000'000'000, A222_MAC_SPEED_50G_R1_BIT },
    { 50'000'000'000, A222_MAC_SPEED_50G_R2_BIT },
    { 100'000'000'000, A222_MAC_SPEED_100G_R2_BIT },
    { 100'000'000'000, A222_MAC_SPEED_100G_R4_BIT },
    { 200'000'000'000, A222_MAC_SPEED_200G_R4_BIT },
    { 200'000'000'000, A222_MAC_SPEED_200G_R4_EXT_BIT }
};

static inline ULONG64 GetMaxSpeedBps(
    _In_ A222_ADAPTER *adapter
) {
    UINT64 maxSpeed = 0;
    for (size_t i = 0; i < ARRAYSIZE(SpeedBitMap); i++) {
        if (
            adapter->Config.SpeedAbility & SpeedBitMap[i].A222LinkSpeedBit
        ) {
            if (SpeedBitMap[i].Bps > maxSpeed) {
                maxSpeed = SpeedBitMap[i].Bps;
            }
        }
    }
    return maxSpeed;
}

NTSTATUS AdapterStart(
    _In_ A222_ADAPTER *adapter
) {
    TraceEntry(
        TraceLoggingPointer(adapter, "Adapter")
    );

    NTSTATUS status = STATUS_SUCCESS;

    // setup link layer capabilities
    {
        ULONG64 maxLinkSpeed = GetMaxSpeedBps(adapter);
    
        NET_ADAPTER_LINK_LAYER_CAPABILITIES linkLayerCapabilities;
        NET_ADAPTER_LINK_LAYER_CAPABILITIES_INIT(
            &linkLayerCapabilities,
            maxLinkSpeed,
            maxLinkSpeed);
    
        NetAdapterSetLinkLayerCapabilities(adapter->NetAdapter, &linkLayerCapabilities);
        NetAdapterSetLinkLayerMtuSize(adapter->NetAdapter, A222_MAX_MTU - ETH_LENGTH_OF_HEADER);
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
        txCapabilities.MaximumNumberOfFragments = 35;

        NET_ADAPTER_DMA_CAPABILITIES rxDmaCapabilities;
        NET_ADAPTER_DMA_CAPABILITIES_INIT(&rxDmaCapabilities, adapter->DmaEnabler);

        NET_ADAPTER_RX_CAPABILITIES rxCapabilities;
        NET_ADAPTER_RX_CAPABILITIES_INIT_SYSTEM_MANAGED_DMA(
            &rxCapabilities,
            &rxDmaCapabilities,
            9216,
            1);

        rxCapabilities.FragmentBufferAlignment = 8;
        rxCapabilities.FragmentRingNumberOfElementsHint = 1024;

        NetAdapterSetDataPathCapabilities(adapter->NetAdapter, &txCapabilities, &rxCapabilities);
    }

    status = NetAdapterStart(adapter->NetAdapter);
    if (!NT_SUCCESS(status)) {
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
