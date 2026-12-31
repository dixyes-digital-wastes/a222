// SPDX-License-Identifier: AGPL-3.0-or-later

#include "ras_decode.h"
#include "test_framework.h"

#include <string.h>

static void TestMergeResetLevelAndHelpers(void) {
    ASSERT_EQ(A222RasMergeResetLevel(A222_RAS_RESET_NONE, A222_RAS_RESET_NONE), A222_RAS_RESET_NONE);
    ASSERT_EQ(A222RasMergeResetLevel(A222_RAS_RESET_NONE, A222_RAS_RESET_FUNC), A222_RAS_RESET_FUNC);
    ASSERT_EQ(A222RasMergeResetLevel(A222_RAS_RESET_FUNC, A222_RAS_RESET_NONE), A222_RAS_RESET_FUNC);
    ASSERT_EQ(A222RasMergeResetLevel(A222_RAS_RESET_FUNC, A222_RAS_RESET_GLOBAL), A222_RAS_RESET_GLOBAL);
    ASSERT_EQ(A222RasMergeResetLevel(A222_RAS_RESET_GLOBAL, A222_RAS_RESET_FUNC), A222_RAS_RESET_GLOBAL);
    ASSERT_EQ(A222RasMergeResetLevel(A222_RAS_RESET_GLOBAL, A222_RAS_RESET_NONE), A222_RAS_RESET_GLOBAL);
    ASSERT_EQ(A222RasMergeResetLevel(99u, A222_RAS_RESET_NONE), A222_RAS_RESET_GLOBAL);

    ASSERT_EQ(strcmp(A222RasModuleName(A222_RAS_MOD_COMMON), "COMMON"), 0);
    ASSERT_EQ(strcmp(A222RasModuleName(A222_RAS_MOD_IGU_EGU), "IGU_EGU"), 0);
    ASSERT_EQ(strcmp(A222RasModuleName(A222_RAS_MOD_PPP), "PPP"), 0);
    ASSERT_EQ(strcmp(A222RasModuleName(A222_RAS_MOD_PPU), "PPU"), 0);
    ASSERT_EQ(strcmp(A222RasModuleName(A222_RAS_MOD_SSU), "SSU"), 0);
    ASSERT_EQ(strcmp(A222RasModuleName(A222_RAS_MOD_TM_SCH), "TM_SCH"), 0);
    ASSERT_EQ(strcmp(A222RasModuleName(A222_RAS_MOD_TM_QCN), "TM_QCN"), 0);
    ASSERT_EQ(strcmp(A222RasModuleName(A222_RAS_MOD_MAC), "MAC"), 0);
    ASSERT_EQ(strcmp(A222RasModuleName(A222_RAS_MOD_NCSI), "NCSI"), 0);
    ASSERT_EQ(strcmp(A222RasModuleName(A222_RAS_MOD_ROCEE), "ROCEE"), 0);
    ASSERT_EQ(strcmp(A222RasModuleName(255u), "UNKNOWN"), 0);

    ASSERT_EQ(strcmp(A222RasResetLevelName(A222_RAS_RESET_NONE), "NONE"), 0);
    ASSERT_EQ(strcmp(A222RasResetLevelName(A222_RAS_RESET_FUNC), "FUNC_RESET"), 0);
    ASSERT_EQ(strcmp(A222RasResetLevelName(A222_RAS_RESET_GLOBAL), "GLOBAL_RESET"), 0);
    ASSERT_EQ(strcmp(A222RasResetLevelName(42u), "UNKNOWN"), 0);

    ASSERT_TRUE(A222RasIsSpecialBulkOpcode(A222_OPC_QUERY_CLEAR_MPF_RAS_INT));
    ASSERT_TRUE(A222RasIsSpecialBulkOpcode(A222_OPC_QUERY_CLEAR_PF_RAS_INT));
    ASSERT_TRUE(A222RasIsSpecialBulkOpcode(A222_OPC_QUERY_CLEAR_MPF_MSIX_INT));
    ASSERT_TRUE(A222RasIsSpecialBulkOpcode(A222_OPC_QUERY_CLEAR_PF_MSIX_INT));
    ASSERT_FALSE(A222RasIsSpecialBulkOpcode(A222_OPC_QUERY_RAS_INT_STS_BD_NUM));
    ASSERT_FALSE(A222RasIsSpecialBulkOpcode(A222_OPC_PPU_PF_OTHER_INT_DFX));

    ASSERT_EQ(A222RasClampBdNum(3u, 4u, 64u), 0u);
    ASSERT_EQ(A222RasClampBdNum(10u, 10u, 64u), 10u);
    ASSERT_EQ(A222RasClampBdNum(128u, 10u, 64u), 64u);
}

