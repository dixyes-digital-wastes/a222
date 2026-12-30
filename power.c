
#include "precomp.h"

#include "trace.h"
#include "device.h"
#include "hw_init.h"
#include "interrupt.h"
#include "power.h"

_Use_decl_annotations_
NTSTATUS EvtDeviceD0Entry(
    _In_ WDFDEVICE device,
    _In_ WDF_POWER_DEVICE_STATE previousState
) {
    A222_ADAPTER *adapter = A222GetDeviceContext(device)->Adapter;

    TraceDebug(
        TraceLoggingPointer(device, "Device"),
        TraceLoggingInt32(previousState, "PreviousState")
    );

    if (adapter != NULL && adapter->HardwareInitialized) {
        if (adapter->Suspended) {
            return A222ResumeHardware(adapter);
        }
        adapter->InD0 = TRUE;
    }

    return STATUS_SUCCESS;
}

_Use_decl_annotations_
NTSTATUS EvtDeviceD0Exit(
    _In_ WDFDEVICE device,
    _In_ WDF_POWER_DEVICE_STATE targetState
) {
    A222_ADAPTER *adapter = A222GetDeviceContext(device)->Adapter;

    TraceDebug(
        TraceLoggingPointer(device, "Device"),
        TraceLoggingInt32(targetState, "TargetState")
    );

    if (adapter != NULL && adapter->HardwareInitialized && !adapter->Suspended) {
        BOOLEAN isFinal = (targetState == WdfPowerDeviceD3Final) ? TRUE : FALSE;
        (VOID)A222SuspendHardware(adapter, isFinal);
    } else if (adapter != NULL) {
        A222DisableAllVectors(adapter);
        KeFlushQueuedDpcs();
        A222StopLinkMonitor(adapter);
    }

    return STATUS_SUCCESS;
}

_Use_decl_annotations_
NTSTATUS
EvtDeviceArmWakeFromSx(
    _In_ WDFDEVICE wdfDevice
) {
    UNREFERENCED_PARAMETER(wdfDevice);

    TraceDebug(
        TraceLoggingPointer(wdfDevice, "Device")
    );

    return STATUS_SUCCESS;
}

_Use_decl_annotations_
VOID
EvtDeviceDisarmWakeFromSx(
    _In_ WDFDEVICE wdfDevice
) {
    UNREFERENCED_PARAMETER(wdfDevice);

    TraceDebug(
        TraceLoggingPointer(wdfDevice, "Device")
    );
}
