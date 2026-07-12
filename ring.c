
#include "precomp.h"

#include "trace.h"

#include "precomp.h"

#include <netadaptercx.h>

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

    WDF_OBJECT_ATTRIBUTES attributes;
    WDF_OBJECT_ATTRIBUTES_INIT(&attributes);
    attributes.ParentObject = adapter->WdfDevice;

    WDFMEMORY memory;
    status = WdfMemoryCreate(
        &attributes,
        NonPagedPoolNx,
        'A222',     // 内存标签
        sizeof(A222TQP) * adapter->TQPNum,
        &memory,
        &adapter->TQPs
    );
    if (!NT_SUCCESS(status)) {
        TraceError(
            TraceLoggingPointer(adapter, "Adapter"),
            TraceLoggingString("Failed to create memory for TQPs", "Error"),
            TraceLoggingNTStatus(status, "Status")
        );
        goto out;
    }
    RtlZeroMemory(adapter->TQPs, sizeof(A222TQP) * adapter->TQPNum);

    void *va;
    PHYSICAL_ADDRESS pa;
    WDFCOMMONBUFFER buffer;

    // allocate desc queue
    status = WdfCommonBufferCreate(
        adapter->DmaEnabler,
        adapter->Config.TQPDescNum * sizeof(A222PacketDesc) * adapter->TQPNum * 2,
        WDF_NO_OBJECT_ATTRIBUTES,
        &buffer
    );
    if (!NT_SUCCESS(status)) {
        TraceError(
            TraceLoggingPointer(adapter, "Adapter"),
            TraceLoggingString("Failed to create TQP Rx Desc buffer", "Error"),
            TraceLoggingNTStatus(status, "Status")
        );
        goto out;
    }

    va = WdfCommonBufferGetAlignedVirtualAddress(buffer);
    RtlZeroMemory(va, adapter->Config.TQPDescNum * sizeof(A222PacketDesc) * adapter->TQPNum * 2);
    pa = WdfCommonBufferGetAlignedLogicalAddress(buffer);

    for (UINT32 i = 0; i < adapter->TQPNum; i++) {
        A222TQP *tqp = &adapter->TQPs[i];
        uintptr_t txOffset = i * adapter->Config.TQPDescNum * sizeof(A222PacketDesc);
        uintptr_t rxOffset = (i + adapter->TQPNum) * adapter->Config.TQPDescNum * sizeof(A222PacketDesc);

        tqp->TxDesc = (A222PacketDesc *)((uintptr_t)va + txOffset);
        tqp->RxDesc = (A222PacketDesc *)((uintptr_t)va + rxOffset);
        tqp->TxDescAddr = (PHYSICAL_ADDRESS){ .QuadPart = pa.QuadPart + txOffset };
        tqp->RxDescAddr = (PHYSICAL_ADDRESS){ .QuadPart = pa. QuadPart + rxOffset };
    }

out:
    TraceExitResult(status);
    return status;
}