static void TestMpfRasNonFatalErrors(void) {
    A222ProtoCmdDesc descs[10];
    A222RasLog log;
    uint8_t lvl;

    memset(descs, 0, sizeof(descs));
    A222RasLogInit(&log);

    /* IMP TCM ECC (bit 1, bit 17) */
    descs[0].data[0] = (1u << 1) | (1u << 17);
    /* CMDQ MEM ECC (bit 1, bit 31) */
    descs[0].data[1] = (1u << 1) | (1u << 31);
    /* IMP RD poison (bit 0) */
    descs[0].data[2] = (1u << 0);
    /* TQP INT ECC (bits 6, 11) */
    descs[0].data[3] = (1u << 6) | (1u << 11);
    /* MSIX SRAM ECC (bits 1, 3) */
    descs[0].data[4] = (1u << 1) | (1u << 3);
    /* SSU common buf_sum_err (bit 0) + ppp_mb_num_err (bit 1) in desc[2] raw[4] */
    A222RasWriteBulkWord(&descs[2], 4u, (1u << 0) | (1u << 1));
    /* PPU MPF st2 rx_q_search_miss (bit 29) + ooo_ecc_err_detect (bit 30) in desc[5] raw[2] */
    A222RasWriteBulkWord(&descs[5], 2u, (1u << 29) | (1u << 30));
    /* NCSI ECC (bit 1) in desc[9] raw[0] */
    A222RasWriteBulkWord(&descs[9], 0u, (1u << 1));

    lvl = A222RasDecodeMpfRas(descs, 10u, &log, 123456ULL);
    ASSERT_EQ(lvl, A222_RAS_RESET_NONE);
    ASSERT_U64_EQ(log.TotalEvents, 8ULL);
    ASSERT_U64_EQ(log.NonFatalCount, 8ULL);
    ASSERT_U64_EQ(log.FuncResetCount, 0ULL);
    ASSERT_U64_EQ(log.GlobalResetCount, 0ULL);
    ASSERT_U64_EQ(log.ModuleCounts[A222_RAS_MOD_COMMON], 5ULL);
    ASSERT_U64_EQ(log.ModuleCounts[A222_RAS_MOD_SSU], 1ULL);
    ASSERT_U64_EQ(log.ModuleCounts[A222_RAS_MOD_PPU], 1ULL);
    ASSERT_U64_EQ(log.ModuleCounts[A222_RAS_MOD_NCSI], 1ULL);
    ASSERT_TRUE(log.LastMpfRasMask != 0u);

    const A222RasEvent *first = A222RasLogGetEvent(&log, 0u);
    ASSERT_TRUE(first != NULL);
    ASSERT_U64_EQ(first->Seq, 1ULL);
    ASSERT_U64_EQ(first->Timestamp100ns, 123456ULL);
    ASSERT_EQ(first->Source, A222_RAS_SRC_MPF_RAS);
    ASSERT_EQ(first->Module, A222_RAS_MOD_COMMON);
    ASSERT_EQ(first->ResetLevel, A222_RAS_RESET_NONE);
    ASSERT_EQ(first->RegIndex, A222_RAS_REG_IMP_TCM_ECC);
    ASSERT_EQ(first->BitMask, (1u << 1) | (1u << 17));

    const A222RasEvent *last = A222RasLogGetEvent(&log, 7u);
    ASSERT_TRUE(last != NULL);
    ASSERT_EQ(last->Module, A222_RAS_MOD_NCSI);
    ASSERT_EQ(last->RegIndex, A222_RAS_REG_NCSI_ECC);
    ASSERT_EQ(last->BitMask, (1u << 1));
}

