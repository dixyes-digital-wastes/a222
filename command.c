#include "precomp.h"

#include "trace.h"
#include "adapter.h"
#include "a222_magics.h"
#include "command.h"


NTSTATUS InitCommandQueue(
    _In_ A222_ADAPTER *adapter
) {
    TraceEntry(
        TraceLoggingPointer(adapter, "Adapter")
    );

    NTSTATUS status = STATUS_SUCCESS;

    void *va;
    PHYSICAL_ADDRESS pa;
    WDFCOMMONBUFFER buffer;

    // create CSQ
    {
        // will be released by wdfdmaenabler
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
        RtlZeroMemory(va, A222_CMQ_DESC_NUM * sizeof(A222CmdDesc));
        pa = WdfCommonBufferGetAlignedLogicalAddress(buffer);

        A222WriteReg(adapter, A222_CSQ_BASEADDR_REG_L, pa.LowPart);
        A222WriteReg(adapter, A222_CSQ_BASEADDR_REG_H, pa.HighPart);
        A222WriteReg(adapter, A222_CSQ_DEPTH_REG,
            A222_CMQ_DESC_NUM >> A222_CMQ_DESC_NUM_SHIFT |
                A222_CMQ_ENABLE
        );
        A222WriteReg(adapter, A222_CSQ_TAIL_REG, 0);
        A222WriteReg(adapter, A222_CSQ_HEAD_REG, 0);

        ExInitializeFastMutex(&adapter->CSQ.lock);
        adapter->CSQ.queue = (A222CmdDesc *)va;
        adapter->CSQ.nextToUse = 0;
        adapter->CSQ.usTimeout = 1000; // 1ms
    }

    // CRQ 没用到，先不写了

out:
    TraceExitResult(status);
    return status;
}

// linux驱动里所有csq、crq发送的cmd都是带HCLGE_COMM_CMD_FLAG_NO_INTR的
// 都要阻塞执行，所以就偷懒不实现异步cmd执行了
_IRQL_requires_same_
_IRQL_requires_max_(APC_LEVEL)
NTSTATUS ExecuteCommandsSync(
    _In_ A222_ADAPTER *adapter,
    _In_ A222CmdQueue *cmdQueue,
    _Inout_ A222CmdDesc *cmdDesc,
    _In_ USHORT cmdCount,
    _In_ USHORT usTimeout
) {
    TraceEntry(
        TraceLoggingPointer(cmdQueue, "CmdQueue"),
        TraceLoggingPointer(cmdDesc, "CmdDesc"),
        TraceLoggingInt32(cmdCount, "CmdCount")
    );

    NTSTATUS status = STATUS_SUCCESS;
    USHORT nextToUse = cmdQueue->nextToUse;

    ExAcquireFastMutex(&cmdQueue->lock);
    if (usTimeout == 0) {
        usTimeout = cmdQueue->usTimeout;
    }

    if (cmdCount > A222_CMQ_DESC_NUM) {
        status = STATUS_INVALID_PARAMETER;
        goto out;
    }

    if (cmdCount + nextToUse <= A222_CMQ_DESC_NUM) {
        RtlCopyMemory(
            &cmdQueue->queue[cmdQueue->nextToUse],
            &cmdDesc[0],
            sizeof(cmdDesc[0]) * cmdCount
        );
        nextToUse += cmdCount;
    } else {
        // [ntu, max) <- [0, cmdCount - ntu)
        RtlCopyMemory(
            &cmdQueue->queue[cmdQueue->nextToUse],
            &cmdDesc[0],
            sizeof(cmdDesc[0]) * (A222_CMQ_DESC_NUM - cmdQueue->nextToUse)
        );
        // [0, new ntu) <- [max - ntu, cmdCount)
        RtlCopyMemory(
            &cmdQueue->queue[0],
            &cmdDesc[A222_CMQ_DESC_NUM - cmdQueue->nextToUse],
            sizeof(cmdDesc[0]) * (nextToUse + cmdCount - A222_CMQ_DESC_NUM)
        );
        nextToUse = cmdCount + nextToUse - A222_CMQ_DESC_NUM;
    }
    A222WriteReg(
        adapter,
        A222_CSQ_TAIL_REG,
        nextToUse
    );

    // 等命令执行完毕
    DWORD commandDone = FALSE;
    USHORT i = 0;
    for (; i < usTimeout; i++) {
        // 头==尾，说明命令执行完毕
        if (A222ReadReg(adapter, A222_CSQ_HEAD_REG) == nextToUse) {
            commandDone = TRUE;
            break;
        }
        LARGE_INTEGER delayInterval = { 
            .QuadPart = -10 // 1us, relative
        };
        KeDelayExecutionThread(KernelMode, FALSE, &delayInterval);
    }
    if (!commandDone) {
        status = STATUS_TIMEOUT;
        TraceError(
            TraceLoggingPointer(adapter, "Adapter"),
            TraceLoggingString("Command timeout", "Error"),
            TraceLoggingNTStatus(status, "Status")
        );
        goto out;
    }

    TraceDebug(
        TraceLoggingPointer(adapter, "Adapter"),
        TraceLoggingUInt16(i, "CommandLoopCount")
    );

    // 读取命令返回值
    if (cmdCount + nextToUse <= A222_CMQ_DESC_NUM) {
        RtlCopyMemory(
            &cmdDesc[0],
            &cmdQueue->queue[cmdQueue->nextToUse],
            sizeof(cmdDesc[0]) * cmdCount
        );
    } else {
        // [0, max - ntu) <- [ntu, max)
        RtlCopyMemory(
            &cmdDesc[0],
            &cmdQueue->queue[cmdQueue->nextToUse],
            sizeof(cmdDesc[0]) * (A222_CMQ_DESC_NUM - cmdQueue->nextToUse)
        );
        // [max - ntu, cmdCount) <- [0, new ntu)
        RtlCopyMemory(
            &cmdDesc[A222_CMQ_DESC_NUM - cmdQueue->nextToUse],
            &cmdQueue->queue[0],
            sizeof(cmdDesc[0]) * (nextToUse - 1)
        );
    }

out:
    cmdQueue->nextToUse = nextToUse;
    ExReleaseFastMutex(&cmdQueue->lock);
    TraceExitResult(status);
    return status;
}

