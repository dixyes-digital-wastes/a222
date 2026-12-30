#pragma once

typedef struct _A222_ADAPTER A222_ADAPTER;

#pragma pack(push, 1)
typedef struct _A222CmdDesc
{
    USHORT opcode;
    USHORT flags;
    USHORT ret;
    USHORT reserved;
    ULONG data[6];
} A222CmdDesc;

typedef struct _A222ResetTQPQueueCmd
{
    USHORT tqpId;
    BYTE resetReq;
    BYTE readyToReset;
    BYTE rsv[20];
} A222ResetTQPQueueCmd;

typedef struct _A222TQPMapCmd
{
    USHORT tqpId;
    BYTE tqpVF;
    BYTE tqpFlag;
#define A222_TQP_MAP_TYPE_VF (1 << 0)
#define A222_TQP_MAP_ENABLE (1 << 1)
    USHORT tqpVid;
    BYTE rsv[18];
} A222TQPMapCmd;

typedef struct _A222MDIOCfgCmd
{
    BYTE ctrlBit;
    BYTE phyId;
    BYTE phyAddr;
    BYTE rsv1;
    USHORT reserve;
    USHORT dataWrite;
    USHORT dataRead;
    USHORT status;
    BYTE rsv2[12];
} A222MDIOCfgCmd;

typedef struct _A222CmdQueue
{
    KSPIN_LOCK lock;
    A222CmdDesc *queue;
    PHYSICAL_ADDRESS queuePa;
    USHORT nextToUse;
    USHORT usTimeout; // default timeout in microseconds
    volatile LONG disabled;
} A222CmdQueue;

typedef struct _A222FirmwareVersion
{
    ULONG FirmwareVersion;
    ULONG HardwareVersion;
    ULONG APICapabilities;
    ULONG Capabilities[3];
} A222FirmwareVersion;

typedef struct _A222FunctionStatus
{
    ULONG VFRSTState[4];
    UCHAR PFState;
    UCHAR MACId;
    UCHAR Reserved1;
    UCHAR PFCountInMAC;
    UCHAR PFNum;
    UCHAR VFNum;
    UCHAR Reserved2;
    UCHAR Reserved3;
} A222FunctionStatus;

typedef struct _A222PFResources
{
    USHORT TQPNum;
    USHORT BufSize;
    USHORT MSIXCapLocalIDBaseNIC;
    USHORT MSIXCapLocalIDNumberNIC;
    USHORT PFInteruptVectorNumberROCE;
    USHORT PFOwnFunctionNumber;
    USHORT TxBufSize;
    USHORT DvBufSize;
    USHORT ExtTQPNum;
    BYTE Reserved[6];
} A222PFResources;

// 但愿不会在大端序机器遇到这个网卡
typedef struct _A222CfgParam1
{
    // 0 first desc 16 bytes
    BYTE VMDQVportNum; // not used in newer linux driver
    // 1
    BYTE TCCount; // traffic class
    // 2
    USHORT TQPDescNum;
    // 4
    BYTE PhyAddress;
    // 5
    BYTE MediaType;
    // 6
    USHORT RxBufSize;
    // 8
    BYTE LEMACAddress[6];
    // 14
    BYTE DefaultSpeed;
    // 15
    BYTE VFRSSSizeMax;
    // 16
} A222CfgParam1;

typedef struct _A222CfgParam2
{
    // 16 second desc 16 bytes
    ULONG NUMANodeMap;
    // 20
    BYTE SpeedAbility;
    // 21
    BYTE VLANFilteringCapability : 2;
    // 21 2/8
    BYTE ExtSpeedAbility : 6;
    // 22
    USHORT UMVSpace; // ???
    // 24
    USHORT PFRSSSizeMaxShift : 4;
    // 24 4/16
    USHORT TxSpareBufSizeDividedBy4k : 12; // Needs * 4096
    // 26
    USHORT Reserved1;
    // 28
    ULONG Reserved2;
    // 32
} A222CfgParam2;

typedef struct _A222Cfg
{
    NET_ADAPTER_LINK_LAYER_ADDRESS MACAddress;
    ULONG NUMANodeMap;
    ULONG VFRSSSizeMax;
    ULONG PFRSSSizeMax;
    ULONG TxSpareBufSize;
    USHORT TQPDescNum;
    USHORT RxBufSize;
    USHORT UMVSpace; // ???
    USHORT SpeedAbility;
    BYTE TCCount; // TC for traffic class
    BYTE PhyAddress;
    BYTE DefaultSpeed;
    BYTE MediaType;
    BYTE VLANFilteringCapability;
} A222Cfg;

