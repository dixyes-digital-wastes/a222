#include "precomp.h"

#include "trace.h"
#include "adapter.h"
#include "device.h"
#include "a222_magics.h"
#include "command.h"
#include "hns3_proto.h"
#include "hw_init.h"
#include "interrupt.h"

#define A222_MAX_TC_NUM 8u
#define A222_TC_NUM_ONE_DESC 4u
#define A222_RSS_INDIR_TBL_CHUNKS 32u
#define A222_RSS_ENTRIES_PER_CHUNK 16u
#define A222_RSS_KEY_CHUNK_SIZE 16u
#define A222_ETH_P_8021Q 0x8100u

#define A222_SHAPER_TICK_PORT 48u
#define A222_SHAPER_TICK_PG 192u
#define A222_SHAPER_TICK_PRI 1536u
#define A222_SHAPER_C_BUCKET_DEF 0x02850000u

#define A222_TM_SCH_MODE_SP 0u
#define A222_TM_SCH_MODE_DWRR 1u
#define A222_TM_DWRR_WEIGHT_FULL 100u
#define A222_TM_DWRR_WEIGHT_DEFAULT 1u
#define A222_TM_ETS_WEIGHT_OFFSET 14u
#define A222_TM_BP_GROUP_COUNT 32u

#define A222_LB_SERDES_SERIAL_BIT (1u << 0)
#define A222_LB_SERDES_PARALLEL_BIT (1u << 2)
#define A222_LB_DONE_BIT (1u << 0)
#define A222_LB_POLL_RETRIES 50u
#define A222_LB_POLL_DELAY_100NS (-100000LL) // 10ms relative

#define A222_LINK_POLL_PERIOD_MS 1000u
#define A222_LINK_POLL_INITIAL_MS 100u

#pragma pack(push, 1)

typedef struct _A222UmvSpcAlcCmd
{
    BYTE allocate;
    BYTE rsv1[3];
    ULONG spaceSize;
    BYTE rsv2[16];
} A222UmvSpcAlcCmd;

typedef struct _A222ConfigSpeedDupCmd
{
    BYTE speedDup;
    BYTE macChangeFecEn;
    BYTE rsv[4];
    BYTE laneNum;
    BYTE rsv1[17];
} A222ConfigSpeedDupCmd;

typedef struct _A222ConfigMaxFrmSizeCmd
{
    USHORT maxFrmSize;
    BYTE minFrmSize;
    BYTE rsv[21];
} A222ConfigMaxFrmSizeCmd;

typedef struct _A222CommonLbCmd
{
    BYTE mask;
    BYTE enable;
    BYTE result;
    BYTE rsv[21];
} A222CommonLbCmd;

typedef struct _A222TxBuffAllocCmd
{
    USHORT txPktBuff[A222_MAX_TC_NUM];
    BYTE rsv[8];
} A222TxBuffAllocCmd;

typedef struct _A222RxPrivBuffCmd
{
    USHORT bufNum[A222_MAX_TC_NUM];
    USHORT sharedBuf;
    BYTE rsv[6];
} A222RxPrivBuffCmd;

typedef struct _A222WlPair
{
    USHORT high;
    USHORT low;
} A222WlPair;

typedef struct _A222RxWlDescCmd
{
    A222WlPair wl[A222_TC_NUM_ONE_DESC];
    BYTE rsv[8];
} A222RxWlDescCmd;

typedef struct _A222RxComWlCmd
{
    A222WlPair comWl;
    BYTE rsv[20];
} A222RxComWlCmd;

typedef struct _A222GroConfigCmd
{
    BYTE groEn;
    BYTE rsv[23];
} A222GroConfigCmd;

typedef struct _A222TsoConfigCmd
{
    USHORT tsoMssMin;
    USHORT tsoMssMax;
    BYTE rsv[20];
} A222TsoConfigCmd;

typedef struct _A222VlanFilterCtrlCmd
{
    BYTE vlanType;
    BYTE vlanFe;
    BYTE rsv1[2];
    BYTE vfId;
    BYTE rsv2[19];
} A222VlanFilterCtrlCmd;

typedef struct _A222RxVlanTypeCfgCmd
{
    USHORT otFstVlanType;
    USHORT otSecVlanType;
    USHORT inFstVlanType;
    USHORT inSecVlanType;
    BYTE rsv[16];
} A222RxVlanTypeCfgCmd;

typedef struct _A222TxVlanTypeCfgCmd
{
    USHORT otVlanType;
    USHORT inVlanType;
    BYTE rsv[20];
} A222TxVlanTypeCfgCmd;

typedef struct _A222VportVtagTxCfgCmd
{
    BYTE vportVlanCfg;
    BYTE vfOffset;
    BYTE rsv1[2];
    USHORT defVlanTag1;
    USHORT defVlanTag2;
    BYTE vfBitmap[8];
    BYTE rsv2[8];
} A222VportVtagTxCfgCmd;

typedef struct _A222VportVtagRxCfgCmd
{
    BYTE vportVlanCfg;
    BYTE vfOffset;
    BYTE rsv1[6];
    BYTE vfBitmap[8];
    BYTE rsv2[8];
} A222VportVtagRxCfgCmd;

typedef struct _A222VlanFilterVfCfgCmd
{
    USHORT vlanId;
    BYTE respCode;
    BYTE rsv;
    BYTE vlanCfg;
    BYTE rsv1[3];
    BYTE vfBitmap[16];
} A222VlanFilterVfCfgCmd;

typedef struct _A222VlanFilterPfCfgCmd
{
    BYTE vlanOffset;
    BYTE vlanCfg;
    BYTE rsv[2];
    BYTE vlanOffsetBitmap[20];
} A222VlanFilterPfCfgCmd;

typedef struct _A222PgToPriLinkCmd
{
    BYTE pgId;
    BYTE rsv1[3];
    BYTE priBitMap;
    BYTE rsv2[19];
} A222PgToPriLinkCmd;

typedef struct _A222QsToPriLinkCmd
{
    USHORT qsId;
    USHORT rsv1;
    BYTE priority;
    BYTE linkVld;
    BYTE rsv2[18];
} A222QsToPriLinkCmd;

typedef struct _A222NqToQsLinkCmd
{
    USHORT nqId;
    USHORT rsv1;
    USHORT qsetId;
    BYTE rsv2[18];
} A222NqToQsLinkCmd;

typedef struct _A222PortShappingCmd
{
    ULONG shappingPara;
    BYTE flag;
    BYTE rsv1[3];
    ULONG rate;
    BYTE rsv2[12];
} A222PortShappingCmd;

typedef struct _A222PgShappingCmd
{
    BYTE pgId;
    BYTE rsv1[3];
    ULONG shappingPara;
    BYTE flag;
    BYTE rsv2[3];
    ULONG rate;
    BYTE rsv3[8];
} A222PgShappingCmd;

typedef struct _A222PriShappingCmd
{
    BYTE priId;
    BYTE rsv1[3];
    ULONG shappingPara;
    BYTE flag;
    BYTE rsv2[3];
    ULONG rate;
    BYTE rsv3[8];
} A222PriShappingCmd;

typedef struct _A222PgWeightCmd
{
    BYTE pgId;
    BYTE dwrr;
    BYTE rsv[22];
} A222PgWeightCmd;

typedef struct _A222PriWeightCmd
{
    BYTE priId;
    BYTE dwrr;
    BYTE rsv[22];
} A222PriWeightCmd;

typedef struct _A222QsWeightCmd
{
    USHORT qsId;
    BYTE dwrr;
    BYTE rsv[21];
} A222QsWeightCmd;

typedef struct _A222EtsTcWeightCmd
{
    BYTE tcWeight[A222_MAX_TC_NUM];
    BYTE weightOffset;
    BYTE rsv[15];
} A222EtsTcWeightCmd;

typedef struct _A222CfgPauseParamCmd
{
    BYTE macAddr[6];
    BYTE pauseTransGap;
    BYTE rsv;
    USHORT pauseTransTime;
    BYTE rsv1[6];
    BYTE macAddrExtra[6];
    USHORT rsv2;
} A222CfgPauseParamCmd;

typedef struct _A222PfcEnCmd
{
    BYTE txRxEnBitmap;
    BYTE priEnBitmap;
    BYTE rsv[22];
} A222PfcEnCmd;

typedef struct _A222BpToQsMapCmd
{
    BYTE tcId;
    BYTE rsv1[2];
    BYTE qsGroupId;
    ULONG qsBitMap;
    BYTE rsv2[16];
} A222BpToQsMapCmd;

typedef struct _A222RssIndirTblCmd
{
    USHORT startTableIndex;
    USHORT rssSetBitmap;
    BYTE rssQidH[4];
    BYTE rssQidL[A222_RSS_ENTRIES_PER_CHUNK];
} A222RssIndirTblCmd;

typedef struct _A222RssGenericCfgCmd
{
    BYTE hashConfig;
    BYTE rsv[7];
    BYTE hashKey[A222_RSS_KEY_CHUNK_SIZE];
} A222RssGenericCfgCmd;

typedef struct _A222RssInputTupleCmd
{
    BYTE ipv4TcpEn;
    BYTE ipv4UdpEn;
    BYTE ipv4SctpEn;
    BYTE ipv4FragmentEn;
    BYTE ipv6TcpEn;
    BYTE ipv6UdpEn;
    BYTE ipv6SctpEn;
    BYTE ipv6FragmentEn;
    BYTE rsv[16];
} A222RssInputTupleCmd;

typedef struct _A222RssTcModeCmd
{
    USHORT rssTcMode[A222_MAX_TC_NUM];
    BYTE rsv[8];
} A222RssTcModeCmd;

typedef struct _A222MacVlanTblEntryCmd
{
    BYTE flags;
    BYTE respCode;
    USHORT vlanTag;
    BYTE macAddr[6];
    USHORT rsv1;
    BYTE entryType;
    BYTE mcMacEn;
    USHORT egressPort;
    USHORT egressQueue;
    BYTE rsv2[6];
} A222MacVlanTblEntryCmd;

typedef struct _A222PromiscCfgCmd
{
    BYTE promisc;
    BYTE vfId;
    BYTE extendPromisc;
    BYTE rsv[21];
} A222PromiscCfgCmd;

typedef struct _A222SfpInfoCmd
{
    ULONG speed;
    BYTE queryType;
    BYTE activeFec;
    BYTE autoneg;
    BYTE autonegAbility;
    ULONG speedAbility;
    ULONG moduleType;
    BYTE fecAbility;
    BYTE laneNum;
    BYTE rsv[6];
} A222SfpInfoCmd;

#pragma pack(pop)

C_ASSERT(sizeof(A222UmvSpcAlcCmd) == 24);
C_ASSERT(sizeof(A222ConfigSpeedDupCmd) == 24);
C_ASSERT(sizeof(A222ConfigMaxFrmSizeCmd) == 24);
C_ASSERT(sizeof(A222CommonLbCmd) == 24);
C_ASSERT(sizeof(A222TxBuffAllocCmd) == 24);
C_ASSERT(sizeof(A222RxPrivBuffCmd) == 24);
C_ASSERT(sizeof(A222RxWlDescCmd) == 24);
C_ASSERT(sizeof(A222RxComWlCmd) == 24);
C_ASSERT(sizeof(A222GroConfigCmd) == 24);
C_ASSERT(sizeof(A222TsoConfigCmd) == 24);
C_ASSERT(sizeof(A222VlanFilterCtrlCmd) == 24);
C_ASSERT(sizeof(A222RxVlanTypeCfgCmd) == 24);
C_ASSERT(sizeof(A222TxVlanTypeCfgCmd) == 24);
C_ASSERT(sizeof(A222VportVtagTxCfgCmd) == 24);
C_ASSERT(sizeof(A222VportVtagRxCfgCmd) == 24);
C_ASSERT(sizeof(A222VlanFilterVfCfgCmd) == 24);
C_ASSERT(sizeof(A222VlanFilterPfCfgCmd) == 24);
C_ASSERT(sizeof(A222PgToPriLinkCmd) == 24);
C_ASSERT(sizeof(A222QsToPriLinkCmd) == 24);
C_ASSERT(sizeof(A222NqToQsLinkCmd) == 24);
C_ASSERT(sizeof(A222PortShappingCmd) == 24);
C_ASSERT(sizeof(A222PgShappingCmd) == 24);
C_ASSERT(sizeof(A222PriShappingCmd) == 24);
C_ASSERT(sizeof(A222PgWeightCmd) == 24);
C_ASSERT(sizeof(A222PriWeightCmd) == 24);
C_ASSERT(sizeof(A222QsWeightCmd) == 24);
C_ASSERT(sizeof(A222EtsTcWeightCmd) == 24);
C_ASSERT(sizeof(A222CfgPauseParamCmd) == 24);
C_ASSERT(sizeof(A222PfcEnCmd) == 24);
C_ASSERT(sizeof(A222BpToQsMapCmd) == 24);
C_ASSERT(sizeof(A222RssIndirTblCmd) == 24);
C_ASSERT(sizeof(A222RssGenericCfgCmd) == 24);
C_ASSERT(sizeof(A222RssInputTupleCmd) == 24);
C_ASSERT(sizeof(A222RssTcModeCmd) == 24);
C_ASSERT(sizeof(A222MacVlanTblEntryCmd) == 24);
C_ASSERT(sizeof(A222PromiscCfgCmd) == 24);
C_ASSERT(sizeof(A222SfpInfoCmd) == 24);
C_ASSERT(sizeof(ULONG) == sizeof(uint32_t));
C_ASSERT(A222_RSS_INDIR_TBL_CHUNKS * A222_RSS_ENTRIES_PER_CHUNK == A222_RSS_INDIR_TABLE_SIZE);

typedef struct _A222_LINK_TIMER_CTX
{
    BOOLEAN HasReported;
    BOOLEAN LastLinkUp;
    ULONG LastReportedSpeedMbps;
    BOOLEAN LastReportedFullDuplex;
    BOOLEAN LastReportedTxPause;
    BOOLEAN LastReportedRxPause;
    volatile LONG Stopping;
} A222_LINK_TIMER_CTX;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(A222_LINK_TIMER_CTX, A222GetLinkTimerContext);

static EVT_WDF_TIMER EvtLinkMonitorTimer;
static EVT_WDF_WORKITEM EvtResetRecoveryWorkItem;

// Standard 40-byte Microsoft Toeplitz RSS key
static const BYTE A222DefaultRssKey[A222_RSS_KEY_SIZE] = {
    0x6Du, 0x5Au, 0x56u, 0xDAu, 0x25u, 0x5Bu, 0x0Eu, 0xC2u,
    0x41u, 0x67u, 0x25u, 0x3Du, 0x43u, 0xA3u, 0x8Fu, 0xB0u,
    0xD0u, 0xCAu, 0x2Bu, 0xCBu, 0xAEu, 0x7Bu, 0x30u, 0xB4u,
    0x77u, 0xCBu, 0x2Du, 0xA3u, 0x80u, 0x30u, 0xF2u, 0x0Cu,
    0x6Au, 0x42u, 0xB7u, 0x3Bu, 0xBEu, 0xACu, 0x01u, 0xFAu
};

static inline VOID A222InitCmdDesc(
    _Out_ A222CmdDesc *desc,
    _In_ USHORT opcode,
    _In_ BOOLEAN isRead
) {
    RtlZeroMemory(desc, sizeof(*desc));
    desc->opcode = opcode;
    desc->flags = A222_CMD_FLAG_NO_INTR | A222_CMD_FLAG_IN;
    if (isRead) {
        desc->flags |= A222_CMD_FLAG_WR;
    }
}

static inline VOID A222ReuseCmdDesc(
    _Inout_ A222CmdDesc *desc,
    _In_ BOOLEAN isRead
) {
    desc->ret = 0u;
    desc->reserved = 0u;
    desc->flags = A222_CMD_FLAG_NO_INTR | A222_CMD_FLAG_IN;
    if (isRead) {
        desc->flags |= A222_CMD_FLAG_WR;
    }
}

static inline BOOLEAN A222IsCsqReady(
    _In_ const A222_ADAPTER *adapter
) {
    return (adapter != NULL &&
            adapter->ConfRegBase != NULL &&
            adapter->CSQ.queue != NULL &&
            InterlockedCompareExchange((volatile LONG *)&adapter->CSQ.disabled, 0, 0) == 0)
            ? TRUE : FALSE;
}

static NTSTATUS A222ConfigurePortShaper(
    _In_ A222_ADAPTER *adapter,
    _In_ ULONG speedMbps
);

static NTSTATUS A222ConfigureSpeedDupEx(
    _In_ A222_ADAPTER *adapter,
    _In_ BYTE fwSpeed,
    _In_ BOOLEAN fullDuplex
) {
    A222CmdDesc desc;
    A222InitCmdDesc(&desc, A222_OPC_CONFIG_SPEED_DUP, FALSE);

    A222ConfigSpeedDupCmd *req = (A222ConfigSpeedDupCmd *)desc.data;
    req->speedDup = hns3_speed_dup_byte(fwSpeed, fullDuplex ? HNS3_TRUE : HNS3_FALSE);
    req->macChangeFecEn = 0x01u;

    return ExecuteCommandsSync(adapter, &adapter->CSQ, &desc, 1u, 0u);
}

static NTSTATUS A222ConfigureSpeedDup(
    _In_ A222_ADAPTER *adapter,
    _In_ BYTE fwSpeed
) {
    return A222ConfigureSpeedDupEx(adapter, fwSpeed, TRUE);
}

static NTSTATUS A222ConfigureMacPause(
    _In_ A222_ADAPTER *adapter,
    _In_ BOOLEAN txPause,
    _In_ BOOLEAN rxPause
) {
    A222CmdDesc desc;
    A222InitCmdDesc(&desc, A222_OPC_CFG_MAC_PAUSE_EN, FALSE);
    desc.data[0] = (txPause ? 0x01u : 0u) | (rxPause ? 0x02u : 0u);
    return ExecuteCommandsSync(adapter, &adapter->CSQ, &desc, 1u, 0u);
}

static NTSTATUS A222InitTso(
    _In_ A222_ADAPTER *adapter
) {
    A222CmdDesc desc;
    A222InitCmdDesc(&desc, A222_OPC_TSO_GENERIC_CONFIG, FALSE);
    A222TsoConfigCmd *req = (A222TsoConfigCmd *)desc.data;
    req->tsoMssMin = (USHORT)A222_TSO_MSS_MIN;
    req->tsoMssMax = (USHORT)A222_TSO_MSS_MAX;
    return ExecuteCommandsSync(adapter, &adapter->CSQ, &desc, 1u, 0u);
}

