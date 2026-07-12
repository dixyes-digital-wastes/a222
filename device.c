
#include "precomp.h"

#include "common.h"
#include "device.h"
#include "trace.h"
#include "interrupt.h"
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
        } else if (rawDescriptor->Type == CmResourceTypeInterrupt) {
            interruptResourceCount ++;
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

    // see hclge_init_msi
    if (interruptResourceCount < 2) { // TODO: macros
        TraceError(
            TraceLoggingPointer(adapter, "Adapter"),
            TraceLoggingInt32(interruptResourceCount, "InterruptResourceCount"),
            TraceLoggingString("Invalid interrupt resource count", "Error")
        );
        status = STATUS_INSUFFICIENT_RESOURCES;
        goto out;
    }
    adapter->InterruptCount = (ULONG)interruptResourceCount;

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

static NTSTATUS playground(A222_ADAPTER *adapter) {
    TraceEntry(
        TraceLoggingPointer(adapter, "Adapter")
    );
    NTSTATUS status = STATUS_SUCCESS;

    // hns3_init_ring_hw
    for (USHORT i = 0; i < adapter->TQPNum; i++) {
        // we support pf only now
        ResetTQPQueueSync(adapter, i, TRUE);
        SetTQPMapSync(adapter, i, 0, i, FALSE);
        A222TQP *tqp = &adapter->TQPs[i];
        uintptr_t ioOffset;
        // setup tqp register
        if (i < A222_TQP_MAX_SIZE_DEV_V2) {
            ioOffset = A222_TQP_REG_OFFSET + i * A222_TQP_REG_SIZE;
        } else {
            // donot support yet
            status = STATUS_NOT_SUPPORTED;
            goto out;
            // this very confusing in linux kernel driver
            // so we just donot support it
            //ioOffset = A222_TQP_REG_OFFSET + A222_TQP_EXT_REG_OFFSET + (i - A222_TQP_MAX_SIZE_DEV_V2) * A222_TQP_REG_SIZE;
        }

        A222WriteReg(adapter, ioOffset + A222_TQP_RX_RING_BASEADDR_REG_L, tqp->RxDescAddr.LowPart);
        A222WriteReg(adapter, ioOffset + A222_TQP_RX_RING_BASEADDR_REG_H, tqp->RxDescAddr.HighPart);
        A222WriteReg(adapter, ioOffset + A222_TQP_RX_RING_BD_NUM_REG, adapter->Config.TQPDescNum / 8 - 1);
        // this is matching CfgParam1 RxBufSize
        A222WriteReg(adapter, ioOffset + A222_TQP_RX_RING_BD_LEN_REG, A222_BD_SIZE_2048_TYPE);
        // A222WriteReg(adapter, ioOffset + A222_TQP_RX_RING_TAIL_REG, 0);
        // A222WriteReg(adapter, ioOffset + A222_TQP_RX_RING_HEAD_REG, 0);

        A222WriteReg(adapter, ioOffset + A222_TQP_TX_RING_BASEADDR_REG_L, tqp->TxDescAddr.LowPart);
        A222WriteReg(adapter, ioOffset + A222_TQP_TX_RING_BASEADDR_REG_H, tqp->TxDescAddr.HighPart);
        A222WriteReg(adapter, ioOffset + A222_TQP_TX_RING_BD_NUM_REG, adapter->Config.TQPDescNum / 8 - 1);
        // A222WriteReg(adapter, ioOffset + A222_TQP_TX_RING_TAIL_REG, 0);
        // A222WriteReg(adapter, ioOffset + A222_TQP_TX_RING_HEAD_REG, 0);

        ULONG enabled = A222ReadReg(adapter, ioOffset + A222_RING_EN_REG);
        A222WriteReg(adapter, ioOffset + A222_RING_EN_REG, enabled | (1 << 0)); // TODO: macros

        LARGE_INTEGER delay;
        delay.QuadPart = -10000 * 2000; // wait for 2s
        KeDelayExecutionThread(
            KernelMode,
            FALSE,
            &delay
        );
        ULONG head = A222ReadReg(adapter, ioOffset + A222_TQP_RX_RING_HEAD_REG);
        ULONG tail = A222ReadReg(adapter, ioOffset + A222_TQP_RX_RING_TAIL_REG);

        KeMemoryBarrier();
        PMDL mdl = IoAllocateMdl(tqp->RxDesc, sizeof(A222PacketDesc) * adapter->Config.TQPDescNum, FALSE, FALSE, NULL);
        KeFlushIoBuffers(mdl, TRUE, TRUE);
        KeFlushIoBuffers(mdl, FALSE, TRUE);
        IoFreeMdl(mdl);
        for (ULONG c = head; c < tail; c++) {
            A222PacketDesc *desc = &tqp->RxDesc[c];
            KeMemoryBarrier();
            TraceDebug(
                TraceLoggingPointer(adapter, "Adapter"),
                TraceLoggingInt32(i, "tqp index"),
                TraceLoggingInt32(c, "desc index"),
                TraceLoggingPointer(desc, "Desc"),
                TraceLoggingHexUInt64(desc->addr, "packet addr"),
                TraceLoggingHexUInt32(desc->rx.l234Info, "l234Info"),
                TraceLoggingHexUInt16(desc->rx.pktLen, "pktLen"),
                TraceLoggingHexUInt16(desc->rx.size, "size"),
                TraceLoggingHexUInt32(desc->rx.rssHash, "rssHash"),
                TraceLoggingHexUInt16(desc->rx.fdId, "fdId"),
                TraceLoggingHexUInt16(desc->rx.vlanTag, "vlanTag"),
                TraceLoggingHexUInt32(desc->rx.olInfo, "olInfo"),
                TraceLoggingHexUInt32(desc->rx.BDBaseInfo, "BDBaseInfo")
            );
        }
    }
    // todo: hns3_init_tx_ring_tc

    goto out;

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
        if (pciHeader.VendorID != A222_PCI_VENDOR_ID) {
            TraceError(
                TraceLoggingPointer(adapter, "Adapter"),
                TraceLoggingString("Invalid vendor ID", "Error"),
                TraceLoggingHexUInt16(pciHeader.VendorID, "VendorID")
            );
            status = STATUS_INVALID_PARAMETER;
            goto out;
        }
        switch (pciHeader.DeviceID) {
            case A222_PCI_DEVICE_ID_GE:
                break;
            case A222_PCI_DEVICE_ID_25GE_RDMA_MACSEC:
                adapter->Capabilities.MACSecSupport = 1;
                // fallthrough
            case A222_PCI_DEVICE_ID_25GE_RDMA:
                adapter->Capabilities.RoCESupport = 1;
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

    status = RegisterScatterGatherDma(adapter);
    if (!NT_SUCCESS(status)) {
        TraceError(
            TraceLoggingPointer(adapter, "Adapter"),
            TraceLoggingString("Failed to register scatter gather DMA", "Error"),
            TraceLoggingNTStatus(status, "Status")
        );
        goto out;
    }

    // hclge_comm_cmd_queue_init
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
        // hclge_comm_cmd_init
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
            // V1 疑似没存在过？
            // adapter->HardwareRevision != A222_HARDWARE_REV1 &&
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
    }

    // hclge_clear_hw_resource
    status = ClearHardwareResource(adapter);
    if (!NT_SUCCESS(status)) {
        TraceError(
            TraceLoggingPointer(adapter, "Adapter"),
            TraceLoggingString("Failed to clear hardware resource", "Error"),
            TraceLoggingNTStatus(status, "Status")
        );
        goto out;
    }

    // hclge_get_cap
    {
        //  hclge_query_function_status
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
    }

    {
        // hclge_query_pf_resource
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
        adapter->TQPNum = pfResources.TQPNum + pfResources.ExtTQPNum;
        if ((USHORT)KeQueryActiveProcessorCountEx(ALL_PROCESSOR_GROUPS) < adapter->TQPNum) {
            adapter->TQPNum = (USHORT)KeQueryActiveProcessorCountEx(ALL_PROCESSOR_GROUPS);
        }
        adapter->PktBufSize = pfResources.BufSize << 7; // TODO: macro
        
        if (pfResources.TxBufSize) {
            adapter->TxBufSize = pfResources.TxBufSize << 7; // TODO: macro
        } else {
            adapter->TxBufSize = A222_DEFAULT_TX_BUF_SIZE;
        }
        adapter->TxBufSize = roundup(adapter->TxBufSize, A222_BUF_SIZE_UNIT);

        if (pfResources.DvBufSize) {
            adapter->DvBufSize = pfResources.DvBufSize << 7; // TODO: macro
        } else {
            adapter->DvBufSize = A222_DEFAULT_DV_BUF_SIZE;
        }
        adapter->DvBufSize = roundup(adapter->DvBufSize, A222_BUF_SIZE_UNIT);

        adapter->NICMSICount = pfResources.MSIXCapLocalIDNumberNIC;
        if (adapter->NICMSICount < A222_MIN_VECTOR_NUM) {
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
            adapter->MSICount = adapter->NICMSICount + adapter->ROCEMSICount;
        } else {
            adapter->MSICount = adapter->NICMSICount;
        }
    }

    // hclge_query_dev_specs
    {
        if (adapter->HardwareRevision < A222_HARDWARE_REV3) {
            // hclge_query_mac_stats_num
            //  hclge_mac_query_reg_num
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

    // hclge_configure
    {
        // 这里只读A222Cfg到adapter结构体上，linux驱动里还做了很多处理这些值的东西
        // 等我们用到再写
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
    }

    // hclge_init_msi初始化中断的流程在GetResource实现了

    // hclge_alloc_tqps
    {
        // 这里只准备一下tqp，启用在EvtAdapterCreateTxQueue EvtAdapterCreateRxQueue里
        status = AllocateTQPs(adapter);
        if (!NT_SUCCESS(status)) {
            TraceError(
                TraceLoggingPointer(adapter, "Adapter"),
                TraceLoggingString("Failed to allocate TQPs", "Error"),
                TraceLoggingNTStatus(status, "Status")
            );
            goto out;
        }
    }


    status = playground(adapter);
    if (!NT_SUCCESS(status)) {
        // debug fail
        goto out;
    }

    // status = AdapterStart(adapter);
    // if (!NT_SUCCESS(status)) {
    //     TraceError(
    //         TraceLoggingPointer(adapter, "Adapter"),
    //         TraceLoggingString("Failed to start adapter", "Error"),
    //         TraceLoggingNTStatus(status, "Status")
    //     );
    //     goto out;
    // }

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
