#include "precomp.h"

#include "trace.h"
#include "adapter.h"
#include "a222_magics.h"
#include "command.h"
#include "a222_proto.h"

C_ASSERT(sizeof(A222CmdDesc) == 32);
C_ASSERT(sizeof(A222CmdDesc) == sizeof(A222ProtoCmdDesc));
C_ASSERT(sizeof(A222MDIOCfgCmd) == 24);
C_ASSERT(sizeof(ULONG) == sizeof(uint32_t));
C_ASSERT(sizeof(USHORT) == sizeof(uint16_t));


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
        // Bit 16 of CSQ_DEPTH_REG is SW_RST_RDY (must remain 0 during normal operation).
        ULONG depthVal = (ULONG)A222_CMQ_DESC_NUM >> A222_CMQ_DESC_NUM_SHIFT;
        A222WriteReg(adapter, A222_CSQ_DEPTH_REG, depthVal);
        A222WriteReg(adapter, A222_CSQ_TAIL_REG, 0);
        A222WriteReg(adapter, A222_CSQ_HEAD_REG, 0);

        KeInitializeSpinLock(&adapter->CSQ.lock);
        adapter->CSQ.queue = (A222CmdDesc *)va;
        adapter->CSQ.queuePa = pa;
        adapter->CSQ.nextToUse = 0;
        adapter->CSQ.usTimeout = 1000; // 1ms
        InterlockedExchange(&adapter->CSQ.disabled, 0);
    }

    // CRQ 没用到，先不写了

out:
    TraceExitResult(status);
    return status;
}

NTSTATUS ReinitCommandQueue(
    _In_ A222_ADAPTER *adapter
) {
    if (adapter == NULL || adapter->ConfRegBase == NULL || adapter->CSQ.queue == NULL) {
        return STATUS_INVALID_DEVICE_STATE;
    }

    KIRQL oldIrql;
    KeAcquireSpinLock(&adapter->CSQ.lock, &oldIrql);

    RtlZeroMemory(adapter->CSQ.queue, A222_CMQ_DESC_NUM * sizeof(A222CmdDesc));
    adapter->CSQ.nextToUse = 0;
    KeMemoryBarrier();

    // Preserve A222_COMM_NIC_SW_RST_RDY (bit 16) across reset/resume handshake.
    ULONG swRstRdy = A222ReadReg(adapter, A222_CSQ_DEPTH_REG) & A222_COMM_NIC_SW_RST_RDY;
    ULONG depthVal = ((ULONG)A222_CMQ_DESC_NUM >> A222_CMQ_DESC_NUM_SHIFT) | swRstRdy;

    A222WriteReg(adapter, A222_CSQ_BASEADDR_REG_L, adapter->CSQ.queuePa.LowPart);
    A222WriteReg(adapter, A222_CSQ_BASEADDR_REG_H, (ULONG)adapter->CSQ.queuePa.HighPart);
    A222WriteReg(adapter, A222_CSQ_DEPTH_REG, depthVal);
    A222WriteReg(adapter, A222_CSQ_TAIL_REG, 0);
    A222WriteReg(adapter, A222_CSQ_HEAD_REG, 0);
    KeMemoryBarrier();

    InterlockedExchange(&adapter->CSQ.disabled, 0);
    KeReleaseSpinLock(&adapter->CSQ.lock, oldIrql);

    return STATUS_SUCCESS;
}

VOID SetCommandQueueDisabled(
    _In_ A222_ADAPTER *adapter,
    _In_ BOOLEAN disabled
) {
    if (adapter != NULL) {
        InterlockedExchange(&adapter->CSQ.disabled, disabled ? 1 : 0);
    }
}

VOID StopCommandQueue(
    _In_ A222_ADAPTER *adapter
) {
    TraceEntry(
        TraceLoggingPointer(adapter, "Adapter")
    );

    BOOLEAN lockHeld = (adapter->CSQ.queue != NULL) ? TRUE : FALSE;
    KIRQL oldIrql = PASSIVE_LEVEL;
    if (lockHeld) {
        KeAcquireSpinLock(&adapter->CSQ.lock, &oldIrql);
    }

    InterlockedExchange(&adapter->CSQ.disabled, 1);

    if (adapter->ConfRegBase != NULL) {
        A222WriteReg(adapter, A222_CSQ_DEPTH_REG, 0);
        A222WriteReg(adapter, A222_CSQ_TAIL_REG, 0);
        A222WriteReg(adapter, A222_CSQ_HEAD_REG, 0);
        A222WriteReg(adapter, A222_CSQ_BASEADDR_REG_L, 0);
        A222WriteReg(adapter, A222_CSQ_BASEADDR_REG_H, 0);
        KeMemoryBarrier();
    }

    adapter->CSQ.queue = NULL;
    adapter->CSQ.queuePa.QuadPart = 0;
    adapter->CSQ.nextToUse = 0;

    if (lockHeld) {
        KeReleaseSpinLock(&adapter->CSQ.lock, oldIrql);
    }

    TraceExitResult(STATUS_SUCCESS);
}

