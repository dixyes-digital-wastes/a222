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

#define A222_CMQ_DESC_NUM 1024
#define A222_CMQ_DESC_NUM_SHIFT 3
#define A222_CMQ_ENABLE (1 << 16)

#define A222_CMD_FLAG_IN (1 << 0)
#define A222_CMD_FLAG_WR (1 << 3)
#define A222_CMD_FLAG_NO_INTR (1 << 4)

#define A222_OPC_QUERY_FW_VER 0x0001

#define A222_MAX_MTU 9728
