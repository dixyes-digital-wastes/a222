#pragma once

// Hardware TX/RX packet buffer descriptor (32 bytes, little-endian)
#pragma pack(push, 1)
typedef struct _A222PacketDesc {
    union {
        UINT64 addr;  // Address of the packet data
        USHORT checksum;
        struct {
            ULONG tsNsec;
            ULONG tsSec;
        };
    };
    union {
        struct {
            USHORT vlanTag;
            USHORT sendSize;
            union {
                /**
                 * type CheckSum VLAN (TCP Segment Offload) Length
                 */
                ULONG typeCSVLANTSOLen;
                struct {
                    BYTE typeCSVLANTSO;
                    BYTE l2Len;
                    BYTE l3Len;
                    BYTE l4Len;
                };
            };
            USHORT outerVLANTag;
            USHORT tv;
            union {
                ULONG olTypeVLANLenMSec;
                struct {
                    BYTE olTypeVLANMSec;
                    BYTE ol2Len;
                    BYTE ol3Len;
                    BYTE ol4Len;
                };
            };
            ULONG paylenOL4Checksum;
            USHORT txFlags;
            USHORT mssHWChecksum;
        } tx;
        
        struct {
            ULONG l234Info;
            USHORT pktLen;
            USHORT size;

            ULONG rssHash;
            USHORT fdId;
            USHORT vlanTag;

            union {
                ULONG olInfo;
                struct {
                    USHORT outerVlanMeta;
                    USHORT outerVlanTag;
                };
            };

            ULONG bdBaseInfo;
        } rx;
    };
} A222PacketDesc;
#pragma pack(pop)

C_ASSERT(sizeof(A222PacketDesc) == 32);

typedef struct _A222TQP {
    KSPIN_LOCK Lock;
    A222PacketDesc *TxDesc;
    PHYSICAL_ADDRESS TxDescAddr;
    A222PacketDesc *RxDesc;
    PHYSICAL_ADDRESS RxDescAddr;
    USHORT TxDescCount;
    USHORT RxDescCount;
    USHORT HwTxNextToUse;
    BOOLEAN TxStarted;
    BOOLEAN RxStarted;
    BOOLEAN RxParked;
    BOOLEAN RingEnabled;
    BOOLEAN VectorBound;
    ULONG DeferredTxDoorbell;
    volatile LONG PollInFlight;
} A222TQP;

typedef struct _A222_ADAPTER A222_ADAPTER;

NTSTATUS
AllocateTQPs(
    _In_ A222_ADAPTER *adapter
);