static VOID A222InitCopperPhy(
    _In_ A222_ADAPTER *adapter
) {
    adapter->SupportCopperPhy = FALSE;
    adapter->PhyAddress = adapter->Config.PhyAddress;

    if (adapter->Config.MediaType != A222_MEDIA_TYPE_COPPER ||
        adapter->PhyAddress >= HNS3_MDIO_MAX_PHY_ADDR) {
        return;
    }

    USHORT id1 = 0u;
    USHORT id2 = 0u;
    NTSTATUS status = MDIOReadSync(adapter, adapter->PhyAddress, HNS3_PHY_REG_PHYSID1, &id1);
    if (!NT_SUCCESS(status)) {
        A222LogError("Copper PHY probe (addr=%u PHYSID1) failed: 0x%08lx\n", adapter->PhyAddress, status);
        return;
    }
    status = MDIOReadSync(adapter, adapter->PhyAddress, HNS3_PHY_REG_PHYSID2, &id2);
    if (!NT_SUCCESS(status)) {
        A222LogError("Copper PHY probe (addr=%u PHYSID2) failed: 0x%08lx\n", adapter->PhyAddress, status);
        return;
    }

    if (!hns3_phy_id_valid(id1, id2)) {
        A222LogInfo("Copper PHY probe (addr=%u): no valid PHY detected (id=0x%04x:0x%04x)\n",
            adapter->PhyAddress, id1, id2);
        return;
    }

    adapter->SupportCopperPhy = TRUE;

    USHORT bmcr = 0u;
    USHORT anar = 0u;
    USHORT gbcr = 0u;
    if (NT_SUCCESS(MDIOReadSync(adapter, adapter->PhyAddress, HNS3_PHY_REG_BMCR, &bmcr)) &&
        NT_SUCCESS(MDIOReadSync(adapter, adapter->PhyAddress, HNS3_PHY_REG_ANAR, &anar)) &&
        NT_SUCCESS(MDIOReadSync(adapter, adapter->PhyAddress, HNS3_PHY_REG_GBCR, &gbcr))) {
        hns3_phy_reg_plan_t plan;
        hns3_phy_build_speed_regs(
            bmcr,
            anar,
            gbcr,
            adapter->ConfiguredSpeedDuplex,
            adapter->Config.SpeedAbility,
            adapter->ConfiguredTxPause ? HNS3_TRUE : HNS3_FALSE,
            adapter->ConfiguredRxPause ? HNS3_TRUE : HNS3_FALSE,
            &plan
        );

        if (plan.write_anar) {
            (VOID)MDIOWriteSync(adapter, adapter->PhyAddress, HNS3_PHY_REG_ANAR, plan.anar);
        }
        if (plan.write_gbcr) {
            (VOID)MDIOWriteSync(adapter, adapter->PhyAddress, HNS3_PHY_REG_GBCR, plan.gbcr);
        }
        if (plan.bmcr != bmcr) {
            (VOID)MDIOWriteSync(adapter, adapter->PhyAddress, HNS3_PHY_REG_BMCR, plan.bmcr);
        }
    }

    A222LogInfo(
        "Copper MDIO PHY initialized: addr=%u PHYID=0x%04x:0x%04x speedDup=%lu flowCtrl=%lu\n",
        adapter->PhyAddress,
        id1,
        id2,
        adapter->ConfiguredSpeedDuplex,
        adapter->ConfiguredFlowControl
    );
}

static VOID A222StopCopperPhy(
    _In_ A222_ADAPTER *adapter
) {
    if (!adapter->SupportCopperPhy || adapter->PhyAddress >= HNS3_MDIO_MAX_PHY_ADDR) {
        return;
    }

    USHORT bmcr = 0u;
    if (NT_SUCCESS(MDIOReadSync(adapter, adapter->PhyAddress, HNS3_PHY_REG_BMCR, &bmcr))) {
        if ((bmcr & HNS3_BMCR_PDOWN) == 0u) {
            (VOID)MDIOWriteSync(
                adapter,
                adapter->PhyAddress,
                HNS3_PHY_REG_BMCR,
                (USHORT)(bmcr | HNS3_BMCR_PDOWN)
            );
        }
    }
}

static NTSTATUS A222PollCopperPhy(
    _In_ A222_ADAPTER *adapter,
    _Out_ BOOLEAN *phyLinkUp
) {
    *phyLinkUp = FALSE;

    if (!adapter->SupportCopperPhy || adapter->PhyAddress >= HNS3_MDIO_MAX_PHY_ADDR) {
        *phyLinkUp = TRUE;
        return STATUS_SUCCESS;
    }

    BYTE phy = adapter->PhyAddress;
    USHORT bmsr1 = 0u;
    USHORT bmsr2 = 0u;
    USHORT bmcr = 0u;
    USHORT anar = 0u;
    USHORT anlpar = 0u;
    USHORT gbcr = 0u;
    USHORT gbsr = 0u;

    // Double-read BMSR because LSTATUS (bit 2) is latched-low in Clause-22 PHYs.
    NTSTATUS status = MDIOReadSync(adapter, phy, HNS3_PHY_REG_BMSR, &bmsr1);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    status = MDIOReadSync(adapter, phy, HNS3_PHY_REG_BMSR, &bmsr2);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    if ((bmsr2 & HNS3_BMSR_LSTATUS) == 0u) {
        adapter->PhyLinkUp = FALSE;
        *phyLinkUp = FALSE;
        return STATUS_SUCCESS;
    }

    status = MDIOReadSync(adapter, phy, HNS3_PHY_REG_BMCR, &bmcr);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    status = MDIOReadSync(adapter, phy, HNS3_PHY_REG_ANAR, &anar);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    status = MDIOReadSync(adapter, phy, HNS3_PHY_REG_ANLPAR, &anlpar);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    status = MDIOReadSync(adapter, phy, HNS3_PHY_REG_GBCR, &gbcr);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    status = MDIOReadSync(adapter, phy, HNS3_PHY_REG_GBSR, &gbsr);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    hns3_phy_link_t phyLink;
    hns3_phy_resolve_link(bmcr, bmsr2, anar, anlpar, gbcr, gbsr, &phyLink);
    *phyLinkUp = phyLink.link_up ? TRUE : FALSE;

    if (!phyLink.link_up) {
        adapter->PhyLinkUp = FALSE;
        return STATUS_SUCCESS;
    }

    if (phyLink.speed_mbps > 0u) {
        BOOLEAN fullDuplex = phyLink.full_duplex ? TRUE : FALSE;
        // HNS3 MAC forces full duplex for >= 1000 Mbps.
        BOOLEAN macFullDuplex = (phyLink.speed_mbps >= 1000u) ? TRUE : fullDuplex;

        BOOLEAN txPause = FALSE;
        BOOLEAN rxPause = FALSE;
        BOOLEAN anEnabled = ((bmcr & HNS3_BMCR_ANENABLE) != 0u) ? TRUE : FALSE;
        adapter->PhyAutonegEnabled = anEnabled;
        if (macFullDuplex) {
            if (anEnabled) {
                // Respect negotiated IEEE 802.3 pause masked by user *FlowControl policy.
                txPause = (phyLink.tx_pause && adapter->ConfiguredTxPause) ? TRUE : FALSE;
                rxPause = (phyLink.rx_pause && adapter->ConfiguredRxPause) ? TRUE : FALSE;
            } else {
                // Forced full-duplex mode: apply user *FlowControl directly.
                txPause = adapter->ConfiguredTxPause;
                rxPause = adapter->ConfiguredRxPause;
            }
        }

        if (!adapter->PhyLinkUp ||
            phyLink.speed_mbps != adapter->CurrentSpeedMbps ||
            macFullDuplex != adapter->FullDuplex ||
            txPause != adapter->TxPauseEnabled ||
            rxPause != adapter->RxPauseEnabled) {
            BYTE fwSpeed = hns3_mbps_to_fw_speed(phyLink.speed_mbps);
            if (fwSpeed != 0xFFu) {
                NTSTATUS spdStatus = A222ConfigureSpeedDupEx(adapter, fwSpeed, macFullDuplex);
                if (!NT_SUCCESS(spdStatus)) {
                    A222LogError(
                        "Copper PHY: CONFIG_SPEED_DUP (%lu Mbps, dup=%u) failed: 0x%08lx\n",
                        phyLink.speed_mbps, macFullDuplex ? 1u : 0u, spdStatus
                    );
                }
            }

            NTSTATUS pauseStatus = A222ConfigureMacPause(adapter, txPause, rxPause);
            if (!NT_SUCCESS(pauseStatus)) {
                A222LogError("Copper PHY: CONFIG_MAC_PAUSE failed: 0x%08lx\n", pauseStatus);
            }

            NTSTATUS shaperStatus = A222ConfigurePortShaper(adapter, phyLink.speed_mbps);
            if (!NT_SUCCESS(shaperStatus)) {
                A222LogError("Copper PHY: port shaper (%lu Mbps) failed: 0x%08lx\n",
                    phyLink.speed_mbps, shaperStatus);
            }

            adapter->PhyLinkUp = TRUE;
            adapter->CurrentSpeedMbps = phyLink.speed_mbps;
            adapter->FullDuplex = macFullDuplex;
            adapter->TxPauseEnabled = txPause;
            adapter->RxPauseEnabled = rxPause;

            A222LogInfo(
                "Copper PHY negotiated: %lu Mbps %s-duplex pause=(tx=%u rx=%u) (bmsr=0x%04x gbsr=0x%04x)\n",
                phyLink.speed_mbps,
                macFullDuplex ? "Full" : "Half",
                txPause ? 1u : 0u,
                rxPause ? 1u : 0u,
                bmsr2,
                gbsr
            );
        }
    }

    return STATUS_SUCCESS;
}

static NTSTATUS A222ConfigurePortShaper(
    _In_ A222_ADAPTER *adapter,
    _In_ ULONG speedMbps
) {
    A222CmdDesc desc;
    A222InitCmdDesc(&desc, A222_OPC_TM_PORT_SHAPPING, FALSE);

    A222PortShappingCmd *req = (A222PortShappingCmd *)desc.data;
    req->shappingPara = hns3_shaper_para_calc(speedMbps, A222_SHAPER_TICK_PORT);
    req->flag = 0x01u;
    req->rate = speedMbps;

    return ExecuteCommandsSync(adapter, &adapter->CSQ, &desc, 1u, 0u);
}

static NTSTATUS A222ClearSerdesLoopback(
    _In_ A222_ADAPTER *adapter,
    _In_ BYTE loopMask
) {
    A222CmdDesc desc;
    A222InitCmdDesc(&desc, A222_OPC_COMMON_LOOPBACK, FALSE);

    A222CommonLbCmd *req = (A222CommonLbCmd *)desc.data;
    req->mask = loopMask;
    req->enable = 0u;

    USHORT fwRet = 0u;
    NTSTATUS status = ExecuteCommandsSyncEx(
        adapter,
        &adapter->CSQ,
        &desc,
        1u,
        0u,
        TRUE,
        &fwRet
    );
    if (!NT_SUCCESS(status)) {
        return status;
    }
    if (fwRet == A222_CMD_RET_NOT_SUPPORTED) {
        return STATUS_SUCCESS;
    }

    LARGE_INTEGER delayInterval;
    delayInterval.QuadPart = A222_LB_POLL_DELAY_100NS;
    BOOLEAN done = FALSE;

    for (ULONG attempt = 0u; attempt < A222_LB_POLL_RETRIES; attempt++) {
        KeDelayExecutionThread(KernelMode, FALSE, &delayInterval);

        A222InitCmdDesc(&desc, A222_OPC_COMMON_LOOPBACK, TRUE);
        fwRet = 0u;
        status = ExecuteCommandsSyncEx(
            adapter,
            &adapter->CSQ,
            &desc,
            1u,
            0u,
            TRUE,
            &fwRet
        );
        if (!NT_SUCCESS(status)) {
            return status;
        }
        if (fwRet == A222_CMD_RET_NOT_SUPPORTED) {
            return STATUS_SUCCESS;
        }

        req = (A222CommonLbCmd *)desc.data;
        if ((req->result & A222_LB_DONE_BIT) != 0u) {
            done = TRUE;
            break;
        }
    }

    if (!done) {
        A222LogError("SerDes loopback clear (mask=0x%02x) poll timeout\n", loopMask);
    }

    return STATUS_SUCCESS;
}

static NTSTATUS A222InitPacketBuffers(
    _In_ A222_ADAPTER *adapter,
    _In_ ULONG mps
) {
    hns3_pkt_buf_cfg_t bufCfg;
    if (!hns3_calc_pkt_buf(
            adapter->PktBufSize,
            adapter->TxBufSize,
            adapter->DvBufSize,
            mps,
            adapter->DcbSupported ? HNS3_TRUE : HNS3_FALSE,
            &bufCfg)) {
        A222LogError(
            "hns3_calc_pkt_buf failed: PktBuf=%lu TxBuf=%lu DvBuf=%lu Mps=%lu Dcb=%u\n",
            adapter->PktBufSize,
            adapter->TxBufSize,
            adapter->DvBufSize,
            mps,
            adapter->DcbSupported
        );
        return STATUS_INVALID_PARAMETER;
    }

    // 0x0901: TX packet buffer allocation
    {
        A222CmdDesc desc;
        A222InitCmdDesc(&desc, A222_OPC_TX_BUFF_ALLOC, FALSE);
        A222TxBuffAllocCmd *req = (A222TxBuffAllocCmd *)desc.data;
        for (ULONG i = 0u; i < A222_MAX_TC_NUM; i++) {
            req->txPktBuff[i] = bufCfg.tx_buf_units[i];
        }
        NTSTATUS status = ExecuteCommandsSync(adapter, &adapter->CSQ, &desc, 1u, 0u);
        if (!NT_SUCCESS(status)) {
            return status;
        }
    }

    // 0x0902: RX private + shared buffer allocation
    {
        A222CmdDesc desc;
        A222InitCmdDesc(&desc, A222_OPC_RX_PRIV_BUFF_ALLOC, FALSE);
        A222RxPrivBuffCmd *req = (A222RxPrivBuffCmd *)desc.data;
        for (ULONG i = 0u; i < A222_MAX_TC_NUM; i++) {
            req->bufNum[i] = bufCfg.rx_priv_units[i];
        }
        req->sharedBuf = bufCfg.rx_shared_units;
        NTSTATUS status = ExecuteCommandsSync(adapter, &adapter->CSQ, &desc, 1u, 0u);
        if (!NT_SUCCESS(status)) {
            return status;
        }
    }

    // 0x0903 & 0x0904: DCB waterlines & common thresholds (2 descriptors each)
    if (bufCfg.send_dcb_wl) {
        A222CmdDesc descs[2];
        for (ULONG d = 0u; d < 2u; d++) {
            A222InitCmdDesc(&descs[d], A222_OPC_RX_PRIV_WL_ALLOC, FALSE);
            if (d == 0u) {
                descs[d].flags |= A222_CMD_FLAG_NEXT;
            }
            A222RxWlDescCmd *req = (A222RxWlDescCmd *)descs[d].data;
            for (ULONG j = 0u; j < A222_TC_NUM_ONE_DESC; j++) {
                ULONG tcIdx = d * A222_TC_NUM_ONE_DESC + j;
                req->wl[j].high = bufCfg.rx_priv_wl_high[tcIdx];
                req->wl[j].low = bufCfg.rx_priv_wl_low[tcIdx];
            }
        }
        NTSTATUS status = ExecuteCommandsSync(adapter, &adapter->CSQ, descs, 2u, 0u);
        if (!NT_SUCCESS(status)) {
            return status;
        }

        for (ULONG d = 0u; d < 2u; d++) {
            A222InitCmdDesc(&descs[d], A222_OPC_RX_COM_THRD_ALLOC, FALSE);
            if (d == 0u) {
                descs[d].flags |= A222_CMD_FLAG_NEXT;
            }
            A222RxWlDescCmd *req = (A222RxWlDescCmd *)descs[d].data;
            for (ULONG j = 0u; j < A222_TC_NUM_ONE_DESC; j++) {
                ULONG tcIdx = d * A222_TC_NUM_ONE_DESC + j;
                req->wl[j].high = bufCfg.rx_com_thrd_high[tcIdx];
                req->wl[j].low = bufCfg.rx_com_thrd_low[tcIdx];
            }
        }
        status = ExecuteCommandsSync(adapter, &adapter->CSQ, descs, 2u, 0u);
        if (!NT_SUCCESS(status)) {
            return status;
        }
    }

    // 0x0905: RX common waterline
    {
        A222CmdDesc desc;
        A222InitCmdDesc(&desc, A222_OPC_RX_COM_WL_ALLOC, FALSE);
        A222RxComWlCmd *req = (A222RxComWlCmd *)desc.data;
        req->comWl.high = bufCfg.rx_com_wl_high;
        req->comWl.low = bufCfg.rx_com_wl_low;
        NTSTATUS status = ExecuteCommandsSync(adapter, &adapter->CSQ, &desc, 1u, 0u);
        if (!NT_SUCCESS(status)) {
            return status;
        }
    }

    return STATUS_SUCCESS;
}