static void TestMpfRasFatalErrors(void) {
    A222ProtoCmdDesc descs[10];
    A222RasLog log;
    uint8_t lvl;

    /* 1. SSU multi-bit ECC 0 (desc[2] raw[2]) & mem32 (desc[2] raw[3] bit 0) */
    memset(descs, 0, sizeof(descs));
    A222RasLogInit(&log);
    A222RasWriteBulkWord(&descs[2], 2u, 0x00000010u);
    A222RasWriteBulkWord(&descs[2], 3u, 0x00000001u);
    lvl = A222RasDecodeMpfRas(descs, 10u, &log, 100ULL);
    ASSERT_EQ(lvl, A222_RAS_RESET_GLOBAL);
    ASSERT_U64_EQ(log.GlobalResetCount, 2ULL);
    ASSERT_U64_EQ(log.ModuleCounts[A222_RAS_MOD_SSU], 2ULL);

    /* 2. IGU ECC (desc[3] raw[0] bit 2) */
    memset(descs, 0, sizeof(descs));
    A222RasLogInit(&log);
    A222RasWriteBulkWord(&descs[3], 0u, (1u << 2));
    lvl = A222RasDecodeMpfRas(descs, 10u, &log, 200ULL);
    ASSERT_EQ(lvl, A222_RAS_RESET_GLOBAL);
    ASSERT_U64_EQ(log.ModuleCounts[A222_RAS_MOD_IGU_EGU], 1ULL);

    /* 3. PPP MPF ECC st1 (desc[4] raw[1]) & st3 (desc[4] raw[3]) */
    memset(descs, 0, sizeof(descs));
    A222RasLogInit(&log);
    A222RasWriteBulkWord(&descs[4], 1u, (1u << 30));
    A222RasWriteBulkWord(&descs[4], 3u, (1u << 5));
    lvl = A222RasDecodeMpfRas(descs, 10u, &log, 300ULL);
    ASSERT_EQ(lvl, A222_RAS_RESET_GLOBAL);
    ASSERT_U64_EQ(log.GlobalResetCount, 2ULL);
    ASSERT_U64_EQ(log.ModuleCounts[A222_RAS_MOD_PPP], 2ULL);

    /* 4. PPU MPF ECC st1/st2/st3 (desc[5] raw[1..3]) */
    memset(descs, 0, sizeof(descs));
    A222RasLogInit(&log);
    A222RasWriteBulkWord(&descs[5], 1u, 0x00000001u);
    A222RasWriteBulkWord(&descs[5], 2u, (1u << 17) | (1u << 29)); /* GLOBAL + NONE in same reg */
    A222RasWriteBulkWord(&descs[5], 3u, (1u << 7));
    lvl = A222RasDecodeMpfRas(descs, 10u, &log, 400ULL);
    ASSERT_EQ(lvl, A222_RAS_RESET_GLOBAL);
    ASSERT_U64_EQ(log.NonFatalCount, 1ULL);
    ASSERT_U64_EQ(log.GlobalResetCount, 3ULL);
    ASSERT_U64_EQ(log.ModuleCounts[A222_RAS_MOD_PPU], 4ULL);

    /* 5. TM SCH (desc[6] raw[0]) & TM QCN FIFO/ECC (desc[7] raw[0..1]) */
    memset(descs, 0, sizeof(descs));
    A222RasLogInit(&log);
    A222RasWriteBulkWord(&descs[6], 0u, (1u << 1));
    A222RasWriteBulkWord(&descs[7], 0u, (1u << 17));
    A222RasWriteBulkWord(&descs[7], 1u, (1u << 21));
    lvl = A222RasDecodeMpfRas(descs, 10u, &log, 500ULL);
    ASSERT_EQ(lvl, A222_RAS_RESET_GLOBAL);
    ASSERT_U64_EQ(log.GlobalResetCount, 3ULL);
    ASSERT_U64_EQ(log.ModuleCounts[A222_RAS_MOD_TM_SCH], 1ULL);
    ASSERT_U64_EQ(log.ModuleCounts[A222_RAS_MOD_TM_QCN], 2ULL);

    /* 6. SSU common error bit 2 (ppp_mbid_err) -> GLOBAL, mixed with bit 0 (NONE) */
    memset(descs, 0, sizeof(descs));
    A222RasLogInit(&log);
    A222RasWriteBulkWord(&descs[2], 4u, (1u << 0) | (1u << 2));
    lvl = A222RasDecodeMpfRas(descs, 10u, &log, 600ULL);
    ASSERT_EQ(lvl, A222_RAS_RESET_GLOBAL);
    ASSERT_U64_EQ(log.NonFatalCount, 1ULL);
    ASSERT_U64_EQ(log.GlobalResetCount, 1ULL);
}

