// SPDX-License-Identifier: AGPL-3.0-or-later

#include "precomp.h"

#include <initguid.h>
#include "a222pll_ioctl.h"

#include "adapter.h"
#include "device.h"
#include "hw_init.h"
#include "pll_client.h"
#include "trace.h"

C_ASSERT(sizeof(A222PLL_STATE) == 36);

// Standard WDK GUID_DEVICE_INTERFACE_ARRIVAL ({cb3a4004-46f0-11d0-b08f-00609713053f})
static const GUID kA222GuidDeviceInterfaceArrival = {
    0xcb3a4004u, 0x46f0u, 0x11d0u,
    { 0xb0u, 0x8fu, 0x00u, 0x60u, 0x97u, 0x13u, 0x05u, 0x3fu }
};

#define A222_PLL_IOCTL_TIMEOUT_MS 2000u

typedef struct _A222_PLL_TARGET_CONTEXT {
    A222_ADAPTER *Adapter;
} A222_PLL_TARGET_CONTEXT;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(A222_PLL_TARGET_CONTEXT, A222PllGetTargetContext);

static EVT_WDF_IO_TARGET_QUERY_REMOVE EvtPllTargetQueryRemove;
static EVT_WDF_IO_TARGET_REMOVE_CANCELED EvtPllTargetRemoveCanceled;
static EVT_WDF_IO_TARGET_REMOVE_COMPLETE EvtPllTargetRemoveComplete;
static EVT_WDF_WORKITEM EvtPllReconnectWorkItem;
static DRIVER_NOTIFICATION_CALLBACK_ROUTINE EvtPllInterfaceChange;

static NTSTATUS A222PllOpenTargetByNameLocked(
    _In_ A222_ADAPTER *adapter,
    _In_ PCUNICODE_STRING symbolicLinkName
) {
    A222_PLL_CLIENT *client = &adapter->PllClient;
    if (client->Target != NULL) {
        return STATUS_SUCCESS;
    }

    WDF_OBJECT_ATTRIBUTES targetAttrs;
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&targetAttrs, A222_PLL_TARGET_CONTEXT);
    targetAttrs.ParentObject = adapter->WdfDevice;

    WDFIOTARGET target = NULL;
    NTSTATUS status = WdfIoTargetCreate(adapter->WdfDevice, &targetAttrs, &target);
    if (!NT_SUCCESS(status)) {
        A222LogError("A222PllClient: WdfIoTargetCreate failed: 0x%08lx\n", status);
        return status;
    }

    A222PllGetTargetContext(target)->Adapter = adapter;

    WDF_IO_TARGET_OPEN_PARAMS openParams;
    WDF_IO_TARGET_OPEN_PARAMS_INIT_OPEN_BY_NAME(
        &openParams,
        symbolicLinkName,
        FILE_READ_DATA | FILE_WRITE_DATA
    );
    openParams.ShareAccess = FILE_SHARE_READ | FILE_SHARE_WRITE;
    openParams.EvtIoTargetQueryRemove = EvtPllTargetQueryRemove;
    openParams.EvtIoTargetRemoveCanceled = EvtPllTargetRemoveCanceled;
    openParams.EvtIoTargetRemoveComplete = EvtPllTargetRemoveComplete;

    status = WdfIoTargetOpen(target, &openParams);
    if (!NT_SUCCESS(status)) {
        A222LogError("A222PllClient: WdfIoTargetOpen failed: 0x%08lx\n", status);
        WdfObjectDelete(target);
        return status;
    }

    client->Target = target;
    client->Removing = FALSE;
    client->VoteHeld = FALSE;
    client->LastBootWas2G = FALSE;

    A222LogInfo("Connected to a222pll helper driver\n");
    return STATUS_SUCCESS;
}

static NTSTATUS A222PllConnectExistingLocked(
    _In_ A222_ADAPTER *adapter
) {
    A222_PLL_CLIENT *client = &adapter->PllClient;
    if (client->Target != NULL) {
        return STATUS_SUCCESS;
    }

    PZZWSTR symLinkList = NULL;
    NTSTATUS status = IoGetDeviceInterfaces(
        &GUID_DEVINTERFACE_A222_NIC_PLL,
        NULL,
        0u,
        &symLinkList
    );
    if (!NT_SUCCESS(status) || symLinkList == NULL) {
        return STATUS_DEVICE_NOT_CONNECTED;
    }

    NTSTATUS openStatus = STATUS_DEVICE_NOT_CONNECTED;
    for (PCWSTR cur = symLinkList; cur[0] != L'\0'; cur += wcslen(cur) + 1u) {
        UNICODE_STRING linkName;
        RtlInitUnicodeString(&linkName, cur);
        openStatus = A222PllOpenTargetByNameLocked(adapter, &linkName);
        if (NT_SUCCESS(openStatus)) {
            break;
        }
    }

    ExFreePool(symLinkList);
    return openStatus;
}

