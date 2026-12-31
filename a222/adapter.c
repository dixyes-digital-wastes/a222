#include "precomp.h"

#include <netadaptercx.h>

#include "a222_magics.h"
#include "trace.h"
#include "device.h"
#include "hw_init.h"
#include "queue.h"
#include "a222_proto.h"

C_ASSERT(NetAdapterReceiveScalingProtocolTypeIPv4 == A222_RSS_PROTO_IPV4);
C_ASSERT(NetAdapterReceiveScalingProtocolTypeIPv4Options == A222_RSS_PROTO_IPV4_OPTIONS);
C_ASSERT(NetAdapterReceiveScalingProtocolTypeIPv6 == A222_RSS_PROTO_IPV6);
C_ASSERT(NetAdapterReceiveScalingProtocolTypeIPv6Extensions == A222_RSS_PROTO_IPV6_EXT);
C_ASSERT(NetAdapterReceiveScalingProtocolTypeTcp == A222_RSS_PROTO_TCP);
C_ASSERT(NetAdapterReceiveScalingProtocolTypeUdp == A222_RSS_PROTO_UDP);

static EVT_NET_ADAPTER_SET_RECEIVE_FILTER EvtSetReceiveFilter;
static EVT_NET_ADAPTER_OFFLOAD_SET_TX_CHECKSUM EvtAdapterOffloadSetTxChecksum;
static EVT_NET_ADAPTER_OFFLOAD_SET_RX_CHECKSUM EvtAdapterOffloadSetRxChecksum;
static EVT_NET_ADAPTER_OFFLOAD_SET_GSO EvtAdapterOffloadSetGso;
static EVT_NET_ADAPTER_OFFLOAD_SET_RSC EvtAdapterOffloadSetRsc;
static EVT_NET_ADAPTER_RECEIVE_SCALING_ENABLE EvtAdapterReceiveScalingEnable;
static EVT_NET_ADAPTER_RECEIVE_SCALING_DISABLE EvtAdapterReceiveScalingDisable;
static EVT_NET_ADAPTER_RECEIVE_SCALING_SET_HASH_SECRET_KEY EvtAdapterReceiveScalingSetHashSecretKey;
static EVT_NET_ADAPTER_RECEIVE_SCALING_SET_INDIRECTION_ENTRIES EvtAdapterReceiveScalingSetIndirectionEntries;

NTSTATUS
InitializeAdapterContext(
    _In_ A222_ADAPTER *adapter,
    _In_ WDFDEVICE device,
    _In_ NETADAPTER netAdapter
) {
    NTSTATUS status = STATUS_SUCCESS;

    adapter->NetAdapter = netAdapter;
    adapter->WdfDevice = device;
    InitializeListHead(&adapter->RxPools);
    KeInitializeSpinLock(&adapter->RingStateLock);
    KeInitializeMutex(&adapter->MacStateLock, 0u);
    A222RasInitState(&adapter->Ras);
    A222LedStateInitKernel(&adapter->LedState);
    A222ClearLedHoldersLocked(adapter);
    adapter->DimEnabled = FALSE;
    for (ULONG q = 0u; q < A222_MAX_QUEUES; q++) {
        A222DimInit(&adapter->RxDim[q], 0u);
        A222DimInit(&adapter->TxDim[q], 1u);
        adapter->DataVectorEvents[q] = 0ULL;
    }

    A222GetDeviceContext(device)->Adapter = adapter;

    return status;
}

_Use_decl_annotations_
NTSTATUS
EvtAdapterCreateTxQueue(
    _In_ NETADAPTER netAdapter,
    _Inout_ NETTXQUEUE_INIT *txQueueInit
) {
    TraceEntry(
        TraceLoggingNetAdapter(netAdapter)
    );

    A222_ADAPTER *adapter = A222GetAdapterContext(netAdapter);
    NTSTATUS status = A222CreateTxQueue(adapter, txQueueInit);

    TraceExitResult(status);
    return status;
}

_Use_decl_annotations_
NTSTATUS
EvtAdapterCreateRxQueue(
    _In_ NETADAPTER netAdapter,
    _Inout_ NETRXQUEUE_INIT *rxQueueInit
) {
    TraceEntry(
        TraceLoggingNetAdapter(netAdapter)
    );

    A222_ADAPTER *adapter = A222GetAdapterContext(netAdapter);
    NTSTATUS status = A222CreateRxQueue(adapter, rxQueueInit);

    TraceExitResult(status);
    return status;
}

