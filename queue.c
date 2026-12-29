#include "precomp.h"

#include "a222_magics.h"
#include "adapter.h"
#include "command.h"
#include "hns3_proto.h"
#include "hw_init.h"
#include "interrupt.h"
#include "queue.h"
#include "ring.h"
#include "trace.h"

#define A222_DATA_VECTOR_ID        1u
#define A222_MIN_TQP_DESC_NUM      72u
#define A222_MAX_RX_DESC_NUM       512u
#define A222_RX_BUF_MAX_LEN        2048u
#define A222_TX_PAD_BUF_SIZE       64u
#define A222_QUEUE_POOL_TAG        'Q22A'

struct _A222_TX_QUEUE
{
    A222_ADAPTER *Adapter;
    NETPACKETQUEUE Queue;
    const NET_RING_COLLECTION *Rings;
    NET_EXTENSION LogicalAddressExt;

    WDFCOMMONBUFFER PadBuffer;
    PHYSICAL_ADDRESS PadBufferPa;

    USHORT *PacketBdCounts;
    ULONG PacketRingSize;

    USHORT TqpId;
    USHORT DescCount;
    USHORT NextToUse;
    USHORT NextToClean;

    volatile LONG NotificationArmed;
};

struct _A222_RX_QUEUE
{
    A222_ADAPTER *Adapter;
    NETPACKETQUEUE Queue;
    const NET_RING_COLLECTION *Rings;
    NET_EXTENSION LogicalAddressExt;

    USHORT TqpId;
    USHORT DescCount;
    USHORT NextToUse;
    USHORT NextToClean;
    USHORT PostedCount;
    BOOLEAN Primed;
    BOOLEAN DropUntilFe;

    volatile LONG NotificationArmed;
};

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(A222_TX_QUEUE, A222GetTxQueueContext);
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(A222_RX_QUEUE, A222GetRxQueueContext);

static EVT_PACKET_QUEUE_ADVANCE EvtTxQueueAdvance;
static EVT_PACKET_QUEUE_SET_NOTIFICATION_ENABLED EvtTxQueueSetNotificationEnabled;
static EVT_PACKET_QUEUE_CANCEL EvtTxQueueCancel;
static EVT_PACKET_QUEUE_START EvtTxQueueStart;
static EVT_PACKET_QUEUE_STOP EvtTxQueueStop;
static EVT_WDF_OBJECT_CONTEXT_CLEANUP EvtTxQueueCleanup;

static EVT_PACKET_QUEUE_ADVANCE EvtRxQueueAdvance;
static EVT_PACKET_QUEUE_SET_NOTIFICATION_ENABLED EvtRxQueueSetNotificationEnabled;
static EVT_PACKET_QUEUE_CANCEL EvtRxQueueCancel;
static EVT_PACKET_QUEUE_START EvtRxQueueStart;
static EVT_PACKET_QUEUE_STOP EvtRxQueueStop;
static EVT_WDF_OBJECT_CONTEXT_CLEANUP EvtRxQueueCleanup;

static inline ULONG A222TqpRegOffset(
    _In_ USHORT tqpId
) {
    return A222_TQP_REG_OFFSET + (ULONG)tqpId * A222_TQP_REG_SIZE;
}

static USHORT A222ComputeTxDescCount(
    _In_ const A222_ADAPTER *adapter
) {
    USHORT count = adapter->Config.TQPDescNum;
    if (count > A222_TQP_MAX_SIZE_DEV_V2) {
        count = A222_TQP_MAX_SIZE_DEV_V2;
    }
    count = (USHORT)(count & ~7u);
    return count;
}

static USHORT A222ComputeRxDescCount(
    _In_ const A222_ADAPTER *adapter,
    _In_ ULONG fragmentRingElements
) {
    USHORT maxRx = adapter->Config.TQPDescNum;
    if (maxRx > A222_MAX_RX_DESC_NUM) {
        maxRx = A222_MAX_RX_DESC_NUM;
    }

    if (fragmentRingElements <= 1u) {
        return 0u;
    }

    ULONG desired = fragmentRingElements / 2u;
    if (desired < A222_MIN_TQP_DESC_NUM) {
        desired = A222_MIN_TQP_DESC_NUM;
    }
    if (desired > maxRx) {
        desired = maxRx;
    }
    if (desired >= fragmentRingElements) {
        desired = fragmentRingElements - 1u;
    }

    desired &= ~7u;
    if (desired < A222_MIN_TQP_DESC_NUM || desired > adapter->Config.TQPDescNum) {
        return 0u;
    }

    return (USHORT)desired;
}

static VOID A222ProgramTxRingRegs(
    _In_ A222_ADAPTER *adapter,
    _In_ USHORT tqpId,
    _In_ USHORT txDescCount
) {
    A222TQP *tqp = &adapter->TQPs[tqpId];
    ULONG tqpOffset = A222TqpRegOffset(tqpId);

    RtlZeroMemory(tqp->TxDesc, (SIZE_T)txDescCount * sizeof(A222PacketDesc));
    KeMemoryBarrier();

    A222WriteReg(adapter, tqpOffset + A222_TQP_TX_RING_BASEADDR_REG_L, tqp->TxDescAddr.LowPart);
    A222WriteReg(adapter, tqpOffset + A222_TQP_TX_RING_BASEADDR_REG_H, (ULONG)tqp->TxDescAddr.HighPart);
    A222WriteReg(adapter, tqpOffset + A222_TQP_TX_RING_BD_NUM_REG, (ULONG)(txDescCount / 8u - 1u));
    A222WriteReg(adapter, tqpOffset + A222_TQP_TX_RING_TC_REG, 0u);
}

static VOID A222EnsureVectorBound(
    _In_ A222_ADAPTER *adapter,
    _In_ USHORT tqpId
) {
    A222TQP *tqp = &adapter->TQPs[tqpId];
    if (tqp->VectorBound) {
        return;
    }

    A222ConfigureDataVector(adapter, A222_DATA_VECTOR_ID);

    NTSTATUS status = BindRingToVectorSync(adapter, A222_DATA_VECTOR_ID, tqpId, TRUE);
    if (!NT_SUCCESS(status)) {
        A222LogError(
            "BindRingToVectorSync(bind, vec=%u, tqp=%u) failed: 0x%08lx\n",
            A222_DATA_VECTOR_ID,
            tqpId,
            status
        );
        TraceError(
            TraceLoggingPointer(adapter, "Adapter"),
            TraceLoggingUInt16(tqpId, "TqpId"),
            TraceLoggingString("BindRingToVectorSync(bind) failed", "Error"),
            TraceLoggingNTStatus(status, "Status")
        );
        return;
    }

    tqp->VectorBound = TRUE;
}

