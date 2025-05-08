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
#pragma pack(pop)

NTSTATUS InitCommandQueue(
    _In_ A222_ADAPTER* adapter
);

NTSTATUS ExecuteCommandsSync(
    _In_ A222_ADAPTER* adapter,
    _In_ A222CmdQueue* cmdQueue,
    _In_ A222CmdDesc* cmdDesc,
    _In_ USHORT cmdCount
);

NTSTATUS GetFirmwareVersionSync(
    _In_ A222_ADAPTER* adapter,
    _Out_ ULONG* version
);