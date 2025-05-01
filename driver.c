
#include "precomp.h"

#include "trace.h"
#include "device.h"
#include "driver.h"
#include "power.h"
#include "adapter.h"

// d48b6e0c-c174-48fa-9570-bdfffbfa59e3
TRACELOGGING_DEFINE_PROVIDER(
    A222TraceProvider,
    "A222.Trace.Provider",
    (0xd48b6e0c, 0xc174, 0x48fa, 0x95,0x70, 0xbd,0xff, 0xfb, 0xfa, 0x59, 0xe3));

EXTERN_C __declspec(code_seg("INIT")) DRIVER_INITIALIZE DriverEntry;
static EVT_WDF_DRIVER_DEVICE_ADD EvtDriverDeviceAdd;
static EVT_WDF_DRIVER_UNLOAD EvtDriverUnload;

#ifdef ALLOC_PRAGMA
#pragma alloc_text (INIT, DriverEntry)
#pragma alloc_text (PAGE, EvtDriverDeviceAdd)
#pragma alloc_text (PAGE, EvtDriverUnload)
#endif


NTSTATUS DriverEntry(
    _In_ PDRIVER_OBJECT  driverObject,
    _In_ PUNICODE_STRING registryPath
) {
    NTSTATUS status;
    BOOLEAN traceLoggingRegistered = 0;

    status = TraceLoggingRegister(A222TraceProvider);
    if (!NT_SUCCESS(status)) {
        goto out;
	}
    traceLoggingRegistered = 1;

    TraceEntry(
        TraceLoggingPointer(driverObject, "DriverObject"),
        TraceLoggingUnicodeString(registryPath)
    );

    WDF_DRIVER_CONFIG driverConfig;
    WDF_DRIVER_CONFIG_INIT(&driverConfig, EvtDriverDeviceAdd);

    driverConfig.DriverPoolTag = 'A222';
    driverConfig.EvtDriverUnload = EvtDriverUnload;

    status = WdfDriverCreate(
        driverObject,
        registryPath,
        WDF_NO_OBJECT_ATTRIBUTES,
        &driverConfig,
        NULL
    );
    if (!NT_SUCCESS(status)) {
		goto out;
	}

out:
	if (traceLoggingRegistered) {
		TraceLoggingUnregister(A222TraceProvider);
	}
    return status;
}

static NTSTATUS EvtDriverDeviceAdd(
    _In_    WDFDRIVER       driver,
    _Inout_ PWDFDEVICE_INIT deviceInit
) {
    UNREFERENCED_PARAMETER(driver);

    TraceEntry(
        TraceLoggingPointer(driver, "Driver"),
        TraceLoggingPointer(deviceInit, "DeviceInit")
    );

    NTSTATUS status;

    // Initialize NetAdapter
    status = NetDeviceInitConfig(deviceInit);
    if (!NT_SUCCESS(status)) {
		goto out;
	}

    WDF_OBJECT_ATTRIBUTES deviceAttributes;
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&deviceAttributes, A222_DEVICE);

    {
        // Setup PNP callbacks
        WDF_PNPPOWER_EVENT_CALLBACKS pnpPowerCallbacks;
        WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnpPowerCallbacks);
        pnpPowerCallbacks.EvtDevicePrepareHardware = EvtDevicePrepareHardware;
        pnpPowerCallbacks.EvtDeviceReleaseHardware = EvtDeviceReleaseHardware;
        pnpPowerCallbacks.EvtDeviceD0Entry = EvtDeviceD0Entry;
        pnpPowerCallbacks.EvtDeviceD0Exit = EvtDeviceD0Exit;

        WdfDeviceInitSetPnpPowerEventCallbacks(deviceInit, &pnpPowerCallbacks);
    }
    
out:
    return status;
}

static VOID EvtDriverUnload(
    _In_ WDFDRIVER driverObject
) {
    UNREFERENCED_PARAMETER(driverObject);

    TraceEntry(
        TraceLoggingPointer(driverObject, "DriverObject")
    );

    TraceLoggingUnregister(A222TraceProvider);
}
