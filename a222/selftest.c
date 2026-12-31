// SPDX-License-Identifier: AGPL-3.0-or-later
#include "precomp.h"

#include "a222_magics.h"
#include "a222_proto.h"
#include "adapter.h"
#include "command.h"
#include "hw_init.h"
#include "interrupt.h"
#include "ring.h"
#include "selftest.h"
#include "trace.h"

#define A222_SELFTEST_RX_BUF_SIZE        A222_RX_BUF_SIZE_2K
#define A222_SELFTEST_RING_ALIGN         4096u
#define A222_SELFTEST_TX_BUF_SLOT_SIZE   256u
#define A222_SELFTEST_LED_TIMEOUT_MS     30u
#define A222_SELFTEST_LB_POLL_RETRIES    100u
#define A222_SELFTEST_LINK_POLL_RETRIES  100u
#define A222_SELFTEST_PHY_POLL_RETRIES   200u
#define A222_SELFTEST_POLL_DRAIN_MS      500u
#define A222_SELFTEST_SETTLE_MS          20u
#define A222_SELFTEST_BETWEEN_MODE_MS    10u
#define A222_SELFTEST_RX_FAST_POLLS      10u
#define A222_SELFTEST_RX_FAST_STALL_US   50u
#define A222_SELFTEST_RX_TIMEOUT_MS      200u

#pragma pack(push, 1)

typedef struct _A222SelftestSwitchParamCmd {
    BYTE roceSel;
    BYTE rsv1[3];
    ULONG funcId;
    BYTE switchParam;
    BYTE rsv2[3];
    BYTE paramMask;
    BYTE rsv3[11];
} A222SelftestSwitchParamCmd;

typedef struct _A222SelftestCommonLbCmd {
    BYTE mask;
    BYTE enable;
    BYTE result;
    BYTE rsv[21];
} A222SelftestCommonLbCmd;

typedef struct _A222SelftestVlanFilterCmd {
    BYTE vlanType;
    BYTE vlanFe;
    BYTE rsv1[2];
    BYTE vfId;
    BYTE rsv2[19];
} A222SelftestVlanFilterCmd;

typedef struct _A222SelftestSpeedDupCmd {
    BYTE speedDup;
    BYTE macChangeFecEn;
    BYTE rsv[4];
    BYTE laneNum;
    BYTE rsv1[17];
} A222SelftestSpeedDupCmd;

typedef struct _A222SelftestRssTcModeCmd {
    USHORT rssTcMode[8];
    BYTE rsv[8];
} A222SelftestRssTcModeCmd;

#pragma pack(pop)

C_ASSERT(sizeof(A222SelftestSwitchParamCmd) == 24);
C_ASSERT(sizeof(A222SelftestCommonLbCmd) == 24);
C_ASSERT(sizeof(A222SelftestVlanFilterCmd) == 24);
C_ASSERT(sizeof(A222SelftestSpeedDupCmd) == 24);
C_ASSERT(sizeof(A222SelftestRssTcModeCmd) == 24);
C_ASSERT(sizeof(ULONG) == sizeof(uint32_t));
C_ASSERT((A222_SELFTEST_RING_BD_NUM >= 72u) && ((A222_SELFTEST_RING_BD_NUM % 8u) == 0u));
C_ASSERT((A222_SELFTEST_RING_ALIGN & (A222_SELFTEST_RING_ALIGN - 1u)) == 0u);
C_ASSERT((A222_SELFTEST_TX_BUF_SLOT_SIZE % 256u) == 0u);

typedef struct _A222_SELFTEST_DMA_CTX {
    WDFCOMMONBUFFER CommonBuffer;
    A222PacketDesc *TxDescs;
    PHYSICAL_ADDRESS TxDescsPa;
    A222PacketDesc *RxDescs;
    PHYSICAL_ADDRESS RxDescsPa;
    PUCHAR TxBufVa;
    PHYSICAL_ADDRESS TxBufPa;
    PUCHAR RxBufsVa;
    PHYSICAL_ADDRESS RxBufsPa;
} A222_SELFTEST_DMA_CTX;

static inline VOID A222SelftestInitCmdDesc(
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

static inline VOID A222SelftestReuseCmdDesc(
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

static inline BOOLEAN A222SelftestIsCsqReady(
    _In_ const A222_ADAPTER *adapter
) {
    return (adapter != NULL &&
            adapter->ConfRegBase != NULL &&
            adapter->CSQ.queue != NULL &&
            InterlockedCompareExchange((volatile LONG *)&adapter->CSQ.disabled, 0, 0) == 0)
            ? TRUE : FALSE;
}

static inline BOOLEAN A222SelftestIsAdapterReadyLocked(
    _In_ const A222_ADAPTER *adapter
) {
    return (adapter != NULL &&
            adapter->HardwareInitialized &&
            !adapter->Suspended &&
            adapter->InD0 &&
            InterlockedCompareExchange((volatile LONG *)&adapter->ResetInProgress, 0, 0) == 0 &&
            A222SelftestIsCsqReady(adapter))
            ? TRUE : FALSE;
}

static inline VOID A222SelftestSleepMs(
    _In_ ULONG ms
) {
    LARGE_INTEGER interval;
    interval.QuadPart = -(LONGLONG)ms * 10000LL;
    KeDelayExecutionThread(KernelMode, FALSE, &interval);
}

static inline ULONG A222SelftestTqpOffset(
    _In_ USHORT tqpId
) {
    return A222_TQP_REG_OFFSET + (ULONG)tqpId * A222_TQP_REG_SIZE;
}

static inline ULONG A222SelftestElapsedUs(
    _In_ LARGE_INTEGER startTick,
    _In_ LARGE_INTEGER endTick,
    _In_ LARGE_INTEGER perfFreq
) {
    if (perfFreq.QuadPart <= 0 || endTick.QuadPart <= startTick.QuadPart) {
        return 0u;
    }

    ULONGLONG delta = (ULONGLONG)(endTick.QuadPart - startTick.QuadPart);
    ULONGLONG freq = (ULONGLONG)perfFreq.QuadPart;
    ULONGLONG secs = delta / freq;
    ULONGLONG rem = delta % freq;
    ULONGLONG totalUs = secs * 1000000ULL + (rem * 1000000ULL) / freq;
    return (totalUs > 0xFFFFFFFFULL) ? 0xFFFFFFFFu : (ULONG)totalUs;
}

/* ============================================================================
 * Port LED Identify (0xB000) with Per-Handle Hold Refcounting
 * ============================================================================ */

static NTSTATUS A222SendLedStatusCmdLocked(
    _In_ A222_ADAPTER *adapter,
    _In_ BOOLEAN ledOn
) {
    A222CmdDesc desc;
    A222SelftestInitCmdDesc(&desc, (USHORT)A222_OPC_LED_STATUS_CFG, FALSE);
    A222BuildLedStatusCmd(ledOn ? 1u : 0u, (uint32_t *)desc.data);

    USHORT fwRet = 0u;
    NTSTATUS status = ExecuteCommandsPassiveSyncEx(
        adapter,
        &adapter->CSQ,
        &desc,
        1u,
        A222_SELFTEST_LED_TIMEOUT_MS,
        TRUE,
        &fwRet
    );
    if (!NT_SUCCESS(status)) {
        A222LogError("LED_STATUS_CFG (0xB000, on=%u) failed: 0x%08lx\n", ledOn ? 1u : 0u, status);
        return status;
    }
    if (fwRet == A222_CMD_RET_NOT_SUPPORTED) {
        A222LogInfo("LED_STATUS_CFG (0xB000) not supported by firmware\n");
        return STATUS_NOT_SUPPORTED;
    }

    A222LogInfo("Port LED identify set: %s\n", ledOn ? "ON" : "OFF");
    return STATUS_SUCCESS;
}

_Use_decl_annotations_
VOID A222LedStateInitKernel(
    A222_LED_STATE *ledState
) {
    if (ledState == NULL) {
        return;
    }
    A222LedStateInit(&ledState->Hold);
}

_Use_decl_annotations_
NTSTATUS A222LedAcquireLocked(
    A222_ADAPTER *adapter,
    A222_LED_STATE *ledState,
    A222LedHandleState *handleState
) {
    NT_ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);

    if (adapter == NULL || ledState == NULL || handleState == NULL) {
        return STATUS_INVALID_PARAMETER;
    }

    if (!A222SelftestIsAdapterReadyLocked(adapter)) {
        return STATUS_DEVICE_NOT_READY;
    }

    uint8_t needHwOn = 0u;
    if (!A222LedBeginHold(&ledState->Hold, handleState, &needHwOn)) {
        return STATUS_INTEGER_OVERFLOW;
    }

    NTSTATUS status = STATUS_SUCCESS;
    if (needHwOn != 0u) {
        status = A222SendLedStatusCmdLocked(adapter, TRUE);
        if (!NT_SUCCESS(status)) {
            A222LedRollbackHold(&ledState->Hold, handleState);
        }
    }

    return status;
}

_Use_decl_annotations_
NTSTATUS A222LedReleaseLocked(
    A222_ADAPTER *adapter,
    A222_LED_STATE *ledState,
    A222LedHandleState *handleState
) {
    NT_ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);

    if (adapter == NULL || ledState == NULL || handleState == NULL) {
        return STATUS_INVALID_PARAMETER;
    }

    uint8_t needHwOff = 0u;
    A222LedReleaseHold(&ledState->Hold, handleState, &needHwOff);

    NTSTATUS status = STATUS_SUCCESS;
    if (needHwOff != 0u && A222SelftestIsAdapterReadyLocked(adapter)) {
        status = A222SendLedStatusCmdLocked(adapter, FALSE);
    }

    return status;
}