_Use_decl_annotations_
static VOID EvtSetReceiveFilter(
    NETADAPTER netAdapter,
    NETRECEIVEFILTER receiveFilter
) {
    TraceEntry(
        TraceLoggingNetAdapter(netAdapter),
        TraceLoggingPointer(receiveFilter, "ReceiveFilter")
    );

    A222_ADAPTER *adapter = A222GetAdapterContext(netAdapter);
    NET_PACKET_FILTER_FLAGS flags = NetReceiveFilterGetPacketFilter(receiveFilter);
    SIZE_T mcCount = 0u;
    const NET_ADAPTER_LINK_LAYER_ADDRESS *mcList = NULL;

    if ((flags & NetPacketFilterFlagMulticast) != 0) {
        mcCount = NetReceiveFilterGetMulticastAddressCount(receiveFilter);
        mcList = NetReceiveFilterGetMulticastAddressList(receiveFilter);
    }

    BOOLEAN mcOverflow = FALSE;
    NTSTATUS mcStatus = A222SyncMulticastList(adapter, mcList, mcCount, &mcOverflow);
    if (!NT_SUCCESS(mcStatus)) {
        A222LogError(
            "EvtSetReceiveFilter: A222SyncMulticastList(count=%llu) failed: 0x%08lx\n",
            (unsigned long long)mcCount,
            mcStatus
        );
        if ((flags & NetPacketFilterFlagMulticast) != 0) {
            mcOverflow = TRUE;
        }
    }

    BOOLEAN promisc = (flags & NetPacketFilterFlagPromiscuous) != 0 ? TRUE : FALSE;
    BOOLEAN mcPromisc = (promisc ||
        (flags & NetPacketFilterFlagAllMulticast) != 0 ||
        mcOverflow) ? TRUE : FALSE;
    BOOLEAN bc = (promisc || (flags & NetPacketFilterFlagBroadcast) != 0) ? TRUE : FALSE;

    NTSTATUS status = A222SetPromiscMode(adapter, promisc, mcPromisc, bc);
    if (!NT_SUCCESS(status)) {
        A222LogError("EvtSetReceiveFilter failed (flags=0x%x): 0x%08lx\n", (unsigned int)flags, status);
    } else {
        A222LogInfo(
            "ReceiveFilter updated: flags=0x%x mcCount=%llu mcOverflow=%u (uc=%u mc=%u bc=%u)\n",
            (unsigned int)flags,
            (unsigned long long)mcCount,
            mcOverflow ? 1u : 0u,
            promisc ? 1u : 0u,
            mcPromisc ? 1u : 0u,
            bc ? 1u : 0u
        );
    }
}

_Use_decl_annotations_
static VOID EvtAdapterOffloadSetTxChecksum(
    NETADAPTER netAdapter,
    NETOFFLOAD offload
) {
    A222_ADAPTER *adapter = A222GetAdapterContext(netAdapter);
    BOOLEAN ipv4 = NetOffloadIsTxChecksumIPv4Enabled(offload);
    BOOLEAN tcp = NetOffloadIsTxChecksumTcpEnabled(offload);
    BOOLEAN udp = NetOffloadIsTxChecksumUdpEnabled(offload);

    WriteBooleanNoFence(&adapter->TxCsumIPv4Enabled, ipv4);
    WriteBooleanNoFence(&adapter->TxCsumTcpEnabled, tcp);
    WriteBooleanNoFence(&adapter->TxCsumUdpEnabled, udp);

    A222LogInfo(
        "TX checksum offload updated: IPv4=%u TCP=%u UDP=%u\n",
        ipv4 ? 1u : 0u,
        tcp ? 1u : 0u,
        udp ? 1u : 0u
    );
}

static VOID A222UpdateHwGroState(
    _In_ A222_ADAPTER *adapter
) {
    BOOLEAN rscV4 = ReadBooleanNoFence(&adapter->RxRscIPv4Enabled);
    BOOLEAN rscV6 = ReadBooleanNoFence(&adapter->RxRscIPv6Enabled);
    BOOLEAN csumV4 = ReadBooleanNoFence(&adapter->RxCsumIPv4Enabled);
    BOOLEAN csumTcp = ReadBooleanNoFence(&adapter->RxCsumTcpEnabled);

    // Rev2 command 0x0C10 has a single global GRO enable bit covering both IPv4
    // and IPv6, and HW GRO leaves the merged TCP checksum stale (requiring RX
    // IPv4+TCP checksum offload so tcpip.sys accepts HW-validated coalesced segments).
    BOOLEAN wantHwGro = (rscV4 && rscV6 && csumV4 && csumTcp) ? TRUE : FALSE;
    if (wantHwGro != adapter->HwGroEnabled) {
        NTSTATUS status = A222SetHwGro(adapter, wantHwGro);
        if (!NT_SUCCESS(status)) {
            A222LogError(
                "A222UpdateHwGroState: A222SetHwGro(%u) failed: 0x%08lx\n",
                wantHwGro ? 1u : 0u,
                status
            );
        }
    }
}

_Use_decl_annotations_
static VOID EvtAdapterOffloadSetRxChecksum(
    NETADAPTER netAdapter,
    NETOFFLOAD offload
) {
    A222_ADAPTER *adapter = A222GetAdapterContext(netAdapter);
    BOOLEAN ipv4 = NetOffloadIsRxChecksumIPv4Enabled(offload);
    BOOLEAN tcp = NetOffloadIsRxChecksumTcpEnabled(offload);
    BOOLEAN udp = NetOffloadIsRxChecksumUdpEnabled(offload);

    WriteBooleanNoFence(&adapter->RxCsumIPv4Enabled, ipv4);
    WriteBooleanNoFence(&adapter->RxCsumTcpEnabled, tcp);
    WriteBooleanNoFence(&adapter->RxCsumUdpEnabled, udp);

    A222UpdateHwGroState(adapter);

    A222LogInfo(
        "RX checksum offload updated: IPv4=%u TCP=%u UDP=%u (HW GRO=%u)\n",
        ipv4 ? 1u : 0u,
        tcp ? 1u : 0u,
        udp ? 1u : 0u,
        adapter->HwGroEnabled ? 1u : 0u
    );
}

_Use_decl_annotations_
static VOID EvtAdapterOffloadSetGso(
    NETADAPTER netAdapter,
    NETOFFLOAD offload
) {
    A222_ADAPTER *adapter = A222GetAdapterContext(netAdapter);
    BOOLEAN lsoV4 = NetOffloadIsLsoIPv4Enabled(offload);
    BOOLEAN lsoV6 = NetOffloadIsLsoIPv6Enabled(offload);

    WriteBooleanNoFence(&adapter->TxGsoIPv4Enabled, lsoV4);
    WriteBooleanNoFence(&adapter->TxGsoIPv6Enabled, lsoV6);

    A222LogInfo(
        "GSO offload updated: LSOv4=%u LSOv6=%u\n",
        lsoV4 ? 1u : 0u,
        lsoV6 ? 1u : 0u
    );
}

