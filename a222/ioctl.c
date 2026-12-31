#include "precomp.h"

#include "adapter.h"
#include "device.h"
#include "hw_init.h"
#include "ioctl.h"
#include "trace.h"

#include <initguid.h>
#include "a222_ioctl.h"

C_ASSERT(A222_DIAG_MAX_MAC_STATS == A222_MAC_STATS_MAX_NUM_V2);
C_ASSERT(A222_DIAG_MAX_QUEUES == A222_MAX_QUEUES);
C_ASSERT(A222_DIAG_RAS_LOG_CAPACITY == A222_RAS_LOG_CAPACITY);
C_ASSERT(A222_DIAG_RAS_MODULE_SLOTS == A222_RAS_MODULE_SLOTS);
C_ASSERT(sizeof(A222_DIAG_INFO) == 92);
C_ASSERT(sizeof(A222_DIAG_HW_STATS) == 984);
C_ASSERT(sizeof(A222_DIAG_SFP_EEPROM) == 672);
C_ASSERT(sizeof(A222_DIAG_RAS_EVENT) == 32);
C_ASSERT(sizeof(A222_DIAG_RAS_LOG) == 1232);

#define A222_DIAG_STATS_MIN_REFRESH_100NS  2500000ULL  // 250 ms
#define A222_DIAG_SFP_CACHE_TTL_100NS     10000000ULL  // 1000 ms

static EVT_WDFDEVICE_WDM_IRP_PREPROCESS EvtDiagPreprocessCreate;
static EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL EvtDiagIoDeviceControl;

static BOOLEAN A222IsDiagFileName(
    _In_opt_ const UNICODE_STRING *fileName
) {
    if (fileName == NULL || fileName->Buffer == NULL) {
        return FALSE;
    }

    USHORT chars = (USHORT)(fileName->Length / sizeof(WCHAR));
    const WCHAR *buf = fileName->Buffer;
    while (chars > 0u && buf[0] == L'\\') {
        buf++;
        chars--;
    }
    if (chars < 4u) {
        return FALSE;
    }

    if ((buf[0] != L'd' && buf[0] != L'D') ||
        (buf[1] != L'i' && buf[1] != L'I') ||
        (buf[2] != L'a' && buf[2] != L'A') ||
        (buf[3] != L'g' && buf[3] != L'G')) {
        return FALSE;
    }
    return (chars == 4u || buf[4] == L'\\') ? TRUE : FALSE;
}

_Use_decl_annotations_
static NTSTATUS EvtDiagPreprocessCreate(
    WDFDEVICE device,
    PIRP irp
) {
    PIO_STACK_LOCATION irpSp = IoGetCurrentIrpStackLocation(irp);
    if (irp->RequestorMode != KernelMode &&
        irpSp != NULL &&
        irpSp->FileObject != NULL &&
        (A222IsDiagFileName(&irpSp->FileObject->FileName) ||
         (irpSp->FileObject->RelatedFileObject != NULL &&
          A222IsDiagFileName(&irpSp->FileObject->RelatedFileObject->FileName)))) {
        BOOLEAN isAdmin = FALSE;
        PIO_SECURITY_CONTEXT secCtx = irpSp->Parameters.Create.SecurityContext;
        if (KeGetCurrentIrql() == PASSIVE_LEVEL &&
            secCtx != NULL &&
            secCtx->AccessState != NULL) {
            PSECURITY_SUBJECT_CONTEXT subjCtx = &secCtx->AccessState->SubjectSecurityContext;
            SeLockSubjectContext(subjCtx);
            PACCESS_TOKEN token = SeQuerySubjectContextToken(subjCtx);
            if (token != NULL && SeTokenIsAdmin(token)) {
                isAdmin = TRUE;
            }
            SeUnlockSubjectContext(subjCtx);
        }

        if (!isAdmin) {
            A222LogError("Unauthorized non-admin open on \\diag rejected\n");
            irp->IoStatus.Status = STATUS_ACCESS_DENIED;
            irp->IoStatus.Information = 0;
            IoCompleteRequest(irp, IO_NO_INCREMENT);
            return STATUS_ACCESS_DENIED;
        }
    }

    IoSkipCurrentIrpStackLocation(irp);
    return WdfDeviceWdmDispatchPreprocessedIrp(device, irp);
}