_Use_decl_annotations_
NTSTATUS A222LedAcquire(
    A222_ADAPTER *adapter,
    A222_LED_STATE *ledState,
    A222LedHandleState *handleState
) {
    NT_ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);

    if (adapter == NULL || ledState == NULL || handleState == NULL) {
        return STATUS_INVALID_PARAMETER;
    }

    KeWaitForSingleObject(&adapter->MacStateLock, Executive, KernelMode, FALSE, NULL);
    NTSTATUS status = A222LedAcquireLocked(adapter, ledState, handleState);
    KeReleaseMutex(&adapter->MacStateLock, FALSE);
    return status;
}

_Use_decl_annotations_
NTSTATUS A222LedRelease(
    A222_ADAPTER *adapter,
    A222_LED_STATE *ledState,
    A222LedHandleState *handleState
) {
    NT_ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);

    if (adapter == NULL || ledState == NULL || handleState == NULL) {
        return STATUS_INVALID_PARAMETER;
    }

    KeWaitForSingleObject(&adapter->MacStateLock, Executive, KernelMode, FALSE, NULL);
    NTSTATUS status = A222LedReleaseLocked(adapter, ledState, handleState);
    KeReleaseMutex(&adapter->MacStateLock, FALSE);
    return status;
}

_Use_decl_annotations_
VOID A222LedForceOffLocked(
    A222_ADAPTER *adapter,
    A222_LED_STATE *ledState
) {
    NT_ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);

    if (adapter == NULL || ledState == NULL) {
        return;
    }

    uint8_t needHwOff = 0u;
    A222LedResetOnTeardown(&ledState->Hold, &needHwOff);

    if (needHwOff != 0u && A222SelftestIsCsqReady(adapter)) {
        (VOID)A222SendLedStatusCmdLocked(adapter, FALSE);
    }
}

_Use_decl_annotations_
VOID A222LedForceOff(
    A222_ADAPTER *adapter,
    A222_LED_STATE *ledState
) {
    NT_ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);

    if (adapter == NULL || ledState == NULL) {
        return;
    }

    KeWaitForSingleObject(&adapter->MacStateLock, Executive, KernelMode, FALSE, NULL);
    A222LedForceOffLocked(adapter, ledState);
    KeReleaseMutex(&adapter->MacStateLock, FALSE);
}

/* ============================================================================
 * Loopback Self-Test Hardware Helpers (Caller Holds adapter->MacStateLock)
 * ============================================================================ */

static NTSTATUS A222ReadSsuSwitchParamLocked(
    _In_ A222_ADAPTER *adapter,
    _Out_ BYTE *outParam,
    _Out_ BOOLEAN *outSupported
) {
    *outParam = 0u;
    *outSupported = FALSE;

    A222CmdDesc desc;
    A222SelftestInitCmdDesc(&desc, (USHORT)A222_OPC_MAC_VLAN_SWITCH_PARAM, TRUE);
    A222SelftestSwitchParamCmd *req = (A222SelftestSwitchParamCmd *)desc.data;
    req->roceSel = 0u; // NIC
    req->funcId = 0u;  // HOST_PORT PF vport 0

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

    *outParam = req->switchParam;
    *outSupported = TRUE;
    return STATUS_SUCCESS;
}

static NTSTATUS A222SetSsuLoopbackLocked(
    _In_ A222_ADAPTER *adapter,
    _In_ BOOLEAN allowSsuLpbk
) {
    A222CmdDesc desc;
    A222SelftestInitCmdDesc(&desc, (USHORT)A222_OPC_MAC_VLAN_SWITCH_PARAM, TRUE);
    A222SelftestSwitchParamCmd *req = (A222SelftestSwitchParamCmd *)desc.data;
    req->roceSel = 0u; // NIC
    req->funcId = 0u;  // HOST_PORT PF vport 0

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
        A222LogError("SSU switch param read (0x1033) failed: 0x%08lx\n", status);
        return status;
    }
    if (fwRet == A222_CMD_RET_NOT_SUPPORTED) {
        return STATUS_SUCCESS;
    }

    req->switchParam = A222PatchSsuLoopbackParam(req->switchParam, allowSsuLpbk ? 1u : 0u);
    req->paramMask = (BYTE)A222_SWITCH_ALW_LPBK_MASK;
    A222SelftestReuseCmdDesc(&desc, FALSE);

    status = ExecuteCommandsSync(adapter, &adapter->CSQ, &desc, 1u, 0u);
    if (!NT_SUCCESS(status)) {
        A222LogError(
            "SSU switch param write (0x1033, allowLpbk=%u) failed: 0x%08lx\n",
            allowSsuLpbk ? 1u : 0u,
            status
        );
    }
    return status;
}

static NTSTATUS A222ReadMacModeRawLocked(
    _In_ A222_ADAPTER *adapter,
    _Out_ ULONG *outModeVal
) {
    *outModeVal = 0u;

    A222CmdDesc desc;
    A222SelftestInitCmdDesc(&desc, A222_OPC_CONFIG_MAC_MODE, TRUE);
    NTSTATUS status = ExecuteCommandsSync(adapter, &adapter->CSQ, &desc, 1u, 0u);
    if (NT_SUCCESS(status)) {
        *outModeVal = desc.data[0];
    }
    return status;
}

static NTSTATUS A222WriteMacModeRawLocked(
    _In_ A222_ADAPTER *adapter,
    _In_ ULONG modeVal
) {
    A222CmdDesc desc;
    A222SelftestInitCmdDesc(&desc, A222_OPC_CONFIG_MAC_MODE, FALSE);
    desc.data[0] = modeVal;
    return ExecuteCommandsSync(adapter, &adapter->CSQ, &desc, 1u, 0u);
}

