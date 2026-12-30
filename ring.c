
#include "precomp.h"

#include "a222_magics.h"
#include "trace.h"
#include "device.h"
#include "queue.h"

/*
 * 分配TQP的空间
 */
NTSTATUS
AllocateTQPs(
    _In_ A222_ADAPTER *adapter
) {
    NTSTATUS status = STATUS_SUCCESS;
    TraceEntry(
        TraceLoggingPointer(adapter, "Adapter")
    );

    if (adapter->TQPNum == 0 || adapter->Config.TQPDescNum == 0) {
        status = STATUS_INVALID_PARAMETER;
        A222LogError(
            "Invalid TQP geometry: TQPNum=%u TQPDescNum=%u\n",
            adapter->TQPNum,
            adapter->Config.TQPDescNum
        );
        TraceError(
            TraceLoggingPointer(adapter, "Adapter"),
            TraceLoggingUInt16(adapter->TQPNum, "TQPNum"),
            TraceLoggingUInt16(adapter->Config.TQPDescNum, "TQPDescNum"),
            TraceLoggingString("Invalid TQP geometry", "Error"),
            TraceLoggingNTStatus(status, "Status")
        );
        goto out;
    }

    SIZE_T tqpArrayBytes = sizeof(A222TQP) * (SIZE_T)adapter->TQPNum;
    SIZE_T ringBytes = (SIZE_T)adapter->Config.TQPDescNum * sizeof(A222PacketDesc);
    SIZE_T totalDescBytes = ringBytes * (SIZE_T)adapter->TQPNum * 2;

    WDF_OBJECT_ATTRIBUTES attributes;
    WDF_OBJECT_ATTRIBUTES_INIT(&attributes);
    attributes.ParentObject = adapter->WdfDevice;

    WDFMEMORY memory;
    status = WdfMemoryCreate(
        &attributes,
        NonPagedPoolNx,
        'A222',     // 内存标签
        tqpArrayBytes,
        &memory,
        (PVOID *)&adapter->TQPs
    );
    if (!NT_SUCCESS(status)) {
        A222LogError("WdfMemoryCreate for TQPs failed: 0x%08lx\n", status);
        TraceError(
            TraceLoggingPointer(adapter, "Adapter"),
            TraceLoggingString("Failed to create memory for TQPs", "Error"),
            TraceLoggingNTStatus(status, "Status")
        );
        goto out;
    }
    adapter->TqpArrayMemory = memory;
    RtlZeroMemory(adapter->TQPs, tqpArrayBytes);

    void *va;
    PHYSICAL_ADDRESS pa;
    WDFCOMMONBUFFER buffer;

    // allocate desc queue (TX + RX rings for all TQPs)
    status = WdfCommonBufferCreate(
        adapter->DmaEnabler,
        totalDescBytes,
        WDF_NO_OBJECT_ATTRIBUTES,
        &buffer
    );
    if (!NT_SUCCESS(status)) {
        A222LogError("WdfCommonBufferCreate for TQP rings failed: 0x%08lx\n", status);
        TraceError(
            TraceLoggingPointer(adapter, "Adapter"),
            TraceLoggingString("Failed to create TQP Desc buffer", "Error"),
            TraceLoggingNTStatus(status, "Status")
        );
        goto out;
    }

    va = WdfCommonBufferGetAlignedVirtualAddress(buffer);
    RtlZeroMemory(va, totalDescBytes);
    pa = WdfCommonBufferGetAlignedLogicalAddress(buffer);

    for (USHORT i = 0; i < adapter->TQPNum; i++) {
        A222TQP *tqp = &adapter->TQPs[i];
        SIZE_T txOffset = (SIZE_T)i * ringBytes;
        SIZE_T rxOffset = ((SIZE_T)i + (SIZE_T)adapter->TQPNum) * ringBytes;

        KeInitializeSpinLock(&tqp->Lock);
        tqp->TxDesc = (A222PacketDesc *)((PUCHAR)va + txOffset);
        tqp->RxDesc = (A222PacketDesc *)((PUCHAR)va + rxOffset);
        tqp->TxDescAddr.QuadPart = pa.QuadPart + (LONGLONG)txOffset;
        tqp->RxDescAddr.QuadPart = pa.QuadPart + (LONGLONG)rxOffset;
    }

    // Allocate a single 4KB sink page for parking RX rings on TX-only TQPs
    // (HNS3 v2 shares RING_EN_REG between TX and RX of each TQP).
    WDFCOMMONBUFFER dummyRxBuf = NULL;
    status = WdfCommonBufferCreate(
        adapter->DmaEnabler,
        A222_RX_BUF_SIZE_4K,
        WDF_NO_OBJECT_ATTRIBUTES,
        &dummyRxBuf
    );
    if (!NT_SUCCESS(status)) {
        A222LogError("WdfCommonBufferCreate for DummyRxSink failed: 0x%08lx\n", status);
        goto out;
    }
    RtlZeroMemory(WdfCommonBufferGetAlignedVirtualAddress(dummyRxBuf), A222_RX_BUF_SIZE_4K);
    adapter->DummyRxSinkPa = WdfCommonBufferGetAlignedLogicalAddress(dummyRxBuf);

    A222LogInfo(
        "Allocated %u TQPs (%u descs/ring, %llu bytes)\n",
        adapter->TQPNum,
        adapter->Config.TQPDescNum,
        (unsigned long long)totalDescBytes
    );

out:
    TraceExitResult(status);
    return status;
}