_Use_decl_annotations_
NTSTATUS A222InitDiagSecurity(
    PWDFDEVICE_INIT deviceInit
) {
    // Enforce device-level SDDL (a222.inx [HNS3.HW.AddReg]) on all relative/
    // reference-string opens (such as \diag), and verify admin credentials at
    // IRP_MJ_CREATE time before any handle is issued.
    WdfDeviceInitSetCharacteristics(deviceInit, FILE_DEVICE_SECURE_OPEN, TRUE);
    return WdfDeviceInitAssignWdmIrpPreprocessCallback(
        deviceInit,
        EvtDiagPreprocessCreate,
        IRP_MJ_CREATE,
        NULL,
        0u
    );
}

static BOOLEAN A222DiagIsCallerAuthorized(
    _In_ WDFREQUEST request
) {
    if (WdfRequestGetRequestorMode(request) == KernelMode) {
        return TRUE;
    }

    PIRP irp = WdfRequestWdmGetIrp(request);
    PETHREAD reqThread = (irp != NULL) ? irp->Tail.Overlay.Thread : NULL;
    if (reqThread == NULL) {
        return FALSE;
    }

    SECURITY_SUBJECT_CONTEXT subjectContext;
    SeCaptureSubjectContextEx(reqThread, IoThreadToProcess(reqThread), &subjectContext);
    SeLockSubjectContext(&subjectContext);
    PACCESS_TOKEN token = SeQuerySubjectContextToken(&subjectContext);
    BOOLEAN isAdmin = (token != NULL) ? SeTokenIsAdmin(token) : FALSE;
    SeUnlockSubjectContext(&subjectContext);
    SeReleaseSubjectContext(&subjectContext);
    return isAdmin;
}