static NTSTATUS A222InitMac(
    _In_ A222_ADAPTER *adapter
) {
    ULONG initialMtu = (adapter->MtuSize != 0u) ? adapter->MtuSize : A222_DEFAULT_MTU;
    ULONG mps = hns3_mtu_to_mps(initialMtu);

    // 0x0309: Speed & duplex (apply *SpeedDuplex on Fiber when valid & supported)
    BYTE initFwSpeed = adapter->Config.DefaultSpeed;
    adapter->FiberSpeedForced = FALSE;
    if (adapter->Config.MediaType == A222_MEDIA_TYPE_FIBER &&
        adapter->ConfiguredSpeedDuplex != HNS3_SPEED_DUPLEX_AUTO) {
        hns3_speed_duplex_plan_t speedPlan;
        hns3_speed_duplex_resolve(
            adapter->ConfiguredSpeedDuplex,
            adapter->Config.MediaType,
            adapter->Config.SpeedAbility,
            adapter->Config.DefaultSpeed,
            &speedPlan
        );
        if (speedPlan.valid && speedPlan.forced) {
            initFwSpeed = speedPlan.fw_speed;
            adapter->CurrentSpeedMbps = speedPlan.speed_mbps;
            adapter->FiberSpeedForced = TRUE;
            A222LogInfo("Fiber *SpeedDuplex=%lu -> forcing %lu Mbps Full (fwSpeed=%u)\n",
                adapter->ConfiguredSpeedDuplex, speedPlan.speed_mbps, initFwSpeed);
        } else {
            A222LogInfo(
                "Fiber *SpeedDuplex=%lu unsupported for SpeedAbility=0x%04x; using Auto\n",
                adapter->ConfiguredSpeedDuplex,
                adapter->Config.SpeedAbility
            );
        }
    }

    NTSTATUS status = A222ConfigureSpeedDup(adapter, initFwSpeed);
    if (!NT_SUCCESS(status)) {
        A222LogError("CONFIG_SPEED_DUP (0x0309) failed: 0x%08lx\n", status);
        return status;
    }

    // 0x0308: Max / min frame size
    {
        A222CmdDesc desc;
        A222InitCmdDesc(&desc, A222_OPC_CONFIG_MAX_FRM_SIZE, FALSE);
        A222ConfigMaxFrmSizeCmd *req = (A222ConfigMaxFrmSizeCmd *)desc.data;
        req->maxFrmSize = (USHORT)mps;
        req->minFrmSize = (BYTE)A222_MIN_FRAME_SIZE;
        status = ExecuteCommandsSync(adapter, &adapter->CSQ, &desc, 1u, 0u);
        if (!NT_SUCCESS(status)) {
            A222LogError("CONFIG_MAX_FRM_SIZE (0x0308) failed: 0x%08lx\n", status);
            return status;
        }
    }

    // 0x0301 RMW: Clear APP loopback bit
    {
        A222CmdDesc desc;
        A222InitCmdDesc(&desc, A222_OPC_CONFIG_MAC_MODE, TRUE);
        status = ExecuteCommandsSync(adapter, &adapter->CSQ, &desc, 1u, 0u);
        if (!NT_SUCCESS(status)) {
            A222LogError("CONFIG_MAC_MODE read (0x0301) failed: 0x%08lx\n", status);
            return status;
        }

        desc.data[0] &= ~A222_MAC_APP_LP_BIT;
        A222ReuseCmdDesc(&desc, FALSE);
        status = ExecuteCommandsSync(adapter, &adapter->CSQ, &desc, 1u, 0u);
        if (!NT_SUCCESS(status)) {
            A222LogError("CONFIG_MAC_MODE clear APP LP (0x0301) failed: 0x%08lx\n", status);
            return status;
        }
    }

    // 0x0315: Clear serial & parallel SerDes loopback
    status = A222ClearSerdesLoopback(adapter, (BYTE)A222_LB_SERDES_SERIAL_BIT);
    if (!NT_SUCCESS(status)) {
        A222LogError("Clear serial SerDes loopback failed: 0x%08lx\n", status);
        return status;
    }

    status = A222ClearSerdesLoopback(adapter, (BYTE)A222_LB_SERDES_PARALLEL_BIT);
    if (!NT_SUCCESS(status)) {
        A222LogError("Clear parallel SerDes loopback failed: 0x%08lx\n", status);
        return status;
    }

    // 0x0901..0x0905: Packet buffer allocation
    status = A222InitPacketBuffers(adapter, mps);
    if (!NT_SUCCESS(status)) {
        A222LogError("Packet buffer allocation failed: 0x%08lx\n", status);
        return status;
    }

    return STATUS_SUCCESS;
}

static NTSTATUS A222InitVlan(
    _In_ A222_ADAPTER *adapter
) {
    NTSTATUS status;

    if (!adapter->VlanConfigInitialized) {
        adapter->PriorityTaggingEnabled = TRUE;
        adapter->VlanTaggingEnabled = TRUE;
        adapter->RxVlanStripEnabled = TRUE;
    }

    // 0x1100 RMW #1: vlan_type = 0 (VF/vport 0 = PF), disable PF vport RX VLAN filter
    // (clear HCLGE_FILTER_FE_EGRESS = 0x0A) so all VIDs 0..4094 pass to NetAdapterCx.
    {
        A222CmdDesc desc;
        A222InitCmdDesc(&desc, A222_OPC_VLAN_FILTER_CTRL, TRUE);
        A222VlanFilterCtrlCmd *req = (A222VlanFilterCtrlCmd *)desc.data;
        req->vlanType = HNS3_VLAN_FILTER_TYPE_VF;
        req->vfId = 0u;
        status = ExecuteCommandsSync(adapter, &adapter->CSQ, &desc, 1u, 0u);
        if (!NT_SUCCESS(status)) {
            return status;
        }

        req->vlanFe &= (BYTE)(0xFFu ^ HNS3_VLAN_FILTER_FE_EGRESS);
        A222ReuseCmdDesc(&desc, FALSE);
        status = ExecuteCommandsSync(adapter, &adapter->CSQ, &desc, 1u, 0u);
        if (!NT_SUCCESS(status)) {
            return status;
        }
    }

    // 0x1100 RMW #2: vlan_type = 1 (PORT), disable port RX VLAN filter
    // (clear HCLGE_FILTER_FE_INGRESS = 0x05) so trunk/Hyper-V/802.1Q frames are not dropped.
    {
        A222CmdDesc desc;
        A222InitCmdDesc(&desc, A222_OPC_VLAN_FILTER_CTRL, TRUE);
        A222VlanFilterCtrlCmd *req = (A222VlanFilterCtrlCmd *)desc.data;
        req->vlanType = HNS3_VLAN_FILTER_TYPE_PORT;
        req->vfId = 0u;
        status = ExecuteCommandsSync(adapter, &adapter->CSQ, &desc, 1u, 0u);
        if (!NT_SUCCESS(status)) {
            return status;
        }

        req->vlanFe &= (BYTE)(0xFFu ^ HNS3_VLAN_FILTER_FE_INGRESS);
        A222ReuseCmdDesc(&desc, FALSE);
        status = ExecuteCommandsSync(adapter, &adapter->CSQ, &desc, 1u, 0u);
        if (!NT_SUCCESS(status)) {
            return status;
        }
    }

    // 0x1002: RX VLAN EtherTypes (four 0x8100)
    {
        A222CmdDesc desc;
        A222InitCmdDesc(&desc, A222_OPC_MAC_VLAN_TYPE_ID, FALSE);
        A222RxVlanTypeCfgCmd *req = (A222RxVlanTypeCfgCmd *)desc.data;
        req->otFstVlanType = A222_ETH_P_8021Q;
        req->otSecVlanType = A222_ETH_P_8021Q;
        req->inFstVlanType = A222_ETH_P_8021Q;
        req->inSecVlanType = A222_ETH_P_8021Q;
        status = ExecuteCommandsSync(adapter, &adapter->CSQ, &desc, 1u, 0u);
        if (!NT_SUCCESS(status)) {
            return status;
        }
    }

    // 0x1003: TX VLAN EtherTypes (two 0x8100)
    {
        A222CmdDesc desc;
        A222InitCmdDesc(&desc, A222_OPC_MAC_VLAN_INSERT, FALSE);
        A222TxVlanTypeCfgCmd *req = (A222TxVlanTypeCfgCmd *)desc.data;
        req->otVlanType = A222_ETH_P_8021Q;
        req->inVlanType = A222_ETH_P_8021Q;
        status = ExecuteCommandsSync(adapter, &adapter->CSQ, &desc, 1u, 0u);
        if (!NT_SUCCESS(status)) {
            return status;
        }
    }

    // 0x0F01: Port TX VLAN config (accept tagged/untagged, port-based insertion off)
    {
        A222CmdDesc desc;
        A222InitCmdDesc(&desc, A222_OPC_VLAN_PORT_TX_CFG, FALSE);
        A222VportVtagTxCfgCmd *req = (A222VportVtagTxCfgCmd *)desc.data;
        req->vportVlanCfg = HNS3_VPORT_TX_CFG_DEF;
        req->vfBitmap[0] = 0x01u;
        status = ExecuteCommandsSync(adapter, &adapter->CSQ, &desc, 1u, 0u);
        if (!NT_SUCCESS(status)) {
            return status;
        }
    }

    // 0x0F02: Port RX VLAN config (strip outer/single 802.1Q tag into RX descriptor)
    status = A222SetRxVlanStrip(adapter, adapter->RxVlanStripEnabled);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    // 0x1102: Add VLAN 0 to VF/vport 0 filter (2 descriptors)
    {
        A222CmdDesc descs[2];
        A222InitCmdDesc(&descs[0], A222_OPC_VLAN_FILTER_VF_CFG, FALSE);
        A222InitCmdDesc(&descs[1], A222_OPC_VLAN_FILTER_VF_CFG, FALSE);
        descs[0].flags |= A222_CMD_FLAG_NEXT;

        A222VlanFilterVfCfgCmd *req0 = (A222VlanFilterVfCfgCmd *)descs[0].data;
        req0->vlanId = 0u;
        req0->vlanCfg = 0u;
        req0->vfBitmap[0] = 0x01u;

        status = ExecuteCommandsSync(adapter, &adapter->CSQ, descs, 2u, 0u);
        if (!NT_SUCCESS(status)) {
            return status;
        }
    }

    // 0x1101: Add VLAN 0 to PF filter
    {
        A222CmdDesc desc;
        A222InitCmdDesc(&desc, A222_OPC_VLAN_FILTER_PF_CFG, FALSE);
        A222VlanFilterPfCfgCmd *req = (A222VlanFilterPfCfgCmd *)desc.data;
        req->vlanOffset = 0u;
        req->vlanCfg = 0u;
        req->vlanOffsetBitmap[0] = 0x01u;

        status = ExecuteCommandsSync(adapter, &adapter->CSQ, &desc, 1u, 0u);
        if (!NT_SUCCESS(status)) {
            return status;
        }
    }

    return STATUS_SUCCESS;
}

static NTSTATUS A222InitTmScheduling(
    _In_ A222_ADAPTER *adapter
) {
    NTSTATUS status;
    ULONG tcMax = (adapter->DcbSupported && adapter->Config.TCCount > 0u) ?
        (ULONG)adapter->Config.TCCount : 1u;
    if (tcMax > A222_MAX_TC_NUM) {
        tcMax = A222_MAX_TC_NUM;
    }

    // 0x0709: PRI_TO_TC_MAPPING (all UP -> TC0)
    {
        A222CmdDesc desc;
        A222InitCmdDesc(&desc, A222_OPC_PRI_TO_TC_MAPPING, FALSE);
        status = ExecuteCommandsSync(adapter, &adapter->CSQ, &desc, 1u, 0u);
        if (!NT_SUCCESS(status)) {
            return status;
        }
    }

    // 0x0804: PG_TO_PRI_LINK (pg=0, pri_map=0x01)
    {
        A222CmdDesc desc;
        A222InitCmdDesc(&desc, A222_OPC_TM_PG_TO_PRI_LINK, FALSE);
        A222PgToPriLinkCmd *req = (A222PgToPriLinkCmd *)desc.data;
        req->pgId = 0u;
        req->priBitMap = 0x01u;
        status = ExecuteCommandsSync(adapter, &adapter->CSQ, &desc, 1u, 0u);
        if (!NT_SUCCESS(status)) {
            return status;
        }
    }

    // 0x0805: QS_TO_PRI_LINK (i = 0..tcMax-1)
    for (ULONG i = 0u; i < tcMax; i++) {
        A222CmdDesc desc;
        A222InitCmdDesc(&desc, A222_OPC_TM_QS_TO_PRI_LINK, FALSE);
        A222QsToPriLinkCmd *req = (A222QsToPriLinkCmd *)desc.data;
        req->qsId = (USHORT)i;
        req->priority = 0u;
        req->linkVld = (i == 0u) ? 1u : 0u;
        status = ExecuteCommandsSync(adapter, &adapter->CSQ, &desc, 1u, 0u);
        if (!NT_SUCCESS(status)) {
            return status;
        }
    }

    // 0x0806: NQ_TO_QS_LINK (j = 0..TQPNum-1 -> qset 0, valid bit 10)
    for (USHORT j = 0u; j < adapter->TQPNum; j++) {
        A222CmdDesc desc;
        A222InitCmdDesc(&desc, A222_OPC_TM_NQ_TO_QS_LINK, FALSE);
        A222NqToQsLinkCmd *req = (A222NqToQsLinkCmd *)desc.data;
        req->nqId = j;
        req->qsetId = 0x0400u;
        status = ExecuteCommandsSync(adapter, &adapter->CSQ, &desc, 1u, 0u);
        if (!NT_SUCCESS(status)) {
            return status;
        }
    }

    // 0x0810: Port shaper
    status = A222ConfigurePortShaper(adapter, adapter->CurrentSpeedMbps);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    // 0x080E: PG C-bucket shaper
    {
        A222CmdDesc desc;
        A222InitCmdDesc(&desc, A222_OPC_TM_PG_C_SHAPPING, FALSE);
        A222PgShappingCmd *req = (A222PgShappingCmd *)desc.data;
        req->pgId = 0u;
        req->shappingPara = A222_SHAPER_C_BUCKET_DEF;
        req->flag = 0x01u;
        req->rate = A222_MAX_TM_RATE_MBPS;
        status = ExecuteCommandsSync(adapter, &adapter->CSQ, &desc, 1u, 0u);
        if (!NT_SUCCESS(status)) {
            return status;
        }
    }

    // 0x080F: PG P-bucket shaper
    {
        A222CmdDesc desc;
        A222InitCmdDesc(&desc, A222_OPC_TM_PG_P_SHAPPING, FALSE);
        A222PgShappingCmd *req = (A222PgShappingCmd *)desc.data;
        req->pgId = 0u;
        req->shappingPara = hns3_shaper_para_calc(A222_MAX_TM_RATE_MBPS, A222_SHAPER_TICK_PG);
        req->flag = 0x01u;
        req->rate = A222_MAX_TM_RATE_MBPS;
        status = ExecuteCommandsSync(adapter, &adapter->CSQ, &desc, 1u, 0u);
        if (!NT_SUCCESS(status)) {
            return status;
        }
    }

    // 0x080C & 0x080D: PRI C/P shapers (i = 0..tcMax-1)
    for (ULONG i = 0u; i < tcMax; i++) {
        A222CmdDesc desc;
        A222PriShappingCmd *req;
        ULONG rate = (i == 0u) ? A222_MAX_TM_RATE_MBPS : 0u;

        A222InitCmdDesc(&desc, A222_OPC_TM_PRI_C_SHAPPING, FALSE);
        req = (A222PriShappingCmd *)desc.data;
        req->priId = (BYTE)i;
        req->shappingPara = (i == 0u) ? A222_SHAPER_C_BUCKET_DEF : 0u;
        req->flag = 0x01u;
        req->rate = rate;
        status = ExecuteCommandsSync(adapter, &adapter->CSQ, &desc, 1u, 0u);
        if (!NT_SUCCESS(status)) {
            return status;
        }

        A222InitCmdDesc(&desc, A222_OPC_TM_PRI_P_SHAPPING, FALSE);
        req = (A222PriShappingCmd *)desc.data;
        req->priId = (BYTE)i;
        req->shappingPara = (i == 0u) ?
            hns3_shaper_para_calc(A222_MAX_TM_RATE_MBPS, A222_SHAPER_TICK_PRI) : 0u;
        req->flag = 0x01u;
        req->rate = rate;
        status = ExecuteCommandsSync(adapter, &adapter->CSQ, &desc, 1u, 0u);
        if (!NT_SUCCESS(status)) {
            return status;
        }
    }

    // 0x0809: PG weight
    {
        A222CmdDesc desc;
        A222InitCmdDesc(&desc, A222_OPC_TM_PG_WEIGHT, FALSE);
        A222PgWeightCmd *req = (A222PgWeightCmd *)desc.data;
        req->pgId = 0u;
        req->dwrr = A222_TM_DWRR_WEIGHT_FULL;
        status = ExecuteCommandsSync(adapter, &adapter->CSQ, &desc, 1u, 0u);
        if (!NT_SUCCESS(status)) {
            return status;
        }
    }

    // 0x080B: PRI weight (i = 0..tcMax-1)
    for (ULONG i = 0u; i < tcMax; i++) {
        A222CmdDesc desc;
        A222InitCmdDesc(&desc, A222_OPC_TM_PRI_WEIGHT, FALSE);
        A222PriWeightCmd *req = (A222PriWeightCmd *)desc.data;
        req->priId = (BYTE)i;
        req->dwrr = (i == 0u) ? A222_TM_DWRR_WEIGHT_FULL : A222_TM_DWRR_WEIGHT_DEFAULT;
        status = ExecuteCommandsSync(adapter, &adapter->CSQ, &desc, 1u, 0u);
        if (!NT_SUCCESS(status)) {
            return status;
        }
    }

    // 0x080A: QS weight (i = 0..tcMax-1)
    for (ULONG i = 0u; i < tcMax; i++) {
        A222CmdDesc desc;
        A222InitCmdDesc(&desc, A222_OPC_TM_QS_WEIGHT, FALSE);
        A222QsWeightCmd *req = (A222QsWeightCmd *)desc.data;
        req->qsId = (USHORT)i;
        req->dwrr = (i == 0u) ? A222_TM_DWRR_WEIGHT_FULL : 0u;
        status = ExecuteCommandsSync(adapter, &adapter->CSQ, &desc, 1u, 0u);
        if (!NT_SUCCESS(status)) {
            return status;
        }
    }

    // 0x0843: ETS TC weight (DCB only, allow NOT_SUPPORTED)
    if (adapter->DcbSupported) {
        A222CmdDesc desc;
        A222InitCmdDesc(&desc, A222_OPC_ETS_TC_WEIGHT, FALSE);
        A222EtsTcWeightCmd *req = (A222EtsTcWeightCmd *)desc.data;
        req->tcWeight[0] = A222_TM_DWRR_WEIGHT_FULL;
        for (ULONG i = 1u; i < A222_MAX_TC_NUM; i++) {
            req->tcWeight[i] = A222_TM_DWRR_WEIGHT_DEFAULT;
        }
        req->weightOffset = A222_TM_ETS_WEIGHT_OFFSET;
        status = ExecuteCommandsSyncEx(adapter, &adapter->CSQ, &desc, 1u, 0u, TRUE, NULL);
        if (!NT_SUCCESS(status)) {
            return status;
        }
    }

    // 0x0812: PG scheduling mode (PG 0 = DWRR)
    {
        A222CmdDesc desc;
        A222InitCmdDesc(&desc, A222_OPC_TM_PG_SCH_MODE_CFG, FALSE);
        desc.data[0] = 0u;
        desc.data[1] = A222_TM_SCH_MODE_DWRR;
        status = ExecuteCommandsSync(adapter, &adapter->CSQ, &desc, 1u, 0u);
        if (!NT_SUCCESS(status)) {
            return status;
        }
    }

    // 0x0813: PRI scheduling mode (i = 0..tcMax-1)
    for (ULONG i = 0u; i < tcMax; i++) {
        A222CmdDesc desc;
        A222InitCmdDesc(&desc, A222_OPC_TM_PRI_SCH_MODE_CFG, FALSE);
        desc.data[0] = i;
        desc.data[1] = (i == 0u) ? A222_TM_SCH_MODE_DWRR : A222_TM_SCH_MODE_SP;
        status = ExecuteCommandsSync(adapter, &adapter->CSQ, &desc, 1u, 0u);
        if (!NT_SUCCESS(status)) {
            return status;
        }
    }

    // 0x0814: QS scheduling mode (i = 0..tcMax-1)
    for (ULONG i = 0u; i < tcMax; i++) {
        A222CmdDesc desc;
        A222InitCmdDesc(&desc, A222_OPC_TM_QS_SCH_MODE_CFG, FALSE);
        desc.data[0] = i;
        desc.data[1] = (i == 0u) ? A222_TM_SCH_MODE_DWRR : A222_TM_SCH_MODE_SP;
        status = ExecuteCommandsSync(adapter, &adapter->CSQ, &desc, 1u, 0u);
        if (!NT_SUCCESS(status)) {
            return status;
        }
    }

    // 0x0703: MAC pause parameters
    {
        A222CmdDesc desc;
        A222InitCmdDesc(&desc, A222_OPC_CFG_MAC_PARA, FALSE);
        A222CfgPauseParamCmd *req = (A222CfgPauseParamCmd *)desc.data;
        RtlCopyMemory(req->macAddr, adapter->CurrentAddress.Address, 6u);
        req->pauseTransGap = 0x7Fu;
        req->pauseTransTime = 0xFFFFu;
        RtlCopyMemory(req->macAddrExtra, adapter->CurrentAddress.Address, 6u);
        status = ExecuteCommandsSync(adapter, &adapter->CSQ, &desc, 1u, 0u);
        if (!NT_SUCCESS(status)) {
            return status;
        }
    }

    // 0x0701: MAC pause enable from *FlowControl configuration
    {
        BOOLEAN initTxPause = adapter->RegistryConfigRead ? adapter->ConfiguredTxPause : TRUE;
        BOOLEAN initRxPause = adapter->RegistryConfigRead ? adapter->ConfiguredRxPause : TRUE;
        status = A222ConfigureMacPause(adapter, initTxPause, initRxPause);
        if (!NT_SUCCESS(status)) {
            return status;
        }
        adapter->TxPauseEnabled = initTxPause;
        adapter->RxPauseEnabled = initRxPause;
    }

    // 0x0702 & 0x0815: PFC disable & backpressure to QSET mapping (DCB only)
    if (adapter->DcbSupported) {
        A222CmdDesc desc;
        A222InitCmdDesc(&desc, A222_OPC_CFG_PFC_PAUSE_EN, FALSE);
        A222PfcEnCmd *pfcReq = (A222PfcEnCmd *)desc.data;
        pfcReq->txRxEnBitmap = 0u;
        pfcReq->priEnBitmap = 0u;
        status = ExecuteCommandsSyncEx(adapter, &adapter->CSQ, &desc, 1u, 0u, TRUE, NULL);
        if (!NT_SUCCESS(status)) {
            return status;
        }

        for (BYTE grp = 0u; grp < A222_TM_BP_GROUP_COUNT; grp++) {
            A222InitCmdDesc(&desc, A222_OPC_TM_BP_TO_QSET_MAPPING, FALSE);
            A222BpToQsMapCmd *bpReq = (A222BpToQsMapCmd *)desc.data;
            bpReq->tcId = 0u;
            bpReq->qsGroupId = grp;
            bpReq->qsBitMap = (grp == 0u) ? 1u : 0u;
            status = ExecuteCommandsSync(adapter, &adapter->CSQ, &desc, 1u, 0u);
            if (!NT_SUCCESS(status)) {
                return status;
            }
        }
    }

    return STATUS_SUCCESS;
}