static NTSTATUS A222SetAppLoopbackLocked(
    _In_ A222_ADAPTER *adapter,
    _In_ BOOLEAN enable
) {
    ULONG modeVal = 0u;
    NTSTATUS status = A222ReadMacModeRawLocked(adapter, &modeVal);
    if (!NT_SUCCESS(status)) {
        A222LogError("APP loopback read (0x0301) failed: 0x%08lx\n", status);
        return status;
    }

    if (enable) {
        modeVal |= A222_MAC_APP_LP_BIT;
    } else {
        modeVal &= ~A222_MAC_APP_LP_BIT;
    }

    status = A222WriteMacModeRawLocked(adapter, modeVal);
    if (!NT_SUCCESS(status)) {
        A222LogError("APP loopback write (0x0301, en=%u) failed: 0x%08lx\n", enable ? 1u : 0u, status);
    }
    return status;
}

static NTSTATUS A222ReadVlanFilterCtrlLocked(
    _In_ A222_ADAPTER *adapter,
    _In_ BYTE vlanType,
    _Out_ BYTE *outVlanFe
) {
    *outVlanFe = 0u;

    A222CmdDesc desc;
    A222SelftestInitCmdDesc(&desc, A222_OPC_VLAN_FILTER_CTRL, TRUE);
    A222SelftestVlanFilterCmd *req = (A222SelftestVlanFilterCmd *)desc.data;
    req->vlanType = vlanType;
    req->vfId = 0u;

    NTSTATUS status = ExecuteCommandsSync(adapter, &adapter->CSQ, &desc, 1u, 0u);
    if (NT_SUCCESS(status)) {
        *outVlanFe = req->vlanFe;
    }
    return status;
}

static NTSTATUS A222WriteVlanFilterCtrlLocked(
    _In_ A222_ADAPTER *adapter,
    _In_ BYTE vlanType,
    _In_ BYTE vlanFe
) {
    A222CmdDesc desc;
    A222SelftestInitCmdDesc(&desc, A222_OPC_VLAN_FILTER_CTRL, TRUE);
    A222SelftestVlanFilterCmd *req = (A222SelftestVlanFilterCmd *)desc.data;
    req->vlanType = vlanType;
    req->vfId = 0u;

    NTSTATUS status = ExecuteCommandsSync(adapter, &adapter->CSQ, &desc, 1u, 0u);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    req->vlanFe = vlanFe;
    A222SelftestReuseCmdDesc(&desc, FALSE);
    return ExecuteCommandsSync(adapter, &adapter->CSQ, &desc, 1u, 0u);
}

static NTSTATUS A222SetRssTc0ModeLocked(
    _In_ A222_ADAPTER *adapter,
    _In_ USHORT tcSize
) {
    A222CmdDesc desc;
    A222SelftestInitCmdDesc(&desc, A222_OPC_RSS_TC_MODE, FALSE);
    A222SelftestRssTcModeCmd *req = (A222SelftestRssTcModeCmd *)desc.data;
    req->rssTcMode[0] = A222EncodeRssTcMode(A222_TRUE, 0u, tcSize);
    return ExecuteCommandsSync(adapter, &adapter->CSQ, &desc, 1u, 0u);
}

static NTSTATUS A222SetSpeedDupRawLocked(
    _In_ A222_ADAPTER *adapter,
    _In_ BYTE fwSpeed,
    _In_ BOOLEAN fullDuplex
) {
    A222CmdDesc desc;
    A222SelftestInitCmdDesc(&desc, A222_OPC_CONFIG_SPEED_DUP, FALSE);
    A222SelftestSpeedDupCmd *req = (A222SelftestSpeedDupCmd *)desc.data;
    req->speedDup = A222EncodeSpeedDupByte(fwSpeed, fullDuplex ? A222_TRUE : A222_FALSE);
    req->macChangeFecEn = 0x01u;
    return ExecuteCommandsSync(adapter, &adapter->CSQ, &desc, 1u, 0u);
}

static NTSTATUS A222WaitMacLinkStatusLocked(
    _In_ A222_ADAPTER *adapter,
    _In_ BOOLEAN expectUp,
    _In_ ULONG maxRetries
) {
    for (ULONG attempt = 0u; attempt < maxRetries; attempt++) {
        A222CmdDesc desc;
        A222SelftestInitCmdDesc(&desc, A222_OPC_QUERY_LINK_STATUS, TRUE);
        NTSTATUS status = ExecuteCommandsSync(adapter, &adapter->CSQ, &desc, 1u, 0u);
        if (!NT_SUCCESS(status)) {
            return status;
        }

        const BYTE *payload = (const BYTE *)desc.data;
        BOOLEAN isUp = ((payload[0] & 0x01u) != 0u) ? TRUE : FALSE;
        if (isUp == expectUp) {
            return STATUS_SUCCESS;
        }

        A222SelftestSleepMs(10u);
    }

    return STATUS_TIMEOUT;
}

static NTSTATUS A222WaitCopperPhyLinkLocked(
    _In_ A222_ADAPTER *adapter,
    _In_ BOOLEAN expectUp,
    _In_ ULONG maxRetries
) {
    for (ULONG attempt = 0u; attempt < maxRetries; attempt++) {
        USHORT bmsr1 = 0u;
        USHORT bmsr2 = 0u;
        NTSTATUS status = MDIOReadSync(adapter, adapter->PhyAddress, A222_PHY_REG_BMSR, &bmsr1);
        if (!NT_SUCCESS(status)) {
            return status;
        }
        status = MDIOReadSync(adapter, adapter->PhyAddress, A222_PHY_REG_BMSR, &bmsr2);
        if (!NT_SUCCESS(status)) {
            return status;
        }

        BOOLEAN isUp = ((bmsr2 & A222_BMSR_LSTATUS) != 0u) ? TRUE : FALSE;
        if (isUp == expectUp) {
            return STATUS_SUCCESS;
        }

        A222SelftestSleepMs(10u);
    }

    return STATUS_TIMEOUT;
}

static NTSTATUS A222SetSerdesLoopbackLocked(
    _In_ A222_ADAPTER *adapter,
    _In_ BYTE loopMask,
    _In_ BOOLEAN enable,
    _Out_opt_ BOOLEAN *lbArmed
) {
    if (lbArmed != NULL) {
        *lbArmed = FALSE;
    }

    A222CmdDesc desc;
    A222SelftestInitCmdDesc(&desc, A222_OPC_COMMON_LOOPBACK, FALSE);
    A222SelftestCommonLbCmd *req = (A222SelftestCommonLbCmd *)desc.data;
    req->mask = loopMask;
    req->enable = enable ? loopMask : 0u;

    USHORT fwRet = 0u;
    NTSTATUS status = ExecuteCommandsPassiveSyncEx(
        adapter,
        &adapter->CSQ,
        &desc,
        1u,
        50u,
        TRUE,
        &fwRet
    );
    if (!NT_SUCCESS(status)) {
        A222LogError("SerDes loopback cmd (0x0315 mask=0x%02x en=%u) failed: 0x%08lx\n",
            loopMask, enable ? 1u : 0u, status);
        return status;
    }
    if (fwRet == A222_CMD_RET_NOT_SUPPORTED) {
        return STATUS_NOT_SUPPORTED;
    }
    if (enable && lbArmed != NULL) {
        *lbArmed = TRUE;
    }

    BOOLEAN done = FALSE;
    BOOLEAN ok = FALSE;
    for (ULONG attempt = 0u; attempt < A222_SELFTEST_LB_POLL_RETRIES; attempt++) {
        A222SelftestSleepMs(10u);

        A222SelftestInitCmdDesc(&desc, A222_OPC_COMMON_LOOPBACK, TRUE);
        fwRet = 0u;
        status = ExecuteCommandsPassiveSyncEx(
            adapter,
            &adapter->CSQ,
            &desc,
            1u,
            50u,
            TRUE,
            &fwRet
        );
        if (!NT_SUCCESS(status)) {
            return status;
        }
        if (fwRet == A222_CMD_RET_NOT_SUPPORTED) {
            return STATUS_NOT_SUPPORTED;
        }

        req = (A222SelftestCommonLbCmd *)desc.data;
        if ((req->result & A222_LB_RESULT_DONE_BIT) != 0u) {
            done = TRUE;
            ok = ((req->result & A222_LB_RESULT_SUCCESS_BIT) != 0u) ? TRUE : FALSE;
            break;
        }
    }

    if (!done) {
        A222LogError("SerDes loopback (mask=0x%02x en=%u) poll timeout\n", loopMask, enable ? 1u : 0u);
        return STATUS_TIMEOUT;
    }
    if (!ok) {
        A222LogError("SerDes loopback (mask=0x%02x en=%u) firmware reported failure\n",
            loopMask, enable ? 1u : 0u);
        return STATUS_IO_DEVICE_ERROR;
    }

    status = A222SetMacMode(adapter, enable);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    status = A222WaitMacLinkStatusLocked(adapter, enable, A222_SELFTEST_LINK_POLL_RETRIES);
    if (!NT_SUCCESS(status)) {
        A222LogError("SerDes loopback (mask=0x%02x en=%u) link wait timeout\n",
            loopMask, enable ? 1u : 0u);
    }
    return status;
}

