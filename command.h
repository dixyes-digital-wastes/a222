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

typedef struct _A222CmdQueue
{
    FAST_MUTEX lock;
    A222CmdDesc *queue;
    USHORT nextToUse;
    USHORT usTimeout;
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
    USHORT MSIXCapLocalIDBaseROCEE;
    USHORT PFInteruptVectorNumber;
    USHORT PFOwnFunctionNumber;
    ULONG Reserved[3];
} A222PFResources;

#pragma pack(pop)

NTSTATUS InitCommandQueue(
    _In_ A222_ADAPTER *adapter
);

NTSTATUS ExecuteCommandsSync(
    _In_ A222_ADAPTER *adapter,
    _In_ A222CmdQueue *cmdQueue,
    _Inout_ A222CmdDesc *cmdDesc,
    _In_ USHORT cmdCount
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