static NTSTATUS A222InitRss(
    _In_ A222_ADAPTER *adapter
) {
    NTSTATUS status;

    adapter->RssEnabled = FALSE;
    adapter->RssIndirInitialized = FALSE;
    adapter->RssProtocolType = 0u;
    RtlZeroMemory(adapter->RssIndirTable, sizeof(adapter->RssIndirTable));
    RtlCopyMemory(adapter->RssKey, A222DefaultRssKey, sizeof(adapter->RssKey));

    // 0x0D07 x 32: Indirection table -> all TQP 0
    const USHORT zeroQueue = 0u;
    status = A222SetRssIndirTable(adapter, &zeroQueue, 1u);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    // 0x0D01 x 3: Toeplitz (hfunc=0) + 40B MS key
    status = A222SetRssHashKey(adapter, A222DefaultRssKey, sizeof(A222DefaultRssKey));
    if (!NT_SUCCESS(status)) {
        return status;
    }

    // 0x0D02: RSS input tuples
    {
        static const BYTE defaultTuples[8] = {
            0x0Fu, 0x0Fu, 0x1Fu, 0x0Fu, 0x0Fu, 0x0Fu, 0x1Cu, 0x0Fu
        };
        A222CmdDesc desc;
        A222InitCmdDesc(&desc, A222_OPC_RSS_INPUT_TUPLE, FALSE);
        RtlCopyMemory(desc.data, defaultTuples, sizeof(defaultTuples));
        status = ExecuteCommandsSync(adapter, &adapter->CSQ, &desc, 1u, 0u);
        if (!NT_SUCCESS(status)) {
            return status;
        }
    }

    // 0x0D08: RSS TC mode (TC0 valid, offset=0, size=1 -> 0x8000)
    {
        A222CmdDesc desc;
        A222InitCmdDesc(&desc, A222_OPC_RSS_TC_MODE, FALSE);
        A222RssTcModeCmd *req = (A222RssTcModeCmd *)desc.data;
        req->rssTcMode[0] = hns3_encode_rss_tc_mode(HNS3_TRUE, 0u, 1u);
        status = ExecuteCommandsSync(adapter, &adapter->CSQ, &desc, 1u, 0u);
        if (!NT_SUCCESS(status)) {
            return status;
        }
    }

    return STATUS_SUCCESS;
}

static VOID A222PrepareMcEntry(
    _Out_ A222MacVlanTblEntryCmd *req,
    _In_reads_bytes_(6) const BYTE mac[6]
) {
    RtlZeroMemory(req, sizeof(*req));
    req->flags = 0x01u;
    req->entryType = 0x02u;
    req->mcMacEn = 0x01u;
    req->egressPort = 0u;
    RtlCopyMemory(req->macAddr, mac, 6u);
}

static BOOLEAN A222MacInList(
    _In_reads_bytes_(count * 6u) const BYTE *list,
    _In_ ULONG count,
    _In_reads_bytes_(6) const BYTE mac[6]
) {
    for (ULONG i = 0u; i < count; i++) {
        if (RtlEqualMemory(&list[(SIZE_T)i * 6u], mac, 6u)) {
            return TRUE;
        }
    }
    return FALSE;
}

static NTSTATUS A222AddMcMacAddr(
    _In_ A222_ADAPTER *adapter,
    _In_reads_bytes_(6) const BYTE mac[6],
    _Out_ BOOLEAN *overflow
) {
    *overflow = FALSE;

    if ((mac[0] & 0x01u) == 0u) {
        return STATUS_SUCCESS;
    }

    A222MacVlanTblEntryCmd req;
    A222PrepareMcEntry(&req, mac);

    A222CmdDesc descs[3];
    for (ULONG i = 0u; i < 3u; i++) {
        A222InitCmdDesc(&descs[i], A222_OPC_MAC_VLAN_ADD, TRUE);
        if (i < 2u) {
            descs[i].flags |= A222_CMD_FLAG_NEXT;
        }
    }
    RtlCopyMemory(descs[0].data, &req, sizeof(req));

    NTSTATUS status = ExecuteCommandsSync(adapter, &adapter->CSQ, descs, 3u, 0u);
    if (!NT_SUCCESS(status)) {
        A222LogError(
            "MC lookup (0x1000) failed for %02x:%02x:%02x:%02x:%02x:%02x: 0x%08lx\n",
            mac[0], mac[1], mac[2], mac[3], mac[4], mac[5], status
        );
        return status;
    }

    BYTE respCode = ((const A222MacVlanTblEntryCmd *)descs[0].data)->respCode;
    if (respCode != 0u) {
        RtlZeroMemory(descs[0].data, sizeof(descs[0].data));
        RtlZeroMemory(descs[1].data, sizeof(descs[1].data));
        RtlZeroMemory(descs[2].data, sizeof(descs[2].data));
    }

    (VOID)hns3_mc_bitmap_update(
        (uint32_t *)descs[1].data,
        (uint32_t *)descs[2].data,
        0u,
        HNS3_TRUE
    );

    for (ULONG i = 0u; i < 3u; i++) {
        descs[i].opcode = A222_OPC_MAC_VLAN_ADD;
        A222ReuseCmdDesc(&descs[i], FALSE);
        if (i < 2u) {
            descs[i].flags |= A222_CMD_FLAG_NEXT;
        }
    }
    RtlCopyMemory(descs[0].data, &req, sizeof(req));

    status = ExecuteCommandsSync(adapter, &adapter->CSQ, descs, 3u, 0u);
    if (!NT_SUCCESS(status)) {
        A222LogError(
            "MC add (0x1000) failed for %02x:%02x:%02x:%02x:%02x:%02x: 0x%08lx\n",
            mac[0], mac[1], mac[2], mac[3], mac[4], mac[5], status
        );
        return status;
    }

    respCode = ((const A222MacVlanTblEntryCmd *)descs[0].data)->respCode;
    if (respCode == 0u || respCode == 1u) {
        return STATUS_SUCCESS;
    }
    if (respCode == 2u || respCode == 3u) {
        A222LogInfo(
            "MC table overflow (respCode=%u) adding %02x:%02x:%02x:%02x:%02x:%02x\n",
            respCode, mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]
        );
        *overflow = TRUE;
        return STATUS_SUCCESS;
    }

    A222LogError(
        "MC add (0x1000) unexpected respCode=%u for %02x:%02x:%02x:%02x:%02x:%02x\n",
        respCode, mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]
    );
    return STATUS_UNSUCCESSFUL;
}

static NTSTATUS A222RemoveMcMacAddr(
    _In_ A222_ADAPTER *adapter,
    _In_reads_bytes_(6) const BYTE mac[6]
) {
    if ((mac[0] & 0x01u) == 0u) {
        return STATUS_SUCCESS;
    }

    A222MacVlanTblEntryCmd req;
    A222PrepareMcEntry(&req, mac);

    A222CmdDesc descs[3];
    for (ULONG i = 0u; i < 3u; i++) {
        A222InitCmdDesc(&descs[i], A222_OPC_MAC_VLAN_ADD, TRUE);
        if (i < 2u) {
            descs[i].flags |= A222_CMD_FLAG_NEXT;
        }
    }
    RtlCopyMemory(descs[0].data, &req, sizeof(req));

    NTSTATUS status = ExecuteCommandsSync(adapter, &adapter->CSQ, descs, 3u, 0u);
    if (!NT_SUCCESS(status)) {
        A222LogError(
            "MC lookup before remove (0x1000) failed for %02x:%02x:%02x:%02x:%02x:%02x: 0x%08lx\n",
            mac[0], mac[1], mac[2], mac[3], mac[4], mac[5], status
        );
        return status;
    }

    BYTE respCode = ((const A222MacVlanTblEntryCmd *)descs[0].data)->respCode;
    if (respCode == 1u) {
        return STATUS_SUCCESS;
    }
    if (respCode != 0u) {
        A222LogError(
            "MC lookup before remove (0x1000) unexpected respCode=%u for %02x:%02x:%02x:%02x:%02x:%02x\n",
            respCode, mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]
        );
        return STATUS_UNSUCCESSFUL;
    }

    (VOID)hns3_mc_bitmap_update(
        (uint32_t *)descs[1].data,
        (uint32_t *)descs[2].data,
        0u,
        HNS3_FALSE
    );

    if (hns3_mc_bitmap_is_empty(
            (const uint32_t *)descs[1].data,
            (const uint32_t *)descs[2].data)) {
        A222CmdDesc rmDesc;
        A222InitCmdDesc(&rmDesc, A222_OPC_MAC_VLAN_REMOVE, FALSE);
        RtlCopyMemory(rmDesc.data, &req, sizeof(req));

        status = ExecuteCommandsSync(adapter, &adapter->CSQ, &rmDesc, 1u, 0u);
        if (!NT_SUCCESS(status)) {
            A222LogError(
                "MC remove (0x1001) failed for %02x:%02x:%02x:%02x:%02x:%02x: 0x%08lx\n",
                mac[0], mac[1], mac[2], mac[3], mac[4], mac[5], status
            );
            return status;
        }

        respCode = ((const A222MacVlanTblEntryCmd *)rmDesc.data)->respCode;
        if (respCode != 0u && respCode != 1u) {
            A222LogError(
                "MC remove (0x1001) unexpected respCode=%u for %02x:%02x:%02x:%02x:%02x:%02x\n",
                respCode, mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]
            );
            return STATUS_UNSUCCESSFUL;
        }
        return STATUS_SUCCESS;
    }

    for (ULONG i = 0u; i < 3u; i++) {
        descs[i].opcode = A222_OPC_MAC_VLAN_ADD;
        A222ReuseCmdDesc(&descs[i], FALSE);
        if (i < 2u) {
            descs[i].flags |= A222_CMD_FLAG_NEXT;
        }
    }
    RtlCopyMemory(descs[0].data, &req, sizeof(req));

    status = ExecuteCommandsSync(adapter, &adapter->CSQ, descs, 3u, 0u);
    if (!NT_SUCCESS(status)) {
        A222LogError(
            "MC bitmap update on remove (0x1000) failed for %02x:%02x:%02x:%02x:%02x:%02x: 0x%08lx\n",
            mac[0], mac[1], mac[2], mac[3], mac[4], mac[5], status
        );
        return status;
    }

    respCode = ((const A222MacVlanTblEntryCmd *)descs[0].data)->respCode;
    if (respCode != 0u && respCode != 1u) {
        A222LogError(
            "MC bitmap update on remove (0x1000) unexpected respCode=%u for %02x:%02x:%02x:%02x:%02x:%02x\n",
            respCode, mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]
        );
        return STATUS_UNSUCCESSFUL;
    }

    return STATUS_SUCCESS;
}

static NTSTATUS A222AddPfUnicastMac(
    _In_ A222_ADAPTER *adapter
) {
    A222CmdDesc desc;
    A222InitCmdDesc(&desc, A222_OPC_MAC_VLAN_ADD, TRUE);

    A222MacVlanTblEntryCmd *req = (A222MacVlanTblEntryCmd *)desc.data;
    req->flags = 0x01u;
    RtlCopyMemory(req->macAddr, adapter->CurrentAddress.Address, 6u);

    NTSTATUS status = ExecuteCommandsSync(adapter, &adapter->CSQ, &desc, 1u, 0u);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    if (req->respCode != 0u) {
        A222InitCmdDesc(&desc, A222_OPC_MAC_VLAN_ADD, FALSE);
        req = (A222MacVlanTblEntryCmd *)desc.data;
        req->flags = 0x01u;
        RtlCopyMemory(req->macAddr, adapter->CurrentAddress.Address, 6u);

        status = ExecuteCommandsSync(adapter, &adapter->CSQ, &desc, 1u, 0u);
        if (!NT_SUCCESS(status)) {
            return status;
        }
        if (req->respCode != 0u) {
            A222LogError("MAC_VLAN_ADD (0x1000) returned respCode=%u\n", req->respCode);
        }
    }

    return STATUS_SUCCESS;
}

static NTSTATUS A222QueryAndUpdateSfpSpeed(
    _In_ A222_ADAPTER *adapter
) {
    if (!adapter->SupportSfpQuery) {
        return STATUS_SUCCESS;
    }

    A222CmdDesc desc;
    A222InitCmdDesc(&desc, A222_OPC_GET_SFP_INFO, TRUE);
    A222SfpInfoCmd *resp = (A222SfpInfoCmd *)desc.data;
    resp->queryType = 1u; // QUERY_ACTIVE_SPEED

    USHORT fwRet = 0u;
    NTSTATUS status = ExecuteCommandsSyncEx(
        adapter,
        &adapter->CSQ,
        &desc,
        1u,
        0u,
        TRUE,
        &fwRet
    );
    if (!NT_SUCCESS(status)) {
        return status;
    }
    if (fwRet == A222_CMD_RET_NOT_SUPPORTED) {
        adapter->SupportSfpQuery = FALSE;
        A222LogInfo("GET_SFP_INFO (0x7104) not supported by firmware; using default speed %lu Mbps\n",
            adapter->CurrentSpeedMbps);
        return STATUS_SUCCESS;
    }

    adapter->SfpActiveSpeed = resp->speed;
    adapter->SfpSpeedAbility = resp->speedAbility;
    adapter->SfpModuleType = resp->moduleType;
    adapter->SfpActiveFec = resp->activeFec;
    adapter->SfpFecAbility = resp->fecAbility;
    adapter->SfpAutoneg = resp->autoneg;
    adapter->SfpAutonegAbility = resp->autonegAbility;
    adapter->SfpLaneNum = resp->laneNum;

    if (resp->speedAbility == 0u && adapter->FiberSpeedForced) {
        // Legacy FW returns nominal SFP speed when speedAbility == 0; do not clobber
        // user-forced Fiber speed or TM port shaper.
        return STATUS_SUCCESS;
    }

    if (resp->speed > 0u && resp->speed != adapter->CurrentSpeedMbps) {
        adapter->CurrentSpeedMbps = resp->speed;
        A222LogInfo(
            "SFP speed updated: %lu Mbps (speedAbility=0x%08lx modType=0x%lx fec=%u/%u)\n",
            resp->speed,
            resp->speedAbility,
            resp->moduleType,
            resp->activeFec,
            resp->fecAbility
        );

        if (resp->speedAbility == 0u) {
            BYTE fwSpeed = hns3_mbps_to_fw_speed(resp->speed);
            if (fwSpeed != 0xFFu) {
                NTSTATUS spdStatus = A222ConfigureSpeedDup(adapter, fwSpeed);
                if (!NT_SUCCESS(spdStatus)) {
                    A222LogError("Failed to push SFP speed %lu Mbps via 0x0309: 0x%08lx\n",
                        resp->speed, spdStatus);
                }
            }
        }

        NTSTATUS shaperStatus = A222ConfigurePortShaper(adapter, resp->speed);
        if (!NT_SUCCESS(shaperStatus)) {
            A222LogError("Failed to update port shaper for %lu Mbps: 0x%08lx\n",
                resp->speed, shaperStatus);
        }
    }

    return STATUS_SUCCESS;
}

