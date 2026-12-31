#include "precomp.h"

#include "interrupt.h"
#include "adapter.h"
#include "command.h"
#include "hw_init.h"
#include "queue.h"
#include "trace.h"

#define A222_MAX_ACTIVE_VECTORS (1u + A222_MAX_QUEUES)
#define A222_MAX_DATA_VECTOR_ID 64u
#define A222_VECTOR0_PTP_INT_BIT (1u << 0)

C_ASSERT(A222_MAX_ACTIVE_VECTORS >= A222_MIN_VECTOR_NUM);
C_ASSERT(A222_MAX_ACTIVE_VECTORS <= A222_MAX_INTERRUPTS);

static EVT_WDF_INTERRUPT_ISR EvtMiscInterruptIsr;
static EVT_WDF_INTERRUPT_DPC EvtMiscInterruptDpc;
static EVT_WDF_INTERRUPT_ISR EvtDataInterruptIsr;
static EVT_WDF_INTERRUPT_DPC EvtDataInterruptDpc;

static inline ULONG A222DataVectorRegBase(
    _In_ ULONG vectorId
) {
    return A222_VECTOR_REG_BASE + (vectorId - 1u) * 4u;
}

_Use_decl_annotations_
static BOOLEAN EvtMiscInterruptIsr(
    WDFINTERRUPT wdfInterrupt,
    ULONG messageId
) {
    UNREFERENCED_PARAMETER(messageId);

    A222_INTERRUPT *interrupt = A222GetInterruptContext(wdfInterrupt);
    A222_ADAPTER *adapter = interrupt->Adapter;
    if (adapter == NULL || adapter->ConfRegBase == NULL) {
        return FALSE;
    }

    // Misc vector 0 does NOT auto-mask in hardware; mask immediately.
    A222WriteReg(adapter, A222_MISC_VECTOR_REG_BASE, 0u);

    ULONG intSts = A222ReadReg(adapter, A222_MISC_VECTOR_INT_STS);
    ULONG rasIntSts = A222ReadReg(adapter, A222_RAS_PF_OTHER_INT_STS_REG);
    ULONG cmdqSrc = A222ReadReg(adapter, A222_VECTOR0_CMDQ_SRC_REG);

    ULONG resetBits = intSts & A222_VECTOR0_ALL_RESET_BITS;
    if (resetBits != 0u) {
        // Block further CSQ traffic immediately; passive-level ResetWorkItem
        // performs the 5ms IMP delay, 0x20700 clear, and SW_RST_RDY handshake.
        SetCommandQueueDisabled(adapter, TRUE);
        InterlockedOr(&adapter->PendingResetBits, (LONG)resetBits);
    }

    ULONG msixErrBits = intSts & A222_VECTOR0_MSIX_ERR_MASK;
    if (msixErrBits != 0u) {
        InterlockedOr(&adapter->PendingMiscErrBits, (LONG)msixErrBits);
    }

    ULONG rasErrBits = rasIntSts & A222_RAS_ERR_MASK;
    if (rasErrBits != 0u) {
        InterlockedOr(&adapter->PendingRasErrBits, (LONG)rasErrBits);
    }

    ULONG ptpBit = intSts & A222_VECTOR0_PTP_INT_BIT;
    if (ptpBit != 0u) {
        A222WriteReg(adapter, A222_MISC_RESET_STS_REG, ptpBit);
    }

    if ((cmdqSrc & A222_VECTOR0_RX_CMDQ_INT_BIT) != 0u) {
        A222WriteReg(adapter, A222_VECTOR0_CMDQ_SRC_REG, cmdqSrc & ~A222_VECTOR0_RX_CMDQ_INT_BIT);
    }

    WdfInterruptQueueDpcForIsr(wdfInterrupt);
    return TRUE;
}

_Use_decl_annotations_
static VOID EvtMiscInterruptDpc(
    WDFINTERRUPT wdfInterrupt,
    WDFOBJECT associatedObject
) {
    UNREFERENCED_PARAMETER(associatedObject);

    A222_INTERRUPT *interrupt = A222GetInterruptContext(wdfInterrupt);
    A222_ADAPTER *adapter = interrupt->Adapter;
    if (adapter == NULL || adapter->ConfRegBase == NULL) {
        return;
    }

    if (InterlockedCompareExchange(&adapter->MiscVectorEnabled, 0, 0) == 0) {
        return;
    }

    if (InterlockedCompareExchange(&adapter->PendingResetBits, 0, 0) != 0 ||
        InterlockedCompareExchange(&adapter->PendingMiscErrBits, 0, 0) != 0 ||
        InterlockedCompareExchange(&adapter->PendingRasErrBits, 0, 0) != 0) {
        // Keep Misc vector 0 masked while async HW reset / RAS recovery runs.
        A222ScheduleResetRecovery(adapter);
        return;
    }

    if (InterlockedCompareExchange(&adapter->MiscVectorEnabled, 0, 0) != 0) {
        A222WriteReg(adapter, A222_MISC_VECTOR_REG_BASE, 1u);
    }
}

