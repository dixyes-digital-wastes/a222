
#include "precomp.h"

#include "trace.h"
#include "device.h"
#include "driver.h"
#include "power.h"
#include "adapter.h"
#include "interrupt.h"

// d48b6e0c-c174-48fa-9570-bdfffbfa59e3
TRACELOGGING_DEFINE_PROVIDER(
    A222TraceProvider,
    "A222.Trace.Provider",
    (0xd48b6e0c, 0xc174, 0x48fa, 0x95,0x70, 0xbd,0xff, 0xfb, 0xfa, 0x59, 0xe3));

EXTERN_C __declspec(code_seg("INIT")) DRIVER_INITIALIZE DriverEntry;
static EVT_WDF_DRIVER_DEVICE_ADD EvtDriverDeviceAdd;
static EVT_WDF_DRIVER_UNLOAD EvtDriverUnload;

// #ifdef ALLOC_PRAGMA
// #pragma alloc_text (INIT, DriverEntry)
// #pragma alloc_text (PAGE, EvtDriverDeviceAdd)
// #pragma alloc_text (PAGE, EvtDriverUnload)
// #endif

_Use_decl_annotations_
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
    if (!NT_SUCCESS(status) && traceLoggingRegistered) {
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
    NETADAPTER_INIT *adapterInit = NULL;

    // Initialize NetAdapter
    status = NetDeviceInitConfig(deviceInit);
    if (!NT_SUCCESS(status)) {
        TraceError(
            TraceLoggingPointer(deviceInit, "DeviceInit"),
            TraceLoggingString("Failed to configure NetDevice", "Error"),
            TraceLoggingNTStatus(status, "Status")
        );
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

    // if_re里注释掉了，不知道为啥
    // {
    //     // Setup Power Policy callbacks
    //     WDF_POWER_POLICY_EVENT_CALLBACKS powerPolicyCallbacks;
    //     WDF_POWER_POLICY_EVENT_CALLBACKS_INIT(&powerPolicyCallbacks);

    //     powerPolicyCallbacks.EvtDeviceArmWakeFromSx = EvtDeviceArmWakeFromSx;
    //     powerPolicyCallbacks.EvtDeviceDisarmWakeFromSx = EvtDeviceDisarmWakeFromSx;

    //     WdfDeviceInitSetPowerPolicyEventCallbacks(deviceInit, &powerPolicyCallbacks);
    // }

    WDFDEVICE wdfDevice;
    status = WdfDeviceCreate(
        &deviceInit,
        &deviceAttributes,
        &wdfDevice
    );
    if (!NT_SUCCESS(status)) {
        TraceError(
            TraceLoggingPointer(deviceInit, "DeviceInit"),
            TraceLoggingString("Failed to create WDF device", "Error"),
            TraceLoggingNTStatus(status, "Status")
        );
        goto out;
    }

    // 我也不知道该多少
    WdfDeviceSetAlignmentRequirement(wdfDevice, FILE_256_BYTE_ALIGNMENT);

    // 不知道对不对
    WDF_DEVICE_POWER_POLICY_IDLE_SETTINGS idleSettings;
    WDF_DEVICE_POWER_POLICY_IDLE_SETTINGS_INIT(&idleSettings, IdleCannotWakeFromS0);
    idleSettings.UserControlOfIdleSettings = IdleAllowUserControl;

    status = WdfDeviceAssignS0IdleSettings(wdfDevice, &idleSettings);
    if (!NT_SUCCESS(status)) {
        TraceError(
            TraceLoggingPointer(wdfDevice, "WdfDevice"),
            TraceLoggingString("Failed to assign S0 idle settings", "Error"),
            TraceLoggingNTStatus(status, "Status")
        );
        goto out;
    }

    // if_re里注释掉了，不知道为啥
    // WDF_DEVICE_POWER_POLICY_WAKE_SETTINGS wakeSettings;
    // WDF_DEVICE_POWER_POLICY_WAKE_SETTINGS_INIT(&wakeSettings);
    // wakeSettings.UserControlOfWakeSettings = WakeAllowUserControl;

    // status = WdfDeviceAssignSxWakeSettings(wdfDevice, &wakeSettings);
    // if (!NT_SUCCESS(status)) {
    //     goto out;
    // }

    adapterInit = NetAdapterInitAllocate(wdfDevice);
    if (adapterInit == NULL) {
        TraceError(
            TraceLoggingPointer(wdfDevice, "WdfDevice"),
            TraceLoggingString("Failed to allocate NetAdapterInit", "Error")
        );
        status = STATUS_INSUFFICIENT_RESOURCES;
        goto out;
    }

    NET_ADAPTER_DATAPATH_CALLBACKS datapathCallbacks;
    NET_ADAPTER_DATAPATH_CALLBACKS_INIT(
        &datapathCallbacks,
        EvtAdapterCreateTxQueue,
        EvtAdapterCreateRxQueue);

    NetAdapterInitSetDatapathCallbacks(
        adapterInit,
        &datapathCallbacks);

    WDF_OBJECT_ATTRIBUTES adapterAttributes;
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&adapterAttributes, A222_ADAPTER);

    NETADAPTER netAdapter;
    status = NetAdapterCreate(
        adapterInit,
        &adapterAttributes,
        &netAdapter
    );
    if (!NT_SUCCESS(status)) {
        TraceError(
            TraceLoggingPointer(adapterInit, "AdapterInit"),
            TraceLoggingString("Failed to create NetAdapter", "Error"),
            TraceLoggingNTStatus(status, "Status")
        );
        goto out;
    }

    A222_ADAPTER *adapter = A222GetAdapterContext(netAdapter);
    A222_DEVICE *device = A222GetDeviceContext(wdfDevice);

    device->Adapter = adapter;

    status = InitializeAdapterContext(adapter, wdfDevice, netAdapter);
    if (!NT_SUCCESS(status)) {
        TraceError(
            TraceLoggingPointer(adapter, "Adapter"),
            TraceLoggingString("Failed to initialize adapter context", "Error"),
            TraceLoggingNTStatus(status, "Status")
        );
        goto out;
    }

    status = CreateInterrupt(adapter);
    if (!NT_SUCCESS(status)) {
        TraceError(
            TraceLoggingPointer(adapter, "Adapter"),
            TraceLoggingString("Failed to create interrupt", "Error"),
            TraceLoggingNTStatus(status, "Status")
        );
        goto out;
    }

out:
    if (adapterInit != NULL) {
        NetAdapterInitFree(adapterInit);
    }
    TraceExitResult(status);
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