NTSTATUS QueryFirmwareVersionSync(
    _In_ A222_ADAPTER *adapter,
    _Out_ A222FirmwareVersion *version
) {
    TraceEntry(
        TraceLoggingPointer(adapter, "Adapter"),
        TraceLoggingPointer(version, "Version")
    );

    NTSTATUS status = STATUS_SUCCESS;

    A222CmdDesc cmdDesc = { 
        .opcode = A222_OPC_QUERY_FW_VER,
        .flags = A222_CMD_FLAG_NO_INTR | A222_CMD_FLAG_IN | A222_CMD_FLAG_WR
    };

    status = ExecuteCommandsSync(adapter, &adapter->CSQ, &cmdDesc, 1, 0);
    if (!NT_SUCCESS(status)) {
        goto out;
    }

    *version = *(A222FirmwareVersion*)cmdDesc.data;
out:
    TraceExitResult(status);
    return status;
}

NTSTATUS QueryFunctionStatus(
    _In_ A222_ADAPTER *adapter,
    _Out_ A222FunctionStatus *funcStatus
) {
    TraceEntry(
        TraceLoggingPointer(adapter, "Adapter"),
        TraceLoggingPointer(funcStatus, "FunctionStatus")
    );

    NTSTATUS status = STATUS_SUCCESS;

    A222CmdDesc cmdDesc = { 
        .opcode = A222_OPC_QUERY_FUNC_STATUS,
        .flags = A222_CMD_FLAG_NO_INTR | A222_CMD_FLAG_IN | A222_CMD_FLAG_WR
    };

    // linux驱动里这个命令有5次重试，间隔1-2ms
    status = ExecuteCommandsSync(adapter, &adapter->CSQ, &cmdDesc, 1, 10000);
    if (!NT_SUCCESS(status)) {
        goto out;
    }

    *funcStatus = *(A222FunctionStatus*)cmdDesc.data;
out:
    TraceExitResult(status);
    return status;
}

NTSTATUS QueryPFResources(
    _In_ A222_ADAPTER *adapter,
    _Out_ A222PFResources *pfResources
) {
    TraceEntry(
        TraceLoggingPointer(adapter, "Adapter"),
        TraceLoggingPointer(pfResources, "PFResources")
    );

    NTSTATUS status = STATUS_SUCCESS;

    A222CmdDesc cmdDesc = { 
        .opcode = A222_OPC_QUERY_PF_RSRC,
        .flags = A222_CMD_FLAG_NO_INTR | A222_CMD_FLAG_IN | A222_CMD_FLAG_WR
    };

    status = ExecuteCommandsSync(adapter, &adapter->CSQ, &cmdDesc, 1, 0);
    if (!NT_SUCCESS(status)) {
        goto out;
    }

    *pfResources = *(A222PFResources*)cmdDesc.data;
out:
    TraceExitResult(status);
    return status;
}