static NTSTATUS A222PllSendQueryStateLocked(
    _In_ WDFIOTARGET target,
    _Out_ A222PLL_STATE *state
) {
    RtlZeroMemory(state, sizeof(*state));

    WDF_MEMORY_DESCRIPTOR outDesc;
    WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&outDesc, state, sizeof(*state));

    WDF_REQUEST_SEND_OPTIONS sendOpts;
    WDF_REQUEST_SEND_OPTIONS_INIT(&sendOpts, WDF_REQUEST_SEND_OPTION_TIMEOUT);
    WDF_REQUEST_SEND_OPTIONS_SET_TIMEOUT(
        &sendOpts,
        WDF_REL_TIMEOUT_IN_MS(A222_PLL_IOCTL_TIMEOUT_MS)
    );

    ULONG_PTR bytesReturned = 0u;
    NTSTATUS status = WdfIoTargetSendIoctlSynchronously(
        target,
        NULL,
        IOCTL_A222PLL_QUERY_STATE,
        NULL,
        &outDesc,
        &sendOpts,
        &bytesReturned
    );
    if (!NT_SUCCESS(status)) {
        return status;
    }
    if (bytesReturned < sizeof(*state) ||
        state->AbiVersion != A222PLL_ABI_VERSION ||
        state->Size != sizeof(*state)) {
        return STATUS_REVISION_MISMATCH;
    }
    return STATUS_SUCCESS;
}

_Use_decl_annotations_
static NTSTATUS EvtPllTargetQueryRemove(
    WDFIOTARGET ioTarget
) {
    A222_PLL_TARGET_CONTEXT *targetCtx = A222PllGetTargetContext(ioTarget);
    A222_ADAPTER *adapter = (targetCtx != NULL) ? targetCtx->Adapter : NULL;

    if (adapter != NULL) {
        // Lock ordering: MacStateLock (outer) -> PllClient.Lock (inner).
        // Drop MAC to <=10G first and release our 2G vote before closing the target.
        A222OnPllHelperRemoving(adapter);

        A222_PLL_CLIENT *client = &adapter->PllClient;
        if (client->Lock != NULL) {
            WdfWaitLockAcquire(client->Lock, NULL);
            if (client->Target == ioTarget) {
                client->Removing = TRUE;
            }
            WdfWaitLockRelease(client->Lock);
        }
    }

    WdfIoTargetCloseForQueryRemove(ioTarget);
    return STATUS_SUCCESS;
}

_Use_decl_annotations_
static VOID EvtPllTargetRemoveCanceled(
    WDFIOTARGET ioTarget
) {
    A222_PLL_TARGET_CONTEXT *targetCtx = A222PllGetTargetContext(ioTarget);
    A222_ADAPTER *adapter = (targetCtx != NULL) ? targetCtx->Adapter : NULL;

    if (adapter == NULL || adapter->PllClient.Lock == NULL) {
        return;
    }

    A222_PLL_CLIENT *client = &adapter->PllClient;

    WdfWaitLockAcquire(client->Lock, NULL);
    BOOLEAN stillTracked = (client->Initialized && client->Target == ioTarget) ? TRUE : FALSE;
    if (stillTracked) {
        WdfObjectReference(ioTarget);
    }
    WdfWaitLockRelease(client->Lock);
    if (!stillTracked) {
        return;
    }

    WDF_IO_TARGET_OPEN_PARAMS openParams;
    WDF_IO_TARGET_OPEN_PARAMS_INIT_REOPEN(&openParams);
    NTSTATUS status = WdfIoTargetOpen(ioTarget, &openParams);

    BOOLEAN shouldDelete = FALSE;
    BOOLEAN closeOrphan = FALSE;
    WdfWaitLockAcquire(client->Lock, NULL);
    if (client->Initialized && client->Target == ioTarget) {
        if (NT_SUCCESS(status)) {
            client->Removing = FALSE;
            if (client->ReconnectWorkItem != NULL) {
                WdfWorkItemEnqueue(client->ReconnectWorkItem);
            }
        } else {
            client->Target = NULL;
            client->VoteHeld = FALSE;
            client->LastBootWas2G = FALSE;
            client->Removing = FALSE;
            shouldDelete = TRUE;
        }
    } else if (NT_SUCCESS(status)) {
        closeOrphan = TRUE;
    }
    WdfWaitLockRelease(client->Lock);

    if (shouldDelete) {
        A222LogError("A222PllClient: REOPEN after RemoveCanceled failed: 0x%08lx\n", status);
        WdfIoTargetClose(ioTarget);
        WdfObjectDelete(ioTarget);
    } else if (closeOrphan) {
        WdfIoTargetClose(ioTarget);
    }

    WdfObjectDereference(ioTarget);
}