static VOID A222DisableSharedTqpRing(
    _In_ A222_ADAPTER *adapter,
    _In_ USHORT tqpId
) {
    if (adapter == NULL || adapter->TQPs == NULL || tqpId >= adapter->TQPNum) {
        return;
    }

    A222TQP *tqp = &adapter->TQPs[tqpId];
    ULONG tqpOffset = A222TqpRegOffset(tqpId);
    KIRQL oldIrql;

    KeAcquireSpinLock(&adapter->RingStateLock, &oldIrql);
    if (adapter->ConfRegBase != NULL) {
        ULONG en = A222ReadReg(adapter, tqpOffset + A222_RING_EN_REG);
        if ((en & 1u) != 0u) {
            A222WriteReg(adapter, tqpOffset + A222_RING_EN_REG, en & ~1u);
            (VOID)A222ReadReg(adapter, tqpOffset + A222_RING_EN_REG);
        }
    }
    tqp->RingEnabled = FALSE;
    tqp->DeferredTxDoorbell = 0u;
    KeReleaseSpinLock(&adapter->RingStateLock, oldIrql);

    A222SetDataVectorMask(adapter, A222_DATA_VECTOR_ID, FALSE);
}

static VOID A222FinalizeTqpTeardown(
    _In_ A222_ADAPTER *adapter,
    _In_ USHORT tqpId
) {
    A222TQP *tqp = &adapter->TQPs[tqpId];
    NTSTATUS status;

    status = SetTQPComEnableSync(adapter, tqpId, FALSE);
    if (!NT_SUCCESS(status)) {
        A222LogError("SetTQPComEnableSync(tqp=%u, FALSE) failed: 0x%08lx\n", tqpId, status);
    }

    status = ResetTQPCompleteSync(adapter, tqpId);
    if (!NT_SUCCESS(status)) {
        A222LogError("ResetTQPCompleteSync(tqp=%u) failed: 0x%08lx\n", tqpId, status);
    }

    if (tqp->VectorBound) {
        status = BindRingToVectorSync(adapter, A222_DATA_VECTOR_ID, tqpId, FALSE);
        if (!NT_SUCCESS(status)) {
            A222LogError(
                "BindRingToVectorSync(unbind, vec=%u, tqp=%u) failed: 0x%08lx\n",
                A222_DATA_VECTOR_ID,
                tqpId,
                status
            );
        }
        tqp->VectorBound = FALSE;
    }
}

/* ============================================================================
 * TX Queue
 * ============================================================================ */

_Use_decl_annotations_
NTSTATUS A222CreateTxQueue(
    A222_ADAPTER *adapter,
    NETTXQUEUE_INIT *txQueueInit
) {
    NTSTATUS status = STATUS_SUCCESS;
    ULONG queueId = NetTxQueueInitGetQueueId(txQueueInit);

    TraceEntry(
        TraceLoggingPointer(adapter, "Adapter"),
        TraceLoggingUInt32(queueId, "QueueId")
    );

    if (adapter == NULL || adapter->TQPs == NULL || queueId != 0u || queueId >= adapter->TQPNum) {
        status = STATUS_INVALID_PARAMETER;
        A222LogError("A222CreateTxQueue: invalid queueId=%lu (TQPNum=%u)\n",
            queueId, adapter != NULL ? adapter->TQPNum : 0u);
        goto out;
    }

    USHORT txDescCount = A222ComputeTxDescCount(adapter);
    if (txDescCount < A222_MIN_TQP_DESC_NUM) {
        status = STATUS_INVALID_PARAMETER;
        A222LogError("A222CreateTxQueue: invalid txDescCount=%u (TQPDescNum=%u)\n",
            txDescCount, adapter->Config.TQPDescNum);
        goto out;
    }

    NET_PACKET_QUEUE_CONFIG queueConfig;
    NET_PACKET_QUEUE_CONFIG_INIT(
        &queueConfig,
        EvtTxQueueAdvance,
        EvtTxQueueSetNotificationEnabled,
        EvtTxQueueCancel
    );
    queueConfig.EvtStart = EvtTxQueueStart;
    queueConfig.EvtStop = EvtTxQueueStop;

    WDF_OBJECT_ATTRIBUTES queueAttributes;
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&queueAttributes, A222_TX_QUEUE);
    queueAttributes.EvtCleanupCallback = EvtTxQueueCleanup;

    NETPACKETQUEUE queue = NULL;
    status = NetTxQueueCreate(txQueueInit, &queueAttributes, &queueConfig, &queue);
    if (!NT_SUCCESS(status)) {
        A222LogError("NetTxQueueCreate failed: 0x%08lx\n", status);
        TraceError(
            TraceLoggingPointer(adapter, "Adapter"),
            TraceLoggingString("NetTxQueueCreate failed", "Error"),
            TraceLoggingNTStatus(status, "Status")
        );
        goto out;
    }

    A222_TX_QUEUE *tx = A222GetTxQueueContext(queue);
    RtlZeroMemory(tx, sizeof(*tx));
    tx->Adapter = adapter;
    tx->Queue = queue;
    tx->TqpId = (USHORT)queueId;
    tx->DescCount = txDescCount;
    tx->Rings = NetTxQueueGetRingCollection(queue);

    NET_EXTENSION_QUERY extQuery;
    NET_EXTENSION_QUERY_INIT(
        &extQuery,
        NET_FRAGMENT_EXTENSION_LOGICAL_ADDRESS_NAME,
        NET_FRAGMENT_EXTENSION_LOGICAL_ADDRESS_VERSION_1,
        NetExtensionTypeFragment
    );
    NetTxQueueGetExtension(queue, &extQuery, &tx->LogicalAddressExt);
    if (!tx->LogicalAddressExt.Enabled) {
        status = STATUS_NOT_SUPPORTED;
        A222LogError("TX queue logical address extension is not enabled\n");
        goto out;
    }

    const NET_RING *pr = NetRingCollectionGetPacketRing(tx->Rings);
    tx->PacketRingSize = pr->NumberOfElements;

    WDF_OBJECT_ATTRIBUTES memAttr;
    WDF_OBJECT_ATTRIBUTES_INIT(&memAttr);
    memAttr.ParentObject = queue;

    WDFMEMORY bdCountMem = NULL;
    SIZE_T bdCountBytes = (SIZE_T)tx->PacketRingSize * sizeof(USHORT);
    status = WdfMemoryCreate(
        &memAttr,
        NonPagedPoolNx,
        A222_QUEUE_POOL_TAG,
        bdCountBytes,
        &bdCountMem,
        (PVOID *)&tx->PacketBdCounts
    );
    if (!NT_SUCCESS(status)) {
        A222LogError("WdfMemoryCreate for TxPacketBdCounts failed: 0x%08lx\n", status);
        goto out;
    }
    RtlZeroMemory(tx->PacketBdCounts, bdCountBytes);

    // WDFCOMMONBUFFER parent is implicitly adapter->DmaEnabler (ParentObject must be NULL).
    status = WdfCommonBufferCreate(
        adapter->DmaEnabler,
        A222_TX_PAD_BUF_SIZE,
        WDF_NO_OBJECT_ATTRIBUTES,
        &tx->PadBuffer
    );
    if (!NT_SUCCESS(status)) {
        A222LogError("WdfCommonBufferCreate for TX pad buffer failed: 0x%08lx\n", status);
        goto out;
    }

    PVOID padVa = WdfCommonBufferGetAlignedVirtualAddress(tx->PadBuffer);
    RtlZeroMemory(padVa, A222_TX_PAD_BUF_SIZE);
    tx->PadBufferPa = WdfCommonBufferGetAlignedLogicalAddress(tx->PadBuffer);

    if (tx->TqpId == 0u) {
        KIRQL oldIrql;
        KeAcquireSpinLock(&adapter->RingStateLock, &oldIrql);
        adapter->TxQueue0 = tx;
        KeReleaseSpinLock(&adapter->RingStateLock, oldIrql);
    }

    A222LogInfo(
        "Created TX queue %u: descCount=%u pktRing=%lu fragRing=%u padPa=0x%016llx\n",
        tx->TqpId,
        tx->DescCount,
        tx->PacketRingSize,
        NetRingCollectionGetFragmentRing(tx->Rings)->NumberOfElements,
        (unsigned long long)tx->PadBufferPa.QuadPart
    );

