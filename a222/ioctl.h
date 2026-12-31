#pragma once

NTSTATUS A222InitDiagSecurity(
    _Inout_ PWDFDEVICE_INIT deviceInit
);

NTSTATUS A222CreateDiagInterface(
    _In_ WDFDEVICE wdfDevice
);