_Use_decl_annotations_
static BOOLEAN EvtDataInterruptIsr(
    WDFINTERRUPT wdfInterrupt,
    ULONG messageId
) {
    UNREFERENCED_PARAMETER(messageId);

    A222_INTERRUPT *interrupt = A222GetInterruptContext(wdfInterrupt);
    A222_ADAPTER *adapter = interrupt->Adapter;
    if (adapter == NULL || adapter->ConfRegBase == NULL) {
        return FALSE;
    }

    // HNS3 data vectors auto-mask to 0 in hardware on fire.
    WdfInterruptQueueDpcForIsr(wdfInterrupt);
    return TRUE;
}

_Use_decl_annotations_
static VOID EvtDataInterruptDpc(
    WDFINTERRUPT wdfInterrupt,
    WDFOBJECT associatedObject
) {
    UNREFERENCED_PARAMETER(associatedObject);

    A222_INTERRUPT *interrupt = A222GetInterruptContext(wdfInterrupt);
    A222_ADAPTER *adapter = interrupt->Adapter;
    if (adapter == NULL) {
        return;
    }

    if (interrupt->VectorId < 1u || interrupt->VectorId > A222_MAX_QUEUES) {
        return;
    }

    ULONG qIdx = interrupt->VectorId - 1u;
    A222_TX_QUEUE *tx = NULL;
    A222_RX_QUEUE *rx = NULL;
    ULONG64 txPkts = 0ULL;
    ULONG64 txBytes = 0ULL;
    ULONG64 rxPkts = 0ULL;
    ULONG64 rxBytes = 0ULL;

    KeAcquireSpinLockAtDpcLevel(&adapter->RingStateLock);
    tx = adapter->TxQueues[qIdx];
    rx = adapter->RxQueues[qIdx];
    if (adapter->DimEnabled && adapter->ConfRegBase != NULL) {
        A222TxQueueGetDimStats(tx, &txPkts, &txBytes);
        A222RxQueueGetDimStats(rx, &rxPkts, &rxBytes);

        ULONG64 nowUs = KeQueryInterruptTime() / 10ULL;
        ULONG64 events = ++adapter->DataVectorEvents[qIdx];
        ULONG vecBase = A222DataVectorRegBase(interrupt->VectorId);
        uint16_t newGlReg = 0u;

        if (rx != NULL &&
            A222DimEvaluate(&adapter->RxDim[qIdx], 0u, nowUs, rxPkts, rxBytes, events, &newGlReg)) {
            A222WriteReg(adapter, vecBase + A222_VECTOR_GL0_OFFSET, (ULONG)newGlReg);
        }
        if (tx != NULL &&
            A222DimEvaluate(&adapter->TxDim[qIdx], 1u, nowUs, txPkts, txBytes, events, &newGlReg)) {
            A222WriteReg(adapter, vecBase + A222_VECTOR_GL1_OFFSET, (ULONG)newGlReg);
        }
    }
    KeReleaseSpinLockFromDpcLevel(&adapter->RingStateLock);

    // Vector V = q + 1 services TQP q (TX and RX). Leave the hardware vector
    // masked; NetAdapterCx re-arms notification via EvtSetNotificationEnabled
    // when its polling loop finishes draining packets.
    A222TxQueueNotify(tx);
    A222RxQueueNotify(rx);
}

