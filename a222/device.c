
#include "precomp.h"

#include "common.h"
#include "device.h"
#include "trace.h"
#include "interrupt.h"
#include "hw_init.h"
#include "pll_client.h"
#include "queue.h"
#include "ring.h"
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

    ULONG memoryResourceCount = 0;
    ULONG interruptResourceCount = 0;

    for (ULONG i = 0; i < count; i++) {
        PCM_PARTIAL_RESOURCE_DESCRIPTOR rawDescriptor =
            WdfCmResourceListGetDescriptor(resourcesRaw, i);
        PCM_PARTIAL_RESOURCE_DESCRIPTOR translatedDescriptor =
            WdfCmResourceListGetDescriptor(resourcesTranslated, i);

        if (rawDescriptor->Type == CmResourceTypeMemory) {

            // HNS3的BAR2也就是第二个，index为1的memory resource是配置寄存器空间
            if (memoryResourceCount == 1) {
                if (translatedDescriptor->u.Memory.Length != A222_CONF_REG_SIZE) {
                    A222LogError(
                        "Invalid BAR2 length: 0x%lx (expected 0x%x)\n",
                        translatedDescriptor->u.Memory.Length,
                        A222_CONF_REG_SIZE
                    );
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
                adapter->ConfRegBase = MmMapIoSpaceEx(
                    translatedDescriptor->u.Memory.Start,
                    translatedDescriptor->u.Memory.Length,
                    PAGE_READWRITE | PAGE_NOCACHE
                );
                if (adapter->ConfRegBase == NULL) {
                    A222LogError(
                        "MmMapIoSpaceEx failed for BAR2 PA=0x%llx len=0x%lx\n",
                        (unsigned long long)translatedDescriptor->u.Memory.Start.QuadPart,
                        translatedDescriptor->u.Memory.Length
                    );
                    TraceError(
                        TraceLoggingString("Failed to map configuration register space", "Error"),
                        TraceLoggingPointer(adapter, "Adapter"),
                        TraceLoggingHexUInt64(translatedDescriptor->u.Memory.Start.QuadPart, "Start"),
                        TraceLoggingHexUInt64(translatedDescriptor->u.Memory.Length, "Length")
                    );
                    status = STATUS_INSUFFICIENT_RESOURCES;
                    goto out;
                }
                TraceDebug(
                    TraceLoggingPointer(adapter->ConfRegBase, "ConfRegBase")
                );
            }

            memoryResourceCount++;
        } else if (rawDescriptor->Type == CmResourceTypeInterrupt) {
            interruptResourceCount ++;
        }
    }

    if (memoryResourceCount != 2) {
        A222LogError("Invalid memory resource count: %lu (expected 2)\n", memoryResourceCount);
        TraceError(
            TraceLoggingPointer(adapter, "Adapter"),
            TraceLoggingInt32(memoryResourceCount, "MemoryResourceCount"),
            TraceLoggingString("Invalid memory resource count", "Error")
        );
        status = STATUS_RESOURCE_TYPE_NOT_FOUND;

        goto out;
    }

    // Require at least the minimum MSI-X vector count (misc + 1 data queue)
    if (interruptResourceCount < A222_MIN_VECTOR_NUM) {
        A222LogError(
            "Invalid interrupt resource count: %lu (need >= %u)\n",
            interruptResourceCount,
            A222_MIN_VECTOR_NUM
        );
        TraceError(
            TraceLoggingPointer(adapter, "Adapter"),
            TraceLoggingInt32(interruptResourceCount, "InterruptResourceCount"),
            TraceLoggingString("Invalid interrupt resource count", "Error")
        );
        status = STATUS_INSUFFICIENT_RESOURCES;
        goto out;
    }
    adapter->InterruptCount = interruptResourceCount;
    A222LogInfo(
        "Resources: ConfRegBase=%p InterruptCount=%lu\n",
        adapter->ConfRegBase,
        adapter->InterruptCount
    );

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
        &dmaEnablerConfig, WdfDmaProfileScatterGather64, A222_MAX_DMA_TRANSFER_SIZE);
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
            A222LogError("WdfFdoQueryForInterface failed: 0x%08lx\n", status);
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
        if (busInterface.InterfaceDereference != NULL) {
            busInterface.InterfaceDereference(busInterface.Context);
        }
        if (read != sizeof(pciHeader)) {
            status = STATUS_INVALID_PARAMETER;
            A222LogError("GetBusData read %lu bytes (expected %llu)\n", read, (unsigned long long)sizeof(pciHeader));
            TraceError(
                TraceLoggingPointer(adapter, "Adapter"),
                TraceLoggingString("Failed to read PCI config space", "Error"),
                TraceLoggingUInt32(read, "BytesRead"),
                TraceLoggingNTStatus(status, "Status")
            );
            goto out;
        }
        A222LogInfo(
            "PCI device: VID=0x%04x DID=0x%04x Rev=0x%02x\n",
            pciHeader.VendorID,
            pciHeader.DeviceID,
            pciHeader.RevisionID
        );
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
        if (pciHeader.VendorID != A222_PCI_VENDOR_ID) {
            TraceError(
                TraceLoggingPointer(adapter, "Adapter"),
                TraceLoggingString("Invalid vendor ID", "Error"),
                TraceLoggingHexUInt16(pciHeader.VendorID, "VendorID")
            );
            status = STATUS_INVALID_PARAMETER;
            goto out;
        }
        adapter->PciDeviceId = pciHeader.DeviceID;
        switch (pciHeader.DeviceID) {
            case A222_PCI_DEVICE_ID_GE:
                adapter->DcbSupported = FALSE;
                break;
            case A222_PCI_DEVICE_ID_25GE_RDMA_MACSEC:
                adapter->Capabilities.MACSecSupport = 1;
                // fallthrough
            case A222_PCI_DEVICE_ID_25GE_RDMA:
                adapter->Capabilities.RoCESupport = 1;
                adapter->DcbSupported = TRUE;
                // fallthrough
            case A222_PCI_DEVICE_ID_25GE:
                adapter->Capabilities.E25G = 1;
                break;
                // TODO: 虽然不太可能do：A224, A225, A226, A228, A22E, A22F
            default:
                TraceError(
                    TraceLoggingPointer(adapter, "Adapter"),
                    TraceLoggingString("Unsupported device ID", "Error"),
                    TraceLoggingHexUInt16(pciHeader.DeviceID, "DeviceID")
                );
                status = STATUS_INVALID_PARAMETER;
                goto out;
        }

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

    status = A222CreateInterrupts(adapter, resourcesRaw, resourcesTranslated);
    if (!NT_SUCCESS(status)) {
        A222LogError("A222CreateInterrupts failed: 0x%08lx\n", status);
        TraceError(
            TraceLoggingPointer(adapter, "Adapter"),
            TraceLoggingString("Failed to create MSI-X interrupts", "Error"),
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

    // Defensively wait for any in-progress PF/Global reset to finish before touching CSQ.
    (VOID)A222WaitHwResetDone(adapter, 5000u);

    // Initialize command send queue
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
        // Query firmware version and hardware revision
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
        A222LogInfo(
            "FW=0x%08lx HWRev=0x%02lx APICap=0x%08lx\n",
            adapter->FirmwareVersion,
            adapter->HardwareRevision,
            firmwareVersion.APICapabilities
        );
        if (
            // V1 疑似没存在过？
            // adapter->HardwareRevision != A222_HARDWARE_REV1 &&
            adapter->HardwareRevision != A222_HARDWARE_REV2 &&
            adapter->HardwareRevision != A222_HARDWARE_REV3
        ) {
            A222LogError("Unsupported hardware revision: 0x%02lx\n", adapter->HardwareRevision);
            TraceError(
                TraceLoggingPointer(adapter, "Adapter"),
                TraceLoggingString("Invalid hardware revision", "Error"),
                TraceLoggingHexUInt32(adapter->HardwareRevision, "HardwareRevision")
            );
            status = STATUS_INVALID_PARAMETER;
            goto out;
        }
        // TODO: REV3 firmware capability negotiation
    }

    // Clear stale hardware state
    status = ClearHardwareResource(adapter);
    if (!NT_SUCCESS(status)) {
        TraceError(
            TraceLoggingPointer(adapter, "Adapter"),
            TraceLoggingString("Failed to clear hardware resource", "Error"),
            TraceLoggingNTStatus(status, "Status")
        );
        goto out;
    }

    // Query PF capabilities and function status
    {
        // Wait/verify PF function ready state (VF is not supported)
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
        adapter->IsMainPf = ((functionStatus.PFState & A222_PF_STATE_MAIN) != 0u) ? TRUE : FALSE;
    }

    {
        // Query PF queue, buffer, and MSI-X resources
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
        adapter->TQPNum = (USHORT)(pfResources.TQPNum + pfResources.ExtTQPNum);
        ULONG activeProcs = KeQueryActiveProcessorCountEx(ALL_PROCESSOR_GROUPS);
        if (activeProcs > 0 && activeProcs < (ULONG)adapter->TQPNum) {
            adapter->TQPNum = (USHORT)activeProcs;
        }
        adapter->PktBufSize = pfResources.BufSize << 7; // TODO: macro
        
        if (pfResources.TxBufSize) {
            adapter->TxBufSize = pfResources.TxBufSize << 7; // TODO: macro
        } else {
            adapter->TxBufSize = A222_DEFAULT_TX_BUF_SIZE;
        }
        adapter->TxBufSize = A222AlignUp(adapter->TxBufSize, A222_BUF_SIZE_UNIT);

        if (pfResources.DvBufSize) {
            adapter->DvBufSize = pfResources.DvBufSize << 7; // TODO: macro
        } else {
            adapter->DvBufSize = A222_DEFAULT_DV_BUF_SIZE;
        }
        adapter->DvBufSize = A222AlignUp(adapter->DvBufSize, A222_BUF_SIZE_UNIT);

        adapter->NICMSICount = pfResources.MSIXCapLocalIDNumberNIC;
        if (adapter->NICMSICount < A222_MIN_VECTOR_NUM) {
            A222LogError("Insufficient NIC MSIX count: %u\n", adapter->NICMSICount);
            TraceError(
                TraceLoggingPointer(adapter, "Adapter"),
                TraceLoggingString("Invalid NIC MSIX count", "Error"),
                TraceLoggingHexUInt16(adapter->NICMSICount, "NICMSICount")
            );
            status = STATUS_INSUFFICIENT_RESOURCES;
            goto out;
        }

        if (adapter->Capabilities.RoCESupport) {
            adapter->ROCEMSICount = pfResources.PFInteruptVectorNumberROCE;
            adapter->MSICount = (USHORT)(adapter->NICMSICount + adapter->ROCEMSICount);
        } else {
            adapter->MSICount = adapter->NICMSICount;
        }
        A222LogInfo(
            "PF resources: TQPNum=%u (hw=%u+%u) NICMSI=%u TotalMSI=%u PktBuf=%lu TxBuf=%lu DvBuf=%lu\n",
            adapter->TQPNum,
            pfResources.TQPNum,
            pfResources.ExtTQPNum,
            adapter->NICMSICount,
            adapter->MSICount,
            adapter->PktBufSize,
            adapter->TxBufSize,
            adapter->DvBufSize
        );
    }

    // Query device-revision-specific limits
    {
        if (adapter->HardwareRevision < A222_HARDWARE_REV3) {
            adapter->MacStatRegNum = A222_MAC_STATS_MAX_NUM_V1;
            // TODO: devspec
        } else {
            // V3 懒得实现了，等我有了机器再说把
            // TODO: V3
            adapter->MacStatRegNum = A222_MAC_STATS_MAX_NUM_V2;
            // devspec here
            TraceError(
                TraceLoggingPointer(adapter, "Adapter"),
                TraceLoggingString("Unsupported hardware revision", "Error"),
                TraceLoggingHexUInt32(adapter->HardwareRevision, "HardwareRevision")
            );
            status = STATUS_INVALID_PARAMETER;
            goto out;
        }
    }

    // Load firmware configuration parameters
    {
        status = GetCfgParam(adapter, &adapter->Config);
        if (!NT_SUCCESS(status)) {
            TraceError(
                TraceLoggingPointer(adapter, "Adapter"),
                TraceLoggingString("Failed to get configuration parameters", "Error"),
                TraceLoggingNTStatus(status, "Status")
            );
            goto out;
        }
        TraceDebug(
            TraceLoggingPointer(adapter, "Adapter"),
            TraceLoggingHexUInt8FixedArray((const UINT8 * const)& adapter->Config.MACAddress.Address, 6, "MACAddress"),
            TraceLoggingHexUInt32(adapter->Config.NUMANodeMap, "NUMANodeMap"),
            TraceLoggingHexUInt32(adapter->Config.VFRSSSizeMax, "VFRSSSizeMax"),
            TraceLoggingHexUInt32(adapter->Config.PFRSSSizeMax, "PFRSSSizeMax"),
            TraceLoggingHexUInt32(adapter->Config.TxSpareBufSize, "TxSpareBufSize"),
            TraceLoggingHexUInt16(adapter->Config.TQPDescNum, "TQPDescNum"),
            TraceLoggingHexUInt16(adapter->Config.RxBufSize, "RxBufSize"),
            TraceLoggingHexUInt16(adapter->Config.UMVSpace, "UMVSpace"),
            TraceLoggingHexUInt16(adapter->Config.SpeedAbility, "SpeedAbility"),
            TraceLoggingHexUInt8(adapter->Config.TCCount, "TCCount"),
            TraceLoggingHexUInt8(adapter->Config.PhyAddress, "PhyAddress"),
            TraceLoggingHexUInt8(adapter->Config.DefaultSpeed, "DefaultSpeed"),
            TraceLoggingHexUInt8(adapter->Config.MediaType, "MediaType"),
            TraceLoggingHexUInt8(adapter->Config.VLANFilteringCapability, "VLANFilteringCapability")
        );
        adapter->CurrentAddress = adapter->Config.MACAddress;
        adapter->PhyAddress = adapter->Config.PhyAddress;

        // Compute power-of-2 ActiveQueueCount bounded by TQPNum, PFRSSSizeMax,
        // A222_MAX_QUEUES, and available data MSI-X vectors (ActiveInterruptCount - 1).
        ULONG maxQueues = adapter->TQPNum;
        if (maxQueues > A222_MAX_QUEUES) {
            maxQueues = A222_MAX_QUEUES;
        }
        if (adapter->ActiveInterruptCount > 1u) {
            ULONG maxDataVecs = adapter->ActiveInterruptCount - 1u;
            if (maxQueues > maxDataVecs) {
                maxQueues = maxDataVecs;
            }
        } else {
            maxQueues = 1u;
        }
        if (adapter->NICMSICount > 1u && maxQueues > (ULONG)(adapter->NICMSICount - 1u)) {
            maxQueues = (ULONG)(adapter->NICMSICount - 1u);
        }
        if (adapter->Config.PFRSSSizeMax > 0u && maxQueues > adapter->Config.PFRSSSizeMax) {
            maxQueues = adapter->Config.PFRSSSizeMax;
        }
        // Round down to a power of 2 (required by NetAdapterCx RSS NumberOfQueues).
        USHORT activeQ = 1u;
        while ((ULONG)(activeQ << 1) <= maxQueues) {
            activeQ = (USHORT)(activeQ << 1);
        }
        adapter->ActiveQueueCount = activeQ;
        adapter->RssSupported = (activeQ > 1u) ? TRUE : FALSE;
        adapter->MtuSize = A222_DEFAULT_MTU;
        adapter->RxBufSize = A222_RX_BUF_SIZE_2K;
        adapter->RxBdLenType = A222_BD_SIZE_2048_TYPE;

        A222LogInfo(
            "Config: MAC=%02x:%02x:%02x:%02x:%02x:%02x Media=%u SpeedAbility=0x%04x TQPNum=%u ActiveQ=%u TQPDesc=%u RxBuf=%u\n",
            adapter->Config.MACAddress.Address[0],
            adapter->Config.MACAddress.Address[1],
            adapter->Config.MACAddress.Address[2],
            adapter->Config.MACAddress.Address[3],
            adapter->Config.MACAddress.Address[4],
            adapter->Config.MACAddress.Address[5],
            adapter->Config.MediaType,
            adapter->Config.SpeedAbility,
            adapter->TQPNum,
            adapter->ActiveQueueCount,
            adapter->Config.TQPDescNum,
            adapter->Config.RxBufSize
        );
    }

    // MSI-X interrupt objects are initialized in GetResource above

    // Allocate TQP descriptor rings (enabled on queue start)
    {
        status = AllocateTQPs(adapter);
        if (!NT_SUCCESS(status)) {
            A222LogError("AllocateTQPs failed: 0x%08lx\n", status);
            TraceError(
                TraceLoggingPointer(adapter, "Adapter"),
                TraceLoggingString("Failed to allocate TQPs", "Error"),
                TraceLoggingNTStatus(status, "Status")
            );
            goto out;
        }
    }

    status = A222CreateResetWorkItem(adapter);
    if (!NT_SUCCESS(status)) {
        A222LogError("A222CreateResetWorkItem failed: 0x%08lx\n", status);
        goto out;
    }

    status = A222CreateRxPoolReapWorkItem(adapter);
    if (!NT_SUCCESS(status)) {
        A222LogError("A222CreateRxPoolReapWorkItem failed: 0x%08lx\n", status);
        goto out;
    }

    // Read INF tuning parameters before PF HW init so MAC/buffer/pause/PHY/VLAN/GL
    // are programmed in one pass and preserved across D3->D0 resume.
    A222ReadRegistryConfig(adapter);

    adapter->LastConfiguredFwSpeed = 0xFFu;
    adapter->Pll25GCapLogged = FALSE;
    adapter->SpeedCappedByPllPolicy = FALSE;
    adapter->Pll25GAcquireDenied = FALSE;
    adapter->Pll25GAcquireRetryCount = 0u;
    adapter->SfpCapRetryCount = 0u;

    // Discover optional a222pll helper driver before PF HW init so 25G policy is
    // enforced prior to the first 0x0309 speed command and NetAdapter capability report.
    (VOID)A222PllClientInit(adapter);
    if ((adapter->Config.SpeedAbility & A222_MAC_SPEED_25G_BIT) != 0u &&
        adapter->Config.MediaType != A222_MEDIA_TYPE_COPPER &&
        !A222PllClientIsConnected(adapter)) {
        if (!adapter->Allow25GWithoutPllHelper) {
            A222LogInfo("a222pll not found; capping max speed below 25G\n");
            adapter->Pll25GCapLogged = TRUE;
        } else {
            A222LogInfo(
                "WARNING: a222pll not found with Allow25GWithoutPllHelper=1; relying on BIOS NIC_PLL1=2000 MHz for 25G\n"
            );
        }
    }

    KeWaitForSingleObject(&adapter->MacStateLock, Executive, KernelMode, FALSE, NULL);
    status = A222InitHardwarePf(adapter);
    if (!NT_SUCCESS(status)) {
        KeReleaseMutex(&adapter->MacStateLock, FALSE);
        A222LogError("A222InitHardwarePf failed: 0x%08lx\n", status);
        TraceError(
            TraceLoggingPointer(adapter, "Adapter"),
            TraceLoggingString("Failed to initialize PF hardware", "Error"),
            TraceLoggingNTStatus(status, "Status")
        );
        goto out;
    }

    adapter->HardwareInitialized = TRUE;
    adapter->Suspended = FALSE;
    adapter->InD0 = TRUE;
    BOOLEAN needDeferredPllPromote = adapter->SpeedCappedByPllPolicy;
    KeReleaseMutex(&adapter->MacStateLock, FALSE);

    // If a222pll arrived while HardwareInitialized was still FALSE, re-run
    // promotion now so a 25G-only peer is never stuck capped below 25G.
    if (needDeferredPllPromote && A222PllClientIsConnected(adapter)) {
        A222OnPllHelperArrived(adapter);
    }

    A222EnableMiscVector(adapter, TRUE);

    status = AdapterStart(adapter);
    if (!NT_SUCCESS(status)) {
        A222LogError("AdapterStart failed: 0x%08lx\n", status);
        TraceError(
            TraceLoggingPointer(adapter, "Adapter"),
            TraceLoggingString("Failed to start adapter", "Error"),
            TraceLoggingNTStatus(status, "Status")
        );
        goto out;
    }

    status = A222StartLinkMonitor(adapter);
    if (!NT_SUCCESS(status)) {
        A222LogError("A222StartLinkMonitor failed: 0x%08lx\n", status);
        goto out;
    }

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
    NTSTATUS status = STATUS_SUCCESS;

    A222DisableAllVectors(adapter);
    KeFlushQueuedDpcs();
    A222DeleteResetWorkItem(adapter);
    // Re-mask vectors and flush DPCs after deleting the reset workitem so a
    // preempted workitem can never leave 0x20400 = 1 before MmUnmapIoSpace.
    A222DisableAllVectors(adapter);
    KeFlushQueuedDpcs();
    A222StopLinkMonitor(adapter);

    KeWaitForSingleObject(&adapter->MacStateLock, Executive, KernelMode, FALSE, NULL);
    adapter->HardwareInitialized = FALSE;
    adapter->InD0 = FALSE;

    A222LedForceOffLocked(adapter, &adapter->LedState);
    A222ClearLedHoldersLocked(adapter);

    if (adapter->ConfRegBase != NULL && adapter->CSQ.queue != NULL) {
        if (!adapter->Suspended && InterlockedCompareExchange(&adapter->CSQ.disabled, 0, 0) == 0) {
            (VOID)A222RasDisableHwErrors(adapter, &adapter->Ras);
            (VOID)A222SetMacMode(adapter, FALSE);
            A222DropMacSpeedForTeardownLocked(adapter);
        }
        StopCommandQueue(adapter);
    } else if (adapter->ConfRegBase != NULL) {
        StopCommandQueue(adapter);
    }
    KeReleaseMutex(&adapter->MacStateLock, FALSE);

    // Tear-down ordering: release 2G vote and disconnect from a222pll AFTER MAC is stopped / <=10G.
    (VOID)A222PllClientRelease2G(adapter);
    A222PllClientCleanup(adapter);

    // Flush and delete async RX pool reaper, then wait for all driver-managed RX
    // buffer pools to be freed at PASSIVE_LEVEL before deleting DmaEnabler.
    A222DeleteRxPoolReapWorkItem(adapter);
    A222ReapRetiredRxPools(adapter, TRUE);

    {
        WDFDMAENABLER dmaEnabler = (WDFDMAENABLER)InterlockedExchangePointer(
            (PVOID volatile *)&adapter->DmaEnabler,
            NULL
        );
        if (dmaEnabler != NULL) {
            WdfObjectDelete(dmaEnabler);
        }
        adapter->DummyRxSinkPa.QuadPart = 0;

        WDFMEMORY tqpMem = (WDFMEMORY)InterlockedExchangePointer(
            (PVOID volatile *)&adapter->TqpArrayMemory,
            NULL
        );
        adapter->TQPs = NULL;
        if (tqpMem != NULL) {
            WdfObjectDelete(tqpMem);
        }
    }
    if (adapter->ConfRegBase != NULL) {
        MmUnmapIoSpace(adapter->ConfRegBase, A222_CONF_REG_SIZE);
        adapter->ConfRegBase = NULL;
    }

    InterlockedExchange(&adapter->PendingResetBits, 0);
    InterlockedExchange(&adapter->PendingMiscErrBits, 0);
    InterlockedExchange(&adapter->PendingRasErrBits, 0);
    InterlockedExchange(&adapter->ResetInProgress, 0);
    InterlockedExchange(&adapter->SelftestActive, 0);
    adapter->IsMainPf = FALSE;
    adapter->RasStickyRetryCount = 0u;
    adapter->DimEnabled = FALSE;
    for (ULONG q = 0u; q < A222_MAX_QUEUES; q++) {
        A222DimInit(&adapter->RxDim[q], 0u);
        A222DimInit(&adapter->TxDim[q], 1u);
        adapter->DataVectorEvents[q] = 0ULL;
    }
    adapter->HardwareInitialized = FALSE;
    adapter->Suspended = FALSE;
    adapter->InD0 = FALSE;
    adapter->PhyLinkUp = FALSE;
    adapter->MacEnabled = FALSE;
    adapter->ActiveQueueStartCount = 0u;
    adapter->McAddrCount = 0u;
    adapter->McTableOverflow = FALSE;
    RtlZeroMemory(adapter->McAddrList, sizeof(adapter->McAddrList));
    adapter->PromiscUc = FALSE;
    adapter->PromiscMc = FALSE;
    adapter->PromiscBc = FALSE;
    adapter->RssIndirInitialized = FALSE;
    WriteBooleanNoFence(&adapter->RssEnabled, FALSE);
    WriteULongNoFence(&adapter->RssProtocolType, 0u);
    adapter->VlanConfigInitialized = FALSE;
    adapter->PriorityTaggingEnabled = FALSE;
    adapter->VlanTaggingEnabled = FALSE;
    adapter->RxVlanStripEnabled = FALSE;
    adapter->StaticVlanId = 0u;
    WriteBooleanNoFence(&adapter->RxRscIPv4Enabled, FALSE);
    WriteBooleanNoFence(&adapter->RxRscIPv6Enabled, FALSE);
    adapter->HwGroEnabled = FALSE;
    adapter->RegistryConfigRead = FALSE;
    adapter->OverrideAddress = FALSE;
    adapter->ConfiguredFecMode = A222_REG_FEC_AUTO;
    adapter->FiberSpeedForced = FALSE;
    adapter->Allow25GWithoutPllHelper = FALSE;
    adapter->Pll25GCapLogged = FALSE;
    adapter->SpeedCappedByPllPolicy = FALSE;
    adapter->Pll25GAcquireDenied = FALSE;
    adapter->Pll25GAcquireRetryCount = 0u;
    adapter->SfpCapRetryCount = 0u;
    adapter->LastConfiguredFwSpeed = 0xFFu;
    adapter->SfpActiveSpeed = 0u;
    adapter->SfpSpeedAbility = 0u;
    adapter->SfpModuleType = 0u;
    adapter->SfpActiveFec = 0u;
    adapter->SfpFecAbility = 0u;
    adapter->SfpAutoneg = 0u;
    adapter->SfpAutonegAbility = 0u;
    adapter->SfpLaneNum = 0u;
    adapter->SfpInfoLogged = FALSE;
    RtlZeroMemory(adapter->MacStats, sizeof(adapter->MacStats));
    RtlZeroMemory(adapter->TqpTxHwPkts, sizeof(adapter->TqpTxHwPkts));
    RtlZeroMemory(adapter->TqpRxHwPkts, sizeof(adapter->TqpRxHwPkts));
    adapter->MacStatsCount = 0u;
    adapter->UseLegacyMacStats = FALSE;
    adapter->StatsPollTick = 0u;
    adapter->LastHwStatsRefresh100ns = 0ULL;
    adapter->SfpEepromCacheLen = 0u;
    adapter->SfpEepromCachePresent = FALSE;
    adapter->LastSfpEepromRead100ns = 0ULL;
    adapter->PhyAutonegEnabled = FALSE;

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
