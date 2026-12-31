// SPDX-License-Identifier: AGPL-3.0-or-later

#include "precomp.h"

#include "adapter.h"
#include "a222_magics.h"
#include "command.h"
#include "ras.h"
#include "trace.h"

#define A222_RAS_POOL_TAG            'saR2'
#define A222_RAS_CMD_RET_NO_AUTH     1u
#define A222_RAS_CMD_TIMEOUT_US      5000u
#define A222_RAS_BULK_TIMEOUT_MS     30u
#define A222_RAS_LOG_BATCH_MAX       32u

C_ASSERT(sizeof(A222CmdDesc) == sizeof(A222ProtoCmdDesc));

static BOOLEAN A222RasIsCsqAvailable(
    _In_ A222_ADAPTER *adapter
) {
    if (adapter == NULL || adapter->ConfRegBase == NULL || adapter->CSQ.queue == NULL) {
        return FALSE;
    }
    return (InterlockedCompareExchange(&adapter->CSQ.disabled, 0, 0) == 0)
        ? TRUE
        : FALSE;
}

static VOID A222RasInitDesc(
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

/* Send a module error enable/disable command, tolerating NOT_SUPPORTED (2) and
 * NO_AUTH (1) on older IMP firmware or non-main PFs. */
static NTSTATUS A222RasSendConfigCmd(
    _In_ A222_ADAPTER *adapter,
    _Inout_updates_(descCount) A222CmdDesc *descs,
    _In_ USHORT descCount,
    _In_ PCSTR tag,
    _Out_opt_ BOOLEAN *applied
) {
    if (applied != NULL) {
        *applied = FALSE;
    }

    USHORT fwRet = 0u;
    NTSTATUS status = ExecuteCommandsSyncEx(
        adapter,
        &adapter->CSQ,
        descs,
        descCount,
        A222_RAS_CMD_TIMEOUT_US,
        TRUE,
        &fwRet
    );

    if (fwRet == A222_CMD_RET_NOT_SUPPORTED || fwRet == A222_RAS_CMD_RET_NO_AUTH) {
        A222LogInfo(
            "RAS config %s (opcode=0x%04x) skipped by IMP (fwRet=%u)\n",
            tag,
            descs[0].opcode,
            fwRet
        );
        return STATUS_SUCCESS;
    }

    if (status == STATUS_DEVICE_PROTOCOL_ERROR) {
        A222LogError(
            "RAS config %s (opcode=0x%04x) rejected by IMP (fwRet=%u); continuing best-effort\n",
            tag,
            descs[0].opcode,
            fwRet
        );
        TraceError(
            TraceLoggingPointer(adapter, "Adapter"),
            TraceLoggingString(tag, "RasModule"),
            TraceLoggingHexUInt16(descs[0].opcode, "Opcode"),
            TraceLoggingUInt16(fwRet, "FirmwareRet"),
            TraceLoggingNTStatus(status, "Status")
        );
        return STATUS_SUCCESS;
    }

    if (!NT_SUCCESS(status)) {
        A222LogError(
            "RAS config %s (opcode=0x%04x) failed: status=0x%08lx fwRet=%u\n",
            tag,
            descs[0].opcode,
            status,
            fwRet
        );
        TraceError(
            TraceLoggingPointer(adapter, "Adapter"),
            TraceLoggingString(tag, "RasModule"),
            TraceLoggingHexUInt16(descs[0].opcode, "Opcode"),
            TraceLoggingUInt16(fwRet, "FirmwareRet"),
            TraceLoggingNTStatus(status, "Status")
        );
        return status;
    }

    if (applied != NULL) {
        *applied = TRUE;
    }
    return STATUS_SUCCESS;
}

static VOID A222RasConfigAllMsixMmio(
    _In_ A222_ADAPTER *adapter,
    _In_ BOOLEAN enable
) {
    ULONG val = A222ReadReg(adapter, A222_PF_OTHER_INT_REG);
    if (enable) {
        val |= A222_PF_OTHER_ALL_MSIX_ERR_BIT;
    } else {
        val &= ~A222_PF_OTHER_ALL_MSIX_ERR_BIT;
    }
    A222WriteReg(adapter, A222_PF_OTHER_INT_REG, val);
    (VOID)A222ReadReg(adapter, A222_PF_OTHER_INT_REG);
}

static NTSTATUS A222RasQueryBdNums(
    _In_ A222_ADAPTER *adapter,
    _In_ BOOLEAN isRas,
    _Out_ USHORT *outMpfBdNum,
    _Out_ USHORT *outPfBdNum
) {
    *outMpfBdNum = 0u;
    *outPfBdNum = 0u;

    USHORT opcode = isRas ? A222_OPC_QUERY_RAS_INT_STS_BD_NUM : A222_OPC_QUERY_MSIX_INT_STS_BD_NUM;
    ULONG minMpf = isRas ? A222_RAS_MPF_MIN_BD_NUM : A222_MSIX_MPF_MIN_BD_NUM;
    ULONG minPf = isRas ? A222_RAS_PF_MIN_BD_NUM : A222_MSIX_PF_MIN_BD_NUM;

    A222CmdDesc desc;
    A222RasInitDesc(&desc, opcode, TRUE);

    USHORT fwRet = 0u;
    NTSTATUS status = ExecuteCommandsSyncEx(
        adapter,
        &adapter->CSQ,
        &desc,
        1u,
        A222_RAS_CMD_TIMEOUT_US,
        TRUE,
        &fwRet
    );
    if (fwRet == A222_CMD_RET_NOT_SUPPORTED || fwRet == A222_RAS_CMD_RET_NO_AUTH) {
        A222LogInfo(
            "RAS %s BD num query (0x%04x) unsupported by IMP (fwRet=%u)\n",
            isRas ? "RAS" : "MSIX",
            opcode,
            fwRet
        );
        return STATUS_NOT_SUPPORTED;
    }
    if (!NT_SUCCESS(status)) {
        A222LogError(
            "RAS %s BD num query (0x%04x) failed: 0x%08lx\n",
            isRas ? "RAS" : "MSIX",
            opcode,
            status
        );
        return status;
    }

    ULONG mpfBd = A222RasClampBdNum(desc.data[0], minMpf, A222_RAS_MAX_BD_NUM);
    ULONG pfBd = A222RasClampBdNum(desc.data[1], minPf, A222_RAS_MAX_BD_NUM);
    if (pfBd == 0u || (adapter->IsMainPf && mpfBd == 0u)) {
        A222LogError(
            "RAS %s BD num invalid: rawMpf=%lu rawPf=%lu isMainPf=%u (min %lu/%lu)\n",
            isRas ? "RAS" : "MSIX",
            desc.data[0],
            desc.data[1],
            adapter->IsMainPf ? 1u : 0u,
            minMpf,
            minPf
        );
        return STATUS_DATA_ERROR;
    }

    *outMpfBdNum = adapter->IsMainPf ? (USHORT)mpfBd : 0u;
    *outPfBdNum = (USHORT)pfBd;
    return STATUS_SUCCESS;
}

static NTSTATUS A222RasConfigCommonErr(
    _In_ A222_ADAPTER *adapter,
    _In_ BOOLEAN enable,
    _Out_ BOOLEAN *applied
) {
    *applied = FALSE;
    if (!adapter->IsMainPf) {
        return STATUS_SUCCESS;
    }

    A222CmdDesc descs[2];
    A222RasInitDesc(&descs[0], A222_OPC_COMMON_ECC_INT_CFG, FALSE);
    descs[0].flags |= A222_CMD_FLAG_NEXT;
    A222RasInitDesc(&descs[1], A222_OPC_COMMON_ECC_INT_CFG, FALSE);

    if (enable) {
        descs[0].data[0] = A222_IMP_TCM_ECC_INT_EN;
        descs[0].data[2] = A222_CMDQ_NIC_ECC_INT_EN | A222_CMDQ_ROCEE_ECC_INT_EN;
        descs[0].data[3] = A222_IMP_RD_POISON_INT_EN;
        descs[0].data[4] = A222_TQP_ECC_INT_EN | A222_MSIX_SRAM_ECC_INT_EN;
        descs[0].data[5] = A222_IMP_ITCM4_ECC_INT_EN;
    }

    descs[1].data[0] = A222_IMP_TCM_ECC_INT_EN;
    descs[1].data[2] = A222_CMDQ_NIC_ECC_INT_EN | A222_CMDQ_ROCEE_ECC_INT_EN;
    descs[1].data[3] = A222_IMP_RD_POISON_INT_EN;
    descs[1].data[4] = A222_TQP_ECC_INT_EN | A222_MSIX_SRAM_ECC_INT_EN;
    descs[1].data[5] = A222_IMP_ITCM4_ECC_INT_EN;

    return A222RasSendConfigCmd(adapter, descs, 2u, "COMMON", applied);
}

static NTSTATUS A222RasConfigIguEguErr(
    _In_ A222_ADAPTER *adapter,
    _In_ BOOLEAN enable,
    _Out_ BOOLEAN *applied
) {
    *applied = FALSE;
    BOOLEAN stepApplied = FALSE;
    NTSTATUS status = STATUS_SUCCESS;
    A222CmdDesc desc;

    if (adapter->IsMainPf) {
        A222RasInitDesc(&desc, A222_OPC_IGU_COMMON_INT_EN, FALSE);
        desc.data[0] = A222_IGU_ERR_INT_TYPE | (enable ? A222_IGU_ERR_INT_EN : 0u);
        desc.data[1] = A222_IGU_ERR_INT_EN_MASK;

        status = A222RasSendConfigCmd(adapter, &desc, 1u, "IGU_COMMON", &stepApplied);
        if (!NT_SUCCESS(status)) {
            return status;
        }
        if (stepApplied) {
            *applied = TRUE;
        }
    }

    A222RasInitDesc(&desc, A222_OPC_IGU_EGU_TNL_INT_EN, FALSE);
    desc.data[0] = enable ? A222_IGU_TNL_ERR_INT_EN : 0u;
    desc.data[1] = A222_IGU_TNL_ERR_INT_EN_MASK;

    status = A222RasSendConfigCmd(adapter, &desc, 1u, "IGU_EGU_TNL", &stepApplied);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    if (stepApplied) {
        *applied = TRUE;
    }

    if (adapter->IsMainPf && adapter->HardwareRevision >= A222_HARDWARE_REV2) {
        A222RasInitDesc(&desc, A222_OPC_NCSI_INT_EN, FALSE);
        desc.data[0] = enable ? A222_NCSI_ERR_INT_EN : 0u;
        status = A222RasSendConfigCmd(adapter, &desc, 1u, "NCSI", &stepApplied);
        if (!NT_SUCCESS(status)) {
            return status;
        }
        if (stepApplied) {
            *applied = TRUE;
        }
    }

    return STATUS_SUCCESS;
}

static NTSTATUS A222RasConfigPppErr(
    _In_ A222_ADAPTER *adapter,
    _In_ BOOLEAN enable,
    _Out_ BOOLEAN *applied
) {
    *applied = FALSE;
    BOOLEAN stepApplied = FALSE;

    A222CmdDesc descs[2];
    A222RasInitDesc(&descs[0], A222_OPC_PPP_CMD0_INT_CMD, FALSE);
    descs[0].flags |= A222_CMD_FLAG_NEXT;
    A222RasInitDesc(&descs[1], A222_OPC_PPP_CMD0_INT_CMD, FALSE);

    if (enable) {
        if (adapter->IsMainPf) {
            descs[0].data[0] = A222_PPP_MPF_ECC_INT0_EN;
            descs[0].data[1] = A222_PPP_MPF_ECC_INT1_EN;
        }
        descs[0].data[4] = A222_PPP_PF_ERR_INT_EN;
    }
    if (adapter->IsMainPf) {
        descs[1].data[0] = A222_PPP_MPF_ECC_INT0_EN;
        descs[1].data[1] = A222_PPP_MPF_ECC_INT1_EN;
    }
    if (adapter->HardwareRevision >= A222_HARDWARE_REV2) {
        descs[1].data[2] = A222_PPP_PF_ERR_INT_EN;
    }

    NTSTATUS status = A222RasSendConfigCmd(adapter, descs, 2u, "PPP_CMD0", &stepApplied);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    if (stepApplied) {
        *applied = TRUE;
    }

    if (!adapter->IsMainPf) {
        return STATUS_SUCCESS;
    }

    A222RasInitDesc(&descs[0], A222_OPC_PPP_CMD1_INT_CMD, FALSE);
    descs[0].flags |= A222_CMD_FLAG_NEXT;
    A222RasInitDesc(&descs[1], A222_OPC_PPP_CMD1_INT_CMD, FALSE);

    if (enable) {
        descs[0].data[0] = A222_PPP_MPF_ECC_INT2_EN;
        descs[0].data[1] = A222_PPP_MPF_ECC_INT3_EN;
    }
    descs[1].data[0] = A222_PPP_MPF_ECC_INT2_EN;
    descs[1].data[1] = A222_PPP_MPF_ECC_INT3_EN;

    status = A222RasSendConfigCmd(adapter, descs, 2u, "PPP_CMD1", &stepApplied);
    if (NT_SUCCESS(status) && stepApplied) {
        *applied = TRUE;
    }
    return status;
}

static NTSTATUS A222RasConfigTmErr(
    _In_ A222_ADAPTER *adapter,
    _In_ BOOLEAN enable,
    _Out_ BOOLEAN *applied
) {
    *applied = FALSE;
    if (!adapter->IsMainPf) {
        return STATUS_SUCCESS;
    }
    BOOLEAN stepApplied = FALSE;

    A222CmdDesc desc;
    A222RasInitDesc(&desc, A222_OPC_TM_SCH_ECC_INT_EN, FALSE);
    desc.data[0] = enable ? A222_TM_SCH_ECC_ERR_INT_EN : 0u;

    NTSTATUS status = A222RasSendConfigCmd(adapter, &desc, 1u, "TM_SCH", &stepApplied);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    if (stepApplied) {
        *applied = TRUE;
    }

    A222RasInitDesc(&desc, A222_OPC_TM_QCN_MEM_INT_CFG, FALSE);
    desc.data[0] = A222_TM_QCN_ERR_INT_TYPE | (enable ? A222_TM_QCN_FIFO_INT_EN : 0u);
    desc.data[1] = enable ? A222_TM_QCN_MEM_ERR_INT_EN : 0u;

    status = A222RasSendConfigCmd(adapter, &desc, 1u, "TM_QCN", &stepApplied);
    if (NT_SUCCESS(status) && stepApplied) {
        *applied = TRUE;
    }
    return status;
}

static NTSTATUS A222RasConfigMacErr(
    _In_ A222_ADAPTER *adapter,
    _In_ BOOLEAN enable,
    _Out_ BOOLEAN *applied
) {
    *applied = FALSE;
    BOOLEAN stepApplied = FALSE;

    A222CmdDesc desc;
    A222RasInitDesc(&desc, A222_OPC_MAC_COMMON_INT_EN, FALSE);
    desc.data[0] = enable ? A222_MAC_COMMON_ERR_INT_EN : 0u;
    desc.data[1] = A222_MAC_COMMON_ERR_INT_EN;

    NTSTATUS status = A222RasSendConfigCmd(adapter, &desc, 1u, "MAC_COMMON", &stepApplied);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    if (stepApplied) {
        *applied = TRUE;
    }

    A222RasInitDesc(&desc, A222_OPC_MAC_TNL_INT_EN, FALSE);
    desc.data[0] = enable ? A222_MAC_TNL_INT_EN_MASK : 0u;
    desc.data[1] = A222_MAC_TNL_INT_EN_MASK;

    status = A222RasSendConfigCmd(adapter, &desc, 1u, "MAC_TNL", &stepApplied);
    if (NT_SUCCESS(status) && stepApplied) {
        *applied = TRUE;
    }
    return status;
}

static NTSTATUS A222RasConfigPpuErr(
    _In_ A222_ADAPTER *adapter,
    _In_ BOOLEAN enable,
    _Out_ BOOLEAN *applied
) {
    *applied = FALSE;
    BOOLEAN stepApplied = FALSE;
    NTSTATUS status = STATUS_SUCCESS;
    A222CmdDesc desc;

    if (adapter->IsMainPf) {
        A222CmdDesc descs[2];
        A222RasInitDesc(&descs[0], A222_OPC_PPU_MPF_ECC_INT_CMD, FALSE);
        descs[0].flags |= A222_CMD_FLAG_NEXT;
        A222RasInitDesc(&descs[1], A222_OPC_PPU_MPF_ECC_INT_CMD, FALSE);

        if (enable) {
            descs[0].data[0] = A222_PPU_MPF_ABNORMAL_INT0_EN;
            descs[0].data[1] = A222_PPU_MPF_ABNORMAL_INT1_EN;
            descs[1].data[3] = A222_PPU_MPF_ABNORMAL_INT3_EN;
            descs[1].data[4] = A222_PPU_MPF_ABNORMAL_INT2_EN;
        }
        descs[1].data[0] = A222_PPU_MPF_ABNORMAL_INT0_EN;
        descs[1].data[1] = A222_PPU_MPF_ABNORMAL_INT1_EN;
        descs[1].data[2] = A222_PPU_MPF_ABNORMAL_INT2_EN;
        descs[1].data[3] |= A222_PPU_MPF_ABNORMAL_INT3_MASK;

        status = A222RasSendConfigCmd(adapter, descs, 2u, "PPU_MPF_ECC", &stepApplied);
        if (!NT_SUCCESS(status)) {
            return status;
        }
        if (stepApplied) {
            *applied = TRUE;
        }

        A222RasInitDesc(&desc, A222_OPC_PPU_MPF_OTHER_INT_CMD, FALSE);
        desc.data[0] = enable ? A222_PPU_MPF_ABNORMAL_INT2_EN2 : 0u;
        desc.data[2] = A222_PPU_MPF_ABNORMAL_INT2_EN2;

        status = A222RasSendConfigCmd(adapter, &desc, 1u, "PPU_MPF_OTHER", &stepApplied);
        if (!NT_SUCCESS(status)) {
            return status;
        }
        if (stepApplied) {
            *applied = TRUE;
        }
    }

    A222RasInitDesc(&desc, A222_OPC_PPU_PF_OTHER_INT_CMD, FALSE);
    desc.data[0] = enable ? A222_PPU_PF_ABNORMAL_INT_EN : 0u;
    desc.data[2] = A222_PPU_PF_ABNORMAL_INT_EN;

    status = A222RasSendConfigCmd(adapter, &desc, 1u, "PPU_PF_OTHER", &stepApplied);
    if (NT_SUCCESS(status) && stepApplied) {
        *applied = TRUE;
    }
    return status;
}

static NTSTATUS A222RasConfigSsuErr(
    _In_ A222_ADAPTER *adapter,
    _In_ BOOLEAN enable,
    _Out_ BOOLEAN *applied
) {
    *applied = FALSE;
    BOOLEAN stepApplied = FALSE;
    NTSTATUS status = STATUS_SUCCESS;
    A222CmdDesc descs[2];

    if (adapter->IsMainPf) {
        A222RasInitDesc(&descs[0], A222_OPC_SSU_ECC_INT_CMD, FALSE);
        descs[0].flags |= A222_CMD_FLAG_NEXT;
        A222RasInitDesc(&descs[1], A222_OPC_SSU_ECC_INT_CMD, FALSE);

        if (enable) {
            descs[0].data[0] = A222_SSU_1BIT_ECC_INT_EN;
            descs[0].data[1] = A222_SSU_MBIT_ECC_INT_EN;
            descs[0].data[4] = A222_SSU_BIT32_ECC_INT_EN;
        }
        descs[1].data[0] = A222_SSU_1BIT_ECC_INT_EN;
        descs[1].data[1] = A222_SSU_MBIT_ECC_INT_EN;
        descs[1].data[2] = A222_SSU_BIT32_ECC_INT_EN;

        status = A222RasSendConfigCmd(adapter, descs, 2u, "SSU_ECC", &stepApplied);
        if (!NT_SUCCESS(status)) {
            return status;
        }
        if (stepApplied) {
            *applied = TRUE;
        }
    }

    A222RasInitDesc(&descs[0], A222_OPC_SSU_COMMON_INT_CMD, FALSE);
    descs[0].flags |= A222_CMD_FLAG_NEXT;
    A222RasInitDesc(&descs[1], A222_OPC_SSU_COMMON_INT_CMD, FALSE);

    if (enable) {
        ULONG comMask = (adapter->HardwareRevision >= A222_HARDWARE_REV2)
            ? A222_SSU_COMMON_INT_EN
            : (A222_SSU_COMMON_INT_EN & ~(1u << 5));
        if (adapter->IsMainPf) {
            descs[0].data[0] = comMask;
        }
        descs[0].data[1] = A222_SSU_PORT_BASED_INT_EN;
        descs[0].data[2] = A222_SSU_FIFO_OVERFLOW_INT_EN;
    }
    descs[1].data[0] = (adapter->IsMainPf ? A222_SSU_COMMON_INT_EN : 0u) |
                       A222_SSU_PORT_BASED_INT_EN_MASK;
    descs[1].data[1] = A222_SSU_FIFO_OVERFLOW_INT_EN;

    status = A222RasSendConfigCmd(adapter, descs, 2u, "SSU_COMMON", &stepApplied);
    if (NT_SUCCESS(status) && stepApplied) {
        *applied = TRUE;
    }
    return status;
}

static NTSTATUS A222RasConfigRoceeErr(
    _In_ A222_ADAPTER *adapter,
    _In_ BOOLEAN enable,
    _Out_ BOOLEAN *applied
) {
    *applied = FALSE;
    if (!adapter->Capabilities.RoCESupport || adapter->HardwareRevision < A222_HARDWARE_REV2) {
        return STATUS_SUCCESS;
    }

    A222CmdDesc desc;
    A222RasInitDesc(&desc, A222_OPC_CONFIG_ROCEE_RAS_INT_EN, FALSE);
    if (enable) {
        desc.data[0] = A222_ROCEE_RAS_NFE_INT_EN;
        desc.data[1] = A222_ROCEE_RAS_CE_INT_EN;
    }
    desc.data[2] = A222_ROCEE_RAS_NFE_INT_EN;
    desc.data[3] = A222_ROCEE_RAS_CE_INT_EN;

    return A222RasSendConfigCmd(adapter, &desc, 1u, "ROCEE_RAS", applied);
}

static VOID A222RasCollectRecentEventsLocked(
    _In_ const A222RasLog *log,
    _In_ uint64_t seqAfter,
    _Out_writes_(cap) A222RasEvent *dst,
    _In_ ULONG cap,
    _Out_ ULONG *outCount
) {
    ULONG collected = 0u;
    uint32_t totalInRing = (log->Count > A222_RAS_LOG_CAPACITY)
        ? A222_RAS_LOG_CAPACITY
        : log->Count;

    for (uint32_t i = 0u; i < totalInRing && collected < cap; i++) {
        const A222RasEvent *evt = A222RasLogGetEvent(log, i);
        if (evt != NULL && evt->Seq > seqAfter) {
            dst[collected++] = *evt;
        }
    }
    *outCount = collected;
}

static VOID A222RasLogEventsPassive(
    _In_ A222_ADAPTER *adapter,
    _In_reads_(count) const A222RasEvent *events,
    _In_ ULONG count
) {
    for (ULONG i = 0u; i < count; i++) {
        const A222RasEvent *evt = &events[i];
        const char *srcName = A222RasSourceName(evt->Source);
        const char *modName = A222RasModuleName(evt->Module);
        const char *regName = A222RasRegName(evt->RegIndex);
        const char *rstName = A222RasResetLevelName(evt->ResetLevel);

        if (evt->ResetLevel == A222_RAS_RESET_NONE) {
            A222LogInfo(
                "HW error [MAC%u #%llu] %s %s %s raw=0x%08x bits=0x%08x reset=%s\n",
                adapter->MACId,
                (unsigned long long)evt->Seq,
                srcName,
                modName,
                regName,
                evt->RawMask,
                evt->BitMask,
                rstName
            );
        } else {
            A222LogError(
                "HW error [MAC%u #%llu] %s %s %s raw=0x%08x bits=0x%08x reset=%s\n",
                adapter->MACId,
                (unsigned long long)evt->Seq,
                srcName,
                modName,
                regName,
                evt->RawMask,
                evt->BitMask,
                rstName
            );
        }

        TraceError(
            TraceLoggingPointer(adapter, "Adapter"),
            TraceLoggingUInt64(evt->Seq, "Seq"),
            TraceLoggingString(srcName, "Source"),
            TraceLoggingString(modName, "Module"),
            TraceLoggingString(regName, "Register"),
            TraceLoggingHexUInt32(evt->RawMask, "RawMask"),
            TraceLoggingHexUInt32(evt->BitMask, "BitMask"),
            TraceLoggingString(rstName, "ResetLevel")
        );
    }
}

static VOID A222RasQueryPpuOver8BdDfx(
    _In_ A222_ADAPTER *adapter
) {
    A222CmdDesc desc;
    A222RasInitDesc(&desc, A222_OPC_PPU_PF_OTHER_INT_DFX, TRUE);

    USHORT fwRet = 0u;
    NTSTATUS status = ExecuteCommandsPassiveSyncEx(
        adapter,
        &adapter->CSQ,
        &desc,
        1u,
        A222_RAS_BULK_TIMEOUT_MS,
        TRUE,
        &fwRet
    );
    if (!NT_SUCCESS(status) || fwRet != 0u) {
        return;
    }

    USHORT qId = (USHORT)(desc.data[0] & 0xFFFFu);
    USHORT vfId = (USHORT)((desc.data[0] >> 16) & 0xFFFFu);
    A222LogError(
        "PPU_PF_ABNORMAL_INT over_8bd_no_fe detail [MAC%u]: vport=%u queueId=%u\n",
        adapter->MACId,
        vfId,
        qId
    );
    TraceError(
        TraceLoggingPointer(adapter, "Adapter"),
        TraceLoggingString("PPU over_8bd_no_fe DFX", "Event"),
        TraceLoggingUInt16(vfId, "VportId"),
        TraceLoggingUInt16(qId, "QueueId")
    );
}

static NTSTATUS A222RasQueryDecodeAndClearBulk(
    _In_ A222_ADAPTER *adapter,
    _Inout_ A222_RAS_STATE *ras,
    _Inout_updates_(bdNum) A222CmdDesc *descs,
    _In_ USHORT bdNum,
    _In_ USHORT opcode,
    _In_ uint64_t now100ns,
    _Inout_ uint8_t *ioResetLevel
) {
    RtlZeroMemory(descs, (SIZE_T)bdNum * sizeof(A222CmdDesc));
    A222RasInitDesc(&descs[0], opcode, TRUE);

    USHORT fwRet = 0u;
    NTSTATUS status = ExecuteCommandsPassiveSyncEx(
        adapter,
        &adapter->CSQ,
        descs,
        bdNum,
        A222_RAS_BULK_TIMEOUT_MS,
        TRUE,
        &fwRet
    );
    if (fwRet == A222_CMD_RET_NOT_SUPPORTED || fwRet == A222_RAS_CMD_RET_NO_AUTH) {
        return STATUS_SUCCESS;
    }
    if (!NT_SUCCESS(status)) {
        A222LogError(
            "RAS bulk query opcode=0x%04x bdNum=%u failed: 0x%08lx fwRet=%u\n",
            opcode,
            bdNum,
            status,
            fwRet
        );
        return status;
    }

    BOOLEAN checkOver8Bd = FALSE;
    if ((opcode == A222_OPC_QUERY_CLEAR_PF_RAS_INT ||
         opcode == A222_OPC_QUERY_CLEAR_PF_MSIX_INT) &&
        bdNum >= A222_RAS_PF_MIN_BD_NUM) {
        uint32_t ppuPfSt = A222RasReadBulkWord((const A222ProtoCmdDesc *)&descs[3], 0u);
        if ((ppuPfSt & A222_RAS_PPU_PF_OVER_8BD_BIT) != 0u) {
            checkOver8Bd = TRUE;
        }
    }

    A222RasEvent batch[A222_RAS_LOG_BATCH_MAX];
    ULONG batchCount = 0u;
    uint8_t decodedLevel = (uint8_t)A222_RAS_RESET_NONE;
    KIRQL oldIrql;

    KeAcquireSpinLock(&ras->Lock, &oldIrql);
    uint64_t seqBefore = ras->Log.TotalEvents;
    switch (opcode) {
    case A222_OPC_QUERY_CLEAR_MPF_RAS_INT:
        decodedLevel = A222RasDecodeMpfRas(
            (const A222ProtoCmdDesc *)descs,
            (uint32_t)bdNum,
            &ras->Log,
            now100ns
        );
        break;
    case A222_OPC_QUERY_CLEAR_PF_RAS_INT:
        decodedLevel = A222RasDecodePfRas(
            (const A222ProtoCmdDesc *)descs,
            (uint32_t)bdNum,
            &ras->Log,
            now100ns
        );
        break;
    case A222_OPC_QUERY_CLEAR_MPF_MSIX_INT:
        decodedLevel = A222RasDecodeMpfMsix(
            (const A222ProtoCmdDesc *)descs,
            (uint32_t)bdNum,
            &ras->Log,
            now100ns
        );
        break;
    case A222_OPC_QUERY_CLEAR_PF_MSIX_INT:
        decodedLevel = A222RasDecodePfMsix(
            (const A222ProtoCmdDesc *)descs,
            (uint32_t)bdNum,
            &ras->Log,
            now100ns
        );
        break;
    default:
        break;
    }
    A222RasCollectRecentEventsLocked(
        &ras->Log,
        seqBefore,
        batch,
        A222_RAS_LOG_BATCH_MAX,
        &batchCount
    );
    KeReleaseSpinLock(&ras->Lock, oldIrql);

    *ioResetLevel = A222RasMergeResetLevel(*ioResetLevel, decodedLevel);
    if (batchCount > 0u) {
        A222RasLogEventsPassive(adapter, batch, batchCount);
    }

    if (checkOver8Bd) {
        A222RasQueryPpuOver8BdDfx(adapter);
    }

    /* Write back exact returned register words with WR cleared (W1C). */
    A222RasPrepareClearDescs((A222ProtoCmdDesc *)descs, (uint32_t)bdNum);
    fwRet = 0u;
    status = ExecuteCommandsPassiveSyncEx(
        adapter,
        &adapter->CSQ,
        descs,
        bdNum,
        A222_RAS_BULK_TIMEOUT_MS,
        TRUE,
        &fwRet
    );
    if (!NT_SUCCESS(status) && fwRet != A222_CMD_RET_NOT_SUPPORTED && fwRet != A222_RAS_CMD_RET_NO_AUTH) {
        A222LogError(
            "RAS bulk clear opcode=0x%04x bdNum=%u failed: 0x%08lx fwRet=%u\n",
            opcode,
            bdNum,
            status,
            fwRet
        );
        return status;
    }

    return STATUS_SUCCESS;
}

static VOID A222RasHandleMacTnlPassive(
    _In_ A222_ADAPTER *adapter,
    _Inout_ A222_RAS_STATE *ras,
    _In_ uint64_t now100ns
) {
    A222CmdDesc desc;
    A222RasInitDesc(&desc, A222_OPC_QUERY_MAC_TNL_INT, TRUE);

    USHORT fwRet = 0u;
    NTSTATUS status = ExecuteCommandsPassiveSyncEx(
        adapter,
        &adapter->CSQ,
        &desc,
        1u,
        A222_RAS_BULK_TIMEOUT_MS,
        TRUE,
        &fwRet
    );
    if (!NT_SUCCESS(status) || fwRet != 0u) {
        return;
    }

    ULONG tnlSts = desc.data[0] & A222_MAC_TNL_INT_EN_MASK;
    if (tnlSts == 0u) {
        return;
    }

    A222RasEvent batch[2];
    ULONG batchCount = 0u;
    KIRQL oldIrql;

    KeAcquireSpinLock(&ras->Lock, &oldIrql);
    uint64_t seqBefore = ras->Log.TotalEvents;
    (VOID)A222RasDecodeMacTnl(tnlSts, &ras->Log, now100ns);
    A222RasCollectRecentEventsLocked(&ras->Log, seqBefore, batch, 2u, &batchCount);
    KeReleaseSpinLock(&ras->Lock, oldIrql);

    if (batchCount > 0u) {
        A222RasLogEventsPassive(adapter, batch, batchCount);
    }

    A222RasInitDesc(&desc, A222_OPC_CLEAR_MAC_TNL_INT, FALSE);
    desc.data[0] = A222_MAC_TNL_INT_CLR_MASK;
    (VOID)ExecuteCommandsPassiveSyncEx(
        adapter,
        &adapter->CSQ,
        &desc,
        1u,
        A222_RAS_BULK_TIMEOUT_MS,
        TRUE,
        NULL
    );
}

static NTSTATUS A222RasHandleRoceePassive(
    _In_ A222_ADAPTER *adapter,
    _Inout_ A222_RAS_STATE *ras,
    _In_ uint64_t now100ns,
    _Inout_ uint8_t *ioResetLevel
) {
    if (!adapter->Capabilities.RoCESupport || adapter->HardwareRevision < A222_HARDWARE_REV2) {
        return STATUS_NOT_SUPPORTED;
    }

    A222CmdDesc desc;
    A222RasInitDesc(&desc, A222_OPC_QUERY_CLEAR_ROCEE_RAS_INT, TRUE);

    USHORT fwRet = 0u;
    NTSTATUS status = ExecuteCommandsPassiveSyncEx(
        adapter,
        &adapter->CSQ,
        &desc,
        1u,
        A222_RAS_BULK_TIMEOUT_MS,
        TRUE,
        &fwRet
    );
    if (!NT_SUCCESS(status)) {
        A222LogError("RAS RoCEE query (0x1581) failed: 0x%08lx fwRet=%u\n", status, fwRet);
        return status;
    }
    if (fwRet != 0u) {
        A222LogError("RAS RoCEE query (0x1581) rejected by IMP (fwRet=%u)\n", fwRet);
        return (fwRet == A222_CMD_RET_NOT_SUPPORTED)
            ? STATUS_NOT_SUPPORTED
            : STATUS_DEVICE_PROTOCOL_ERROR;
    }

    ULONG roceeSts = desc.data[0];
    if (roceeSts != 0u) {
        A222RasEvent batch[4];
        ULONG batchCount = 0u;
        KIRQL oldIrql;

        KeAcquireSpinLock(&ras->Lock, &oldIrql);
        uint64_t seqBefore = ras->Log.TotalEvents;
        uint8_t lvl = A222RasDecodeRoceeRas(roceeSts, &ras->Log, now100ns);
        A222RasCollectRecentEventsLocked(&ras->Log, seqBefore, batch, 4u, &batchCount);
        KeReleaseSpinLock(&ras->Lock, oldIrql);

        *ioResetLevel = A222RasMergeResetLevel(*ioResetLevel, lvl);
        if (batchCount > 0u) {
            A222RasLogEventsPassive(adapter, batch, batchCount);
        }
    }

    A222RasPrepareClearDescs((A222ProtoCmdDesc *)&desc, 1u);
    fwRet = 0u;
    status = ExecuteCommandsPassiveSyncEx(
        adapter,
        &adapter->CSQ,
        &desc,
        1u,
        A222_RAS_BULK_TIMEOUT_MS,
        TRUE,
        &fwRet
    );
    if (!NT_SUCCESS(status)) {
        A222LogError("RAS RoCEE W1C clear (0x1581) failed: 0x%08lx fwRet=%u\n", status, fwRet);
        return status;
    }
    if (fwRet != 0u) {
        A222LogError("RAS RoCEE W1C clear (0x1581) rejected by IMP (fwRet=%u)\n", fwRet);
        return (fwRet == A222_CMD_RET_NOT_SUPPORTED)
            ? STATUS_NOT_SUPPORTED
            : STATUS_DEVICE_PROTOCOL_ERROR;
    }

    return STATUS_SUCCESS;
}

static VOID A222RasClearLatchedBulkBestEffort(
    _In_ A222_ADAPTER *adapter,
    _Inout_updates_(bdNum) A222CmdDesc *descs,
    _In_ USHORT bdNum,
    _In_ USHORT opcode
) {
    RtlZeroMemory(descs, (SIZE_T)bdNum * sizeof(A222CmdDesc));
    A222RasInitDesc(&descs[0], opcode, TRUE);

    USHORT fwRet = 0u;
    NTSTATUS status = ExecuteCommandsPassiveSyncEx(
        adapter,
        &adapter->CSQ,
        descs,
        bdNum,
        A222_RAS_BULK_TIMEOUT_MS,
        TRUE,
        &fwRet
    );
    if (!NT_SUCCESS(status) || fwRet != 0u) {
        return;
    }

    A222RasPrepareClearDescs((A222ProtoCmdDesc *)descs, (uint32_t)bdNum);
    (VOID)ExecuteCommandsPassiveSyncEx(
        adapter,
        &adapter->CSQ,
        descs,
        bdNum,
        A222_RAS_BULK_TIMEOUT_MS,
        TRUE,
        NULL
    );
}

static VOID A222RasClearLatchedErrorsBestEffort(
    _In_ A222_ADAPTER *adapter,
    _In_ BOOLEAN rasSupported,
    _In_ USHORT mpfRasBd,
    _In_ USHORT pfRasBd,
    _In_ BOOLEAN msixSupported,
    _In_ USHORT mpfMsixBd,
    _In_ USHORT pfMsixBd
) {
    if (!A222RasIsCsqAvailable(adapter)) {
        return;
    }

    USHORT maxBd = 0u;
    if (rasSupported) {
        if (adapter->IsMainPf && mpfRasBd > maxBd) maxBd = mpfRasBd;
        if (pfRasBd > maxBd) maxBd = pfRasBd;
    }
    if (msixSupported) {
        if (adapter->IsMainPf && mpfMsixBd > maxBd) maxBd = mpfMsixBd;
        if (pfMsixBd > maxBd) maxBd = pfMsixBd;
    }

    A222CmdDesc *descs = NULL;
    if (maxBd > 0u) {
        descs = (A222CmdDesc *)ExAllocatePool2(
            POOL_FLAG_NON_PAGED,
            (SIZE_T)maxBd * sizeof(A222CmdDesc),
            A222_RAS_POOL_TAG
        );
    }

    if (descs != NULL) {
        if (rasSupported) {
            if (adapter->IsMainPf && mpfRasBd >= A222_RAS_MPF_MIN_BD_NUM) {
                A222RasClearLatchedBulkBestEffort(
                    adapter,
                    descs,
                    mpfRasBd,
                    A222_OPC_QUERY_CLEAR_MPF_RAS_INT
                );
            }
            if (pfRasBd >= A222_RAS_PF_MIN_BD_NUM) {
                A222RasClearLatchedBulkBestEffort(
                    adapter,
                    descs,
                    pfRasBd,
                    A222_OPC_QUERY_CLEAR_PF_RAS_INT
                );
            }
        }

        if (msixSupported) {
            if (adapter->IsMainPf && mpfMsixBd >= A222_MSIX_MPF_MIN_BD_NUM) {
                A222RasClearLatchedBulkBestEffort(
                    adapter,
                    descs,
                    mpfMsixBd,
                    A222_OPC_QUERY_CLEAR_MPF_MSIX_INT
                );
            }
            if (pfMsixBd >= A222_MSIX_PF_MIN_BD_NUM) {
                A222RasClearLatchedBulkBestEffort(
                    adapter,
                    descs,
                    pfMsixBd,
                    A222_OPC_QUERY_CLEAR_PF_MSIX_INT
                );
            }
        }

        ExFreePoolWithTag(descs, A222_RAS_POOL_TAG);
    }

    if (rasSupported &&
        adapter->Capabilities.RoCESupport &&
        adapter->HardwareRevision >= A222_HARDWARE_REV2) {
        A222CmdDesc desc;
        A222RasInitDesc(&desc, A222_OPC_QUERY_CLEAR_ROCEE_RAS_INT, TRUE);
        USHORT fwRet = 0u;
        if (NT_SUCCESS(ExecuteCommandsPassiveSyncEx(
                adapter,
                &adapter->CSQ,
                &desc,
                1u,
                A222_RAS_BULK_TIMEOUT_MS,
                TRUE,
                &fwRet)) &&
            fwRet == 0u) {
            A222RasPrepareClearDescs((A222ProtoCmdDesc *)&desc, 1u);
            (VOID)ExecuteCommandsPassiveSyncEx(
                adapter,
                &adapter->CSQ,
                &desc,
                1u,
                A222_RAS_BULK_TIMEOUT_MS,
                TRUE,
                NULL
            );
        }
    }

    if (msixSupported) {
        A222CmdDesc desc;
        A222RasInitDesc(&desc, A222_OPC_QUERY_MAC_TNL_INT, TRUE);
        USHORT fwRet = 0u;
        if (NT_SUCCESS(ExecuteCommandsPassiveSyncEx(
                adapter,
                &adapter->CSQ,
                &desc,
                1u,
                A222_RAS_BULK_TIMEOUT_MS,
                TRUE,
                &fwRet)) &&
            fwRet == 0u &&
            (desc.data[0] & A222_MAC_TNL_INT_EN_MASK) != 0u) {
            A222RasInitDesc(&desc, A222_OPC_CLEAR_MAC_TNL_INT, FALSE);
            desc.data[0] = A222_MAC_TNL_INT_CLR_MASK;
            (VOID)ExecuteCommandsPassiveSyncEx(
                adapter,
                &adapter->CSQ,
                &desc,
                1u,
                A222_RAS_BULK_TIMEOUT_MS,
                TRUE,
                NULL
            );
        }
    }
}

_Use_decl_annotations_
VOID A222RasInitState(
    A222_RAS_STATE *ras
) {
    if (ras == NULL) {
        return;
    }

    RtlZeroMemory(ras, sizeof(*ras));
    KeInitializeSpinLock(&ras->Lock);
    A222RasLogInit(&ras->Log);
}

_Use_decl_annotations_
NTSTATUS A222RasEnableHwErrors(
    A222_ADAPTER *adapter,
    A222_RAS_STATE *ras
) {
    NT_ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);

    if (adapter == NULL || ras == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    if (!A222RasIsCsqAvailable(adapter)) {
        return STATUS_DEVICE_NOT_READY;
    }

    adapter->RasStickyRetryCount = 0u;

    USHORT mpfRasBd = 0u;
    USHORT pfRasBd = 0u;
    USHORT mpfMsixBd = 0u;
    USHORT pfMsixBd = 0u;

    NTSTATUS rasBdStatus = A222RasQueryBdNums(adapter, TRUE, &mpfRasBd, &pfRasBd);
    NTSTATUS msixBdStatus = A222RasQueryBdNums(adapter, FALSE, &mpfMsixBd, &pfMsixBd);
    BOOLEAN rasSupported = NT_SUCCESS(rasBdStatus) ? TRUE : FALSE;
    BOOLEAN msixSupported = NT_SUCCESS(msixBdStatus) ? TRUE : FALSE;

    if (!rasSupported && !msixSupported) {
        A222RasConfigAllMsixMmio(adapter, FALSE);

        KIRQL oldIrql;
        KeAcquireSpinLock(&ras->Lock, &oldIrql);
        ras->MpfRasBdNum = 0u;
        ras->PfRasBdNum = 0u;
        ras->MpfMsixBdNum = 0u;
        ras->PfMsixBdNum = 0u;
        ras->Enabled = FALSE;
        KeReleaseSpinLock(&ras->Lock, oldIrql);

        A222LogInfo(
            "RAS/MSIX HW error reporting unavailable on this FW [MAC%u] (ras=0x%08lx msix=0x%08lx); left disabled\n",
            adapter->MACId,
            rasBdStatus,
            msixBdStatus
        );
        return STATUS_SUCCESS;
    }

    // Only arm MSI-X error routing (0x20600 bit 6) when 0x1513 BD query succeeded.
    A222RasConfigAllMsixMmio(adapter, msixSupported);

    // Only enable RAS module error interrupts when 0x1510 BD query succeeded.
    // Best-effort loop: log and continue per module if IMP rejects an opcode.
    ULONG modulesEnabled = 0u;
    if (rasSupported) {
        typedef NTSTATUS (*PFN_A222_RAS_MOD_CFG)(
            _In_ A222_ADAPTER *adapter,
            _In_ BOOLEAN enable,
            _Out_ BOOLEAN *applied
        );
        static const struct {
            PCSTR Name;
            PFN_A222_RAS_MOD_CFG Fn;
        } kModules[] = {
            { "COMMON",  A222RasConfigCommonErr  },
            { "IGU_EGU", A222RasConfigIguEguErr  },
            { "PPP",     A222RasConfigPppErr     },
            { "TM",      A222RasConfigTmErr      },
            { "MAC",     A222RasConfigMacErr     },
            { "PPU",     A222RasConfigPpuErr     },
            { "SSU",     A222RasConfigSsuErr     },
            { "ROCEE",   A222RasConfigRoceeErr   }
        };

        for (ULONG i = 0u; i < RTL_NUMBER_OF(kModules); i++) {
            if (!A222RasIsCsqAvailable(adapter)) {
                A222LogError("RAS enable aborted: CSQ unavailable before module %s\n", kModules[i].Name);
                break;
            }
            BOOLEAN applied = FALSE;
            NTSTATUS modStatus = kModules[i].Fn(adapter, TRUE, &applied);
            if (!NT_SUCCESS(modStatus)) {
                A222LogError(
                    "RAS module %s enable failed (0x%08lx); continuing best-effort\n",
                    kModules[i].Name,
                    modStatus
                );
                continue;
            }
            if (applied) {
                modulesEnabled++;
            }
        }
    }

    // Clear any pre-existing latched RAS/MSI-X errors (best-effort) before Misc
    // vector 0 is unmasked so stale boot-time errors do not trigger an immediate IRQ.
    A222RasClearLatchedErrorsBestEffort(
        adapter,
        rasSupported,
        mpfRasBd,
        pfRasBd,
        msixSupported,
        mpfMsixBd,
        pfMsixBd
    );

    KIRQL oldIrql;
    KeAcquireSpinLock(&ras->Lock, &oldIrql);
    ras->MpfRasBdNum = mpfRasBd;
    ras->PfRasBdNum = pfRasBd;
    ras->MpfMsixBdNum = mpfMsixBd;
    ras->PfMsixBdNum = pfMsixBd;
    ras->Enabled = TRUE;
    KeReleaseSpinLock(&ras->Lock, oldIrql);

    A222LogInfo(
        "RAS/MSIX HW error reporting enabled [MAC%u mainPf=%u]: rasBd=%u/%u msixBd=%u/%u modules=%lu\n",
        adapter->MACId,
        adapter->IsMainPf ? 1u : 0u,
        mpfRasBd,
        pfRasBd,
        mpfMsixBd,
        pfMsixBd,
        modulesEnabled
    );
    TraceInfo(
        TraceLoggingPointer(adapter, "Adapter"),
        TraceLoggingUInt16(mpfRasBd, "MpfRasBdNum"),
        TraceLoggingUInt16(pfRasBd, "PfRasBdNum"),
        TraceLoggingUInt16(mpfMsixBd, "MpfMsixBdNum"),
        TraceLoggingUInt16(pfMsixBd, "PfMsixBdNum"),
        TraceLoggingUInt32(modulesEnabled, "ModulesEnabled")
    );

    return STATUS_SUCCESS;
}

_Use_decl_annotations_
NTSTATUS A222RasDisableHwErrors(
    A222_ADAPTER *adapter,
    A222_RAS_STATE *ras
) {
    NT_ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);

    if (adapter == NULL || ras == NULL) {
        return STATUS_INVALID_PARAMETER;
    }

    KIRQL oldIrql;
    KeAcquireSpinLock(&ras->Lock, &oldIrql);
    ras->Enabled = FALSE;
    KeReleaseSpinLock(&ras->Lock, oldIrql);

    if (adapter->ConfRegBase != NULL) {
        A222RasConfigAllMsixMmio(adapter, FALSE);
    }
    if (!A222RasIsCsqAvailable(adapter)) {
        return STATUS_SUCCESS;
    }

    BOOLEAN applied = FALSE;
    (VOID)A222RasConfigCommonErr(adapter, FALSE, &applied);
    (VOID)A222RasConfigIguEguErr(adapter, FALSE, &applied);
    (VOID)A222RasConfigPppErr(adapter, FALSE, &applied);
    (VOID)A222RasConfigTmErr(adapter, FALSE, &applied);
    (VOID)A222RasConfigMacErr(adapter, FALSE, &applied);
    (VOID)A222RasConfigPpuErr(adapter, FALSE, &applied);
    (VOID)A222RasConfigSsuErr(adapter, FALSE, &applied);
    (VOID)A222RasConfigRoceeErr(adapter, FALSE, &applied);

    return STATUS_SUCCESS;
}

