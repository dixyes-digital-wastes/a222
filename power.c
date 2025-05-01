
#include "precomp.h"

#include "trace.h"
#include "power.h"

_Use_decl_annotations_
NTSTATUS EvtDeviceD0Entry(
    _In_ WDFDEVICE Device,
    WDF_POWER_DEVICE_STATE previousState
) {
	(void)Device;
    TraceLoggingWrite(
        A222TraceProvider,
        "EvtDeviceD0Entry",
        TraceLoggingLevel(TRACE_LEVEL_VERBOSE),
		TraceLoggingWideString(L"previousState"),
		TraceLoggingInt32(previousState)
    );


    return STATUS_SUCCESS;
}

_Use_decl_annotations_
NTSTATUS EvtDeviceD0Exit(
    _In_ WDFDEVICE Device,
    _In_ WDF_POWER_DEVICE_STATE TargetState
) {
	(void)Device;
	TraceLoggingWrite(
		A222TraceProvider,
		"EvtDeviceD0Exit",
		TraceLoggingLevel(TRACE_LEVEL_VERBOSE),
		TraceLoggingWideString(L"TargetState"),
		TraceLoggingInt32(TargetState)
	);

	return STATUS_SUCCESS;
}
