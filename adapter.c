
#include "precomp.h"

#include <netadaptercx.h>

#include "trace.h"
#include "device.h"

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