// All CSQ commands are issued with A222_CMD_FLAG_NO_INTR and polled synchronously.
_Use_decl_annotations_
NTSTATUS ExecuteCommandsSyncEx(
    A222_ADAPTER *adapter,
    A222CmdQueue *cmdQueue,
    A222CmdDesc *cmdDesc,
    USHORT cmdCount,
    USHORT usTimeout,
    BOOLEAN allowNotSupported,
    USHORT *outFwRet
) {
    TraceEntry(
        TraceLoggingPointer(cmdQueue, "CmdQueue"),
        TraceLoggingPointer(cmdDesc, "CmdDesc"),
        TraceLoggingInt32(cmdCount, "CmdCount")
    );

    NTSTATUS status = STATUS_SUCCESS;
    KIRQL oldIrql;
    if (outFwRet != NULL) {
        *outFwRet = 0;
    }

    KeAcquireSpinLock(&cmdQueue->lock, &oldIrql);

    if (cmdQueue->queue == NULL ||
        adapter->ConfRegBase == NULL ||
        InterlockedCompareExchange(&cmdQueue->disabled, 0, 0) != 0) {
        status = STATUS_DEVICE_NOT_READY;
        goto out;
    }

    if (cmdCount == 0 || cmdCount > A222_CMQ_DESC_NUM) {
        status = STATUS_INVALID_PARAMETER;
        goto out;
    }

    if (usTimeout == 0) {
        usTimeout = cmdQueue->usTimeout;
    }

    USHORT oldNextToUse = cmdQueue->nextToUse;
    USHORT newNextToUse = oldNextToUse;
    USHORT reqOpcode = cmdDesc[0].opcode;
    BOOLEAN isChained = (cmdCount > 1 && (cmdDesc[0].flags & A222_CMD_FLAG_NEXT) != 0) ? TRUE : FALSE;

    if (!A222CsqCopyIn(
            (A222ProtoCmdDesc *)cmdQueue->queue,
            A222_CMQ_DESC_NUM,
            oldNextToUse,
            (const A222ProtoCmdDesc *)cmdDesc,
            cmdCount,
            &newNextToUse)) {
        status = STATUS_INVALID_PARAMETER;
        goto out;
    }

    KeMemoryBarrier();
    A222WriteReg(
        adapter,
        A222_CSQ_TAIL_REG,
        newNextToUse
    );
    cmdQueue->nextToUse = newNextToUse;

    // Poll until IMP firmware finishes the command (safe at <= DISPATCH_LEVEL).
    BOOLEAN commandDone = FALSE;
    ULONG elapsedUs = 0;
    ULONG maxWaitUs = (ULONG)usTimeout;

    while (elapsedUs < maxWaitUs) {
        if (A222ReadReg(adapter, A222_CSQ_HEAD_REG) == newNextToUse) {
            commandDone = TRUE;
            break;
        }
        ULONG stepUs = (elapsedUs < 100u) ? 1u : 5u;
        KeStallExecutionProcessor(stepUs);
        elapsedUs += stepUs;
    }
    if (!commandDone && A222ReadReg(adapter, A222_CSQ_HEAD_REG) == newNextToUse) {
        commandDone = TRUE;
    }

    if (!commandDone) {
        ULONG head = A222ReadReg(adapter, A222_CSQ_HEAD_REG);
        status = STATUS_TIMEOUT;
        A222LogError(
            "CSQ timeout: opcode=0x%04x count=%u head=%lu tail=%u timeout=%u us\n",
            cmdDesc[0].opcode,
            cmdCount,
            head,
            newNextToUse,
            usTimeout
        );
        TraceError(
            TraceLoggingPointer(adapter, "Adapter"),
            TraceLoggingString("Command timeout", "Error"),
            TraceLoggingHexUInt16(cmdDesc[0].opcode, "Opcode"),
            TraceLoggingUInt32(head, "Head"),
            TraceLoggingUInt16(newNextToUse, "Tail"),
            TraceLoggingNTStatus(status, "Status")
        );
        goto out;
    }

    TraceDebug(
        TraceLoggingPointer(adapter, "Adapter"),
        TraceLoggingUInt32(elapsedUs, "CommandElapsedUs")
    );

    KeMemoryBarrier();

    // 读取命令返回值
    if (!A222CsqCopyOut(
            (const A222ProtoCmdDesc *)cmdQueue->queue,
            A222_CMQ_DESC_NUM,
            oldNextToUse,
            (A222ProtoCmdDesc *)cmdDesc,
            cmdCount)) {
        status = STATUS_INVALID_PARAMETER;
        goto out;
    }

    USHORT errIdx = 0;
    USHORT fwRet = 0;
    if (A222CsqIsSpecialOpcode(reqOpcode)) {
        fwRet = cmdDesc[0].ret;
        errIdx = 0u;
    } else {
        fwRet = A222CsqCheckRetval(
            (const A222ProtoCmdDesc *)cmdDesc,
            cmdCount,
            isChained ? A222_TRUE : A222_FALSE,
            &errIdx
        );
    }
    if (outFwRet != NULL) {
        *outFwRet = fwRet;
    }
    if (fwRet != 0) {
        if (allowNotSupported && fwRet == A222_CMD_RET_NOT_SUPPORTED) {
            goto out;
        }
        USHORT errOpcode = (errIdx < cmdCount) ? cmdDesc[errIdx].opcode : cmdDesc[0].opcode;
        status = STATUS_DEVICE_PROTOCOL_ERROR;
        A222LogError(
            "CSQ firmware error: opcode=0x%04x idx=%u/%u ret=0x%04x\n",
            errOpcode,
            errIdx,
            cmdCount,
            fwRet
        );
        TraceError(
            TraceLoggingPointer(adapter, "Adapter"),
            TraceLoggingString("Command returned firmware error", "Error"),
            TraceLoggingHexUInt16(errOpcode, "Opcode"),
            TraceLoggingUInt16(errIdx, "ErrorIndex"),
            TraceLoggingHexUInt16(fwRet, "FirmwareRet"),
            TraceLoggingNTStatus(status, "Status")
        );
        goto out;
    }

out:
    KeReleaseSpinLock(&cmdQueue->lock, oldIrql);
    TraceExitResult(status);
    return status;
}