static NTSTATUS HandleGetInfo(
    _In_ A222_ADAPTER *adapter,
    _In_ WDFREQUEST request,
    _In_ size_t outputBufferLength,
    _Out_ size_t *bytesReturned
) {
    *bytesReturned = 0u;
    if (outputBufferLength < sizeof(A222_DIAG_INFO)) {
        return STATUS_BUFFER_TOO_SMALL;
    }

    A222_DIAG_INFO *out = NULL;
    NTSTATUS status = WdfRequestRetrieveOutputBuffer(
        request,
        sizeof(A222_DIAG_INFO),
        (PVOID *)&out,
        NULL
    );
    if (!NT_SUCCESS(status)) {
        return status;
    }

    RtlZeroMemory(out, sizeof(*out));
    KeWaitForSingleObject(&adapter->MacStateLock, Executive, KernelMode, FALSE, NULL);

    if (!adapter->HardwareInitialized ||
        adapter->Suspended ||
        !adapter->InD0 ||
        InterlockedCompareExchange(&adapter->ResetInProgress, 0, 0) != 0) {
        KeReleaseMutex(&adapter->MacStateLock, FALSE);
        return STATUS_DEVICE_NOT_READY;
    }

    out->Version = A222_DIAG_VERSION;
    out->Size = sizeof(A222_DIAG_INFO);
    out->PciDeviceId = adapter->PciDeviceId;
    out->HardwareRevision = (UINT16)adapter->HardwareRevision;
    out->FirmwareVersion = adapter->FirmwareVersion;
    out->MacId = adapter->MACId;
    out->MediaType = adapter->Config.MediaType;
    out->PhyAddress = adapter->PhyAddress;
    out->DcbSupported = adapter->DcbSupported ? 1u : 0u;
    RtlCopyMemory(out->PermanentMac, adapter->Config.MACAddress.Address, 6u);
    RtlCopyMemory(out->CurrentMac, adapter->CurrentAddress.Address, 6u);
    out->OverrideMac = adapter->OverrideAddress ? 1u : 0u;
    out->LinkUp = adapter->LinkUp ? 1u : 0u;
    out->FullDuplex = adapter->FullDuplex ? 1u : 0u;
    out->TxPauseEnabled = adapter->TxPauseEnabled ? 1u : 0u;
    out->RxPauseEnabled = adapter->RxPauseEnabled ? 1u : 0u;
    out->IntModerationEnabled = adapter->IntModerationEnabled ? 1u : 0u;
    out->IntModerationRate = (UINT8)adapter->IntModerationRate;
    out->HwGroEnabled = adapter->HwGroEnabled ? 1u : 0u;
    out->CurrentSpeedMbps = adapter->CurrentSpeedMbps;
    out->IntGlRegVal = adapter->IntGlRegVal;
    out->ConfiguredFlowControl = adapter->ConfiguredFlowControl;
    out->ConfiguredSpeedDuplex = adapter->ConfiguredSpeedDuplex;
    out->MtuSize = adapter->MtuSize;
    out->SpeedAbility = adapter->Config.SpeedAbility;
    out->TqpNum = adapter->TQPNum;
    out->ActiveQueueCount = adapter->ActiveQueueCount;
    out->RxBufSize = adapter->RxBufSize;
    out->SfpActiveSpeed = adapter->SfpActiveSpeed;
    out->SfpSpeedAbility = adapter->SfpSpeedAbility;
    out->SfpModuleType = adapter->SfpModuleType;
    out->SfpActiveFec = adapter->SfpActiveFec;
    out->SfpFecAbility = adapter->SfpFecAbility;
    out->SfpAutoneg = adapter->SfpAutoneg;
    out->SfpAutonegAbility = adapter->SfpAutonegAbility;
    out->SfpLaneNum = adapter->SfpLaneNum;
    out->DimEnabled = adapter->DimEnabled ? 1u : 0u;
    if (adapter->DimEnabled) {
        KIRQL oldIrql;
        KeAcquireSpinLock(&adapter->RingStateLock, &oldIrql);
        out->RxGlReg = A222DimGetGlReg(&adapter->RxDim[0], 0u);
        out->TxGlReg = A222DimGetGlReg(&adapter->TxDim[0], 1u);
        KeReleaseSpinLock(&adapter->RingStateLock, oldIrql);
    } else {
        out->RxGlReg = (UINT16)adapter->IntGlRegVal;
        out->TxGlReg = (UINT16)adapter->IntGlRegVal;
    }

    KeReleaseMutex(&adapter->MacStateLock, FALSE);

    *bytesReturned = sizeof(A222_DIAG_INFO);
    return STATUS_SUCCESS;
}

static NTSTATUS HandleGetHwStats(
    _In_ A222_ADAPTER *adapter,
    _In_ WDFREQUEST request,
    _In_ size_t outputBufferLength,
    _Out_ size_t *bytesReturned
) {
    *bytesReturned = 0u;
    if (outputBufferLength < sizeof(A222_DIAG_HW_STATS)) {
        return STATUS_BUFFER_TOO_SMALL;
    }

    A222_DIAG_HW_STATS *out = NULL;
    NTSTATUS status = WdfRequestRetrieveOutputBuffer(
        request,
        sizeof(A222_DIAG_HW_STATS),
        (PVOID *)&out,
        NULL
    );
    if (!NT_SUCCESS(status)) {
        return status;
    }

    RtlZeroMemory(out, sizeof(*out));
    KeWaitForSingleObject(&adapter->MacStateLock, Executive, KernelMode, FALSE, NULL);

    if (!adapter->HardwareInitialized ||
        adapter->Suspended ||
        !adapter->InD0 ||
        InterlockedCompareExchange(&adapter->ResetInProgress, 0, 0) != 0) {
        KeReleaseMutex(&adapter->MacStateLock, FALSE);
        return STATUS_DEVICE_NOT_READY;
    }

    ULONGLONG now100ns = KeQueryInterruptTime();
    status = STATUS_SUCCESS;
    if (adapter->MacStatsCount == 0u ||
        adapter->LastHwStatsRefresh100ns == 0ULL ||
        (now100ns - adapter->LastHwStatsRefresh100ns) >= A222_DIAG_STATS_MIN_REFRESH_100NS) {
        status = A222UpdateHwStatsLocked(adapter);
    }
    if (NT_SUCCESS(status)) {
        ULONG tqpCount = adapter->TQPNum;
        if (tqpCount > A222_DIAG_MAX_QUEUES) {
            tqpCount = A222_DIAG_MAX_QUEUES;
        }
        ULONG macCount = adapter->MacStatsCount;
        if (macCount > A222_DIAG_MAX_MAC_STATS) {
            macCount = A222_DIAG_MAX_MAC_STATS;
        }

        out->Version = A222_DIAG_VERSION;
        out->Size = sizeof(A222_DIAG_HW_STATS);
        out->MacStatsCount = macCount;
        out->TqpCount = tqpCount;
        RtlCopyMemory(out->MacStats, adapter->MacStats, (SIZE_T)macCount * sizeof(UINT64));
        RtlCopyMemory(out->TqpTxHwPkts, adapter->TqpTxHwPkts, (SIZE_T)tqpCount * sizeof(UINT64));
        RtlCopyMemory(out->TqpRxHwPkts, adapter->TqpRxHwPkts, (SIZE_T)tqpCount * sizeof(UINT64));
        *bytesReturned = sizeof(A222_DIAG_HW_STATS);
    }

    KeReleaseMutex(&adapter->MacStateLock, FALSE);
    return status;
}