_Use_decl_annotations_
NTSTATUS A222CreateInterrupts(
    A222_ADAPTER *adapter,
    WDFCMRESLIST resourcesRaw,
    WDFCMRESLIST resourcesTranslated
) {
    NTSTATUS status = STATUS_SUCCESS;
    ULONG maxVectors = (adapter->InterruptCount < A222_MAX_ACTIVE_VECTORS)
        ? adapter->InterruptCount
        : A222_MAX_ACTIVE_VECTORS;

    TraceEntry(
        TraceLoggingPointer(adapter, "Adapter"),
        TraceLoggingPointer(resourcesRaw, "ResourcesRaw"),
        TraceLoggingPointer(resourcesTranslated, "ResourcesTranslated")
    );

    if (maxVectors >= A222_MIN_VECTOR_NUM && adapter->ActiveInterruptCount >= maxVectors) {
        A222LogInfo(
            "Interrupts already created: ActiveInterruptCount=%lu InterruptCount=%lu\n",
            adapter->ActiveInterruptCount,
            adapter->InterruptCount
        );
        goto out;
    }

    ULONG rawCount = WdfCmResourceListGetCount(resourcesRaw);
    ULONG transCount = WdfCmResourceListGetCount(resourcesTranslated);
    ULONG count = (rawCount < transCount) ? rawCount : transCount;
    ULONG createdCount = 0u;

    for (ULONG i = 0u; i < count && createdCount < maxVectors; i++) {
        PCM_PARTIAL_RESOURCE_DESCRIPTOR rawDesc =
            WdfCmResourceListGetDescriptor(resourcesRaw, i);
        PCM_PARTIAL_RESOURCE_DESCRIPTOR transDesc =
            WdfCmResourceListGetDescriptor(resourcesTranslated, i);

        if (rawDesc == NULL || transDesc == NULL) {
            continue;
        }

        if (rawDesc->Type != CmResourceTypeInterrupt ||
            transDesc->Type != CmResourceTypeInterrupt) {
            continue;
        }

        ULONG vecIdx = createdCount;
        if (adapter->Interrupts[vecIdx] != NULL) {
            createdCount++;
            continue;
        }

        WDF_OBJECT_ATTRIBUTES attributes;
        WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attributes, A222_INTERRUPT);

        WDF_INTERRUPT_CONFIG config;
        if (vecIdx == 0u) {
            WDF_INTERRUPT_CONFIG_INIT(&config, EvtMiscInterruptIsr, EvtMiscInterruptDpc);
        } else {
            WDF_INTERRUPT_CONFIG_INIT(&config, EvtDataInterruptIsr, EvtDataInterruptDpc);
        }
        config.InterruptRaw = rawDesc;
        config.InterruptTranslated = transDesc;

        WDFINTERRUPT wdfInterrupt = NULL;
        status = WdfInterruptCreate(
            adapter->WdfDevice,
            &config,
            &attributes,
            &wdfInterrupt
        );
        if (!NT_SUCCESS(status)) {
            A222LogError(
                "WdfInterruptCreate failed for vector %lu: 0x%08lx\n",
                vecIdx,
                status
            );
            TraceError(
                TraceLoggingPointer(adapter, "Adapter"),
                TraceLoggingUInt32(vecIdx, "VectorId"),
                TraceLoggingString("Failed to create interrupt", "Error"),
                TraceLoggingNTStatus(status, "Status")
            );
            break;
        }

        A222_INTERRUPT *ctx = A222GetInterruptContext(wdfInterrupt);
        ctx->Adapter = adapter;
        ctx->Handle = wdfInterrupt;
        ctx->VectorId = vecIdx;
        adapter->Interrupts[vecIdx] = ctx;
        createdCount++;
    }

    adapter->ActiveInterruptCount = createdCount;

    if (!NT_SUCCESS(status)) {
        goto out;
    }

    if (createdCount < A222_MIN_VECTOR_NUM) {
        A222LogError(
            "Insufficient MSI-X interrupts created: createdCount=%lu InterruptCount=%lu (need >= %u)\n",
            createdCount,
            adapter->InterruptCount,
            A222_MIN_VECTOR_NUM
        );
        TraceError(
            TraceLoggingPointer(adapter, "Adapter"),
            TraceLoggingUInt32(createdCount, "CreatedCount"),
            TraceLoggingUInt32(adapter->InterruptCount, "InterruptCount"),
            TraceLoggingString("Insufficient MSI-X interrupts created", "Error")
        );
        status = STATUS_INSUFFICIENT_RESOURCES;
        goto out;
    }

    A222LogInfo(
        "Created %lu MSI-X interrupts (InterruptCount=%lu)\n",
        createdCount,
        adapter->InterruptCount
    );
    TraceInfo(
        TraceLoggingPointer(adapter, "Adapter"),
        TraceLoggingUInt32(createdCount, "CreatedCount"),
        TraceLoggingUInt32(adapter->InterruptCount, "InterruptCount")
    );

out:
    TraceExitResult(status);
    return status;
}