_Use_decl_annotations_
NTSTATUS A222RasHandleInterrupt(
    A222_ADAPTER *adapter,
    A222_RAS_STATE *ras,
    ULONG miscIntSts,
    ULONG rasIntSts,
    UCHAR *outResetLevel
) {
    NT_ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);

    if (outResetLevel != NULL) {
        *outResetLevel = (UCHAR)A222_RAS_RESET_NONE;
    }
    if (adapter == NULL || ras == NULL || outResetLevel == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    if (!A222RasIsCsqAvailable(adapter)) {
        return STATUS_DEVICE_NOT_READY;
    }

    BOOLEAN hasHnsRas = ((rasIntSts & A222_RAS_NFE_MASK) != 0u) ? TRUE : FALSE;
    BOOLEAN hasRoceeRas = ((rasIntSts & A222_RAS_ROCEE_ERR_MASK) != 0u) ? TRUE : FALSE;
    BOOLEAN hasMsixErr = ((miscIntSts & A222_VECTOR0_MSIX_ERR_MASK) != 0u) ? TRUE : FALSE;

    if (!hasHnsRas && !hasRoceeRas && !hasMsixErr) {
        return STATUS_SUCCESS;
    }

    uint64_t now100ns = (uint64_t)KeQueryInterruptTime();
    uint8_t resetLevel = (uint8_t)A222_RAS_RESET_NONE;
    NTSTATUS finalStatus = STATUS_SUCCESS;

    USHORT mpfRasBd = 0u;
    USHORT pfRasBd = 0u;
    USHORT mpfMsixBd = 0u;
    USHORT pfMsixBd = 0u;

    KIRQL oldIrql;
    KeAcquireSpinLock(&ras->Lock, &oldIrql);
    mpfRasBd = ras->MpfRasBdNum;
    pfRasBd = ras->PfRasBdNum;
    mpfMsixBd = ras->MpfMsixBdNum;
    pfMsixBd = ras->PfMsixBdNum;
    KeReleaseSpinLock(&ras->Lock, oldIrql);

    if (hasHnsRas && (pfRasBd == 0u || (adapter->IsMainPf && mpfRasBd == 0u))) {
        if (NT_SUCCESS(A222RasQueryBdNums(adapter, TRUE, &mpfRasBd, &pfRasBd))) {
            KeAcquireSpinLock(&ras->Lock, &oldIrql);
            ras->MpfRasBdNum = mpfRasBd;
            ras->PfRasBdNum = pfRasBd;
            KeReleaseSpinLock(&ras->Lock, oldIrql);
        }
    }
    if (hasMsixErr && (pfMsixBd == 0u || (adapter->IsMainPf && mpfMsixBd == 0u))) {
        if (NT_SUCCESS(A222RasQueryBdNums(adapter, FALSE, &mpfMsixBd, &pfMsixBd))) {
            KeAcquireSpinLock(&ras->Lock, &oldIrql);
            ras->MpfMsixBdNum = mpfMsixBd;
            ras->PfMsixBdNum = pfMsixBd;
            KeReleaseSpinLock(&ras->Lock, oldIrql);
        }
    }

    USHORT maxBd = 0u;
    if (hasHnsRas) {
        if (adapter->IsMainPf && mpfRasBd > maxBd) maxBd = mpfRasBd;
        if (pfRasBd > maxBd) maxBd = pfRasBd;
    }
    if (hasMsixErr) {
        if (adapter->IsMainPf && mpfMsixBd > maxBd) maxBd = mpfMsixBd;
        if (pfMsixBd > maxBd) maxBd = pfMsixBd;
    }

    A222CmdDesc *descs = NULL;
    if (maxBd > 0u) {
        descs = (A222CmdDesc *)ExAllocatePool2(
            POOL_FLAG_NON_PAGED,
            (SIZE_T)maxBd * sizeof(A222CmdDesc),
            A222_RAS_POOL_TAG
        );
        if (descs == NULL) {
            A222LogError("RAS failed to allocate %u descriptors\n", maxBd);
            return STATUS_INSUFFICIENT_RESOURCES;
        }
    }

    if (hasHnsRas) {
        BOOLEAN handledAnyRas = FALSE;
        if (descs != NULL) {
            if (adapter->IsMainPf && mpfRasBd >= A222_RAS_MPF_MIN_BD_NUM) {
                handledAnyRas = TRUE;
                NTSTATUS st = A222RasQueryDecodeAndClearBulk(
                    adapter,
                    ras,
                    descs,
                    mpfRasBd,
                    A222_OPC_QUERY_CLEAR_MPF_RAS_INT,
                    now100ns,
                    &resetLevel
                );
                if (!NT_SUCCESS(st)) {
                    finalStatus = st;
                }
            }
            if (pfRasBd >= A222_RAS_PF_MIN_BD_NUM) {
                handledAnyRas = TRUE;
                NTSTATUS st = A222RasQueryDecodeAndClearBulk(
                    adapter,
                    ras,
                    descs,
                    pfRasBd,
                    A222_OPC_QUERY_CLEAR_PF_RAS_INT,
                    now100ns,
                    &resetLevel
                );
                if (!NT_SUCCESS(st)) {
                    finalStatus = st;
                }
            }
        }
        if (!handledAnyRas) {
            finalStatus = STATUS_NOT_SUPPORTED;
        }
    }

    if (hasRoceeRas) {
        NTSTATUS st = A222RasHandleRoceePassive(adapter, ras, now100ns, &resetLevel);
        if (!NT_SUCCESS(st)) {
            finalStatus = st;
        }
    }

    if (hasMsixErr) {
        BOOLEAN handledAnyMsix = FALSE;
        if (descs != NULL) {
            if (adapter->IsMainPf && mpfMsixBd >= A222_MSIX_MPF_MIN_BD_NUM) {
                handledAnyMsix = TRUE;
                NTSTATUS st = A222RasQueryDecodeAndClearBulk(
                    adapter,
                    ras,
                    descs,
                    mpfMsixBd,
                    A222_OPC_QUERY_CLEAR_MPF_MSIX_INT,
                    now100ns,
                    &resetLevel
                );
                if (!NT_SUCCESS(st)) {
                    finalStatus = st;
                }
            }
            if (pfMsixBd >= A222_MSIX_PF_MIN_BD_NUM) {
                handledAnyMsix = TRUE;
                NTSTATUS st = A222RasQueryDecodeAndClearBulk(
                    adapter,
                    ras,
                    descs,
                    pfMsixBd,
                    A222_OPC_QUERY_CLEAR_PF_MSIX_INT,
                    now100ns,
                    &resetLevel
                );
                if (!NT_SUCCESS(st)) {
                    finalStatus = st;
                }
            }
        }
        if (!handledAnyMsix) {
            finalStatus = STATUS_NOT_SUPPORTED;
        }
        A222RasHandleMacTnlPassive(adapter, ras, now100ns);
    }

    if (descs != NULL) {
        ExFreePoolWithTag(descs, A222_RAS_POOL_TAG);
    }

    *outResetLevel = (UCHAR)resetLevel;
    return finalStatus;
}

