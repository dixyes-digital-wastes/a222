
#include "precomp.h"

#include "device.h"
#include "trace.h"
#include "a222_magics.h"

static NTSTATUS GetResource(
    A222_ADAPTER* adapter,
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
    _In_ A222_ADAPTER* adapter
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

static void playground(A222_ADAPTER* adapter) {
    TraceEntry(
        TraceLoggingPointer(adapter, "Adapter")
    );
    NTSTATUS status = STATUS_SUCCESS;

    void *va;
    PHYSICAL_ADDRESS pa;
    A222CmdDesc *pCmdDesc;//, *pCsqHead, *pCrqHead;
    WDFCOMMONBUFFER buffer;

    // 建CSQ和CRQ，测试一下
#define A222_CMQ_DESC_NUM 1024
    status = WdfCommonBufferCreate(
        adapter->DmaEnabler,
        A222_CMQ_DESC_NUM * sizeof(A222CmdDesc),
        WDF_NO_OBJECT_ATTRIBUTES,
        &buffer
    );
    if (!NT_SUCCESS(status)) {
        TraceError(
            TraceLoggingPointer(adapter, "Adapter"),
            TraceLoggingString("Failed to create CSQ common buffer", "Error"),
            TraceLoggingNTStatus(status, "Status")
        );
        goto out;
    }

    va = WdfCommonBufferGetAlignedVirtualAddress(buffer);
    RtlZeroBytes(va, A222_CMQ_DESC_NUM * sizeof(A222CmdDesc));
    pa = WdfCommonBufferGetAlignedLogicalAddress(buffer);

    A222WriteReg(adapter, A222_CSQ_BASEADDR_REG_L, pa.LowPart);
    A222WriteReg(adapter, A222_CSQ_BASEADDR_REG_H, pa.HighPart);
    A222WriteReg(adapter, A222_CSQ_DEPTH_REG,
        A222_CMQ_DESC_NUM >> 3 | // 8的倍数
            0x10000 /* BIT(16), 开启队列 */
    );
    A222WriteReg(adapter, A222_CSQ_TAIL_REG, 0);
    A222WriteReg(adapter, A222_CSQ_HEAD_REG, 0);

    // CRQ没用到 不知道干啥的
    // status = WdfCommonBufferCreate(
    //     adapter->DmaEnabler,
    //     A222_CMQ_DESC_NUM * sizeof(A222CmdDesc),
    //     WDF_NO_OBJECT_ATTRIBUTES,
    //     &buffer
    // );
    // if (!NT_SUCCESS(status)) {
    //     TraceError(
    //         TraceLoggingPointer(adapter, "Adapter"),
    //         TraceLoggingString("Failed to create CRQ common buffer", "Error"),
    //         TraceLoggingNTStatus(status, "Status")
    //     );
    //     goto out;
    // }

    // va = WdfCommonBufferGetAlignedVirtualAddress(buffer);
    // RtlZeroBytes(va, A222_CMQ_DESC_NUM * sizeof(A222CmdDesc));
    // pa = WdfCommonBufferGetAlignedLogicalAddress(buffer);

    // A222WriteReg(adapter, A222_CRQ_BASEADDR_REG_L, pa.LowPart);
    // A222WriteReg(adapter, A222_CRQ_BASEADDR_REG_H, pa.HighPart);
    // A222WriteReg(adapter, A222_CRQ_DEPTH_REG,
    //     A222_CMQ_DESC_NUM >> 3 | // 8的倍数
    //         0x10000 /* BIT(16), 开启队列 */
    // );
    // A222WriteReg(adapter, A222_CRQ_TAIL_REG, 0);
    // A222WriteReg(adapter, A222_CRQ_HEAD_REG, 0);

    // 写CSQ
    pCmdDesc = (A222CmdDesc *)va;
    // 按理来说 这应该转一下小端序，但目前windows支持的平台都是小端
    // 同时A222也只有小端序的平台上有
    pCmdDesc[0].opcode = 1; // HCLGE_OPC_QUERY_FW_VER
    // BIT(4) HCLGE_CMD_FLAG_NO_INTR | BIT(0) HCLGE_CMD_FLAG_IN | BIT(3) HCLGE_CMD_FLAG_WR
    pCmdDesc[0].flags = (1 << 4) | (1 << 0) | (1 << 3);

    // A222_CSQ_TAIL_REG是队列的末尾索引+1，当队列超过长度时回到0
    A222WriteReg(adapter, A222_CSQ_TAIL_REG, 1);

    // 等命令执行完毕
    for (int i = 0; i < 1000000; i++) {
        if (A222ReadReg(adapter, A222_CSQ_HEAD_REG) == 1) {
            // 头==尾，说明命令执行完毕
            TraceDebug(
                TraceLoggingPointer(adapter, "Adapter"),
                TraceLoggingString("Command executed", "Info")
            );
            break;
        }
        KeStallExecutionProcessor(1);
    }

    // 显示结果
    TraceDebug(
        TraceLoggingPointer(adapter, "Adapter"),
        TraceLoggingHexUInt16(pCmdDesc[0].opcode, "Opcode"),
        TraceLoggingHexUInt16(pCmdDesc[0].flags, "Flags"),
        TraceLoggingHexUInt16(pCmdDesc[0].ret, "Return"),
        TraceLoggingHexUInt16(pCmdDesc[0].reserved, "Reserved"),
        TraceLoggingHexUInt32(pCmdDesc[0].data[0], "Data0"),
        TraceLoggingHexUInt32(pCmdDesc[0].data[1], "Data1"),
        TraceLoggingHexUInt32(pCmdDesc[0].data[2], "Data2"),
        TraceLoggingHexUInt32(pCmdDesc[0].data[3], "Data3"),
        TraceLoggingHexUInt32(pCmdDesc[0].data[4], "Data4"),
        TraceLoggingHexUInt32(pCmdDesc[0].data[5], "Data5")
    );


out:
    TraceExitResult(status);
    return;
}

static NTSTATUS InitializeHardware(
    _In_ A222_ADAPTER* adapter,
    _In_ WDFCMRESLIST resourcesRaw,
    _In_ WDFCMRESLIST resourcesTranslated
) {
    TraceEntry(
        TraceLoggingPointer(adapter, "Adapter"),
        TraceLoggingPointer(resourcesRaw, "ResourcesRaw"),
        TraceLoggingPointer(resourcesTranslated, "ResourcesTranslated")
    );
    NTSTATUS status = STATUS_SUCCESS;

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
    _In_ A222_ADAPTER* adapter
) {
    UNREFERENCED_PARAMETER(adapter);

    NTSTATUS status = STATUS_SUCCESS;

    if (adapter->DmaEnabler != NULL) {
        WdfObjectDelete(adapter->DmaEnabler);
        adapter->DmaEnabler = NULL;
    }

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
    TraceExitResult(status);
    return status;
}
