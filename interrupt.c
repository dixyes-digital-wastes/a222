#include "precomp.h"

#include "interrupt.h"
#include "adapter.h"
#include "trace.h"

static EVT_WDF_INTERRUPT_ISR EvtInterruptIsr;
static EVT_WDF_INTERRUPT_DPC EvtInterruptDpc;

_Use_decl_annotations_
static BOOLEAN EvtInterruptIsr(
    _In_ WDFINTERRUPT wdfInterrupt,
    _In_ ULONG MessageID
) {
    UNREFERENCED_PARAMETER(wdfInterrupt);
    UNREFERENCED_PARAMETER(MessageID);
    // A222_INTERRUPT *interrupt = A222GetInterruptContext(wdfInterrupt);
    // A222_ADAPTER *adapter = interrupt->Adapter;
    // FUCKSTUBONLY

    return FALSE;
}

_Use_decl_annotations_
static VOID EvtInterruptDpc(
    _In_ WDFINTERRUPT wdfInterrupt,
    _In_ WDFOBJECT associatedObject
) {
    UNREFERENCED_PARAMETER(wdfInterrupt);
    UNREFERENCED_PARAMETER(associatedObject);
    // A222_INTERRUPT *interrupt = A222GetInterruptContext(wdfInterrupt);
    // A222_ADAPTER *adapter = interrupt->Adapter;
    // FUCKSTUBONLY
}

NTSTATUS CreateInterrupt(
    _In_ A222_ADAPTER *adapter
) {
    NTSTATUS status = STATUS_SUCCESS;
    TraceEntry(
        TraceLoggingPointer(adapter, "Adapter")
    );

	WDF_OBJECT_ATTRIBUTES attributes;
	WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attributes, A222_INTERRUPT);

	WDF_INTERRUPT_CONFIG config;
	WDF_INTERRUPT_CONFIG_INIT(&config, EvtInterruptIsr, EvtInterruptDpc);

	WDFINTERRUPT wdfInterrupt;
    status = WdfInterruptCreate(
        adapter->WdfDevice,
        &config,
        &attributes,
        &wdfInterrupt
    );
    if (!NT_SUCCESS(status)) {
        TraceError(
            TraceLoggingPointer(adapter, "Adapter"),
            TraceLoggingString("Failed to create interrupt", "Error"),
            TraceLoggingNTStatus(status, "Status")
        );
        goto out;
    }

	adapter->Interrupt = A222GetInterruptContext(wdfInterrupt);

	adapter->Interrupt->Adapter = adapter;
	adapter->Interrupt->Handle = wdfInterrupt;

out:
    TraceExitResult(status);
    return status;
}