_Use_decl_annotations_
NTSTATUS A222RasTriggerGlobalReset(
    A222_ADAPTER *adapter
) {
    NT_ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);

    if (adapter == NULL || adapter->ConfRegBase == NULL) {
        return STATUS_INVALID_DEVICE_STATE;
    }

    A222LogError(
        "Triggering HNS3 global reset via 0x%x after fatal RAS/MSIX error [MAC%u]\n",
        A222_GLOBAL_RESET_REG,
        adapter->MACId
    );
    TraceError(
        TraceLoggingPointer(adapter, "Adapter"),
        TraceLoggingString("Triggering global reset for fatal HW error", "Event")
    );

    ULONG val = A222ReadReg(adapter, A222_GLOBAL_RESET_REG);
    val |= A222_GLOBAL_RESET_BIT;
    A222WriteReg(adapter, A222_GLOBAL_RESET_REG, val);
    (VOID)A222ReadReg(adapter, A222_GLOBAL_RESET_REG);

    return STATUS_SUCCESS;
}

_Use_decl_annotations_
VOID A222RasCopySnapshot(
    A222_RAS_STATE *ras,
    A222RasLog *outLog
) {
    if (ras == NULL || outLog == NULL) {
        return;
    }

    KIRQL oldIrql;
    KeAcquireSpinLock(&ras->Lock, &oldIrql);
    RtlCopyMemory(outLog, &ras->Log, sizeof(*outLog));
    KeReleaseSpinLock(&ras->Lock, oldIrql);
}
