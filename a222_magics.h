#pragma once

// common hns3 magics, values are from linux kernel
// comments are guessed, not real

#define A222_CONF_REG_SIZE 0x100000 // only for validation

// CSQ
#define A222_CSQ_BASEADDR_REG_L 0x27000
#define A222_CSQ_BASEADDR_REG_H 0x27004
#define A222_CSQ_DEPTH_REG  0x27008
#define A222_CSQ_TAIL_REG  0x27010
#define A222_CSQ_HEAD_REG  0x27014
// CRQ
#define A222_CRQ_BASEADDR_REG_L 0x27018
#define A222_CRQ_BASEADDR_REG_H 0x2701c
#define A222_CRQ_DEPTH_REG  0x27020
#define A222_CRQ_TAIL_REG  0x27024
#define A222_CRQ_HEAD_REG  0x27028

#pragma pack(push, 1)
typedef struct _A222CmdDesc
{
    USHORT opcode;
    USHORT flags;
    USHORT ret;
    USHORT reserved;
    ULONG data[6];
} A222CmdDesc;
#pragma pack(pop)


#define A222_MAX_MTU 9728
