// SPDX-License-Identifier: AGPL-3.0-or-later
//
// a222pll — Hi1620 NIC_PLL1 Helper Driver (KMDF 1.33)
//
// Manages safe, refcounted 1000 MHz <-> 2000 MHz switching of Hi1620 NIC_PLL1
// inside NIC_SUBCTRL (PA 0x1_4807_0000, 64 KiB) for 25GbE operation.
//
// Primary binding:  ACPI\DIXY9201 (custom ACPI device exposing Hi1620 NIC_SUBCTRL MMIO)
// Fallback binding: ROOT\A222PLL  (Forced Root mode with MIDR + register guards)

#include <ntifs.h>
#include <wdf.h>
#include <initguid.h>

#ifdef _M_ARM64
#include <intrin.h>
#ifndef ARM64_MIDR_EL1
#define ARM64_MIDR_EL1 ARM64_SYSREG(3, 0, 0, 0, 0)
#endif
#endif

#include "a222pll_ioctl.h"
#include "a222pll_logic.h"

C_ASSERT(sizeof(A222PLL_STATE) == 36);

#if DBG
#define A222PllLogError(...) \
    DbgPrintEx(DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL, "[a222pll] ERR: " __VA_ARGS__)
#define A222PllLogInfo(...) \
    DbgPrintEx(DPFLTR_IHVDRIVER_ID, DPFLTR_INFO_LEVEL, "[a222pll] " __VA_ARGS__)
#else
#define A222PllLogError(...) ((void)0)
#define A222PllLogInfo(...)  ((void)0)
#endif

#define A222PLL_LOCK_FAST_STALL_US 50u
#define A222PLL_LOCK_FAST_ITERS    5u  // 250 us fast-poll (covers normal lock)
#define A222PLL_LOCK_SLOW_ITERS    10u // 10 ms passive sleep-poll fallback

// Singleton guard preventing simultaneous ACPI\DIXY9201 and ROOT\A222PLL starts.
static volatile LONG gSubctrlActive = 0;

typedef struct _A222PLL_DEVICE_CONTEXT {
    WDFWAITLOCK Lock;
    PVOID MmioBase;
    SIZE_T MmioLength;
    A222PllVoteState Votes;
    BOOLEAN OwnsSubctrlSingleton;
} A222PLL_DEVICE_CONTEXT;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(A222PLL_DEVICE_CONTEXT, A222PllGetDeviceContext);

typedef struct _A222PLL_FILE_CONTEXT {
    A222PllBool Has2GVote;
    uint32_t VoteGeneration;
    BOOLEAN IsAuthorized;
} A222PLL_FILE_CONTEXT;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(A222PLL_FILE_CONTEXT, A222PllGetFileContext);

EXTERN_C __declspec(code_seg("INIT")) DRIVER_INITIALIZE DriverEntry;
static EVT_WDF_DRIVER_DEVICE_ADD EvtDriverDeviceAdd;
static EVT_WDF_DEVICE_PREPARE_HARDWARE EvtDevicePrepareHardware;
static EVT_WDF_DEVICE_RELEASE_HARDWARE EvtDeviceReleaseHardware;
static EVT_WDF_DEVICE_QUERY_STOP EvtDeviceQueryStop;
static EVT_WDF_DEVICE_D0_ENTRY EvtDeviceD0Entry;
static EVT_WDF_DEVICE_D0_EXIT EvtDeviceD0Exit;
static EVT_WDF_DEVICE_FILE_CREATE EvtFileCreate;
static EVT_WDF_FILE_CLEANUP EvtFileCleanup;
static EVT_WDF_FILE_CLOSE EvtFileClose;
static EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL EvtIoDeviceControl;

static inline ULONG A222PllReadReg(
    _In_ const A222PLL_DEVICE_CONTEXT *devCtx,
    _In_ ULONG offset
) {
    return READ_REGISTER_ULONG((PULONG)((uintptr_t)devCtx->MmioBase + offset));
}

static inline VOID A222PllWriteReg(
    _In_ const A222PLL_DEVICE_CONTEXT *devCtx,
    _In_ ULONG offset,
    _In_ ULONG value
) {
    WRITE_REGISTER_ULONG((PULONG)((uintptr_t)devCtx->MmioBase + offset), value);
}