_Use_decl_annotations_
NTSTATUS ExecuteCommandsPassiveSyncEx(
    A222_ADAPTER *adapter,
    A222CmdQueue *cmdQueue,
    A222CmdDesc *cmdDesc,
    USHORT cmdCount,
    ULONG msTimeout,
    BOOLEAN allowNotSupported,
    USHORT *outFwRet
) {
    NT_ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);

    NTSTATUS status = STATUS_SUCCESS;
    KIRQL oldIrql;
    if (outFwRet != NULL) {
        *outFwRet = 0u;
    }
    if (cmdCount == 0u || cmdCount > A222_CMQ_DESC_NUM) {
        return STATUS_INVALID_PARAMETER;
    }
    if (msTimeout == 0u) {
        msTimeout = 30u;
    }

    USHORT reqOpcode = cmdDesc[0].opcode;
    BOOLEAN isChained = (cmdCount > 1u && (cmdDesc[0].flags & A222_CMD_FLAG_NEXT) != 0u) ? TRUE : FALSE;
    USHORT oldNextToUse = 0u;
    USHORT newNextToUse = 0u;
    BOOLEAN commandDone = FALSE;

    KeAcquireSpinLock(&cmdQueue->lock, &oldIrql);
    if (cmdQueue->queue == NULL ||
        adapter->ConfRegBase == NULL ||
        InterlockedCompareExchange(&cmdQueue->disabled, 0, 0) != 0) {
        KeReleaseSpinLock(&cmdQueue->lock, oldIrql);
        return STATUS_DEVICE_NOT_READY;
    }

    oldNextToUse = cmdQueue->nextToUse;
    if (!A222CsqCopyIn(
            (A222ProtoCmdDesc *)cmdQueue->queue,
            A222_CMQ_DESC_NUM,
            oldNextToUse,
            (const A222ProtoCmdDesc *)cmdDesc,
            cmdCount,
            &newNextToUse)) {
        KeReleaseSpinLock(&cmdQueue->lock, oldIrql);
        return STATUS_INVALID_PARAMETER;
    }

    KeMemoryBarrier();
    A222WriteReg(adapter, A222_CSQ_TAIL_REG, newNextToUse);
    cmdQueue->nextToUse = newNextToUse;

    // Fast path: spin briefly (<= 100 us) while holding CSQ.lock so IMP-cached
    // commands return immediately without sleeping.
    for (ULONG us = 0u; us < 100u; us += 5u) {
        if (A222ReadReg(adapter, A222_CSQ_HEAD_REG) == newNextToUse) {
            commandDone = TRUE;
            break;
        }
        KeStallExecutionProcessor(5u);
    }

    if (!commandDone) {
        // Release CSQ spinlock and sleep-poll at PASSIVE_LEVEL so slow I2C/SFP
        // transactions never stall DISPATCH_LEVEL cores or DPCs.
        KeReleaseSpinLock(&cmdQueue->lock, oldIrql);

        LARGE_INTEGER delay1ms;
        delay1ms.QuadPart = -10000LL; // 1ms relative
        for (ULONG ms = 0u; ms < msTimeout; ms++) {
            KeDelayExecutionThread(KernelMode, FALSE, &delay1ms);

            KeAcquireSpinLock(&cmdQueue->lock, &oldIrql);
            if (cmdQueue->queue == NULL ||
                adapter->ConfRegBase == NULL ||
                InterlockedCompareExchange(&cmdQueue->disabled, 0, 0) != 0) {
                KeReleaseSpinLock(&cmdQueue->lock, oldIrql);
                return STATUS_DEVICE_NOT_READY;
            }
            ULONG hwHead = A222ReadReg(adapter, A222_CSQ_HEAD_REG);
            USHORT curNtu = cmdQueue->nextToUse;
            if (A222CsqSlotCompleted(
                    oldNextToUse,
                    cmdCount,
                    (USHORT)(hwHead & 0xFFFFu),
                    curNtu,
                    A222_CMQ_DESC_NUM)) {
                commandDone = TRUE;
                break; // Keep CSQ.lock held for copy-out below.
            }
            KeReleaseSpinLock(&cmdQueue->lock, oldIrql);
        }

        if (!commandDone) {
#if DBG
            ULONG head = (adapter->ConfRegBase != NULL)
                ? A222ReadReg(adapter, A222_CSQ_HEAD_REG) : 0u;
            A222LogError(
                "CSQ passive timeout: opcode=0x%04x count=%u head=%lu tail=%u timeout=%lu ms\n",
                reqOpcode, cmdCount, head, newNextToUse, msTimeout
            );
#endif
            return STATUS_TIMEOUT;
        }
    }

    // CSQ.lock is held here.
    KeMemoryBarrier();
    if (!A222CsqCopyOut(
            (const A222ProtoCmdDesc *)cmdQueue->queue,
            A222_CMQ_DESC_NUM,
            oldNextToUse,
            (A222ProtoCmdDesc *)cmdDesc,
            cmdCount)) {
        KeReleaseSpinLock(&cmdQueue->lock, oldIrql);
        return STATUS_INVALID_PARAMETER;
    }
    KeReleaseSpinLock(&cmdQueue->lock, oldIrql);

    USHORT errIdx = 0u;
    USHORT fwRet = 0u;
    if (A222CsqIsSpecialOpcode(reqOpcode)) {
        fwRet = cmdDesc[0].ret;
        errIdx = 0u;
    } else {
        fwRet = A222CsqCheckRetval(
            (const A222ProtoCmdDesc *)cmdDesc,
            cmdCount,
            isChained ? A222_TRUE : A222_FALSE,
            &errIdx
        );
    }
    if (outFwRet != NULL) {
        *outFwRet = fwRet;
    }
    if (fwRet != 0u) {
        if (allowNotSupported && fwRet == A222_CMD_RET_NOT_SUPPORTED) {
            return STATUS_SUCCESS;
        }
#if DBG
        USHORT errOpcode = (errIdx < cmdCount) ? cmdDesc[errIdx].opcode : reqOpcode;
        A222LogError(
            "CSQ passive firmware error: opcode=0x%04x idx=%u/%u ret=0x%04x\n",
            errOpcode, errIdx, cmdCount, fwRet
        );
#endif
        status = STATUS_DEVICE_PROTOCOL_ERROR;
    }
    return status;
}