#pragma pack(pop)

NTSTATUS InitCommandQueue(
    _In_ A222_ADAPTER *adapter
);

NTSTATUS ReinitCommandQueue(
    _In_ A222_ADAPTER *adapter
);

VOID SetCommandQueueDisabled(
    _In_ A222_ADAPTER *adapter,
    _In_ BOOLEAN disabled
);

VOID StopCommandQueue(
    _In_ A222_ADAPTER *adapter
);

_IRQL_requires_same_
_IRQL_requires_max_(DISPATCH_LEVEL)
NTSTATUS ExecuteCommandsSyncEx(
    _In_ A222_ADAPTER *adapter,
    _Inout_ A222CmdQueue *cmdQueue,
    _Inout_updates_(cmdCount) A222CmdDesc *cmdDesc,
    _In_ USHORT cmdCount,
    _In_ USHORT usTimeout, // 0 for default timeout
    _In_ BOOLEAN allowNotSupported,
    _Out_opt_ USHORT *outFwRet
);

_IRQL_requires_(PASSIVE_LEVEL)
NTSTATUS ExecuteCommandsPassiveSyncEx(
    _In_ A222_ADAPTER *adapter,
    _Inout_ A222CmdQueue *cmdQueue,
    _Inout_updates_(cmdCount) A222CmdDesc *cmdDesc,
    _In_ USHORT cmdCount,
    _In_ ULONG msTimeout,
    _In_ BOOLEAN allowNotSupported,
    _Out_opt_ USHORT *outFwRet
);

_IRQL_requires_same_
_IRQL_requires_max_(DISPATCH_LEVEL)
NTSTATUS ExecuteCommandsSync(
    _In_ A222_ADAPTER *adapter,
    _Inout_ A222CmdQueue *cmdQueue,
    _Inout_updates_(cmdCount) A222CmdDesc *cmdDesc,
    _In_ USHORT cmdCount,
    _In_ USHORT usTimeout // 0 for default timeout
);

NTSTATUS SetTQPComEnableSync(
    _In_ A222_ADAPTER *adapter,
    _In_ USHORT tqpId,
    _In_ BOOLEAN enabled
);

NTSTATUS BindRingToVectorSync(
    _In_ A222_ADAPTER *adapter,
    _In_ USHORT vectorId,
    _In_ USHORT tqpId,
    _In_ BOOLEAN bind
);

NTSTATUS QueryFirmwareVersionSync(
    _In_ A222_ADAPTER *adapter,
    _Out_ A222FirmwareVersion *version
);

NTSTATUS QueryFunctionStatus(
    _In_ A222_ADAPTER *adapter,
    _Out_ A222FunctionStatus *funcStatus
);

NTSTATUS QueryPFResources(
    _In_ A222_ADAPTER *adapter,
    _Out_ A222PFResources *pfResources
);

NTSTATUS ClearHardwareResource(
    _In_ A222_ADAPTER *adapter
);

NTSTATUS GetCfgParam(
    _In_ A222_ADAPTER *adapter,
    _Out_ A222Cfg *cfg
);

NTSTATUS ResetTQPQueueSync(
    _In_ A222_ADAPTER *adapter,
    _In_ USHORT tqpId,
    _In_ BOOLEAN enabled
);

NTSTATUS ResetTQPCompleteSync(
    _In_ A222_ADAPTER *adapter,
    _In_ USHORT tqpId
);

NTSTATUS SetTQPMapSync(
    _In_ A222_ADAPTER *adapter,
    _In_ USHORT tqpId,
    _In_ BYTE tqpVF,
    _In_ USHORT tqpVid,
    _In_ BOOLEAN isPF
);

NTSTATUS TriggerPfFuncResetSync(
    _In_ A222_ADAPTER *adapter
);

NTSTATUS SendPfResetDoneSync(
    _In_ A222_ADAPTER *adapter
);

NTSTATUS MDIOReadSync(
    _In_ A222_ADAPTER *adapter,
    _In_ BYTE phyId,
    _In_ BYTE regAddr,
    _Out_ USHORT *data
);

NTSTATUS MDIOWriteSync(
    _In_ A222_ADAPTER *adapter,
    _In_ BYTE phyId,
    _In_ BYTE regAddr,
    _In_ USHORT data
);