_Use_decl_annotations_
NTSTATUS A222UpdateHwStatsLocked(
    A222_ADAPTER *adapter
) {
    if (!A222IsCsqReady(adapter)) {
        return STATUS_DEVICE_NOT_READY;
    }

    // 1. Read and accumulate clear-on-read HW MAC statistics (0x0034 preferred, 0x0032 fallback).
    // Reuse adapter->MacStatsDescs (protected by MacStateLock) to keep kernel stack usage low.
    A222CmdDesc *descs = adapter->MacStatsDescs;
    USHORT descCount = adapter->UseLegacyMacStats ? 21u : 22u;
    USHORT opcode = adapter->UseLegacyMacStats ? A222_OPC_STATS_MAC : A222_OPC_STATS_MAC_ALL;
    USHORT maxRegs = adapter->UseLegacyMacStats ? HNS3_MAC_STATS_LEGACY_V1 : HNS3_MAC_STATS_MAX_V1;
    USHORT fwRet = 0u;

    RtlZeroMemory(descs, sizeof(adapter->MacStatsDescs));
    A222InitCmdDesc(&descs[0], opcode, TRUE);

    NTSTATUS status = ExecuteCommandsPassiveSyncEx(
        adapter,
        &adapter->CSQ,
        descs,
        descCount,
        10u,
        !adapter->UseLegacyMacStats,
        &fwRet
    );
    if (NT_SUCCESS(status) && !adapter->UseLegacyMacStats && fwRet == A222_CMD_RET_NOT_SUPPORTED) {
        adapter->UseLegacyMacStats = TRUE;
        descCount = 21u;
        opcode = A222_OPC_STATS_MAC;
        maxRegs = HNS3_MAC_STATS_LEGACY_V1;

        RtlZeroMemory(descs, sizeof(adapter->MacStatsDescs));
        A222InitCmdDesc(&descs[0], opcode, TRUE);
        status = ExecuteCommandsPassiveSyncEx(adapter, &adapter->CSQ, descs, descCount, 10u, FALSE, NULL);
    }
    if (!NT_SUCCESS(status)) {
        A222LogError("A222UpdateHwStatsLocked: MAC stats (0x%04x) failed: 0x%08lx\n", opcode, status);
        return status;
    }

    USHORT count = hns3_mac_stats_unpack_accumulate(
        (const hns3_cmd_desc_t *)descs,
        descCount,
        adapter->MacStats,
        maxRegs
    );
    adapter->MacStatsCount = count;

    // 2. Read and accumulate clear-on-read per-TQP HW TX/RX packet counters (0x0B03 / 0x0B13).
    USHORT tqpCount = adapter->TQPNum;
    if (tqpCount > A222_MAX_QUEUES) {
        tqpCount = A222_MAX_QUEUES;
    }
    for (USHORT q = 0u; q < tqpCount; q++) {
        A222CmdDesc tqpDesc;
        A222InitCmdDesc(&tqpDesc, A222_OPC_QUERY_TX_STATS, TRUE);
        tqpDesc.data[0] = (ULONG)q;
        if (NT_SUCCESS(ExecuteCommandsSyncEx(adapter, &adapter->CSQ, &tqpDesc, 1u, 0u, TRUE, &fwRet)) &&
            fwRet == 0u) {
            adapter->TqpTxHwPkts[q] += (UINT64)tqpDesc.data[1];
        }

        A222InitCmdDesc(&tqpDesc, A222_OPC_QUERY_RX_STATS, TRUE);
        tqpDesc.data[0] = (ULONG)q;
        if (NT_SUCCESS(ExecuteCommandsSyncEx(adapter, &adapter->CSQ, &tqpDesc, 1u, 0u, TRUE, &fwRet)) &&
            fwRet == 0u) {
            adapter->TqpRxHwPkts[q] += (UINT64)tqpDesc.data[1];
        }
    }

    adapter->LastHwStatsRefresh100ns = KeQueryInterruptTime();
    return STATUS_SUCCESS;
}

static NTSTATUS A222ReadSfpEepromChunkLocked(
    _In_ A222_ADAPTER *adapter,
    _In_ USHORT offset,
    _In_ USHORT chunkLen,
    _Out_writes_bytes_(chunkLen) BYTE *dst
) {
    A222CmdDesc descs[HNS3_SFP_CMD_DESC_NUM];
    for (USHORT i = 0u; i < HNS3_SFP_CMD_DESC_NUM; i++) {
        A222InitCmdDesc(&descs[i], A222_OPC_GET_SFP_EEPROM, TRUE);
        if (i + 1u < HNS3_SFP_CMD_DESC_NUM) {
            descs[i].flags |= A222_CMD_FLAG_NEXT;
        }
    }
    descs[0].data[0] = (ULONG)offset | ((ULONG)chunkLen << 16);

    USHORT fwRet = 0u;
    NTSTATUS status = ExecuteCommandsPassiveSyncEx(
        adapter,
        &adapter->CSQ,
        descs,
        HNS3_SFP_CMD_DESC_NUM,
        30u,
        TRUE,
        &fwRet
    );
    if (!NT_SUCCESS(status)) {
        return status;
    }
    if (fwRet == A222_CMD_RET_NOT_SUPPORTED) {
        return STATUS_NOT_SUPPORTED;
    }

    USHORT copied = hns3_sfp_eeprom_unpack_chunk(
        (const hns3_cmd_desc_t *)descs,
        dst,
        chunkLen,
        chunkLen
    );
    return (copied == chunkLen) ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL;
}

_Use_decl_annotations_
NTSTATUS A222ReadSfpEepromLocked(
    A222_ADAPTER *adapter,
    BYTE *buf,
    USHORT bufCap,
    BOOLEAN *present,
    USHORT *outLen
) {
    *present = FALSE;
    *outLen = 0u;

    if (!A222IsCsqReady(adapter)) {
        return STATUS_DEVICE_NOT_READY;
    }
    if (adapter->Config.MediaType != A222_MEDIA_TYPE_FIBER ||
        adapter->HardwareRevision < A222_HARDWARE_REV2) {
        return STATUS_SUCCESS;
    }

    // 0x7101: Check SFP module presence first (PASSIVE_LEVEL sleep-poll).
    A222CmdDesc existDesc;
    A222InitCmdDesc(&existDesc, A222_OPC_GET_SFP_EXIST, TRUE);
    USHORT fwRet = 0u;
    NTSTATUS status = ExecuteCommandsPassiveSyncEx(
        adapter,
        &adapter->CSQ,
        &existDesc,
        1u,
        30u,
        TRUE,
        &fwRet
    );
    if (!NT_SUCCESS(status)) {
        A222LogError("A222ReadSfpEepromLocked: GET_SFP_EXIST (0x7101) failed: 0x%08lx\n", status);
        return status;
    }
    if (fwRet == A222_CMD_RET_NOT_SUPPORTED || existDesc.data[0] == 0u) {
        return STATUS_SUCCESS;
    }

    *present = TRUE;

    // Probe first 2 bytes to determine SFF-8472 (512B) vs SFF-8436/8636 (640B).
    BYTE idHdr[2] = { 0 };
    status = A222ReadSfpEepromChunkLocked(adapter, 0u, 2u, idHdr);
    if (!NT_SUCCESS(status)) {
        A222LogError("A222ReadSfpEepromLocked: header probe (0x7100) failed: 0x%08lx\n", status);
        return status;
    }

    USHORT totalLen = hns3_sfp_eeprom_expected_len(idHdr[0]);
    if (totalLen > bufCap) {
        totalLen = bufCap;
    }

    USHORT offset = 0u;
    while (offset < totalLen) {
        USHORT rem = (USHORT)(totalLen - offset);
        USHORT chunk = (rem > HNS3_SFP_MAX_CHUNK_LEN) ? (USHORT)HNS3_SFP_MAX_CHUNK_LEN : rem;
        status = A222ReadSfpEepromChunkLocked(adapter, offset, chunk, buf + offset);
        if (!NT_SUCCESS(status)) {
            A222LogError(
                "A222ReadSfpEepromLocked: chunk offset=%u len=%u failed: 0x%08lx\n",
                offset, chunk, status
            );
            return status;
        }
        offset = (USHORT)(offset + chunk);
    }

    *outLen = totalLen;
    return STATUS_SUCCESS;
}

static __declspec(noinline) VOID A222LogSfpSummaryLocked(
    _In_ A222_ADAPTER *adapter
) {
    BOOLEAN present = FALSE;
    USHORT eepromLen = 0u;

    NTSTATUS status = A222ReadSfpEepromLocked(
        adapter,
        adapter->SfpEepromCache,
        (USHORT)sizeof(adapter->SfpEepromCache),
        &present,
        &eepromLen
    );
    if (!NT_SUCCESS(status)) {
        return;
    }
    adapter->SfpEepromCachePresent = present;
    adapter->SfpEepromCacheLen = eepromLen;
    adapter->LastSfpEepromRead100ns = KeQueryInterruptTime();

    if (!present || eepromLen < 96u) {
        return;
    }

    hns3_sfp_parsed_t sfp;
    if (!hns3_sfp_parse_sff8472(adapter->SfpEepromCache, eepromLen, &sfp)) {
        return;
    }

    if (sfp.ddm_valid) {
        const char *tempSign = (sfp.temp_millic < 0) ? "-" : "";
        ULONG absTemp = (ULONG)((sfp.temp_millic < 0) ? -sfp.temp_millic : sfp.temp_millic);
        A222LogInfo(
            "SFP module: %s %s rev=%s SN=%s %uMb/s %unm DDM: Temp=%s%lu.%luC Vcc=%u.%02uV Bias=%u.%02umA Tx=%u.%uuW Rx=%u.%uuW\n",
            sfp.vendor_name,
            sfp.part_number,
            sfp.vendor_rev,
            sfp.serial_number,
            sfp.nominal_bitrate_mbps,
            sfp.wavelength_nm,
            tempSign,
            absTemp / 1000u,
            (absTemp % 1000u) / 100u,
            sfp.vcc_uv / 1000000u,
            (sfp.vcc_uv % 1000000u) / 10000u,
            sfp.tx_bias_ua / 1000u,
            (sfp.tx_bias_ua % 1000u) / 10u,
            sfp.tx_power_01uw / 10u,
            sfp.tx_power_01uw % 10u,
            sfp.rx_power_01uw / 10u,
            sfp.rx_power_01uw % 10u
        );
    } else if (sfp.wavelength_nm > 0u) {
        A222LogInfo(
            "SFP module: %s %s rev=%s SN=%s %uMb/s %unm (no internal-cal SFF-8472 DDM)\n",
            sfp.vendor_name,
            sfp.part_number,
            sfp.vendor_rev,
            sfp.serial_number,
            sfp.nominal_bitrate_mbps,
            sfp.wavelength_nm
        );
    } else {
        A222LogInfo(
            "SFP module: %s %s rev=%s SN=%s %uMb/s Copper DAC (no DDM)\n",
            sfp.vendor_name,
            sfp.part_number,
            sfp.vendor_rev,
            sfp.serial_number,
            sfp.nominal_bitrate_mbps
        );
    }
}

_Use_decl_annotations_
NTSTATUS A222InitHardwarePf(
    A222_ADAPTER *adapter
) {
    TraceEntry(
        TraceLoggingPointer(adapter, "Adapter")
    );

    NTSTATUS status = STATUS_SUCCESS;

    ULONG initialSpeed = hns3_fw_speed_to_mbps(adapter->Config.DefaultSpeed);
    if (initialSpeed == 0u) {
        initialSpeed = 1000u;
    }
    adapter->CurrentSpeedMbps = initialSpeed;
    adapter->FullDuplex = TRUE;
    adapter->TxPauseEnabled = adapter->RegistryConfigRead ? adapter->ConfiguredTxPause : TRUE;
    adapter->RxPauseEnabled = adapter->RegistryConfigRead ? adapter->ConfiguredRxPause : TRUE;
    adapter->SupportSfpQuery = (adapter->Config.MediaType == A222_MEDIA_TYPE_FIBER) ? TRUE : FALSE;
    adapter->SfpInfoLogged = FALSE;
    adapter->LinkUp = FALSE;
    adapter->MacEnabled = FALSE;
    RtlZeroMemory(adapter->McAddrList, sizeof(adapter->McAddrList));
    adapter->McAddrCount = 0u;
    adapter->McTableOverflow = FALSE;
    adapter->PromiscUc = FALSE;
    adapter->PromiscMc = TRUE;
    adapter->PromiscBc = TRUE;

    A222LogInfo(
        "PF init start: TQPNum=%u Dcb=%u Media=%u InitSpeed=%lu Mbps\n",
        adapter->TQPNum,
        adapter->DcbSupported,
        adapter->Config.MediaType,
        adapter->CurrentSpeedMbps
    );

    // Step 1: Map and cleanly reset all PF TQPs (0x0A01 + 0x0B20 disable + 0x0B22 reset)
    // so HEAD/TAIL/FBDNUM start from a clean hardware state regardless of UEFI/BIOS leftovers.
    for (USHORT q = 0u; q < adapter->TQPNum; q++) {
        status = SetTQPMapSync(adapter, q, 0u, q, TRUE);
        if (!NT_SUCCESS(status)) {
            A222LogError("Step 1 (SET_TQP_MAP) failed at q=%u: 0x%08lx\n", q, status);
            goto out;
        }
        if (q < A222_TQP_MAX_SIZE_DEV_V2) {
            ULONG tqpOff = A222_TQP_REG_OFFSET + (ULONG)q * A222_TQP_REG_SIZE;
            ULONG en = A222ReadReg(adapter, tqpOff + A222_RING_EN_REG);
            if ((en & 1u) != 0u) {
                A222WriteReg(adapter, tqpOff + A222_RING_EN_REG, en & ~1u);
            }
        }
        status = SetTQPComEnableSync(adapter, q, FALSE);
        if (!NT_SUCCESS(status)) {
            A222LogError("Step 1 (CFG_COM_TQP_QUEUE disable) failed at q=%u: 0x%08lx\n", q, status);
            goto out;
        }
        status = ResetTQPCompleteSync(adapter, q);
        if (!NT_SUCCESS(status)) {
            A222LogError("Step 1 (RESET_TQP_QUEUE) failed at q=%u: 0x%08lx\n", q, status);
            goto out;
        }
    }

    // Step 2: Allocate UMV space (0x1004)
    {
        A222CmdDesc desc;
        A222InitCmdDesc(&desc, A222_OPC_MAC_VLAN_ALLOCATE, FALSE);
        A222UmvSpcAlcCmd *req = (A222UmvSpcAlcCmd *)desc.data;
        req->allocate = 0u;
        req->spaceSize = (adapter->Config.UMVSpace != 0u) ?
            (ULONG)adapter->Config.UMVSpace : A222_DEFAULT_UMV_SPACE;
        status = ExecuteCommandsSync(adapter, &adapter->CSQ, &desc, 1u, 0u);
        if (!NT_SUCCESS(status)) {
            A222LogError("Step 2 (UMV allocate 0x1004) failed: 0x%08lx\n", status);
            goto out;
        }
    }

    // Step 3: MAC init (speed/dup, MTU, loopback clear, packet buffers)
    status = A222InitMac(adapter);
    if (!NT_SUCCESS(status)) {
        A222LogError("Step 3 (MAC + buffer init) failed: 0x%08lx\n", status);
        goto out;
    }
    A222LogInfo("PF init: MAC & packet buffers configured\n");

    // Step 3b: Configure HW TSO MSS bounds (0x0C01: min=256, max=9668)
    status = A222InitTso(adapter);
    if (!NT_SUCCESS(status)) {
        A222LogError("Step 3b (TSO config 0x0C01) failed: 0x%08lx\n", status);
        goto out;
    }

    // Step 4: Program HW GRO state (0x0C10, allow NOT_SUPPORTED).
    // Derive desired state from OS offload booleans (FALSE on initial boot; replays
    // active RSC + RX checksum offload state on D3->D0 resume).
    {
        BOOLEAN wantHwGro = (
            ReadBooleanNoFence(&adapter->RxRscIPv4Enabled) &&
            ReadBooleanNoFence(&adapter->RxRscIPv6Enabled) &&
            ReadBooleanNoFence(&adapter->RxCsumIPv4Enabled) &&
            ReadBooleanNoFence(&adapter->RxCsumTcpEnabled))
            ? TRUE : FALSE;

        A222CmdDesc desc;
        A222InitCmdDesc(&desc, A222_OPC_GRO_GENERIC_CONFIG, FALSE);
        A222GroConfigCmd *req = (A222GroConfigCmd *)desc.data;
        req->groEn = wantHwGro ? 1u : 0u;
        USHORT fwRet = 0u;
        status = ExecuteCommandsSyncEx(adapter, &adapter->CSQ, &desc, 1u, 0u, TRUE, &fwRet);
        if (!NT_SUCCESS(status)) {
            A222LogError("Step 4 (GRO config 0x0C10) failed: 0x%08lx\n", status);
            goto out;
        }
        adapter->HwGroEnabled = (fwRet == 0u) ? wantHwGro : FALSE;
    }

    // Step 5: VLAN init
    status = A222InitVlan(adapter);
    if (!NT_SUCCESS(status)) {
        A222LogError("Step 5 (VLAN init) failed: 0x%08lx\n", status);
        goto out;
    }

    // Step 6: TM / TC0 scheduling
    status = A222InitTmScheduling(adapter);
    if (!NT_SUCCESS(status)) {
        A222LogError("Step 6 (TM/TC0 scheduling) failed: 0x%08lx\n", status);
        goto out;
    }
    A222LogInfo("PF init: VLAN & TM/TC0 scheduling configured\n");

    // Step 7: RSS default init
    status = A222InitRss(adapter);
    if (!NT_SUCCESS(status)) {
        A222LogError("Step 7 (RSS init) failed: 0x%08lx\n", status);
        goto out;
    }

    // Step 8: Add PF unicast MAC (0x1000)
    status = A222AddPfUnicastMac(adapter);
    if (!NT_SUCCESS(status)) {
        A222LogError("Step 8 (add PF unicast MAC) failed: 0x%08lx\n", status);
        goto out;
    }

    // Step 9: Default promisc mode (broadcast + multicast enabled)
    status = A222SetPromiscMode(adapter, FALSE, TRUE, TRUE);
    if (!NT_SUCCESS(status)) {
        A222LogError("Step 9 (default promisc mode) failed: 0x%08lx\n", status);
        goto out;
    }

    // Step 10: Query initial port info on FIBER, or probe Clause-22 MDIO PHY on COPPER
    if (adapter->SupportSfpQuery) {
        NTSTATUS sfpStatus = A222QueryAndUpdateSfpSpeed(adapter);
        if (!NT_SUCCESS(sfpStatus)) {
            A222LogError("Step 10 (initial SFP query) failed: 0x%08lx (continuing)\n", sfpStatus);
        }
    } else if (adapter->Config.MediaType == A222_MEDIA_TYPE_COPPER) {
        adapter->PhyLinkUp = FALSE;
        A222InitCopperPhy(adapter);
    }

    A222LogInfo(
        "PF init complete: MAC=%02x:%02x:%02x:%02x:%02x:%02x Speed=%lu Mbps SfpQuery=%u CopperPhy=%u\n",
        adapter->CurrentAddress.Address[0],
        adapter->CurrentAddress.Address[1],
        adapter->CurrentAddress.Address[2],
        adapter->CurrentAddress.Address[3],
        adapter->CurrentAddress.Address[4],
        adapter->CurrentAddress.Address[5],
        adapter->CurrentSpeedMbps,
        adapter->SupportSfpQuery,
        adapter->SupportCopperPhy
    );

out:
    TraceExitResult(status);
    return status;
}