static BOOLEAN A222PllPollLocked(
    _In_ const A222PLL_DEVICE_CONTEXT *devCtx
) {
    NT_ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);

    for (ULONG iter = 0u; iter < A222PLL_LOCK_FAST_ITERS; iter++) {
        ULONG lockStatus = A222PllReadReg(devCtx, A222PLL_REG_PLL_LOCK);
        if ((lockStatus & A222PLL_LOCK_PLL1_BIT) != 0u) {
            return TRUE;
        }
        KeStallExecutionProcessor(A222PLL_LOCK_FAST_STALL_US);
    }

    LARGE_INTEGER delay1ms;
    delay1ms.QuadPart = -10000LL; // 1 ms relative
    for (ULONG iter = 0u; iter < A222PLL_LOCK_SLOW_ITERS; iter++) {
        KeDelayExecutionThread(KernelMode, FALSE, &delay1ms);
        ULONG lockStatus = A222PllReadReg(devCtx, A222PLL_REG_PLL_LOCK);
        if ((lockStatus & A222PLL_LOCK_PLL1_BIT) != 0u) {
            return TRUE;
        }
    }
    return FALSE;
}

// Exact Huawei Hi1620 BL1/SEC NIC_PLL1 re-lock sequence.
// Caller must hold devCtx->Lock at PASSIVE_LEVEL.
static NTSTATUS A222PllSwitchHardware(
    _In_ A222PLL_DEVICE_CONTEXT *devCtx,
    _In_ ULONG targetCtrl
) {
    if (devCtx->MmioBase == NULL) {
        return STATUS_DEVICE_NOT_READY;
    }

    ULONG curCtrl = A222PllReadReg(devCtx, A222PLL_REG_PLL1_CTRL);
    ULONG curFrac = A222PllReadReg(devCtx, A222PLL_REG_PLL1_FRAC);
    ULONG curA4 = A222PllReadReg(devCtx, A222PLL_REG_PLL_BYPASS1);
    ULONG curA0 = A222PllReadReg(devCtx, A222PLL_REG_PLL_BYPASS0);
    if (curCtrl == targetCtrl &&
        curFrac == 0u &&
        (curA0 & A222PLL_BYPASS_PLL1_BIT) != 0u &&
        (curA4 & A222PLL_BYPASS_PLL1_BIT) != 0u) {
        ULONG curLock = A222PllReadReg(devCtx, A222PLL_REG_PLL_LOCK);
        if ((curLock & A222PLL_LOCK_PLL1_BIT) != 0u) {
            return STATUS_SUCCESS;
        }
    }

    // 1. Bypass PLL1 (clear bit 1 on bypass1 then bypass0, preserving PLL0/PLL4)
    A222PllWriteReg(devCtx, A222PLL_REG_PLL_BYPASS1, curA4 & ~A222PLL_BYPASS_PLL1_BIT);
    A222PllWriteReg(devCtx, A222PLL_REG_PLL_BYPASS0, curA0 & ~A222PLL_BYPASS_PLL1_BIT);
    KeMemoryBarrier();

    // 2. Power down PLL1 with new divider (dummy read-back ensures posted write lands before stall)
    A222PllWriteReg(devCtx, A222PLL_REG_PLL1_CTRL, targetCtrl | A222PLL_CTRL_PD_BIT);
    (VOID)A222PllReadReg(devCtx, A222PLL_REG_PLL1_CTRL);
    KeMemoryBarrier();

    // 3. Wait >= 10 us (use 20 us for margin)
    KeStallExecutionProcessor(20u);

    // 4. Power up PLL1 with target divider
    A222PllWriteReg(devCtx, A222PLL_REG_PLL1_CTRL, targetCtrl);
    KeMemoryBarrier();

    // 5. Poll PLL_LOCK_STATUS bit 1 up to 10 ms
    if (A222PllPollLocked(devCtx)) {
        // 6. Un-bypass PLL1 (set bit 1 on bypass0 then bypass1)
        A222PllWriteReg(devCtx, A222PLL_REG_PLL_BYPASS0, curA0 | A222PLL_BYPASS_PLL1_BIT);
        A222PllWriteReg(devCtx, A222PLL_REG_PLL_BYPASS1, curA4 | A222PLL_BYPASS_PLL1_BIT);
        KeMemoryBarrier();

        A222PllLogInfo(
            "Switched NIC_PLL1: 0x%08lx -> 0x%08lx (%u MHz)\n",
            curCtrl,
            targetCtrl,
            A222PllDecodeFreqMHz(targetCtrl, 0u)
        );
        return STATUS_SUCCESS;
    }

    // Timeout: attempt rollback to BootPll1Ctrl
    A222PllLogError(
        "NIC_PLL1 lock timeout switching to 0x%08lx; rolling back to 0x%08lx\n",
        targetCtrl,
        devCtx->Votes.BootPll1Ctrl
    );

    A222PllWriteReg(devCtx, A222PLL_REG_PLL1_CTRL, devCtx->Votes.BootPll1Ctrl | A222PLL_CTRL_PD_BIT);
    (VOID)A222PllReadReg(devCtx, A222PLL_REG_PLL1_CTRL);
    KeMemoryBarrier();
    KeStallExecutionProcessor(20u);
    A222PllWriteReg(devCtx, A222PLL_REG_PLL1_CTRL, devCtx->Votes.BootPll1Ctrl);
    KeMemoryBarrier();

    if (A222PllPollLocked(devCtx)) {
        A222PllWriteReg(devCtx, A222PLL_REG_PLL_BYPASS0, curA0 | A222PLL_BYPASS_PLL1_BIT);
        A222PllWriteReg(devCtx, A222PLL_REG_PLL_BYPASS1, curA4 | A222PLL_BYPASS_PLL1_BIT);
        KeMemoryBarrier();
    }

    return STATUS_IO_TIMEOUT;
}