NTSTATUS ClearHardwareResource(
    _In_ A222_ADAPTER *adapter
) {
    TraceEntry(
        TraceLoggingPointer(adapter, "Adapter")
    );

    NTSTATUS status = STATUS_SUCCESS;

    A222CmdDesc cmdDesc = { 
        .opcode = A222_OPC_CLEAR_HW_RESOURCE,
        .flags = A222_CMD_FLAG_NO_INTR | A222_CMD_FLAG_IN
    };

    status = ExecuteCommandsSync(adapter, &adapter->CSQ, &cmdDesc, 1, 0);
    if (!NT_SUCCESS(status)) {
        goto out;
    }

out:
    TraceExitResult(status);
    return status;
}

NTSTATUS GetCfgParam(
    _In_ A222_ADAPTER *adapter,
    _Out_ A222Cfg *cfg
) {
    TraceEntry(
        TraceLoggingPointer(adapter, "Adapter"),
        TraceLoggingPointer(cfg, "Cfg")
    );

    NTSTATUS status = STATUS_SUCCESS;

    A222CmdDesc cmdDescs[2] = { // TODO: macros
        {
            .opcode = A222_OPC_GET_CFG_PARAM,
            .flags = A222_CMD_FLAG_NO_INTR | A222_CMD_FLAG_IN | A222_CMD_FLAG_WR
        },
        {
            .opcode = A222_OPC_GET_CFG_PARAM,
            .flags = A222_CMD_FLAG_NO_INTR | A222_CMD_FLAG_IN | A222_CMD_FLAG_WR
        }
    };
    // magic (see hclge_get_cfg)
    cmdDescs[0].data[0] = ((0 * 16) << 0) | ((16 / 4) << 24);
    cmdDescs[1].data[0] = ((1 * 16) << 0) | ((16 / 4) << 24);

    status = ExecuteCommandsSync(adapter, &adapter->CSQ, cmdDescs, 2, 0);
    if (!NT_SUCCESS(status)) {
        goto out;
    }

    A222CfgParam1 *cfgParam1 = (A222CfgParam1*)&cmdDescs[0].data[2];
    A222CfgParam2 *cfgParam2 = (A222CfgParam2*)&cmdDescs[1].data[2];
    TraceDebug(
        TraceLoggingPointer(adapter, "Adapter"),
        TraceLoggingHexUInt8(cfgParam1->VMDQVportNum, "CfgParam1.VMDQVportNum"),
        TraceLoggingHexUInt8(cfgParam1->TCCount, "CfgParam1.TCCount"),
        TraceLoggingHexUInt16(cfgParam1->TQPDescNum, "CfgParam1.TQPDescNum"),
        TraceLoggingHexUInt8(cfgParam1->PhyAddress, "CfgParam1.PhyAddress"),
        TraceLoggingHexUInt8(cfgParam1->MediaType, "CfgParam1.MediaType"),
        TraceLoggingHexUInt16(cfgParam1->RxBufSize, "CfgParam1.RxBufSize"),
        TraceLoggingHexUInt8Array(cfgParam1->LEMACAddress, 6, "CfgParam1.LEMACAddress"),
        TraceLoggingHexUInt8(cfgParam1->DefaultSpeed, "CfgParam1.DefaultSpeed"),
        TraceLoggingHexUInt8(cfgParam1->VFRSSSizeMax, "CfgParam1.VFRSSSizeMax"),
        TraceLoggingHexUInt32(cfgParam2->NUMANodeMap, "CfgParam2.NUMANodeMap"),
        TraceLoggingHexUInt8(cfgParam2->SpeedAbility, "CfgParam2.SpeedAbility"),
        TraceLoggingHexUInt8(cfgParam2->VLANFilteringCapability, "CfgParam2.VLANFilteringCapability"),
        TraceLoggingHexUInt8(cfgParam2->ExtSpeedAbility, "CfgParam2.ExtSpeedAbility"),
        TraceLoggingHexUInt16(cfgParam2->UMVSpace, "CfgParam2.UMVSpace"),
        TraceLoggingHexUInt16(cfgParam2->PFRSSSizeMaxShift, "CfgParam2.PFRSSSizeMaxShift"),
        TraceLoggingHexUInt16(cfgParam2->TxSpareBufSizeDividedBy4k, "CfgParam2.TxSpareBufSizeDividedBy4k"),
        TraceLoggingHexUInt16(cfgParam2->Reserved1, "CfgParam2.Reserved2"),
        TraceLoggingHexUInt32(cfgParam2->Reserved2, "CfgParam2.Reserved3")
    );
    cfg->TCCount = cfgParam1->TCCount;
    cfg->TQPDescNum = cfgParam1->TQPDescNum;
    cfg->PhyAddress = cfgParam1->PhyAddress;
    cfg->MediaType = cfgParam1->MediaType;
    cfg->RxBufSize = cfgParam1->RxBufSize;
    cfg->MACAddress.Length = 6;
    cfg->MACAddress.Address[0] = cfgParam1->LEMACAddress[0];
    cfg->MACAddress.Address[1] = cfgParam1->LEMACAddress[1];
    cfg->MACAddress.Address[2] = cfgParam1->LEMACAddress[2];
    cfg->MACAddress.Address[3] = cfgParam1->LEMACAddress[3];
    cfg->MACAddress.Address[4] = cfgParam1->LEMACAddress[4];
    cfg->MACAddress.Address[5] = cfgParam1->LEMACAddress[5];
    cfg->DefaultSpeed = cfgParam1->DefaultSpeed;
    cfg->VFRSSSizeMax = cfgParam1->VFRSSSizeMax;
    cfg->NUMANodeMap = cfgParam2->NUMANodeMap | (cfgParam2->ExtSpeedAbility << 8);
    cfg->SpeedAbility = cfgParam2->SpeedAbility;
    cfg->VLANFilteringCapability = cfgParam2->VLANFilteringCapability;
    cfg->UMVSpace = cfgParam2->UMVSpace;
    cfg->PFRSSSizeMax = cfgParam2->PFRSSSizeMaxShift ? 
        1L << (UCHAR)(cfgParam2->PFRSSSizeMaxShift & 0x0F) :
        cfgParam1->VFRSSSizeMax;
    cfg->TxSpareBufSize = cfgParam2->TxSpareBufSizeDividedBy4k * 4096; // TODO: macros

out:
    TraceExitResult(status);
    return status;
}