static void TestPfRasDecodeSeverities(void) {
    A222ProtoCmdDesc descs[4];
    A222RasLog log;
    uint8_t lvl;

    /* 1. Non-fatal PF errors: PPU tso_mss_cmp_min_err (bit 1), SSU low_water_line_err_port (bit 9) */
    memset(descs, 0, sizeof(descs));
    A222RasLogInit(&log);
    descs[0].data[0] = (1u << 9);
    A222RasWriteBulkWord(&descs[3], 0u, (1u << 1));
    lvl = A222RasDecodePfRas(descs, 4u, &log, 1000ULL);
    ASSERT_EQ(lvl, A222_RAS_RESET_NONE);
    ASSERT_U64_EQ(log.NonFatalCount, 2ULL);
    ASSERT_U64_EQ(log.FuncResetCount, 0ULL);
    ASSERT_U64_EQ(log.GlobalResetCount, 0ULL);
    ASSERT_U64_EQ(log.ModuleCounts[A222_RAS_MOD_SSU], 1ULL);
    ASSERT_U64_EQ(log.ModuleCounts[A222_RAS_MOD_PPU], 1ULL);

    /* 2. Func-reset PF errors: PPU over_8bd_no_fe (0), tx_rd_fbd_poison (3), rx_rd_ebd_poison (4),
     *    SSU roc_pkt_without_key_port (0) */
    memset(descs, 0, sizeof(descs));
    A222RasLogInit(&log);
    descs[0].data[0] = (1u << 0);
    A222RasWriteBulkWord(&descs[3], 0u, (1u << 0) | (1u << 3) | (1u << 4));
    lvl = A222RasDecodePfRas(descs, 4u, &log, 2000ULL);
    ASSERT_EQ(lvl, A222_RAS_RESET_FUNC);
    ASSERT_U64_EQ(log.FuncResetCount, 2ULL);
    ASSERT_U64_EQ(log.GlobalResetCount, 0ULL);
    ASSERT_U64_EQ(log.ModuleCounts[A222_RAS_MOD_SSU], 1ULL);
    ASSERT_U64_EQ(log.ModuleCounts[A222_RAS_MOD_PPU], 1ULL);
    ASSERT_TRUE(log.LastPfRasMask != 0u);

    /* Verify each PPU func-reset bit individually */
    {
        uint32_t bits[3] = { (1u << 0), (1u << 3), (1u << 4) };
        for (uint32_t i = 0u; i < 3u; i++) {
            memset(descs, 0, sizeof(descs));
            A222RasWriteBulkWord(&descs[3], 0u, bits[i]);
            ASSERT_EQ(A222RasDecodePfRas(descs, 4u, NULL, 0ULL), A222_RAS_RESET_FUNC);
        }
    }

    /* 3. Global-reset PF errors: SSU FIFO overflow, SSU ETS TCG, IGU/EGU TNL */
    memset(descs, 0, sizeof(descs));
    A222RasLogInit(&log);
    descs[0].data[1] = (1u << 23); /* bank0_bitmap_empty_int */
    lvl = A222RasDecodePfRas(descs, 4u, &log, 3000ULL);
    ASSERT_EQ(lvl, A222_RAS_RESET_GLOBAL);
    ASSERT_U64_EQ(log.ModuleCounts[A222_RAS_MOD_SSU], 1ULL);

    memset(descs, 0, sizeof(descs));
    A222RasLogInit(&log);
    descs[0].data[2] = (1u << 3); /* ets_wr_int_tx_tcg */
    lvl = A222RasDecodePfRas(descs, 4u, &log, 3100ULL);
    ASSERT_EQ(lvl, A222_RAS_RESET_GLOBAL);
    ASSERT_U64_EQ(log.ModuleCounts[A222_RAS_MOD_SSU], 1ULL);

    memset(descs, 0, sizeof(descs));
    A222RasLogInit(&log);
    A222RasWriteBulkWord(&descs[1], 0u, (1u << 5)); /* rx_stp_buf_overflow */
    lvl = A222RasDecodePfRas(descs, 4u, &log, 3200ULL);
    ASSERT_EQ(lvl, A222_RAS_RESET_GLOBAL);
    ASSERT_U64_EQ(log.ModuleCounts[A222_RAS_MOD_IGU_EGU], 1ULL);
}