static NTSTATUS A222SetCopperPhyLoopbackLocked(
    _In_ A222_ADAPTER *adapter,
    _In_ BOOLEAN enable,
    _Inout_ BOOLEAN *phyTouched,
    _Inout_ BOOLEAN *phySpeedChanged
) {
    if (!adapter->SupportCopperPhy || adapter->PhyAddress >= A222_MDIO_MAX_PHY_ADDR) {
        return STATUS_NOT_SUPPORTED;
    }

    USHORT curBmcr = 0u;
    NTSTATUS status = MDIOReadSync(adapter, adapter->PhyAddress, A222_PHY_REG_BMCR, &curBmcr);
    if (!NT_SUCCESS(status)) {
        A222LogError("Copper PHY loopback BMCR read failed: 0x%08lx\n", status);
        return status;
    }

    if (enable) {
        // Align MAC speed to 1000M Full to match A222PatchBmcrLoopback's forced 1000M Full clock.
        status = A222SetSpeedDupRawLocked(adapter, A222_FW_SPEED_1G, TRUE);
        if (!NT_SUCCESS(status)) {
            A222LogError("Copper PHY loopback CONFIG_SPEED_DUP(1G Full) failed: 0x%08lx\n", status);
            return status;
        }
        *phySpeedChanged = TRUE;

        USHORT lbBmcr = A222PatchBmcrLoopback(curBmcr, 1u);
        status = MDIOWriteSync(adapter, adapter->PhyAddress, A222_PHY_REG_BMCR, lbBmcr);
        if (!NT_SUCCESS(status)) {
            A222LogError("Copper PHY loopback BMCR write (0x%04x) failed: 0x%08lx\n", lbBmcr, status);
            return status;
        }
        *phyTouched = TRUE;

        A222SelftestSleepMs(A222_SELFTEST_SETTLE_MS);

        status = A222SetMacMode(adapter, TRUE);
        if (!NT_SUCCESS(status)) {
            return status;
        }

        status = A222WaitCopperPhyLinkLocked(adapter, TRUE, A222_SELFTEST_PHY_POLL_RETRIES);
        if (!NT_SUCCESS(status)) {
            A222LogError("Copper PHY loopback BMSR link-up timeout\n");
            return status;
        }

        status = A222WaitMacLinkStatusLocked(adapter, TRUE, A222_SELFTEST_LINK_POLL_RETRIES);
        if (!NT_SUCCESS(status)) {
            A222LogError("Copper PHY loopback MAC link-up timeout\n");
            return status;
        }
        return STATUS_SUCCESS;
    }

    USHORT clearBmcr = A222PatchBmcrLoopback(curBmcr, 0u);
    status = MDIOWriteSync(adapter, adapter->PhyAddress, A222_PHY_REG_BMCR, clearBmcr);
    if (!NT_SUCCESS(status)) {
        A222LogError("Copper PHY loopback BMCR clear failed: 0x%08lx\n", status);
    }

    NTSTATUS macStatus = A222SetMacMode(adapter, FALSE);
    (VOID)A222WaitMacLinkStatusLocked(adapter, FALSE, A222_SELFTEST_LINK_POLL_RETRIES);
    return NT_SUCCESS(status) ? macStatus : status;
}

static NTSTATUS A222AllocSelftestDma(
    _In_ A222_ADAPTER *adapter,
    _Out_ A222_SELFTEST_DMA_CTX *dmaCtx
) {
    RtlZeroMemory(dmaCtx, sizeof(*dmaCtx));

    if (adapter->DmaEnabler == NULL) {
        return STATUS_DEVICE_NOT_READY;
    }

    SIZE_T rawRingBytes = (SIZE_T)A222_SELFTEST_RING_BD_NUM * sizeof(A222PacketDesc);
    SIZE_T txRingBytes = (rawRingBytes + ((SIZE_T)A222_SELFTEST_RING_ALIGN - 1u)) &
                         ~((SIZE_T)A222_SELFTEST_RING_ALIGN - 1u);
    SIZE_T rxRingBytes = (rawRingBytes + ((SIZE_T)A222_SELFTEST_RING_ALIGN - 1u)) &
                         ~((SIZE_T)A222_SELFTEST_RING_ALIGN - 1u);
    SIZE_T txBufOff = txRingBytes + rxRingBytes;
    SIZE_T rxBufsOff = txBufOff + A222_SELFTEST_TX_BUF_SLOT_SIZE;
    SIZE_T rxBufsBytes = (SIZE_T)A222_SELFTEST_RING_BD_NUM * (SIZE_T)A222_SELFTEST_RX_BUF_SIZE;
    SIZE_T totalBytes = rxBufsOff + rxBufsBytes;

    WDF_COMMON_BUFFER_CONFIG commonBufConfig;
    WDF_COMMON_BUFFER_CONFIG_INIT(&commonBufConfig, A222_SELFTEST_RING_ALIGN - 1u);

    NTSTATUS status = WdfCommonBufferCreateWithConfig(
        adapter->DmaEnabler,
        totalBytes,
        &commonBufConfig,
        WDF_NO_OBJECT_ATTRIBUTES,
        &dmaCtx->CommonBuffer
    );
    if (!NT_SUCCESS(status)) {
        A222LogError("Selftest WdfCommonBufferCreateWithConfig(%llu B) failed: 0x%08lx\n",
            (unsigned long long)totalBytes, status);
        return status;
    }

    PUCHAR baseVa = (PUCHAR)WdfCommonBufferGetAlignedVirtualAddress(dmaCtx->CommonBuffer);
    PHYSICAL_ADDRESS basePa = WdfCommonBufferGetAlignedLogicalAddress(dmaCtx->CommonBuffer);
    RtlZeroMemory(baseVa, totalBytes);

    dmaCtx->TxDescs = (A222PacketDesc *)(baseVa);
    dmaCtx->TxDescsPa = basePa;

    dmaCtx->RxDescs = (A222PacketDesc *)(baseVa + txRingBytes);
    dmaCtx->RxDescsPa.QuadPart = basePa.QuadPart + (LONGLONG)txRingBytes;

    dmaCtx->TxBufVa = baseVa + txBufOff;
    dmaCtx->TxBufPa.QuadPart = basePa.QuadPart + (LONGLONG)txBufOff;

    dmaCtx->RxBufsVa = baseVa + rxBufsOff;
    dmaCtx->RxBufsPa.QuadPart = basePa.QuadPart + (LONGLONG)rxBufsOff;

    return STATUS_SUCCESS;
}

static VOID A222FreeSelftestDma(
    _Inout_ A222_SELFTEST_DMA_CTX *dmaCtx
) {
    if (dmaCtx->CommonBuffer != NULL) {
        WdfObjectDelete(dmaCtx->CommonBuffer);
        RtlZeroMemory(dmaCtx, sizeof(*dmaCtx));
    }
}