_Use_decl_annotations_
static VOID EvtPllTargetRemoveComplete(
    WDFIOTARGET ioTarget
) {
    A222_PLL_TARGET_CONTEXT *targetCtx = A222PllGetTargetContext(ioTarget);
    A222_ADAPTER *adapter = (targetCtx != NULL) ? targetCtx->Adapter : NULL;

    BOOLEAN shouldDelete = FALSE;
    if (adapter != NULL && adapter->PllClient.Lock != NULL) {
        A222_PLL_CLIENT *client = &adapter->PllClient;
        WdfWaitLockAcquire(client->Lock, NULL);
        if (client->Target == ioTarget) {
            client->Target = NULL;
            client->VoteHeld = FALSE;
            client->LastBootWas2G = FALSE;
            client->Removing = FALSE;
            shouldDelete = TRUE;
        }
        WdfWaitLockRelease(client->Lock);
    }

    // Always close the underlying handle in RemoveComplete. Only the single owner
    // that transitioned client->Target from ioTarget -> NULL deletes the object.
    WdfIoTargetClose(ioTarget);
    if (shouldDelete) {
        A222LogInfo("Disconnected from a222pll helper driver\n");
        WdfObjectDelete(ioTarget);
        if (adapter != NULL) {
            // Ensure surprise removal (which bypasses EvtPllTargetQueryRemove)
            // still downgrades MAC speed below 25G and sets SpeedCappedByPllPolicy.
            // Lock ordering is preserved because client->Lock was released above.
            A222OnPllHelperRemoving(adapter);
        }
    }
}

_Use_decl_annotations_
static VOID EvtPllReconnectWorkItem(
    WDFWORKITEM workItem
) {
    WDFDEVICE device = (WDFDEVICE)WdfWorkItemGetParentObject(workItem);
    if (device == NULL) {
        return;
    }

    A222_DEVICE *devCtx = A222GetDeviceContext(device);
    A222_ADAPTER *adapter = (devCtx != NULL) ? devCtx->Adapter : NULL;
    if (adapter == NULL || adapter->PllClient.Lock == NULL) {
        return;
    }

    WdfWaitLockAcquire(adapter->PllClient.Lock, NULL);
    if (!adapter->PllClient.Initialized) {
        WdfWaitLockRelease(adapter->PllClient.Lock);
        return;
    }
    NTSTATUS status = A222PllConnectExistingLocked(adapter);
    BOOLEAN connected = (adapter->PllClient.Target != NULL && !adapter->PllClient.Removing)
        ? TRUE : FALSE;
    WdfWaitLockRelease(adapter->PllClient.Lock);

    if (NT_SUCCESS(status) && connected) {
        A222OnPllHelperArrived(adapter);
    }
}

_Use_decl_annotations_
static NTSTATUS EvtPllInterfaceChange(
    PVOID notificationStructure,
    PVOID context
) {
    PDEVICE_INTERFACE_CHANGE_NOTIFICATION notify =
        (PDEVICE_INTERFACE_CHANGE_NOTIFICATION)notificationStructure;
    A222_ADAPTER *adapter = (A222_ADAPTER *)context;

    if (adapter == NULL || notify == NULL || adapter->PllClient.Lock == NULL) {
        return STATUS_SUCCESS;
    }

    if (RtlEqualMemory(&notify->Event, &kA222GuidDeviceInterfaceArrival, sizeof(GUID))) {
        WdfWaitLockAcquire(adapter->PllClient.Lock, NULL);
        if (adapter->PllClient.Initialized && adapter->PllClient.ReconnectWorkItem != NULL) {
            WdfWorkItemEnqueue(adapter->PllClient.ReconnectWorkItem);
        }
        WdfWaitLockRelease(adapter->PllClient.Lock);
    }

    return STATUS_SUCCESS;
}