out:
    TraceExitResult(status);
    return status;
}

_Use_decl_annotations_
static VOID EvtTxQueueStart(
    NETPACKETQUEUE queue
) {
    A222_TX_QUEUE *tx = A222GetTxQueueContext(queue);
    A222_ADAPTER *adapter = tx->Adapter;
    A222TQP *tqp = &adapter->TQPs[tx->TqpId];
    KIRQL oldIrql;

    TraceEntry(
        TraceLoggingPointer(adapter, "Adapter"),
        TraceLoggingUInt16(tx->TqpId, "TqpId")
    );

    if (adapter->ConfRegBase == NULL) {
        A222LogError("EvtTxQueueStart: ConfRegBase is NULL\n");
        return;
    }

    tx->NextToUse = 0u;
    tx->NextToClean = 0u;
    RtlZeroMemory(tx->PacketBdCounts, (SIZE_T)tx->PacketRingSize * sizeof(USHORT));
    InterlockedExchange(&tx->NotificationArmed, 0);

    A222EnsureVectorBound(adapter, tx->TqpId);

    KeAcquireSpinLock(&adapter->RingStateLock, &oldIrql);
    BOOLEAN ringAlreadyEnabled = tqp->RingEnabled;
    if (!ringAlreadyEnabled) {
        A222ProgramTxRingRegs(adapter, tx->TqpId, tx->DescCount);
    }
    tqp->TxDescCount = tx->DescCount;
    tqp->TxStarted = TRUE;
    tqp->DeferredTxDoorbell = 0u;
    if (tx->TqpId == 0u) {
        adapter->TxQueue0 = tx;
    }
    KeReleaseSpinLock(&adapter->RingStateLock, oldIrql);

    A222LogInfo(
        "TX queue %u started: descCount=%u txPa=0x%016llx ringAlreadyEnabled=%u\n",
        tx->TqpId,
        tx->DescCount,
        (unsigned long long)tqp->TxDescAddr.QuadPart,
        ringAlreadyEnabled ? 1u : 0u
    );
}