static VOID A222DisableTqp0Hw(
    _In_ A222_ADAPTER *adapter
) {
    ULONG tqp0Off = A222SelftestTqpOffset(0u);
    ULONG en = A222ReadReg(adapter, tqp0Off + A222_RING_EN_REG);
    if ((en & 1u) != 0u) {
        A222WriteReg(adapter, tqp0Off + A222_RING_EN_REG, en & ~1u);
        (VOID)A222ReadReg(adapter, tqp0Off + A222_RING_EN_REG);
    }
    (VOID)SetTQPComEnableSync(adapter, 0u, FALSE);
}

static NTSTATUS A222RunSingleLoopbackModeLocked(
    _In_ A222_ADAPTER *adapter,
    _In_ const A222_SELFTEST_DMA_CTX *dmaCtx,
    _In_ ULONG modeBit,
    _In_ BOOLEAN ssuSupported,
    _In_ BOOLEAN origAllowSsuLpbk,
    _Inout_ BOOLEAN *ssuModified,
    _Inout_ BOOLEAN *phyTouched,
    _Inout_ BOOLEAN *phySpeedChanged,
    _Out_ ULONG *outLatencyUs
) {
    *outLatencyUs = 0u;

    LARGE_INTEGER perfFreq = { 0 };
    LARGE_INTEGER startTick = KeQueryPerformanceCounter(&perfFreq);

    ULONG tqp0Off = A222SelftestTqpOffset(0u);
    BOOLEAN modeEnabled = FALSE;
    BOOLEAN tqp0Enabled = FALSE;
    NTSTATUS status = STATUS_SUCCESS;

    // 1. Reset TQP 0 to guarantee clean HW HEAD/TAIL/FBDNUM == BD_NUM.
    A222DisableTqp0Hw(adapter);
    status = ResetTQPCompleteSync(adapter, 0u);
    if (!NT_SUCCESS(status)) {
        A222LogError("Selftest mode 0x%lx: ResetTQPCompleteSync(0) failed: 0x%08lx\n", modeBit, status);
        goto teardown;
    }

    // 2. Program temporary isolated TQP 0 TX & RX descriptor rings.
    RtlZeroMemory(dmaCtx->TxDescs, (SIZE_T)A222_SELFTEST_RING_BD_NUM * sizeof(A222PacketDesc));
    RtlZeroMemory(dmaCtx->RxDescs, (SIZE_T)A222_SELFTEST_RING_BD_NUM * sizeof(A222PacketDesc));

    for (USHORT i = 0u; i < A222_SELFTEST_RING_BD_NUM; i++) {
        PUCHAR rxSlotVa = dmaCtx->RxBufsVa + (SIZE_T)i * A222_SELFTEST_RX_BUF_SIZE;
        RtlZeroMemory(rxSlotVa, A222_SELFTEST_TX_BUF_SLOT_SIZE);
        dmaCtx->RxDescs[i].addr = (UINT64)(dmaCtx->RxBufsPa.QuadPart +
            (LONGLONG)((SIZE_T)i * A222_SELFTEST_RX_BUF_SIZE));
        dmaCtx->RxDescs[i].rx.bdBaseInfo = 0u;
    }
    KeMemoryBarrier();

    ULONG bdNumReg = (A222_SELFTEST_RING_BD_NUM / 8u) - 1u;
    A222WriteReg(adapter, tqp0Off + A222_TQP_TX_RING_BASEADDR_REG_L, dmaCtx->TxDescsPa.LowPart);
    A222WriteReg(adapter, tqp0Off + A222_TQP_TX_RING_BASEADDR_REG_H, (ULONG)dmaCtx->TxDescsPa.HighPart);
    A222WriteReg(adapter, tqp0Off + A222_TQP_TX_RING_BD_NUM_REG, bdNumReg);
    A222WriteReg(adapter, tqp0Off + A222_TQP_TX_RING_TC_REG, 0u);

    A222WriteReg(adapter, tqp0Off + A222_TQP_RX_RING_BASEADDR_REG_L, dmaCtx->RxDescsPa.LowPart);
    A222WriteReg(adapter, tqp0Off + A222_TQP_RX_RING_BASEADDR_REG_H, (ULONG)dmaCtx->RxDescsPa.HighPart);
    A222WriteReg(adapter, tqp0Off + A222_TQP_RX_RING_BD_NUM_REG, bdNumReg);
    A222WriteReg(adapter, tqp0Off + A222_TQP_RX_RING_BD_LEN_REG, A222_BD_SIZE_2048_TYPE);

    // 3. Disable SSU loopback (0x1033 BIT(1) = 0) so DMAC==hostMac reaches MAC/SerDes/PHY.
    if (ssuSupported) {
        status = A222SetSsuLoopbackLocked(adapter, FALSE);
        if (!NT_SUCCESS(status)) {
            goto teardown;
        }
        *ssuModified = TRUE;
    }

    // 4. Enable the requested hardware loopback mode.
    switch (modeBit) {
    case A222_SELFTEST_MODE_APP:
        status = A222SetAppLoopbackLocked(adapter, TRUE);
        modeEnabled = NT_SUCCESS(status) ? TRUE : FALSE;
        break;
    case A222_SELFTEST_MODE_SERDES_SERIAL:
        status = A222SetSerdesLoopbackLocked(adapter, (BYTE)A222_LB_MASK_SERDES_SERIAL, TRUE, &modeEnabled);
        break;
    case A222_SELFTEST_MODE_SERDES_PARALLEL:
        status = A222SetSerdesLoopbackLocked(adapter, (BYTE)A222_LB_MASK_SERDES_PARALLEL, TRUE, &modeEnabled);
        break;
    case A222_SELFTEST_MODE_PHY: {
        BOOLEAN wasPhyTouched = *phyTouched;
        status = A222SetCopperPhyLoopbackLocked(adapter, TRUE, phyTouched, phySpeedChanged);
        if (NT_SUCCESS(status) || (!wasPhyTouched && *phyTouched)) {
            modeEnabled = TRUE;
        }
        break;
    }
    default:
        status = STATUS_NOT_SUPPORTED;
        break;
    }
    if (!NT_SUCCESS(status)) {
        goto teardown;
    }

    // 5. Enable TQP 0 (0x0B20 + RING_EN) and wait 20 ms for path settle.
    status = SetTQPComEnableSync(adapter, 0u, TRUE);
    if (!NT_SUCCESS(status)) {
        A222LogError("Selftest mode 0x%lx: SetTQPComEnableSync(0, TRUE) failed: 0x%08lx\n",
            modeBit, status);
        goto teardown;
    }
    {
        ULONG en = A222ReadReg(adapter, tqp0Off + A222_RING_EN_REG);
        A222WriteReg(adapter, tqp0Off + A222_RING_EN_REG, en | 1u);
        (VOID)A222ReadReg(adapter, tqp0Off + A222_RING_EN_REG);
    }
    tqp0Enabled = TRUE;

    A222SelftestSleepMs(A222_SELFTEST_SETTLE_MS);

    // 6. Build 142-byte Ethernet test frame and ring TX doorbell = 1.
    if (!A222SelftestBuildFrame(
            adapter->CurrentAddress.Address,
            dmaCtx->TxBufVa,
            A222_SELFTEST_TX_BUF_SLOT_SIZE)) {
        status = STATUS_INVALID_PARAMETER;
        goto teardown;
    }

    A222PacketDesc *txBd = &dmaCtx->TxDescs[0];
    RtlZeroMemory(txBd, sizeof(*txBd));
    txBd->addr = (UINT64)dmaCtx->TxBufPa.QuadPart;
    txBd->tx.sendSize = (USHORT)A222_SELFTEST_FRAME_LEN;
    txBd->tx.paylenOL4Checksum = (ULONG)A222_SELFTEST_FRAME_LEN;
    txBd->tx.txFlags = A222TxBdFlags(A222_TRUE);
    KeMemoryBarrier();

    LARGE_INTEGER txSubmitTick = KeQueryPerformanceCounter(NULL);
    A222WriteReg(adapter, tqp0Off + A222_TQP_TX_RING_TAIL_REG, 1u);

    // 7. Poll up to 200 ms for TX completion (VLD==0) AND verified RX frame match.
    BOOLEAN txDone = FALSE;
    BOOLEAN rxMatched = FALSE;
    ULONG rxFramesSeen = 0u;
    USHORT rxIdx = 0u;
    ULONG totalPolls = A222_SELFTEST_RX_FAST_POLLS + A222_SELFTEST_RX_TIMEOUT_MS;

    for (ULONG poll = 0u; poll < totalPolls; poll++) {
        if (!txDone) {
            USHORT txFlags = ReadUShortNoFence(&txBd->tx.txFlags);
            if (A222TxBdIsDone(txFlags)) {
                txDone = TRUE;
            }
        }

        if (!rxMatched) {
            for (USHORT scanned = 0u; scanned < A222_SELFTEST_RING_BD_NUM; scanned++) {
                ULONG bdInfo = ReadULongNoFence(&dmaCtx->RxDescs[rxIdx].rx.bdBaseInfo);
                if (!A222RxBdIsValid(bdInfo)) {
                    break;
                }

                KeMemoryBarrier();
                ULONG l234 = ReadULongNoFence(&dmaCtx->RxDescs[rxIdx].rx.l234Info);
                USHORT pktLen = ReadUShortNoFence(&dmaCtx->RxDescs[rxIdx].rx.pktLen);
                const BYTE *rxPayload = dmaCtx->RxBufsVa + (SIZE_T)rxIdx * A222_SELFTEST_RX_BUF_SIZE;

                rxFramesSeen++;
                if (A222RxBdIsFe(bdInfo) &&
                    !A222RxBdHasError(l234, pktLen, (USHORT)A222_SELFTEST_RX_BUF_SIZE) &&
                    A222SelftestVerifyFrame(adapter->CurrentAddress.Address, rxPayload, pktLen)) {
                    rxMatched = TRUE;
                    break;
                }

                rxIdx = A222RingAdvance(rxIdx, 1u, (USHORT)A222_SELFTEST_RING_BD_NUM);
            }
        }

        if (txDone && rxMatched) {
            *outLatencyUs = A222SelftestElapsedUs(txSubmitTick, KeQueryPerformanceCounter(NULL), perfFreq);
            break;
        }

        if (poll < A222_SELFTEST_RX_FAST_POLLS) {
            KeStallExecutionProcessor(A222_SELFTEST_RX_FAST_STALL_US);
        } else {
            A222SelftestSleepMs(1u);
        }
    }

    if (txDone && rxMatched) {
        status = STATUS_SUCCESS;
    } else if (!txDone) {
        status = STATUS_IO_TIMEOUT;
        A222LogError("Selftest mode 0x%lx: TX BD completion timeout (rxSeen=%lu)\n",
            modeBit, rxFramesSeen);
    } else if (rxFramesSeen == 0u) {
        status = STATUS_IO_TIMEOUT;
        A222LogError("Selftest mode 0x%lx: TX completed but no RX frame received within %u ms\n",
            modeBit, A222_SELFTEST_RX_TIMEOUT_MS);
    } else {
        status = STATUS_DATA_ERROR;
        A222LogError("Selftest mode 0x%lx: received %lu RX frame(s) but payload/header mismatch\n",
            modeBit, rxFramesSeen);
    }

teardown:
    if (tqp0Enabled) {
        A222DisableTqp0Hw(adapter);
    }

    if (modeEnabled) {
        switch (modeBit) {
        case A222_SELFTEST_MODE_APP:
            (VOID)A222SetAppLoopbackLocked(adapter, FALSE);
            break;
        case A222_SELFTEST_MODE_SERDES_SERIAL:
            (VOID)A222SetSerdesLoopbackLocked(adapter, (BYTE)A222_LB_MASK_SERDES_SERIAL, FALSE, NULL);
            break;
        case A222_SELFTEST_MODE_SERDES_PARALLEL:
            (VOID)A222SetSerdesLoopbackLocked(adapter, (BYTE)A222_LB_MASK_SERDES_PARALLEL, FALSE, NULL);
            break;
        case A222_SELFTEST_MODE_PHY:
            (VOID)A222SetCopperPhyLoopbackLocked(adapter, FALSE, phyTouched, phySpeedChanged);
            break;
        default:
            break;
        }
    }

    if (ssuSupported && *ssuModified) {
        (VOID)A222SetSsuLoopbackLocked(adapter, origAllowSsuLpbk);
    }

    if (*outLatencyUs == 0u) {
        *outLatencyUs = A222SelftestElapsedUs(startTick, KeQueryPerformanceCounter(NULL), perfFreq);
    }

    A222SelftestSleepMs(A222_SELFTEST_BETWEEN_MODE_MS);
    return status;
}