static NTSTATUS HandleGetSfpEeprom(
    _In_ A222_ADAPTER *adapter,
    _In_ WDFREQUEST request,
    _In_ size_t outputBufferLength,
    _Out_ size_t *bytesReturned
) {
    *bytesReturned = 0u;
    if (outputBufferLength < sizeof(A222_DIAG_SFP_EEPROM)) {
        return STATUS_BUFFER_TOO_SMALL;
    }

    A222_DIAG_SFP_EEPROM *out = NULL;
    NTSTATUS status = WdfRequestRetrieveOutputBuffer(
        request,
        sizeof(A222_DIAG_SFP_EEPROM),
        (PVOID *)&out,
        NULL
    );
    if (!NT_SUCCESS(status)) {
        return status;
    }

    RtlZeroMemory(out, sizeof(*out));
    KeWaitForSingleObject(&adapter->MacStateLock, Executive, KernelMode, FALSE, NULL);

    if (!adapter->HardwareInitialized ||
        adapter->Suspended ||
        !adapter->InD0 ||
        InterlockedCompareExchange(&adapter->ResetInProgress, 0, 0) != 0) {
        KeReleaseMutex(&adapter->MacStateLock, FALSE);
        return STATUS_DEVICE_NOT_READY;
    }

    out->Version = A222_DIAG_VERSION;
    out->Size = sizeof(A222_DIAG_SFP_EEPROM);
    out->MediaType = adapter->Config.MediaType;
    out->SfpActiveSpeed = adapter->SfpActiveSpeed;
    out->SfpSpeedAbility = adapter->SfpSpeedAbility;
    out->SfpModuleType = adapter->SfpModuleType;
    out->SfpActiveFec = adapter->SfpActiveFec;
    out->SfpFecAbility = adapter->SfpFecAbility;
    out->SfpAutoneg = adapter->SfpAutoneg;
    out->SfpAutonegAbility = adapter->SfpAutonegAbility;
    out->SfpLaneNum = adapter->SfpLaneNum;

    if (adapter->Config.MediaType != A222_MEDIA_TYPE_FIBER) {
        out->Present = 0u;
        out->EepromLen = 0u;
        KeReleaseMutex(&adapter->MacStateLock, FALSE);
        *bytesReturned = sizeof(A222_DIAG_SFP_EEPROM);
        return STATUS_SUCCESS;
    }

    ULONGLONG now100ns = KeQueryInterruptTime();
    BOOLEAN present = FALSE;
    USHORT eepromLen = 0u;
    if (adapter->LastSfpEepromRead100ns != 0ULL &&
        (now100ns - adapter->LastSfpEepromRead100ns) < A222_DIAG_SFP_CACHE_TTL_100NS) {
        present = adapter->SfpEepromCachePresent;
        eepromLen = adapter->SfpEepromCacheLen;
        if (eepromLen > A222_DIAG_SFP_MAX_EEPROM) {
            eepromLen = A222_DIAG_SFP_MAX_EEPROM;
        }
        if (present && eepromLen > 0u) {
            RtlCopyMemory(out->Eeprom, adapter->SfpEepromCache, eepromLen);
        }
        status = STATUS_SUCCESS;
    } else {
        status = A222ReadSfpEepromLocked(
            adapter,
            out->Eeprom,
            A222_DIAG_SFP_MAX_EEPROM,
            &present,
            &eepromLen
        );
        if (NT_SUCCESS(status)) {
            adapter->SfpEepromCachePresent = present;
            adapter->SfpEepromCacheLen = eepromLen;
            if (present && eepromLen > 0u) {
                RtlCopyMemory(adapter->SfpEepromCache, out->Eeprom, eepromLen);
            }
            adapter->LastSfpEepromRead100ns = KeQueryInterruptTime();
        }
    }

    if (NT_SUCCESS(status)) {
        out->Present = present ? 1u : 0u;
        out->EepromLen = eepromLen;
        *bytesReturned = sizeof(A222_DIAG_SFP_EEPROM);
    }

    KeReleaseMutex(&adapter->MacStateLock, FALSE);
    return status;
}