_Use_decl_annotations_
static VOID EvtTxQueueAdvance(
    NETPACKETQUEUE queue
) {
    A222_TX_QUEUE *tx = A222GetTxQueueContext(queue);
    A222_ADAPTER *adapter = tx->Adapter;
    A222TQP *tqp = &adapter->TQPs[tx->TqpId];
    ULONG tqpOffset = A222TqpRegOffset(tx->TqpId);
    NET_RING *pr = NetRingCollectionGetPacketRing(tx->Rings);
    NET_RING *fr = NetRingCollectionGetFragmentRing(tx->Rings);

    if (adapter->ConfRegBase == NULL) {
        return;
    }

    // Step A: Reclaim completed packets by polling VLD (bit 8) == 0 on all BDs of each packet.
    if (pr->BeginIndex != pr->NextIndex) {
        KeMemoryBarrier();

        while (pr->BeginIndex != pr->NextIndex) {
            USHORT bdCount = tx->PacketBdCounts[pr->BeginIndex];
            BOOLEAN allDone = TRUE;
            USHORT bdIdx = tx->NextToClean;

            for (USHORT k = 0u; k < bdCount; k++) {
                USHORT flags = ReadUShortNoFence(&tqp->TxDesc[bdIdx].tx.bdtp_fe_sc_vld_ra_ri);
                if (!hns3_tx_bd_is_done(flags)) {
                    allDone = FALSE;
                    break;
                }
                bdIdx = hns3_ring_advance(bdIdx, 1u, tx->DescCount);
            }

            if (!allDone) {
                break;
            }

            tx->NextToClean = bdIdx;
            tx->PacketBdCounts[pr->BeginIndex] = 0u;

            NET_PACKET *pkt = NetRingGetPacketAtIndex(pr, pr->BeginIndex);
            if (!pkt->Ignore && pkt->FragmentCount > 0u) {
                fr->BeginIndex = NetRingAdvanceIndex(fr, pkt->FragmentIndex, (INT32)pkt->FragmentCount);
            }
            pr->BeginIndex = NetRingIncrementIndex(pr, pr->BeginIndex);
        }
    }

    // Step B: Submit new packets into HW TX descriptors.
    ULONG submittedBds = 0u;
    while (pr->NextIndex != pr->EndIndex) {
        NET_PACKET *pkt = NetRingGetPacketAtIndex(pr, pr->NextIndex);

        if (pkt->Ignore || pkt->FragmentCount == 0u) {
            tx->PacketBdCounts[pr->NextIndex] = 0u;
            if (!pkt->Ignore && pkt->FragmentCount > 0u) {
                fr->NextIndex = NetRingAdvanceIndex(fr, pkt->FragmentIndex, (INT32)pkt->FragmentCount);
            }
            pr->NextIndex = NetRingIncrementIndex(pr, pr->NextIndex);
            continue;
        }

        ULONG totalLen = 0u;
        USHORT nonEmptyFrags = 0u;
        for (USHORT k = 0u; k < pkt->FragmentCount; k++) {
            UINT32 fIdx = NetRingAdvanceIndex(fr, pkt->FragmentIndex, (INT32)k);
            NET_FRAGMENT *frag = NetRingGetFragmentAtIndex(fr, fIdx);
            if (frag->ValidLength > 0u) {
                totalLen += (ULONG)frag->ValidLength;
                nonEmptyFrags++;
            }
        }

        if (totalLen == 0u || nonEmptyFrags == 0u) {
            tx->PacketBdCounts[pr->NextIndex] = 0u;
            fr->NextIndex = NetRingAdvanceIndex(fr, pkt->FragmentIndex, (INT32)pkt->FragmentCount);
            pr->NextIndex = NetRingIncrementIndex(pr, pr->NextIndex);
            continue;
        }

        BOOLEAN needPad = (totalLen < A222_MIN_TX_LEN) ? TRUE : FALSE;
        USHORT neededBds = (USHORT)(nonEmptyFrags + (needPad ? 1u : 0u));

        if (neededBds > A222_MAX_NON_TSO_BD_NUM) {
            A222LogError("TX packet exceeds max non-TSO BD limit: neededBds=%u\n", neededBds);
            tx->PacketBdCounts[pr->NextIndex] = 0u;
            fr->NextIndex = NetRingAdvanceIndex(fr, pkt->FragmentIndex, (INT32)pkt->FragmentCount);
            pr->NextIndex = NetRingIncrementIndex(pr, pr->NextIndex);
            continue;
        }

        if (hns3_ring_free_count(tx->NextToUse, tx->NextToClean, tx->DescCount) < neededBds) {
            break;
        }

        USHORT written = 0u;
        for (USHORT k = 0u; k < pkt->FragmentCount; k++) {
            UINT32 fIdx = NetRingAdvanceIndex(fr, pkt->FragmentIndex, (INT32)k);
            NET_FRAGMENT *frag = NetRingGetFragmentAtIndex(fr, fIdx);
            if (frag->ValidLength == 0u) {
                continue;
            }

            NET_FRAGMENT_LOGICAL_ADDRESS *la =
                NetExtensionGetFragmentLogicalAddress(&tx->LogicalAddressExt, fIdx);
            A222PacketDesc *d = &tqp->TxDesc[tx->NextToUse];
            RtlZeroMemory(d, sizeof(*d));
            d->addr = la->LogicalAddress + frag->Offset;
            d->tx.sendSize = (USHORT)frag->ValidLength;
            if (written == 0u) {
                d->tx.paylenOL4Checksum = needPad ? A222_MIN_TX_LEN : totalLen;
            }
            written++;

            BOOLEAN isLast = (!needPad && (written == nonEmptyFrags)) ? TRUE : FALSE;
            d->tx.bdtp_fe_sc_vld_ra_ri = hns3_tx_bd_flags(isLast ? HNS3_TRUE : HNS3_FALSE);
            tx->NextToUse = hns3_ring_advance(tx->NextToUse, 1u, tx->DescCount);
        }

        if (needPad) {
            A222PacketDesc *d = &tqp->TxDesc[tx->NextToUse];
            RtlZeroMemory(d, sizeof(*d));
            d->addr = (UINT64)tx->PadBufferPa.QuadPart;
            d->tx.sendSize = (USHORT)(A222_MIN_TX_LEN - totalLen);
            d->tx.bdtp_fe_sc_vld_ra_ri = hns3_tx_bd_flags(HNS3_TRUE);
            tx->NextToUse = hns3_ring_advance(tx->NextToUse, 1u, tx->DescCount);
        }

        tx->PacketBdCounts[pr->NextIndex] = neededBds;
        submittedBds += neededBds;

        fr->NextIndex = NetRingAdvanceIndex(fr, pkt->FragmentIndex, (INT32)pkt->FragmentCount);
        pr->NextIndex = NetRingIncrementIndex(pr, pr->NextIndex);
    }

    // Drain any leading 0-BD (ignored/empty) entries synchronously so BeginIndex never stalls.
    while (pr->BeginIndex != pr->NextIndex &&
           tx->PacketBdCounts[pr->BeginIndex] == 0u) {
        NET_PACKET *donePkt = NetRingGetPacketAtIndex(pr, pr->BeginIndex);
        if (!donePkt->Ignore && donePkt->FragmentCount > 0u) {
            fr->BeginIndex = NetRingAdvanceIndex(fr, donePkt->FragmentIndex, (INT32)donePkt->FragmentCount);
        }
        pr->BeginIndex = NetRingIncrementIndex(pr, pr->BeginIndex);
    }

    if (submittedBds > 0u) {
        KeMemoryBarrier();

        KIRQL oldIrql;
        KeAcquireSpinLock(&adapter->RingStateLock, &oldIrql);
        if (tqp->RingEnabled) {
            // HNS3 TX_RING_TAIL_REG takes the incremental count of newly submitted BDs.
            A222WriteReg(adapter, tqpOffset + A222_TQP_TX_RING_TAIL_REG, submittedBds);
        } else {
            tqp->DeferredTxDoorbell += submittedBds;
        }
        KeReleaseSpinLock(&adapter->RingStateLock, oldIrql);
    }
}

