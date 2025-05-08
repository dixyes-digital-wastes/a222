
#include "precomp.h"

#include "device.h"
#include "trace.h"
#include "a222_magics.h"

static NTSTATUS GetResource(
    A222_ADAPTER *adapter,
    WDFCMRESLIST resourcesRaw,
    WDFCMRESLIST resourcesTranslated
) {
    TraceEntry(
        TraceLoggingPointer(adapter, "Adapter"),
        TraceLoggingPointer(resourcesRaw, "ResourcesRaw"),
        TraceLoggingPointer(resourcesTranslated, "ResourcesTranslated")
    );

    NTSTATUS status = STATUS_SUCCESS;

    // MS说这俩应该数量顺序一一对应
    ULONG count = WdfCmResourceListGetCount(resourcesRaw);
    NT_ASSERT(count == WdfCmResourceListGetCount(resourcesTranslated));

    int memoryResourceCount = 0;

    for (ULONG i = 0; i < count; i++) {
        PCM_PARTIAL_RESOURCE_DESCRIPTOR rawDescriptor =
            WdfCmResourceListGetDescriptor(resourcesRaw, i);
        PCM_PARTIAL_RESOURCE_DESCRIPTOR translatedDescriptor =
            WdfCmResourceListGetDescriptor(resourcesTranslated, i);

        if (rawDescriptor->Type == CmResourceTypeMemory) {

            // HNS3的BAR2也就是第二个，index为1的memory resource是配置寄存器空间
            if (memoryResourceCount == 1) {
                adapter->ConfRegBase = MmMapIoSpaceEx(
                    translatedDescriptor->u.Memory.Start,
                    translatedDescriptor->u.Memory.Length,
                    PAGE_READWRITE | PAGE_NOCACHE
                );
                if (translatedDescriptor->u.Memory.Length != A222_CONF_REG_SIZE) {
                    TraceError(
                        TraceLoggingString("Invalid configuration register size", "Error"),
                        TraceLoggingPointer(adapter, "Adapter"),
                        TraceLoggingInt32(i, "Index"),
                        TraceLoggingHexUInt64(translatedDescriptor->u.Memory.Start.QuadPart, "Start"),
                        TraceLoggingHexUInt64(translatedDescriptor->u.Memory.Length, "Length")
                    );
                    status = STATUS_INFO_LENGTH_MISMATCH;
                    goto out;
                }
                TraceDebug(
                    TraceLoggingPointer(adapter->ConfRegBase, "ConfRegBase")
                );
            }

            memoryResourceCount++;
        }
    }

    if (memoryResourceCount != 2) {
        TraceError(
            TraceLoggingPointer(adapter, "Adapter"),
            TraceLoggingInt32(memoryResourceCount, "MemoryResourceCount"),
            TraceLoggingString("Invalid memory resource count", "Error")
        );
        status = STATUS_RESOURCE_TYPE_NOT_FOUND;

        goto out;
    }

out:
    TraceExitResult(status);
    return status;
}

static NTSTATUS RegisterScatterGatherDma(
    _In_ A222_ADAPTER *adapter
) {
    NTSTATUS status = STATUS_SUCCESS;

    TraceEntry(
        TraceLoggingPointer(adapter, "Adapter")
    );

    WDF_DMA_ENABLER_CONFIG dmaEnablerConfig;
    WDF_DMA_ENABLER_CONFIG_INIT(
        &dmaEnablerConfig, WdfDmaProfileScatterGather64, A222_MAX_MTU);
    dmaEnablerConfig.Flags |= WDF_DMA_ENABLER_CONFIG_REQUIRE_SINGLE_TRANSFER;
    dmaEnablerConfig.WdmDmaVersionOverride = 3;

    status = WdfDmaEnablerCreate(
        adapter->WdfDevice,
        &dmaEnablerConfig,
        WDF_NO_OBJECT_ATTRIBUTES,
        &adapter->DmaEnabler
    );
    if (!NT_SUCCESS(status)) {
        TraceError(
            TraceLoggingPointer(adapter, "Adapter"),
            TraceLoggingString("Failed to create DMA enabler", "Error"),
            TraceLoggingNTStatus(status, "Status")
        );
        goto out;
    }

out:
    TraceExitResult(status);
    return status;
}

static void playground(A222_ADAPTER *adapter) {
    TraceEntry(
        TraceLoggingPointer(adapter, "Adapter")
    );
    NTSTATUS status = STATUS_SUCCESS;

    goto out;

out:
    TraceExitResult(status);
    return;
}

