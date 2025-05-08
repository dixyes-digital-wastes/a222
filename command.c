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
        RtlZeroBytes(va, A222_CMQ_DESC_NUM * sizeof(A222CmdDesc));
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