_Use_decl_annotations_
static VOID EvtTxQueueSetNotificationEnabled(
    NETPACKETQUEUE queue,
    BOOLEAN notificationEnabled
) {
    A222_TX_QUEUE *tx = A222GetTxQueueContext(queue);

    InterlockedExchange(&tx->NotificationArmed, notificationEnabled ? 1 : 0);
    if (notificationEnabled) {
        A222_ADAPTER *adapter = tx->Adapter;
        A222SetDataVectorMask(adapter, A222_DATA_VECTOR_ID, TRUE);
        KeMemoryBarrier();

        // Re-check ring after unmasking to close any shared-vector lost-IRQ race.
        NET_RING *pr = NetRingCollectionGetPacketRing(tx->Rings);
        if (pr->BeginIndex != pr->NextIndex && adapter->TQPs != NULL) {
            USHORT bdCount = tx->PacketBdCounts[pr->BeginIndex];
            BOOLEAN ready = TRUE;
            USHORT bdIdx = tx->NextToClean;
            A222TQP *tqp = &adapter->TQPs[tx->TqpId];
            for (USHORT k = 0u; k < bdCount; k++) {
                USHORT flags = ReadUShortNoFence(&tqp->TxDesc[bdIdx].tx.bdtp_fe_sc_vld_ra_ri);
                if (!hns3_tx_bd_is_done(flags)) {
                    ready = FALSE;
                    break;
                }
                bdIdx = hns3_ring_advance(bdIdx, 1u, tx->DescCount);
            }
            if (ready) {
                A222TxQueueNotify(tx);
            }
        }
    }
}

_Use_decl_annotations_
static VOID EvtTxQueueCancel(
    NETPACKETQUEUE queue
) {
    A222_TX_QUEUE *tx = A222GetTxQueueContext(queue);
    NET_RING *pr = NetRingCollectionGetPacketRing(tx->Rings);
    NET_RING *fr = NetRingCollectionGetFragmentRing(tx->Rings);

    TraceEntry(
        TraceLoggingPointer(tx->Adapter, "Adapter"),
        TraceLoggingUInt16(tx->TqpId, "TqpId")
    );

    InterlockedExchange(&tx->NotificationArmed, 0);

    // Stop HW DMA before returning in-flight TX buffers to NetAdapterCx.
    A222DisableSharedTqpRing(tx->Adapter, tx->TqpId);

    pr->BeginIndex = pr->EndIndex;
    pr->NextIndex = pr->EndIndex;
    fr->BeginIndex = fr->EndIndex;
    fr->NextIndex = fr->EndIndex;

    tx->NextToClean = tx->NextToUse;
}

_Use_decl_annotations_
static VOID EvtTxQueueStop(
    NETPACKETQUEUE queue
) {
    A222_TX_QUEUE *tx = A222GetTxQueueContext(queue);
    A222_ADAPTER *adapter = tx->Adapter;
    A222TQP *tqp = &adapter->TQPs[tx->TqpId];
    ULONG tqpOffset = A222TqpRegOffset(tx->TqpId);
    KIRQL oldIrql;
    BOOLEAN rxStillStarted;

    TraceEntry(
        TraceLoggingPointer(adapter, "Adapter"),
        TraceLoggingUInt16(tx->TqpId, "TqpId")
    );

    InterlockedExchange(&tx->NotificationArmed, 0);

    KeAcquireSpinLock(&adapter->RingStateLock, &oldIrql);
    if (adapter->ConfRegBase != NULL) {
        ULONG en = A222ReadReg(adapter, tqpOffset + A222_RING_EN_REG);
        if ((en & 1u) != 0u) {
            A222WriteReg(adapter, tqpOffset + A222_RING_EN_REG, en & ~1u);
            (VOID)A222ReadReg(adapter, tqpOffset + A222_RING_EN_REG);
        }
    }
    tqp->RingEnabled = FALSE;
    tqp->TxStarted = FALSE;
    tqp->DeferredTxDoorbell = 0u;
    if (tx->TqpId == 0u && adapter->TxQueue0 == tx) {
        adapter->TxQueue0 = NULL;
    }
    rxStillStarted = tqp->RxStarted;
    KeReleaseSpinLock(&adapter->RingStateLock, oldIrql);

    A222SetDataVectorMask(adapter, A222_DATA_VECTOR_ID, FALSE);
    KeFlushQueuedDpcs();

    tx->NextToUse = 0u;
    tx->NextToClean = 0u;

    if (!rxStillStarted) {
        NTSTATUS status = A222SetMacMode(adapter, FALSE);
        if (!NT_SUCCESS(status)) {
            A222LogError("EvtTxQueueStop: A222SetMacMode(FALSE) failed: 0x%08lx\n", status);
        }
        A222FinalizeTqpTeardown(adapter, tx->TqpId);
    }

    A222LogInfo("TX queue %u stopped (rxStillStarted=%u)\n",
        tx->TqpId, rxStillStarted ? 1u : 0u);
}

_Use_decl_annotations_
static VOID EvtTxQueueCleanup(
    WDFOBJECT object
) {
    NETPACKETQUEUE queue = (NETPACKETQUEUE)object;
    A222_TX_QUEUE *tx = A222GetTxQueueContext(queue);

    if (tx->Adapter != NULL && tx->TqpId == 0u) {
        KIRQL oldIrql;
        KeAcquireSpinLock(&tx->Adapter->RingStateLock, &oldIrql);
        if (tx->Adapter->TxQueue0 == tx) {
            tx->Adapter->TxQueue0 = NULL;
        }
        KeReleaseSpinLock(&tx->Adapter->RingStateLock, oldIrql);
    }

    if (tx->PadBuffer != NULL && KeGetCurrentIrql() == PASSIVE_LEVEL) {
        WdfObjectDelete(tx->PadBuffer);
        tx->PadBuffer = NULL;
    }
}

/* ============================================================================
 * RX Queue
 * ============================================================================ */