_Use_decl_annotations_
NTSTATUS A222SetMacMode(
    A222_ADAPTER *adapter,
    BOOLEAN enable
) {
    TraceEntry(
        TraceLoggingPointer(adapter, "Adapter"),
        TraceLoggingBoolean(enable, "Enable")
    );

    A222CmdDesc desc;
    A222InitCmdDesc(&desc, A222_OPC_CONFIG_MAC_MODE, FALSE);
    desc.data[0] = enable ? A222_MAC_MODE_ENABLE_VAL : 0u;

    NTSTATUS status = ExecuteCommandsSync(adapter, &adapter->CSQ, &desc, 1u, 0u);
    if (NT_SUCCESS(status)) {
        adapter->MacEnabled = enable;
        A222LogInfo("MAC mode set: %s (0x%08lx)\n",
            enable ? "ENABLED" : "DISABLED",
            enable ? A222_MAC_MODE_ENABLE_VAL : 0u);
    } else {
        A222LogError("A222SetMacMode(%u) failed: 0x%08lx\n", enable, status);
    }

    TraceExitResult(status);
    return status;
}

_Use_decl_annotations_
NTSTATUS A222SetPromiscMode(
    A222_ADAPTER *adapter,
    BOOLEAN ucEn,
    BOOLEAN mcEn,
    BOOLEAN bcEn
) {
    TraceEntry(
        TraceLoggingPointer(adapter, "Adapter"),
        TraceLoggingBoolean(ucEn, "UcEn"),
        TraceLoggingBoolean(mcEn, "McEn"),
        TraceLoggingBoolean(bcEn, "BcEn")
    );

    if (!A222IsCsqReady(adapter)) {
        adapter->PromiscUc = ucEn;
        adapter->PromiscMc = mcEn;
        adapter->PromiscBc = bcEn;
        TraceExitResult(STATUS_SUCCESS);
        return STATUS_SUCCESS;
    }

    A222CmdDesc desc;
    A222InitCmdDesc(&desc, A222_OPC_CFG_PROMISC_MODE, FALSE);

    A222PromiscCfgCmd *req = (A222PromiscCfgCmd *)desc.data;
    req->promisc = (BYTE)((ucEn ? 0x02u : 0u) |
                          (mcEn ? 0x04u : 0u) |
                          (bcEn ? 0x08u : 0u) |
                          0x30u);
    req->vfId = 0u;
    req->extendPromisc = (BYTE)((ucEn ? 0x24u : 0u) |
                                (mcEn ? 0x48u : 0u) |
                                (bcEn ? 0x90u : 0u));

    NTSTATUS status = ExecuteCommandsSync(adapter, &adapter->CSQ, &desc, 1u, 0u);
    if (!NT_SUCCESS(status)) {
        A222LogError(
            "A222SetPromiscMode(uc=%u mc=%u bc=%u) failed: 0x%08lx\n",
            ucEn, mcEn, bcEn, status
        );
    } else {
        adapter->PromiscUc = ucEn;
        adapter->PromiscMc = mcEn;
        adapter->PromiscBc = bcEn;
    }

    TraceExitResult(status);
    return status;
}

_Use_decl_annotations_
NTSTATUS A222SyncMulticastList(
    A222_ADAPTER *adapter,
    const NET_ADAPTER_LINK_LAYER_ADDRESS *mcList,
    SIZE_T mcCount,
    BOOLEAN *mcOverflow
) {
    TraceEntry(
        TraceLoggingPointer(adapter, "Adapter"),
        TraceLoggingUInt64((UINT64)mcCount, "McCount")
    );

    NTSTATUS status = STATUS_SUCCESS;
    *mcOverflow = FALSE;

    if (mcCount > 0u && mcList == NULL) {
        status = STATUS_INVALID_PARAMETER;
        goto out;
    }

    ULONG oldCount = adapter->McAddrCount;
    if (oldCount > A222_MAX_MULTICAST_ADDRESSES) {
        oldCount = A222_MAX_MULTICAST_ADDRESSES;
    }

    BYTE desiredList[A222_MAX_MULTICAST_ADDRESSES][6];
    ULONG desiredCount = 0u;
    BOOLEAN listOverflow = FALSE;
    RtlZeroMemory(desiredList, sizeof(desiredList));

    for (SIZE_T i = 0u; i < mcCount; i++) {
        if (mcList[i].Length != 6u || (mcList[i].Address[0] & 0x01u) == 0u) {
            continue;
        }
        if (A222MacInList(&desiredList[0][0], desiredCount, mcList[i].Address)) {
            continue;
        }
        if (desiredCount >= A222_MAX_MULTICAST_ADDRESSES) {
            listOverflow = TRUE;
            break;
        }
        RtlCopyMemory(desiredList[desiredCount], mcList[i].Address, 6u);
        desiredCount++;
    }

    BYTE nextList[A222_MAX_MULTICAST_ADDRESSES][6];
    ULONG nextCount = 0u;
    RtlZeroMemory(nextList, sizeof(nextList));

    if (!A222IsCsqReady(adapter)) {
        RtlZeroMemory(adapter->McAddrList, sizeof(adapter->McAddrList));
        if (listOverflow) {
            adapter->McAddrCount = 0u;
            adapter->McTableOverflow = TRUE;
            *mcOverflow = TRUE;
        } else {
            if (desiredCount > 0u) {
                RtlCopyMemory(adapter->McAddrList, desiredList, (SIZE_T)desiredCount * 6u);
            }
            adapter->McAddrCount = desiredCount;
            adapter->McTableOverflow = FALSE;
        }
        goto out;
    }

    if (listOverflow) {
        // Requested list exceeds cap: remove old entries and signal MC promisc fallback.
        for (ULONG i = 0u; i < oldCount; i++) {
            NTSTATUS rmStatus = A222RemoveMcMacAddr(adapter, adapter->McAddrList[i]);
            if (!NT_SUCCESS(rmStatus) && nextCount < A222_MAX_MULTICAST_ADDRESSES) {
                RtlCopyMemory(nextList[nextCount], adapter->McAddrList[i], 6u);
                nextCount++;
            }
        }

        RtlZeroMemory(adapter->McAddrList, sizeof(adapter->McAddrList));
        if (nextCount > 0u) {
            RtlCopyMemory(adapter->McAddrList, nextList, (SIZE_T)nextCount * 6u);
        }
        adapter->McAddrCount = nextCount;
        adapter->McTableOverflow = TRUE;
        *mcOverflow = TRUE;

        A222LogInfo(
            "MC list overflow: requested=%lu > max=%u; cleared old entries (kept=%lu)\n",
            (ULONG)mcCount,
            A222_MAX_MULTICAST_ADDRESSES,
            nextCount
        );
        goto out;
    }

    // Phase 1: Remove old MC MACs not present in the new list
    for (ULONG i = 0u; i < oldCount; i++) {
        if (A222MacInList(&desiredList[0][0], desiredCount, adapter->McAddrList[i])) {
            if (nextCount < A222_MAX_MULTICAST_ADDRESSES) {
                RtlCopyMemory(nextList[nextCount], adapter->McAddrList[i], 6u);
                nextCount++;
            }
        } else {
            status = A222RemoveMcMacAddr(adapter, adapter->McAddrList[i]);
            if (!NT_SUCCESS(status)) {
                for (ULONG rem = i; rem < oldCount && nextCount < A222_MAX_MULTICAST_ADDRESSES; rem++) {
                    RtlCopyMemory(nextList[nextCount], adapter->McAddrList[rem], 6u);
                    nextCount++;
                }
                RtlZeroMemory(adapter->McAddrList, sizeof(adapter->McAddrList));
                if (nextCount > 0u) {
                    RtlCopyMemory(adapter->McAddrList, nextList, (SIZE_T)nextCount * 6u);
                }
                adapter->McAddrCount = nextCount;
                goto out;
            }
        }
    }

    // Phase 2: Add new MC MACs not already present in the old list
    BOOLEAN hwOverflow = FALSE;
    for (ULONG i = 0u; i < desiredCount; i++) {
        if (A222MacInList(&nextList[0][0], nextCount, desiredList[i])) {
            continue;
        }

        BOOLEAN addOverflow = FALSE;
        status = A222AddMcMacAddr(adapter, desiredList[i], &addOverflow);
        if (!NT_SUCCESS(status)) {
            RtlZeroMemory(adapter->McAddrList, sizeof(adapter->McAddrList));
            if (nextCount > 0u) {
                RtlCopyMemory(adapter->McAddrList, nextList, (SIZE_T)nextCount * 6u);
            }
            adapter->McAddrCount = nextCount;
            goto out;
        }

        if (addOverflow) {
            hwOverflow = TRUE;
            break;
        }

        if (nextCount < A222_MAX_MULTICAST_ADDRESSES) {
            RtlCopyMemory(nextList[nextCount], desiredList[i], 6u);
            nextCount++;
        }
    }

    RtlZeroMemory(adapter->McAddrList, sizeof(adapter->McAddrList));
    if (nextCount > 0u) {
        RtlCopyMemory(adapter->McAddrList, nextList, (SIZE_T)nextCount * 6u);
    }
    adapter->McAddrCount = nextCount;
    adapter->McTableOverflow = hwOverflow;
    *mcOverflow = hwOverflow;

    A222LogInfo(
        "MC list synced: desired=%lu active=%lu overflow=%u\n",
        desiredCount,
        nextCount,
        hwOverflow
    );

out:
    TraceExitResult(status);
    return status;
}

_Use_decl_annotations_
NTSTATUS A222SetMtu(
    A222_ADAPTER *adapter,
    ULONG mtuSize
) {
    NTSTATUS status = STATUS_SUCCESS;
    TraceEntry(
        TraceLoggingPointer(adapter, "Adapter"),
        TraceLoggingUInt32(mtuSize, "MtuSize")
    );

    if (mtuSize < A222_MIN_MTU) {
        mtuSize = A222_MIN_MTU;
    } else if (mtuSize > A222_MAX_JUMBO_MTU) {
        mtuSize = A222_MAX_JUMBO_MTU;
    }

    ULONG mps = hns3_mtu_to_mps(mtuSize);

    // Pre-validate packet buffer geometry before modifying HW max frame size.
    hns3_pkt_buf_cfg_t validateCfg;
    if (!hns3_calc_pkt_buf(
            adapter->PktBufSize,
            adapter->TxBufSize,
            adapter->DvBufSize,
            mps,
            adapter->DcbSupported ? HNS3_TRUE : HNS3_FALSE,
            &validateCfg)) {
        A222LogError("A222SetMtu: unsupported mps=%lu for HW packet buffers\n", mps);
        status = STATUS_INVALID_PARAMETER;
        goto out;
    }

    A222CmdDesc desc;
    A222InitCmdDesc(&desc, A222_OPC_CONFIG_MAX_FRM_SIZE, FALSE);
    A222ConfigMaxFrmSizeCmd *req = (A222ConfigMaxFrmSizeCmd *)desc.data;
    req->maxFrmSize = (USHORT)mps;
    req->minFrmSize = (BYTE)A222_MIN_FRAME_SIZE;

    status = ExecuteCommandsSync(adapter, &adapter->CSQ, &desc, 1u, 0u);
    if (!NT_SUCCESS(status)) {
        A222LogError("A222SetMtu: CONFIG_MAX_FRM_SIZE (0x0308, mps=%lu) failed: 0x%08lx\n", mps, status);
        goto out;
    }

    status = A222InitPacketBuffers(adapter, mps);
    if (!NT_SUCCESS(status)) {
        A222LogError("A222SetMtu: packet buffer update (mps=%lu) failed: 0x%08lx\n", mps, status);
        // Best-effort rollback of 0x0308 to the previous MTU's MPS so HW stays consistent.
        ULONG prevMtu = (adapter->MtuSize != 0u) ? adapter->MtuSize : A222_DEFAULT_MTU;
        ULONG prevMps = hns3_mtu_to_mps(prevMtu);
        A222InitCmdDesc(&desc, A222_OPC_CONFIG_MAX_FRM_SIZE, FALSE);
        req = (A222ConfigMaxFrmSizeCmd *)desc.data;
        req->maxFrmSize = (USHORT)prevMps;
        req->minFrmSize = (BYTE)A222_MIN_FRAME_SIZE;
        (VOID)ExecuteCommandsSync(adapter, &adapter->CSQ, &desc, 1u, 0u);
        goto out;
    }

    adapter->MtuSize = mtuSize;
    adapter->RxBufSize = (USHORT)((mtuSize + ETH_LENGTH_OF_HEADER > A222_RX_BUF_SIZE_2K) ?
        A222_RX_BUF_SIZE_4K : A222_RX_BUF_SIZE_2K);
    adapter->RxBdLenType = (adapter->RxBufSize == A222_RX_BUF_SIZE_4K) ?
        A222_BD_SIZE_4096_TYPE : A222_BD_SIZE_2048_TYPE;

    A222LogInfo("MTU set: mtu=%lu mps=%lu rxBufSize=%u\n", mtuSize, mps, adapter->RxBufSize);

out:
    TraceExitResult(status);
    return status;
}

_Use_decl_annotations_
NTSTATUS A222SetRxVlanStrip(
    A222_ADAPTER *adapter,
    BOOLEAN enable
) {
    TraceEntry(
        TraceLoggingPointer(adapter, "Adapter"),
        TraceLoggingBoolean(enable, "Enable")
    );

    if (!A222IsCsqReady(adapter)) {
        adapter->RxVlanStripEnabled = enable;
        TraceExitResult(STATUS_SUCCESS);
        return STATUS_SUCCESS;
    }

    A222CmdDesc desc;
    A222InitCmdDesc(&desc, A222_OPC_VLAN_PORT_RX_CFG, FALSE);
    A222VportVtagRxCfgCmd *req = (A222VportVtagRxCfgCmd *)desc.data;
    req->vportVlanCfg = enable ? HNS3_VPORT_RX_STRIP_TAG2 : 0x00u;
    req->vfBitmap[0] = 0x01u;

    NTSTATUS status = ExecuteCommandsSync(adapter, &adapter->CSQ, &desc, 1u, 0u);
    if (!NT_SUCCESS(status)) {
        A222LogError("A222SetRxVlanStrip(%u) failed: 0x%08lx\n", enable ? 1u : 0u, status);
    } else {
        adapter->RxVlanStripEnabled = enable;
        A222LogInfo(
            "RX VLAN strip %s (0x0F02 cfg=0x%02x)\n",
            enable ? "enabled" : "disabled",
            req->vportVlanCfg
        );
    }

    TraceExitResult(status);
    return status;
}

_Use_decl_annotations_
NTSTATUS A222SetHwGro(
    A222_ADAPTER *adapter,
    BOOLEAN enable
) {
    TraceEntry(
        TraceLoggingPointer(adapter, "Adapter"),
        TraceLoggingBoolean(enable, "Enable")
    );

    if (!A222IsCsqReady(adapter)) {
        adapter->HwGroEnabled = enable;
        TraceExitResult(STATUS_SUCCESS);
        return STATUS_SUCCESS;
    }

    A222CmdDesc desc;
    A222InitCmdDesc(&desc, A222_OPC_GRO_GENERIC_CONFIG, FALSE);
    A222GroConfigCmd *req = (A222GroConfigCmd *)desc.data;
    req->groEn = enable ? 1u : 0u;

    USHORT fwRet = 0u;
    NTSTATUS status = ExecuteCommandsSyncEx(
        adapter,
        &adapter->CSQ,
        &desc,
        1u,
        0u,
        TRUE,
        &fwRet
    );
    if (!NT_SUCCESS(status)) {
        A222LogError("A222SetHwGro(%u) failed: 0x%08lx\n", enable ? 1u : 0u, status);
    } else if (fwRet != 0u) {
        adapter->HwGroEnabled = FALSE;
        A222LogInfo(
            "A222SetHwGro(%u): firmware returned 0x%04x (HW GRO unsupported)\n",
            enable ? 1u : 0u,
            fwRet
        );
    } else {
        adapter->HwGroEnabled = enable;
        A222LogInfo(
            "HW GRO %s (0x0C10 groEn=%u)\n",
            enable ? "enabled" : "disabled",
            req->groEn
        );
    }

    TraceExitResult(status);
    return status;
}

_Use_decl_annotations_
NTSTATUS A222SetRssHashKey(
    A222_ADAPTER *adapter,
    const BYTE *key,
    SIZE_T keyLen
) {
    TraceEntry(
        TraceLoggingPointer(adapter, "Adapter"),
        TraceLoggingUInt64((UINT64)keyLen, "KeyLen")
    );

    NTSTATUS status = STATUS_SUCCESS;

    if (key == NULL || keyLen != A222_RSS_KEY_SIZE) {
        status = STATUS_INVALID_PARAMETER;
        goto out;
    }

    if (!A222IsCsqReady(adapter)) {
        if (key != adapter->RssKey) {
            RtlCopyMemory(adapter->RssKey, key, A222_RSS_KEY_SIZE);
        }
        goto out;
    }

    // 0x0D01 x 3: Toeplitz (hfunc=0) + 40-byte key (16, 16, 8 bytes + zero tail)
    for (BYTE k = 0u; k < 3u; k++) {
        A222CmdDesc desc;
        A222InitCmdDesc(&desc, A222_OPC_RSS_GENERIC_CONFIG, FALSE);
        A222RssGenericCfgCmd *req = (A222RssGenericCfgCmd *)desc.data;
        req->hashConfig = (BYTE)(k << 4);
        SIZE_T offset = (SIZE_T)k * A222_RSS_KEY_CHUNK_SIZE;
        SIZE_T copyLen = A222_RSS_KEY_SIZE - offset;
        if (copyLen > A222_RSS_KEY_CHUNK_SIZE) {
            copyLen = A222_RSS_KEY_CHUNK_SIZE;
        }
        RtlCopyMemory(req->hashKey, &key[offset], copyLen);

        status = ExecuteCommandsSync(adapter, &adapter->CSQ, &desc, 1u, 0u);
        if (!NT_SUCCESS(status)) {
            A222LogError("A222SetRssHashKey (0x0D01 chunk=%u) failed: 0x%08lx\n", k, status);
            goto out;
        }
    }

    if (key != adapter->RssKey) {
        RtlCopyMemory(adapter->RssKey, key, A222_RSS_KEY_SIZE);
    }

out:
    TraceExitResult(status);
    return status;
}