_Use_decl_annotations_
static VOID EvtAdapterOffloadSetRsc(
    NETADAPTER netAdapter,
    NETOFFLOAD offload
) {
    A222_ADAPTER *adapter = A222GetAdapterContext(netAdapter);
    BOOLEAN rscV4 = NetOffloadIsTcpRscIPv4Enabled(offload);
    BOOLEAN rscV6 = NetOffloadIsTcpRscIPv6Enabled(offload);

    WriteBooleanNoFence(&adapter->RxRscIPv4Enabled, rscV4);
    WriteBooleanNoFence(&adapter->RxRscIPv6Enabled, rscV6);

    A222UpdateHwGroState(adapter);

    A222LogInfo(
        "RSC offload updated: IPv4=%u IPv6=%u -> HW GRO=%u\n",
        rscV4 ? 1u : 0u,
        rscV6 ? 1u : 0u,
        adapter->HwGroEnabled ? 1u : 0u
    );
}

_Use_decl_annotations_
static NTSTATUS EvtAdapterReceiveScalingEnable(
    NETADAPTER netAdapter,
    NET_ADAPTER_RECEIVE_SCALING_HASH_TYPE hashType,
    NET_ADAPTER_RECEIVE_SCALING_PROTOCOL_TYPE protocolType
) {
    TraceEntry(
        TraceLoggingNetAdapter(netAdapter),
        TraceLoggingHexUInt32((UINT32)hashType, "HashType"),
        TraceLoggingHexUInt32((UINT32)protocolType, "ProtocolType")
    );

    A222_ADAPTER *adapter = A222GetAdapterContext(netAdapter);
    if ((hashType & NetAdapterReceiveScalingHashTypeToeplitz) == 0) {
        A222LogError("EvtAdapterReceiveScalingEnable: unsupported hashType=0x%x\n", (unsigned int)hashType);
        TraceExitResult(STATUS_NOT_SUPPORTED);
        return STATUS_NOT_SUPPORTED;
    }

    NTSTATUS status = A222SetRssConfig(
        adapter,
        TRUE,
        (ULONG)protocolType,
        adapter->ActiveQueueCount
    );
    if (!NT_SUCCESS(status)) {
        A222LogError(
            "EvtAdapterReceiveScalingEnable failed (hash=0x%x proto=0x%x queues=%u): 0x%08lx\n",
            (unsigned int)hashType,
            (unsigned int)protocolType,
            adapter->ActiveQueueCount,
            status
        );
    } else {
        A222LogInfo(
            "RSS enabled: hash=0x%x proto=0x%x queues=%u\n",
            (unsigned int)hashType,
            (unsigned int)protocolType,
            adapter->ActiveQueueCount
        );
    }

    TraceExitResult(status);
    return status;
}

_Use_decl_annotations_
static VOID EvtAdapterReceiveScalingDisable(
    NETADAPTER netAdapter
) {
    TraceEntry(
        TraceLoggingNetAdapter(netAdapter)
    );

    A222_ADAPTER *adapter = A222GetAdapterContext(netAdapter);
    NTSTATUS status = A222SetRssConfig(adapter, FALSE, 0u, 1u);
    if (!NT_SUCCESS(status)) {
        A222LogError("EvtAdapterReceiveScalingDisable failed: 0x%08lx\n", status);
    } else {
        A222LogInfo("RSS disabled\n");
    }
}

_Use_decl_annotations_
static NTSTATUS EvtAdapterReceiveScalingSetHashSecretKey(
    NETADAPTER netAdapter,
    const NET_ADAPTER_RECEIVE_SCALING_HASH_SECRET_KEY *hashSecretKey
) {
    TraceEntry(
        TraceLoggingNetAdapter(netAdapter)
    );

    A222_ADAPTER *adapter = A222GetAdapterContext(netAdapter);
    if (hashSecretKey == NULL ||
        hashSecretKey->Key == NULL ||
        hashSecretKey->Length != A222_RSS_KEY_SIZE) {
        A222LogError(
            "EvtAdapterReceiveScalingSetHashSecretKey: invalid key len=%llu (expected %u)\n",
            hashSecretKey != NULL ? (unsigned long long)hashSecretKey->Length : 0ULL,
            A222_RSS_KEY_SIZE
        );
        TraceExitResult(STATUS_INVALID_PARAMETER);
        return STATUS_INVALID_PARAMETER;
    }

    NTSTATUS status = A222SetRssHashKey(adapter, hashSecretKey->Key, hashSecretKey->Length);
    if (!NT_SUCCESS(status)) {
        A222LogError("EvtAdapterReceiveScalingSetHashSecretKey failed: 0x%08lx\n", status);
    } else {
        A222LogInfo("RSS hash secret key updated (%llu bytes)\n", (unsigned long long)hashSecretKey->Length);
    }

    TraceExitResult(status);
    return status;
}