_Use_decl_annotations_
VOID A222EnableMiscVector(
    A222_ADAPTER *adapter,
    BOOLEAN enable
) {
    if (adapter == NULL || adapter->ConfRegBase == NULL) {
        return;
    }

    if (enable) {
        A222WriteReg(adapter, A222_MISC_RESET_STS_REG, A222_VECTOR0_ALL_RESET_BITS);
        A222WriteReg(adapter, A222_VECTOR0_CMDQ_SRC_REG, 0u);
        InterlockedExchange(&adapter->MiscVectorEnabled, 1);
        A222WriteReg(adapter, A222_MISC_VECTOR_REG_BASE, 1u);
    } else {
        InterlockedExchange(&adapter->MiscVectorEnabled, 0);
        A222WriteReg(adapter, A222_MISC_VECTOR_REG_BASE, 0u);
        (VOID)A222ReadReg(adapter, A222_MISC_VECTOR_REG_BASE);
    }
}

_Use_decl_annotations_
VOID A222ConfigureDataVector(
    A222_ADAPTER *adapter,
    ULONG vectorId
) {
    if (adapter == NULL ||
        adapter->ConfRegBase == NULL ||
        vectorId < 1u ||
        vectorId > A222_MAX_DATA_VECTOR_ID) {
        return;
    }

    ULONG base = A222DataVectorRegBase(vectorId);

    // Mask vector before programming coalescing registers.
    A222WriteReg(adapter, base, 0u);
    // GL0 (RX) and GL1 (TX): 2us units on V2 (0 disables); RL disabled; do not touch QL.
    ULONG gl0Val = adapter->IntGlRegVal;
    ULONG gl1Val = adapter->IntGlRegVal;
    if (adapter->DimEnabled && vectorId <= A222_MAX_QUEUES) {
        ULONG qIdx = vectorId - 1u;
        KIRQL oldIrql;
        KeAcquireSpinLock(&adapter->RingStateLock, &oldIrql);
        A222DimInit(&adapter->RxDim[qIdx], 0u);
        A222DimInit(&adapter->TxDim[qIdx], 1u);
        adapter->DataVectorEvents[qIdx] = 0ULL;
        gl0Val = (ULONG)A222DimGetGlReg(&adapter->RxDim[qIdx], 0u);
        gl1Val = (ULONG)A222DimGetGlReg(&adapter->TxDim[qIdx], 1u);
        A222WriteReg(adapter, base + A222_VECTOR_GL0_OFFSET, gl0Val);
        A222WriteReg(adapter, base + A222_VECTOR_GL1_OFFSET, gl1Val);
        KeReleaseSpinLock(&adapter->RingStateLock, oldIrql);
    } else {
        A222WriteReg(adapter, base + A222_VECTOR_GL0_OFFSET, gl0Val);
        A222WriteReg(adapter, base + A222_VECTOR_GL1_OFFSET, gl1Val);
    }
    A222WriteReg(adapter, base + A222_VECTOR_RL_OFFSET, 0u);
}

_Use_decl_annotations_
VOID A222SetDataVectorMask(
    A222_ADAPTER *adapter,
    ULONG vectorId,
    BOOLEAN enable
) {
    if (adapter == NULL ||
        adapter->ConfRegBase == NULL ||
        vectorId < 1u ||
        vectorId > A222_MAX_DATA_VECTOR_ID) {
        return;
    }

    if (enable && InterlockedCompareExchange(&adapter->SelftestActive, 0, 0) != 0) {
        return;
    }

    ULONG reg = A222DataVectorRegBase(vectorId);
    A222WriteReg(adapter, reg, enable ? 1u : 0u);
    if (!enable) {
        // Flush posted PCIe MMIO write so vector mask is visible before KeFlushQueuedDpcs.
        (VOID)A222ReadReg(adapter, reg);
    }
}

_Use_decl_annotations_
VOID A222DisableAllVectors(
    A222_ADAPTER *adapter
) {
    if (adapter == NULL || adapter->ConfRegBase == NULL) {
        return;
    }

    InterlockedExchange(&adapter->MiscVectorEnabled, 0);
    A222WriteReg(adapter, A222_MISC_VECTOR_REG_BASE, 0u);

    for (ULONG vecId = 1u; vecId < adapter->ActiveInterruptCount; vecId++) {
        if (vecId <= A222_MAX_DATA_VECTOR_ID) {
            A222WriteReg(adapter, A222DataVectorRegBase(vecId), 0u);
        }
    }

    // Flush posted PCIe MMIO writes before callers call KeFlushQueuedDpcs.
    (VOID)A222ReadReg(adapter, A222_MISC_VECTOR_REG_BASE);
}
