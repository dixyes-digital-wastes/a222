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
C_ASSERT(A222_DIAG_SELFTEST_MODE_COUNT == A222_SELFTEST_MODE_COUNT);
C_ASSERT(A222_DIAG_SELFTEST_MODE_APP == A222_SELFTEST_MODE_APP);
C_ASSERT(A222_DIAG_SELFTEST_MODE_SERDES_SERIAL == A222_SELFTEST_MODE_SERDES_SERIAL);
C_ASSERT(A222_DIAG_SELFTEST_MODE_SERDES_PARALLEL == A222_SELFTEST_MODE_SERDES_PARALLEL);
C_ASSERT(A222_DIAG_SELFTEST_MODE_PHY == A222_SELFTEST_MODE_PHY);
C_ASSERT(sizeof(INT32) == sizeof(NTSTATUS));
C_ASSERT(sizeof(A222_DIAG_INFO) == 92);
C_ASSERT(sizeof(A222_DIAG_HW_STATS) == 984);
C_ASSERT(sizeof(A222_DIAG_SFP_EEPROM) == 672);
C_ASSERT(sizeof(A222_DIAG_RAS_EVENT) == 32);
C_ASSERT(sizeof(A222_DIAG_RAS_LOG) == 1232);
C_ASSERT(sizeof(A222_DIAG_LED_REQ) == 12);
C_ASSERT(sizeof(A222_DIAG_SELFTEST_REQ) == 16);
C_ASSERT(sizeof(A222_DIAG_SELFTEST_RESP) == 56);

#define A222_DIAG_STATS_MIN_REFRESH_100NS  2500000ULL  // 250 ms
#define A222_DIAG_SFP_CACHE_TTL_100NS     10000000ULL  // 1000 ms