static VOID A222PllFillStateLocked(
    _In_ const A222PLL_DEVICE_CONTEXT *devCtx,
    _Out_ A222PLL_STATE *outState
) {
    RtlZeroMemory(outState, sizeof(*outState));

    ULONG curCtrl = A222PllReadReg(devCtx, A222PLL_REG_PLL1_CTRL);
    ULONG curFrac = A222PllReadReg(devCtx, A222PLL_REG_PLL1_FRAC);
    ULONG curBypass0 = A222PllReadReg(devCtx, A222PLL_REG_PLL_BYPASS0);
    ULONG curLock = A222PllReadReg(devCtx, A222PLL_REG_PLL_LOCK);

    UINT32 flags = 0u;
    if ((curLock & A222PLL_LOCK_PLL1_BIT) != 0u) {
        flags |= A222PLL_FLAG_LOCKED;
    }
    if (devCtx->Votes.CanSwitch) {
        flags |= A222PLL_FLAG_CAN_SWITCH;
    }
    if (devCtx->Votes.BootWas2G) {
        flags |= A222PLL_FLAG_BOOT_WAS_2G;
    }
    if (devCtx->Votes.ForcedRoot) {
        flags |= A222PLL_FLAG_FORCED_ROOT;
    }

    outState->AbiVersion = A222PLL_ABI_VERSION;
    outState->Size = (UINT32)sizeof(A222PLL_STATE);
    outState->CurrentFreqMHz = A222PllDecodeFreqMHz(curCtrl, curFrac);
    outState->BootFreqMHz = A222PllDecodeFreqMHz(
        devCtx->Votes.BootPll1Ctrl,
        devCtx->Votes.BootPll1Frac
    );
    outState->RawPll1Ctrl = curCtrl;
    outState->RawBypass0 = curBypass0;
    outState->RawLockStatus = curLock;
    outState->ActiveVotes = devCtx->Votes.ActiveVotes;
    outState->Flags = flags;
}

static BOOLEAN A222PllIsRequestAuthorized(
    _In_ WDFREQUEST request,
    _In_opt_ const A222PLL_FILE_CONTEXT *fileCtx
) {
    if (WdfRequestGetRequestorMode(request) == KernelMode) {
        return TRUE;
    }
    if (fileCtx != NULL && fileCtx->IsAuthorized) {
        return TRUE;
    }
    return FALSE;
}

_Use_decl_annotations_
static VOID EvtFileCreate(
    WDFDEVICE device,
    WDFREQUEST request,
    WDFFILEOBJECT fileObject
) {
    UNREFERENCED_PARAMETER(device);

    A222PLL_FILE_CONTEXT *fileCtx = A222PllGetFileContext(fileObject);
    fileCtx->Has2GVote = A222PLL_FALSE;
    fileCtx->VoteGeneration = 0u;
    fileCtx->IsAuthorized = FALSE;

    if (WdfRequestGetRequestorMode(request) == KernelMode) {
        fileCtx->IsAuthorized = TRUE;
    } else {
        WDF_REQUEST_PARAMETERS params;
        WDF_REQUEST_PARAMETERS_INIT(&params);
        WdfRequestGetParameters(request, &params);

        PIO_SECURITY_CONTEXT secCtx = params.Parameters.Create.SecurityContext;
        if (secCtx != NULL && secCtx->AccessState != NULL) {
            PSECURITY_SUBJECT_CONTEXT subjCtx = &secCtx->AccessState->SubjectSecurityContext;
            SeLockSubjectContext(subjCtx);
            PACCESS_TOKEN token = SeQuerySubjectContextToken(subjCtx);
            if (token != NULL && SeTokenIsAdmin(token)) {
                fileCtx->IsAuthorized = TRUE;
            }
            SeUnlockSubjectContext(subjCtx);
        }
    }

    if (!fileCtx->IsAuthorized) {
        A222PllLogError("Unauthorized non-admin open rejected\n");
        WdfRequestComplete(request, STATUS_ACCESS_DENIED);
        return;
    }

    WdfRequestComplete(request, STATUS_SUCCESS);
}

