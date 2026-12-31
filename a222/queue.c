#include "precomp.h"

#include "a222_magics.h"
#include "adapter.h"
#include "command.h"
#include "device.h"
#include "a222_proto.h"
#include "dim.h"
#include "hw_init.h"
#include "interrupt.h"
#include "queue.h"
#include "ring.h"
#include "trace.h"

#define A222_MIN_TQP_DESC_NUM      72u
#define A222_MAX_RX_DESC_NUM       1024u
#define A222_TX_PAD_BUF_SIZE       128u
#define A222_TX_BOUNCE_SLOTS       4u
#define A222_TX_BOUNCE_BUF_SIZE    65536u
#define A222_TX_NO_BOUNCE_SLOT     0xFFu
#define A222_QUEUE_POOL_TAG        'Q22A'
#define A222_RX_POOL_TAG           'P22A'
#define A222_RX_CHUNK_BYTES        65536u

C_ASSERT(NetPacketRxChecksumEvaluationNotChecked == A222_CSUM_EVAL_NOT_CHECKED);
C_ASSERT(NetPacketRxChecksumEvaluationValid == A222_CSUM_EVAL_VALID);
C_ASSERT(NetPacketRxChecksumEvaluationInvalid == A222_CSUM_EVAL_INVALID);
C_ASSERT(NetPacketHashProtocolTypeNone == A222_RSS_PROTO_NONE);
C_ASSERT(NetPacketHashProtocolTypeIPv4 == A222_RSS_PROTO_IPV4);
C_ASSERT(NetPacketHashProtocolTypeIPv4Options == A222_RSS_PROTO_IPV4_OPTIONS);
C_ASSERT(NetPacketHashProtocolTypeIPv6 == A222_RSS_PROTO_IPV6);
C_ASSERT(NetPacketHashProtocolTypeIPv6Extensions == A222_RSS_PROTO_IPV6_EXT);
C_ASSERT(NetPacketHashProtocolTypeTcp == A222_RSS_PROTO_TCP);
C_ASSERT(NetPacketHashProtocolTypeUdp == A222_RSS_PROTO_UDP);
C_ASSERT(NetPacketTxIeee8021qActionFlagPriorityRequired == A222_TX_VLAN_FLAG_PRIORITY);
C_ASSERT(NetPacketTxIeee8021qActionFlagVlanRequired == A222_TX_VLAN_FLAG_VLAN);
C_ASSERT(A222_TX_PAD_BUF_SIZE >= A222_MIN_TUN_TX_LEN);

struct _A222_TX_QUEUE
{
    A222_ADAPTER *Adapter;
    NETPACKETQUEUE Queue;
    const NET_RING_COLLECTION *Rings;
    NET_EXTENSION LogicalAddressExt;
    NET_EXTENSION ChecksumExt;
    NET_EXTENSION VirtualAddressExt;
    NET_EXTENSION GsoExt;
    NET_EXTENSION Ieee8021QExt;

    WDFCOMMONBUFFER PadBuffer;
    PHYSICAL_ADDRESS PadBufferPa;

    WDFCOMMONBUFFER BounceBuffers[A222_TX_BOUNCE_SLOTS];
    PUCHAR BounceVa[A222_TX_BOUNCE_SLOTS];
    PHYSICAL_ADDRESS BouncePa[A222_TX_BOUNCE_SLOTS];
    UCHAR *PacketBounceSlot;
    ULONG BounceInUseMask;

    USHORT *PacketBdCounts;
    ULONG PacketRingSize;

    USHORT TqpId;
    USHORT DescCount;
    USHORT NextToUse;
    USHORT NextToClean;
    BOOLEAN Started;

    ULONG64 TxPackets;
    ULONG64 TxBytes;

    volatile LONG NotificationArmed;
};

typedef struct _A222_RX_BUFFER_POOL A222_RX_BUFFER_POOL;

typedef struct DECLSPEC_ALIGN(MEMORY_ALLOCATION_ALIGNMENT) _A222_RX_BUFFER
{
    SLIST_ENTRY ListEntry;
    A222_RX_BUFFER_POOL *Pool;
    PUCHAR Va;
    PHYSICAL_ADDRESS Pa;
    ULONG64 Reserved;
} A222_RX_BUFFER;

C_ASSERT((sizeof(A222_RX_BUFFER) % MEMORY_ALLOCATION_ALIGNMENT) == 0);

struct DECLSPEC_ALIGN(MEMORY_ALLOCATION_ALIGNMENT) _A222_RX_BUFFER_POOL
{
    SLIST_HEADER FreeList;
    LIST_ENTRY PoolLink;
    A222_ADAPTER *Adapter;
    PDMA_ADAPTER DmaAdapter;
    PVOID *ChunkVa;
    PHYSICAL_ADDRESS *ChunkPa;
    A222_RX_BUFFER *Buffers;
    ULONG ChunkCount;
    ULONG ChunkBytes;
    ULONG TotalBuffers;
    USHORT RxBufSize;
    USHORT TqpId;
    volatile LONG RefCount;
    volatile LONG Retired;
    volatile LONG RefillNeeded;
};

struct _A222_RX_QUEUE
{
    A222_ADAPTER *Adapter;
    NETPACKETQUEUE Queue;
    const NET_RING_COLLECTION *Rings;
    NET_EXTENSION VirtualAddressExt;
    NET_EXTENSION ReturnContextExt;
    NET_EXTENSION ChecksumExt;
    NET_EXTENSION HashExt;
    NET_EXTENSION Ieee8021QExt;
    NET_EXTENSION RscExt;

    A222_RX_BUFFER_POOL *BufferPool;
    A222_RX_BUFFER **PostedBufs;

    USHORT TqpId;
    USHORT DescCount;
    USHORT NextToUse;
    USHORT NextToClean;
    USHORT PostedCount;
    USHORT RxBufSize;
    ULONG RxBdLenType;
    BOOLEAN Primed;
    BOOLEAN DropUntilFe;
    BOOLEAN Started;