static EVT_WDFDEVICE_WDM_IRP_PREPROCESS EvtDiagPreprocessCreate;
static EVT_WDFDEVICE_WDM_IRP_PREPROCESS EvtDiagPreprocessCleanup;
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
static NTSTATUS EvtDiagPreprocessCleanup(
    WDFDEVICE device,
    PIRP irp
) {
    A222_DEVICE *devCtx = A222GetDeviceContext(device);
    A222_ADAPTER *adapter = (devCtx != NULL) ? devCtx->Adapter : NULL;

    // Fast-path: never acquire MacStateLock for non-LED file cleanups.
    if (adapter != NULL &&
        InterlockedCompareExchange(&adapter->LedHolderCount, 0, 0) > 0 &&
        KeGetCurrentIrql() == PASSIVE_LEVEL) {
        PIO_STACK_LOCATION irpSp = IoGetCurrentIrpStackLocation(irp);
        PFILE_OBJECT fileObj = (irpSp != NULL) ? irpSp->FileObject : NULL;
        if (fileObj != NULL) {
            KeWaitForSingleObject(&adapter->MacStateLock, Executive, KernelMode, FALSE, NULL);
            for (ULONG i = 0u; i < A222_LED_MAX_HOLDERS; i++) {
                if (adapter->LedHolders[i] == fileObj) {
                    (VOID)A222LedReleaseLocked(
                        adapter,
                        &adapter->LedState,
                        &adapter->LedHandleStates[i]
                    );
                    adapter->LedHolders[i] = NULL;
                    A222LedHandleInit(&adapter->LedHandleStates[i]);
                    InterlockedDecrement(&adapter->LedHolderCount);
                    break;
                }
            }
            KeReleaseMutex(&adapter->MacStateLock, FALSE);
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
    // reference-string opens (such as \diag), verify admin credentials at
    // IRP_MJ_CREATE time, and release active LED holds on IRP_MJ_CLEANUP
    // without calling WdfDeviceInitSetFileObjectConfig on the NetAdapterCx FDO.
    WdfDeviceInitSetCharacteristics(deviceInit, FILE_DEVICE_SECURE_OPEN, TRUE);
    NTSTATUS status = WdfDeviceInitAssignWdmIrpPreprocessCallback(
        deviceInit,
        EvtDiagPreprocessCreate,
        IRP_MJ_CREATE,
        NULL,
        0u
    );
    if (!NT_SUCCESS(status)) {
        return status;
    }
    return WdfDeviceInitAssignWdmIrpPreprocessCallback(
        deviceInit,
        EvtDiagPreprocessCleanup,
        IRP_MJ_CLEANUP,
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

static NTSTATUS HandleSetLed(
    _In_ A222_ADAPTER *adapter,
    _In_ WDFREQUEST request,
    _In_ size_t inputBufferLength
) {
    if (inputBufferLength < sizeof(A222_DIAG_LED_REQ)) {
        return STATUS_BUFFER_TOO_SMALL;
    }

    A222_DIAG_LED_REQ *req = NULL;
    NTSTATUS status = WdfRequestRetrieveInputBuffer(
        request,
        sizeof(A222_DIAG_LED_REQ),
        (PVOID *)&req,
        NULL
    );
    if (!NT_SUCCESS(status)) {
        return status;
    }
    if (req->Version != A222_DIAG_VERSION || req->Size != sizeof(A222_DIAG_LED_REQ)) {
        return STATUS_INVALID_PARAMETER;
    }

    PFILE_OBJECT fileObj = NULL;
    WDFFILEOBJECT wdfFileObj = WdfRequestGetFileObject(request);
    if (wdfFileObj != NULL) {
        fileObj = WdfFileObjectWdmGetFileObject(wdfFileObj);
    }
    if (fileObj == NULL) {
        PIRP irp = WdfRequestWdmGetIrp(request);
        PIO_STACK_LOCATION irpSp = (irp != NULL) ? IoGetCurrentIrpStackLocation(irp) : NULL;
        if (irpSp != NULL) {
            fileObj = irpSp->FileObject;
        }
    }
    if (fileObj == NULL) {
        return STATUS_INVALID_HANDLE;
    }

    BOOLEAN enable = (req->Enable != 0u) ? TRUE : FALSE;
    KeWaitForSingleObject(&adapter->MacStateLock, Executive, KernelMode, FALSE, NULL);

    if (enable) {
        if ((fileObj->Flags & FO_CLEANUP_COMPLETE) != 0u) {
            KeReleaseMutex(&adapter->MacStateLock, FALSE);
            return STATUS_FILE_CLOSED;
        }

        LONG existingSlot = -1;
        LONG freeSlot = -1;
        for (ULONG i = 0u; i < A222_LED_MAX_HOLDERS; i++) {
            if (adapter->LedHolders[i] == fileObj) {
                existingSlot = (LONG)i;
                break;
            }
            if (freeSlot < 0 && adapter->LedHolders[i] == NULL) {
                freeSlot = (LONG)i;
            }
        }

        if (existingSlot < 0 && freeSlot < 0) {
            KeReleaseMutex(&adapter->MacStateLock, FALSE);
            return STATUS_INSUFFICIENT_RESOURCES;
        }

        BOOLEAN isNewSlot = (existingSlot < 0) ? TRUE : FALSE;
        ULONG slot = isNewSlot ? (ULONG)freeSlot : (ULONG)existingSlot;
        if (isNewSlot) {
            A222LedHandleInit(&adapter->LedHandleStates[slot]);
        }

        status = A222LedAcquireLocked(adapter, &adapter->LedState, &adapter->LedHandleStates[slot]);
        if (NT_SUCCESS(status)) {
            if (isNewSlot) {
                adapter->LedHolders[slot] = fileObj;
                InterlockedIncrement(&adapter->LedHolderCount);
            }
        } else if (isNewSlot) {
            A222LedHandleInit(&adapter->LedHandleStates[slot]);
        }
    } else {
        status = STATUS_SUCCESS;
        for (ULONG i = 0u; i < A222_LED_MAX_HOLDERS; i++) {
            if (adapter->LedHolders[i] == fileObj) {
                status = A222LedReleaseLocked(
                    adapter,
                    &adapter->LedState,
                    &adapter->LedHandleStates[i]
                );
                adapter->LedHolders[i] = NULL;
                A222LedHandleInit(&adapter->LedHandleStates[i]);
                InterlockedDecrement(&adapter->LedHolderCount);
                break;
            }
        }
    }

    KeReleaseMutex(&adapter->MacStateLock, FALSE);
    return status;
}

static NTSTATUS HandleRunSelftest(
    _In_ A222_ADAPTER *adapter,
    _In_ WDFREQUEST request,
    _In_ size_t inputBufferLength,
    _In_ size_t outputBufferLength,
    _Out_ size_t *bytesReturned
) {
    *bytesReturned = 0u;
    if (inputBufferLength < sizeof(A222_DIAG_SELFTEST_REQ) ||
        outputBufferLength < sizeof(A222_DIAG_SELFTEST_RESP)) {
        return STATUS_BUFFER_TOO_SMALL;
    }

    A222_DIAG_SELFTEST_REQ *req = NULL;
    NTSTATUS status = WdfRequestRetrieveInputBuffer(
        request,
        sizeof(A222_DIAG_SELFTEST_REQ),
        (PVOID *)&req,
        NULL
    );
    if (!NT_SUCCESS(status)) {
        return status;
    }
    if (req->Version != A222_DIAG_VERSION || req->Size != sizeof(A222_DIAG_SELFTEST_REQ)) {
        return STATUS_INVALID_PARAMETER;
    }

    // Snapshot input before retrieving/writing shared METHOD_BUFFERED output buffer.
    ULONG modeMask = req->ModeMask;

    A222_DIAG_SELFTEST_RESP *resp = NULL;
    status = WdfRequestRetrieveOutputBuffer(
        request,
        sizeof(A222_DIAG_SELFTEST_RESP),
        (PVOID *)&resp,
        NULL
    );
    if (!NT_SUCCESS(status)) {
        return status;
    }

    A222_SELFTEST_RESULT result;
    RtlZeroMemory(&result, sizeof(result));
    status = A222RunLoopbackSelftest(adapter, modeMask, &result);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    RtlZeroMemory(resp, sizeof(*resp));
    resp->Version = A222_DIAG_VERSION;
    resp->Size = sizeof(A222_DIAG_SELFTEST_RESP);
    resp->TestedMask = result.TestedMask;
    resp->PassedMask = result.PassedMask;
    resp->FailedMask = result.FailedMask;
    resp->SkippedMask = result.SkippedMask;
    for (ULONG i = 0u; i < A222_DIAG_SELFTEST_MODE_COUNT; i++) {
        resp->Status[i] = (INT32)result.Status[i];
        resp->LatencyUs[i] = result.LatencyUs[i];
    }

    *bytesReturned = sizeof(A222_DIAG_SELFTEST_RESP);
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
    case IOCTL_A222_SET_LED:
        status = HandleSetLed(adapter, request, inputBufferLength);
        break;
    case IOCTL_A222_RUN_SELFTEST:
        status = HandleRunSelftest(
            adapter,
            request,
            inputBufferLength,
            outputBufferLength,
            &bytesReturned
        );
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