static void TestMsixDecoders(void) {
    A222ProtoCmdDesc mpfDescs[10];
    A222ProtoCmdDesc pfDescs[4];
    A222RasLog log;
    uint8_t lvl;

    /* MPF MSI-X: MAC 1-bit ECC (bit 0 -> NONE) + PPU rx_q_search_miss (bit 29 -> NONE) */
    memset(mpfDescs, 0, sizeof(mpfDescs));
    A222RasLogInit(&log);
    A222RasWriteBulkWord(&mpfDescs[1], 0u, (1u << 0) | (1u << 4));
    A222RasWriteBulkWord(&mpfDescs[5], 2u, (1u << 29));
    lvl = A222RasDecodeMpfMsix(mpfDescs, 10u, &log, 4000ULL);
    ASSERT_EQ(lvl, A222_RAS_RESET_NONE);
    ASSERT_U64_EQ(log.NonFatalCount, 2ULL);
    ASSERT_U64_EQ(log.ModuleCounts[A222_RAS_MOD_MAC], 1ULL);
    ASSERT_U64_EQ(log.ModuleCounts[A222_RAS_MOD_PPU], 1ULL);
    ASSERT_TRUE(log.LastMsixMask != 0u);

    /* MPF MSI-X: MAC multi-bit ECC / overflow (bit 1, bit 8 -> GLOBAL) */
    memset(mpfDescs, 0, sizeof(mpfDescs));
    A222RasLogInit(&log);
    A222RasWriteBulkWord(&mpfDescs[1], 0u, (1u << 1) | (1u << 8));
    lvl = A222RasDecodeMpfMsix(mpfDescs, 10u, &log, 4100ULL);
    ASSERT_EQ(lvl, A222_RAS_RESET_GLOBAL);
    ASSERT_U64_EQ(log.GlobalResetCount, 1ULL);
    ASSERT_U64_EQ(log.ModuleCounts[A222_RAS_MOD_MAC], 1ULL);

    /* PF MSI-X: non-fatal SSU low_water_line (bit 9) + PPP PF (bit 0) + PPU buf_wait_timeout (bit 5) */
    memset(pfDescs, 0, sizeof(pfDescs));
    A222RasLogInit(&log);
    pfDescs[0].data[0] = (1u << 9);
    A222RasWriteBulkWord(&pfDescs[2], 0u, (1u << 0) | (1u << 1));
    A222RasWriteBulkWord(&pfDescs[3], 0u, (1u << 1) | (1u << 2) | (1u << 5));
    lvl = A222RasDecodePfMsix(pfDescs, 4u, &log, 4200ULL);
    ASSERT_EQ(lvl, A222_RAS_RESET_NONE);
    ASSERT_U64_EQ(log.NonFatalCount, 3ULL);
    ASSERT_U64_EQ(log.ModuleCounts[A222_RAS_MOD_SSU], 1ULL);
    ASSERT_U64_EQ(log.ModuleCounts[A222_RAS_MOD_PPP], 1ULL);
    ASSERT_U64_EQ(log.ModuleCounts[A222_RAS_MOD_PPU], 1ULL);

    /* PF MSI-X: PPU over_8bd_no_fe (bit 0 -> FUNC) & SSU roc_pkt_without_key_port (bit 0 -> FUNC) */
    memset(pfDescs, 0, sizeof(pfDescs));
    A222RasLogInit(&log);
    pfDescs[0].data[0] = (1u << 0);
    A222RasWriteBulkWord(&pfDescs[3], 0u, (1u << 0));
    lvl = A222RasDecodePfMsix(pfDescs, 4u, &log, 4300ULL);
    ASSERT_EQ(lvl, A222_RAS_RESET_FUNC);
    ASSERT_U64_EQ(log.FuncResetCount, 2ULL);

    /* MAC TNL & RoCEE RAS decoders */
    A222RasLogInit(&log);
    ASSERT_EQ(A222RasDecodeMacTnl(0x00000005u, &log, 4400ULL), A222_RAS_RESET_NONE);
    ASSERT_U64_EQ(log.ModuleCounts[A222_RAS_MOD_MAC], 1ULL);
    ASSERT_EQ(A222RasDecodeRoceeRas(0x00000001u, &log, 4500ULL), A222_RAS_RESET_FUNC);
    ASSERT_EQ(A222RasDecodeRoceeRas(0x00000004u, &log, 4600ULL), A222_RAS_RESET_GLOBAL);
    ASSERT_U64_EQ(log.ModuleCounts[A222_RAS_MOD_ROCEE], 2ULL);
}