_Use_decl_annotations_
NTSTATUS ExecuteCommandsSync(
    A222_ADAPTER *adapter,
    A222CmdQueue *cmdQueue,
    A222CmdDesc *cmdDesc,
    USHORT cmdCount,
    USHORT usTimeout
) {
    return ExecuteCommandsSyncEx(
        adapter,
        cmdQueue,
        cmdDesc,
        cmdCount,
        usTimeout,
        FALSE,
        NULL
    );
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

    // Use a 10ms timeout to accommodate firmware startup latency.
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

    status = ExecuteCommandsSyncEx(adapter, &adapter->CSQ, &cmdDesc, 1, 0, TRUE, NULL);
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
    // Request 16-byte chunks at byte offsets 0 and 16 (4 dwords each).
    cmdDescs[0].data[0] = ((0 * 16) << 0) | ((16 / 4) << 24);
    cmdDescs[1].data[0] = ((1 * 16) << 0) | ((16 / 4) << 24);

    status = ExecuteCommandsSync(adapter, &adapter->CSQ, cmdDescs, 2, 0);
    if (!NT_SUCCESS(status)) {
        goto out;
    }

    A222ParsedCfg parsed;
    A222ParseCfgParam(
        (const uint32_t *)cmdDescs[0].data,
        (const uint32_t *)cmdDescs[1].data,
        &parsed
    );

    RtlZeroMemory(cfg, sizeof(*cfg));
    cfg->MACAddress.Length = 6;
    RtlCopyMemory(cfg->MACAddress.Address, parsed.MacAddr, sizeof(parsed.MacAddr));
    cfg->NUMANodeMap = parsed.NumaNodeMap;
    cfg->VFRSSSizeMax = parsed.VfRssSizeMax;
    cfg->PFRSSSizeMax = parsed.PfRssSizeMax;
    cfg->TxSpareBufSize = parsed.TxSpareBufSize;
    cfg->TQPDescNum = parsed.TqpDescNum;
    cfg->RxBufSize = parsed.RxBufSize;
    cfg->UMVSpace = parsed.UmvSpace;
    cfg->SpeedAbility = parsed.SpeedAbility;
    cfg->TCCount = parsed.TcCount;
    cfg->PhyAddress = parsed.PhyAddress;
    cfg->DefaultSpeed = parsed.DefaultSpeed;
    cfg->MediaType = parsed.MediaType;
    cfg->VLANFilteringCapability = parsed.VlanFilteringCap;

    TraceDebug(
        TraceLoggingPointer(adapter, "Adapter"),
        TraceLoggingHexUInt8(cfg->TCCount, "Cfg.TCCount"),
        TraceLoggingHexUInt16(cfg->TQPDescNum, "Cfg.TQPDescNum"),
        TraceLoggingHexUInt8(cfg->PhyAddress, "Cfg.PhyAddress"),
        TraceLoggingHexUInt8(cfg->MediaType, "Cfg.MediaType"),
        TraceLoggingHexUInt16(cfg->RxBufSize, "Cfg.RxBufSize"),
        TraceLoggingHexUInt8Array(cfg->MACAddress.Address, 6, "Cfg.MACAddress"),
        TraceLoggingHexUInt8(cfg->DefaultSpeed, "Cfg.DefaultSpeed"),
        TraceLoggingHexUInt32(cfg->VFRSSSizeMax, "Cfg.VFRSSSizeMax"),
        TraceLoggingHexUInt32(cfg->NUMANodeMap, "Cfg.NUMANodeMap"),
        TraceLoggingHexUInt16(cfg->SpeedAbility, "Cfg.SpeedAbility"),
        TraceLoggingHexUInt8(cfg->VLANFilteringCapability, "Cfg.VLANFilteringCapability"),
        TraceLoggingHexUInt16(cfg->UMVSpace, "Cfg.UMVSpace"),
        TraceLoggingHexUInt32(cfg->PFRSSSizeMax, "Cfg.PFRSSSizeMax"),
        TraceLoggingHexUInt32(cfg->TxSpareBufSize, "Cfg.TxSpareBufSize")
    );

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
        .flags = A222_CMD_FLAG_NO_INTR | A222_CMD_FLAG_IN,
    };
    A222ResetTQPQueueCmd *resetCmd = (A222ResetTQPQueueCmd *)cmdDesc.data;
    resetCmd->tqpId = tqpId;
    resetCmd->resetReq = enabled ? 1 : 0;
    TraceDebug(
        TraceLoggingPointer(adapter, "Adapter"),
        TraceLoggingUInt16(resetCmd->tqpId, "ResetTQPQueueCmd.TQPId"),
        TraceLoggingHexUInt8(resetCmd->resetReq, "ResetTQPQueueCmd.ResetReq")
    );

    status = ExecuteCommandsSync(adapter, &adapter->CSQ, &cmdDesc, 1, 0);

    TraceExitResult(status);
    return status;
}

