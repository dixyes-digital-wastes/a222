#pragma once

// common hns3 magics, values are from linux kernel
// comments are guessed, not confirmed

#define A222_CONF_REG_SIZE 0x100000 // only for validation

// CQP, Command Queue Pair
// CSQ, Command Send Queue
#define A222_CSQ_BASEADDR_REG_L 0x27000
#define A222_CSQ_BASEADDR_REG_H 0x27004
#define A222_CSQ_DEPTH_REG  0x27008
#define A222_CSQ_TAIL_REG  0x27010
#define A222_CSQ_HEAD_REG  0x27014
// CRQ, Command Receive Queue, not used yet
#define A222_CRQ_BASEADDR_REG_L 0x27018
#define A222_CRQ_BASEADDR_REG_H 0x2701c
#define A222_CRQ_DEPTH_REG  0x27020
#define A222_CRQ_TAIL_REG  0x27024
#define A222_CRQ_HEAD_REG  0x27028

#define A222_CMQ_DESC_NUM 1024
#define A222_CMQ_DESC_NUM_SHIFT 3
#define A222_CMQ_ENABLE (1 << 16)

#define A222_CMD_FLAG_IN (1 << 0)
#define A222_CMD_FLAG_WR (1 << 3)
#define A222_CMD_FLAG_NO_INTR (1 << 4)

#define A222_OPC_QUERY_FW_VER 0x0001
#define A222_OPC_QUERY_FUNC_STATUS 0x0022
#define A222_OPC_QUERY_PF_RSRC 0x0023
#define A222_OPC_CLEAR_HW_RESOURCE 0x700b

#define A222_PF_STATE_DONE (1 << 0)
#define A222_PF_STATE_MAIN (1 << 1)

#define A222_HARDWARE_REV1 0x20
#define A222_HARDWARE_REV2 0x21
#define A222_HARDWARE_REV3 0x30

#define A222_MAX_MTU 9728