static void TestPrepareClearDescsPreservesPayload(void) {
    A222ProtoCmdDesc descs[4];
    A222ProtoCmdDesc expected[4];

    memset(descs, 0, sizeof(descs));
    descs[0].opcode = A222_OPC_QUERY_CLEAR_PF_RAS_INT;
    descs[0].flags = (uint16_t)(A222_CMD_FLAG_NO_INTR | A222_CMD_FLAG_IN |
                                A222_CMD_FLAG_OUT | A222_CMD_FLAG_WR | A222_CMD_FLAG_NEXT);
    descs[0].ret = 0x1234u;
    descs[0].reserved = 0x5678u;
    descs[0].data[0] = 0xDEADBEEFu;
    descs[0].data[1] = 0xCAFEBABEu;
    descs[0].data[5] = 0x11223344u;

    /* Populate desc[1..3] with raw register patterns including bytes where
     * opcode/flags/ret would sit on a normal descriptor. */
    for (uint32_t d = 1u; d < 4u; d++) {
        for (uint32_t w = 0u; w < 8u; w++) {
            A222RasWriteBulkWord(&descs[d], w, 0xA5000000u | (d << 8) | w);
        }
    }
    memcpy(expected, descs, sizeof(descs));

    A222RasPrepareClearDescs(descs, 4u);

    /* desc[0] header updated: opcode preserved, flags overwritten cleanly to
     * NO_INTR | IN (WR, OUT, NEXT and any firmware response bits cleared), ret/reserved zeroed */
    ASSERT_EQ(descs[0].opcode, A222_OPC_QUERY_CLEAR_PF_RAS_INT);
    ASSERT_EQ(descs[0].flags, (uint16_t)(A222_CMD_FLAG_IN | A222_CMD_FLAG_NO_INTR));
    ASSERT_EQ(descs[0].flags & A222_CMD_FLAG_WR, 0u);
    ASSERT_EQ(descs[0].flags & A222_CMD_FLAG_OUT, 0u);
    ASSERT_EQ(descs[0].flags & A222_CMD_FLAG_NEXT, 0u);
    ASSERT_EQ(descs[0].ret, 0u);
    ASSERT_EQ(descs[0].reserved, 0u);

    /* desc[0].data[0..5] and ALL bytes of desc[1..3] must be bit-for-bit intact */
    ASSERT_MEM_EQ(descs[0].data, expected[0].data, sizeof(descs[0].data));
    ASSERT_MEM_EQ(&descs[1], &expected[1], 3u * sizeof(A222ProtoCmdDesc));

    /* NULL / 0 bdNum safety */
    A222RasPrepareClearDescs(NULL, 4u);
    A222RasPrepareClearDescs(descs, 0u);
}