    ULONG64 RxPackets;
    ULONG64 RxBytes;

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

static inline ULONG A222TqpVectorId(
    _In_ USHORT tqpId
) {
    return (ULONG)tqpId + 1u;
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

// Park RX ring onto DummyRxSinkPa across the entire allocated RX descriptor ring
// so re-enabling shared RING_EN_REG for an active peer TX queue after RX teardown
// can never DMA into returned OS pages regardless of HW RX_RING_TAIL.
static VOID A222ProgramRxRingParked(
    _In_ A222_ADAPTER *adapter,
    _In_ USHORT tqpId
) {
    A222TQP *tqp = &adapter->TQPs[tqpId];
    USHORT totalDescs = adapter->Config.TQPDescNum;

    for (USHORT i = 0u; i < totalDescs; i++) {
        tqp->RxDesc[i].addr = (UINT64)adapter->DummyRxSinkPa.QuadPart;
        tqp->RxDesc[i].rx.bdBaseInfo = 0u;
    }
    KeMemoryBarrier();

    // Do NOT shrink RX_RING_BD_NUM_REG or advance RX_RING_HEAD_REG while skipping
    // 0x0B22: HW's existing RX_RING_TAIL stays in-bounds, every slot points safely
    // to DummyRxSinkPa, and FBDNUM naturally drains to 0 without further RX DMA.
    tqp->RxParked = TRUE;
}

static VOID A222EnsureVectorBound(
    _In_ A222_ADAPTER *adapter,
    _In_ USHORT tqpId
) {
    A222TQP *tqp = &adapter->TQPs[tqpId];
    if (tqp->VectorBound) {
        return;
    }

    ULONG vecId = A222TqpVectorId(tqpId);
    A222ConfigureDataVector(adapter, vecId);

    NTSTATUS status = BindRingToVectorSync(adapter, (USHORT)vecId, tqpId, TRUE);
    if (!NT_SUCCESS(status)) {
        A222LogError(
            "BindRingToVectorSync(bind, vec=%lu, tqp=%u) failed: 0x%08lx\n",
            vecId,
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
    _In_ USHORT tqpId,
    _In_ BOOLEAN clearDeferredTx
) {
    if (adapter == NULL || adapter->TQPs == NULL || tqpId >= adapter->TQPNum) {
        return;
    }

    A222TQP *tqp = &adapter->TQPs[tqpId];
    ULONG tqpOffset = A222TqpRegOffset(tqpId);
    KIRQL oldIrql;

    KeAcquireSpinLock(&tqp->Lock, &oldIrql);
    if (adapter->ConfRegBase != NULL) {
        ULONG en = A222ReadReg(adapter, tqpOffset + A222_RING_EN_REG);
        if ((en & 1u) != 0u) {
            A222WriteReg(adapter, tqpOffset + A222_RING_EN_REG, en & ~1u);
            (VOID)A222ReadReg(adapter, tqpOffset + A222_RING_EN_REG);
        }
    }
    tqp->RingEnabled = FALSE;
    if (clearDeferredTx || !tqp->TxStarted) {
        tqp->DeferredTxDoorbell = 0u;
    }
    KeReleaseSpinLock(&tqp->Lock, oldIrql);

    A222SetDataVectorMask(adapter, A222TqpVectorId(tqpId), FALSE);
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

    tqp->HwTxNextToUse = 0u;
    tqp->RxParked = FALSE;

    if (tqp->VectorBound) {
        ULONG vecId = A222TqpVectorId(tqpId);
        status = BindRingToVectorSync(adapter, (USHORT)vecId, tqpId, FALSE);
        if (!NT_SUCCESS(status)) {
            A222LogError(
                "BindRingToVectorSync(unbind, vec=%lu, tqp=%u) failed: 0x%08lx\n",
                vecId,
                tqpId,
                status
            );
        }
        tqp->VectorBound = FALSE;
    }
}

/* ============================================================================
 * SG Packet Helpers (TX Checksum V2 UDP Erratum)
 * ============================================================================ */

static BOOLEAN A222ReadPacketBytes(
    _In_ NET_RING *fr,
    _In_ UINT32 fragIndex,
    _In_ USHORT fragCount,
    _In_ const NET_EXTENSION *vaExt,
    _In_ ULONG byteOffset,
    _Out_writes_bytes_(outLen) UCHAR *outBuf,
    _In_ ULONG outLen
) {
    if (!vaExt->Enabled || outLen == 0u) {
        return FALSE;
    }

    ULONG curPos = 0u;
    ULONG copied = 0u;

    for (USHORT k = 0u; k < fragCount && copied < outLen; k++) {
        UINT32 fIdx = NetRingAdvanceIndex(fr, fragIndex, (INT32)k);
        const NET_FRAGMENT *frag = NetRingGetFragmentAtIndex(fr, fIdx);
        ULONG fragLen = (ULONG)frag->ValidLength;
        if (fragLen == 0u) {
            continue;
        }

        ULONG fragEnd = curPos + fragLen;
        ULONG wantPos = byteOffset + copied;
        if (fragEnd > wantPos) {
            ULONG inFragOff = wantPos - curPos;
            ULONG avail = fragLen - inFragOff;
            ULONG remain = outLen - copied;
            ULONG take = (avail < remain) ? avail : remain;

            const NET_FRAGMENT_VIRTUAL_ADDRESS *fva =
                NetExtensionGetFragmentVirtualAddress(vaExt, fIdx);
            if (fva == NULL || fva->VirtualAddress == NULL) {
                return FALSE;
            }
            const UCHAR *va = (const UCHAR *)fva->VirtualAddress + frag->Offset;
            RtlCopyMemory(outBuf + copied, va + inFragOff, take);
            copied += take;
        }
        curPos = fragEnd;
    }

    return (copied == outLen) ? TRUE : FALSE;
}

static BOOLEAN A222WritePacketU16(
    _In_ NET_RING *fr,
    _In_ UINT32 fragIndex,
    _In_ USHORT fragCount,
    _In_ const NET_EXTENSION *vaExt,
    _In_ ULONG byteOffset,
    _In_ USHORT valHostBe
) {
    if (!vaExt->Enabled) {
        return FALSE;
    }

    UCHAR bytes[2];
    bytes[0] = (UCHAR)((valHostBe >> 8) & 0xFFu);
    bytes[1] = (UCHAR)(valHostBe & 0xFFu);

    ULONG curPos = 0u;
    ULONG written = 0u;

    for (USHORT k = 0u; k < fragCount && written < 2u; k++) {
        UINT32 fIdx = NetRingAdvanceIndex(fr, fragIndex, (INT32)k);
        const NET_FRAGMENT *frag = NetRingGetFragmentAtIndex(fr, fIdx);
        ULONG fragLen = (ULONG)frag->ValidLength;
        if (fragLen == 0u) {
            continue;
        }

        ULONG fragEnd = curPos + fragLen;
        ULONG wantPos = byteOffset + written;
        if (fragEnd > wantPos) {
            ULONG inFragOff = wantPos - curPos;
            ULONG avail = fragLen - inFragOff;
            ULONG remain = 2u - written;
            ULONG take = (avail < remain) ? avail : remain;

            NET_FRAGMENT_VIRTUAL_ADDRESS *fva =
                NetExtensionGetFragmentVirtualAddress(vaExt, fIdx);
            if (fva == NULL || fva->VirtualAddress == NULL) {
                return FALSE;
            }
            UCHAR *va = (UCHAR *)fva->VirtualAddress + frag->Offset;
            RtlCopyMemory(va + inFragOff, bytes + written, take);
            written += take;
        }
        curPos = fragEnd;
    }

    return (written == 2u) ? TRUE : FALSE;
}

static BOOLEAN A222SwCompleteUdpChecksum(
    _In_ NET_RING *fr,
    _In_ UINT32 fragIndex,
    _In_ USHORT fragCount,
    _In_ const NET_EXTENSION *vaExt,
    _In_ ULONG l4Offset,
    _In_ ULONG totalLen
) {
    if (!vaExt->Enabled || l4Offset + 8u > totalLen) {
        return FALSE;
    }

    ULONG csumEnd = totalLen;
    UCHAR udpLenBytes[2];
    if (A222ReadPacketBytes(fr, fragIndex, fragCount, vaExt, l4Offset + 4u, udpLenBytes, 2u)) {
        ULONG hdrUdpLen = ((ULONG)udpLenBytes[0] << 8) | (ULONG)udpLenBytes[1];
        if (hdrUdpLen >= 8u && l4Offset + hdrUdpLen <= totalLen) {
            csumEnd = l4Offset + hdrUdpLen;
        }
    }

    ULONG udpBytes = csumEnd - l4Offset;
    ULONG sum = 0u;
    ULONG curPos = 0u;
    ULONG processed = 0u;

    for (USHORT k = 0u; k < fragCount && processed < udpBytes; k++) {
        UINT32 fIdx = NetRingAdvanceIndex(fr, fragIndex, (INT32)k);
        const NET_FRAGMENT *frag = NetRingGetFragmentAtIndex(fr, fIdx);
        ULONG fragLen = (ULONG)frag->ValidLength;
        if (fragLen == 0u) {
            continue;
        }

        ULONG fragEnd = curPos + fragLen;
        ULONG wantPos = l4Offset + processed;
        if (fragEnd > wantPos) {
            ULONG inFragOff = wantPos - curPos;
            ULONG avail = fragLen - inFragOff;
            ULONG remain = udpBytes - processed;
            ULONG take = (avail < remain) ? avail : remain;

            const NET_FRAGMENT_VIRTUAL_ADDRESS *fva =
                NetExtensionGetFragmentVirtualAddress(vaExt, fIdx);
            if (fva == NULL || fva->VirtualAddress == NULL) {
                return FALSE;
            }
            const UCHAR *va = (const UCHAR *)fva->VirtualAddress + frag->Offset + inFragOff;
            A222Bool oddStart = ((processed & 1u) != 0u) ? A222_TRUE : A222_FALSE;
            sum = A222CsumAddBytes(sum, va, take, oddStart);
            processed += take;
        }
        curPos = fragEnd;
    }

    if (processed != udpBytes) {
        return FALSE;
    }

    USHORT csum = A222CsumFoldUdp(sum);
    return A222WritePacketU16(fr, fragIndex, fragCount, vaExt, l4Offset + 6u, csum);
}

static inline VOID A222ApplyTxVlanToDesc(
    _Inout_ A222PacketDesc *d,
    _In_ BOOLEAN insertVlan,
    _In_ USHORT txVlanTci,
    _In_ BOOLEAN inlineHasVlan
) {
    if (!insertVlan) {
        return;
    }

    if (inlineHasVlan) {
        d->tx.outerVLANTag = txVlanTci;
        d->tx.olTypeVLANLenMSec |= A222_TXD_OVLAN_BIT;
    } else {
        d->tx.vlanTag = txVlanTci;
        d->tx.typeCSVLANTSOLen |= A222_TXD_VLAN_BIT;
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

    if (adapter == NULL || adapter->TQPs == NULL ||
        queueId >= adapter->ActiveQueueCount ||
        queueId >= adapter->TQPNum ||
        queueId >= A222_MAX_QUEUES) {
        status = STATUS_INVALID_PARAMETER;
        A222LogError(
            "A222CreateTxQueue: invalid queueId=%lu (ActiveQ=%u TQPNum=%u)\n",
            queueId,
            adapter != NULL ? adapter->ActiveQueueCount : 0u,
            adapter != NULL ? adapter->TQPNum : 0u
        );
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

    NET_EXTENSION_QUERY_INIT(
        &extQuery,
        NET_PACKET_EXTENSION_CHECKSUM_NAME,
        NET_PACKET_EXTENSION_CHECKSUM_VERSION_1,
        NetExtensionTypePacket
    );
    NetTxQueueGetExtension(queue, &extQuery, &tx->ChecksumExt);

    NET_EXTENSION_QUERY_INIT(
        &extQuery,
        NET_FRAGMENT_EXTENSION_VIRTUAL_ADDRESS_NAME,
        NET_FRAGMENT_EXTENSION_VIRTUAL_ADDRESS_VERSION_1,
        NetExtensionTypeFragment
    );
    NetTxQueueGetExtension(queue, &extQuery, &tx->VirtualAddressExt);

    NET_EXTENSION_QUERY_INIT(
        &extQuery,
        NET_PACKET_EXTENSION_GSO_NAME,
        NET_PACKET_EXTENSION_GSO_VERSION_1,
        NetExtensionTypePacket
    );
    NetTxQueueGetExtension(queue, &extQuery, &tx->GsoExt);

    NET_EXTENSION_QUERY_INIT(
        &extQuery,
        NET_PACKET_EXTENSION_IEEE8021Q_NAME,
        NET_PACKET_EXTENSION_IEEE8021Q_VERSION_1,
        NetExtensionTypePacket
    );
    NetTxQueueGetExtension(queue, &extQuery, &tx->Ieee8021QExt);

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

    WDFMEMORY bounceSlotMem = NULL;
    SIZE_T bounceSlotBytes = (SIZE_T)tx->PacketRingSize * sizeof(UCHAR);
    status = WdfMemoryCreate(
        &memAttr,
        NonPagedPoolNx,
        A222_QUEUE_POOL_TAG,
        bounceSlotBytes,
        &bounceSlotMem,
        (PVOID *)&tx->PacketBounceSlot
    );
    if (!NT_SUCCESS(status)) {
        A222LogError("WdfMemoryCreate for TxPacketBounceSlot failed: 0x%08lx\n", status);
        goto out;
    }
    RtlFillMemory(tx->PacketBounceSlot, bounceSlotBytes, A222_TX_NO_BOUNCE_SLOT);
    tx->BounceInUseMask = 0u;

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

    for (ULONG s = 0u; s < A222_TX_BOUNCE_SLOTS; s++) {
        status = WdfCommonBufferCreate(
            adapter->DmaEnabler,
            A222_TX_BOUNCE_BUF_SIZE,
            WDF_NO_OBJECT_ATTRIBUTES,
            &tx->BounceBuffers[s]
        );
        if (!NT_SUCCESS(status)) {
            A222LogError(
                "WdfCommonBufferCreate for TX bounce slot %lu failed: 0x%08lx\n",
                s,
                status
            );
            goto out;
        }
        tx->BounceVa[s] = (PUCHAR)WdfCommonBufferGetAlignedVirtualAddress(tx->BounceBuffers[s]);
        tx->BouncePa[s] = WdfCommonBufferGetAlignedLogicalAddress(tx->BounceBuffers[s]);
    }

    {
        KIRQL oldIrql;
        KeAcquireSpinLock(&adapter->RingStateLock, &oldIrql);
        adapter->TxQueues[tx->TqpId] = tx;
        KeReleaseSpinLock(&adapter->RingStateLock, oldIrql);
    }

    A222LogInfo(
        "Created TX queue %u: descCount=%u pktRing=%lu fragRing=%u padPa=0x%016llx csumExt=%u vaExt=%u gsoExt=%u vlanExt=%u\n",
        tx->TqpId,
        tx->DescCount,
        tx->PacketRingSize,
        NetRingCollectionGetFragmentRing(tx->Rings)->NumberOfElements,
        (unsigned long long)tx->PadBufferPa.QuadPart,
        tx->ChecksumExt.Enabled ? 1u : 0u,
        tx->VirtualAddressExt.Enabled ? 1u : 0u,
        tx->GsoExt.Enabled ? 1u : 0u,
        tx->Ieee8021QExt.Enabled ? 1u : 0u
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
    RtlFillMemory(tx->PacketBounceSlot, (SIZE_T)tx->PacketRingSize * sizeof(UCHAR), A222_TX_NO_BOUNCE_SLOT);
    tx->BounceInUseMask = 0u;
    InterlockedExchange(&tx->NotificationArmed, 0);

    KeWaitForSingleObject(&adapter->MacStateLock, Executive, KernelMode, FALSE, NULL);

    A222EnsureVectorBound(adapter, tx->TqpId);

    if (!tx->Started) {
        tx->Started = TRUE;
        if (adapter->ActiveQueueStartCount == 0u || !adapter->MacEnabled) {
            NTSTATUS macStatus = A222SetMacMode(adapter, TRUE);
            if (!NT_SUCCESS(macStatus)) {
                A222LogError("EvtTxQueueStart: A222SetMacMode(TRUE) failed: 0x%08lx\n", macStatus);
            }
        }
        adapter->ActiveQueueStartCount++;
    }

    KeAcquireSpinLock(&adapter->RingStateLock, &oldIrql);
    adapter->TxQueues[tx->TqpId] = tx;
    KeReleaseSpinLock(&adapter->RingStateLock, oldIrql);

    KeAcquireSpinLock(&tqp->Lock, &oldIrql);
    BOOLEAN ringAlreadyEnabled = tqp->RingEnabled;
    if (!ringAlreadyEnabled) {
        A222ProgramTxRingRegs(adapter, tx->TqpId, tx->DescCount);
        tqp->HwTxNextToUse = 0u;
    } else {
        // Peer RX queue is already running on this TQP (no 0x0B22 reset); resume
        // TX SW indices at hardware's current TX HEAD/TAIL.
        tx->NextToUse = tqp->HwTxNextToUse;
        tx->NextToClean = tqp->HwTxNextToUse;
    }
    tqp->TxDescCount = tx->DescCount;
    tqp->TxStarted = TRUE;
    tqp->DeferredTxDoorbell = 0u;
    KeReleaseSpinLock(&tqp->Lock, oldIrql);

    KeReleaseMutex(&adapter->MacStateLock, FALSE);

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
    if (adapter->ConfRegBase == NULL || adapter->TQPs == NULL) {
        return;
    }

    A222TQP *tqp = &adapter->TQPs[tx->TqpId];
    InterlockedIncrement(&tqp->PollInFlight);
    if (InterlockedCompareExchange(&adapter->SelftestActive, 0, 0) != 0) {
        InterlockedDecrement(&tqp->PollInFlight);
        return;
    }

    ULONG tqpOffset = A222TqpRegOffset(tx->TqpId);
    NET_RING *pr = NetRingCollectionGetPacketRing(tx->Rings);
    NET_RING *fr = NetRingCollectionGetFragmentRing(tx->Rings);

    // Step A: Reclaim completed packets by polling VLD (bit 8) == 0 on all BDs of each packet.
    if (pr->BeginIndex != pr->NextIndex) {
        KeMemoryBarrier();

        while (pr->BeginIndex != pr->NextIndex) {
            USHORT bdCount = tx->PacketBdCounts[pr->BeginIndex];
            BOOLEAN allDone = TRUE;
            USHORT bdIdx = tx->NextToClean;

            for (USHORT k = 0u; k < bdCount; k++) {
                USHORT flags = ReadUShortNoFence(&tqp->TxDesc[bdIdx].tx.txFlags);
                if (!A222TxBdIsDone(flags)) {
                    allDone = FALSE;
                    break;
                }
                bdIdx = A222RingAdvance(bdIdx, 1u, tx->DescCount);
            }

            if (!allDone) {
                break;
            }

            tx->NextToClean = bdIdx;
            tx->PacketBdCounts[pr->BeginIndex] = 0u;
            UCHAR bounceSlot = tx->PacketBounceSlot[pr->BeginIndex];
            if (bounceSlot < A222_TX_BOUNCE_SLOTS) {
                tx->BounceInUseMask &= ~(1u << bounceSlot);
                tx->PacketBounceSlot[pr->BeginIndex] = A222_TX_NO_BOUNCE_SLOT;
            }

            NET_PACKET *pkt = NetRingGetPacketAtIndex(pr, pr->BeginIndex);
            if (!pkt->Ignore && pkt->FragmentCount > 0u) {
                fr->BeginIndex = NetRingAdvanceIndex(fr, pkt->FragmentIndex, (INT32)pkt->FragmentCount);
            }
            pr->BeginIndex = NetRingIncrementIndex(pr, pr->BeginIndex);
        }
    }

    // Step B: Submit new packets into HW TX descriptors.
    ULONG submittedBds = 0u;
    ULONG64 txBatchPkts = 0u;
    ULONG64 txBatchBytes = 0u;
    while (pr->NextIndex != pr->EndIndex) {
        NET_PACKET *pkt = NetRingGetPacketAtIndex(pr, pr->NextIndex);

        if (pkt->Ignore || pkt->FragmentCount == 0u) {
            tx->PacketBdCounts[pr->NextIndex] = 0u;
            tx->PacketBounceSlot[pr->NextIndex] = A222_TX_NO_BOUNCE_SLOT;
            if (!pkt->Ignore && pkt->FragmentCount > 0u) {
                fr->NextIndex = NetRingAdvanceIndex(fr, pkt->FragmentIndex, (INT32)pkt->FragmentCount);
            }
            pr->NextIndex = NetRingIncrementIndex(pr, pr->NextIndex);
            continue;
        }

        ULONG totalLen = 0u;
        USHORT nonEmptyFrags = 0u;
        BOOLEAN anyOversizeFrag = FALSE;
        UINT32 fragLens[A222_MAX_TSO_BD_NUM];
        for (USHORT k = 0u; k < pkt->FragmentCount; k++) {
            UINT32 fIdx = NetRingAdvanceIndex(fr, pkt->FragmentIndex, (INT32)k);
            NET_FRAGMENT *frag = NetRingGetFragmentAtIndex(fr, fIdx);
            if (frag->ValidLength > 0u) {
                ULONG flen = (ULONG)frag->ValidLength;
                if (flen > A222_MAX_BD_SIZE) {
                    anyOversizeFrag = TRUE;
                }
                if (nonEmptyFrags < A222_MAX_TSO_BD_NUM) {
                    fragLens[nonEmptyFrags] = flen;
                }
                totalLen += flen;
                nonEmptyFrags++;
            }
        }

        if (totalLen == 0u || nonEmptyFrags == 0u) {
            tx->PacketBdCounts[pr->NextIndex] = 0u;
            tx->PacketBounceSlot[pr->NextIndex] = A222_TX_NO_BOUNCE_SLOT;
            fr->NextIndex = NetRingAdvanceIndex(fr, pkt->FragmentIndex, (INT32)pkt->FragmentCount);
            pr->NextIndex = NetRingIncrementIndex(pr, pr->NextIndex);
            continue;
        }

        BOOLEAN insertVlan = FALSE;
        USHORT txVlanTci = 0u;
        BOOLEAN inlineHasVlan = FALSE;
        {
            UINT8 txTagging = 0u;
            UINT8 txPcp = 0u;
            USHORT txVid = 0u;
            if (tx->Ieee8021QExt.Enabled) {
                const NET_PACKET_IEEE8021Q *pktVlan =
                    NetExtensionGetPacketIeee8021Q(&tx->Ieee8021QExt, pr->NextIndex);
                if (pktVlan != NULL) {
                    txTagging = (UINT8)pktVlan->TxTagging;
                    txPcp = (UINT8)pktVlan->PriorityCodePoint;
                    txVid = (USHORT)pktVlan->VlanIdentifier;
                }
            }

            ULONG vlanAction = A222TxVlanResolve(
                txTagging,
                txPcp,
                txVid,
                adapter->PriorityTaggingEnabled ? A222_TRUE : A222_FALSE,
                adapter->VlanTaggingEnabled ? A222_TRUE : A222_FALSE,
                adapter->StaticVlanId,
                &txVlanTci
            );
            if (vlanAction == A222_TX_VLAN_DROP) {
                A222LogError("TX queue %u: dropping packet with reserved VID=%u\n", tx->TqpId, txVid);
                tx->PacketBdCounts[pr->NextIndex] = 0u;
                tx->PacketBounceSlot[pr->NextIndex] = A222_TX_NO_BOUNCE_SLOT;
                fr->NextIndex = NetRingAdvanceIndex(fr, pkt->FragmentIndex, (INT32)pkt->FragmentCount);
                pr->NextIndex = NetRingIncrementIndex(pr, pr->NextIndex);
                continue;
            }
            if (vlanAction == A222_TX_VLAN_INSERT) {
                insertVlan = TRUE;
                if (totalLen >= 14u && tx->VirtualAddressExt.Enabled) {
                    UCHAR etype[2] = { 0u, 0u };
                    if (A222ReadPacketBytes(
                            fr,
                            pkt->FragmentIndex,
                            pkt->FragmentCount,
                            &tx->VirtualAddressExt,
                            12u,
                            etype,
                            2u) &&
                        etype[0] == 0x81u && etype[1] == 0x00u) {
                        inlineHasVlan = TRUE;
                    }
                }
            }
        }

        ULONG gsoMss = 0u;
        if (tx->GsoExt.Enabled && pkt->Layout.Layer4Type == NetPacketLayer4TypeTcp) {
            const NET_PACKET_GSO *pktGso =
                NetExtensionGetPacketGso(&tx->GsoExt, pr->NextIndex);
            if (pktGso != NULL) {
                gsoMss = pktGso->TCP.Mss;
            }
        }

        if (gsoMss > 0u) {
            // TSO (LSOv2 TCPv4/TCPv6) path.
            UINT8 l3Type = A222_TXD_L3T_NONE;
            if (NetPacketIsIpv4(pkt)) {
                l3Type = A222_TXD_L3T_IPV4;
            } else if (NetPacketIsIpv6(pkt)) {
                l3Type = A222_TXD_L3T_IPV6;
            }

            USHORT l2Len = (USHORT)pkt->Layout.Layer2HeaderLength;
            USHORT l3Len = (USHORT)pkt->Layout.Layer3HeaderLength;
            USHORT l4Len = (USHORT)pkt->Layout.Layer4HeaderLength;
            if (l4Len == 0u && tx->VirtualAddressExt.Enabled) {
                UCHAR tcpOffByte = 0u;
                ULONG l4Off = (ULONG)l2Len + (ULONG)l3Len;
                if (A222ReadPacketBytes(
                        fr,
                        pkt->FragmentIndex,
                        pkt->FragmentCount,
                        &tx->VirtualAddressExt,
                        l4Off + 12u,
                        &tcpOffByte,
                        1u)) {
                    USHORT doffBytes = (USHORT)(((tcpOffByte >> 4) & 0x0Fu) << 2);
                    if (doffBytes >= 20u) {
                        l4Len = doffBytes;
                    }
                }
            }

            UINT32 typeCsVlanTsoLen = 0u;
            UINT32 paylenField = 0u;
            USHORT mssField = 0u;
            if (!A222TxTsoEncode(
                    l3Type,
                    l2Len,
                    l3Len,
                    l4Len,
                    totalLen,
                    gsoMss,
                    &typeCsVlanTsoLen,
                    &paylenField,
                    &mssField)) {
                A222LogError(
                    "TX queue %u: invalid TSO packet (l3Type=%u l2=%u l3=%u l4=%u total=%lu mss=%lu)\n",
                    tx->TqpId,
                    l3Type,
                    l2Len,
                    l3Len,
                    l4Len,
                    totalLen,
                    gsoMss
                );
                tx->PacketBdCounts[pr->NextIndex] = 0u;
                tx->PacketBounceSlot[pr->NextIndex] = A222_TX_NO_BOUNCE_SLOT;
                fr->NextIndex = NetRingAdvanceIndex(fr, pkt->FragmentIndex, (INT32)pkt->FragmentCount);
                pr->NextIndex = NetRingIncrementIndex(pr, pr->NextIndex);
                continue;
            }

            ULONG hdrLen = (ULONG)l2Len + (ULONG)l3Len + (ULONG)l4Len;
            BOOLEAN needCoalesce = (
                nonEmptyFrags > A222_MAX_TSO_BD_NUM ||
                anyOversizeFrag ||
                A222TsoNeedsCoalesce(fragLens, (UINT32)nonEmptyFrags, hdrLen, gsoMss))
                ? TRUE : FALSE;

            if (needCoalesce) {
                if (totalLen > A222_MAX_BD_SIZE || !tx->VirtualAddressExt.Enabled) {
                    A222LogError(
                        "TX queue %u: cannot coalesce TSO packet (totalLen=%lu vaExt=%u)\n",
                        tx->TqpId,
                        totalLen,
                        tx->VirtualAddressExt.Enabled ? 1u : 0u
                    );
                    tx->PacketBdCounts[pr->NextIndex] = 0u;
                    tx->PacketBounceSlot[pr->NextIndex] = A222_TX_NO_BOUNCE_SLOT;
                    fr->NextIndex = NetRingAdvanceIndex(fr, pkt->FragmentIndex, (INT32)pkt->FragmentCount);
                    pr->NextIndex = NetRingIncrementIndex(pr, pr->NextIndex);
                    continue;
                }

                if (A222RingFreeCount(tx->NextToUse, tx->NextToClean, tx->DescCount) < 1u) {
                    break;
                }

                UCHAR slot = A222_TX_NO_BOUNCE_SLOT;
                for (UCHAR s = 0u; s < A222_TX_BOUNCE_SLOTS; s++) {
                    if ((tx->BounceInUseMask & (1u << s)) == 0u) {
                        slot = s;
                        break;
                    }
                }
                if (slot == A222_TX_NO_BOUNCE_SLOT) {
                    break;
                }

                PUCHAR dst = tx->BounceVa[slot];
                ULONG copied = 0u;
                BOOLEAN copyOk = TRUE;
                for (USHORT k = 0u; k < pkt->FragmentCount; k++) {
                    UINT32 fIdx = NetRingAdvanceIndex(fr, pkt->FragmentIndex, (INT32)k);
                    const NET_FRAGMENT *frag = NetRingGetFragmentAtIndex(fr, fIdx);
                    if (frag->ValidLength == 0u) {
                        continue;
                    }
                    const NET_FRAGMENT_VIRTUAL_ADDRESS *fva =
                        NetExtensionGetFragmentVirtualAddress(&tx->VirtualAddressExt, fIdx);
                    if (fva == NULL || fva->VirtualAddress == NULL) {
                        copyOk = FALSE;
                        break;
                    }
                    RtlCopyMemory(
                        dst + copied,
                        (const UCHAR *)fva->VirtualAddress + frag->Offset,
                        (SIZE_T)frag->ValidLength
                    );
                    copied += (ULONG)frag->ValidLength;
                }
                if (!copyOk || copied != totalLen) {
                    A222LogError("TX queue %u: TSO bounce copy failed (%lu/%lu)\n", tx->TqpId, copied, totalLen);
                    tx->PacketBdCounts[pr->NextIndex] = 0u;
                    tx->PacketBounceSlot[pr->NextIndex] = A222_TX_NO_BOUNCE_SLOT;
                    fr->NextIndex = NetRingAdvanceIndex(fr, pkt->FragmentIndex, (INT32)pkt->FragmentCount);
                    pr->NextIndex = NetRingIncrementIndex(pr, pr->NextIndex);
                    continue;
                }

                // Rev2 IPv4 TSO requires IPv4 header checksum to be zero before DMA.
                if (l3Type == A222_TXD_L3T_IPV4) {
                    dst[(ULONG)l2Len + 10u] = 0u;
                    dst[(ULONG)l2Len + 11u] = 0u;
                }

                A222PacketDesc *d = &tqp->TxDesc[tx->NextToUse];
                RtlZeroMemory(d, sizeof(*d));
                d->addr = (UINT64)tx->BouncePa[slot].QuadPart;
                d->tx.sendSize = (USHORT)totalLen;
                d->tx.typeCSVLANTSOLen = typeCsVlanTsoLen;
                d->tx.paylenOL4Checksum = paylenField;
                d->tx.mssHWChecksum = mssField;
                A222ApplyTxVlanToDesc(d, insertVlan, txVlanTci, inlineHasVlan);
                d->tx.txFlags = A222TxBdFlags(A222_TRUE);
                tx->NextToUse = A222RingAdvance(tx->NextToUse, 1u, tx->DescCount);

                tx->BounceInUseMask |= (1u << slot);
                tx->PacketBounceSlot[pr->NextIndex] = slot;
                tx->PacketBdCounts[pr->NextIndex] = 1u;
                submittedBds += 1u;
                txBatchPkts++;
                txBatchBytes += totalLen;
            } else {
                if (A222RingFreeCount(tx->NextToUse, tx->NextToClean, tx->DescCount) < nonEmptyFrags) {
                    break;
                }

                // Rev2 IPv4 TSO requires IPv4 header checksum to be zero before DMA.
                // Windows LSOv2 normally provides 0 here and the uncomplemented pseudo-header
                // sum (TCP length = 0) in the TCP header checksum field; only write if non-zero
                // to avoid dirtying header cache lines unnecessarily.
                if (l3Type == A222_TXD_L3T_IPV4) {
                    UCHAR ipCsumBytes[2] = { 0u, 0u };
                    BOOLEAN readOk = A222ReadPacketBytes(
                        fr,
                        pkt->FragmentIndex,
                        pkt->FragmentCount,
                        &tx->VirtualAddressExt,
                        (ULONG)l2Len + 10u,
                        ipCsumBytes,
                        2u
                    );
                    if (!readOk || ipCsumBytes[0] != 0u || ipCsumBytes[1] != 0u) {
                        if (!A222WritePacketU16(
                                fr,
                                pkt->FragmentIndex,
                                pkt->FragmentCount,
                                &tx->VirtualAddressExt,
                                (ULONG)l2Len + 10u,
                                0u)) {
                            A222LogError("TX queue %u: failed to zero IPv4 checksum for TSO\n", tx->TqpId);
                            tx->PacketBdCounts[pr->NextIndex] = 0u;
                            tx->PacketBounceSlot[pr->NextIndex] = A222_TX_NO_BOUNCE_SLOT;
                            fr->NextIndex = NetRingAdvanceIndex(fr, pkt->FragmentIndex, (INT32)pkt->FragmentCount);
                            pr->NextIndex = NetRingIncrementIndex(pr, pr->NextIndex);
                            continue;
                        }
                    }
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
                        d->tx.typeCSVLANTSOLen = typeCsVlanTsoLen;
                        d->tx.paylenOL4Checksum = paylenField;
                        d->tx.mssHWChecksum = mssField;
                        A222ApplyTxVlanToDesc(d, insertVlan, txVlanTci, inlineHasVlan);
                    }
                    written++;

                    BOOLEAN isLast = (written == nonEmptyFrags) ? TRUE : FALSE;
                    d->tx.txFlags = A222TxBdFlags(isLast ? A222_TRUE : A222_FALSE);
                    tx->NextToUse = A222RingAdvance(tx->NextToUse, 1u, tx->DescCount);
                }

                tx->PacketBounceSlot[pr->NextIndex] = A222_TX_NO_BOUNCE_SLOT;
                tx->PacketBdCounts[pr->NextIndex] = nonEmptyFrags;
                submittedBds += nonEmptyFrags;
                txBatchPkts++;
                txBatchBytes += totalLen;
            }

            fr->NextIndex = NetRingAdvanceIndex(fr, pkt->FragmentIndex, (INT32)pkt->FragmentCount);
            pr->NextIndex = NetRingIncrementIndex(pr, pr->NextIndex);
            continue;
        }

        // Non-TSO TX path.
        // Hoist HNS3 rev2 non-encapsulated UDP tunnel-port erratum detection (dst port
        // 4789 VXLAN, 4790 VXLAN-GPE, 6081 Geneve) before padding & BD-count math:
        // rev2 silicon requires both SW UDP checksum completion and >= 65-byte wire len.
        BOOLEAN isV2UdpBug = FALSE;
        USHORT v2UdpDstPort = 0u;
        if (tx->VirtualAddressExt.Enabled) {
            BOOLEAN layoutUdp = (
                (NetPacketIsIpv4(pkt) || NetPacketIsIpv6(pkt)) &&
                pkt->Layout.Layer4Type == NetPacketLayer4TypeUdp)
                ? TRUE : FALSE;
            BOOLEAN udpPortChecked = FALSE;

            if (layoutUdp) {
                USHORT l2Len = (USHORT)pkt->Layout.Layer2HeaderLength;
                USHORT l3Len = (USHORT)pkt->Layout.Layer3HeaderLength;
                ULONG l4Off = (ULONG)l2Len + (ULONG)l3Len;
                if (l2Len > 0u && l3Len > 0u && l4Off + 8u <= totalLen) {
                    UCHAR portBytes[2];
                    if (A222ReadPacketBytes(
                            fr,
                            pkt->FragmentIndex,
                            pkt->FragmentCount,
                            &tx->VirtualAddressExt,
                            l4Off + 2u,
                            portBytes,
                            2u)) {
                        udpPortChecked = TRUE;
                        USHORT dstPort = (USHORT)(((USHORT)portBytes[0] << 8) | (USHORT)portBytes[1]);
                        if (A222IsV2UdpCsumBugPort(dstPort)) {
                            isV2UdpBug = TRUE;
                            v2UdpDstPort = dstPort;
                        }
                    }
                }
            }

            if (!udpPortChecked &&
                (pkt->Layout.Layer4Type == NetPacketLayer4TypeUdp ||
                 pkt->Layout.Layer4Type == NetPacketLayer4TypeUnspecified) &&
                totalLen >= 42u &&
                totalLen < A222_MIN_TUN_TX_LEN) {
                UCHAR hdrBuf[A222_MIN_TUN_TX_LEN];
                if (A222ReadPacketBytes(
                        fr,
                        pkt->FragmentIndex,
                        pkt->FragmentCount,
                        &tx->VirtualAddressExt,
                        0u,
                        hdrBuf,
                        totalLen)) {
                    ULONG off = 12u;
                    USHORT etype = (USHORT)(((USHORT)hdrBuf[off] << 8) | (USHORT)hdrBuf[off + 1u]);
                    off += 2u;
                    for (ULONG vlanDepth = 0u;
                         vlanDepth < 2u && (etype == 0x8100u || etype == 0x88A8u) && off + 4u <= totalLen;
                         vlanDepth++) {
                        etype = (USHORT)(((USHORT)hdrBuf[off + 2u] << 8) | (USHORT)hdrBuf[off + 3u]);
                        off += 4u;
                    }
                    if (etype == 0x0800u && off + 20u <= totalLen) {
                        ULONG ihl = (ULONG)(hdrBuf[off] & 0x0Fu) * 4u;
                        UCHAR proto = hdrBuf[off + 9u];
                        USHORT fragOff = (USHORT)((((USHORT)(hdrBuf[off + 6u] & 0x1Fu)) << 8) |
                                                  (USHORT)hdrBuf[off + 7u]);
                        if (ihl >= 20u && proto == 17u && fragOff == 0u && off + ihl + 8u <= totalLen) {
                            USHORT dstPort = (USHORT)(((USHORT)hdrBuf[off + ihl + 2u] << 8) |
                                                      (USHORT)hdrBuf[off + ihl + 3u]);
                            if (A222IsV2UdpCsumBugPort(dstPort)) {
                                isV2UdpBug = TRUE;
                                v2UdpDstPort = dstPort;
                            }
                        }
                    } else if (etype == 0x86DDu && off + 48u <= totalLen) {
                        if (hdrBuf[off + 6u] == 17u) {
                            USHORT dstPort = (USHORT)(((USHORT)hdrBuf[off + 42u] << 8) |
                                                      (USHORT)hdrBuf[off + 43u]);
                            if (A222IsV2UdpCsumBugPort(dstPort)) {
                                isV2UdpBug = TRUE;
                                v2UdpDstPort = dstPort;
                            }
                        }
                    }
                }
            }
        }

        ULONG minTxLen = A222CalcMinTxFrameLen(isV2UdpBug ? 1u : 0u);
        BOOLEAN needPad = (totalLen < minTxLen) ? TRUE : FALSE;
        USHORT neededBds = (USHORT)(nonEmptyFrags + (needPad ? 1u : 0u));
        BOOLEAN nonTsoBounce = (neededBds > A222_MAX_NON_TSO_BD_NUM || anyOversizeFrag) ? TRUE : FALSE;
        UCHAR bounceSlot = A222_TX_NO_BOUNCE_SLOT;

        if (nonTsoBounce) {
            if (totalLen > A222_MAX_BD_SIZE || !tx->VirtualAddressExt.Enabled) {
                A222LogError(
                    "TX queue %u: cannot coalesce non-TSO packet (neededBds=%u totalLen=%lu)\n",
                    tx->TqpId,
                    neededBds,
                    totalLen
                );
                tx->PacketBdCounts[pr->NextIndex] = 0u;
                tx->PacketBounceSlot[pr->NextIndex] = A222_TX_NO_BOUNCE_SLOT;
                fr->NextIndex = NetRingAdvanceIndex(fr, pkt->FragmentIndex, (INT32)pkt->FragmentCount);
                pr->NextIndex = NetRingIncrementIndex(pr, pr->NextIndex);
                continue;
            }
            if (A222RingFreeCount(tx->NextToUse, tx->NextToClean, tx->DescCount) < 1u) {
                break;
            }
            for (UCHAR s = 0u; s < A222_TX_BOUNCE_SLOTS; s++) {
                if ((tx->BounceInUseMask & (1u << s)) == 0u) {
                    bounceSlot = s;
                    break;
                }
            }
            if (bounceSlot == A222_TX_NO_BOUNCE_SLOT) {
                break;
            }
        } else {
            if (A222RingFreeCount(tx->NextToUse, tx->NextToClean, tx->DescCount) < neededBds) {
                break;
            }
        }

        // Compute TX checksum offload descriptor word for first BD (rev2 silicon).
        // Always honor NetPacketTxChecksumActionRequired directly so in-flight
        // packets never transmit zeroed/pseudo-header checksums during offload toggles.
        ULONG typeCsVlanTsoLen = 0u;
        if (tx->ChecksumExt.Enabled) {
            const NET_PACKET_CHECKSUM *pktCsum =
                NetExtensionGetPacketChecksum(&tx->ChecksumExt, pr->NextIndex);
            BOOLEAN reqL3 = (pktCsum->Layer3 == NetPacketTxChecksumActionRequired)
                            ? TRUE : FALSE;
            BOOLEAN reqL4 = (pktCsum->Layer4 == NetPacketTxChecksumActionRequired)
                            ? TRUE : FALSE;

            if (reqL3 || reqL4) {
                UINT8 l3Type = A222_TXD_L3T_NONE;
                if (NetPacketIsIpv4(pkt)) {
                    l3Type = A222_TXD_L3T_IPV4;
                } else if (NetPacketIsIpv6(pkt)) {
                    l3Type = A222_TXD_L3T_IPV6;
                    reqL3 = FALSE;
                } else {
                    reqL3 = FALSE;
                    reqL4 = FALSE;
                }

                UINT8 l4Type = A222_TXD_L4T_UNKNOWN;
                if (reqL4) {
                    if (pkt->Layout.Layer4Type == NetPacketLayer4TypeTcp) {
                        l4Type = A222_TXD_L4T_TCP;
                    } else if (pkt->Layout.Layer4Type == NetPacketLayer4TypeUdp) {
                        l4Type = A222_TXD_L4T_UDP;
                    } else {
                        reqL4 = FALSE;
                    }
                }

                USHORT l2Len = (USHORT)pkt->Layout.Layer2HeaderLength;
                USHORT l3Len = (USHORT)pkt->Layout.Layer3HeaderLength;
                USHORT l4Len = (USHORT)pkt->Layout.Layer4HeaderLength;
                if (reqL4 && l4Len == 0u) {
                    if (l4Type == A222_TXD_L4T_UDP) {
                        l4Len = 8u;
                    } else if (l4Type == A222_TXD_L4T_TCP) {
                        // Non-LSO NDIS TX checksum info may omit TCP header length;
                        // read TCP data offset from packet bytes when VA is available.
                        UCHAR tcpOffByte = 0u;
                        ULONG l4Off = (ULONG)l2Len + (ULONG)l3Len;
                        if (tx->VirtualAddressExt.Enabled &&
                            A222ReadPacketBytes(
                                fr,
                                pkt->FragmentIndex,
                                pkt->FragmentCount,
                                &tx->VirtualAddressExt,
                                l4Off + 12u,
                                &tcpOffByte,
                                1u)) {
                            USHORT doffBytes = (USHORT)(((tcpOffByte >> 4) & 0x0Fu) << 2);
                            if (doffBytes >= 20u) {
                                l4Len = doffBytes;
                            }
                        }
                        if (l4Len == 0u && (l4Off + 20u <= totalLen)) {
                            l4Len = 20u;
                        }
                    }
                }

                BOOLEAN lengthsValid = (
                    (l2Len > 0u) && (l2Len <= 510u) &&
                    (l3Len > 0u) && (l3Len <= 1020u) &&
                    ((l2Len & 1u) == 0u) &&
                    ((l3Len & 3u) == 0u) &&
                    (!reqL4 || (l4Len > 0u && l4Len <= 1020u && (l4Len & 3u) == 0u)) &&
                    ((ULONG)l2Len + (ULONG)l3Len <= totalLen) &&
                    (!reqL4 || ((ULONG)l2Len + (ULONG)l3Len + (ULONG)l4Len <= totalLen)))
                    ? TRUE : FALSE;

                if (lengthsValid) {
                    // Rev2 silicon erratum: HW silently fails UDP checksum on non-encapsulated
                    // UDP packets with dst port 4789 (VXLAN), 4790 (VXLAN-GPE), or 6081 (Geneve).
                    // A222SwCompleteUdpChecksum reads the header UDP length so trailing zero
                    // padding added below for minTxLen=65 does not corrupt the checksum.
                    if (isV2UdpBug && reqL4 && l4Type == A222_TXD_L4T_UDP && tx->VirtualAddressExt.Enabled) {
                        ULONG l4Offset = (ULONG)l2Len + (ULONG)l3Len;
                        if (!A222SwCompleteUdpChecksum(
                                fr,
                                pkt->FragmentIndex,
                                pkt->FragmentCount,
                                &tx->VirtualAddressExt,
                                l4Offset,
                                totalLen)) {
                            A222LogError(
                                "TX queue %u: SW UDP checksum fallback failed for dstPort=%u\n",
                                tx->TqpId,
                                v2UdpDstPort
                            );
                        }
                        reqL4 = FALSE;
                        l4Type = A222_TXD_L4T_UNKNOWN;
                        l4Len = 0u;
                    }

                    if (reqL3 || reqL4) {
                        typeCsVlanTsoLen = A222TxCsumEncode(
                            l3Type,
                            l4Type,
                            reqL3 ? A222_TRUE : A222_FALSE,
                            reqL4 ? A222_TRUE : A222_FALSE,
                            l2Len,
                            l3Len,
                            reqL4 ? l4Len : 0u
                        );
                    }
                }
            }
        }

        if (nonTsoBounce) {
            PUCHAR dst = tx->BounceVa[bounceSlot];
            ULONG copied = 0u;
            BOOLEAN copyOk = TRUE;
            for (USHORT k = 0u; k < pkt->FragmentCount; k++) {
                UINT32 fIdx = NetRingAdvanceIndex(fr, pkt->FragmentIndex, (INT32)k);
                const NET_FRAGMENT *frag = NetRingGetFragmentAtIndex(fr, fIdx);
                if (frag->ValidLength == 0u) {
                    continue;
                }
                const NET_FRAGMENT_VIRTUAL_ADDRESS *fva =
                    NetExtensionGetFragmentVirtualAddress(&tx->VirtualAddressExt, fIdx);
                if (fva == NULL || fva->VirtualAddress == NULL) {
                    copyOk = FALSE;
                    break;
                }
                RtlCopyMemory(
                    dst + copied,
                    (const UCHAR *)fva->VirtualAddress + frag->Offset,
                    (SIZE_T)frag->ValidLength
                );
                copied += (ULONG)frag->ValidLength;
            }
            if (!copyOk || copied != totalLen) {
                A222LogError("TX queue %u: non-TSO bounce copy failed (%lu/%lu)\n", tx->TqpId, copied, totalLen);
                tx->PacketBdCounts[pr->NextIndex] = 0u;
                tx->PacketBounceSlot[pr->NextIndex] = A222_TX_NO_BOUNCE_SLOT;
                fr->NextIndex = NetRingAdvanceIndex(fr, pkt->FragmentIndex, (INT32)pkt->FragmentCount);
                pr->NextIndex = NetRingIncrementIndex(pr, pr->NextIndex);
                continue;
            }

            ULONG sendLen = totalLen;
            if (needPad) {
                RtlZeroMemory(dst + totalLen, (SIZE_T)(minTxLen - totalLen));
                sendLen = minTxLen;
            }

            A222PacketDesc *d = &tqp->TxDesc[tx->NextToUse];
            RtlZeroMemory(d, sizeof(*d));
            d->addr = (UINT64)tx->BouncePa[bounceSlot].QuadPart;
            d->tx.sendSize = (USHORT)sendLen;
            d->tx.typeCSVLANTSOLen = typeCsVlanTsoLen;
            d->tx.paylenOL4Checksum = sendLen;
            A222ApplyTxVlanToDesc(d, insertVlan, txVlanTci, inlineHasVlan);
            d->tx.txFlags = A222TxBdFlags(A222_TRUE);
            tx->NextToUse = A222RingAdvance(tx->NextToUse, 1u, tx->DescCount);

            tx->BounceInUseMask |= (1u << bounceSlot);
            tx->PacketBounceSlot[pr->NextIndex] = bounceSlot;
            tx->PacketBdCounts[pr->NextIndex] = 1u;
            submittedBds += 1u;
            txBatchPkts++;
            txBatchBytes += totalLen;
        } else {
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
                    d->tx.typeCSVLANTSOLen = typeCsVlanTsoLen;
                    d->tx.paylenOL4Checksum = needPad ? minTxLen : totalLen;
                    A222ApplyTxVlanToDesc(d, insertVlan, txVlanTci, inlineHasVlan);
                }
                written++;

                BOOLEAN isLast = (!needPad && (written == nonEmptyFrags)) ? TRUE : FALSE;
                d->tx.txFlags = A222TxBdFlags(isLast ? A222_TRUE : A222_FALSE);
                tx->NextToUse = A222RingAdvance(tx->NextToUse, 1u, tx->DescCount);
            }

            if (needPad) {
                A222PacketDesc *d = &tqp->TxDesc[tx->NextToUse];
                RtlZeroMemory(d, sizeof(*d));
                d->addr = (UINT64)tx->PadBufferPa.QuadPart;
                d->tx.sendSize = (USHORT)(minTxLen - totalLen);
                d->tx.txFlags = A222TxBdFlags(A222_TRUE);
                tx->NextToUse = A222RingAdvance(tx->NextToUse, 1u, tx->DescCount);
            }

            tx->PacketBounceSlot[pr->NextIndex] = A222_TX_NO_BOUNCE_SLOT;
            tx->PacketBdCounts[pr->NextIndex] = neededBds;
            submittedBds += neededBds;
            txBatchPkts++;
            txBatchBytes += totalLen;
        }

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

    if (txBatchPkts > 0u) {
        WriteULong64NoFence(&tx->TxPackets, tx->TxPackets + txBatchPkts);
        WriteULong64NoFence(&tx->TxBytes, tx->TxBytes + txBatchBytes);
    }

    if (submittedBds > 0u) {
        KeMemoryBarrier();

        KIRQL oldIrql;
        KeAcquireSpinLock(&tqp->Lock, &oldIrql);
        if (tqp->RingEnabled) {
            // TX_RING_TAIL_REG takes the incremental count of newly submitted BDs.
            A222WriteReg(adapter, tqpOffset + A222_TQP_TX_RING_TAIL_REG, submittedBds);
        } else {
            tqp->DeferredTxDoorbell += submittedBds;
        }
        KeReleaseSpinLock(&tqp->Lock, oldIrql);
    }

    InterlockedDecrement(&tqp->PollInFlight);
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
        if (InterlockedCompareExchange(&adapter->SelftestActive, 0, 0) != 0) {
            return;
        }
        A222SetDataVectorMask(adapter, A222TqpVectorId(tx->TqpId), TRUE);
        KeMemoryBarrier();

        // Re-check ring after unmasking to close any shared-vector lost-IRQ race.
        NET_RING *pr = NetRingCollectionGetPacketRing(tx->Rings);
        if (pr->BeginIndex != pr->NextIndex && adapter->TQPs != NULL) {
            USHORT bdCount = tx->PacketBdCounts[pr->BeginIndex];
            BOOLEAN ready = TRUE;
            USHORT bdIdx = tx->NextToClean;
            A222TQP *tqp = &adapter->TQPs[tx->TqpId];
            for (USHORT k = 0u; k < bdCount; k++) {
                USHORT flags = ReadUShortNoFence(&tqp->TxDesc[bdIdx].tx.txFlags);
                if (!A222TxBdIsDone(flags)) {
                    ready = FALSE;
                    break;
                }
                bdIdx = A222RingAdvance(bdIdx, 1u, tx->DescCount);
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

    // On rev2 silicon, RING_EN_REG is shared with RX[TqpId]. If RX is still started,
    // wait for in-flight TX BDs to drain instead of stopping RX DMA.
    A222_ADAPTER *adapter = tx->Adapter;
    A222TQP *tqp = (adapter != NULL && adapter->TQPs != NULL) ? &adapter->TQPs[tx->TqpId] : NULL;
    BOOLEAN rxStillStarted = FALSE;
    BOOLEAN ringEnabled = FALSE;
    if (tqp != NULL) {
        KIRQL oldIrql;
        KeAcquireSpinLock(&tqp->Lock, &oldIrql);
        rxStillStarted = tqp->RxStarted;
        ringEnabled = tqp->RingEnabled;
        if (!ringEnabled) {
            // Ring never enabled yet: cancel any un-rung deferred TX doorbells so HW
            // TX HEAD never advances past tx->NextToClean.
            tqp->DeferredTxDoorbell = 0u;
        }
        KeReleaseSpinLock(&tqp->Lock, oldIrql);
    }

    BOOLEAN needDeviceRestart = FALSE;

    if (!rxStillStarted || tqp == NULL || adapter->ConfRegBase == NULL) {
        A222DisableSharedTqpRing(adapter, tx->TqpId, TRUE);
    } else if (!ringEnabled) {
        // Un-rung descriptors in [NextToClean, NextToUse): clear VLD so they are
        // never transmitted and roll back NextToUse to match HW TX HEAD.
        USHORT idx = tx->NextToClean;
        while (idx != tx->NextToUse) {
            RtlZeroMemory(&tqp->TxDesc[idx], sizeof(A222PacketDesc));
            idx = A222RingAdvance(idx, 1u, tx->DescCount);
        }
        KeMemoryBarrier();
        tx->NextToUse = tx->NextToClean;
    } else {
        BOOLEAN drained = TRUE;
        // Spin briefly (up to 50us), then sleep in 1ms steps at PASSIVE_LEVEL up to 5ms.
        for (ULONG waitStep = 0u; waitStep < 10u; waitStep++) {
            KeMemoryBarrier();
            drained = TRUE;
            USHORT idx = tx->NextToClean;
            while (idx != tx->NextToUse) {
                USHORT flags = ReadUShortNoFence(&tqp->TxDesc[idx].tx.txFlags);
                if (!A222TxBdIsDone(flags)) {
                    drained = FALSE;
                    break;
                }
                idx = A222RingAdvance(idx, 1u, tx->DescCount);
            }
            if (drained) {
                break;
            }
            if (waitStep < 5u) {
                KeStallExecutionProcessor(10u);
            } else if (KeGetCurrentIrql() == PASSIVE_LEVEL) {
                LARGE_INTEGER delay1ms;
                delay1ms.QuadPart = -10000LL;
                KeDelayExecutionThread(KernelMode, FALSE, &delay1ms);
            } else {
                break;
            }
        }
        if (!drained) {
            A222LogError(
                "EvtTxQueueCancel: TX queue %u drain timeout while RX active; requesting adapter restart\n",
                tx->TqpId
            );
            A222DisableSharedTqpRing(adapter, tx->TqpId, TRUE);
            needDeviceRestart = TRUE;
        }
    }

    if (tqp != NULL) {
        KIRQL oldIrql;
        KeAcquireSpinLock(&tqp->Lock, &oldIrql);
        tqp->HwTxNextToUse = tx->NextToUse;
        KeReleaseSpinLock(&tqp->Lock, oldIrql);
    }

    pr->BeginIndex = pr->EndIndex;
    pr->NextIndex = pr->EndIndex;
    fr->BeginIndex = fr->EndIndex;
    fr->NextIndex = fr->EndIndex;

    tx->NextToClean = tx->NextToUse;
    tx->BounceInUseMask = 0u;
    if (tx->PacketBounceSlot != NULL) {
        RtlFillMemory(tx->PacketBounceSlot, (SIZE_T)tx->PacketRingSize * sizeof(UCHAR), A222_TX_NO_BOUNCE_SLOT);
    }

    if (needDeviceRestart && adapter->WdfDevice != NULL) {
        WdfDeviceSetFailed(adapter->WdfDevice, WdfDeviceFailedAttemptRestart);
    }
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
    BOOLEAN needMacDisable = FALSE;

    TraceEntry(
        TraceLoggingPointer(adapter, "Adapter"),
        TraceLoggingUInt16(tx->TqpId, "TqpId")
    );

    InterlockedExchange(&tx->NotificationArmed, 0);

    // Clear queue pointer before flushing DPCs to prevent DPC UAF on shared TQP vector.
    KeAcquireSpinLock(&adapter->RingStateLock, &oldIrql);
    if (adapter->TxQueues[tx->TqpId] == tx) {
        adapter->TxQueues[tx->TqpId] = NULL;
    }
    KeReleaseSpinLock(&adapter->RingStateLock, oldIrql);

    KeWaitForSingleObject(&adapter->MacStateLock, Executive, KernelMode, FALSE, NULL);

    KeAcquireSpinLock(&tqp->Lock, &oldIrql);
    tqp->TxStarted = FALSE;
    tqp->DeferredTxDoorbell = 0u;
    rxStillStarted = tqp->RxStarted;
    if (rxStillStarted) {
        tqp->HwTxNextToUse = tx->NextToUse;
    } else {
        if (adapter->ConfRegBase != NULL) {
            ULONG en = A222ReadReg(adapter, tqpOffset + A222_RING_EN_REG);
            if ((en & 1u) != 0u) {
                A222WriteReg(adapter, tqpOffset + A222_RING_EN_REG, en & ~1u);
                (VOID)A222ReadReg(adapter, tqpOffset + A222_RING_EN_REG);
            }
        }
        tqp->RingEnabled = FALSE;
        tqp->RxParked = FALSE;
    }
    KeReleaseSpinLock(&tqp->Lock, oldIrql);

    if (!rxStillStarted) {
        A222SetDataVectorMask(adapter, A222TqpVectorId(tx->TqpId), FALSE);
    }
    KeFlushQueuedDpcs();

    tx->NextToUse = 0u;
    tx->NextToClean = 0u;
    tx->BounceInUseMask = 0u;
    if (tx->PacketBounceSlot != NULL) {
        RtlFillMemory(tx->PacketBounceSlot, (SIZE_T)tx->PacketRingSize * sizeof(UCHAR), A222_TX_NO_BOUNCE_SLOT);
    }

    if (tx->Started) {
        tx->Started = FALSE;
        if (adapter->ActiveQueueStartCount > 0u) {
            adapter->ActiveQueueStartCount--;
        }
        if (adapter->ActiveQueueStartCount == 0u) {
            needMacDisable = TRUE;
        }
    }

    if (needMacDisable) {
        NTSTATUS status = A222SetMacMode(adapter, FALSE);
        if (!NT_SUCCESS(status)) {
            A222LogError("EvtTxQueueStop: A222SetMacMode(FALSE) failed: 0x%08lx\n", status);
        }
    }

    if (!rxStillStarted) {
        A222FinalizeTqpTeardown(adapter, tx->TqpId);
    }

    KeReleaseMutex(&adapter->MacStateLock, FALSE);

    A222LogInfo(
        "TX queue %u stopped (rxStillStarted=%u needMacDisable=%u)\n",
        tx->TqpId,
        rxStillStarted ? 1u : 0u,
        needMacDisable ? 1u : 0u
    );
}

_Use_decl_annotations_
static VOID EvtTxQueueCleanup(
    WDFOBJECT object
) {
    NETPACKETQUEUE queue = (NETPACKETQUEUE)object;
    A222_TX_QUEUE *tx = A222GetTxQueueContext(queue);

    if (tx->Adapter != NULL && tx->TqpId < A222_MAX_QUEUES) {
        KIRQL oldIrql;
        KeAcquireSpinLock(&tx->Adapter->RingStateLock, &oldIrql);
        if (tx->Adapter->TxQueues[tx->TqpId] == tx) {
            tx->Adapter->TxQueues[tx->TqpId] = NULL;
        }
        KeReleaseSpinLock(&tx->Adapter->RingStateLock, oldIrql);
    }

    if (KeGetCurrentIrql() == PASSIVE_LEVEL &&
        tx->Adapter != NULL &&
        ReadPointerNoFence((PVOID volatile *)&tx->Adapter->DmaEnabler) != NULL) {
        if (tx->PadBuffer != NULL) {
            WdfObjectDelete(tx->PadBuffer);
            tx->PadBuffer = NULL;
        }
        for (ULONG s = 0u; s < A222_TX_BOUNCE_SLOTS; s++) {
            if (tx->BounceBuffers[s] != NULL) {
                WdfObjectDelete(tx->BounceBuffers[s]);
                tx->BounceBuffers[s] = NULL;
                tx->BounceVa[s] = NULL;
            }
        }
    }
}

/* ============================================================================
 * RX Queue
 * ============================================================================ */

_Use_decl_annotations_
/* ============================================================================
 * Driver-Managed Cached RX Buffer Pool (Zero-Copy Multi-Fragment / HW GRO)
 * ============================================================================ */

static EVT_WDF_WORKITEM EvtRxPoolReapWorkItem;

static VOID A222ScheduleRxPoolReap(
    _In_opt_ A222_ADAPTER *adapter
) {
    if (adapter == NULL) {
        return;
    }

    KIRQL oldIrql;
    KeAcquireSpinLock(&adapter->RingStateLock, &oldIrql);
    if (adapter->RxPoolReapWorkItem != NULL) {
        WdfWorkItemEnqueue(adapter->RxPoolReapWorkItem);
    }
    KeReleaseSpinLock(&adapter->RingStateLock, oldIrql);
}

_Use_decl_annotations_
static VOID EvtRxPoolReapWorkItem(
    WDFWORKITEM workItem
) {
    WDFDEVICE device = (WDFDEVICE)WdfWorkItemGetParentObject(workItem);
    if (device == NULL) {
        return;
    }
    A222_DEVICE *devCtx = A222GetDeviceContext(device);
    if (devCtx == NULL || devCtx->Adapter == NULL) {
        return;
    }
    A222ReapRetiredRxPools(devCtx->Adapter, FALSE);
}

_Use_decl_annotations_
NTSTATUS A222CreateRxPoolReapWorkItem(
    A222_ADAPTER *adapter
) {
    if (adapter == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    if (adapter->RxPoolReapWorkItem != NULL) {
        return STATUS_SUCCESS;
    }

    WDF_WORKITEM_CONFIG config;
    WDF_WORKITEM_CONFIG_INIT(&config, EvtRxPoolReapWorkItem);
    config.AutomaticSerialization = FALSE;

    WDF_OBJECT_ATTRIBUTES attrs;
    WDF_OBJECT_ATTRIBUTES_INIT(&attrs);
    attrs.ParentObject = adapter->WdfDevice;

    WDFWORKITEM wi = NULL;
    NTSTATUS status = WdfWorkItemCreate(&config, &attrs, &wi);
    if (!NT_SUCCESS(status)) {
        A222LogError("WdfWorkItemCreate for RX pool reaper failed: 0x%08lx\n", status);
        return status;
    }

    KIRQL oldIrql;
    KeAcquireSpinLock(&adapter->RingStateLock, &oldIrql);
    adapter->RxPoolReapWorkItem = wi;
    KeReleaseSpinLock(&adapter->RingStateLock, oldIrql);
    return STATUS_SUCCESS;
}

_Use_decl_annotations_
VOID A222DeleteRxPoolReapWorkItem(
    A222_ADAPTER *adapter
) {
    if (adapter == NULL) {
        return;
    }

    KIRQL oldIrql;
    KeAcquireSpinLock(&adapter->RingStateLock, &oldIrql);
    WDFWORKITEM wi = adapter->RxPoolReapWorkItem;
    adapter->RxPoolReapWorkItem = NULL;
    KeReleaseSpinLock(&adapter->RingStateLock, oldIrql);

    if (wi != NULL) {
        WdfWorkItemFlush(wi);
        WdfObjectDelete(wi);
    }
}

_IRQL_requires_(PASSIVE_LEVEL)
static VOID A222FreeRxBufferPool(
    _In_ _Post_invalid_ A222_RX_BUFFER_POOL *pool
) {
    NT_ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);

    if (pool == NULL) {
        return;
    }

    if (pool->ChunkVa != NULL && pool->ChunkPa != NULL && pool->DmaAdapter != NULL) {
        for (ULONG c = 0u; c < pool->ChunkCount; c++) {
            if (pool->ChunkVa[c] != NULL) {
                pool->DmaAdapter->DmaOperations->FreeCommonBuffer(
                    pool->DmaAdapter,
                    pool->ChunkBytes,
                    pool->ChunkPa[c],
                    pool->ChunkVa[c],
                    TRUE
                );
                pool->ChunkVa[c] = NULL;
            }
        }
    }

    if (pool->ChunkVa != NULL) {
        ExFreePoolWithTag(pool->ChunkVa, A222_RX_POOL_TAG);
    }
    if (pool->ChunkPa != NULL) {
        ExFreePoolWithTag(pool->ChunkPa, A222_RX_POOL_TAG);
    }
    if (pool->Buffers != NULL) {
        ExFreePoolWithTag(pool->Buffers, A222_RX_POOL_TAG);
    }
    ExFreePoolWithTag(pool, A222_RX_POOL_TAG);
}

static NTSTATUS A222CreateRxBufferPool(
    _In_ A222_ADAPTER *adapter,
    _In_ USHORT tqpId,
    _In_ USHORT rxBufSize,
    _In_ USHORT descCount,
    _Outptr_ A222_RX_BUFFER_POOL **outPool
) {
    *outPool = NULL;

    if (adapter == NULL || adapter->DmaEnabler == NULL ||
        rxBufSize == 0u || (A222_RX_CHUNK_BYTES % rxBufSize) != 0u ||
        descCount == 0u) {
        return STATUS_INVALID_PARAMETER;
    }

    PDMA_ADAPTER dmaAdapter = WdfDmaEnablerWdmGetDmaAdapter(
        adapter->DmaEnabler,
        WdfDmaDirectionReadFromDevice
    );
    if (dmaAdapter == NULL ||
        dmaAdapter->DmaOperations == NULL ||
        dmaAdapter->DmaOperations->AllocateCommonBuffer == NULL ||
        dmaAdapter->DmaOperations->FreeCommonBuffer == NULL) {
        return STATUS_NOT_SUPPORTED;
    }

    ULONG bufsPerChunk = A222_RX_CHUNK_BYTES / (ULONG)rxBufSize;
    // Provision 4x DescCount at 2KB (4096 bufs = 8MB/queue, matching 4096 fragRing)
    // so multi-stream 64KB HW GRO bursts held in tcpip.sys never exhaust FreeList.
    ULONG poolMult = (rxBufSize <= A222_RX_BUF_SIZE_2K) ? 4u : 2u;
    ULONG minBufs = (ULONG)descCount * poolMult;
    ULONG chunkCount = (minBufs + bufsPerChunk - 1u) / bufsPerChunk;
    ULONG totalBufs = chunkCount * bufsPerChunk;

    A222_RX_BUFFER_POOL *pool = (A222_RX_BUFFER_POOL *)ExAllocatePool2(
        POOL_FLAG_NON_PAGED,
        sizeof(A222_RX_BUFFER_POOL),
        A222_RX_POOL_TAG
    );
    if (pool == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    InitializeSListHead(&pool->FreeList);
    InitializeListHead(&pool->PoolLink);
    pool->Adapter = adapter;
    pool->DmaAdapter = dmaAdapter;
    pool->ChunkCount = chunkCount;
    pool->ChunkBytes = A222_RX_CHUNK_BYTES;
    pool->TotalBuffers = totalBufs;
    pool->RxBufSize = rxBufSize;
    pool->TqpId = tqpId;
    pool->RefCount = 1;
    pool->Retired = 0;
    pool->RefillNeeded = 0;

    pool->ChunkVa = (PVOID *)ExAllocatePool2(
        POOL_FLAG_NON_PAGED,
        (SIZE_T)chunkCount * sizeof(PVOID),
        A222_RX_POOL_TAG
    );
    pool->ChunkPa = (PHYSICAL_ADDRESS *)ExAllocatePool2(
        POOL_FLAG_NON_PAGED,
        (SIZE_T)chunkCount * sizeof(PHYSICAL_ADDRESS),
        A222_RX_POOL_TAG
    );
    pool->Buffers = (A222_RX_BUFFER *)ExAllocatePool2(
        POOL_FLAG_NON_PAGED,
        (SIZE_T)totalBufs * sizeof(A222_RX_BUFFER),
        A222_RX_POOL_TAG
    );
    if (pool->ChunkVa == NULL || pool->ChunkPa == NULL || pool->Buffers == NULL) {
        A222FreeRxBufferPool(pool);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    ULONG bufIdx = 0u;
    for (ULONG c = 0u; c < chunkCount; c++) {
        PHYSICAL_ADDRESS chunkPa = { 0 };
        // Hardware DMA is cache-coherent on this platform; allocate cached common buffers
        // so ARM64 CPU accesses RX packet headers/payloads at full WBWA speed.
        PVOID chunkVa = dmaAdapter->DmaOperations->AllocateCommonBuffer(
            dmaAdapter,
            pool->ChunkBytes,
            &chunkPa,
            TRUE
        );
        if (chunkVa == NULL) {
            A222LogError(
                "RX queue %u: AllocateCommonBuffer(chunk %lu/%lu, %luB) failed\n",
                tqpId,
                c,
                chunkCount,
                pool->ChunkBytes
            );
            A222FreeRxBufferPool(pool);
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        pool->ChunkVa[c] = chunkVa;
        pool->ChunkPa[c] = chunkPa;

        for (ULONG j = 0u; j < bufsPerChunk; j++) {
            A222_RX_BUFFER *buf = &pool->Buffers[bufIdx++];
            SIZE_T off = (SIZE_T)j * (SIZE_T)rxBufSize;
            buf->Pool = pool;
            buf->Va = (PUCHAR)chunkVa + off;
            buf->Pa.QuadPart = chunkPa.QuadPart + (LONGLONG)off;
            InterlockedPushEntrySList(&pool->FreeList, &buf->ListEntry);
        }
    }

    // Track every live pool on adapter->RxPools from creation so ReleaseHardware
    // cannot miss a pool in flight between EvtRxQueueCleanup and DmaEnabler deletion.
    {
        KIRQL oldIrql;
        KeAcquireSpinLock(&adapter->RingStateLock, &oldIrql);
        InsertTailList(&adapter->RxPools, &pool->PoolLink);
        KeReleaseSpinLock(&adapter->RingStateLock, oldIrql);
    }

    *outPool = pool;
    return STATUS_SUCCESS;
}

static VOID A222ReclaimPostedRxBuffers(
    _Inout_ A222_RX_QUEUE *rx
) {
    if (rx == NULL || rx->PostedBufs == NULL || rx->BufferPool == NULL) {
        return;
    }

    for (USHORT i = 0u; i < rx->DescCount; i++) {
        A222_RX_BUFFER *buf = rx->PostedBufs[i];
        if (buf != NULL) {
            rx->PostedBufs[i] = NULL;
            InterlockedPushEntrySList(&rx->BufferPool->FreeList, &buf->ListEntry);
        }
    }
}

_Use_decl_annotations_
VOID A222ReturnRxBuffer(
    NETADAPTER netAdapter,
    NET_FRAGMENT_RETURN_CONTEXT_HANDLE rxReturnContext
) {
    UNREFERENCED_PARAMETER(netAdapter);

    A222_RX_BUFFER *buf = (A222_RX_BUFFER *)rxReturnContext;
    if (buf == NULL || buf->Pool == NULL) {
        return;
    }

    A222_RX_BUFFER_POOL *pool = buf->Pool;
    A222_ADAPTER *adapter = pool->Adapter;
    InterlockedPushEntrySList(&pool->FreeList, &buf->ListEntry);

    if (InterlockedCompareExchange(&pool->RefillNeeded, 0, 1) == 1) {
        if (adapter != NULL && pool->TqpId < A222_MAX_QUEUES) {
            KIRQL oldIrql;
            KeAcquireSpinLock(&adapter->RingStateLock, &oldIrql);
            A222_RX_QUEUE *rx = adapter->RxQueues[pool->TqpId];
            if (rx != NULL && rx->BufferPool == pool) {
                A222RxQueueNotify(rx);
            }
            KeReleaseSpinLock(&adapter->RingStateLock, oldIrql);
        }
    }

    // Decrement RefCount strictly LAST so pool remains valid throughout push/notify.
    // If the retired pool just reached 0 outstanding buffers, schedule PASSIVE_LEVEL reap.
    if (InterlockedDecrement(&pool->RefCount) == 0) {
        A222ScheduleRxPoolReap(adapter);
    }
}

_Use_decl_annotations_
VOID A222ReapRetiredRxPools(
    A222_ADAPTER *adapter,
    BOOLEAN waitForAll
) {
    NT_ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);

    if (adapter == NULL) {
        return;
    }

    ULONG waitIterations = 0u;
    for (;;) {
        LIST_ENTRY toFree;
        InitializeListHead(&toFree);
        BOOLEAN anyRemaining = FALSE;

        KeWaitForSingleObject(&adapter->MacStateLock, Executive, KernelMode, FALSE, NULL);

        KIRQL oldIrql;
        KeAcquireSpinLock(&adapter->RingStateLock, &oldIrql);
        PLIST_ENTRY cur = adapter->RxPools.Flink;
        while (cur != &adapter->RxPools) {
            PLIST_ENTRY next = cur->Flink;
            A222_RX_BUFFER_POOL *pool = CONTAINING_RECORD(cur, A222_RX_BUFFER_POOL, PoolLink);
            if (InterlockedCompareExchange(&pool->Retired, 0, 0) != 0 &&
                InterlockedCompareExchange(&pool->RefCount, 0, 0) == 0) {
                RemoveEntryList(cur);
                InsertTailList(&toFree, cur);
            } else {
                anyRemaining = TRUE;
            }
            cur = next;
        }
        KeReleaseSpinLock(&adapter->RingStateLock, oldIrql);

        while (!IsListEmpty(&toFree)) {
            PLIST_ENTRY entry = RemoveHeadList(&toFree);
            A222_RX_BUFFER_POOL *pool = CONTAINING_RECORD(entry, A222_RX_BUFFER_POOL, PoolLink);
            A222FreeRxBufferPool(pool);
        }

        KeReleaseMutex(&adapter->MacStateLock, FALSE);

        if (!anyRemaining || !waitForAll) {
            break;
        }

        waitIterations++;
        if ((waitIterations % 500u) == 0u) {
            A222LogError(
                "A222ReapRetiredRxPools: still waiting for upper layers to return RX buffers (%lu ms)\n",
                waitIterations * 10u
            );
        }

        LARGE_INTEGER delay10ms;
        delay10ms.QuadPart = -100000LL;
        KeDelayExecutionThread(KernelMode, FALSE, &delay10ms);
    }
}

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

    A222ReapRetiredRxPools(adapter, FALSE);

    if (adapter == NULL || adapter->TQPs == NULL ||
        queueId >= adapter->ActiveQueueCount ||
        queueId >= adapter->TQPNum ||
        queueId >= A222_MAX_QUEUES) {
        status = STATUS_INVALID_PARAMETER;
        A222LogError(
            "A222CreateRxQueue: invalid queueId=%lu (ActiveQ=%u TQPNum=%u)\n",
            queueId,
            adapter != NULL ? adapter->ActiveQueueCount : 0u,
            adapter != NULL ? adapter->TQPNum : 0u
        );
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
    rx->RxBufSize = (adapter->RxBufSize != 0u) ? adapter->RxBufSize : (USHORT)A222_RX_BUF_SIZE_2K;
    rx->RxBdLenType = (adapter->RxBufSize != 0u) ? adapter->RxBdLenType : A222_BD_SIZE_2048_TYPE;

    NET_EXTENSION_QUERY extQuery;
    NET_EXTENSION_QUERY_INIT(
        &extQuery,
        NET_FRAGMENT_EXTENSION_VIRTUAL_ADDRESS_NAME,
        NET_FRAGMENT_EXTENSION_VIRTUAL_ADDRESS_VERSION_1,
        NetExtensionTypeFragment
    );
    NetRxQueueGetExtension(queue, &extQuery, &rx->VirtualAddressExt);
    if (!rx->VirtualAddressExt.Enabled) {
        status = STATUS_NOT_SUPPORTED;
        A222LogError("RX queue virtual address extension is not enabled\n");
        goto out;
    }

    NET_EXTENSION_QUERY_INIT(
        &extQuery,
        NET_FRAGMENT_EXTENSION_RETURN_CONTEXT_NAME,
        NET_FRAGMENT_EXTENSION_RETURN_CONTEXT_VERSION_1,
        NetExtensionTypeFragment
    );
    NetRxQueueGetExtension(queue, &extQuery, &rx->ReturnContextExt);
    if (!rx->ReturnContextExt.Enabled) {
        status = STATUS_NOT_SUPPORTED;
        A222LogError("RX queue return context extension is not enabled\n");
        goto out;
    }

    NET_EXTENSION_QUERY_INIT(
        &extQuery,
        NET_PACKET_EXTENSION_CHECKSUM_NAME,
        NET_PACKET_EXTENSION_CHECKSUM_VERSION_1,
        NetExtensionTypePacket
    );
    NetRxQueueGetExtension(queue, &extQuery, &rx->ChecksumExt);

    NET_EXTENSION_QUERY_INIT(
        &extQuery,
        NET_PACKET_EXTENSION_HASH_NAME,
        NET_PACKET_EXTENSION_HASH_VERSION_1,
        NetExtensionTypePacket
    );
    NetRxQueueGetExtension(queue, &extQuery, &rx->HashExt);

    NET_EXTENSION_QUERY_INIT(
        &extQuery,
        NET_PACKET_EXTENSION_IEEE8021Q_NAME,
        NET_PACKET_EXTENSION_IEEE8021Q_VERSION_1,
        NetExtensionTypePacket
    );
    NetRxQueueGetExtension(queue, &extQuery, &rx->Ieee8021QExt);

    NET_EXTENSION_QUERY_INIT(
        &extQuery,
        NET_PACKET_EXTENSION_RSC_NAME,
        NET_PACKET_EXTENSION_RSC_VERSION_1,
        NetExtensionTypePacket
    );
    NetRxQueueGetExtension(queue, &extQuery, &rx->RscExt);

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

    WDF_OBJECT_ATTRIBUTES postedAttr;
    WDF_OBJECT_ATTRIBUTES_INIT(&postedAttr);
    postedAttr.ParentObject = queue;
    WDFMEMORY postedMem = NULL;
    SIZE_T postedBytes = (SIZE_T)rx->DescCount * sizeof(A222_RX_BUFFER *);
    status = WdfMemoryCreate(
        &postedAttr,
        NonPagedPoolNx,
        A222_QUEUE_POOL_TAG,
        postedBytes,
        &postedMem,
        (PVOID *)&rx->PostedBufs
    );
    if (!NT_SUCCESS(status)) {
        A222LogError("WdfMemoryCreate for RxPostedBufs failed: 0x%08lx\n", status);
        goto out;
    }
    RtlZeroMemory(rx->PostedBufs, postedBytes);

    status = A222CreateRxBufferPool(
        adapter,
        rx->TqpId,
        rx->RxBufSize,
        rx->DescCount,
        &rx->BufferPool
    );
    if (!NT_SUCCESS(status)) {
        A222LogError("A222CreateRxBufferPool(q=%u) failed: 0x%08lx\n", rx->TqpId, status);
        goto out;
    }

    {
        KIRQL oldIrql;
        KeAcquireSpinLock(&adapter->RingStateLock, &oldIrql);
        adapter->RxQueues[rx->TqpId] = rx;
        KeReleaseSpinLock(&adapter->RingStateLock, oldIrql);
    }

    A222LogInfo(
        "Created RX queue %u: descCount=%u poolBufs=%lu pktRing=%u fragRing=%u rxBuf=%u bdType=%lu csumExt=%u hashExt=%u vlanExt=%u rscExt=%u\n",
        rx->TqpId,
        rx->DescCount,
        rx->BufferPool->TotalBuffers,
        NetRingCollectionGetPacketRing(rx->Rings)->NumberOfElements,
        fr->NumberOfElements,
        rx->RxBufSize,
        rx->RxBdLenType,
        rx->ChecksumExt.Enabled ? 1u : 0u,
        rx->HashExt.Enabled ? 1u : 0u,
        rx->Ieee8021QExt.Enabled ? 1u : 0u,
        rx->RscExt.Enabled ? 1u : 0u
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
    if (rx->BufferPool != NULL) {
        InterlockedExchange(&rx->BufferPool->RefillNeeded, 0);
    }

    KeWaitForSingleObject(&adapter->MacStateLock, Executive, KernelMode, FALSE, NULL);

    A222EnsureVectorBound(adapter, rx->TqpId);

    // Refcount MAC enable at PASSIVE_LEVEL before RING_EN_REG = 1 (no DMA until RING_EN_REG = 1).
    if (!rx->Started) {
        rx->Started = TRUE;
        if (adapter->ActiveQueueStartCount == 0u || !adapter->MacEnabled) {
            NTSTATUS status = A222SetMacMode(adapter, TRUE);
            if (!NT_SUCCESS(status)) {
                A222LogError("EvtRxQueueStart: A222SetMacMode(TRUE) failed: 0x%08lx\n", status);
                TraceError(
                    TraceLoggingPointer(adapter, "Adapter"),
                    TraceLoggingString("A222SetMacMode(TRUE) failed", "Error"),
                    TraceLoggingNTStatus(status, "Status")
                );
            }
        }
        adapter->ActiveQueueStartCount++;
    }

    KeAcquireSpinLock(&adapter->RingStateLock, &oldIrql);
    adapter->RxQueues[rx->TqpId] = rx;
    KeReleaseSpinLock(&adapter->RingStateLock, oldIrql);

    USHORT txDescCount = A222ComputeTxDescCount(adapter);
    BOOLEAN parkedRestartNeeded = FALSE;
    KeAcquireSpinLock(&tqp->Lock, &oldIrql);
    if (tqp->RxParked) {
        // RX was parked while peer TX stayed active; HW RX_RING_TAIL / FBDNUM cannot
        // be reset independently of active TX without 0x0B22, so request a clean restart.
        parkedRestartNeeded = TRUE;
        KeReleaseSpinLock(&tqp->Lock, oldIrql);
    } else {
        RtlZeroMemory(tqp->RxDesc, (SIZE_T)rx->DescCount * sizeof(A222PacketDesc));
        KeMemoryBarrier();
        A222WriteReg(adapter, tqpOffset + A222_TQP_RX_RING_BASEADDR_REG_L, tqp->RxDescAddr.LowPart);
        A222WriteReg(adapter, tqpOffset + A222_TQP_RX_RING_BASEADDR_REG_H, (ULONG)tqp->RxDescAddr.HighPart);
        A222WriteReg(adapter, tqpOffset + A222_TQP_RX_RING_BD_NUM_REG, (ULONG)(rx->DescCount / 8u - 1u));
        A222WriteReg(adapter, tqpOffset + A222_TQP_RX_RING_BD_LEN_REG, rx->RxBdLenType);
        // Do NOT write RX_RING_HEAD_REG at init: after TQP reset, HW sets FBDNUM = BD_NUM.

        if (!tqp->TxStarted && !tqp->RingEnabled && txDescCount >= A222_MIN_TQP_DESC_NUM) {
            A222ProgramTxRingRegs(adapter, rx->TqpId, txDescCount);
            tqp->TxDescCount = txDescCount;
            tqp->HwTxNextToUse = 0u;
        }
        tqp->RxDescCount = rx->DescCount;
        tqp->RxStarted = TRUE;
        KeReleaseSpinLock(&tqp->Lock, oldIrql);
    }

    KeReleaseMutex(&adapter->MacStateLock, FALSE);

    if (parkedRestartNeeded) {
        A222LogError(
            "EvtRxQueueStart: TQP %u RX was parked under active TX; requesting clean restart\n",
            rx->TqpId
        );
        if (adapter->WdfDevice != NULL) {
            WdfDeviceSetFailed(adapter->WdfDevice, WdfDeviceFailedAttemptRestart);
        }
        return;
    }

    A222LogInfo(
        "RX queue %u started: descCount=%u rxBuf=%u bdType=%lu rxPa=0x%016llx\n",
        rx->TqpId,
        rx->DescCount,
        rx->RxBufSize,
        rx->RxBdLenType,
        (unsigned long long)tqp->RxDescAddr.QuadPart
    );
}

_Use_decl_annotations_
static VOID EvtRxQueueAdvance(
    NETPACKETQUEUE queue
) {
    A222_RX_QUEUE *rx = A222GetRxQueueContext(queue);
    A222_ADAPTER *adapter = rx->Adapter;
    A222_RX_BUFFER_POOL *pool = rx->BufferPool;
    if (adapter->ConfRegBase == NULL || adapter->TQPs == NULL || pool == NULL || rx->PostedBufs == NULL) {
        return;
    }

    A222TQP *tqp = &adapter->TQPs[rx->TqpId];
    InterlockedIncrement(&tqp->PollInFlight);
    if (InterlockedCompareExchange(&adapter->SelftestActive, 0, 0) != 0) {
        InterlockedDecrement(&tqp->PollInFlight);
        return;
    }

    ULONG tqpOffset = A222TqpRegOffset(rx->TqpId);
    NET_RING *pr = NetRingCollectionGetPacketRing(rx->Rings);
    NET_RING *fr = NetRingCollectionGetFragmentRing(rx->Rings);

    // Case 1: Initial prime — populate all rx->DescCount BDs from driver RX buffer pool
    // before enabling shared RING_EN_REG = 1.
    if (!rx->Primed) {
        for (;;) {
            USHORT primed = 0u;
            BOOLEAN exhausted = FALSE;
            for (USHORT i = 0u; i < rx->DescCount; i++) {
                PSLIST_ENTRY entry = InterlockedPopEntrySList(&pool->FreeList);
                if (entry == NULL) {
                    A222LogError(
                        "RX queue %u: buffer pool exhausted during prime (%u/%u)\n",
                        rx->TqpId,
                        primed,
                        rx->DescCount
                    );
                    A222ReclaimPostedRxBuffers(rx);
                    exhausted = TRUE;
                    break;
                }
                A222_RX_BUFFER *buf = CONTAINING_RECORD(entry, A222_RX_BUFFER, ListEntry);
                rx->PostedBufs[i] = buf;
                A222PacketDesc *d = &tqp->RxDesc[i];
                d->addr = (UINT64)buf->Pa.QuadPart;
                d->rx.bdBaseInfo = 0u;
                primed++;
            }

            if (!exhausted) {
                InterlockedExchange(&pool->RefillNeeded, 0);
                break;
            }

            InterlockedExchange(&pool->RefillNeeded, 1);
            KeMemoryBarrier();
            if (QueryDepthSList(&pool->FreeList) < rx->DescCount) {
                goto out;
            }
        }

        rx->NextToUse = 0u;
        rx->NextToClean = 0u;
        rx->PostedCount = rx->DescCount;
        rx->Primed = TRUE;

        KeMemoryBarrier();

        // Do NOT write RX_RING_HEAD_REG on initial prime: HW already initialized FBDNUM = rx->DescCount.
        KIRQL oldIrql;
        ULONG deferredTx = 0u;
        KeAcquireSpinLock(&tqp->Lock, &oldIrql);
        ULONG en = A222ReadReg(adapter, tqpOffset + A222_RING_EN_REG);
        A222WriteReg(adapter, tqpOffset + A222_RING_EN_REG, en | 1u);
        tqp->RingEnabled = TRUE;
        if (tqp->DeferredTxDoorbell > 0u) {
            deferredTx = tqp->DeferredTxDoorbell;
            A222WriteReg(adapter, tqpOffset + A222_TQP_TX_RING_TAIL_REG, deferredTx);
            tqp->DeferredTxDoorbell = 0u;
        }
        KeReleaseSpinLock(&tqp->Lock, oldIrql);

        A222SetDataVectorMask(adapter, A222TqpVectorId(rx->TqpId), TRUE);

        A222LogInfo(
            "RX queue %u primed (%u BDs) & TQP ring enabled (deferredTx=%lu)\n",
            rx->TqpId,
            rx->DescCount,
            deferredTx
        );
        goto out;
    }

    // Case 2: Steady-state drain — zero-copy Multi-BD RX Scatter-Gather (1..A222_MAX_RX_BD_PER_PKT).
    ULONG64 rxBatchPkts = 0u;
    ULONG64 rxBatchBytes = 0u;
    while (rx->PostedCount > 0u &&
           pr->BeginIndex != pr->EndIndex &&
           fr->BeginIndex != fr->EndIndex) {
        USHORT maxScan = (rx->PostedCount < A222_MAX_RX_BD_PER_PKT)
            ? rx->PostedCount
            : (USHORT)A222_MAX_RX_BD_PER_PKT;
        USHORT bdCount = 0u;
        USHORT scanIdx = rx->NextToClean;
        BOOLEAN incomplete = FALSE;
        BOOLEAN foundFe = FALSE;

        for (USHORT k = 0u; k < maxScan; k++) {
            ULONG bdInfo = ReadULongNoFence(&tqp->RxDesc[scanIdx].rx.bdBaseInfo);
            if (!A222RxBdIsValid(bdInfo)) {
                incomplete = TRUE;
                break;
            }
            bdCount++;
            if (A222RxBdIsFe(bdInfo)) {
                foundFe = TRUE;
                break;
            }
            scanIdx = A222RingAdvance(scanIdx, 1u, rx->DescCount);
        }

        if (incomplete || bdCount == 0u) {
            // HW has not finished writing all BDs of this packet yet; retry later without advancing.
            break;
        }

        if (!foundFe && rx->PostedCount < A222_MAX_RX_BD_PER_PKT) {
            break;
        }

        if (NetRingGetRangeCount(fr, fr->BeginIndex, fr->EndIndex) < (UINT32)bdCount) {
            break;
        }

        // ARM64 DMA ordering: barrier after observing VLD==1 on all bdCount BDs
        // before reading DMA-written fields and packet payload.
        KeMemoryBarrier();

        USHORT bdSizes[A222_MAX_RX_BD_PER_PKT] = { 0 };
        A222_RX_BUFFER *pktBufs[A222_MAX_RX_BD_PER_PKT] = { 0 };
        USHORT curIdx = rx->NextToClean;
        USHORT lastIdx = curIdx;
        BOOLEAN bufsOk = TRUE;

        for (USHORT k = 0u; k < bdCount; k++) {
            bdSizes[k] = ReadUShortNoFence(&tqp->RxDesc[curIdx].rx.size);
            pktBufs[k] = rx->PostedBufs[curIdx];
            rx->PostedBufs[curIdx] = NULL;
            if (pktBufs[k] == NULL || bdSizes[k] > rx->RxBufSize) {
                bufsOk = FALSE;
            }
            lastIdx = curIdx;
            curIdx = A222RingAdvance(curIdx, 1u, rx->DescCount);
        }

        A222PacketDesc *lastDesc = &tqp->RxDesc[lastIdx];
        ULONG lastBdInfo = ReadULongNoFence(&lastDesc->rx.bdBaseInfo);
        ULONG l234 = ReadULongNoFence(&lastDesc->rx.l234Info);
        USHORT pktLen = ReadUShortNoFence(&lastDesc->rx.pktLen);
        ULONG rssHash = ReadULongNoFence(&lastDesc->rx.rssHash);
        USHORT rxVlanTag = ReadUShortNoFence(&lastDesc->rx.vlanTag);
        ULONG olInfo = ReadULongNoFence(&lastDesc->rx.olInfo);

        A222RxGroInfo groInfo;
        A222RxGroDecode(lastBdInfo, l234, &groInfo);

        ULONG maxFrameAllowed = groInfo.IsGro
            ? A222_MAX_GRO_PKT_LEN
            : (adapter->MtuSize + ETH_LENGTH_OF_HEADER + 8u);
        if (maxFrameAllowed > 0xFFFFu) {
            maxFrameAllowed = 0xFFFFu;
        }
        USHORT maxTotalLen = (USHORT)maxFrameAllowed;

        UINT8 rxRawPcp = 0u;
        UINT16 rxRawVid = 0u;
        A222Bool rxHasVlan = A222RxVlanDecode(l234, rxVlanTag, olInfo, &rxRawPcp, &rxRawVid);
        UINT8 rxReportPcp = 0u;
        UINT16 rxReportVid = 0u;
        BOOLEAN rxVlanAccepted = A222RxVlanFilter(
            rxHasVlan,
            rxRawPcp,
            rxRawVid,
            adapter->PriorityTaggingEnabled ? A222_TRUE : A222_FALSE,
            adapter->VlanTaggingEnabled ? A222_TRUE : A222_FALSE,
            adapter->StaticVlanId,
            ReadBooleanNoFence(&adapter->PromiscUc) ? A222_TRUE : A222_FALSE,
            &rxReportPcp,
            &rxReportVid
        ) ? TRUE : FALSE;

        BOOLEAN packetValid = (
            foundFe &&
            !rx->DropUntilFe &&
            bufsOk &&
            rxVlanAccepted &&
            !A222RxBdHasError(l234, pktLen, maxTotalLen) &&
            A222RxValidateSgLengths(bdSizes, bdCount, pktLen, rx->RxBufSize, maxTotalLen))
            ? TRUE : FALSE;

        rx->NextToClean = A222RingAdvance(rx->NextToClean, bdCount, rx->DescCount);
        rx->PostedCount = (USHORT)(rx->PostedCount - bdCount);

        if (packetValid) {
            InterlockedAdd(&pool->RefCount, (LONG)bdCount);

            NET_PACKET *pkt = NetRingGetPacketAtIndex(pr, pr->BeginIndex);
            RtlZeroMemory(pkt, sizeof(*pkt));
            pkt->FragmentIndex = fr->BeginIndex;
            pkt->FragmentCount = bdCount;
            pkt->Ignore = 0u;
            pkt->Layout.Layer2Type = NetPacketLayer2TypeEthernet;

            // Attach all bdCount scatter-gather driver buffers zero-copy to this NET_PACKET.
            for (USHORT k = 0u; k < bdCount; k++) {
                UINT32 fIdx = NetRingAdvanceIndex(fr, fr->BeginIndex, (INT32)k);
                NET_FRAGMENT *frag = NetRingGetFragmentAtIndex(fr, fIdx);
                frag->Capacity = rx->RxBufSize;
                frag->ValidLength = bdSizes[k];
                frag->Offset = 0u;

                NET_FRAGMENT_VIRTUAL_ADDRESS *fva =
                    NetExtensionGetFragmentVirtualAddress(&rx->VirtualAddressExt, fIdx);
                fva->VirtualAddress = pktBufs[k]->Va;

                NET_FRAGMENT_RETURN_CONTEXT *retCtx =
                    NetExtensionGetFragmentReturnContext(&rx->ReturnContextExt, fIdx);
                retCtx->Handle = (NET_FRAGMENT_RETURN_CONTEXT_HANDLE)pktBufs[k];
            }

            A222RxCsumResult csumRes;
            A222RxCsumEval(
                lastBdInfo,
                l234,
                olInfo,
                ReadBooleanNoFence(&adapter->RxCsumIPv4Enabled) ? A222_TRUE : A222_FALSE,
                ReadBooleanNoFence(&adapter->RxCsumTcpEnabled) ? A222_TRUE : A222_FALSE,
                ReadBooleanNoFence(&adapter->RxCsumUdpEnabled) ? A222_TRUE : A222_FALSE,
                &csumRes
            );

            // Rev2 HW GRO validates every segment checksum before merging, updates
            // IP length/IPv4 header checksum, and leaves the merged TCP checksum stale.
            // Report valid L3/L4 checksums and RSC count only for non-tunneled,
            // error-free, non-fragmented IPv4(no-opt)/IPv6(no-ext) TCP coalesced frames.
            UINT8 ol4Id = (UINT8)((olInfo >> A222_RXD_OL4ID_SHIFT) & A222_RXD_OL4ID_MASK);
            BOOLEAN validGroTcp = (
                groInfo.IsGro &&
                ol4Id == 0u &&
                !csumRes.IsFrag &&
                (l234 & (A222_RXD_L3E_MASK | A222_RXD_L4E_MASK |
                         A222_RXD_OL3E_MASK | A222_RXD_OL4E_MASK)) == 0u &&
                (csumRes.L3Id == A222_RX_L3_IPV4 || csumRes.L3Id == A222_RX_L3_IPV6) &&
                csumRes.L4Id == A222_RX_L4_TCP)
                ? TRUE : FALSE;

            if (validGroTcp) {
                if (csumRes.L3Id == A222_RX_L3_IPV4) {
                    csumRes.L3Eval = A222_CSUM_EVAL_VALID;
                }
                csumRes.L4Eval = A222_CSUM_EVAL_VALID;
            }

            // Populate Layer3Type & Layer4Type so NetAdapterCx maps NET_PACKET_CHECKSUM
            // and NET_PACKET_RSC into NDIS receive offload info.
            switch (csumRes.L3Id) {
            case A222_RX_L3_IPV4:
                pkt->Layout.Layer3Type = NetPacketLayer3TypeIPv4NoOptions;
                break;
            case A222_RX_L3_IPV4_OPT:
                pkt->Layout.Layer3Type = NetPacketLayer3TypeIPv4WithOptions;
                break;
            case A222_RX_L3_IPV6:
                pkt->Layout.Layer3Type = NetPacketLayer3TypeIPv6NoExtensions;
                break;
            case A222_RX_L3_IPV6_EXT:
                pkt->Layout.Layer3Type = NetPacketLayer3TypeIPv6WithExtensions;
                break;
            default:
                pkt->Layout.Layer3Type = NetPacketLayer3TypeUnspecified;
                break;
            }

            if (pkt->Layout.Layer3Type != NetPacketLayer3TypeUnspecified) {
                if (csumRes.IsFrag) {
                    pkt->Layout.Layer4Type = NetPacketLayer4TypeIPFragment;
                } else if (csumRes.L4Id == A222_RX_L4_TCP) {
                    pkt->Layout.Layer4Type = NetPacketLayer4TypeTcp;
                } else if (csumRes.L4Id == A222_RX_L4_UDP) {
                    pkt->Layout.Layer4Type = NetPacketLayer4TypeUdp;
                } else {
                    pkt->Layout.Layer4Type = NetPacketLayer4TypeUnspecified;
                }
            }

            if (rx->ChecksumExt.Enabled) {
                NET_PACKET_CHECKSUM *pktCsum =
                    NetExtensionGetPacketChecksum(&rx->ChecksumExt, pr->BeginIndex);
                RtlZeroMemory(pktCsum, sizeof(*pktCsum));
                pktCsum->Layer2 = NetPacketRxChecksumEvaluationNotChecked;
                pktCsum->Layer3 = (UINT8)(csumRes.L3Eval & 0x3u);
                pktCsum->Layer4 = (UINT8)(csumRes.L4Eval & 0x3u);
            }

            if (rx->RscExt.Enabled) {
                NET_PACKET_RSC *pktRsc =
                    NetExtensionGetPacketRsc(&rx->RscExt, pr->BeginIndex);
                RtlZeroMemory(pktRsc, sizeof(*pktRsc));
                if (validGroTcp) {
                    pktRsc->TCP.CoalescedSegmentCount = groInfo.GroCount;
                    pktRsc->TCP.DuplicateAckCount = 0u;
                }
            }

            if (rx->HashExt.Enabled) {
                NET_PACKET_HASH *pktHash =
                    NetExtensionGetPacketHash(&rx->HashExt, pr->BeginIndex);
                RtlZeroMemory(pktHash, sizeof(*pktHash));
                if (ReadBooleanNoFence(&adapter->RssEnabled)) {
                    UINT16 protoType = A222RxHashProtocolType(
                        l234,
                        ReadULongNoFence(&adapter->RssProtocolType)
                    );
                    pktHash->ProtocolType = protoType;
                    pktHash->HashValue = (protoType != NetPacketHashProtocolTypeNone) ? rssHash : 0u;
                } else {
                    pktHash->ProtocolType = NetPacketHashProtocolTypeNone;
                    pktHash->HashValue = 0u;
                }
            }

            if (rx->Ieee8021QExt.Enabled) {
                NET_PACKET_IEEE8021Q *pktVlan =
                    NetExtensionGetPacketIeee8021Q(&rx->Ieee8021QExt, pr->BeginIndex);
                RtlZeroMemory(pktVlan, sizeof(*pktVlan));
                if (rxHasVlan) {
                    pktVlan->PriorityCodePoint = (UINT16)(rxReportPcp & 0x7u);
                    pktVlan->VlanIdentifier = (UINT16)(rxReportVid & 0x0FFFu);
                }
            }

            fr->BeginIndex = NetRingAdvanceIndex(fr, fr->BeginIndex, (INT32)bdCount);
            fr->NextIndex = fr->BeginIndex;
            pr->BeginIndex = NetRingIncrementIndex(pr, pr->BeginIndex);
            pr->NextIndex = pr->BeginIndex;
            rxBatchPkts++;
            rxBatchBytes += pktLen;
        } else {
            // Invalid/filtered packet: return buffers straight to pool without consuming pr/fr.
            for (USHORT k = 0u; k < bdCount; k++) {
                if (pktBufs[k] != NULL) {
                    InterlockedPushEntrySList(&pool->FreeList, &pktBufs[k]->ListEntry);
                }
            }
            rx->DropUntilFe = foundFe ? FALSE : TRUE;
        }
    }

    if (rxBatchPkts > 0u) {
        WriteULong64NoFence(&rx->RxPackets, rx->RxPackets + rxBatchPkts);
        WriteULong64NoFence(&rx->RxBytes, rx->RxBytes + rxBatchBytes);
    }

    // Case 3: Steady-state refill — pop fresh buffers from pool & ring incremental RX_RING_HEAD_REG.
    for (;;) {
        ULONG refilled = 0u;
        while (rx->PostedCount < rx->DescCount) {
            PSLIST_ENTRY entry = InterlockedPopEntrySList(&pool->FreeList);
            if (entry == NULL) {
                break;
            }
            A222_RX_BUFFER *buf = CONTAINING_RECORD(entry, A222_RX_BUFFER, ListEntry);
            rx->PostedBufs[rx->NextToUse] = buf;
            A222PacketDesc *d = &tqp->RxDesc[rx->NextToUse];
            d->addr = (UINT64)buf->Pa.QuadPart;
            d->rx.bdBaseInfo = 0u;

            rx->NextToUse = A222RingAdvance(rx->NextToUse, 1u, rx->DescCount);
            rx->PostedCount++;
            refilled++;
        }

        if (refilled > 0u) {
            KeMemoryBarrier();
            // RX_RING_HEAD_REG takes the incremental count of newly refilled RX BDs.
            A222WriteReg(adapter, tqpOffset + A222_TQP_RX_RING_HEAD_REG, refilled);
        }

        if (rx->PostedCount >= rx->DescCount) {
            InterlockedExchange(&pool->RefillNeeded, 0);
            break;
        }

        // Pool ran dry while OS holds in-flight buffers; publish RefillNeeded then
        // re-check FreeList to close the race with concurrent A222ReturnRxBuffer.
        InterlockedExchange(&pool->RefillNeeded, 1);
        KeMemoryBarrier();
        if (QueryDepthSList(&pool->FreeList) == 0u) {
            break;
        }
    }

out:
    InterlockedDecrement(&tqp->PollInFlight);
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
        if (InterlockedCompareExchange(&adapter->SelftestActive, 0, 0) != 0) {
            return;
        }
        A222SetDataVectorMask(adapter, A222TqpVectorId(rx->TqpId), TRUE);
        KeMemoryBarrier();

        // Re-check RX descriptor ring and pool refill state after unmasking to close
        // both lost-IRQ and lost-ReturnRxBuffer races (including deferred initial prime).
        if (!rx->Primed && rx->BufferPool != NULL &&
            QueryDepthSList(&rx->BufferPool->FreeList) >= rx->DescCount) {
            A222RxQueueNotify(rx);
            return;
        }
        if (rx->Primed && rx->PostedCount < rx->DescCount &&
            rx->BufferPool != NULL && QueryDepthSList(&rx->BufferPool->FreeList) > 0u) {
            A222RxQueueNotify(rx);
            return;
        }

        // Guard against packet/fragment ring exhaustion so we do not livelock when
        // NetAdapterCx has fewer than bdCount free fragment slots available.
        if (rx->Primed && rx->PostedCount > 0u && adapter->TQPs != NULL) {
            A222TQP *tqp = &adapter->TQPs[rx->TqpId];
            const NET_RING *pr = NetRingCollectionGetPacketRing(rx->Rings);
            const NET_RING *fr = NetRingCollectionGetFragmentRing(rx->Rings);
            UINT32 availPkts = NetRingGetRangeCount(pr, pr->BeginIndex, pr->EndIndex);
            UINT32 availFrags = NetRingGetRangeCount(fr, fr->BeginIndex, fr->EndIndex);

            if (availPkts > 0u && availFrags > 0u) {
                USHORT maxScan = (rx->PostedCount < A222_MAX_RX_BD_PER_PKT)
                    ? rx->PostedCount
                    : (USHORT)A222_MAX_RX_BD_PER_PKT;
                USHORT scanIdx = rx->NextToClean;
                USHORT bdCount = 0u;
                BOOLEAN ready = FALSE;

                for (USHORT k = 0u; k < maxScan; k++) {
                    ULONG bdInfo = ReadULongNoFence(&tqp->RxDesc[scanIdx].rx.bdBaseInfo);
                    if (!A222RxBdIsValid(bdInfo)) {
                        break;
                    }
                    bdCount++;
                    if (A222RxBdIsFe(bdInfo) || (k + 1u == A222_MAX_RX_BD_PER_PKT)) {
                        if (availPkts >= 1u && availFrags >= (UINT32)bdCount) {
                            ready = TRUE;
                        }
                        break;
                    }
                    scanIdx = A222RingAdvance(scanIdx, 1u, rx->DescCount);
                }

                if (ready) {
                    A222RxQueueNotify(rx);
                }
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

    // Stop HW DMA before reclaiming posted RX buffers back to driver pool; preserve
    // any deferred TX doorbell if the peer TX queue is still started.
    A222DisableSharedTqpRing(rx->Adapter, rx->TqpId, FALSE);
    A222ReclaimPostedRxBuffers(rx);

    // Mark all remaining packet slots as ignored and advance packet/fragment rings.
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
    BOOLEAN needMacDisable = FALSE;

    TraceEntry(
        TraceLoggingPointer(adapter, "Adapter"),
        TraceLoggingUInt16(rx->TqpId, "TqpId")
    );

    InterlockedExchange(&rx->NotificationArmed, 0);

    // Clear queue pointer before flushing DPCs to prevent DPC UAF on shared TQP vector.
    KeAcquireSpinLock(&adapter->RingStateLock, &oldIrql);
    if (adapter->RxQueues[rx->TqpId] == rx) {
        adapter->RxQueues[rx->TqpId] = NULL;
    }
    KeReleaseSpinLock(&adapter->RingStateLock, oldIrql);

    KeWaitForSingleObject(&adapter->MacStateLock, Executive, KernelMode, FALSE, NULL);

    KeAcquireSpinLock(&tqp->Lock, &oldIrql);
    tqp->RxStarted = FALSE;
    txStillStarted = tqp->TxStarted;
    BOOLEAN reenabledForTxOnly = FALSE;
    if (!txStillStarted) {
        tqp->DeferredTxDoorbell = 0u;
        if (adapter->ConfRegBase != NULL) {
            ULONG en = A222ReadReg(adapter, tqpOffset + A222_RING_EN_REG);
            if ((en & 1u) != 0u) {
                A222WriteReg(adapter, tqpOffset + A222_RING_EN_REG, en & ~1u);
                (VOID)A222ReadReg(adapter, tqpOffset + A222_RING_EN_REG);
            }
        }
        tqp->RingEnabled = FALSE;
        tqp->RxParked = FALSE;
    } else if (!tqp->RingEnabled &&
               adapter->ConfRegBase != NULL &&
               adapter->DummyRxSinkPa.QuadPart != 0) {
        // EvtRxQueueCancel disabled RING_EN_REG before returning RX buffers; park RX
        // onto DummyRxSinkPa and re-enable shared RING_EN_REG so TX[TqpId] keeps running.
        A222ProgramRxRingParked(adapter, rx->TqpId);
        ULONG en = A222ReadReg(adapter, tqpOffset + A222_RING_EN_REG);
        A222WriteReg(adapter, tqpOffset + A222_RING_EN_REG, en | 1u);
        tqp->RingEnabled = TRUE;
        if (tqp->DeferredTxDoorbell > 0u) {
            A222WriteReg(adapter, tqpOffset + A222_TQP_TX_RING_TAIL_REG, tqp->DeferredTxDoorbell);
            tqp->DeferredTxDoorbell = 0u;
        }
        reenabledForTxOnly = TRUE;
    }
    KeReleaseSpinLock(&tqp->Lock, oldIrql);

    if (!txStillStarted) {
        A222SetDataVectorMask(adapter, A222TqpVectorId(rx->TqpId), FALSE);
    } else if (reenabledForTxOnly) {
        A222SetDataVectorMask(adapter, A222TqpVectorId(rx->TqpId), TRUE);
    }
    KeFlushQueuedDpcs();

    rx->NextToUse = 0u;
    rx->NextToClean = 0u;
    rx->PostedCount = 0u;
    rx->Primed = FALSE;
    rx->DropUntilFe = FALSE;

    if (rx->Started) {
        rx->Started = FALSE;
        if (adapter->ActiveQueueStartCount > 0u) {
            adapter->ActiveQueueStartCount--;
        }
        if (adapter->ActiveQueueStartCount == 0u) {
            needMacDisable = TRUE;
        }
    }

    if (needMacDisable) {
        NTSTATUS status = A222SetMacMode(adapter, FALSE);
        if (!NT_SUCCESS(status)) {
            A222LogError("EvtRxQueueStop: A222SetMacMode(FALSE) failed: 0x%08lx\n", status);
        }
    }

    if (!txStillStarted) {
        A222FinalizeTqpTeardown(adapter, rx->TqpId);
    }

    KeReleaseMutex(&adapter->MacStateLock, FALSE);

    A222LogInfo(
        "RX queue %u stopped (txStillStarted=%u needMacDisable=%u)\n",
        rx->TqpId,
        txStillStarted ? 1u : 0u,
        needMacDisable ? 1u : 0u
    );
}

_Use_decl_annotations_
static VOID EvtRxQueueCleanup(
    WDFOBJECT object
) {
    NETPACKETQUEUE queue = (NETPACKETQUEUE)object;
    A222_RX_QUEUE *rx = A222GetRxQueueContext(queue);

    if (rx->Adapter != NULL && rx->TqpId < A222_MAX_QUEUES) {
        KIRQL oldIrql;
        KeAcquireSpinLock(&rx->Adapter->RingStateLock, &oldIrql);
        if (rx->Adapter->RxQueues[rx->TqpId] == rx) {
            rx->Adapter->RxQueues[rx->TqpId] = NULL;
        }
        KeReleaseSpinLock(&rx->Adapter->RingStateLock, oldIrql);
    }

    A222ReclaimPostedRxBuffers(rx);

    A222_RX_BUFFER_POOL *pool = rx->BufferPool;
    rx->BufferPool = NULL;
    if (pool != NULL) {
        A222_ADAPTER *adapter = pool->Adapter;
        InterlockedExchange(&pool->RefillNeeded, 0);
        // Mark retired BEFORE dropping queue reference; pool is already tracked on
        // adapter->RxPools and will be freed strictly at PASSIVE_LEVEL by the reaper
        // work item or ReleaseHardware (never calling FreeCommonBuffer at DISPATCH_LEVEL).
        InterlockedExchange(&pool->Retired, 1);
        if (InterlockedDecrement(&pool->RefCount) == 0) {
            A222ScheduleRxPoolReap(adapter);
        }
    }
}

/* ============================================================================
 * DPC Notification & Query Helpers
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

_Use_decl_annotations_
USHORT A222RxQueueGetTqpId(
    NETPACKETQUEUE queue
) {
    A222_RX_QUEUE *rx = A222GetRxQueueContext(queue);
    return rx->TqpId;
}

_Use_decl_annotations_
VOID A222TxQueueGetDimStats(
    const A222_TX_QUEUE *txQueue,
    ULONG64 *outPackets,
    ULONG64 *outBytes
) {
    if (txQueue != NULL) {
        *outPackets = ReadULong64NoFence(&txQueue->TxPackets);
        *outBytes = ReadULong64NoFence(&txQueue->TxBytes);
    } else {
        *outPackets = 0ULL;
        *outBytes = 0ULL;
    }
}

_Use_decl_annotations_
VOID A222RxQueueGetDimStats(
    const A222_RX_QUEUE *rxQueue,
    ULONG64 *outPackets,
    ULONG64 *outBytes
) {
    if (rxQueue != NULL) {
        *outPackets = ReadULong64NoFence(&rxQueue->RxPackets);
        *outBytes = ReadULong64NoFence(&rxQueue->RxBytes);
    } else {
        *outPackets = 0ULL;
        *outBytes = 0ULL;
    }
}