_Use_decl_annotations_
NTSTATUS A222CreateRxQueue(
    A222_ADAPTER *adapter,
    NETRXQUEUE_INIT *rxQueueInit
) {
    NTSTATUS status = STATUS_SUCCESS;
    ULONG queueId = NetRxQueueInitGetQueueId(rxQueueInit);

    TraceEntry(
        TraceLoggingPointer(adapter, "Adapter"),
        TraceLoggingUInt32(queueId, "QueueId")
    );

    if (adapter == NULL || adapter->TQPs == NULL || queueId != 0u || queueId >= adapter->TQPNum) {
        status = STATUS_INVALID_PARAMETER;
        A222LogError("A222CreateRxQueue: invalid queueId=%lu (TQPNum=%u)\n",
            queueId, adapter != NULL ? adapter->TQPNum : 0u);
        goto out;
    }

    NET_PACKET_QUEUE_CONFIG queueConfig;
    NET_PACKET_QUEUE_CONFIG_INIT(
        &queueConfig,
        EvtRxQueueAdvance,
        EvtRxQueueSetNotificationEnabled,
        EvtRxQueueCancel
    );
    queueConfig.EvtStart = EvtRxQueueStart;
    queueConfig.EvtStop = EvtRxQueueStop;

    WDF_OBJECT_ATTRIBUTES queueAttributes;
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&queueAttributes, A222_RX_QUEUE);
    queueAttributes.EvtCleanupCallback = EvtRxQueueCleanup;

    NETPACKETQUEUE queue = NULL;
    status = NetRxQueueCreate(rxQueueInit, &queueAttributes, &queueConfig, &queue);
    if (!NT_SUCCESS(status)) {
        A222LogError("NetRxQueueCreate failed: 0x%08lx\n", status);
        TraceError(
            TraceLoggingPointer(adapter, "Adapter"),
            TraceLoggingString("NetRxQueueCreate failed", "Error"),
            TraceLoggingNTStatus(status, "Status")
        );
        goto out;
    }

    A222_RX_QUEUE *rx = A222GetRxQueueContext(queue);
    RtlZeroMemory(rx, sizeof(*rx));
    rx->Adapter = adapter;
    rx->Queue = queue;
    rx->TqpId = (USHORT)queueId;
    rx->Rings = NetRxQueueGetRingCollection(queue);

    NET_EXTENSION_QUERY extQuery;
    NET_EXTENSION_QUERY_INIT(
        &extQuery,
        NET_FRAGMENT_EXTENSION_LOGICAL_ADDRESS_NAME,
        NET_FRAGMENT_EXTENSION_LOGICAL_ADDRESS_VERSION_1,
        NetExtensionTypeFragment
    );
    NetRxQueueGetExtension(queue, &extQuery, &rx->LogicalAddressExt);
    if (!rx->LogicalAddressExt.Enabled) {
        status = STATUS_NOT_SUPPORTED;
        A222LogError("RX queue logical address extension is not enabled\n");
        goto out;
    }

    const NET_RING *fr = NetRingCollectionGetFragmentRing(rx->Rings);
    USHORT rxDescCount = A222ComputeRxDescCount(adapter, fr->NumberOfElements);
    if (rxDescCount < A222_MIN_TQP_DESC_NUM) {
        status = STATUS_INVALID_PARAMETER;
        A222LogError(
            "A222CreateRxQueue: invalid rxDescCount=%u (fragRing=%u TQPDescNum=%u)\n",
            rxDescCount,
            fr->NumberOfElements,
            adapter->Config.TQPDescNum
        );
        goto out;
    }
    rx->DescCount = rxDescCount;

    if (rx->TqpId == 0u) {
        KIRQL oldIrql;
        KeAcquireSpinLock(&adapter->RingStateLock, &oldIrql);
        adapter->RxQueue0 = rx;
        KeReleaseSpinLock(&adapter->RingStateLock, oldIrql);
    }

    A222LogInfo(
        "Created RX queue %u: descCount=%u pktRing=%u fragRing=%u\n",
        rx->TqpId,
        rx->DescCount,
        NetRingCollectionGetPacketRing(rx->Rings)->NumberOfElements,
        fr->NumberOfElements
    );

out:
    TraceExitResult(status);
    return status;
}

_Use_decl_annotations_
static VOID EvtRxQueueStart(
    NETPACKETQUEUE queue
) {
    A222_RX_QUEUE *rx = A222GetRxQueueContext(queue);
    A222_ADAPTER *adapter = rx->Adapter;
    A222TQP *tqp = &adapter->TQPs[rx->TqpId];
    ULONG tqpOffset = A222TqpRegOffset(rx->TqpId);
    KIRQL oldIrql;

    TraceEntry(
        TraceLoggingPointer(adapter, "Adapter"),
        TraceLoggingUInt16(rx->TqpId, "TqpId")
    );

    if (adapter->ConfRegBase == NULL) {
        A222LogError("EvtRxQueueStart: ConfRegBase is NULL\n");
        return;
    }

    rx->NextToUse = 0u;
    rx->NextToClean = 0u;
    rx->PostedCount = 0u;
    rx->Primed = FALSE;
    rx->DropUntilFe = FALSE;
    InterlockedExchange(&rx->NotificationArmed, 0);

    RtlZeroMemory(tqp->RxDesc, (SIZE_T)rx->DescCount * sizeof(A222PacketDesc));
    KeMemoryBarrier();

    A222WriteReg(adapter, tqpOffset + A222_TQP_RX_RING_BASEADDR_REG_L, tqp->RxDescAddr.LowPart);
    A222WriteReg(adapter, tqpOffset + A222_TQP_RX_RING_BASEADDR_REG_H, (ULONG)tqp->RxDescAddr.HighPart);
    A222WriteReg(adapter, tqpOffset + A222_TQP_RX_RING_BD_NUM_REG, (ULONG)(rx->DescCount / 8u - 1u));
    A222WriteReg(adapter, tqpOffset + A222_TQP_RX_RING_BD_LEN_REG, A222_BD_SIZE_2048_TYPE);
    // Do NOT write RX_RING_HEAD_REG at init: after TQP reset, HW sets FBDNUM = BD_NUM.

    A222EnsureVectorBound(adapter, rx->TqpId);

    // Enable MAC here at PASSIVE_LEVEL before RING_EN_REG = 1 (no DMA occurs until RING_EN_REG = 1).
    NTSTATUS status = A222SetMacMode(adapter, TRUE);
    if (!NT_SUCCESS(status)) {
        A222LogError("EvtRxQueueStart: A222SetMacMode(TRUE) failed: 0x%08lx\n", status);
        TraceError(
            TraceLoggingPointer(adapter, "Adapter"),
            TraceLoggingString("A222SetMacMode(TRUE) failed", "Error"),
            TraceLoggingNTStatus(status, "Status")
        );
    }

    USHORT txDescCount = A222ComputeTxDescCount(adapter);
    KeAcquireSpinLock(&adapter->RingStateLock, &oldIrql);
    if (!tqp->TxStarted && !tqp->RingEnabled && txDescCount >= A222_MIN_TQP_DESC_NUM) {
        A222ProgramTxRingRegs(adapter, rx->TqpId, txDescCount);
        tqp->TxDescCount = txDescCount;
    }
    tqp->RxDescCount = rx->DescCount;
    tqp->RxStarted = TRUE;
    if (rx->TqpId == 0u) {
        adapter->RxQueue0 = rx;
    }
    KeReleaseSpinLock(&adapter->RingStateLock, oldIrql);

    A222LogInfo(
        "RX queue %u started: descCount=%u rxPa=0x%016llx\n",
        rx->TqpId,
        rx->DescCount,
        (unsigned long long)tqp->RxDescAddr.QuadPart
    );
}