static VOID A222PllReleaseFileVote(
    _In_ WDFFILEOBJECT fileObject,
    _In_ PCSTR reason
) {
    UNREFERENCED_PARAMETER(reason);

    WDFDEVICE device = WdfFileObjectGetDevice(fileObject);
    A222PLL_DEVICE_CONTEXT *devCtx = A222PllGetDeviceContext(device);
    A222PLL_FILE_CONTEXT *fileCtx = A222PllGetFileContext(fileObject);

    WdfWaitLockAcquire(devCtx->Lock, NULL);

    A222PllAction action = A222PllVoteRelease2G(
        &devCtx->Votes,
        &fileCtx->Has2GVote,
        &fileCtx->VoteGeneration
    );
    if (action == A222PLL_ACTION_SWITCH_TO_1G && devCtx->MmioBase != NULL) {
        A222PllLogInfo("%s released last 2G vote; dropping NIC_PLL1 to 1000 MHz\n", reason);
        (VOID)A222PllSwitchHardware(devCtx, A222PLL_CTRL_1G);
    }

    WdfWaitLockRelease(devCtx->Lock);
}

_Use_decl_annotations_
static VOID EvtFileCleanup(
    WDFFILEOBJECT fileObject
) {
    A222PllReleaseFileVote(fileObject, "File cleanup");
}

_Use_decl_annotations_
static VOID EvtFileClose(
    WDFFILEOBJECT fileObject
) {
    A222PllReleaseFileVote(fileObject, "File close");
}