static NTSTATUS QueryTQPResetStatusSync(
    _In_ A222_ADAPTER *adapter,
    _In_ USHORT tqpId,
    _Out_ BOOLEAN *readyToReset
) {
    A222CmdDesc cmdDesc = {
        .opcode = A222_OPC_RESET_TQP_QUEUE,
        .flags = A222_CMD_FLAG_NO_INTR | A222_CMD_FLAG_IN | A222_CMD_FLAG_WR,
    };
    A222ResetTQPQueueCmd *resetCmd = (A222ResetTQPQueueCmd *)cmdDesc.data;
    resetCmd->tqpId = tqpId;

    *readyToReset = FALSE;

    NTSTATUS status = ExecuteCommandsSync(adapter, &adapter->CSQ, &cmdDesc, 1, 0);
    if (NT_SUCCESS(status)) {
        *readyToReset = (resetCmd->readyToReset & 0x01) != 0 ? TRUE : FALSE;
    }

    return status;
}

NTSTATUS ResetTQPCompleteSync(
    _In_ A222_ADAPTER *adapter,
    _In_ USHORT tqpId
) {
    TraceEntry(
        TraceLoggingPointer(adapter, "Adapter"),
        TraceLoggingUInt16(tqpId, "TQPId")
    );

    NTSTATUS status = ResetTQPQueueSync(adapter, tqpId, TRUE);
    if (!NT_SUCCESS(status)) {
        goto out;
    }

    BOOLEAN ready = FALSE;
    LARGE_INTEGER delayInterval;
    delayInterval.QuadPart = -10000LL; // 1ms, relative

    for (ULONG attempt = 0; attempt < 100; attempt++) {
        status = QueryTQPResetStatusSync(adapter, tqpId, &ready);
        if (!NT_SUCCESS(status)) {
            goto out;
        }
        if (ready) {
            break;
        }
        KeDelayExecutionThread(KernelMode, FALSE, &delayInterval);
    }

    if (!ready) {
        status = STATUS_TIMEOUT;
        A222LogError("TQP %u reset did not become ready within 100ms\n", tqpId);
        TraceError(
            TraceLoggingPointer(adapter, "Adapter"),
            TraceLoggingUInt16(tqpId, "TQPId"),
            TraceLoggingString("TQP reset ready timeout", "Error"),
            TraceLoggingNTStatus(status, "Status")
        );
        goto out;
    }

    status = ResetTQPQueueSync(adapter, tqpId, FALSE);

out:
    TraceExitResult(status);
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
        .flags = A222_CMD_FLAG_NO_INTR | A222_CMD_FLAG_IN,
    };
    A222TQPMapCmd *mapCmd = (A222TQPMapCmd *)cmdDesc.data;
    mapCmd->tqpId = tqpId;
    mapCmd->tqpVF = tqpVF;
    mapCmd->tqpFlag = A222_TQP_MAP_ENABLE;
    if (!isPF) {
        mapCmd->tqpFlag |= A222_TQP_MAP_TYPE_VF;
    }
    mapCmd->tqpVid = tqpVid;

    status = ExecuteCommandsSync(adapter, &adapter->CSQ, &cmdDesc, 1, 0);

    TraceExitResult(status);
    return status;
}