_Use_decl_annotations_
NTSTATUS A222PllClientInit(
    A222_ADAPTER *adapter
) {
    A222_PLL_CLIENT *client = &adapter->PllClient;
    if (client->Initialized) {
        return STATUS_SUCCESS;
    }

    // Preserve Lock across PnP Stop/Start cycles; it is parented to adapter->WdfDevice
    // and never manually deleted in A222PllClientCleanup so racing EvtPllTarget* callbacks
    // cannot UAF the lock.
    WDFWAITLOCK existingLock = client->Lock;
    RtlZeroMemory(client, sizeof(*client));
    client->Lock = existingLock;

    NTSTATUS status = STATUS_SUCCESS;
    if (client->Lock == NULL) {
        WDF_OBJECT_ATTRIBUTES lockAttrs;
        WDF_OBJECT_ATTRIBUTES_INIT(&lockAttrs);
        lockAttrs.ParentObject = adapter->WdfDevice;
        status = WdfWaitLockCreate(&lockAttrs, &client->Lock);
        if (!NT_SUCCESS(status)) {
            A222LogError("A222PllClientInit: WdfWaitLockCreate failed: 0x%08lx\n", status);
            return status;
        }
    }

    WDF_WORKITEM_CONFIG wiConfig;
    WDF_WORKITEM_CONFIG_INIT(&wiConfig, EvtPllReconnectWorkItem);
    wiConfig.AutomaticSerialization = FALSE;

    WDF_OBJECT_ATTRIBUTES wiAttrs;
    WDF_OBJECT_ATTRIBUTES_INIT(&wiAttrs);
    wiAttrs.ParentObject = adapter->WdfDevice;
    status = WdfWorkItemCreate(&wiConfig, &wiAttrs, &client->ReconnectWorkItem);
    if (!NT_SUCCESS(status)) {
        A222LogError("A222PllClientInit: WdfWorkItemCreate failed: 0x%08lx\n", status);
        return status;
    }

    WdfWaitLockAcquire(client->Lock, NULL);
    client->Initialized = TRUE;
    WdfWaitLockRelease(client->Lock);

    // Register PnP interface notification with INCLUDE_EXISTING_INTERFACES first,
    // then synchronously connect so we neither miss a concurrent arrival nor delay
    // initial 25G policy enforcement before A222InitHardwarePf.
    PDRIVER_OBJECT drvObj = WdfDriverWdmGetDriverObject(WdfGetDriver());
    status = IoRegisterPlugPlayNotification(
        EventCategoryDeviceInterfaceChange,
        PNPNOTIFY_DEVICE_INTERFACE_INCLUDE_EXISTING_INTERFACES,
        (PVOID)&GUID_DEVINTERFACE_A222_NIC_PLL,
        drvObj,
        EvtPllInterfaceChange,
        adapter,
        &client->PnpNotificationEntry
    );
    if (!NT_SUCCESS(status)) {
        A222LogError("A222PllClientInit: IoRegisterPlugPlayNotification failed: 0x%08lx\n", status);
        client->PnpNotificationEntry = NULL;
    }

    WdfWaitLockAcquire(client->Lock, NULL);
    (VOID)A222PllConnectExistingLocked(adapter);
    WdfWaitLockRelease(client->Lock);

    return STATUS_SUCCESS;
}

_Use_decl_annotations_
VOID A222PllClientCleanup(
    A222_ADAPTER *adapter
) {
    A222_PLL_CLIENT *client = &adapter->PllClient;
    if (!client->Initialized) {
        return;
    }

    if (client->PnpNotificationEntry != NULL) {
        (VOID)IoUnregisterPlugPlayNotificationEx(client->PnpNotificationEntry);
        client->PnpNotificationEntry = NULL;
    }

    WDFWORKITEM wiToDelete = NULL;
    if (client->Lock != NULL) {
        WdfWaitLockAcquire(client->Lock, NULL);
        wiToDelete = client->ReconnectWorkItem;
        client->ReconnectWorkItem = NULL;
        WdfWaitLockRelease(client->Lock);
    }

    if (wiToDelete != NULL) {
        WdfWorkItemFlush(wiToDelete);
        WdfObjectDelete(wiToDelete);
    }

    (VOID)A222PllClientRelease2G(adapter);

    WDFIOTARGET targetToDelete = NULL;
    if (client->Lock != NULL) {
        WdfWaitLockAcquire(client->Lock, NULL);
        client->Initialized = FALSE;
        targetToDelete = client->Target;
        client->Target = NULL;
        client->VoteHeld = FALSE;
        client->LastBootWas2G = FALSE;
        client->Removing = TRUE;
        WdfWaitLockRelease(client->Lock);
    } else {
        client->Initialized = FALSE;
    }

    // WdfIoTargetClose waits synchronously for any in-flight EvtPllTarget* callback
    // to finish before we delete the target. Leave client->Lock parented to WdfDevice.
    if (targetToDelete != NULL) {
        WdfIoTargetClose(targetToDelete);
        WdfObjectDelete(targetToDelete);
    }
}

