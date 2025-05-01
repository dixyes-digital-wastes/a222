
#include "precomp.h"

#include "device.h"
#include "trace.h"

static NTSTATUS InitializeHardware(
    _In_ A222_ADAPTER* adapter,
    _In_ WDFCMRESLIST resourcesRaw,
    _In_ WDFCMRESLIST resourcesTranslated
) {
    UNREFERENCED_PARAMETER(adapter);
    NTSTATUS status = STATUS_SUCCESS;

    // show resources and exit
    TraceDebug(
        TraceLoggingPointer(adapter, "Adapter"),
        TraceLoggingPointer(resourcesRaw, "ResourcesRaw"),
        TraceLoggingPointer(resourcesTranslated, "ResourcesTranslated")
    );

    for (ULONG i = 0; i < WdfCmResourceListGetCount(resourcesTranslated); i++) {
        PCM_PARTIAL_RESOURCE_DESCRIPTOR resourceDescriptor =
            WdfCmResourceListGetDescriptor(resourcesTranslated, i);
        switch (resourceDescriptor->Type) {
            case CmResourceTypeMemory:
                TraceDebug(
                    TraceLoggingWideString(L"Memory"),
                    TraceLoggingInt32(i, "Index"),
                    TraceLoggingUInt64(resourceDescriptor->u.Memory.Start.QuadPart, "Start"),
                    TraceLoggingUInt64(resourceDescriptor->u.Memory.Length, "Length")
                );
                break;
            case CmResourceTypeInterrupt:
                TraceDebug(
                    TraceLoggingWideString(L"Interrupt"),
                    TraceLoggingInt32(i, "Index"),
                    TraceLoggingInt32(resourceDescriptor->u.Interrupt.Level, "Level"),
                    TraceLoggingInt32(resourceDescriptor->u.Interrupt.Vector, "Vector")
                );
                break;
            default:
                break;
        }
    }
    goto out;


    // // register DMA
    // WDF_DMA_ENABLER_CONFIG dmaEnablerConfig;
    // WDF_DMA_ENABLER_CONFIG_INIT(
    //     &dmaEnablerConfig,
    //     WdfDmaProfileScatterGather64, 
    //     9728 /* HNS3_MAX_MTU */
    // );
    // dmaEnablerConfig.WdmDmaVersionOverride = 3;

    // NTSTATUS status = WdfDmaEnablerCreate(
    //     adapter->WdfDevice,
    //     &dmaEnablerConfig,
    //     WDF_NO_OBJECT_ATTRIBUTES,
    //     &adapter->DmaEnabler
    // );
    // if (!NT_SUCCESS(status)) {
    //     goto out;
    // }

out:
    return status;
}

_Use_decl_annotations_
NTSTATUS EvtDevicePrepareHardware(
   _In_ WDFDEVICE device,
   _In_ WDFCMRESLIST resourcesRaw,
   _In_ WDFCMRESLIST resourcesTranslated
) {
    UNREFERENCED_PARAMETER(resourcesRaw);
    UNREFERENCED_PARAMETER(resourcesTranslated);

    A222_ADAPTER *adapter = A222GetDeviceContext(device)->Adapter;
    
    TraceEntry(
        TraceLoggingPointer(adapter, "Adapter"),
        TraceLoggingPointer(resourcesRaw, "ResourcesRaw"),
        TraceLoggingPointer(resourcesTranslated, "ResourcesTranslated")
    );

    NTSTATUS status;
    status = InitializeHardware(adapter, resourcesRaw, resourcesTranslated);
    if (!NT_SUCCESS(status)) {
        goto out;
    }

out:
    return status;
}

static NTSTATUS ReleaseHardware(
    _In_ A222_ADAPTER* adapter
) {
    UNREFERENCED_PARAMETER(adapter);

    NTSTATUS status = STATUS_SUCCESS;

    // if (adapter->DmaEnabler != NULL) {
    //     WdfObjectDelete(adapter->DmaEnabler);
    //     adapter->DmaEnabler = NULL;
    // }

    return status;
}

_Use_decl_annotations_
NTSTATUS EvtDeviceReleaseHardware(
    _In_ WDFDEVICE device,
    _In_ WDFCMRESLIST resourcesTranslated
) {
    UNREFERENCED_PARAMETER(resourcesTranslated);

    A222_ADAPTER* adapter = A222GetDeviceContext(device)->Adapter;

    TraceEntry(
        TraceLoggingPointer(adapter, "Adapter"),
        TraceLoggingPointer(resourcesTranslated, "ResourcesTranslated")
    );

    NTSTATUS status = ReleaseHardware(adapter);
    if (!NT_SUCCESS(status)) {
        goto out;
    }

out:
    // TraceExitResult(status);
    return status;
}