_Use_decl_annotations_
static NTSTATUS EvtAdapterReceiveScalingSetIndirectionEntries(
    NETADAPTER netAdapter,
    NET_ADAPTER_RECEIVE_SCALING_INDIRECTION_ENTRIES *indirectionEntries
) {
    TraceEntry(
        TraceLoggingNetAdapter(netAdapter)
    );

    A222_ADAPTER *adapter = A222GetAdapterContext(netAdapter);
    if (indirectionEntries == NULL ||
        (indirectionEntries->Length > 0u && indirectionEntries->Entries == NULL)) {
        TraceExitResult(STATUS_INVALID_PARAMETER);
        return STATUS_INVALID_PARAMETER;
    }

    if (indirectionEntries->Length == 0u) {
        TraceExitResult(STATUS_SUCCESS);
        return STATUS_SUCCESS;
    }

    // SynchronizeSetIndirectionEntries = TRUE serializes RSS callbacks, so we can
    // stage the updated indirection table in adapter->RssIndirScratch without
    // allocating 1 KB on the DISPATCH_LEVEL kernel stack.
    USHORT *newTable = adapter->RssIndirScratch;
    RtlCopyMemory(newTable, adapter->RssIndirTable, sizeof(adapter->RssIndirScratch));

    for (SIZE_T i = 0u; i < indirectionEntries->Length; i++) {
        NET_ADAPTER_RECEIVE_SCALING_INDIRECTION_ENTRY *entry = &indirectionEntries->Entries[i];
        if (entry->Index >= A222_RSS_INDIR_TABLE_SIZE || entry->PacketQueue == NULL) {
            entry->Status = STATUS_INVALID_PARAMETER;
            TraceExitResult(STATUS_INVALID_PARAMETER);
            return STATUS_INVALID_PARAMETER;
        }

        USHORT qid = A222RxQueueGetTqpId(entry->PacketQueue);
        if (qid >= adapter->ActiveQueueCount) {
            entry->Status = STATUS_INVALID_PARAMETER;
            TraceExitResult(STATUS_INVALID_PARAMETER);
            return STATUS_INVALID_PARAMETER;
        }

        newTable[entry->Index] = qid;
    }

    NTSTATUS status = A222SetRssIndirTable(adapter, newTable, A222_RSS_INDIR_TABLE_SIZE);
    for (SIZE_T i = 0u; i < indirectionEntries->Length; i++) {
        indirectionEntries->Entries[i].Status = status;
    }
    if (!NT_SUCCESS(status)) {
        A222LogError("EvtAdapterReceiveScalingSetIndirectionEntries failed: 0x%08lx\n", status);
        TraceExitResult(status);
        return status;
    }

    TraceExitResult(STATUS_SUCCESS);
    return STATUS_SUCCESS;
}

static inline ULONG64 GetMaxSpeedBps(
    _In_ const A222_ADAPTER *adapter
) {
    // Report the NIC's full hardware capability to NetAdapterCx so dynamic
    // 10G -> 25G promotion when a222pll arrives later never exceeds
    // MaximumTxLinkSpeed/MaximumRxLinkSpeed. Strict 10G capping without
    // a222pll is enforced in 0x0309, port shaper, CurrentSpeedMbps, and
    // NetAdapterSetLinkState.
    return A222MaxSpeedBps(adapter->Config.SpeedAbility);
}

