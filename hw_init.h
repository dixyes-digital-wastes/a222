#pragma once

typedef struct _A222_ADAPTER A222_ADAPTER;

NTSTATUS A222InitHardwarePf(_In_ A222_ADAPTER *adapter);
NTSTATUS A222SetMacMode(_In_ A222_ADAPTER *adapter, _In_ BOOLEAN enable);
NTSTATUS A222SetPromiscMode(_In_ A222_ADAPTER *adapter, _In_ BOOLEAN ucEn, _In_ BOOLEAN mcEn, _In_ BOOLEAN bcEn);
NTSTATUS A222QueryLinkStatus(_In_ A222_ADAPTER *adapter, _Out_ BOOLEAN *linkUp, _Out_ ULONG *speedMbps);
NTSTATUS A222StartLinkMonitor(_In_ A222_ADAPTER *adapter);
VOID A222StopLinkMonitor(_In_ A222_ADAPTER *adapter);