/* ============================================================================
 * Public Loopback Self-Test Entrypoint
 * ============================================================================ */

_Use_decl_annotations_
NTSTATUS A222RunLoopbackSelftest(
    A222_ADAPTER *adapter,
    ULONG requestedModeMask,
    A222_SELFTEST_RESULT *result
) {
    NT_ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);

    TraceEntry(
        TraceLoggingPointer(adapter, "Adapter"),
        TraceLoggingHexUInt32(requestedModeMask, "RequestedModeMask")
    );

    if (adapter == NULL || result == NULL) {
        TraceExitResult(STATUS_INVALID_PARAMETER);
        return STATUS_INVALID_PARAMETER;
    }

    RtlZeroMemory(result, sizeof(*result));

    KeWaitForSingleObject(&adapter->MacStateLock, Executive, KernelMode, FALSE, NULL);

    NTSTATUS status = STATUS_SUCCESS;
    BOOLEAN quiesced = FALSE;
    BOOLEAN ssuSupported = FALSE;
    BOOLEAN ssuReadOk = FALSE;
    BOOLEAN ssuModified = FALSE;
    BYTE savedSsuParam = 0u;
    BOOLEAN origAllowSsuLpbk = TRUE;
    BOOLEAN rssTcModified = FALSE;
    BOOLEAN savedRssEnabled = ReadBooleanNoFence(&adapter->RssEnabled) ? TRUE : FALSE;
    BOOLEAN macModeSaved = FALSE;
    ULONG savedMacModeVal = 0u;
    BOOLEAN savedMacEnabled = adapter->MacEnabled;
    BOOLEAN vfVlanSaved = FALSE;
    BYTE savedVfVlanFe = 0u;
    BOOLEAN portVlanSaved = FALSE;
    BYTE savedPortVlanFe = 0u;
    BOOLEAN phyBmcrSaved = FALSE;
    USHORT savedPhyBmcr = 0u;
    BOOLEAN phyTouched = FALSE;
    BOOLEAN phySpeedChanged = FALSE;
    BOOLEAN tqp0WasStarted = FALSE;
    BOOLEAN savedRingEnabled[A222_MAX_QUEUES] = { FALSE };
    USHORT activeTqps = 0u;
    BOOLEAN needDeviceRestart = FALSE;
    A222_SELFTEST_DMA_CTX dmaCtx;
    RtlZeroMemory(&dmaCtx, sizeof(dmaCtx));

    if (!A222SelftestIsAdapterReadyLocked(adapter) ||
        adapter->TQPNum == 0u ||
        adapter->DmaEnabler == NULL) {
        status = STATUS_DEVICE_NOT_READY;
        goto unlock;
    }

    ULONG supportedMask = A222SelftestSupportedModes(
        adapter->Config.MediaType,
        adapter->SupportCopperPhy ? 1u : 0u
    );

    ULONG effectiveReqMask = (requestedModeMask == A222_SELFTEST_MODE_ALL_MASK)
        ? 0u
        : requestedModeMask;

    if (effectiveReqMask != 0u && (effectiveReqMask & ~supportedMask) != 0u) {
        status = STATUS_NOT_SUPPORTED;
        goto unlock;
    }

    ULONG runMask = (effectiveReqMask != 0u) ? effectiveReqMask : supportedMask;
    for (ULONG idx = 0u; idx < A222_SELFTEST_MODE_COUNT; idx++) {
        ULONG modeBit = (1u << idx);
        if ((runMask & modeBit) == 0u) {
            result->SkippedMask |= modeBit;
            result->Status[idx] = ((supportedMask & modeBit) == 0u)
                ? STATUS_NOT_SUPPORTED
                : STATUS_SUCCESS;
        }
    }

    // Allocate isolated temporary DMA common buffer BEFORE disrupting live rings.
    status = A222AllocSelftestDma(adapter, &dmaCtx);
    if (!NT_SUCCESS(status)) {
        goto unlock;
    }

    // -------- Phase 1: Quiesce data vectors, active TQPs, MAC, VLAN filter, and save state --------

    // Fence live NetAdapterCx TX/RX queue Advance & SetNotificationEnabled BEFORE
    // masking data vectors and flushing DPCs.
    InterlockedExchange(&adapter->SelftestActive, 1);

    for (ULONG vecId = 1u; vecId < adapter->ActiveInterruptCount; vecId++) {
        A222SetDataVectorMask(adapter, vecId, FALSE);
    }
    KeFlushQueuedDpcs();

    // Deterministically drain any in-flight EvtTxQueueAdvance / EvtRxQueueAdvance
    // on every TQP before touching hardware ring registers.
    if (adapter->TQPs != NULL) {
        BOOLEAN allDrained = FALSE;
        for (ULONG waitMs = 0u; waitMs <= A222_SELFTEST_POLL_DRAIN_MS; waitMs++) {
            allDrained = TRUE;
            for (USHORT q = 0u; q < adapter->TQPNum && q < A222_TQP_MAX_SIZE_DEV_V2; q++) {
                if (InterlockedCompareExchange(&adapter->TQPs[q].PollInFlight, 0, 0) != 0) {
                    allDrained = FALSE;
                    break;
                }
            }
            if (allDrained) {
                break;
            }
            A222SelftestSleepMs(1u);
        }

        if (!allDrained) {
            A222LogError("Selftest aborted: TX/RX poll loops did not drain within %u ms\n",
                A222_SELFTEST_POLL_DRAIN_MS);
            InterlockedExchange(&adapter->SelftestActive, 0);
            for (ULONG vecId = 1u; vecId < adapter->ActiveInterruptCount; vecId++) {
                A222SetDataVectorMask(adapter, vecId, TRUE);
            }
            status = STATUS_DEVICE_BUSY;
            goto unlock;
        }
    }

    activeTqps = adapter->ActiveQueueCount;
    if (activeTqps == 0u) {
        activeTqps = 1u;
    }
    if (activeTqps > adapter->TQPNum) {
        activeTqps = adapter->TQPNum;
    }
    if (activeTqps > A222_MAX_QUEUES) {
        activeTqps = A222_MAX_QUEUES;
    }

    if (adapter->TQPs != NULL) {
        for (USHORT q = 0u; q < activeTqps && q < A222_TQP_MAX_SIZE_DEV_V2; q++) {
            A222TQP *tqp = &adapter->TQPs[q];
            ULONG tqpOff = A222SelftestTqpOffset(q);
            KIRQL oldIrql;

            KeAcquireSpinLock(&tqp->Lock, &oldIrql);
            savedRingEnabled[q] = tqp->RingEnabled;
            if (q == 0u && (tqp->TxStarted || tqp->RxStarted || tqp->RingEnabled)) {
                tqp0WasStarted = TRUE;
            }
            ULONG en = A222ReadReg(adapter, tqpOff + A222_RING_EN_REG);
            if ((en & 1u) != 0u) {
                A222WriteReg(adapter, tqpOff + A222_RING_EN_REG, en & ~1u);
                (VOID)A222ReadReg(adapter, tqpOff + A222_RING_EN_REG);
            }
            tqp->RingEnabled = FALSE;
            KeReleaseSpinLock(&tqp->Lock, oldIrql);

            (VOID)SetTQPComEnableSync(adapter, q, FALSE);
        }
    }
    quiesced = TRUE;

    // Force RSS TC0 size = 1 (offset 0) so untagged ARP 0x0806 loopback frames
    // always steer to TQP 0 regardless of RssIndirTable[0].
    if (savedRssEnabled || adapter->TQPNum > 1u) {
        if (NT_SUCCESS(A222SetRssTc0ModeLocked(adapter, 1u))) {
            rssTcModified = TRUE;
        }
    }

    // Save raw 0x0301 MAC mode and disable MAC before loopback tests.
    if (NT_SUCCESS(A222ReadMacModeRawLocked(adapter, &savedMacModeVal))) {
        macModeSaved = TRUE;
    }
    (VOID)A222SetMacMode(adapter, FALSE);

    // Save and disable VF & PORT RX VLAN filters during self-test.
    if (NT_SUCCESS(A222ReadVlanFilterCtrlLocked(adapter, A222_VLAN_FILTER_TYPE_VF, &savedVfVlanFe))) {
        vfVlanSaved = TRUE;
        BYTE newFe = (BYTE)(savedVfVlanFe & (BYTE)(0xFFu ^ A222_VLAN_FILTER_FE_EGRESS));
        if (newFe != savedVfVlanFe) {
            (VOID)A222WriteVlanFilterCtrlLocked(adapter, A222_VLAN_FILTER_TYPE_VF, newFe);
        }
    }
    if (NT_SUCCESS(A222ReadVlanFilterCtrlLocked(adapter, A222_VLAN_FILTER_TYPE_PORT, &savedPortVlanFe))) {
        portVlanSaved = TRUE;
        BYTE newFe = (BYTE)(savedPortVlanFe & (BYTE)(0xFFu ^ A222_VLAN_FILTER_FE_INGRESS));
        if (newFe != savedPortVlanFe) {
            (VOID)A222WriteVlanFilterCtrlLocked(adapter, A222_VLAN_FILTER_TYPE_PORT, newFe);
        }
    }

    // Probe SSU 0x1033 support and save initial switch param.
    if (NT_SUCCESS(A222ReadSsuSwitchParamLocked(adapter, &savedSsuParam, &ssuSupported)) &&
        ssuSupported) {
        ssuReadOk = TRUE;
    }
    origAllowSsuLpbk = ssuReadOk
        ? (((savedSsuParam & A222_SWITCH_ALW_LPBK_BIT) != 0u) ? TRUE : FALSE)
        : TRUE;

    // Save Copper MDIO PHY BMCR if copper PHY is present.
    if (adapter->SupportCopperPhy && adapter->PhyAddress < A222_MDIO_MAX_PHY_ADDR) {
        if (NT_SUCCESS(MDIOReadSync(adapter, adapter->PhyAddress, A222_PHY_REG_BMCR, &savedPhyBmcr))) {
            phyBmcrSaved = TRUE;
        }
    }

    // -------- Phase 2: Execute each requested loopback mode on isolated TQP 0 --------

    for (ULONG idx = 0u; idx < A222_SELFTEST_MODE_COUNT; idx++) {
        ULONG modeBit = (1u << idx);
        if ((runMask & modeBit) == 0u) {
            continue;
        }

        result->TestedMask |= modeBit;
        ULONG latencyUs = 0u;
        NTSTATUS modeStatus = A222RunSingleLoopbackModeLocked(
            adapter,
            &dmaCtx,
            modeBit,
            ssuSupported,
            origAllowSsuLpbk,
            &ssuModified,
            &phyTouched,
            &phySpeedChanged,
            &latencyUs
        );

        result->Status[idx] = modeStatus;
        result->LatencyUs[idx] = latencyUs;
        if (NT_SUCCESS(modeStatus)) {
            result->PassedMask |= modeBit;
        } else {
            result->FailedMask |= modeBit;
        }

        A222LogInfo(
            "Loopback selftest mode=0x%lx: %s (status=0x%08lx latency=%lu us)\n",
            modeBit,
            NT_SUCCESS(modeStatus) ? "PASS" : "FAIL",
            modeStatus,
            latencyUs
        );
    }

    status = STATUS_SUCCESS;

    // -------- Phase 3: Unconditional hardware & ring restore --------

    // 1. Restore SSU 0x1033 loopback bit to its saved state.
    if (ssuSupported && ssuModified) {
        (VOID)A222SetSsuLoopbackLocked(adapter, origAllowSsuLpbk);
    }

    // 2. Always restore Copper PHY BMCR and MAC speed if touched.
    if (phyBmcrSaved && phyTouched) {
        USHORT restoreBmcr = A222PatchBmcrLoopback(savedPhyBmcr, 0u);
        if ((restoreBmcr & A222_BMCR_ANENABLE) != 0u) {
            restoreBmcr |= A222_BMCR_ANRESTART;
        }
        (VOID)MDIOWriteSync(adapter, adapter->PhyAddress, A222_PHY_REG_BMCR, restoreBmcr);
    }
    if (phySpeedChanged) {
        BYTE restoreFw = A222MbpsToFwSpeed(adapter->CurrentSpeedMbps);
        if (restoreFw == 0xFFu) {
            restoreFw = A222_FW_SPEED_1G;
        }
        (VOID)A222SetSpeedDupRawLocked(adapter, restoreFw, adapter->FullDuplex);
    }

    // 3. Always restore VLAN filter control (0x1100 VF + PORT) and RSS TC0 mode (0x0D08).
    if (vfVlanSaved) {
        (VOID)A222WriteVlanFilterCtrlLocked(adapter, A222_VLAN_FILTER_TYPE_VF, savedVfVlanFe);
    }
    if (portVlanSaved) {
        (VOID)A222WriteVlanFilterCtrlLocked(adapter, A222_VLAN_FILTER_TYPE_PORT, savedPortVlanFe);
    }
    if (rssTcModified) {
        USHORT restoreTcSize = (savedRssEnabled && adapter->ActiveQueueCount > 1u)
            ? adapter->ActiveQueueCount
            : 1u;
        (VOID)A222SetRssTc0ModeLocked(adapter, restoreTcSize);
    }

    // 4. Always ensure APP loopback bit is cleared and restore MAC mode (0x0301).
    if (macModeSaved) {
        ULONG restoreMacMode = savedMacModeVal & ~A222_MAC_APP_LP_BIT;
        if (NT_SUCCESS(A222WriteMacModeRawLocked(adapter, restoreMacMode))) {
            adapter->MacEnabled = savedMacEnabled;
        }
    } else {
        (VOID)A222SetMacMode(adapter, savedMacEnabled);
    }

    // 5. Reset TQP 0 and restore original ring registers BEFORE freeing temporary DMA buffer.
    if (quiesced) {
        A222DisableTqp0Hw(adapter);
        (VOID)ResetTQPCompleteSync(adapter, 0u);

        if (adapter->TQPs != NULL) {
            A222TQP *tqp0 = &adapter->TQPs[0];
            ULONG tqp0Off = A222SelftestTqpOffset(0u);
            if (tqp0->TxDescAddr.QuadPart != 0 && tqp0->TxDescCount >= 72u) {
                A222WriteReg(adapter, tqp0Off + A222_TQP_TX_RING_BASEADDR_REG_L, tqp0->TxDescAddr.LowPart);
                A222WriteReg(adapter, tqp0Off + A222_TQP_TX_RING_BASEADDR_REG_H, (ULONG)tqp0->TxDescAddr.HighPart);
                A222WriteReg(adapter, tqp0Off + A222_TQP_TX_RING_BD_NUM_REG, (ULONG)(tqp0->TxDescCount / 8u - 1u));
                A222WriteReg(adapter, tqp0Off + A222_TQP_TX_RING_TC_REG, 0u);
            }
            if (tqp0->RxDescAddr.QuadPart != 0 && tqp0->RxDescCount >= 72u) {
                A222WriteReg(adapter, tqp0Off + A222_TQP_RX_RING_BASEADDR_REG_L, tqp0->RxDescAddr.LowPart);
                A222WriteReg(adapter, tqp0Off + A222_TQP_RX_RING_BASEADDR_REG_H, (ULONG)tqp0->RxDescAddr.HighPart);
                A222WriteReg(adapter, tqp0Off + A222_TQP_RX_RING_BD_NUM_REG, (ULONG)(tqp0->RxDescCount / 8u - 1u));
                A222WriteReg(adapter, tqp0Off + A222_TQP_RX_RING_BD_LEN_REG, adapter->RxBdLenType);
            }
        }
    }

    A222FreeSelftestDma(&dmaCtx);

    if (quiesced) {
        if (tqp0WasStarted) {
            // TQP 0 underwent 0x0B22 reset (HW TX/RX HEAD/TAIL == 0) while live
            // NetAdapterCx TX/RX queue contexts hold opaque SW ring indices.
            // Keep SelftestActive = 1 while requesting a clean PnP restart so
            // ReleaseHardware resets it cleanly after all queues stop.
            needDeviceRestart = TRUE;
        } else {
            if (adapter->TQPs != NULL) {
                for (USHORT q = 1u; q < activeTqps && q < A222_TQP_MAX_SIZE_DEV_V2; q++) {
                    if (!savedRingEnabled[q]) {
                        continue;
                    }

                    A222TQP *tqp = &adapter->TQPs[q];
                    ULONG tqpOff = A222SelftestTqpOffset(q);
                    KIRQL oldIrql;

                    (VOID)SetTQPComEnableSync(adapter, q, TRUE);
                    KeAcquireSpinLock(&tqp->Lock, &oldIrql);
                    ULONG en = A222ReadReg(adapter, tqpOff + A222_RING_EN_REG);
                    A222WriteReg(adapter, tqpOff + A222_RING_EN_REG, en | 1u);
                    tqp->RingEnabled = TRUE;
                    if (tqp->DeferredTxDoorbell > 0u) {
                        A222WriteReg(adapter, tqpOff + A222_TQP_TX_RING_TAIL_REG, tqp->DeferredTxDoorbell);
                        tqp->DeferredTxDoorbell = 0u;
                    }
                    KeReleaseSpinLock(&tqp->Lock, oldIrql);
                }
            }

            // Clear SelftestActive after queues are restored, then re-unmask data vectors.
            InterlockedExchange(&adapter->SelftestActive, 0);

            if (adapter->TQPs != NULL) {
                for (USHORT q = 1u; q < activeTqps && q < A222_TQP_MAX_SIZE_DEV_V2; q++) {
                    if (savedRingEnabled[q]) {
                        A222SetDataVectorMask(adapter, (ULONG)q + 1u, TRUE);
                    }
                }
            }
        }
    }

unlock:
    A222FreeSelftestDma(&dmaCtx);
    KeReleaseMutex(&adapter->MacStateLock, FALSE);

    if (needDeviceRestart && adapter->WdfDevice != NULL) {
        A222LogInfo("Loopback selftest completed on active queues; requesting clean adapter restart\n");
        WdfDeviceSetFailed(adapter->WdfDevice, WdfDeviceFailedAttemptRestart);
    }

    TraceExitResult(status);
    return status;
}