static void TestRingBufferWraparound(void) {
    A222RasLog log;
    uint32_t totalToPush = A222_RAS_LOG_CAPACITY + 13u; /* 45 events */

    A222RasLogInit(&log);
    for (uint32_t i = 0u; i < totalToPush; i++) {
        uint8_t lvl = (uint8_t)(i % 3u);
        uint8_t mod = (uint8_t)(i % A222_RAS_MOD_COUNT);
        A222RasLogRecord(
            &log,
            10000ULL + (uint64_t)i,
            (uint8_t)A222_RAS_SRC_PF_RAS,
            mod,
            lvl,
            (uint32_t)A222_RAS_REG_PPU_PF_ST0,
            1u << (i & 31u),
            1u << (i & 31u)
        );
    }

    ASSERT_U64_EQ(log.TotalEvents, (uint64_t)totalToPush);
    ASSERT_EQ(log.Count, A222_RAS_LOG_CAPACITY);
    ASSERT_EQ(log.Head, totalToPush % A222_RAS_LOG_CAPACITY);
    ASSERT_U64_EQ(log.NonFatalCount, 15ULL);
    ASSERT_U64_EQ(log.FuncResetCount, 15ULL);
    ASSERT_U64_EQ(log.GlobalResetCount, 15ULL);

    /* Oldest retained event must be Seq == 14 (45 - 32 + 1), newest Seq == 45 */
    const A222RasEvent *oldest = A222RasLogGetEvent(&log, 0u);
    const A222RasEvent *newest = A222RasLogGetEvent(&log, A222_RAS_LOG_CAPACITY - 1u);
    ASSERT_TRUE(oldest != NULL);
    ASSERT_TRUE(newest != NULL);
    ASSERT_U64_EQ(oldest->Seq, 14ULL);
    ASSERT_U64_EQ(newest->Seq, 45ULL);
    ASSERT_TRUE(A222RasLogGetEvent(&log, A222_RAS_LOG_CAPACITY) == NULL);

    /* Verify strict monotonic sequence across all 32 retained entries */
    for (uint32_t k = 0u; k < A222_RAS_LOG_CAPACITY; k++) {
        const A222RasEvent *evt = A222RasLogGetEvent(&log, k);
        ASSERT_TRUE(evt != NULL);
        ASSERT_U64_EQ(evt->Seq, (uint64_t)(14u + k));
        ASSERT_U64_EQ(evt->Timestamp100ns, 10000ULL + (uint64_t)(13u + k));
    }
}

static void TestTruncatedBdNumAndNullSafety(void) {
    A222ProtoCmdDesc descs[10];
    A222RasLog log;

    memset(descs, 0xFF, sizeof(descs));
    A222RasLogInit(&log);

    /* NULL pointer */
    ASSERT_EQ(A222RasDecodeMpfRas(NULL, 10u, &log, 1ULL), A222_RAS_RESET_NONE);
    ASSERT_EQ(A222RasDecodePfRas(NULL, 4u, &log, 1ULL), A222_RAS_RESET_NONE);
    ASSERT_EQ(A222RasDecodeMpfMsix(NULL, 10u, &log, 1ULL), A222_RAS_RESET_NONE);
    ASSERT_EQ(A222RasDecodePfMsix(NULL, 4u, &log, 1ULL), A222_RAS_RESET_NONE);

    /* Truncated bdNum = 0, 1, 3, 9 */
    ASSERT_EQ(A222RasDecodeMpfRas(descs, 0u, &log, 1ULL), A222_RAS_RESET_NONE);
    ASSERT_EQ(A222RasDecodeMpfRas(descs, 3u, &log, 1ULL), A222_RAS_RESET_NONE);
    ASSERT_EQ(A222RasDecodeMpfRas(descs, 9u, &log, 1ULL), A222_RAS_RESET_NONE);

    ASSERT_EQ(A222RasDecodePfRas(descs, 0u, &log, 1ULL), A222_RAS_RESET_NONE);
    ASSERT_EQ(A222RasDecodePfRas(descs, 1u, &log, 1ULL), A222_RAS_RESET_NONE);
    ASSERT_EQ(A222RasDecodePfRas(descs, 3u, &log, 1ULL), A222_RAS_RESET_NONE);

    ASSERT_EQ(A222RasDecodeMpfMsix(descs, 0u, &log, 1ULL), A222_RAS_RESET_NONE);
    ASSERT_EQ(A222RasDecodeMpfMsix(descs, 9u, &log, 1ULL), A222_RAS_RESET_NONE);

    ASSERT_EQ(A222RasDecodePfMsix(descs, 0u, &log, 1ULL), A222_RAS_RESET_NONE);
    ASSERT_EQ(A222RasDecodePfMsix(descs, 3u, &log, 1ULL), A222_RAS_RESET_NONE);

    /* No events should have been logged from truncated inputs */
    ASSERT_U64_EQ(log.TotalEvents, 0ULL);
    ASSERT_EQ(log.Count, 0u);
    ASSERT_TRUE(A222RasLogGetEvent(&log, 0u) == NULL);
}