_Use_decl_annotations_
NTSTATUS A222SetRssIndirTable(
    A222_ADAPTER *adapter,
    const USHORT *indirTable,
    SIZE_T tableSize
) {
    TraceEntry(
        TraceLoggingPointer(adapter, "Adapter"),
        TraceLoggingUInt64((UINT64)tableSize, "TableSize")
    );

    NTSTATUS status = STATUS_SUCCESS;

    if (indirTable == NULL ||
        tableSize == 0u ||
        tableSize > A222_RSS_INDIR_TABLE_SIZE ||
        (A222_RSS_INDIR_TABLE_SIZE % tableSize) != 0u) {
        status = STATUS_INVALID_PARAMETER;
        goto out;
    }

    if (!A222IsCsqReady(adapter)) {
        for (SIZE_T idx = 0u; idx < A222_RSS_INDIR_TABLE_SIZE; idx++) {
            adapter->RssIndirTable[idx] = indirTable[idx % tableSize];
        }
        adapter->RssIndirInitialized = FALSE;
        goto out;
    }

    // 0x0D07: Program 16-entry chunks (skip unchanged chunks after initial load to minimize DISPATCH_LEVEL work)
    for (USHORT i = 0u; i < A222_RSS_INDIR_TBL_CHUNKS; i++) {
        USHORT startIdx = (USHORT)(i * A222_RSS_ENTRIES_PER_CHUNK);

        if (adapter->RssIndirInitialized) {
            BOOLEAN chunkChanged = FALSE;
            for (USHORT j = 0u; j < A222_RSS_ENTRIES_PER_CHUNK; j++) {
                SIZE_T idx = (SIZE_T)startIdx + (SIZE_T)j;
                if (adapter->RssIndirTable[idx] != indirTable[idx % tableSize]) {
                    chunkChanged = TRUE;
                    break;
                }
            }
            if (!chunkChanged) {
                continue;
            }
        }

        A222CmdDesc desc;
        A222InitCmdDesc(&desc, A222_OPC_RSS_INDIR_TABLE, FALSE);
        A222RssIndirTblCmd *req = (A222RssIndirTblCmd *)desc.data;
        req->startTableIndex = startIdx;
        req->rssSetBitmap = 0xFFFFu;

        for (USHORT j = 0u; j < A222_RSS_ENTRIES_PER_CHUNK; j++) {
            SIZE_T idx = (SIZE_T)startIdx + (SIZE_T)j;
            USHORT qid = indirTable[idx % tableSize];
            req->rssQidL[j] = (BYTE)(qid & 0xFFu);
        }

        status = ExecuteCommandsSync(adapter, &adapter->CSQ, &desc, 1u, 0u);
        if (!NT_SUCCESS(status)) {
            A222LogError(
                "A222SetRssIndirTable (0x0D07 start=%u) failed: 0x%08lx\n",
                req->startTableIndex,
                status
            );
            adapter->RssIndirInitialized = FALSE;
            goto out;
        }

        for (USHORT j = 0u; j < A222_RSS_ENTRIES_PER_CHUNK; j++) {
            SIZE_T idx = (SIZE_T)startIdx + (SIZE_T)j;
            adapter->RssIndirTable[idx] = indirTable[idx % tableSize];
        }
    }

    adapter->RssIndirInitialized = TRUE;

out:
    TraceExitResult(status);
    return status;
}

_Use_decl_annotations_
NTSTATUS A222SetRssConfig(
    A222_ADAPTER *adapter,
    BOOLEAN enable,
    ULONG protocolType,
    USHORT activeQueues
) {
    TraceEntry(
        TraceLoggingPointer(adapter, "Adapter"),
        TraceLoggingBoolean(enable, "Enable"),
        TraceLoggingHexUInt32(protocolType, "ProtocolType"),
        TraceLoggingUInt16(activeQueues, "ActiveQueues")
    );

    NTSTATUS status = STATUS_SUCCESS;

    if (!A222IsCsqReady(adapter)) {
        if (!enable || activeQueues <= 1u) {
            RtlZeroMemory(adapter->RssIndirTable, sizeof(adapter->RssIndirTable));
            adapter->RssIndirInitialized = FALSE;
            WriteBooleanNoFence(&adapter->RssEnabled, FALSE);
            KeMemoryBarrier();
            WriteULongNoFence(&adapter->RssProtocolType, 0u);
        } else {
            WriteULongNoFence(&adapter->RssProtocolType, protocolType);
            KeMemoryBarrier();
            WriteBooleanNoFence(&adapter->RssEnabled, TRUE);
        }
        goto out;
    }

    if (!enable || activeQueues <= 1u) {
        // 0x0D08: TC0 valid, offset=0, size=1 (0x8000)
        A222CmdDesc desc;
        A222InitCmdDesc(&desc, A222_OPC_RSS_TC_MODE, FALSE);
        A222RssTcModeCmd *req = (A222RssTcModeCmd *)desc.data;
        req->rssTcMode[0] = hns3_encode_rss_tc_mode(HNS3_TRUE, 0u, 1u);

        status = ExecuteCommandsSync(adapter, &adapter->CSQ, &desc, 1u, 0u);
        if (!NT_SUCCESS(status)) {
            A222LogError("A222SetRssConfig: disable RSS_TC_MODE (0x0D08) failed: 0x%08lx\n", status);
            goto out;
        }

        // 0x0D07: Reset indirection table to all queue 0
        const USHORT zeroQueue = 0u;
        status = A222SetRssIndirTable(adapter, &zeroQueue, 1u);
        if (!NT_SUCCESS(status)) {
            A222LogError("A222SetRssConfig: reset indirection table failed: 0x%08lx\n", status);
            goto out;
        }

        WriteBooleanNoFence(&adapter->RssEnabled, FALSE);
        KeMemoryBarrier();
        WriteULongNoFence(&adapter->RssProtocolType, 0u);

        A222LogInfo("RSS disabled (tcMode=0x%04x)\n", req->rssTcMode[0]);
        goto out;
    }

    // 0x0D02: Program input tuples from protocolType
    {
        hns3_rss_tuples_t tuples;
        hns3_rss_build_tuples(protocolType, &tuples);

        A222CmdDesc desc;
        A222InitCmdDesc(&desc, A222_OPC_RSS_INPUT_TUPLE, FALSE);
        A222RssInputTupleCmd *req = (A222RssInputTupleCmd *)desc.data;
        req->ipv4TcpEn = tuples.ipv4_tcp_en;
        req->ipv4UdpEn = tuples.ipv4_udp_en;
        req->ipv4SctpEn = tuples.ipv4_sctp_en;
        req->ipv4FragmentEn = tuples.ipv4_fragment_en;
        req->ipv6TcpEn = tuples.ipv6_tcp_en;
        req->ipv6UdpEn = tuples.ipv6_udp_en;
        req->ipv6SctpEn = tuples.ipv6_sctp_en;
        req->ipv6FragmentEn = tuples.ipv6_fragment_en;

        status = ExecuteCommandsSync(adapter, &adapter->CSQ, &desc, 1u, 0u);
        if (!NT_SUCCESS(status)) {
            A222LogError("A222SetRssConfig: RSS_INPUT_TUPLE (0x0D02) failed: 0x%08lx\n", status);
            goto out;
        }
    }

    // 0x0D08: Program TC0 RSS size = activeQueues
    {
        A222CmdDesc desc;
        A222InitCmdDesc(&desc, A222_OPC_RSS_TC_MODE, FALSE);
        A222RssTcModeCmd *req = (A222RssTcModeCmd *)desc.data;
        req->rssTcMode[0] = hns3_encode_rss_tc_mode(HNS3_TRUE, 0u, activeQueues);

        status = ExecuteCommandsSync(adapter, &adapter->CSQ, &desc, 1u, 0u);
        if (!NT_SUCCESS(status)) {
            A222LogError("A222SetRssConfig: enable RSS_TC_MODE (0x0D08) failed: 0x%08lx\n", status);
            goto out;
        }

        WriteULongNoFence(&adapter->RssProtocolType, protocolType);
        KeMemoryBarrier();
        WriteBooleanNoFence(&adapter->RssEnabled, TRUE);

        A222LogInfo(
            "RSS enabled: queues=%u proto=0x%08lx tcMode=0x%04x\n",
            activeQueues,
            protocolType,
            req->rssTcMode[0]
        );
    }

out:
    TraceExitResult(status);
    return status;
}

_Use_decl_annotations_
NTSTATUS A222QueryLinkStatus(
    A222_ADAPTER *adapter,
    BOOLEAN *linkUp,
    ULONG *speedMbps
) {
    *linkUp = FALSE;
    *speedMbps = adapter->CurrentSpeedMbps;

    A222CmdDesc desc;
    A222InitCmdDesc(&desc, A222_OPC_QUERY_LINK_STATUS, TRUE);

    NTSTATUS status = ExecuteCommandsSync(adapter, &adapter->CSQ, &desc, 1u, 0u);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    const BYTE *payload = (const BYTE *)desc.data;
    BOOLEAN macLinkUp = ((payload[0] & 0x01u) != 0u) ? TRUE : FALSE;
    BOOLEAN isUp = macLinkUp;

    if (adapter->SupportCopperPhy) {
        BOOLEAN phyLinkUp = FALSE;
        NTSTATUS phyStatus = A222PollCopperPhy(adapter, &phyLinkUp);
        if (!NT_SUCCESS(phyStatus)) {
            A222LogError("Periodic copper PHY MDIO poll failed: 0x%08lx\n", phyStatus);
            return phyStatus;
        }
        isUp = (macLinkUp && phyLinkUp) ? TRUE : FALSE;
    } else if (isUp && adapter->SupportSfpQuery) {
        NTSTATUS sfpStatus = A222QueryAndUpdateSfpSpeed(adapter);
        if (!NT_SUCCESS(sfpStatus)) {
            A222LogError("Periodic SFP speed query failed: 0x%08lx\n", sfpStatus);
        }
    }

    *linkUp = isUp;
    *speedMbps = adapter->CurrentSpeedMbps;
    return STATUS_SUCCESS;
}

_Use_decl_annotations_
static VOID EvtLinkMonitorTimer(
    WDFTIMER timer
) {
    WDFDEVICE device = (WDFDEVICE)WdfTimerGetParentObject(timer);
    if (device == NULL) {
        return;
    }

    A222_DEVICE *devCtx = A222GetDeviceContext(device);
    if (devCtx == NULL || devCtx->Adapter == NULL) {
        return;
    }

    A222_ADAPTER *adapter = devCtx->Adapter;
    if (adapter->ConfRegBase == NULL || adapter->NetAdapter == NULL) {
        return;
    }

    A222_LINK_TIMER_CTX *timerCtx = A222GetLinkTimerContext(timer);
    if (InterlockedCompareExchange(&timerCtx->Stopping, 0, 0) != 0) {
        return;
    }

    BOOLEAN linkUp = FALSE;
    ULONG speedMbps = 0u;

    KeWaitForSingleObject(&adapter->MacStateLock, Executive, KernelMode, FALSE, NULL);
    if (InterlockedCompareExchange(&timerCtx->Stopping, 0, 0) != 0 ||
        !adapter->HardwareInitialized ||
        adapter->Suspended ||
        !adapter->InD0) {
        KeReleaseMutex(&adapter->MacStateLock, FALSE);
        return;
    }

    NTSTATUS status = A222QueryLinkStatus(adapter, &linkUp, &speedMbps);
    if (!NT_SUCCESS(status)) {
        KeReleaseMutex(&adapter->MacStateLock, FALSE);
        A222LogError("Link monitor query failed: 0x%08lx\n", status);
        goto rearm;
    }

    // Periodically drain clear-on-read HW MAC and 32-bit TQP counters (every 30s)
    // to prevent 32-bit TQP counter wrap at line rate.
    adapter->StatsPollTick++;
    if (adapter->StatsPollTick >= A222_STATS_POLL_INTERVAL_SEC) {
        adapter->StatsPollTick = 0u;
        (VOID)A222UpdateHwStatsLocked(adapter);
    }

    if (linkUp && adapter->Config.MediaType == A222_MEDIA_TYPE_FIBER && !adapter->SfpInfoLogged) {
        adapter->SfpInfoLogged = TRUE;
        A222LogSfpSummaryLocked(adapter);
    } else if (!linkUp) {
        adapter->SfpInfoLogged = FALSE;
    }

    BOOLEAN fullDuplex = adapter->FullDuplex;
    BOOLEAN txPause = adapter->TxPauseEnabled;
    BOOLEAN rxPause = adapter->RxPauseEnabled;
    BOOLEAN copperAutoneg = (adapter->SupportCopperPhy && adapter->PhyAutonegEnabled)
        ? TRUE : FALSE;

    if (!timerCtx->HasReported ||
        linkUp != adapter->LinkUp ||
        linkUp != timerCtx->LastLinkUp ||
        (linkUp && (speedMbps != timerCtx->LastReportedSpeedMbps ||
                    fullDuplex != timerCtx->LastReportedFullDuplex ||
                    txPause != timerCtx->LastReportedTxPause ||
                    rxPause != timerCtx->LastReportedRxPause))) {
        adapter->LinkUp = linkUp;
        timerCtx->HasReported = TRUE;
        timerCtx->LastLinkUp = linkUp;
        timerCtx->LastReportedSpeedMbps = speedMbps;
        timerCtx->LastReportedFullDuplex = fullDuplex;
        timerCtx->LastReportedTxPause = txPause;
        timerCtx->LastReportedRxPause = rxPause;

        NET_ADAPTER_LINK_STATE linkState;
        if (linkUp) {
            ULONG64 speedBps = (ULONG64)speedMbps * 1000000ULL;
            NET_IF_MEDIA_DUPLEX_STATE duplex = fullDuplex
                ? MediaDuplexStateFull
                : MediaDuplexStateHalf;
            NET_ADAPTER_PAUSE_FUNCTION_TYPE pauseType = NetAdapterPauseFunctionTypeUnsupported;
            if (txPause && rxPause) {
                pauseType = NetAdapterPauseFunctionTypeSendAndReceive;
            } else if (txPause) {
                pauseType = NetAdapterPauseFunctionTypeSendOnly;
            } else if (rxPause) {
                pauseType = NetAdapterPauseFunctionTypeReceiveOnly;
            }
            NET_ADAPTER_AUTO_NEGOTIATION_FLAGS autoNeg = copperAutoneg
                ? (NetAdapterAutoNegotiationFlagXmitLinkSpeedAutoNegotiated |
                   NetAdapterAutoNegotiationFlagRcvLinkSpeedautoNegotiated |
                   NetAdapterAutoNegotiationFlagDuplexAutoNegotiated |
                   NetAdapterAutoNegotiationFlagPauseFunctionsAutoNegotiated)
                : NetAdapterAutoNegotiationFlagNone;

            NET_ADAPTER_LINK_STATE_INIT(
                &linkState,
                speedBps,
                MediaConnectStateConnected,
                duplex,
                pauseType,
                autoNeg
            );
        } else {
            NET_ADAPTER_LINK_STATE_INIT(
                &linkState,
                NDIS_LINK_SPEED_UNKNOWN,
                MediaConnectStateDisconnected,
                MediaDuplexStateUnknown,
                NetAdapterPauseFunctionTypeUnknown,
                NetAdapterAutoNegotiationFlagNone
            );
        }

        KeReleaseMutex(&adapter->MacStateLock, FALSE);
        NetAdapterSetLinkState(adapter->NetAdapter, &linkState);

        A222LogInfo(
            "Link state [MAC%u %02x:%02x:%02x:%02x:%02x:%02x]: %s (%lu Mbps %s)\n",
            adapter->MACId,
            adapter->CurrentAddress.Address[0],
            adapter->CurrentAddress.Address[1],
            adapter->CurrentAddress.Address[2],
            adapter->CurrentAddress.Address[3],
            adapter->CurrentAddress.Address[4],
            adapter->CurrentAddress.Address[5],
            linkUp ? "UP" : "DOWN",
            linkUp ? speedMbps : 0u,
            linkUp ? (fullDuplex ? "Full" : "Half") : "-"
        );
        TraceInfo(
            TraceLoggingPointer(adapter, "Adapter"),
            TraceLoggingBoolean(linkUp, "LinkUp"),
            TraceLoggingUInt32(speedMbps, "SpeedMbps")
        );
    } else {
        KeReleaseMutex(&adapter->MacStateLock, FALSE);
    }

rearm:
    // KMDF requires WdfExecutionLevelPassive timers to be one-shot (Period == 0);
    // re-arm explicitly after each poll unless stopping.
    if (InterlockedCompareExchange(&timerCtx->Stopping, 0, 0) == 0) {
        WdfTimerStart(timer, WDF_REL_TIMEOUT_IN_MS(A222_LINK_POLL_PERIOD_MS));
    }
}

_Use_decl_annotations_
NTSTATUS A222StartLinkMonitor(
    A222_ADAPTER *adapter
) {
    TraceEntry(
        TraceLoggingPointer(adapter, "Adapter")
    );

    NTSTATUS status = STATUS_SUCCESS;

    if (adapter->LinkTimer != NULL) {
        goto out;
    }

    WDF_TIMER_CONFIG timerConfig;
    WDF_TIMER_CONFIG_INIT(&timerConfig, EvtLinkMonitorTimer);
    timerConfig.AutomaticSerialization = FALSE;

    WDF_OBJECT_ATTRIBUTES timerAttrs;
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&timerAttrs, A222_LINK_TIMER_CTX);
    timerAttrs.ExecutionLevel = WdfExecutionLevelPassive;
    timerAttrs.ParentObject = adapter->WdfDevice;

    WDFTIMER timer = NULL;
    status = WdfTimerCreate(&timerConfig, &timerAttrs, &timer);
    if (!NT_SUCCESS(status)) {
        A222LogError("WdfTimerCreate for link monitor failed: 0x%08lx\n", status);
        TraceError(
            TraceLoggingPointer(adapter, "Adapter"),
            TraceLoggingString("Failed to create link monitor timer", "Error"),
            TraceLoggingNTStatus(status, "Status")
        );
        goto out;
    }

    A222_LINK_TIMER_CTX *timerCtx = A222GetLinkTimerContext(timer);
    timerCtx->HasReported = FALSE;
    timerCtx->LastLinkUp = FALSE;
    timerCtx->LastReportedSpeedMbps = 0u;
    timerCtx->Stopping = 0;

    adapter->LinkTimer = timer;
    WdfTimerStart(adapter->LinkTimer, WDF_REL_TIMEOUT_IN_MS(A222_LINK_POLL_INITIAL_MS));

    A222LogInfo(
        "Link monitor started (initial=%u ms, period=%u ms)\n",
        A222_LINK_POLL_INITIAL_MS,
        A222_LINK_POLL_PERIOD_MS
    );

out:
    TraceExitResult(status);
    return status;
}