_Use_decl_annotations_
BOOLEAN A222PllClientIsConnected(
    A222_ADAPTER *adapter
) {
    A222_PLL_CLIENT *client = &adapter->PllClient;
    if (!client->Initialized || client->Lock == NULL) {
        return FALSE;
    }

    WdfWaitLockAcquire(client->Lock, NULL);
    BOOLEAN connected = (client->Target != NULL && !client->Removing) ? TRUE : FALSE;
    WdfWaitLockRelease(client->Lock);
    return connected;
}

_Use_decl_annotations_
BOOLEAN A222PllClientHasVote(
    A222_ADAPTER *adapter
) {
    A222_PLL_CLIENT *client = &adapter->PllClient;
    if (!client->Initialized || client->Lock == NULL) {
        return FALSE;
    }

    WdfWaitLockAcquire(client->Lock, NULL);
    BOOLEAN held = (client->Target != NULL && !client->Removing && client->VoteHeld)
        ? TRUE : FALSE;
    WdfWaitLockRelease(client->Lock);
    return held;
}

_Use_decl_annotations_
NTSTATUS A222PllClientQueryState(
    A222_ADAPTER *adapter,
    A222PLL_STATE *state
) {
    RtlZeroMemory(state, sizeof(*state));

    A222_PLL_CLIENT *client = &adapter->PllClient;
    if (!client->Initialized || client->Lock == NULL) {
        return STATUS_DEVICE_NOT_CONNECTED;
    }

    WdfWaitLockAcquire(client->Lock, NULL);
    if (client->Target == NULL || client->Removing) {
        WdfWaitLockRelease(client->Lock);
        return STATUS_DEVICE_NOT_CONNECTED;
    }

    NTSTATUS status = A222PllSendQueryStateLocked(client->Target, state);
    WdfWaitLockRelease(client->Lock);
    return status;
}