static void TestMixedSeveritiesAndLargerBdNum(void) {
    A222ProtoCmdDesc pfDescs[6];
    A222ProtoCmdDesc mpfDescs[12];
    A222RasLog log;
    uint8_t lvl;

    /* Single PF RAS register with NONE (bit 9) + FUNC (bit 0) + GLOBAL (bit 1) simultaneously */
    memset(pfDescs, 0, sizeof(pfDescs));
    A222RasLogInit(&log);
    pfDescs[0].data[0] = (1u << 9) | (1u << 0) | (1u << 1);
    lvl = A222RasDecodePfRas(pfDescs, 6u, &log, 9000ULL);
    ASSERT_EQ(lvl, A222_RAS_RESET_GLOBAL);
    ASSERT_U64_EQ(log.TotalEvents, 3ULL);
    ASSERT_U64_EQ(log.NonFatalCount, 1ULL);
    ASSERT_U64_EQ(log.FuncResetCount, 1ULL);
    ASSERT_U64_EQ(log.GlobalResetCount, 1ULL);

    const A222RasEvent *e0 = A222RasLogGetEvent(&log, 0u);
    const A222RasEvent *e1 = A222RasLogGetEvent(&log, 1u);
    const A222RasEvent *e2 = A222RasLogGetEvent(&log, 2u);
    ASSERT_TRUE(e0 != NULL && e1 != NULL && e2 != NULL);
    ASSERT_EQ(e0->ResetLevel, A222_RAS_RESET_NONE);
    ASSERT_EQ(e0->BitMask, (1u << 9));
    ASSERT_EQ(e0->RawMask, pfDescs[0].data[0]);
    ASSERT_EQ(e1->ResetLevel, A222_RAS_RESET_FUNC);
    ASSERT_EQ(e1->BitMask, (1u << 0));
    ASSERT_EQ(e1->RawMask, pfDescs[0].data[0]);
    ASSERT_EQ(e2->ResetLevel, A222_RAS_RESET_GLOBAL);
    ASSERT_EQ(e2->BitMask, (1u << 1));
    ASSERT_EQ(e2->RawMask, pfDescs[0].data[0]);

    /* Unmapped bits (e.g. IMP_TCM bit 0, IGU bit 1, NCSI bit 0) must not produce false events */
    memset(mpfDescs, 0, sizeof(mpfDescs));
    A222RasLogInit(&log);
    mpfDescs[0].data[0] = (1u << 0);
    A222RasWriteBulkWord(&mpfDescs[3], 0u, (1u << 1));
    A222RasWriteBulkWord(&mpfDescs[9], 0u, (1u << 0));
    lvl = A222RasDecodeMpfRas(mpfDescs, 12u, &log, 9100ULL);
    ASSERT_EQ(lvl, A222_RAS_RESET_NONE);
    ASSERT_U64_EQ(log.TotalEvents, 0ULL);
    ASSERT_EQ(log.LastMpfRasMask, 0u);

    /* PF MSI-X bit 10 is masked off by HCLGE_SSU_PORT_INT_MSIX_MASK (0x7BFF) */
    memset(pfDescs, 0, sizeof(pfDescs));
    A222RasLogInit(&log);
    pfDescs[0].data[0] = (1u << 10);
    lvl = A222RasDecodePfMsix(pfDescs, 6u, &log, 9200ULL);
    ASSERT_EQ(lvl, A222_RAS_RESET_NONE);
    ASSERT_U64_EQ(log.TotalEvents, 0ULL);
}

int main(void) {
    RUN_TEST(TestMergeResetLevelAndHelpers);
    RUN_TEST(TestMpfRasNonFatalErrors);
    RUN_TEST(TestMpfRasFatalErrors);
    RUN_TEST(TestPfRasDecodeSeverities);
    RUN_TEST(TestMsixDecoders);
    RUN_TEST(TestPrepareClearDescsPreservesPayload);
    RUN_TEST(TestRingBufferWraparound);
    RUN_TEST(TestTruncatedBdNumAndNullSafety);
    RUN_TEST(TestMixedSeveritiesAndLargerBdNum);
    TEST_SUMMARY();
    return (gTestsFailed == 0) ? 0 : 1;
}
