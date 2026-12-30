#include "precomp.h"

#include <initguid.h>
#include "a222_ioctl.h"
#include "adapter.h"
#include "device.h"
#include "hw_init.h"
#include "ioctl.h"
#include "trace.h"

C_ASSERT(A222_DIAG_MAX_MAC_STATS == A222_MAC_STATS_MAX_NUM_V2);
C_ASSERT(A222_DIAG_MAX_QUEUES == A222_MAX_QUEUES);
C_ASSERT(sizeof(A222_DIAG_INFO) == 88);
C_ASSERT(sizeof(A222_DIAG_HW_STATS) == 984);
C_ASSERT(sizeof(A222_DIAG_SFP_EEPROM) == 672);

#define A222_DIAG_STATS_MIN_REFRESH_100NS  2500000ULL  // 250 ms
#define A222_DIAG_SFP_CACHE_TTL_100NS     10000000ULL  // 1000 ms

static EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL EvtDiagIoDeviceControl;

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