static NTSTATUS HandleGetRasLog(
    _In_ A222_ADAPTER *adapter,
    _In_ WDFREQUEST request,
    _In_ size_t outputBufferLength,
    _Out_ size_t *bytesReturned
) {
    *bytesReturned = 0u;
    if (outputBufferLength < sizeof(A222_DIAG_RAS_LOG)) {
        return STATUS_BUFFER_TOO_SMALL;
    }

    A222_DIAG_RAS_LOG *out = NULL;
    NTSTATUS status = WdfRequestRetrieveOutputBuffer(
        request,
        sizeof(A222_DIAG_RAS_LOG),
        (PVOID *)&out,
        NULL
    );
    if (!NT_SUCCESS(status)) {
        return status;
    }

    RtlZeroMemory(out, sizeof(*out));

    KIRQL oldIrql;
    KeAcquireSpinLock(&adapter->Ras.Lock, &oldIrql);
    out->Version = A222_DIAG_VERSION;
    out->Size = sizeof(A222_DIAG_RAS_LOG);
    out->Enabled = adapter->Ras.Enabled ? 1u : 0u;
    out->MpfRasBdNum = adapter->Ras.MpfRasBdNum;
    out->PfRasBdNum = adapter->Ras.PfRasBdNum;
    out->MpfMsixBdNum = adapter->Ras.MpfMsixBdNum;
    out->PfMsixBdNum = adapter->Ras.PfMsixBdNum;
    out->TotalEvents = adapter->Ras.Log.TotalEvents;
    out->NonFatalCount = adapter->Ras.Log.NonFatalCount;
    out->FuncResetCount = adapter->Ras.Log.FuncResetCount;
    out->GlobalResetCount = adapter->Ras.Log.GlobalResetCount;
    RtlCopyMemory(out->ModuleCounts, adapter->Ras.Log.ModuleCounts, sizeof(out->ModuleCounts));
    out->LastMpfRasMask = adapter->Ras.Log.LastMpfRasMask;
    out->LastPfRasMask = adapter->Ras.Log.LastPfRasMask;
    out->LastMsixMask = adapter->Ras.Log.LastMsixMask;
    out->Head = adapter->Ras.Log.Head;
    out->Count = adapter->Ras.Log.Count;
    for (ULONG i = 0u; i < A222_DIAG_RAS_LOG_CAPACITY; i++) {
        out->Events[i].Seq = adapter->Ras.Log.Events[i].Seq;
        out->Events[i].Timestamp100ns = adapter->Ras.Log.Events[i].Timestamp100ns;
        out->Events[i].Source = adapter->Ras.Log.Events[i].Source;
        out->Events[i].Module = adapter->Ras.Log.Events[i].Module;
        out->Events[i].ResetLevel = adapter->Ras.Log.Events[i].ResetLevel;
        out->Events[i].Reserved = 0u;
        out->Events[i].RegIndex = adapter->Ras.Log.Events[i].RegIndex;
        out->Events[i].RawMask = adapter->Ras.Log.Events[i].RawMask;
        out->Events[i].BitMask = adapter->Ras.Log.Events[i].BitMask;
    }
    KeReleaseSpinLock(&adapter->Ras.Lock, oldIrql);

    *bytesReturned = sizeof(A222_DIAG_RAS_LOG);
    return STATUS_SUCCESS;
}