static NTSTATUS InitializeHardware(
    _In_ A222_ADAPTER *adapter,
    _In_ WDFCMRESLIST resourcesRaw,
    _In_ WDFCMRESLIST resourcesTranslated
) {
    TraceEntry(
        TraceLoggingPointer(adapter, "Adapter"),
        TraceLoggingPointer(resourcesRaw, "ResourcesRaw"),
        TraceLoggingPointer(resourcesTranslated, "ResourcesTranslated")
    );
    NTSTATUS status = STATUS_SUCCESS;
    BYTE pciRevision = 0;

    // 获取PCI revision（从pci配置空间获取）
    {
        BUS_INTERFACE_STANDARD busInterface = { 0 };
        PCI_COMMON_HEADER pciHeader = { 0 };
        // 这个GUID居然在WDM里，WDF想用自己声明了
        const GUID _GUID_BUS_INTERFACE_STANDARD = {
            0x496B8280L, 0x6F25, 0x11D0, {0xBE, 0xAF, 0x08, 0x00, 0x2B, 0xE2, 0x09, 0x2F}
        };
        status = WdfFdoQueryForInterface(
            adapter->WdfDevice,
            &_GUID_BUS_INTERFACE_STANDARD,
            (PINTERFACE)&busInterface,
            sizeof(busInterface),
            1,
            NULL
        );
        if (!NT_SUCCESS(status)) {
            TraceError(
                TraceLoggingPointer(adapter, "Adapter"),
                TraceLoggingString("Failed to query bus interface", "Error"),
                TraceLoggingNTStatus(status, "Status")
            );
            goto out;
        }
        ULONG read = busInterface.GetBusData(
            busInterface.Context,
            PCI_WHICHSPACE_CONFIG,
            &pciHeader,
            0, // offset
            sizeof(pciHeader) // length
        );
        if (read != sizeof(pciHeader)) {
            TraceError(
                TraceLoggingPointer(adapter, "Adapter"),
                TraceLoggingString("Failed to read PCI config space", "Error"),
                TraceLoggingNTStatus(status, "Status")
            );
            status = STATUS_INVALID_PARAMETER;
            goto out;
        }
        TraceDebug(
            TraceLoggingPointer(adapter, "Adapter"),
            TraceLoggingHexUInt16(pciHeader.VendorID, "VendorID"),
            TraceLoggingHexUInt16(pciHeader.DeviceID, "DeviceID"),
            TraceLoggingHexUInt16(pciHeader.Command, "Command"),
            TraceLoggingHexUInt16(pciHeader.Status, "Status"),
            TraceLoggingHexUInt8(pciHeader.RevisionID, "RevisionID"),
            TraceLoggingHexUInt8(pciHeader.ProgIf, "ProgIf"),
            TraceLoggingHexUInt8(pciHeader.SubClass, "SubClass"),
            TraceLoggingHexUInt8(pciHeader.BaseClass, "BaseClass")
        );

        pciRevision = pciHeader.RevisionID;
    }

    status = GetResource(adapter, resourcesRaw, resourcesTranslated);
    if (!NT_SUCCESS(status)) {
        TraceError(
            TraceLoggingPointer(adapter, "Adapter"),
            TraceLoggingString("Failed to get resources", "Error"),
            TraceLoggingNTStatus(status, "Status")
        );
        goto out;
    }

    status = RegisterScatterGatherDma(adapter);
    if (!NT_SUCCESS(status)) {
        TraceError(
            TraceLoggingPointer(adapter, "Adapter"),
            TraceLoggingString("Failed to register scatter gather DMA", "Error"),
            TraceLoggingNTStatus(status, "Status")
        );
        goto out;
    }

    status = InitCommandQueue(adapter);
    if (!NT_SUCCESS(status)) {
        TraceError(
            TraceLoggingPointer(adapter, "Adapter"),
            TraceLoggingString("Failed to initialize command queue", "Error"),
            TraceLoggingNTStatus(status, "Status")
        );
        goto out;
    }

    // 获取一些信息
    {
        A222FirmwareVersion firmwareVersion = { 0 };
        status = QueryFirmwareVersionSync(adapter, &firmwareVersion);
        if (!NT_SUCCESS(status)) {
            TraceError(
                TraceLoggingPointer(adapter, "Adapter"),
                TraceLoggingString("Failed to get firmware version", "Error"),
                TraceLoggingNTStatus(status, "Status")
            );
            goto out;
        }
        TraceInfo(
            TraceLoggingPointer(adapter, "Adapter"),
            TraceLoggingHexUInt32(firmwareVersion.FirmwareVersion, "FirmwareVersion"),
            TraceLoggingHexUInt32(firmwareVersion.HardwareVersion, "HardwareVersion"),
            TraceLoggingHexUInt32(firmwareVersion.APICapabilities, "APICapabilities")
        );
        adapter->FirmwareVersion = firmwareVersion.FirmwareVersion;
        adapter->HardwareRevision = firmwareVersion.HardwareVersion << 8 |
            pciRevision;
        if (
            adapter->HardwareRevision != A222_HARDWARE_REV1 &&
            adapter->HardwareRevision != A222_HARDWARE_REV2 &&
            adapter->HardwareRevision != A222_HARDWARE_REV3
        ) {
            TraceError(
                TraceLoggingPointer(adapter, "Adapter"),
                TraceLoggingString("Invalid hardware revision", "Error"),
                TraceLoggingHexUInt32(adapter->HardwareRevision, "HardwareRevision")
            );
            status = STATUS_INVALID_PARAMETER;
            goto out;
        }
        // TODO: REV3 hclge_comm_firmware_compat_config

        status = ClearHardwareResource(adapter);
        if (!NT_SUCCESS(status)) {
            TraceError(
                TraceLoggingPointer(adapter, "Adapter"),
                TraceLoggingString("Failed to clear hardware resource", "Error"),
                TraceLoggingNTStatus(status, "Status")
            );
            goto out;
        }

        // 这个是给VF用的，我们暂且不支持VF，就判断一下如果不是done就退出（linux驱动行为）
        A222FunctionStatus functionStatus = { 0 };
        status = QueryFunctionStatus(adapter, &functionStatus);
        if (!NT_SUCCESS(status)) {
            TraceError(
                TraceLoggingPointer(adapter, "Adapter"),
                TraceLoggingString("Failed to query function status", "Error"),
                TraceLoggingNTStatus(status, "Status")
            );
            goto out;
        }
        TraceInfo(
            TraceLoggingPointer(adapter, "Adapter"),
            TraceLoggingHexUInt32(functionStatus.VFRSTState[0], "VFRSTState0"),
            TraceLoggingHexUInt32(functionStatus.VFRSTState[1], "VFRSTState1"),
            TraceLoggingHexUInt32(functionStatus.VFRSTState[2], "VFRSTState2"),
            TraceLoggingHexUInt32(functionStatus.VFRSTState[3], "VFRSTState3"),
            TraceLoggingHexUInt8(functionStatus.PFState, "PFState"),
            TraceLoggingHexUInt8(functionStatus.MACId, "MACId"),
            TraceLoggingHexUInt8(functionStatus.PFCountInMAC, "PFCountInMAC"),
            TraceLoggingHexUInt8(functionStatus.PFNum, "PFNum"),
            TraceLoggingHexUInt8(functionStatus.VFNum, "VFNum")
        );
        if (!(functionStatus.PFState & A222_PF_STATE_DONE)) {
            TraceError(
                TraceLoggingPointer(adapter, "Adapter"),
                TraceLoggingString("PF state is not done", "Error"),
                TraceLoggingHexUInt8(functionStatus.PFState, "PFState")
            );
            status = STATUS_INVALID_DEVICE_STATE;
            goto out;
        }
        adapter->MACId = functionStatus.MACId & 0xf; // TODO: macro

        A222PFResources pfResources = { 0 };
        status = QueryPFResources(adapter, &pfResources);
        if (!NT_SUCCESS(status)) {
            TraceError(
                TraceLoggingPointer(adapter, "Adapter"),
                TraceLoggingString("Failed to query PF resources", "Error"),
                TraceLoggingNTStatus(status, "Status")
            );
            goto out;
        }
        TraceDebug(
            TraceLoggingPointer(adapter, "Adapter"),
            TraceLoggingHexUInt16(pfResources.TQPNum, "TQPNum"),
            TraceLoggingHexUInt16(pfResources.BufSize, "BufSize"),
            TraceLoggingHexUInt16(pfResources.MSIXCapLocalIDBaseNIC, "MSIXCapLocalIDBaseNIC"),
            TraceLoggingHexUInt16(pfResources.MSIXCapLocalIDNumberNIC, "MSIXCapLocalIDNumberNIC"),
            TraceLoggingHexUInt16(pfResources.PFInteruptVectorNumberROCE, "PFInteruptVectorNumberROCE"),
            TraceLoggingHexUInt16(pfResources.PFOwnFunctionNumber, "PFOwnFunctionNumber"),
            TraceLoggingHexUInt16(pfResources.TxBufSize, "TxBufSize"),
            TraceLoggingHexUInt16(pfResources.DvBufSize, "DvBufSize"),
            TraceLoggingHexUInt16(pfResources.ExtTQPNum, "ExtTQPNum")
        );
    }

    playground(adapter);

    goto out;

out:
    TraceExitResult(status);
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
    _In_ A222_ADAPTER *adapter
) {
    UNREFERENCED_PARAMETER(adapter);

    NTSTATUS status = STATUS_SUCCESS;

    if (adapter->DmaEnabler != NULL) {
        WdfObjectDelete(adapter->DmaEnabler);
        adapter->DmaEnabler = NULL;
    }
    if (adapter->ConfRegBase != NULL) {
        MmUnmapIoSpace(adapter->ConfRegBase, A222_CONF_REG_SIZE);
        adapter->ConfRegBase = NULL;
    }

    return status;
}

_Use_decl_annotations_
NTSTATUS EvtDeviceReleaseHardware(
    _In_ WDFDEVICE device,
    _In_ WDFCMRESLIST resourcesTranslated
) {
    UNREFERENCED_PARAMETER(resourcesTranslated);

    A222_ADAPTER *adapter = A222GetDeviceContext(device)->Adapter;

    TraceEntry(
        TraceLoggingPointer(adapter, "Adapter"),
        TraceLoggingPointer(resourcesTranslated, "ResourcesTranslated")
    );

    NTSTATUS status = ReleaseHardware(adapter);
    if (!NT_SUCCESS(status)) {
        goto out;
    }

out:
    TraceExitResult(status);
    return status;
}