_Use_decl_annotations_
static VOID EvtRxQueueAdvance(
    NETPACKETQUEUE queue
) {
    A222_RX_QUEUE *rx = A222GetRxQueueContext(queue);
    A222_ADAPTER *adapter = rx->Adapter;
    A222TQP *tqp = &adapter->TQPs[rx->TqpId];
    ULONG tqpOffset = A222TqpRegOffset(rx->TqpId);
    NET_RING *pr = NetRingCollectionGetPacketRing(rx->Rings);
    NET_RING *fr = NetRingCollectionGetFragmentRing(rx->Rings);

    if (adapter->ConfRegBase == NULL) {
        return;
    }

    // Case 1: Initial prime — populate all rx->DescCount BDs before enabling RING_EN_REG = 1.
    if (!rx->Primed) {
        UINT32 avail = NetRingGetRangeCount(fr, fr->NextIndex, fr->EndIndex);
        if (avail < (UINT32)rx->DescCount) {
            return;
        }

        for (USHORT i = 0u; i < rx->DescCount; i++) {
            UINT32 fIdx = fr->NextIndex;
            NET_FRAGMENT_LOGICAL_ADDRESS *la =
                NetExtensionGetFragmentLogicalAddress(&rx->LogicalAddressExt, fIdx);
            A222PacketDesc *d = &tqp->RxDesc[i];
            d->addr = la->LogicalAddress;
            d->rx.BDBaseInfo = 0u;
            fr->NextIndex = NetRingIncrementIndex(fr, fIdx);
        }

        rx->NextToUse = 0u;
        rx->NextToClean = 0u;
        rx->PostedCount = rx->DescCount;
        rx->Primed = TRUE;

        KeMemoryBarrier();

        // Do NOT write RX_RING_HEAD_REG on initial prime: HW already initialized FBDNUM = rx->DescCount.
        KIRQL oldIrql;
        ULONG deferredTx = 0u;
        KeAcquireSpinLock(&adapter->RingStateLock, &oldIrql);
        ULONG en = A222ReadReg(adapter, tqpOffset + A222_RING_EN_REG);
        A222WriteReg(adapter, tqpOffset + A222_RING_EN_REG, en | 1u);
        tqp->RingEnabled = TRUE;
        if (tqp->DeferredTxDoorbell > 0u) {
            deferredTx = tqp->DeferredTxDoorbell;
            A222WriteReg(adapter, tqpOffset + A222_TQP_TX_RING_TAIL_REG, deferredTx);
            tqp->DeferredTxDoorbell = 0u;
        }
        KeReleaseSpinLock(&adapter->RingStateLock, oldIrql);

        A222SetDataVectorMask(adapter, A222_DATA_VECTOR_ID, TRUE);

        A222LogInfo(
            "RX queue %u primed (%u BDs) & TQP ring enabled (deferredTx=%lu)\n",
            rx->TqpId,
            rx->DescCount,
            deferredTx
        );
        return;
    }

    // Case 2: Steady-state drain — deliver completed RX BDs to NetAdapterCx.
    while (rx->PostedCount > 0u &&
           pr->BeginIndex != pr->EndIndex &&
           fr->BeginIndex != fr->NextIndex) {
        A222PacketDesc *d = &tqp->RxDesc[rx->NextToClean];
        ULONG bdInfo = ReadULongNoFence(&d->rx.BDBaseInfo);
        if (!hns3_rx_bd_is_valid(bdInfo)) {
            break;
        }

        // ARM64 DMA ordering: barrier after observing VLD==1 before reading DMA-written fields.
        KeMemoryBarrier();

        ULONG l234 = ReadULongNoFence(&d->rx.l234Info);
        USHORT pktLen = ReadUShortNoFence(&d->rx.pktLen);
        BOOLEAN fe = hns3_rx_bd_is_fe(bdInfo) ? TRUE : FALSE;

        UINT32 fIdx = fr->BeginIndex;
        NET_FRAGMENT *frag = NetRingGetFragmentAtIndex(fr, fIdx);
        NET_PACKET *pkt = NetRingGetPacketAtIndex(pr, pr->BeginIndex);

        RtlZeroMemory(pkt, sizeof(*pkt));
        pkt->FragmentIndex = fIdx;
        pkt->FragmentCount = 1u;

        USHORT maxLen = (frag->Capacity < A222_RX_BUF_MAX_LEN)
            ? (USHORT)frag->Capacity
            : (USHORT)A222_RX_BUF_MAX_LEN;

        if (!rx->DropUntilFe && fe && !hns3_rx_bd_has_error(l234, pktLen, maxLen)) {
            frag->ValidLength = pktLen;
            frag->Offset = 0u;
            pkt->Ignore = 0u;
        } else {
            frag->ValidLength = 0u;
            frag->Offset = 0u;
            pkt->Ignore = 1u;
            rx->DropUntilFe = fe ? FALSE : TRUE;
        }

        fr->BeginIndex = NetRingIncrementIndex(fr, fIdx);
        pr->BeginIndex = NetRingIncrementIndex(pr, pr->BeginIndex);
        rx->NextToClean = hns3_ring_advance(rx->NextToClean, 1u, rx->DescCount);
        rx->PostedCount--;
    }

    // Case 3: Steady-state refill — post fresh fragments & ring incremental RX_RING_HEAD_REG.
    ULONG refilled = 0u;
    while (rx->PostedCount < rx->DescCount && fr->NextIndex != fr->EndIndex) {
        UINT32 fIdx = fr->NextIndex;
        NET_FRAGMENT_LOGICAL_ADDRESS *la =
            NetExtensionGetFragmentLogicalAddress(&rx->LogicalAddressExt, fIdx);
        A222PacketDesc *d = &tqp->RxDesc[rx->NextToUse];
        d->addr = la->LogicalAddress;
        d->rx.BDBaseInfo = 0u;

        rx->NextToUse = hns3_ring_advance(rx->NextToUse, 1u, rx->DescCount);
        fr->NextIndex = NetRingIncrementIndex(fr, fIdx);
        rx->PostedCount++;
        refilled++;
    }

    if (refilled > 0u) {
        KeMemoryBarrier();
        // HNS3 RX_RING_HEAD_REG takes the incremental count of newly refilled RX BDs.
        A222WriteReg(adapter, tqpOffset + A222_TQP_RX_RING_HEAD_REG, refilled);
    }
}