_Use_decl_annotations_
static VOID EvtDiagIoDeviceControl(
    WDFQUEUE queue,
    WDFREQUEST request,
    size_t outputBufferLength,
    size_t inputBufferLength,
    ULONG ioControlCode
) {
    UNREFERENCED_PARAMETER(inputBufferLength);

    WDFDEVICE device = WdfIoQueueGetDevice(queue);
    A222_DEVICE *devCtx = A222GetDeviceContext(device);
    A222_ADAPTER *adapter = (devCtx != NULL) ? devCtx->Adapter : NULL;

    if (!A222DiagIsCallerAuthorized(request)) {
        WdfRequestComplete(request, STATUS_ACCESS_DENIED);
        return;
    }

    if (adapter == NULL) {
        WdfRequestComplete(request, STATUS_DEVICE_NOT_READY);
        return;
    }

    NTSTATUS status = STATUS_INVALID_DEVICE_REQUEST;
    size_t bytesReturned = 0u;

    switch (ioControlCode) {
    case IOCTL_A222_GET_INFO:
        status = HandleGetInfo(adapter, request, outputBufferLength, &bytesReturned);
        break;
    case IOCTL_A222_GET_HW_STATS:
        status = HandleGetHwStats(adapter, request, outputBufferLength, &bytesReturned);
        break;
    case IOCTL_A222_GET_SFP_EEPROM:
        status = HandleGetSfpEeprom(adapter, request, outputBufferLength, &bytesReturned);
        break;
    case IOCTL_A222_GET_RAS_LOG:
        status = HandleGetRasLog(adapter, request, outputBufferLength, &bytesReturned);
        break;
    default:
        status = STATUS_INVALID_DEVICE_REQUEST;
        break;
    }

    WdfRequestCompleteWithInformation(request, status, bytesReturned);
}

_Use_decl_annotations_
NTSTATUS A222CreateDiagInterface(
    WDFDEVICE wdfDevice
) {
    // NetAdapterCx FDOs require a non-NULL ReferenceString; otherwise NDIS
    // intercepts IRP_MJ_CREATE / IRP_MJ_DEVICE_CONTROL on the device interface.
    DECLARE_CONST_UNICODE_STRING(diagRefString, L"diag");
    NTSTATUS status = WdfDeviceCreateDeviceInterface(
        wdfDevice,
        &GUID_DEVINTERFACE_A222_DIAG,
        &diagRefString
    );
    if (!NT_SUCCESS(status)) {
        A222LogError("WdfDeviceCreateDeviceInterface failed: 0x%08lx\n", status);
        return status;
    }

    WDF_IO_QUEUE_CONFIG queueConfig;
    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&queueConfig, WdfIoQueueDispatchSequential);
    queueConfig.PowerManaged = WdfTrue;
    queueConfig.EvtIoDeviceControl = EvtDiagIoDeviceControl;

    WDF_OBJECT_ATTRIBUTES queueAttrs;
    WDF_OBJECT_ATTRIBUTES_INIT(&queueAttrs);
    queueAttrs.ExecutionLevel = WdfExecutionLevelPassive;

    status = WdfIoQueueCreate(wdfDevice, &queueConfig, &queueAttrs, NULL);
    if (!NT_SUCCESS(status)) {
        A222LogError("WdfIoQueueCreate for diagnostic IOCTLs failed: 0x%08lx\n", status);
        return status;
    }

    return STATUS_SUCCESS;
}