NTSTATUS SetTQPComEnableSync(
    _In_ A222_ADAPTER *adapter,
    _In_ USHORT tqpId,
    _In_ BOOLEAN enabled
) {
    A222CmdDesc cmdDesc = {
        .opcode = A222_OPC_CFG_COM_TQP_QUEUE,
        .flags = A222_CMD_FLAG_NO_INTR | A222_CMD_FLAG_IN,
    };
    BYTE *payload = (BYTE *)cmdDesc.data;
    *(USHORT *)&payload[0] = tqpId;
    *(USHORT *)&payload[2] = 0; // streamId
    payload[4] = enabled ? 1 : 0;

    return ExecuteCommandsSync(adapter, &adapter->CSQ, &cmdDesc, 1, 0);
}

NTSTATUS BindRingToVectorSync(
    _In_ A222_ADAPTER *adapter,
    _In_ USHORT vectorId,
    _In_ USHORT tqpId,
    _In_ BOOLEAN bind
) {
    A222CmdDesc cmdDesc = {
        .opcode = bind ? A222_OPC_ADD_RING_TO_VECTOR : A222_OPC_DEL_RING_FROM_VECTOR,
        .flags = A222_CMD_FLAG_NO_INTR | A222_CMD_FLAG_IN,
    };
    BYTE *payload = (BYTE *)cmdDesc.data;
    payload[0] = (BYTE)(vectorId & 0xFF);
    payload[1] = 2; // TX + RX
    USHORT txEntry = (USHORT)((A222_RING_TYPE_TX & 0x3u) |
                              ((tqpId & 0x7FFu) << 2) |
                              ((A222_RING_GL_TX & 0x3u) << 13));
    USHORT rxEntry = (USHORT)((A222_RING_TYPE_RX & 0x3u) |
                              ((tqpId & 0x7FFu) << 2) |
                              ((A222_RING_GL_RX & 0x3u) << 13));
    *(USHORT *)&payload[2] = txEntry;
    *(USHORT *)&payload[4] = rxEntry;
    payload[22] = 0; // PF vfid
    payload[23] = (BYTE)((vectorId >> 8) & 0xFF);

    return ExecuteCommandsSync(adapter, &adapter->CSQ, &cmdDesc, 1, 0);
}

