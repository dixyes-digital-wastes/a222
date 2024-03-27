
#include "precomp.h"

#include "trace.h"
#include "driver.h"

#ifdef ALLOC_PRAGMA
#pragma alloc_text (INIT, DriverEntry)
#pragma alloc_text (PAGE, a222EvtDeviceAdd)
#pragma alloc_text (PAGE, a222EvtDriverUnload)
#endif

// d48b6e0c-c174-48fa-9570-bdfffbfa59e3
TRACELOGGING_DEFINE_PROVIDER(
    A222TraceProvider,
    "A222.Trace.Provider",
    (0xd48b6e0c, 0xc174, 0x48fa, 0x95,0x70, 0xbd,0xff, 0xfb, 0xfa, 0x59, 0xe3));

NTSTATUS DriverEntry(
    _In_ PDRIVER_OBJECT  driverObject,
    _In_ PUNICODE_STRING registryPath
) {
    NTSTATUS status;
    BOOLEAN traceLoggingRegistered = 0;

    status = TraceLoggingRegister(A222TraceProvider);
    if (!NT_SUCCESS(status)) {
        goto err;
	}
    traceLoggingRegistered = 1;

    TraceEntry(TraceLoggingUnicodeString(registryPath));

    WDF_DRIVER_CONFIG driverConfig;
    WDF_DRIVER_CONFIG_INIT(&driverConfig, a222EvtDeviceAdd);

    driverConfig.DriverPoolTag = 'A222';
    driverConfig.EvtDriverUnload = a222EvtDriverUnload;

    status = WdfDriverCreate(driverObject, registryPath, WDF_NO_OBJECT_ATTRIBUTES, &driverConfig, NULL);
    if (!NT_SUCCESS(status)) {
		goto err;
	}

    return status;
err:
	if (traceLoggingRegistered) {
		TraceLoggingUnregister(A222TraceProvider);
	}
    return status;
}

NTSTATUS a222EvtDeviceAdd(
    _In_    WDFDRIVER       driver,
    _Inout_ PWDFDEVICE_INIT deviceInit
) {
    UNREFERENCED_PARAMETER(driver);

    TraceEntry();

    NTSTATUS status;

    status = NetDeviceInitConfig(deviceInit);
    if (!NT_SUCCESS(status)) {
		goto err;
	}

    return status;
err:

    return status;
}

VOID a222EvtDriverUnload(
    _In_ WDFOBJECT driverObject
) {
    UNREFERENCED_PARAMETER(driverObject);

    TraceEntry();

    TraceLoggingUnregister(A222TraceProvider);
}

