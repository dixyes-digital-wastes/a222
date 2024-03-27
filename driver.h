
NTSTATUS DriverEntry(
    _In_ PDRIVER_OBJECT,
    _In_ PUNICODE_STRING 
);

NTSTATUS a222EvtDeviceAdd(
    _In_    WDFDRIVER,
    _Inout_ PWDFDEVICE_INIT 
);

VOID a222EvtDriverUnload(
    _In_ WDFOBJECT
);