NTSTATUS TriggerPfFuncResetSync(
    _In_ A222_ADAPTER *adapter
) {
    if (adapter == NULL || adapter->ConfRegBase == NULL) {
        return STATUS_INVALID_DEVICE_STATE;
    }

    A222CmdDesc cmdDesc;
    RtlZeroMemory(&cmdDesc, sizeof(cmdDesc));
    cmdDesc.opcode = A222_OPC_CFG_RST_TRIGGER;
    cmdDesc.flags = A222_CMD_FLAG_NO_INTR | A222_CMD_FLAG_IN;

    BYTE *payload = (BYTE *)cmdDesc.data;
    payload[0] = (BYTE)A222_CFG_RESET_FUNC_BIT; // PF function reset
    payload[1] = 0u; // vfid 0 = PF itself

    if (KeGetCurrentIrql() != PASSIVE_LEVEL) {
        return ExecuteCommandsSync(adapter, &adapter->CSQ, &cmdDesc, 1u, 50000u);
    }

    // Wait up to 1s for reset trigger completion at PASSIVE_LEVEL without holding CSQ spinlock.
    A222CmdQueue *cmdQueue = &adapter->CSQ;
    KIRQL oldIrql;
    USHORT oldNextToUse = 0u;
    USHORT newNextToUse = 0u;

    KeAcquireSpinLock(&cmdQueue->lock, &oldIrql);
    if (cmdQueue->queue == NULL ||
        adapter->ConfRegBase == NULL ||
        InterlockedCompareExchange(&cmdQueue->disabled, 0, 0) != 0) {
        KeReleaseSpinLock(&cmdQueue->lock, oldIrql);
        return STATUS_DEVICE_NOT_READY;
    }

    oldNextToUse = cmdQueue->nextToUse;
    if (!A222CsqCopyIn(
            (A222ProtoCmdDesc *)cmdQueue->queue,
            A222_CMQ_DESC_NUM,
            oldNextToUse,
            (const A222ProtoCmdDesc *)&cmdDesc,
            1u,
            &newNextToUse)) {
        KeReleaseSpinLock(&cmdQueue->lock, oldIrql);
        return STATUS_INVALID_PARAMETER;
    }

    KeMemoryBarrier();
    A222WriteReg(adapter, A222_CSQ_TAIL_REG, newNextToUse);
    cmdQueue->nextToUse = newNextToUse;
    KeReleaseSpinLock(&cmdQueue->lock, oldIrql);

    BOOLEAN commandDone = FALSE;
    for (ULONG us = 0u; us < 200u; us += 10u) {
        if (A222ReadReg(adapter, A222_CSQ_HEAD_REG) == newNextToUse) {
            commandDone = TRUE;
            break;
        }
        KeStallExecutionProcessor(10u);
    }

    if (!commandDone) {
        LARGE_INTEGER delay1ms;
        delay1ms.QuadPart = -10000LL; // 1ms
        for (ULONG ms = 0u; ms < 1000u; ms++) {
            if (A222ReadReg(adapter, A222_CSQ_HEAD_REG) == newNextToUse) {
                commandDone = TRUE;
                break;
            }
            KeDelayExecutionThread(KernelMode, FALSE, &delay1ms);
        }
    }

    if (!commandDone) {
#if DBG
        ULONG head = A222ReadReg(adapter, A222_CSQ_HEAD_REG);
        A222LogError(
            "TriggerPfFuncResetSync CSQ timeout: head=%lu tail=%u (1000ms)\n",
            head,
            newNextToUse
        );
#endif
        return STATUS_TIMEOUT;
    }

    KeMemoryBarrier();
    KeAcquireSpinLock(&cmdQueue->lock, &oldIrql);
    if (cmdQueue->queue != NULL) {
        (VOID)A222CsqCopyOut(
            (const A222ProtoCmdDesc *)cmdQueue->queue,
            A222_CMQ_DESC_NUM,
            oldNextToUse,
            (A222ProtoCmdDesc *)&cmdDesc,
            1u
        );
    }
    KeReleaseSpinLock(&cmdQueue->lock, oldIrql);

    USHORT errIdx = 0u;
    USHORT fwRet = A222CsqFirstError((const A222ProtoCmdDesc *)&cmdDesc, 1u, &errIdx);
    if (fwRet != 0u) {
        A222LogError("TriggerPfFuncResetSync FW error: ret=%u\n", fwRet);
        return STATUS_IO_DEVICE_ERROR;
    }

    return STATUS_SUCCESS;
}