NTSTATUS ResetTQPQueueSync(
    _In_ A222_ADAPTER *adapter,
    _In_ USHORT tqpId,
    _In_ BOOLEAN enabled
) {
    TraceEntry(
        TraceLoggingPointer(adapter, "Adapter"),
        TraceLoggingUInt16(tqpId, "TQPId"),
        TraceLoggingBoolean(enabled, "Enabled")
    );

    NTSTATUS status = STATUS_SUCCESS;

    A222CmdDesc cmdDesc = {
        .opcode = A222_OPC_RESET_TQP_QUEUE,
        .flags = A222_CMD_FLAG_NO_INTR | A222_CMD_FLAG_IN | A222_CMD_FLAG_WR,
    };
    A222ResetTQPQueueCmd *resetCmd = (A222ResetTQPQueueCmd*)cmdDesc.data;
    resetCmd->tqpId = tqpId;
    resetCmd->resetReq = (enabled ? 1 : 0) << 0; // TODO: macros
    TraceDebug(
        TraceLoggingPointer(adapter, "Adapter"),
        TraceLoggingUInt16(resetCmd->tqpId, "ResetTQPQueueCmd.TQPId"),
        TraceLoggingHexUInt8(resetCmd->resetReq, "ResetTQPQueueCmd.ResetReq")
    );

    status = ExecuteCommandsSync(adapter, &adapter->CSQ, &cmdDesc, 1, 0);
    TraceDebug(
        TraceLoggingPointer(adapter, "Adapter"),
        TraceLoggingUInt16(resetCmd->tqpId, "ResetTQPQueueCmd.TQPId"),
        TraceLoggingHexUInt8(resetCmd->resetReq, "ResetTQPQueueCmd.ResetReq"),
        TraceLoggingHexUInt8(resetCmd->readyToReset, "ResetTQPQueueCmd.ReadyToReset")
    );
    return status;
}

NTSTATUS SetTQPMapSync(
    _In_ A222_ADAPTER *adapter,
    _In_ USHORT tqpId,
    _In_ BYTE tqpVF,
    _In_ USHORT tqpVid,
    _In_ BOOLEAN isPF
) {
    TraceEntry(
        TraceLoggingPointer(adapter, "Adapter"),
        TraceLoggingUInt16(tqpId, "TQPId"),
        TraceLoggingHexUInt8(tqpVF, "TQPVirtualFunction"),
        TraceLoggingUInt16(tqpVid, "TQPVirtualDeviceId"),
        TraceLoggingBoolean(isPF, "IsPF")
    );

    NTSTATUS status = STATUS_SUCCESS;

    A222CmdDesc cmdDesc = {
        .opcode = A222_OPC_SET_TQP_MAP,
        .flags = A222_CMD_FLAG_NO_INTR | A222_CMD_FLAG_IN | A222_CMD_FLAG_WR,
    };
    A222TQPMapCmd *mapCmd = (A222TQPMapCmd*)cmdDesc.data;
    mapCmd->tqpId = tqpId;
    mapCmd->tqpVF = tqpVF;
    mapCmd->tqpFlag = A222_TQP_MAP_ENABLE;
    mapCmd->tqpFlag |= isPF ? 0 : A222_TQP_MAP_TYPE_VF;
    mapCmd->tqpVid = tqpVid;

    status = ExecuteCommandsSync(adapter, &adapter->CSQ, &cmdDesc, 1, 0);
    return status;
}