_Use_decl_annotations_
NTSTATUS A222PllClientAcquire2G(
    A222_ADAPTER *adapter,
    BOOLEAN *raisedFrom1G,
    BOOLEAN *bootWas2G
) {
    if (raisedFrom1G != NULL) {
        *raisedFrom1G = FALSE;
    }
    if (bootWas2G != NULL) {
        *bootWas2G = FALSE;
    }

    A222_PLL_CLIENT *client = &adapter->PllClient;
    if (!client->Initialized || client->Lock == NULL) {
        return STATUS_DEVICE_NOT_CONNECTED;
    }

    WdfWaitLockAcquire(client->Lock, NULL);
    if (client->Target == NULL || client->Removing) {
        WdfWaitLockRelease(client->Lock);
        return STATUS_DEVICE_NOT_CONNECTED;
    }

    // Always issue IOCTL_A222PLL_ACQUIRE_2G (idempotent per file handle in a222pll)
    // so PnP rebalance generation bumps and S3/S4 PLL resets are always detected and repaired.
    A222PLL_STATE beforeState;
    BOOLEAN hadBefore = NT_SUCCESS(A222PllSendQueryStateLocked(client->Target, &beforeState))
        ? TRUE : FALSE;

    A222PLL_STATE afterState;
    RtlZeroMemory(&afterState, sizeof(afterState));
    WDF_MEMORY_DESCRIPTOR outDesc;
    WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&outDesc, &afterState, sizeof(afterState));

    WDF_REQUEST_SEND_OPTIONS sendOpts;
    WDF_REQUEST_SEND_OPTIONS_INIT(&sendOpts, WDF_REQUEST_SEND_OPTION_TIMEOUT);
    WDF_REQUEST_SEND_OPTIONS_SET_TIMEOUT(
        &sendOpts,
        WDF_REL_TIMEOUT_IN_MS(A222_PLL_IOCTL_TIMEOUT_MS)
    );

    ULONG_PTR bytesReturned = 0u;
    NTSTATUS status = WdfIoTargetSendIoctlSynchronously(
        client->Target,
        NULL,
        IOCTL_A222PLL_ACQUIRE_2G,
        NULL,
        &outDesc,
        &sendOpts,
        &bytesReturned
    );
    if (NT_SUCCESS(status)) {
        client->VoteHeld = TRUE;
        BOOLEAN rose = FALSE;
        BOOLEAN boot2G = FALSE;
        if (bytesReturned >= sizeof(afterState)) {
            if (hadBefore && beforeState.CurrentFreqMHz < 2000u &&
                afterState.CurrentFreqMHz >= 2000u) {
                rose = TRUE;
            }
            if ((afterState.Flags & A222PLL_FLAG_BOOT_WAS_2G) != 0u) {
                boot2G = TRUE;
            }
        }
        client->LastBootWas2G = boot2G;
        if (raisedFrom1G != NULL) {
            *raisedFrom1G = rose;
        }
        if (bootWas2G != NULL) {
            *bootWas2G = boot2G;
        }
        A222LogInfo(
            "Acquired NIC_PLL1 2G vote (before=%u MHz after=%u MHz votes=%u rose=%u boot2G=%u)\n",
            hadBefore ? beforeState.CurrentFreqMHz : 0u,
            (bytesReturned >= sizeof(afterState)) ? afterState.CurrentFreqMHz : 0u,
            (bytesReturned >= sizeof(afterState)) ? afterState.ActiveVotes : 0u,
            rose ? 1u : 0u,
            boot2G ? 1u : 0u
        );
    } else {
        if (status == STATUS_NOT_SUPPORTED ||
            status == STATUS_DEVICE_REMOVED ||
            status == STATUS_NO_SUCH_DEVICE ||
            status == STATUS_INVALID_DEVICE_STATE) {
            client->VoteHeld = FALSE;
        }
        A222LogError("IOCTL_A222PLL_ACQUIRE_2G failed: 0x%08lx\n", status);
    }

    WdfWaitLockRelease(client->Lock);
    return status;
}

_Use_decl_annotations_
NTSTATUS A222PllClientRelease2G(
    A222_ADAPTER *adapter
) {
    A222_PLL_CLIENT *client = &adapter->PllClient;
    if (!client->Initialized || client->Lock == NULL) {
        return STATUS_SUCCESS;
    }

    WdfWaitLockAcquire(client->Lock, NULL);
    if (!client->VoteHeld) {
        WdfWaitLockRelease(client->Lock);
        return STATUS_SUCCESS;
    }

    NTSTATUS status = STATUS_SUCCESS;
    BOOLEAN clearVote = FALSE;
    if (client->Target == NULL || client->Removing) {
        clearVote = TRUE;
    } else {
        WDF_REQUEST_SEND_OPTIONS sendOpts;
        WDF_REQUEST_SEND_OPTIONS_INIT(&sendOpts, WDF_REQUEST_SEND_OPTION_TIMEOUT);
        WDF_REQUEST_SEND_OPTIONS_SET_TIMEOUT(
            &sendOpts,
            WDF_REL_TIMEOUT_IN_MS(A222_PLL_IOCTL_TIMEOUT_MS)
        );

        status = WdfIoTargetSendIoctlSynchronously(
            client->Target,
            NULL,
            IOCTL_A222PLL_RELEASE_2G,
            NULL,
            NULL,
            &sendOpts,
            NULL
        );
        if (NT_SUCCESS(status)) {
            A222LogInfo("Released NIC_PLL1 2G vote\n");
            clearVote = TRUE;
        } else {
            A222LogError("IOCTL_A222PLL_RELEASE_2G failed: 0x%08lx\n", status);
            if (status == STATUS_DEVICE_REMOVED ||
                status == STATUS_NO_SUCH_DEVICE ||
                status == STATUS_INVALID_DEVICE_STATE ||
                status == STATUS_CANCELLED ||
                status == STATUS_IO_TIMEOUT ||
                status == STATUS_TIMEOUT) {
                clearVote = TRUE;
            }
        }
    }

    if (clearVote) {
        client->VoteHeld = FALSE;
    }
    WdfWaitLockRelease(client->Lock);
    return status;
}