_Use_decl_annotations_
VOID A222ReadRegistryConfig(
    A222_ADAPTER *adapter
) {
    // Establish safe defaults before querying registry.
    adapter->ConfiguredMtu = A222_DEFAULT_MTU;
    adapter->MtuSize = A222_DEFAULT_MTU;
    adapter->RxBufSize = A222_RX_BUF_SIZE_2K;
    adapter->RxBdLenType = A222_BD_SIZE_2048_TYPE;
    adapter->PriorityTaggingEnabled = TRUE;
    adapter->VlanTaggingEnabled = TRUE;
    adapter->RxVlanStripEnabled = TRUE;
    adapter->StaticVlanId = 0u;
    adapter->VlanConfigInitialized = TRUE;
    adapter->ConfiguredFlowControl = A222_FLOW_CTRL_RX_TX;
    adapter->ConfiguredTxPause = TRUE;
    adapter->ConfiguredRxPause = TRUE;
    adapter->IntModerationEnabled = TRUE;
    adapter->IntModerationRate = A222_ITR_ADAPTIVE;
    adapter->IntGlRegVal = A222_INT_GL_50K_REG_VAL;
    adapter->DimEnabled = TRUE;
    adapter->ConfiguredSpeedDuplex = A222_SPEED_DUPLEX_AUTO;
    adapter->ConfiguredFecMode = A222_REG_FEC_AUTO;
    adapter->FiberSpeedForced = FALSE;
    adapter->Allow25GWithoutPllHelper = FALSE;
    adapter->Pll25GCapLogged = FALSE;
    adapter->SpeedCappedByPllPolicy = FALSE;
    adapter->Pll25GAcquireDenied = FALSE;
    adapter->Pll25GAcquireRetryCount = 0u;
    adapter->SfpCapRetryCount = 0u;
    adapter->CurrentAddress = adapter->Config.MACAddress;
    adapter->OverrideAddress = FALSE;

    NETCONFIGURATION config = NULL;
    NTSTATUS cfgStatus = NetAdapterOpenConfiguration(
        adapter->NetAdapter,
        WDF_NO_OBJECT_ATTRIBUTES,
        &config
    );
    if (!NT_SUCCESS(cfgStatus)) {
        adapter->RegistryConfigRead = TRUE;
        A222LogInfo(
            "A222ReadRegistryConfig: NetAdapterOpenConfiguration failed: 0x%08lx (using defaults)\n",
            cfgStatus
        );
        return;
    }

    // NetworkAddress (optional locally administered unicast MAC override)
    NET_ADAPTER_LINK_LAYER_ADDRESS overrideAddr = { 0 };
    if (NT_SUCCESS(NetConfigurationQueryLinkLayerAddress(config, &overrideAddr))) {
        if (overrideAddr.Length == 6u &&
            A222MacAddrIsValidUnicast(overrideAddr.Address)) {
            adapter->CurrentAddress = overrideAddr;
            adapter->OverrideAddress = TRUE;
            A222LogInfo(
                "Registry NetworkAddress override: %02x:%02x:%02x:%02x:%02x:%02x\n",
                overrideAddr.Address[0], overrideAddr.Address[1], overrideAddr.Address[2],
                overrideAddr.Address[3], overrideAddr.Address[4], overrideAddr.Address[5]
            );
        } else {
            A222LogError("Registry NetworkAddress invalid (zero or multicast), ignoring\n");
        }
    }

    // *JumboPacket
    DECLARE_CONST_UNICODE_STRING(jumboPacketName, L"*JumboPacket");
    ULONG jumboPacket = 0u;
    if (NT_SUCCESS(NetConfigurationQueryUlong(
            config,
            NET_CONFIGURATION_QUERY_ULONG_NO_FLAGS,
            &jumboPacketName,
            &jumboPacket))) {
        if (jumboPacket >= (A222_DEFAULT_MTU + ETH_LENGTH_OF_HEADER)) {
            ULONG mtu = jumboPacket - ETH_LENGTH_OF_HEADER;
            if (mtu < A222_DEFAULT_MTU) {
                mtu = A222_DEFAULT_MTU;
            }
            if (mtu > A222_MAX_JUMBO_MTU) {
                mtu = A222_MAX_JUMBO_MTU;
            }
            A222PktBufCfg validateCfg;
            if (A222CalcPacketBuffers(
                    adapter->PktBufSize,
                    adapter->TxBufSize,
                    adapter->DvBufSize,
                    A222MtuToMps(mtu),
                    adapter->DcbSupported ? A222_TRUE : A222_FALSE,
                    &validateCfg)) {
                adapter->ConfiguredMtu = mtu;
                adapter->MtuSize = mtu;
                adapter->RxBufSize = (USHORT)((mtu + ETH_LENGTH_OF_HEADER > A222_RX_BUF_SIZE_2K) ?
                    A222_RX_BUF_SIZE_4K : A222_RX_BUF_SIZE_2K);
                adapter->RxBdLenType = (adapter->RxBufSize == A222_RX_BUF_SIZE_4K) ?
                    A222_BD_SIZE_4096_TYPE : A222_BD_SIZE_2048_TYPE;
            } else {
                A222LogError("Registry *JumboPacket MTU=%lu unsupported by HW packet buffers; keeping 1500\n", mtu);
            }
        }
    }

    // *RSS
    DECLARE_CONST_UNICODE_STRING(rssName, L"*RSS");
    ULONG rssCfg = 1u;
    if (NT_SUCCESS(NetConfigurationQueryUlong(
            config,
            NET_CONFIGURATION_QUERY_ULONG_NO_FLAGS,
            &rssName,
            &rssCfg))) {
        if (rssCfg == 0u) {
            adapter->RssSupported = FALSE;
            adapter->ActiveQueueCount = 1u;
            A222LogInfo("Registry *RSS=0: forcing single queue\n");
        }
    }

    // *PriorityVLANTag + VlanID
    ULONG prioVlanCfg = 3u;
    DECLARE_CONST_UNICODE_STRING(prioVlanName, L"*PriorityVLANTag");
    ULONG queriedPrioVlan = 0u;
    if (NT_SUCCESS(NetConfigurationQueryUlong(
            config,
            NET_CONFIGURATION_QUERY_ULONG_NO_FLAGS,
            &prioVlanName,
            &queriedPrioVlan)) &&
        queriedPrioVlan <= 3u) {
        prioVlanCfg = queriedPrioVlan;
    }
    adapter->PriorityTaggingEnabled = ((prioVlanCfg & 1u) != 0u) ? TRUE : FALSE;
    adapter->VlanTaggingEnabled = ((prioVlanCfg & 2u) != 0u) ? TRUE : FALSE;
    adapter->RxVlanStripEnabled = (adapter->PriorityTaggingEnabled || adapter->VlanTaggingEnabled)
        ? TRUE : FALSE;

    USHORT staticVlanId = 0u;
    DECLARE_CONST_UNICODE_STRING(vlanIdName, L"VlanID");
    ULONG queriedVlanId = 0u;
    if (NT_SUCCESS(NetConfigurationQueryUlong(
            config,
            NET_CONFIGURATION_QUERY_ULONG_NO_FLAGS,
            &vlanIdName,
            &queriedVlanId)) &&
        queriedVlanId <= A222_VLAN_MAX_VALID_VID) {
        staticVlanId = (USHORT)queriedVlanId;
    }
    adapter->StaticVlanId = adapter->VlanTaggingEnabled ? staticVlanId : 0u;
    adapter->VlanConfigInitialized = TRUE;

    // *FlowControl (0=Disabled, 1=Tx, 2=Rx, 3=Rx&Tx)
    DECLARE_CONST_UNICODE_STRING(flowCtrlName, L"*FlowControl");
    ULONG flowCtrl = A222_FLOW_CTRL_RX_TX;
    if (NT_SUCCESS(NetConfigurationQueryUlong(
            config,
            NET_CONFIGURATION_QUERY_ULONG_NO_FLAGS,
            &flowCtrlName,
            &flowCtrl)) &&
        flowCtrl <= A222_FLOW_CTRL_RX_TX) {
        adapter->ConfiguredFlowControl = flowCtrl;
    }
    A222Bool txPause = A222_TRUE;
    A222Bool rxPause = A222_TRUE;
    A222FlowControlDecode(adapter->ConfiguredFlowControl, &txPause, &rxPause);
    adapter->ConfiguredTxPause = txPause ? TRUE : FALSE;
    adapter->ConfiguredRxPause = rxPause ? TRUE : FALSE;

    // *InterruptModeration + ITR (v2 GL in 2us units)
    DECLARE_CONST_UNICODE_STRING(intModName, L"*InterruptModeration");
    ULONG intMod = 1u;
    if (NT_SUCCESS(NetConfigurationQueryUlong(
            config,
            NET_CONFIGURATION_QUERY_ULONG_NO_FLAGS,
            &intModName,
            &intMod))) {
        adapter->IntModerationEnabled = (intMod != 0u) ? TRUE : FALSE;
    }
    DECLARE_CONST_UNICODE_STRING(itrName, L"ITR");
    ULONG itr = A222_ITR_ADAPTIVE;
    if (NT_SUCCESS(NetConfigurationQueryUlong(
            config,
            NET_CONFIGURATION_QUERY_ULONG_NO_FLAGS,
            &itrName,
            &itr)) &&
        itr <= A222_ITR_ADAPTIVE) {
        adapter->IntModerationRate = itr;
    }
    adapter->IntGlRegVal = A222IntGlRegValV2(
        adapter->IntModerationEnabled ? A222_TRUE : A222_FALSE,
        adapter->IntModerationRate
    );
    adapter->DimEnabled = (adapter->IntModerationEnabled &&
        adapter->IntModerationRate == A222_ITR_ADAPTIVE) ? TRUE : FALSE;

    // *SpeedDuplex (0=Auto, 1..4=10/100 H/F, 6=1G Full, 7=10G Full, 8=25G Full)
    DECLARE_CONST_UNICODE_STRING(speedDupName, L"*SpeedDuplex");
    ULONG speedDup = A222_SPEED_DUPLEX_AUTO;
    if (NT_SUCCESS(NetConfigurationQueryUlong(
            config,
            NET_CONFIGURATION_QUERY_ULONG_NO_FLAGS,
            &speedDupName,
            &speedDup))) {
        adapter->ConfiguredSpeedDuplex = speedDup;
    }

    // FecMode (0=Auto [RS-FEC on 25G], 1=Off, 2=Base-R, 3=RS-FEC)
    DECLARE_CONST_UNICODE_STRING(fecModeName, L"FecMode");
    ULONG fecMode = A222_REG_FEC_AUTO;
    if (NT_SUCCESS(NetConfigurationQueryUlong(
            config,
            NET_CONFIGURATION_QUERY_ULONG_NO_FLAGS,
            &fecModeName,
            &fecMode)) &&
        fecMode <= A222_REG_FEC_RS) {
        adapter->ConfiguredFecMode = fecMode;
    }

    // Allow25GWithoutPllHelper (0=Disabled strict 10G cap without a222pll, 1=Enabled opt-in)
    DECLARE_CONST_UNICODE_STRING(allow25gName, L"Allow25GWithoutPllHelper");
    ULONG allow25g = 0u;
    if (NT_SUCCESS(NetConfigurationQueryUlong(
            config,
            NET_CONFIGURATION_QUERY_ULONG_NO_FLAGS,
            &allow25gName,
            &allow25g))) {
        adapter->Allow25GWithoutPllHelper = (allow25g != 0u) ? TRUE : FALSE;
    }

    NetConfigurationClose(config);
    adapter->RegistryConfigRead = TRUE;

    A222LogInfo(
        "Registry config: MTU=%lu FlowCtrl=%lu(tx=%u rx=%u) IntMod=%u ITR=%lu(GL=0x%lx/%luus Dim=%u) SpeedDup=%lu FecMode=%lu Allow25GNoPll=%u 8021Q=(prio=%u vlan=%u staticVid=%u) MacOverride=%u\n",
        adapter->MtuSize,
        adapter->ConfiguredFlowControl,
        adapter->ConfiguredTxPause ? 1u : 0u,
        adapter->ConfiguredRxPause ? 1u : 0u,
        adapter->IntModerationEnabled ? 1u : 0u,
        adapter->IntModerationRate,
        adapter->IntGlRegVal,
        adapter->IntGlRegVal * 2u,
        adapter->DimEnabled ? 1u : 0u,
        adapter->ConfiguredSpeedDuplex,
        adapter->ConfiguredFecMode,
        adapter->Allow25GWithoutPllHelper ? 1u : 0u,
        adapter->PriorityTaggingEnabled ? 1u : 0u,
        adapter->VlanTaggingEnabled ? 1u : 0u,
        adapter->StaticVlanId,
        adapter->OverrideAddress ? 1u : 0u
    );
}

