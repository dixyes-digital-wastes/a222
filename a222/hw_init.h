#pragma once

typedef struct _A222_ADAPTER A222_ADAPTER;

NTSTATUS A222InitHardwarePf(_In_ A222_ADAPTER *adapter);
NTSTATUS A222SetMacMode(_In_ A222_ADAPTER *adapter, _In_ BOOLEAN enable);
NTSTATUS A222SetPromiscMode(_In_ A222_ADAPTER *adapter, _In_ BOOLEAN ucEn, _In_ BOOLEAN mcEn, _In_ BOOLEAN bcEn);
NTSTATUS A222SyncMulticastList(
    _In_ A222_ADAPTER *adapter,
    _In_reads_opt_(mcCount) const NET_ADAPTER_LINK_LAYER_ADDRESS *mcList,
    _In_ SIZE_T mcCount,
    _Out_ BOOLEAN *mcOverflow
);
NTSTATUS A222SetMtu(_In_ A222_ADAPTER *adapter, _In_ ULONG mtuSize);
NTSTATUS A222SetHwGro(_In_ A222_ADAPTER *adapter, _In_ BOOLEAN enable);
NTSTATUS A222SetRxVlanStrip(_In_ A222_ADAPTER *adapter, _In_ BOOLEAN enable);
NTSTATUS A222SetRssHashKey(
    _In_ A222_ADAPTER *adapter,
    _In_reads_bytes_(keyLen) const BYTE *key,
    _In_ SIZE_T keyLen
);
NTSTATUS A222SetRssIndirTable(
    _In_ A222_ADAPTER *adapter,
    _In_reads_(tableSize) const USHORT *indirTable,
    _In_ SIZE_T tableSize
);
NTSTATUS A222SetRssConfig(
    _In_ A222_ADAPTER *adapter,
    _In_ BOOLEAN enable,
    _In_ ULONG protocolType,
    _In_ USHORT activeQueues
);
NTSTATUS A222QueryLinkStatus(_In_ A222_ADAPTER *adapter, _Out_ BOOLEAN *linkUp, _Out_ ULONG *speedMbps);
NTSTATUS A222StartLinkMonitor(_In_ A222_ADAPTER *adapter);
VOID A222StopLinkMonitor(_In_ A222_ADAPTER *adapter);

NTSTATUS A222CreateResetWorkItem(_In_ A222_ADAPTER *adapter);
VOID A222DeleteResetWorkItem(_In_ A222_ADAPTER *adapter);
VOID A222ScheduleResetRecovery(_In_ A222_ADAPTER *adapter);
BOOLEAN A222WaitHwResetDone(_In_ A222_ADAPTER *adapter, _In_ ULONG timeoutMs);
NTSTATUS A222SuspendHardware(_In_ A222_ADAPTER *adapter, _In_ BOOLEAN isFinalPowerDown);
NTSTATUS A222ResumeHardware(_In_ A222_ADAPTER *adapter);

NTSTATUS A222UpdateHwStatsLocked(_In_ A222_ADAPTER *adapter);
NTSTATUS A222ReadSfpEepromLocked(
    _In_ A222_ADAPTER *adapter,
    _Out_writes_bytes_to_(bufCap, *outLen) BYTE *buf,
    _In_ USHORT bufCap,
    _Out_ BOOLEAN *present,
    _Out_ USHORT *outLen
);

VOID A222DropMacSpeedForTeardownLocked(_In_ A222_ADAPTER *adapter);
VOID A222OnPllHelperArrived(_In_ A222_ADAPTER *adapter);
VOID A222OnPllHelperRemoving(_In_ A222_ADAPTER *adapter);