NTSTATUS SendPfResetDoneSync(
    _In_ A222_ADAPTER *adapter
) {
    A222CmdDesc cmdDesc;
    RtlZeroMemory(&cmdDesc, sizeof(cmdDesc));
    cmdDesc.opcode = A222_OPC_PF_RST_DONE;
    cmdDesc.flags = A222_CMD_FLAG_NO_INTR | A222_CMD_FLAG_IN;

    BYTE *payload = (BYTE *)cmdDesc.data;
    payload[0] = (BYTE)A222_PF_RESET_DONE_BIT;

    return ExecuteCommandsSyncEx(adapter, &adapter->CSQ, &cmdDesc, 1u, 0u, TRUE, NULL);
}

NTSTATUS MDIOReadSync(
    _In_ A222_ADAPTER *adapter,
    _In_ BYTE phyId,
    _In_ BYTE regAddr,
    _Out_ USHORT *data
) {
    if (data == NULL || phyId >= A222_MDIO_MAX_PHY_ADDR || regAddr >= 32u) {
        return STATUS_INVALID_PARAMETER;
    }

    *data = 0u;

    A222CmdDesc cmdDesc;
    RtlZeroMemory(&cmdDesc, sizeof(cmdDesc));
    cmdDesc.opcode = A222_OPC_MDIO_CONFIG;
    cmdDesc.flags = A222_CMD_FLAG_NO_INTR | A222_CMD_FLAG_IN | A222_CMD_FLAG_WR;

    A222MDIOCfgCmd *req = (A222MDIOCfgCmd *)cmdDesc.data;
    req->ctrlBit = A222MdioCtrlByte(A222_TRUE);
    req->phyId = (BYTE)(phyId & 0x1Fu);
    req->phyAddr = (BYTE)(regAddr & 0x1Fu);

    NTSTATUS status = ExecuteCommandsSync(adapter, &adapter->CSQ, &cmdDesc, 1u, 5000u);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    if ((req->status & 0x0001u) != 0u) {
        A222LogError("MDIOReadSync(phy=%u reg=0x%02x) HW status error=0x%04x\n",
            phyId, regAddr, req->status);
        return STATUS_IO_DEVICE_ERROR;
    }

    *data = req->dataRead;
    return STATUS_SUCCESS;
}

NTSTATUS MDIOWriteSync(
    _In_ A222_ADAPTER *adapter,
    _In_ BYTE phyId,
    _In_ BYTE regAddr,
    _In_ USHORT data
) {
    if (phyId >= A222_MDIO_MAX_PHY_ADDR || regAddr >= 32u) {
        return STATUS_INVALID_PARAMETER;
    }

    A222CmdDesc cmdDesc;
    RtlZeroMemory(&cmdDesc, sizeof(cmdDesc));
    cmdDesc.opcode = A222_OPC_MDIO_CONFIG;
    cmdDesc.flags = A222_CMD_FLAG_NO_INTR | A222_CMD_FLAG_IN;

    A222MDIOCfgCmd *req = (A222MDIOCfgCmd *)cmdDesc.data;
    req->ctrlBit = A222MdioCtrlByte(A222_FALSE);
    req->phyId = (BYTE)(phyId & 0x1Fu);
    req->phyAddr = (BYTE)(regAddr & 0x1Fu);
    req->dataWrite = data;

    return ExecuteCommandsSync(adapter, &adapter->CSQ, &cmdDesc, 1u, 5000u);
}