_Use_decl_annotations_
VOID A222StopLinkMonitor(
    A222_ADAPTER *adapter
) {
    TraceEntry(
        TraceLoggingPointer(adapter, "Adapter")
    );

    WDFTIMER timer = (WDFTIMER)InterlockedExchangePointer(
        (PVOID volatile *)&adapter->LinkTimer,
        NULL
    );
    if (timer != NULL) {
        A222_LINK_TIMER_CTX *timerCtx = A222GetLinkTimerContext(timer);
        InterlockedExchange(&timerCtx->Stopping, 1);
        WdfTimerStop(timer, TRUE);
        WdfObjectDelete(timer);
        A222LogInfo("Link monitor stopped\n");
    }

    TraceExitResult(STATUS_SUCCESS);
}

/* ============================================================================
 * Power Management (D3/Sx Suspend-Resume) & Hardware Reset Recovery
 * ============================================================================ */

_Use_decl_annotations_
BOOLEAN A222WaitHwResetDone(
    A222_ADAPTER *adapter,
    ULONG timeoutMs
) {
    if (adapter == NULL || adapter->ConfRegBase == NULL) {
        return FALSE;
    }

    LARGE_INTEGER delayInterval;
    delayInterval.QuadPart = -100000LL; // 10ms relative
    ULONG elapsedMs = 0u;

    while (elapsedMs <= timeoutMs) {
        ULONG globalSts = A222ReadReg(adapter, A222_GLOBAL_RESET_REG);
        ULONG funcSts = A222ReadReg(adapter, A222_FUN_RST_ING_REG);
        if ((globalSts & (A222_GLOBAL_RESET_BIT | A222_CORE_RESET_BIT | A222_IMP_RESET_BIT)) == 0u &&
            (funcSts & A222_FUN_RST_ING_BIT) == 0u) {
            return TRUE;
        }
        KeDelayExecutionThread(KernelMode, FALSE, &delayInterval);
        elapsedMs += 10u;
    }

    A222LogError(
        "HW reset completion timeout after %lu ms (global=0x%08lx func=0x%08lx)\n",
        timeoutMs,
        A222ReadReg(adapter, A222_GLOBAL_RESET_REG),
        A222ReadReg(adapter, A222_FUN_RST_ING_REG)
    );
    return FALSE;
}

static VOID A222SetSwResetReady(
    _In_ A222_ADAPTER *adapter,
    _In_ BOOLEAN ready
) {
    if (adapter == NULL || adapter->ConfRegBase == NULL) {
        return;
    }

    ULONG val = A222ReadReg(adapter, A222_CSQ_DEPTH_REG);
    if (ready) {
        val |= A222_COMM_NIC_SW_RST_RDY;
    } else {
        val &= ~A222_COMM_NIC_SW_RST_RDY;
    }
    A222WriteReg(adapter, A222_CSQ_DEPTH_REG, val);
    (VOID)A222ReadReg(adapter, A222_CSQ_DEPTH_REG);
}

_Use_decl_annotations_
static VOID EvtResetRecoveryWorkItem(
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

    A222_ADAPTER *adapter = devCtx->Adapter;
    ULONG resetBits = (ULONG)InterlockedExchange(&adapter->PendingResetBits, 0);
    if (resetBits == 0u || adapter->ConfRegBase == NULL) {
        InterlockedExchange(&adapter->ResetInProgress, 0);
        return;
    }

    ULONG resetType = hns3_misc_reset_classify(resetBits);
    A222LogError(
        "Async HW reset detected (intSts=0x%08lx type=%lu); executing handshake and device restart\n",
        resetBits,
        resetType
    );

    // Block CSQ immediately (also set in ISR), quiesce all interrupts & TX/RX DMA
    // rings before advertising SW_RST_RDY to IMP firmware, and report link down.
    SetCommandQueueDisabled(adapter, TRUE);
    A222DisableAllVectors(adapter);

    if (adapter->TQPs != NULL && adapter->ConfRegBase != NULL) {
        for (USHORT q = 0u; q < adapter->TQPNum && q < A222_TQP_MAX_SIZE_DEV_V2; q++) {
            A222TQP *tqp = &adapter->TQPs[q];
            ULONG tqpOff = A222_TQP_REG_OFFSET + (ULONG)q * A222_TQP_REG_SIZE;
            KIRQL oldIrql;

            KeAcquireSpinLock(&tqp->Lock, &oldIrql);
            ULONG en = A222ReadReg(adapter, tqpOff + A222_RING_EN_REG);
            if ((en & 1u) != 0u) {
                A222WriteReg(adapter, tqpOff + A222_RING_EN_REG, en & ~1u);
                (VOID)A222ReadReg(adapter, tqpOff + A222_RING_EN_REG);
            }
            tqp->RingEnabled = FALSE;
            tqp->RxParked = FALSE;
            tqp->HwTxNextToUse = 0u;
            tqp->DeferredTxDoorbell = 0u;
            KeReleaseSpinLock(&tqp->Lock, oldIrql);
        }
    }
    KeFlushQueuedDpcs();

    A222StopLinkMonitor(adapter);
    if (adapter->NetAdapter != NULL) {
        NET_ADAPTER_LINK_STATE linkState;
        NET_ADAPTER_LINK_STATE_INIT(
            &linkState,
            NDIS_LINK_SPEED_UNKNOWN,
            MediaConnectStateDisconnected,
            MediaDuplexStateUnknown,
            NetAdapterPauseFunctionTypeUnknown,
            NetAdapterAutoNegotiationFlagNone
        );
        NetAdapterSetLinkState(adapter->NetAdapter, &linkState);
    }

    KeWaitForSingleObject(&adapter->MacStateLock, Executive, KernelMode, FALSE, NULL);
    adapter->HardwareInitialized = FALSE;
    adapter->InD0 = FALSE;
    adapter->LinkUp = FALSE;
    adapter->PhyLinkUp = FALSE;

    // IMP reset requires 5ms delay before clearing 0x20700 and signalling 0x20600.
    if (resetType == HNS3_RESET_IMP) {
        LARGE_INTEGER impDelay;
        impDelay.QuadPart = -50000LL; // 5ms
        KeDelayExecutionThread(KernelMode, FALSE, &impDelay);

        ULONG otherVal = A222ReadReg(adapter, A222_PF_OTHER_INT_REG);
        otherVal &= ~(A222_PF_OTHER_IMP_CMDQ_ERR_BIT | A222_PF_OTHER_IMP_RD_POISON_BIT);
        otherVal |= A222_PF_OTHER_IMP_RESET_INT_BIT;
        A222WriteReg(adapter, A222_PF_OTHER_INT_REG, otherVal);
    }

    // Clear reset interrupt status bits in 0x20700.
    A222WriteReg(adapter, A222_MISC_RESET_STS_REG, resetBits & A222_VECTOR0_ALL_RESET_BITS);

    // Sync delay (100ms) before advertising SW_RST_RDY to IMP firmware.
    LARGE_INTEGER syncDelay;
    syncDelay.QuadPart = -1000000LL; // 100ms
    KeDelayExecutionThread(KernelMode, FALSE, &syncDelay);
    A222SetSwResetReady(adapter, TRUE);

    // Wait for hardware reset to finish, re-init CSQ, notify IMP (0x0026), and clear SW_RST_RDY.
    if (A222WaitHwResetDone(adapter, 10000u)) {
        if (NT_SUCCESS(ReinitCommandQueue(adapter))) {
            if (resetType == HNS3_RESET_IMP || resetType == HNS3_RESET_GLOBAL) {
                (VOID)SendPfResetDoneSync(adapter);
            }
        }
    }
    A222SetSwResetReady(adapter, FALSE);

    // Keep CSQ disabled during KMDF teardown so EvtTx/RxQueueStop and EvtDeviceD0Exit
    // do not issue stale teardown commands to the freshly reset chip.
    SetCommandQueueDisabled(adapter, TRUE);
    KeReleaseMutex(&adapter->MacStateLock, FALSE);

    InterlockedExchange(&adapter->ResetInProgress, 0);

    // Ask KMDF/NetAdapterCx to cleanly stop all queues, release hardware, and restart the device.
    WdfDeviceSetFailed(adapter->WdfDevice, WdfDeviceFailedAttemptRestart);
}

_Use_decl_annotations_
NTSTATUS A222CreateResetWorkItem(
    A222_ADAPTER *adapter
) {
    if (adapter->ResetWorkItem != NULL) {
        return STATUS_SUCCESS;
    }

    WDF_WORKITEM_CONFIG config;
    WDF_WORKITEM_CONFIG_INIT(&config, EvtResetRecoveryWorkItem);
    config.AutomaticSerialization = FALSE;

    WDF_OBJECT_ATTRIBUTES attrs;
    WDF_OBJECT_ATTRIBUTES_INIT(&attrs);
    attrs.ParentObject = adapter->WdfDevice;

    NTSTATUS status = WdfWorkItemCreate(&config, &attrs, &adapter->ResetWorkItem);
    if (!NT_SUCCESS(status)) {
        A222LogError("WdfWorkItemCreate for reset recovery failed: 0x%08lx\n", status);
    }
    return status;
}

_Use_decl_annotations_
VOID A222DeleteResetWorkItem(
    A222_ADAPTER *adapter
) {
    if (adapter->ResetWorkItem != NULL) {
        WdfWorkItemFlush(adapter->ResetWorkItem);
        WdfObjectDelete(adapter->ResetWorkItem);
        adapter->ResetWorkItem = NULL;
    }
}

_Use_decl_annotations_
VOID A222ScheduleResetRecovery(
    A222_ADAPTER *adapter
) {
    if (adapter == NULL || adapter->ResetWorkItem == NULL) {
        return;
    }

    if (InterlockedCompareExchange(&adapter->ResetInProgress, 1, 0) == 0) {
        WdfWorkItemEnqueue(adapter->ResetWorkItem);
    }
}

_Use_decl_annotations_
NTSTATUS A222SuspendHardware(
    A222_ADAPTER *adapter,
    BOOLEAN isFinalPowerDown
) {
    TraceEntry(
        TraceLoggingPointer(adapter, "Adapter"),
        TraceLoggingBoolean(isFinalPowerDown, "IsFinalPowerDown")
    );

    if (adapter == NULL || adapter->ConfRegBase == NULL) {
        return STATUS_SUCCESS;
    }

    A222LogInfo(
        "Suspending HNS3 hardware (D0 -> %s)\n",
        isFinalPowerDown ? "D3Final" : "D3"
    );

    // Mask all vectors first so no new Misc DPC can re-enable vector 0 or enqueue ResetWorkItem.
    A222DisableAllVectors(adapter);
    KeFlushQueuedDpcs();
    if (adapter->ResetWorkItem != NULL) {
        WdfWorkItemFlush(adapter->ResetWorkItem);
    }
    A222StopLinkMonitor(adapter);

    KeWaitForSingleObject(&adapter->MacStateLock, Executive, KernelMode, FALSE, NULL);
    adapter->InD0 = FALSE;
    if (!isFinalPowerDown) {
        adapter->Suspended = TRUE;
    }

    if (adapter->CSQ.queue != NULL &&
        InterlockedCompareExchange(&adapter->CSQ.disabled, 0, 0) == 0) {
        if (adapter->SupportCopperPhy) {
            A222StopCopperPhy(adapter);
        }
        if (adapter->MacEnabled) {
            (VOID)A222SetMacMode(adapter, FALSE);
        }
        if (!isFinalPowerDown) {
            NTSTATUS rstStatus = TriggerPfFuncResetSync(adapter);
            if (!NT_SUCCESS(rstStatus)) {
                A222LogError("A222SuspendHardware: TriggerPfFuncResetSync failed: 0x%08lx\n", rstStatus);
            }
        }
    }

    SetCommandQueueDisabled(adapter, TRUE);

    if (!isFinalPowerDown) {
        LARGE_INTEGER syncDelay;
        syncDelay.QuadPart = -1000000LL; // 100ms
        KeDelayExecutionThread(KernelMode, FALSE, &syncDelay);
        A222SetSwResetReady(adapter, TRUE);
    } else {
        adapter->Suspended = FALSE;
    }

    adapter->LinkUp = FALSE;
    adapter->PhyLinkUp = FALSE;
    adapter->MacEnabled = FALSE;
    KeReleaseMutex(&adapter->MacStateLock, FALSE);

    TraceExitResult(STATUS_SUCCESS);
    return STATUS_SUCCESS;
}

_Use_decl_annotations_
NTSTATUS A222ResumeHardware(
    A222_ADAPTER *adapter
) {
    TraceEntry(TraceLoggingPointer(adapter, "Adapter"));

    NTSTATUS status = STATUS_SUCCESS;
    if (adapter == NULL || adapter->ConfRegBase == NULL) {
        return STATUS_INVALID_DEVICE_STATE;
    }

    A222LogInfo("Resuming HNS3 hardware (D3 -> D0)\n");

    KeWaitForSingleObject(&adapter->MacStateLock, Executive, KernelMode, FALSE, NULL);

    // Snapshot shadow state that A222InitHardwarePf resets so we can replay it cleanly.
    // Reuse adapter->RssIndirScratch to avoid large kernel stack frames.
    ULONG savedMcCount = adapter->McAddrCount;
    if (savedMcCount > A222_MAX_MULTICAST_ADDRESSES) {
        savedMcCount = A222_MAX_MULTICAST_ADDRESSES;
    }
    BYTE savedMcList[A222_MAX_MULTICAST_ADDRESSES][6];
    RtlZeroMemory(savedMcList, sizeof(savedMcList));
    if (savedMcCount > 0u) {
        RtlCopyMemory(savedMcList, adapter->McAddrList, (SIZE_T)savedMcCount * 6u);
    }
    BOOLEAN savedMcOverflow = adapter->McTableOverflow;

    BOOLEAN savedPromiscUc = adapter->PromiscUc;
    BOOLEAN savedPromiscMc = adapter->PromiscMc;
    BOOLEAN savedPromiscBc = adapter->PromiscBc;

    BOOLEAN savedRssEnabled = ReadBooleanNoFence(&adapter->RssEnabled);
    ULONG savedRssProto = ReadULongNoFence(&adapter->RssProtocolType);
    BYTE savedRssKey[A222_RSS_KEY_SIZE];
    RtlCopyMemory(savedRssKey, adapter->RssKey, sizeof(savedRssKey));
    RtlCopyMemory(adapter->RssIndirScratch, adapter->RssIndirTable, sizeof(adapter->RssIndirScratch));

    // Wait for any D3/FLR/PF reset to settle before touching CSQ.
    (VOID)A222WaitHwResetDone(adapter, 5000u);

    status = ReinitCommandQueue(adapter);
    if (!NT_SUCCESS(status)) {
        A222LogError("A222ResumeHardware: ReinitCommandQueue failed: 0x%08lx\n", status);
        goto out;
    }

    // Wait for IMP PF_STATE_DONE.
    A222FunctionStatus funcStatus = { 0 };
    BOOLEAN pfReady = FALSE;
    LARGE_INTEGER pollDelay;
    pollDelay.QuadPart = -20000LL; // 2ms
    for (ULONG attempt = 0u; attempt < 10u; attempt++) {
        status = QueryFunctionStatus(adapter, &funcStatus);
        if (NT_SUCCESS(status) && (funcStatus.PFState & A222_PF_STATE_DONE) != 0u) {
            pfReady = TRUE;
            break;
        }
        KeDelayExecutionThread(KernelMode, FALSE, &pollDelay);
    }
    if (!pfReady) {
        A222LogError("A222ResumeHardware: PF state not ready after resume (status=0x%08lx state=0x%02x)\n",
            status, funcStatus.PFState);
        status = STATUS_INVALID_DEVICE_STATE;
        goto out;
    }

    // Full PF HW rebuild (uses adapter->MtuSize, programs TSO 0x0C01, MAC, buffers, VLAN, TM, PHY).
    status = A222InitHardwarePf(adapter);
    if (!NT_SUCCESS(status)) {
        A222LogError("A222ResumeHardware: A222InitHardwarePf failed: 0x%08lx\n", status);
        goto out;
    }

    // Replay shadow multicast MAC list directly into freshly rebuilt HW table.
    BOOLEAN mcOverflow = savedMcOverflow;
    ULONG replayedMcCount = 0u;
    for (ULONG i = 0u; i < savedMcCount; i++) {
        BOOLEAN tableFull = FALSE;
        NTSTATUS mcStatus = A222AddMcMacAddr(adapter, savedMcList[i], &tableFull);
        if (!NT_SUCCESS(mcStatus) || tableFull) {
            A222LogError("A222ResumeHardware: replay MC[%lu] failed (status=0x%08lx full=%u)\n",
                i, mcStatus, tableFull ? 1u : 0u);
            mcOverflow = TRUE;
            break;
        }
        RtlCopyMemory(adapter->McAddrList[replayedMcCount], savedMcList[i], 6u);
        replayedMcCount++;
    }
    adapter->McAddrCount = replayedMcCount;
    adapter->McTableOverflow = mcOverflow;

    // Replay shadow receive filter / promiscuous state.
    (VOID)A222SetPromiscMode(
        adapter,
        savedPromiscUc,
        (savedPromiscMc || mcOverflow) ? TRUE : FALSE,
        savedPromiscBc
    );

    // Replay shadow RSS key, indirection table, and config.
    if (adapter->RssSupported && adapter->ActiveQueueCount > 1u) {
        (VOID)A222SetRssHashKey(adapter, savedRssKey, sizeof(savedRssKey));
        adapter->RssIndirInitialized = FALSE; // Force full 32-chunk replay into HW.
        (VOID)A222SetRssIndirTable(adapter, adapter->RssIndirScratch, A222_RSS_INDIR_TABLE_SIZE);
        if (savedRssEnabled) {
            (VOID)A222SetRssConfig(adapter, TRUE, savedRssProto, adapter->ActiveQueueCount);
        }
    }

    A222SetSwResetReady(adapter, FALSE);
    A222EnableMiscVector(adapter, TRUE);

    adapter->Suspended = FALSE;
    adapter->InD0 = TRUE;

    KeReleaseMutex(&adapter->MacStateLock, FALSE);

    status = A222StartLinkMonitor(adapter);
    if (!NT_SUCCESS(status)) {
        A222LogError("A222ResumeHardware: A222StartLinkMonitor failed: 0x%08lx\n", status);
        goto done;
    }

    A222LogInfo("HNS3 hardware resume complete (MTU=%lu MC=%lu RSS=%u GRO=%u)\n",
        adapter->MtuSize, savedMcCount, savedRssEnabled ? 1u : 0u, adapter->HwGroEnabled ? 1u : 0u);
    goto done;

out:
    KeReleaseMutex(&adapter->MacStateLock, FALSE);
done:
    TraceExitResult(status);
    return status;
}
