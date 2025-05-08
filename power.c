
#include "precomp.h"

#include "trace.h"
#include "power.h"

_Use_decl_annotations_
NTSTATUS EvtDeviceD0Entry(
    _In_ WDFDEVICE Device,
    _In_ WDF_POWER_DEVICE_STATE previousState
) {
    UNREFERENCED_PARAMETER(Device);

    TraceDebug(
        TraceLoggingPointer(Device, "Device"),
        TraceLoggingInt32(previousState, "PreviousState")
    );

    return STATUS_SUCCESS;
}

_Use_decl_annotations_
NTSTATUS EvtDeviceD0Exit(
    _In_ WDFDEVICE Device,
    _In_ WDF_POWER_DEVICE_STATE TargetState
) {
    UNREFERENCED_PARAMETER(Device);

    TraceDebug(
        TraceLoggingPointer(Device, "Device"),
        TraceLoggingInt32(TargetState, "TargetState")
    );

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
void
EvtDeviceDisarmWakeFromSx(
    _In_ WDFDEVICE wdfDevice
) {
    UNREFERENCED_PARAMETER(wdfDevice);

    TraceDebug(
        TraceLoggingPointer(wdfDevice, "Device")
    );
}