NTSTATUS AdapterStart(
    _In_ A222_ADAPTER *adapter
) {
    TraceEntry(
        TraceLoggingPointer(adapter, "Adapter")
    );

    NTSTATUS status = STATUS_SUCCESS;

    if (!adapter->RegistryConfigRead) {
        A222ReadRegistryConfig(adapter);
    }
    if (adapter->MtuSize == 0u) {
        adapter->MtuSize = A222_DEFAULT_MTU;
        adapter->RxBufSize = A222_RX_BUF_SIZE_2K;
        adapter->RxBdLenType = A222_BD_SIZE_2048_TYPE;
    }
    if (adapter->ActiveQueueCount == 0u) {
        adapter->ActiveQueueCount = 1u;
    }

    // Sync HW RX VLAN tag stripping (0x0F02) with *PriorityVLANTag setting.
    {
        BOOLEAN wantStrip = (adapter->PriorityTaggingEnabled || adapter->VlanTaggingEnabled)
            ? TRUE : FALSE;
        if (wantStrip != adapter->RxVlanStripEnabled) {
            NTSTATUS stripStatus = A222SetRxVlanStrip(adapter, wantStrip);
            if (!NT_SUCCESS(stripStatus)) {
                A222LogError("AdapterStart: A222SetRxVlanStrip(%u) failed: 0x%08lx\n",
                    wantStrip ? 1u : 0u, stripStatus);
            }
        }
    }

    const ULONG mtuSize = adapter->MtuSize;
    const ULONG maxFrameSize = mtuSize + ETH_LENGTH_OF_HEADER + 8u;
    const ULONG rxMaxFrame = (maxFrameSize < (ULONG)adapter->RxBufSize)
        ? (ULONG)adapter->RxBufSize
        : maxFrameSize;
    ULONG64 maxLinkSpeed = GetMaxSpeedBps(adapter);

    // setup link layer capabilities
    {
        NET_ADAPTER_LINK_LAYER_CAPABILITIES linkLayerCapabilities;
        NET_ADAPTER_LINK_LAYER_CAPABILITIES_INIT(
            &linkLayerCapabilities,
            maxLinkSpeed,
            maxLinkSpeed);

        NetAdapterSetLinkLayerCapabilities(adapter->NetAdapter, &linkLayerCapabilities);
        NetAdapterSetLinkLayerMtuSize(adapter->NetAdapter, mtuSize);
        NetAdapterSetPermanentLinkLayerAddress(adapter->NetAdapter, &adapter->Config.MACAddress);
        NetAdapterSetCurrentLinkLayerAddress(adapter->NetAdapter, &adapter->CurrentAddress);
    }

    // setup link layer state
    {
        NET_ADAPTER_LINK_STATE linkState;
        NET_ADAPTER_LINK_STATE_INIT(
            &linkState,
            NDIS_LINK_SPEED_UNKNOWN,
            MediaConnectStateDisconnected,
            MediaDuplexStateUnknown,
            NetAdapterPauseFunctionTypeUnknown,
            NetAdapterAutoNegotiationFlagNone);
        NetAdapterSetLinkState(adapter->NetAdapter, &linkState);
    }

    // setup receive filter capabilities
    {
        NET_ADAPTER_RECEIVE_FILTER_CAPABILITIES rxFilterCaps;
        NET_ADAPTER_RECEIVE_FILTER_CAPABILITIES_INIT(&rxFilterCaps, EvtSetReceiveFilter);
        rxFilterCaps.SupportedPacketFilters = NetPacketFilterFlagDirected |
            NetPacketFilterFlagMulticast |
            NetPacketFilterFlagBroadcast |
            NetPacketFilterFlagPromiscuous |
            NetPacketFilterFlagAllMulticast;
        rxFilterCaps.MaximumMulticastAddresses = A222_MAX_MULTICAST_ADDRESSES;
        NetAdapterSetReceiveFilterCapabilities(adapter->NetAdapter, &rxFilterCaps);
    }

    // setup TX and RX checksum offload capabilities
    {
        NET_ADAPTER_OFFLOAD_TX_CHECKSUM_CAPABILITIES txCsumCaps;
        NET_ADAPTER_OFFLOAD_TX_CHECKSUM_CAPABILITIES_INIT(
            &txCsumCaps,
            NetAdapterOffloadLayer3FlagIPv4NoOptions |
                NetAdapterOffloadLayer3FlagIPv4WithOptions |
                NetAdapterOffloadLayer3FlagIPv6NoExtensions |
                NetAdapterOffloadLayer3FlagIPv6WithExtensions,
            EvtAdapterOffloadSetTxChecksum
        );
        txCsumCaps.Layer4Flags =
            NetAdapterOffloadLayer4FlagTcpNoOptions |
            NetAdapterOffloadLayer4FlagTcpWithOptions |
            NetAdapterOffloadLayer4FlagUdp;
        txCsumCaps.Layer3HeaderOffsetLimit = 256;
        txCsumCaps.Layer4HeaderOffsetLimit = 512;
        NetAdapterOffloadSetTxChecksumCapabilities(adapter->NetAdapter, &txCsumCaps);

        NET_ADAPTER_OFFLOAD_RX_CHECKSUM_CAPABILITIES rxCsumCaps;
        NET_ADAPTER_OFFLOAD_RX_CHECKSUM_CAPABILITIES_INIT(
            &rxCsumCaps,
            EvtAdapterOffloadSetRxChecksum
        );
        NetAdapterOffloadSetRxChecksumCapabilities(adapter->NetAdapter, &rxCsumCaps);

        // setup GSO (LSOv2 TCPv4/TCPv6) offload capabilities
        NET_ADAPTER_OFFLOAD_GSO_CAPABILITIES gsoCaps;
        NET_ADAPTER_OFFLOAD_GSO_CAPABILITIES_INIT(
            &gsoCaps,
            NetAdapterOffloadLayer3FlagIPv4NoOptions |
                NetAdapterOffloadLayer3FlagIPv4WithOptions |
                NetAdapterOffloadLayer3FlagIPv6NoExtensions |
                NetAdapterOffloadLayer3FlagIPv6WithExtensions,
            NetAdapterOffloadLayer4FlagTcpNoOptions |
                NetAdapterOffloadLayer4FlagTcpWithOptions,
            A222_MAX_GSO_OFFLOAD_SIZE,
            2u,
            EvtAdapterOffloadSetGso
        );
        // Rev2 TSO header limit is 480B (L2+L3+L4); max TCP header is 60B -> L2+L3 <= 420B.
        gsoCaps.Layer4HeaderOffsetLimit = 420u;
        NetAdapterOffloadSetGsoCapabilities(adapter->NetAdapter, &gsoCaps);

        // setup RSC (HW GRO) offload capabilities
        NET_ADAPTER_OFFLOAD_RSC_CAPABILITIES rscCaps;
        NET_ADAPTER_OFFLOAD_RSC_CAPABILITIES_INIT(
            &rscCaps,
            NetAdapterOffloadLayer3FlagIPv4NoOptions |
                NetAdapterOffloadLayer3FlagIPv6NoExtensions,
            NetAdapterOffloadLayer4FlagTcpNoOptions,
            EvtAdapterOffloadSetRsc
        );
        rscCaps.TcpTimestampOption = FALSE;
        NetAdapterOffloadSetRscCapabilities(adapter->NetAdapter, &rscCaps);

        // setup IEEE 802.1Q VLAN and 802.1p priority tagging offload capabilities
        NET_ADAPTER_OFFLOAD_IEEE8021Q_TAG_FLAGS tagFlags = (NET_ADAPTER_OFFLOAD_IEEE8021Q_TAG_FLAGS)0;
        if (adapter->PriorityTaggingEnabled) {
            tagFlags |= NetAdapterOffloadIeee8021PriorityTaggingFlag;
        }
        if (adapter->VlanTaggingEnabled) {
            tagFlags |= NetAdapterOffloadIeee8021VlanTaggingFlag;
        }
        if (tagFlags != (NET_ADAPTER_OFFLOAD_IEEE8021Q_TAG_FLAGS)0) {
            NET_ADAPTER_OFFLOAD_IEEE8021Q_TAG_CAPABILITIES ieee8021qCaps;
            NET_ADAPTER_OFFLOAD_IEEE8021Q_TAG_CAPABILITIES_INIT(&ieee8021qCaps, tagFlags);
            NetAdapterOffloadSetIeee8021qTagCapabilities(adapter->NetAdapter, &ieee8021qCaps);
        }
    }

    // setup RSS capabilities when multiple queues are active
    if (adapter->RssSupported && adapter->ActiveQueueCount > 1u) {
        NET_ADAPTER_RECEIVE_SCALING_CAPABILITIES rssCaps;
        NET_ADAPTER_RECEIVE_SCALING_CAPABILITIES_INIT(
            &rssCaps,
            adapter->ActiveQueueCount,
            NetAdapterReceiveScalingUnhashedTargetTypeHashIndex,
            NetAdapterReceiveScalingHashTypeToeplitz,
            NetAdapterReceiveScalingProtocolTypeIPv4 |
                NetAdapterReceiveScalingProtocolTypeIPv6 |
                NetAdapterReceiveScalingProtocolTypeTcp |
                NetAdapterReceiveScalingProtocolTypeUdp,
            EvtAdapterReceiveScalingEnable,
            EvtAdapterReceiveScalingDisable,
            EvtAdapterReceiveScalingSetHashSecretKey,
            EvtAdapterReceiveScalingSetIndirectionEntries
        );
        rssCaps.IndirectionTableSize = A222_RSS_INDIR_TABLE_SIZE;
        rssCaps.UnhashedTargetIndex = 0;
        rssCaps.SynchronizeSetIndirectionEntries = TRUE;
        NetAdapterSetReceiveScalingCapabilities(adapter->NetAdapter, &rssCaps);
    }

    // setup datapath capabilities
    {
        NET_ADAPTER_DMA_CAPABILITIES txDmaCapabilities;
        NET_ADAPTER_DMA_CAPABILITIES_INIT(&txDmaCapabilities, adapter->DmaEnabler);
        // A222 DMA is hardware cache-coherent; keep TX and RX DMA mappings cached.
        txDmaCapabilities.CacheEnabled = WdfTrue;

        NET_ADAPTER_TX_CAPABILITIES txCapabilities;
        NET_ADAPTER_TX_CAPABILITIES_INIT_FOR_DMA(
            &txCapabilities,
            &txDmaCapabilities,
            adapter->ActiveQueueCount);

        txCapabilities.FragmentRingNumberOfElementsHint = 1024;
        txCapabilities.MaximumNumberOfFragments = A222_MAX_TSO_BD_NUM;

        // Use driver-managed cached DMA RX buffer pools + driver-managed attachment so
        // multi-BD jumbo and 64KB HW GRO/RSC packets attach zero-copy (FragmentCount = bdCount).
        NET_ADAPTER_RX_CAPABILITIES rxCapabilities;
        NET_ADAPTER_RX_CAPABILITIES_INIT_DRIVER_MANAGED(
            &rxCapabilities,
            A222ReturnRxBuffer,
            rxMaxFrame,
            adapter->ActiveQueueCount);

        rxCapabilities.FragmentRingNumberOfElementsHint = (mtuSize > 4096u) ? 1024u : 2048u;

        NetAdapterSetDataPathCapabilities(adapter->NetAdapter, &txCapabilities, &rxCapabilities);
    }

    A222LogInfo(
        "AdapterStart: MAC=%02x:%02x:%02x:%02x:%02x:%02x MaxSpeed=%llu bps MTU=%lu MaxFrame=%lu RxBuf=%u RxMaxFrame=%lu Queues=%u RSS=%u 8021Q=(prio=%u vlan=%u strip=%u staticVid=%u)\n",
        adapter->CurrentAddress.Address[0],
        adapter->CurrentAddress.Address[1],
        adapter->CurrentAddress.Address[2],
        adapter->CurrentAddress.Address[3],
        adapter->CurrentAddress.Address[4],
        adapter->CurrentAddress.Address[5],
        maxLinkSpeed,
        mtuSize,
        maxFrameSize,
        adapter->RxBufSize,
        rxMaxFrame,
        adapter->ActiveQueueCount,
        (adapter->RssSupported && adapter->ActiveQueueCount > 1u) ? 1u : 0u,
        adapter->PriorityTaggingEnabled ? 1u : 0u,
        adapter->VlanTaggingEnabled ? 1u : 0u,
        adapter->RxVlanStripEnabled ? 1u : 0u,
        adapter->StaticVlanId
    );

    status = NetAdapterStart(adapter->NetAdapter);
    if (!NT_SUCCESS(status)) {
        A222LogError("NetAdapterStart failed: 0x%08lx\n", status);
        TraceError(
            TraceLoggingPointer(adapter, "Adapter"),
            TraceLoggingString("Failed to start adapter", "Error"),
            TraceLoggingNTStatus(status, "Status")
        );
        goto out;
    }

out:
    TraceExitResult(status);
    return status;
}