_Use_decl_annotations_
static VOID EvtIoDeviceControl(
    WDFQUEUE queue,
    WDFREQUEST request,
    size_t outputBufferLength,
    size_t inputBufferLength,
    ULONG ioControlCode
) {
    UNREFERENCED_PARAMETER(inputBufferLength);

    WDFDEVICE device = WdfIoQueueGetDevice(queue);
    A222PLL_DEVICE_CONTEXT *devCtx = A222PllGetDeviceContext(device);
    WDFFILEOBJECT fileObject = WdfRequestGetFileObject(request);
    A222PLL_FILE_CONTEXT *fileCtx = (fileObject != NULL)
        ? A222PllGetFileContext(fileObject)
        : NULL;

    if (!A222PllIsRequestAuthorized(request, fileCtx)) {
        WdfRequestComplete(request, STATUS_ACCESS_DENIED);
        return;
    }

    NTSTATUS status = STATUS_INVALID_DEVICE_REQUEST;
    size_t bytesReturned = 0u;

    WdfWaitLockAcquire(devCtx->Lock, NULL);

    if (devCtx->MmioBase == NULL) {
        WdfWaitLockRelease(devCtx->Lock);
        WdfRequestComplete(request, STATUS_DEVICE_NOT_READY);
        return;
    }

    switch (ioControlCode) {
    case IOCTL_A222PLL_QUERY_STATE: {
        if (outputBufferLength < sizeof(A222PLL_STATE)) {
            status = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        A222PLL_STATE *outState = NULL;
        status = WdfRequestRetrieveOutputBuffer(
            request,
            sizeof(A222PLL_STATE),
            (PVOID *)&outState,
            NULL
        );
        if (NT_SUCCESS(status)) {
            A222PllFillStateLocked(devCtx, outState);
            bytesReturned = sizeof(A222PLL_STATE);
        }
        break;
    }

    case IOCTL_A222PLL_ACQUIRE_2G: {
        if (fileCtx == NULL) {
            status = STATUS_INVALID_DEVICE_STATE;
            break;
        }
        A222PllAction action = A222PllVoteAcquire2G(
            &devCtx->Votes,
            &fileCtx->Has2GVote,
            &fileCtx->VoteGeneration
        );
        if (action == A222PLL_ACTION_UNSUPPORTED) {
            status = STATUS_NOT_SUPPORTED;
        } else if (action == A222PLL_ACTION_SWITCH_TO_2G) {
            status = A222PllSwitchHardware(devCtx, A222PLL_CTRL_2G);
            if (!NT_SUCCESS(status)) {
                A222PllVoteRollbackAcquire2G(
                    &devCtx->Votes,
                    &fileCtx->Has2GVote,
                    &fileCtx->VoteGeneration
                );
            }
        } else {
            // Idempotent repeat acquire: verify hardware did not drop back to 1G
            // (e.g., S3/S4 reset before D0Entry or firmware glitch) and repair if needed.
            ULONG curCtrl = A222PllReadReg(devCtx, A222PLL_REG_PLL1_CTRL);
            ULONG curFrac = A222PllReadReg(devCtx, A222PLL_REG_PLL1_FRAC);
            if (A222PllVoteRestoreAfterResume(&devCtx->Votes, curCtrl, curFrac) ==
                A222PLL_ACTION_SWITCH_TO_2G) {
                status = A222PllSwitchHardware(devCtx, A222PLL_CTRL_2G);
            } else {
                status = STATUS_SUCCESS;
            }
        }

        if (NT_SUCCESS(status) && outputBufferLength >= sizeof(A222PLL_STATE)) {
            A222PLL_STATE *outState = NULL;
            if (NT_SUCCESS(WdfRequestRetrieveOutputBuffer(
                    request,
                    sizeof(A222PLL_STATE),
                    (PVOID *)&outState,
                    NULL))) {
                A222PllFillStateLocked(devCtx, outState);
                bytesReturned = sizeof(A222PLL_STATE);
            }
        }
        break;
    }

    case IOCTL_A222PLL_RELEASE_2G: {
        if (fileCtx == NULL) {
            status = STATUS_INVALID_DEVICE_STATE;
            break;
        }
        A222PllAction action = A222PllVoteRelease2G(
            &devCtx->Votes,
            &fileCtx->Has2GVote,
            &fileCtx->VoteGeneration
        );
        if (action == A222PLL_ACTION_SWITCH_TO_1G) {
            status = A222PllSwitchHardware(devCtx, A222PLL_CTRL_1G);
        } else {
            status = STATUS_SUCCESS;
        }

        if (NT_SUCCESS(status) && outputBufferLength >= sizeof(A222PLL_STATE)) {
            A222PLL_STATE *outState = NULL;
            if (NT_SUCCESS(WdfRequestRetrieveOutputBuffer(
                    request,
                    sizeof(A222PLL_STATE),
                    (PVOID *)&outState,
                    NULL))) {
                A222PllFillStateLocked(devCtx, outState);
                bytesReturned = sizeof(A222PLL_STATE);
            }
        }
        break;
    }

    default:
        status = STATUS_INVALID_DEVICE_REQUEST;
        break;
    }

    WdfWaitLockRelease(devCtx->Lock);
    WdfRequestCompleteWithInformation(request, status, bytesReturned);
}

_Use_decl_annotations_
static NTSTATUS EvtDevicePrepareHardware(
    WDFDEVICE device,
    WDFCMRESLIST resourcesRaw,
    WDFCMRESLIST resourcesTranslated
) {
    UNREFERENCED_PARAMETER(resourcesRaw);

    A222PLL_DEVICE_CONTEXT *devCtx = A222PllGetDeviceContext(device);
    BOOLEAN acquiredSingleton = FALSE;

    if (!devCtx->OwnsSubctrlSingleton) {
        if (InterlockedCompareExchange(&gSubctrlActive, 1, 0) != 0) {
            A222PllLogError(
                "Another a222pll instance already owns NIC_SUBCTRL; refusing duplicate start\n"
            );
            return STATUS_CONFLICTING_ADDRESSES;
        }
        devCtx->OwnsSubctrlSingleton = TRUE;
        acquiredSingleton = TRUE;
    }

    NTSTATUS status = STATUS_SUCCESS;
    BOOLEAN foundMemory = FALSE;
    PHYSICAL_ADDRESS physAddr;
    physAddr.QuadPart = 0;
    SIZE_T mmioLen = 0u;

    ULONG count = (resourcesTranslated != NULL)
        ? WdfCmResourceListGetCount(resourcesTranslated)
        : 0u;
    for (ULONG i = 0u; i < count; i++) {
        PCM_PARTIAL_RESOURCE_DESCRIPTOR desc =
            WdfCmResourceListGetDescriptor(resourcesTranslated, i);
        if (desc->Type == CmResourceTypeMemory &&
            desc->u.Memory.Length >= A222PLL_MIN_MMIO_SIZE) {
            physAddr = desc->u.Memory.Start;
            mmioLen = desc->u.Memory.Length;
            foundMemory = TRUE;
            break;
        }
    }

    BOOLEAN forcedRoot = FALSE;
    if (count == 0u) {
        // Forced Root mode (ROOT\A222PLL): enforce ARM64 Hi1620 TSV110 MIDR guard
        // before mapping fixed NIC_SUBCTRL physical address.
#ifdef _M_ARM64
        UINT64 midr = _ReadStatusReg(ARM64_MIDR_EL1);
        if (!A222PllIsHi1620Midr(midr)) {
            A222PllLogError(
                "Forced ROOT mode rejected: MIDR_EL1=0x%016llx is not Hi1620 TSV110\n",
                (unsigned long long)midr
            );
            status = STATUS_DEVICE_DOES_NOT_EXIST;
            goto fail;
        }
        physAddr.QuadPart = (LONGLONG)A222PLL_SUBCTRL_PA;
        mmioLen = A222PLL_SUBCTRL_SIZE;
        forcedRoot = TRUE;
#else
        A222PllLogError("Forced ROOT mode rejected on non-ARM64 platform\n");
        status = STATUS_DEVICE_DOES_NOT_EXIST;
        goto fail;
#endif
    } else if (!foundMemory) {
        A222PllLogError(
            "PnP resource list (%lu entries) missing valid MMIO resource (>= 0x%x bytes)\n",
            count,
            A222PLL_MIN_MMIO_SIZE
        );
        status = STATUS_DEVICE_CONFIGURATION_ERROR;
        goto fail;
    }

    PVOID mapped = MmMapIoSpaceEx(
        physAddr,
        mmioLen,
        PAGE_READWRITE | PAGE_NOCACHE
    );
    if (mapped == NULL) {
        A222PllLogError(
            "MmMapIoSpaceEx failed for PA=0x%llx len=0x%Ix\n",
            (unsigned long long)physAddr.QuadPart,
            mmioLen
        );
        status = STATUS_INSUFFICIENT_RESOURCES;
        goto fail;
    }

    WdfWaitLockAcquire(devCtx->Lock, NULL);
    devCtx->MmioBase = mapped;
    devCtx->MmioLength = mmioLen;

    ULONG bootCtrl = A222PllReadReg(devCtx, A222PLL_REG_PLL1_CTRL);
    ULONG bootFrac = A222PllReadReg(devCtx, A222PLL_REG_PLL1_FRAC);
    ULONG lockStatus = A222PllReadReg(devCtx, A222PLL_REG_PLL_LOCK);

    if (forcedRoot) {
        if (!A222PllIsKnownConfig(bootCtrl, bootFrac) ||
            (lockStatus & A222PLL_LOCK_MIN_MASK) != A222PLL_LOCK_MIN_MASK) {
            A222PllLogError(
                "Forced ROOT validation failed: ctrl=0x%08lx frac=0x%08lx lock=0x%08lx\n",
                bootCtrl,
                bootFrac,
                lockStatus
            );
            devCtx->MmioBase = NULL;
            devCtx->MmioLength = 0u;
            WdfWaitLockRelease(devCtx->Lock);
            MmUnmapIoSpace(mapped, mmioLen);
            status = STATUS_DEVICE_DOES_NOT_EXIST;
            goto fail;
        }
    }

    A222PllVoteReinit(
        &devCtx->Votes,
        bootCtrl,
        bootFrac,
        forcedRoot ? A222PLL_TRUE : A222PLL_FALSE
    );

    WdfWaitLockRelease(devCtx->Lock);

    A222PllLogInfo(
        "Initialized (%s): PA=0x%llx len=0x%Ix bootCtrl=0x%08lx (%u MHz) lock=0x%08lx canSwitch=%u gen=%u\n",
        forcedRoot ? "Forced ROOT\\A222PLL" : "ACPI\\DIXY9201",
        (unsigned long long)physAddr.QuadPart,
        mmioLen,
        bootCtrl,
        A222PllDecodeFreqMHz(bootCtrl, bootFrac),
        lockStatus,
        devCtx->Votes.CanSwitch ? 1u : 0u,
        devCtx->Votes.Generation
    );

    return STATUS_SUCCESS;

fail:
    if (acquiredSingleton && devCtx->OwnsSubctrlSingleton) {
        devCtx->OwnsSubctrlSingleton = FALSE;
        InterlockedExchange(&gSubctrlActive, 0);
    }
    return status;
}

_Use_decl_annotations_
static NTSTATUS EvtDeviceReleaseHardware(
    WDFDEVICE device,
    WDFCMRESLIST resourcesTranslated
) {
    UNREFERENCED_PARAMETER(resourcesTranslated);

    A222PLL_DEVICE_CONTEXT *devCtx = A222PllGetDeviceContext(device);

    WdfWaitLockAcquire(devCtx->Lock, NULL);

    if (devCtx->MmioBase != NULL) {
        if (A222PllVoteNeedReleaseOnTeardown(&devCtx->Votes) == A222PLL_ACTION_SWITCH_TO_1G) {
            A222PllLogInfo("ReleaseHardware: restoring NIC_PLL1 to boot 1000 MHz\n");
            (VOID)A222PllSwitchHardware(devCtx, A222PLL_CTRL_1G);
        }
        MmUnmapIoSpace(devCtx->MmioBase, devCtx->MmioLength);
        devCtx->MmioBase = NULL;
        devCtx->MmioLength = 0u;
    }

    A222PllVoteAdvanceGeneration(&devCtx->Votes);
    WdfWaitLockRelease(devCtx->Lock);

    if (devCtx->OwnsSubctrlSingleton) {
        devCtx->OwnsSubctrlSingleton = FALSE;
        InterlockedExchange(&gSubctrlActive, 0);
    }

    return STATUS_SUCCESS;
}

_Use_decl_annotations_
static NTSTATUS EvtDeviceD0Entry(
    WDFDEVICE device,
    WDF_POWER_DEVICE_STATE previousState
) {
    if (previousState == WdfPowerDeviceD3Final) {
        return STATUS_SUCCESS;
    }

    A222PLL_DEVICE_CONTEXT *devCtx = A222PllGetDeviceContext(device);

    WdfWaitLockAcquire(devCtx->Lock, NULL);

    if (devCtx->MmioBase != NULL) {
        ULONG curCtrl = A222PllReadReg(devCtx, A222PLL_REG_PLL1_CTRL);
        ULONG curFrac = A222PllReadReg(devCtx, A222PLL_REG_PLL1_FRAC);
        if (A222PllVoteRestoreAfterResume(&devCtx->Votes, curCtrl, curFrac) ==
            A222PLL_ACTION_SWITCH_TO_2G) {
            A222PllLogInfo(
                "D0Entry resume: ActiveVotes=%u but NIC_PLL1 dropped to 1000 MHz; restoring 2000 MHz\n",
                devCtx->Votes.ActiveVotes
            );
            NTSTATUS swStatus = A222PllSwitchHardware(devCtx, A222PLL_CTRL_2G);
            if (!NT_SUCCESS(swStatus)) {
                A222PllLogError("D0Entry restore to 2000 MHz failed: 0x%08lx\n", swStatus);
            }
        }
    }

    WdfWaitLockRelease(devCtx->Lock);
    return STATUS_SUCCESS;
}

_Use_decl_annotations_
static NTSTATUS EvtDeviceQueryStop(
    WDFDEVICE device
) {
    A222PLL_DEVICE_CONTEXT *devCtx = A222PllGetDeviceContext(device);

    WdfWaitLockAcquire(devCtx->Lock, NULL);
    BOOLEAN busy = (devCtx->Votes.CanSwitch &&
                    !devCtx->Votes.BootWas2G &&
                    devCtx->Votes.ActiveVotes > 0u)
        ? TRUE : FALSE;
    WdfWaitLockRelease(devCtx->Lock);

    if (busy) {
        A222PllLogInfo("QueryStop rejected: NIC_PLL1 has active 2G votes\n");
        return STATUS_UNSUCCESSFUL;
    }
    return STATUS_SUCCESS;
}

_Use_decl_annotations_
static NTSTATUS EvtDeviceD0Exit(
    WDFDEVICE device,
    WDF_POWER_DEVICE_STATE targetState
) {
    if (targetState != WdfPowerDeviceD3Final) {
        return STATUS_SUCCESS;
    }

    A222PLL_DEVICE_CONTEXT *devCtx = A222PllGetDeviceContext(device);

    WdfWaitLockAcquire(devCtx->Lock, NULL);
    if (devCtx->MmioBase != NULL &&
        A222PllVoteNeedReleaseOnTeardown(&devCtx->Votes) == A222PLL_ACTION_SWITCH_TO_1G) {
        A222PllLogInfo("D0Exit(D3Final): restoring NIC_PLL1 to boot 1000 MHz\n");
        (VOID)A222PllSwitchHardware(devCtx, A222PLL_CTRL_1G);
    }
    WdfWaitLockRelease(devCtx->Lock);
    return STATUS_SUCCESS;
}

_Use_decl_annotations_
static NTSTATUS EvtDriverDeviceAdd(
    WDFDRIVER driver,
    PWDFDEVICE_INIT deviceInit
) {
    UNREFERENCED_PARAMETER(driver);

    // Enforce device-level security on relative/namespace opens. SDDL
    // ("D:P(A;;GA;;;SY)(A;;GA;;;BA)") is specified in a222pll.inx [A222Pll_HW.AddReg]
    // rather than WdfDeviceInitAssignSDDLString (which fails with
    // STATUS_INVALID_DEVICE_REQUEST on unnamed KMDF FDOs), backed by
    // EvtFileCreate SeTokenIsAdmin() verification.
    WdfDeviceInitSetCharacteristics(deviceInit, FILE_DEVICE_SECURE_OPEN, TRUE);

    WDF_PNPPOWER_EVENT_CALLBACKS pnpCallbacks;
    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnpCallbacks);
    pnpCallbacks.EvtDevicePrepareHardware = EvtDevicePrepareHardware;
    pnpCallbacks.EvtDeviceReleaseHardware = EvtDeviceReleaseHardware;
    pnpCallbacks.EvtDeviceQueryStop = EvtDeviceQueryStop;
    pnpCallbacks.EvtDeviceD0Entry = EvtDeviceD0Entry;
    pnpCallbacks.EvtDeviceD0Exit = EvtDeviceD0Exit;
    WdfDeviceInitSetPnpPowerEventCallbacks(deviceInit, &pnpCallbacks);

    WDF_FILEOBJECT_CONFIG fileConfig;
    WDF_FILEOBJECT_CONFIG_INIT(
        &fileConfig,
        EvtFileCreate,
        EvtFileClose,
        EvtFileCleanup
    );
    WDF_OBJECT_ATTRIBUTES fileAttrs;
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&fileAttrs, A222PLL_FILE_CONTEXT);
    WdfDeviceInitSetFileObjectConfig(deviceInit, &fileConfig, &fileAttrs);

    WDF_OBJECT_ATTRIBUTES deviceAttrs;
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&deviceAttrs, A222PLL_DEVICE_CONTEXT);

    WDFDEVICE device = NULL;
    NTSTATUS status = WdfDeviceCreate(&deviceInit, &deviceAttrs, &device);
    if (!NT_SUCCESS(status)) {
        A222PllLogError("WdfDeviceCreate failed: 0x%08lx\n", status);
        return status;
    }

    A222PLL_DEVICE_CONTEXT *devCtx = A222PllGetDeviceContext(device);

    WDF_OBJECT_ATTRIBUTES lockAttrs;
    WDF_OBJECT_ATTRIBUTES_INIT(&lockAttrs);
    lockAttrs.ParentObject = device;
    status = WdfWaitLockCreate(&lockAttrs, &devCtx->Lock);
    if (!NT_SUCCESS(status)) {
        A222PllLogError("WdfWaitLockCreate failed: 0x%08lx\n", status);
        return status;
    }

    status = WdfDeviceCreateDeviceInterface(
        device,
        &GUID_DEVINTERFACE_A222_NIC_PLL,
        NULL
    );
    if (!NT_SUCCESS(status)) {
        A222PllLogError("WdfDeviceCreateDeviceInterface failed: 0x%08lx\n", status);
        return status;
    }

    WDF_IO_QUEUE_CONFIG queueConfig;
    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&queueConfig, WdfIoQueueDispatchSequential);
    queueConfig.PowerManaged = WdfTrue;
    queueConfig.EvtIoDeviceControl = EvtIoDeviceControl;

    WDF_OBJECT_ATTRIBUTES queueAttrs;
    WDF_OBJECT_ATTRIBUTES_INIT(&queueAttrs);
    queueAttrs.ExecutionLevel = WdfExecutionLevelPassive;

    status = WdfIoQueueCreate(device, &queueConfig, &queueAttrs, NULL);
    if (!NT_SUCCESS(status)) {
        A222PllLogError("WdfIoQueueCreate failed: 0x%08lx\n", status);
        return status;
    }

    return STATUS_SUCCESS;
}

_Use_decl_annotations_
__declspec(code_seg("INIT"))
NTSTATUS DriverEntry(
    PDRIVER_OBJECT driverObject,
    PUNICODE_STRING registryPath
) {
    WDF_DRIVER_CONFIG config;
    WDF_DRIVER_CONFIG_INIT(&config, EvtDriverDeviceAdd);
    config.DriverPoolTag = 'llP2';

    NTSTATUS status = WdfDriverCreate(
        driverObject,
        registryPath,
        WDF_NO_OBJECT_ATTRIBUTES,
        &config,
        WDF_NO_HANDLE
    );
    if (!NT_SUCCESS(status)) {
        A222PllLogError("WdfDriverCreate failed: 0x%08lx\n", status);
    }
    return status;
}