_Use_decl_annotations_
static VOID EvtRxQueueSetNotificationEnabled(
    NETPACKETQUEUE queue,
    BOOLEAN notificationEnabled
) {
    A222_RX_QUEUE *rx = A222GetRxQueueContext(queue);

    InterlockedExchange(&rx->NotificationArmed, notificationEnabled ? 1 : 0);
    if (notificationEnabled) {
        A222_ADAPTER *adapter = rx->Adapter;
        A222SetDataVectorMask(adapter, A222_DATA_VECTOR_ID, TRUE);
        KeMemoryBarrier();

        // Re-check RX descriptor after unmasking to close shared-vector lost-IRQ race.
        if (rx->Primed && rx->PostedCount > 0u && adapter->TQPs != NULL) {
            A222TQP *tqp = &adapter->TQPs[rx->TqpId];
            ULONG bdInfo = ReadULongNoFence(&tqp->RxDesc[rx->NextToClean].rx.BDBaseInfo);
            if (hns3_rx_bd_is_valid(bdInfo)) {
                A222RxQueueNotify(rx);
            }
        }
    }
}

_Use_decl_annotations_
static VOID EvtRxQueueCancel(
    NETPACKETQUEUE queue
) {
    A222_RX_QUEUE *rx = A222GetRxQueueContext(queue);
    NET_RING *pr = NetRingCollectionGetPacketRing(rx->Rings);
    NET_RING *fr = NetRingCollectionGetFragmentRing(rx->Rings);

    TraceEntry(
        TraceLoggingPointer(rx->Adapter, "Adapter"),
        TraceLoggingUInt16(rx->TqpId, "TqpId")
    );

    InterlockedExchange(&rx->NotificationArmed, 0);

    // Stop HW DMA before returning posted RX buffers to NetAdapterCx.
    A222DisableSharedTqpRing(rx->Adapter, rx->TqpId);

    // Mark all remaining packet slots as ignored and return all fragments.
    while (pr->BeginIndex != pr->EndIndex) {
        NET_PACKET *pkt = NetRingGetPacketAtIndex(pr, pr->BeginIndex);
        RtlZeroMemory(pkt, sizeof(*pkt));
        pkt->Ignore = 1u;
        pkt->FragmentCount = 0u;
        pr->BeginIndex = NetRingIncrementIndex(pr, pr->BeginIndex);
    }
    pr->NextIndex = pr->EndIndex;
    fr->BeginIndex = fr->EndIndex;
    fr->NextIndex = fr->EndIndex;

    rx->PostedCount = 0u;
    rx->Primed = FALSE;
    rx->DropUntilFe = FALSE;
}

_Use_decl_annotations_
static VOID EvtRxQueueStop(
    NETPACKETQUEUE queue
) {
    A222_RX_QUEUE *rx = A222GetRxQueueContext(queue);
    A222_ADAPTER *adapter = rx->Adapter;
    A222TQP *tqp = &adapter->TQPs[rx->TqpId];
    ULONG tqpOffset = A222TqpRegOffset(rx->TqpId);
    KIRQL oldIrql;
    BOOLEAN txStillStarted;

    TraceEntry(
        TraceLoggingPointer(adapter, "Adapter"),
        TraceLoggingUInt16(rx->TqpId, "TqpId")
    );

    InterlockedExchange(&rx->NotificationArmed, 0);

    KeAcquireSpinLock(&adapter->RingStateLock, &oldIrql);
    if (adapter->ConfRegBase != NULL) {
        ULONG en = A222ReadReg(adapter, tqpOffset + A222_RING_EN_REG);
        if ((en & 1u) != 0u) {
            A222WriteReg(adapter, tqpOffset + A222_RING_EN_REG, en & ~1u);
            (VOID)A222ReadReg(adapter, tqpOffset + A222_RING_EN_REG);
        }
    }
    tqp->RingEnabled = FALSE;
    tqp->RxStarted = FALSE;
    tqp->DeferredTxDoorbell = 0u;
    if (rx->TqpId == 0u && adapter->RxQueue0 == rx) {
        adapter->RxQueue0 = NULL;
    }
    txStillStarted = tqp->TxStarted;
    KeReleaseSpinLock(&adapter->RingStateLock, oldIrql);

    A222SetDataVectorMask(adapter, A222_DATA_VECTOR_ID, FALSE);
    KeFlushQueuedDpcs();

    rx->NextToUse = 0u;
    rx->NextToClean = 0u;
    rx->PostedCount = 0u;
    rx->Primed = FALSE;
    rx->DropUntilFe = FALSE;

    if (!txStillStarted) {
        NTSTATUS status = A222SetMacMode(adapter, FALSE);
        if (!NT_SUCCESS(status)) {
            A222LogError("EvtRxQueueStop: A222SetMacMode(FALSE) failed: 0x%08lx\n", status);
        }
        A222FinalizeTqpTeardown(adapter, rx->TqpId);
    }

    A222LogInfo("RX queue %u stopped (txStillStarted=%u)\n",
        rx->TqpId, txStillStarted ? 1u : 0u);
}

_Use_decl_annotations_
static VOID EvtRxQueueCleanup(
    WDFOBJECT object
) {
    NETPACKETQUEUE queue = (NETPACKETQUEUE)object;
    A222_RX_QUEUE *rx = A222GetRxQueueContext(queue);

    if (rx->Adapter != NULL && rx->TqpId == 0u) {
        KIRQL oldIrql;
        KeAcquireSpinLock(&rx->Adapter->RingStateLock, &oldIrql);
        if (rx->Adapter->RxQueue0 == rx) {
            rx->Adapter->RxQueue0 = NULL;
        }
        KeReleaseSpinLock(&rx->Adapter->RingStateLock, oldIrql);
    }
}

/* ============================================================================
 * DPC Notification Helpers
 * ============================================================================ */

_Use_decl_annotations_
VOID A222TxQueueNotify(
    A222_TX_QUEUE *txQueue
) {
    if (txQueue != NULL && InterlockedExchange(&txQueue->NotificationArmed, 0) != 0) {
        NetTxQueueNotifyMoreCompletedPacketsAvailable(txQueue->Queue);
    }
}

_Use_decl_annotations_
VOID A222RxQueueNotify(
    A222_RX_QUEUE *rxQueue
) {
    if (rxQueue != NULL && InterlockedExchange(&rxQueue->NotificationArmed, 0) != 0) {
        NetRxQueueNotifyMoreReceivedPacketsAvailable(rxQueue->Queue);
    }
}
