#include "a222_proto.h"
#include "test_framework.h"

static A222ProtoCmdDesc MakeDesc(uint16_t opcode, uint16_t flags, uint16_t ret, uint32_t seed) {
    A222ProtoCmdDesc desc;
    memset(&desc, 0, sizeof(desc));
    desc.opcode = opcode;
    desc.flags = flags;
    desc.ret = ret;
    desc.reserved = (uint16_t)(seed ^ 0x5A5Au);
    for (uint32_t idx = 0u; idx < 6u; idx++) {
        desc.data[idx] = (seed << 8) | idx;
    }
    return desc;
}

static void FillRingSentinel(A222ProtoCmdDesc *ring, uint16_t ringSize) {
    memset(ring, 0xA5, (size_t)ringSize * sizeof(A222ProtoCmdDesc));
}

static void AssertPktBufValidBits(const A222PktBufCfg *cfg) {
    for (uint32_t idx = 0u; idx < 8u; idx++) {
        ASSERT_TRUE((cfg->TxBufUnits[idx] & 0x8000u) != 0u);
        ASSERT_TRUE((cfg->RxPrivUnits[idx] & 0x8000u) != 0u);
        ASSERT_TRUE((cfg->RxPrivWlHigh[idx] & 0x8000u) != 0u);
        ASSERT_TRUE((cfg->RxPrivWlLow[idx] & 0x8000u) != 0u);
        ASSERT_TRUE((cfg->RxComThrdHigh[idx] & 0x8000u) != 0u);
        ASSERT_TRUE((cfg->RxComThrdLow[idx] & 0x8000u) != 0u);
    }
    ASSERT_TRUE((cfg->RxSharedUnits & 0x8000u) != 0u);
    ASSERT_TRUE((cfg->RxComWlHigh & 0x8000u) != 0u);
    ASSERT_TRUE((cfg->RxComWlLow & 0x8000u) != 0u);
}

static void TestStructLayout(void) {
    ASSERT_EQ(sizeof(A222ProtoCmdDesc), 32u);
    ASSERT_EQ(sizeof(A222CfgParamRaw), 32u);
    ASSERT_EQ(A222_CMQ_DESC_NUM, 1024u);
    ASSERT_EQ(offsetof(A222ProtoCmdDesc, data), 8u);
    ASSERT_EQ(offsetof(A222CfgParamRaw, macAddr), 8u);
    ASSERT_EQ(offsetof(A222CfgParamRaw, numaNodeMap), 16u);
    ASSERT_EQ(offsetof(A222CfgParamRaw, speedAbility), 20u);
    ASSERT_EQ(offsetof(A222CfgParamRaw, vlanAndExtSpeed), 21u);
    ASSERT_EQ(offsetof(A222CfgParamRaw, pfRssAndTxSpare), 24u);
}

static void TestCsqNextIndex(void) {
    ASSERT_EQ(A222CsqNextIndex(0u, 1u, A222_CMQ_DESC_NUM), 1u);
    ASSERT_EQ(A222CsqNextIndex(100u, 5u, A222_CMQ_DESC_NUM), 105u);
    ASSERT_EQ(A222CsqNextIndex(1022u, 2u, A222_CMQ_DESC_NUM), 0u);
    ASSERT_EQ(A222CsqNextIndex(1022u, 5u, A222_CMQ_DESC_NUM), 3u);
    ASSERT_EQ(A222CsqNextIndex(0u, 1024u, A222_CMQ_DESC_NUM), 0u);
    ASSERT_EQ(A222CsqNextIndex(500u, 1024u, A222_CMQ_DESC_NUM), 500u);
    ASSERT_EQ(A222CsqNextIndex(1023u, 1u, A222_CMQ_DESC_NUM), 0u);
    ASSERT_EQ(A222CsqNextIndex(10u, 5u, 0u), 0u);
}

static void TestCsqNormalCopyInOut(void) {
    A222ProtoCmdDesc ring[A222_CMQ_DESC_NUM];
    A222ProtoCmdDesc sentinel;
    memset(&sentinel, 0xA5, sizeof(sentinel));
    FillRingSentinel(ring, A222_CMQ_DESC_NUM);

    A222ProtoCmdDesc src[3];
    for (uint16_t idx = 0u; idx < 3u; idx++) {
        src[idx] = MakeDesc((uint16_t)(0x0020u + idx), 0x0019u, 0u, (uint32_t)(10u + idx));
    }

    uint16_t newNtu = 0xFFFFu;
    ASSERT_TRUE(A222CsqCopyIn(ring, A222_CMQ_DESC_NUM, 10u, src, 3u, &newNtu));
    ASSERT_EQ(newNtu, 13u);

    /* Verify descriptors written at [10..12] and neighbors untouched */
    ASSERT_MEM_EQ(&ring[9], &sentinel, sizeof(sentinel));
    ASSERT_MEM_EQ(&ring[10], &src[0], 3u * sizeof(A222ProtoCmdDesc));
    ASSERT_MEM_EQ(&ring[13], &sentinel, sizeof(sentinel));

    /* Simulate firmware updating response payload in ring */
    for (uint16_t idx = 0u; idx < 3u; idx++) {
        ring[10u + idx].data[5] = 0xDEAD0000u + idx;
    }

    A222ProtoCmdDesc dst[3];
    memset(dst, 0, sizeof(dst));
    ASSERT_TRUE(A222CsqCopyOut(ring, A222_CMQ_DESC_NUM, 10u, dst, 3u));
    ASSERT_MEM_EQ(dst, &ring[10], 3u * sizeof(A222ProtoCmdDesc));
    ASSERT_EQ(dst[0].data[5], 0xDEAD0000u);
    ASSERT_EQ(dst[2].data[5], 0xDEAD0002u);
}

static void TestCsqExactBoundaryWrap(void) {
    A222ProtoCmdDesc ring[A222_CMQ_DESC_NUM];
    A222ProtoCmdDesc sentinel;
    memset(&sentinel, 0xA5, sizeof(sentinel));
    FillRingSentinel(ring, A222_CMQ_DESC_NUM);

    A222ProtoCmdDesc src[2];
    src[0] = MakeDesc(0x0025u, 0x0019u, 0u, 0x11u);
    src[1] = MakeDesc(0x0025u, 0x0019u, 0u, 0x22u);

    uint16_t newNtu = 0xFFFFu;
    ASSERT_TRUE(A222CsqCopyIn(ring, A222_CMQ_DESC_NUM, 1022u, src, 2u, &newNtu));
    ASSERT_EQ(newNtu, 0u);

    ASSERT_MEM_EQ(&ring[1021], &sentinel, sizeof(sentinel));
    ASSERT_MEM_EQ(&ring[1022], &src[0], sizeof(A222ProtoCmdDesc));
    ASSERT_MEM_EQ(&ring[1023], &src[1], sizeof(A222ProtoCmdDesc));
    ASSERT_MEM_EQ(&ring[0], &sentinel, sizeof(sentinel));

    ring[1022].data[0] = 0xCAFE0001u;
    ring[1023].data[0] = 0xCAFE0002u;

    A222ProtoCmdDesc dst[2];
    memset(dst, 0, sizeof(dst));
    ASSERT_TRUE(A222CsqCopyOut(ring, A222_CMQ_DESC_NUM, 1022u, dst, 2u));
    ASSERT_MEM_EQ(&dst[0], &ring[1022], sizeof(A222ProtoCmdDesc));
    ASSERT_MEM_EQ(&dst[1], &ring[1023], sizeof(A222ProtoCmdDesc));
    ASSERT_EQ(dst[0].data[0], 0xCAFE0001u);
    ASSERT_EQ(dst[1].data[0], 0xCAFE0002u);
}

static void TestCsqWrapAroundSpanningZero(void) {
    A222ProtoCmdDesc ring[A222_CMQ_DESC_NUM];
    A222ProtoCmdDesc sentinel;
    memset(&sentinel, 0xA5, sizeof(sentinel));
    FillRingSentinel(ring, A222_CMQ_DESC_NUM);

    A222ProtoCmdDesc src[5];
    for (uint16_t idx = 0u; idx < 5u; idx++) {
        src[idx] = MakeDesc((uint16_t)(0x1000u + idx), 0x0019u, 0u, (uint32_t)(0x30u + idx));
    }

    uint16_t newNtu = 0xFFFFu;
    ASSERT_TRUE(A222CsqCopyIn(ring, A222_CMQ_DESC_NUM, 1022u, src, 5u, &newNtu));
    ASSERT_EQ(newNtu, 3u);

    /* Verify all 5 slots copied in across wrap boundary */
    ASSERT_MEM_EQ(&ring[1021], &sentinel, sizeof(sentinel));
    ASSERT_MEM_EQ(&ring[1022], &src[0], sizeof(A222ProtoCmdDesc));
    ASSERT_MEM_EQ(&ring[1023], &src[1], sizeof(A222ProtoCmdDesc));
    ASSERT_MEM_EQ(&ring[0], &src[2], sizeof(A222ProtoCmdDesc));
    ASSERT_MEM_EQ(&ring[1], &src[3], sizeof(A222ProtoCmdDesc));
    ASSERT_MEM_EQ(&ring[2], &src[4], sizeof(A222ProtoCmdDesc));
    ASSERT_MEM_EQ(&ring[3], &sentinel, sizeof(sentinel));

    /* Mutate all 5 slots including final wrapped slot ring[2] */
    ring[1022].data[3] = 0xBEEF0000u;
    ring[1023].data[3] = 0xBEEF0001u;
    ring[0].data[3]    = 0xBEEF0002u;
    ring[1].data[3]    = 0xBEEF0003u;
    ring[2].data[3]    = 0xBEEF0004u;

    A222ProtoCmdDesc dst[5];
    memset(dst, 0x55, sizeof(dst));
    ASSERT_TRUE(A222CsqCopyOut(ring, A222_CMQ_DESC_NUM, 1022u, dst, 5u));

    ASSERT_MEM_EQ(&dst[0], &ring[1022], sizeof(A222ProtoCmdDesc));
    ASSERT_MEM_EQ(&dst[1], &ring[1023], sizeof(A222ProtoCmdDesc));
    ASSERT_MEM_EQ(&dst[2], &ring[0], sizeof(A222ProtoCmdDesc));
    ASSERT_MEM_EQ(&dst[3], &ring[1], sizeof(A222ProtoCmdDesc));
    ASSERT_MEM_EQ(&dst[4], &ring[2], sizeof(A222ProtoCmdDesc));
    ASSERT_EQ(dst[4].data[3], 0xBEEF0004u);
}

static void TestCsqFullRingCopy(void) {
    A222ProtoCmdDesc ring[A222_CMQ_DESC_NUM];
    A222ProtoCmdDesc src[A222_CMQ_DESC_NUM];
    A222ProtoCmdDesc dst[A222_CMQ_DESC_NUM];

    for (uint16_t idx = 0u; idx < A222_CMQ_DESC_NUM; idx++) {
        src[idx] = MakeDesc(idx, 0x0011u, 0u, (uint32_t)idx + 1u);
    }

    /* Full ring from start = 0 */
    FillRingSentinel(ring, A222_CMQ_DESC_NUM);
    uint16_t newNtu = 0xFFFFu;
    ASSERT_TRUE(A222CsqCopyIn(ring, A222_CMQ_DESC_NUM, 0u, src, A222_CMQ_DESC_NUM, &newNtu));
    ASSERT_EQ(newNtu, 0u);
    memset(dst, 0, sizeof(dst));
    ASSERT_TRUE(A222CsqCopyOut(ring, A222_CMQ_DESC_NUM, 0u, dst, A222_CMQ_DESC_NUM));
    ASSERT_MEM_EQ(dst, src, sizeof(src));

    /* Full ring from non-zero start = 777 */
    FillRingSentinel(ring, A222_CMQ_DESC_NUM);
    newNtu = 0xFFFFu;
    ASSERT_TRUE(A222CsqCopyIn(ring, A222_CMQ_DESC_NUM, 777u, src, A222_CMQ_DESC_NUM, &newNtu));
    ASSERT_EQ(newNtu, 777u);
    ASSERT_MEM_EQ(&ring[777], &src[0], sizeof(A222ProtoCmdDesc));
    ASSERT_MEM_EQ(&ring[776], &src[A222_CMQ_DESC_NUM - 1u], sizeof(A222ProtoCmdDesc));
    memset(dst, 0, sizeof(dst));
    ASSERT_TRUE(A222CsqCopyOut(ring, A222_CMQ_DESC_NUM, 777u, dst, A222_CMQ_DESC_NUM));
    ASSERT_MEM_EQ(dst, src, sizeof(src));
}

static void TestCsqInvalidArgs(void) {
    A222ProtoCmdDesc ring[16];
    A222ProtoCmdDesc buf[16];
    uint16_t newNtu = 42u;

    memset(ring, 0, sizeof(ring));
    memset(buf, 0, sizeof(buf));

    /* Copy-in invalid arguments */
    ASSERT_FALSE(A222CsqCopyIn(NULL, 16u, 0u, buf, 1u, &newNtu));
    ASSERT_FALSE(A222CsqCopyIn(ring, 16u, 0u, NULL, 1u, &newNtu));
    ASSERT_FALSE(A222CsqCopyIn(ring, 16u, 0u, buf, 1u, NULL));
    ASSERT_FALSE(A222CsqCopyIn(ring, 0u, 0u, buf, 1u, &newNtu));
    ASSERT_FALSE(A222CsqCopyIn(ring, 16u, 16u, buf, 1u, &newNtu));
    ASSERT_FALSE(A222CsqCopyIn(ring, 16u, 100u, buf, 1u, &newNtu));
    ASSERT_FALSE(A222CsqCopyIn(ring, 16u, 0u, buf, 0u, &newNtu));
    ASSERT_FALSE(A222CsqCopyIn(ring, 16u, 0u, buf, 17u, &newNtu));
    ASSERT_EQ(newNtu, 42u);

    /* Copy-out invalid arguments */
    ASSERT_FALSE(A222CsqCopyOut(NULL, 16u, 0u, buf, 1u));
    ASSERT_FALSE(A222CsqCopyOut(ring, 16u, 0u, NULL, 1u));
    ASSERT_FALSE(A222CsqCopyOut(ring, 0u, 0u, buf, 1u));
    ASSERT_FALSE(A222CsqCopyOut(ring, 16u, 16u, buf, 1u));
    ASSERT_FALSE(A222CsqCopyOut(ring, 16u, 100u, buf, 1u));
    ASSERT_FALSE(A222CsqCopyOut(ring, 16u, 0u, buf, 0u));
    ASSERT_FALSE(A222CsqCopyOut(ring, 16u, 0u, buf, 17u));
}

static void TestCsqFirstError(void) {
    A222ProtoCmdDesc descs[4];
    for (uint16_t idx = 0u; idx < 4u; idx++) {
        descs[idx] = MakeDesc(0x0001u, 0x0019u, 0u, idx);
    }

    uint16_t errIdx = 0xFFFFu;
    ASSERT_EQ(A222CsqFirstError(descs, 4u, &errIdx), 0u);
    ASSERT_EQ(errIdx, 0xFFFFu);

    ASSERT_EQ(A222CsqFirstError(NULL, 4u, &errIdx), 0u);
    ASSERT_EQ(A222CsqFirstError(descs, 0u, &errIdx), 0u);

    /* Error at last element */
    descs[3].ret = 0x0005u;
    ASSERT_EQ(A222CsqFirstError(descs, 4u, &errIdx), 0x0005u);
    ASSERT_EQ(errIdx, 3u);

    /* Earlier error takes precedence */
    descs[1].ret = 0x0002u;
    ASSERT_EQ(A222CsqFirstError(descs, 4u, &errIdx), 0x0002u);
    ASSERT_EQ(errIdx, 1u);

    /* Chained multi-descriptor command where FW clears NEXT flag on writeback and leaves ret=4 on desc[0] */
    A222ProtoCmdDesc chain[2];
    chain[0] = MakeDesc(0x0903u, 0x0011u, 0x0004u, 1u);
    chain[1] = MakeDesc(0x0903u, 0x0011u, 0x0000u, 2u);
    errIdx = 0xFFFFu;
    ASSERT_EQ(A222CsqCheckRetval(chain, 2u, A222_TRUE, &errIdx), 0u);
    ASSERT_EQ(errIdx, 0xFFFFu);

    /* Final descriptor error in NEXT chain is still reported */
    chain[1].ret = 0x0006u;
    ASSERT_EQ(A222CsqCheckRetval(chain, 2u, A222_TRUE, &errIdx), 0x0006u);
    ASSERT_EQ(errIdx, 1u);

    /* Error at index 0 with NULL errorIndex */
    descs[0].ret = 0x0001u;
    ASSERT_EQ(A222CsqFirstError(descs, 4u, NULL), 0x0001u);
    ASSERT_EQ(A222CsqFirstError(descs, 4u, &errIdx), 0x0001u);
    ASSERT_EQ(errIdx, 0u);
}

static void TestParseCfgParamD920l11Port0(void) {
    /* Captured from D920L11 7d:00.0 (A222) */
    const uint32_t desc0[6] = {
        0x04000000u, 0x00000000u,
        0x04000400u, 0x080001ffu, 0x0d65c4c8u, 0x08014f66u
    };
    const uint32_t desc1[6] = {
        0x04000010u, 0x00000000u,
        0x000000ffu, 0x00000003u, 0x00000000u, 0x00000000u
    };
    const uint8_t expectedMac[6] = { 0xc8u, 0xc4u, 0x65u, 0x0du, 0x66u, 0x4fu };

    A222ParsedCfg cfg;
    memset(&cfg, 0xCC, sizeof(cfg));
    A222ParseCfgParam(desc0, desc1, &cfg);

    ASSERT_MEM_EQ(cfg.MacAddr, expectedMac, 6u);
    ASSERT_EQ(cfg.TcCount, 4u);
    ASSERT_EQ(cfg.TqpDescNum, 1024u);
    ASSERT_EQ(cfg.PhyAddress, 0xffu);
    ASSERT_EQ(cfg.MediaType, 1u);
    ASSERT_EQ(cfg.RxBufSize, 2048u);
    ASSERT_EQ(cfg.DefaultSpeed, 1u);
    ASSERT_EQ(cfg.VfRssSizeMax, 8u);
    ASSERT_EQ(cfg.PfRssSizeMax, 8u);
    ASSERT_EQ(cfg.NumaNodeMap, 0xffu);
    ASSERT_EQ(cfg.SpeedAbility, 0x03u);
    ASSERT_EQ(cfg.VlanFilteringCap, 0u);
    ASSERT_EQ(cfg.UmvSpace, 0u);
    ASSERT_EQ(cfg.TxSpareBufSize, 0u);
    ASSERT_U64_EQ(A222MaxSpeedBps(cfg.SpeedAbility), 10000000000ULL);
}

static void TestParseCfgParamD920l11Port1(void) {
    /* Captured from D920L11 7d:00.1 (A221) */
    const uint32_t desc0[6] = {
        0x04000000u, 0x00000000u,
        0x04000100u, 0x08000201u, 0x0d65c4c8u, 0x01005066u
    };
    const uint32_t desc1[6] = {
        0x04000010u, 0x00000000u,
        0x0000ff00u, 0x000000c1u, 0x00000000u, 0x00000000u
    };
    const uint8_t expectedMac[6] = { 0xc8u, 0xc4u, 0x65u, 0x0du, 0x66u, 0x50u };

    A222ParsedCfg cfg;
    memset(&cfg, 0xCC, sizeof(cfg));
    A222ParseCfgParam(desc0, desc1, &cfg);

    ASSERT_MEM_EQ(cfg.MacAddr, expectedMac, 6u);
    ASSERT_EQ(cfg.TcCount, 1u);
    ASSERT_EQ(cfg.TqpDescNum, 1024u);
    ASSERT_EQ(cfg.PhyAddress, 0x01u);
    ASSERT_EQ(cfg.MediaType, 2u);
    ASSERT_EQ(cfg.RxBufSize, 2048u);
    ASSERT_EQ(cfg.DefaultSpeed, 0u);
    ASSERT_EQ(cfg.VfRssSizeMax, 1u);
    ASSERT_EQ(cfg.PfRssSizeMax, 1u);
    ASSERT_EQ(cfg.NumaNodeMap, 0xff00u);
    ASSERT_EQ(cfg.SpeedAbility, 0xc1u);
    ASSERT_EQ(cfg.VlanFilteringCap, 0u);
    ASSERT_EQ(cfg.UmvSpace, 0u);
    ASSERT_EQ(cfg.TxSpareBufSize, 0u);
    ASSERT_U64_EQ(A222MaxSpeedBps(cfg.SpeedAbility), 1000000000ULL);
}

static void TestParseCfgParamExtSpeedAndPfRss(void) {
    /*
     * Synthetic descriptor verifying:
     * - ExtSpeedAbility = 0x05 (goes into SpeedAbility[13:8], NOT NumaNodeMap)
     * - VlanFilteringCap = 2
     * - SpeedAbility low byte = 0x03
     * - UmvSpace = 0x0240
     * - PfRssShift = 4 -> PfRssSizeMax = 1 << 4 = 16
     * - TxSpare = 3 -> TxSpareBufSize = 3 * 4096 = 12288
     * - NumaNodeMap = 0x000000A5u (must remain unpolluted)
     */
    const uint8_t extSpeed = 0x05u;
    const uint8_t vlanCap = 2u;
    const uint8_t vlanAndExt = (uint8_t)((extSpeed << 2) | vlanCap);
    const uint16_t umvSpace = 0x0240u;
    const uint16_t pfRssAndTxSpare = (uint16_t)(4u | (3u << 4));

    const uint32_t desc0[6] = {
        0x04000000u, 0x00000000u,
        0x02000200u, /* vmdq=0, tc=2, TqpDescNum=512 */
        0x10000107u, /* phy=7, media=1, RxBufSize=4096 */
        0x44332211u, /* mac[0..3] = 11:22:33:44 */
        0x04026655u  /* mac[4..5] = 55:66, DefaultSpeed=2, VfRssSizeMax=4 */
    };
    const uint32_t desc1[6] = {
        0x04000010u, 0x00000000u,
        0x000000A5u,
        0x03u | ((uint32_t)vlanAndExt << 8) | ((uint32_t)umvSpace << 16),
        (uint32_t)pfRssAndTxSpare,
        0x00000000u
    };
    const uint8_t expectedMac[6] = { 0x11u, 0x22u, 0x33u, 0x44u, 0x55u, 0x66u };

    A222ParsedCfg cfg;
    memset(&cfg, 0xEE, sizeof(cfg));
    A222ParseCfgParam(desc0, desc1, &cfg);

    ASSERT_MEM_EQ(cfg.MacAddr, expectedMac, 6u);
    ASSERT_EQ(cfg.TcCount, 2u);
    ASSERT_EQ(cfg.TqpDescNum, 512u);
    ASSERT_EQ(cfg.PhyAddress, 7u);
    ASSERT_EQ(cfg.MediaType, 1u);
    ASSERT_EQ(cfg.RxBufSize, 4096u);
    ASSERT_EQ(cfg.DefaultSpeed, 2u);
    ASSERT_EQ(cfg.VfRssSizeMax, 4u);
    ASSERT_EQ(cfg.PfRssSizeMax, 16u);
    ASSERT_EQ(cfg.TxSpareBufSize, 12288u);
    ASSERT_EQ(cfg.UmvSpace, 0x0240u);
    ASSERT_EQ(cfg.VlanFilteringCap, 2u);
    ASSERT_EQ(cfg.NumaNodeMap, 0x000000A5u);
    ASSERT_EQ(cfg.SpeedAbility, 0x0503u);
    /* extSpeed 0x05 sets bit 8 (200G_R4_EXT) and bit 10 (100G_R2) -> max 200Gbps */
    ASSERT_U64_EQ(A222MaxSpeedBps(cfg.SpeedAbility), 200000000000ULL);
}

static void TestMaxSpeedBps(void) {
    ASSERT_U64_EQ(A222MaxSpeedBps(0u), 0ULL);
    ASSERT_U64_EQ(A222MaxSpeedBps(0xF000u), 0ULL);
    ASSERT_U64_EQ(A222MaxSpeedBps((uint16_t)A222_MAC_SPEED_10M_BIT), 10000000ULL);
    ASSERT_U64_EQ(A222MaxSpeedBps((uint16_t)A222_MAC_SPEED_100M_BIT), 100000000ULL);
    ASSERT_U64_EQ(A222MaxSpeedBps((uint16_t)A222_MAC_SPEED_1G_BIT), 1000000000ULL);
    ASSERT_U64_EQ(A222MaxSpeedBps((uint16_t)A222_MAC_SPEED_10G_BIT), 10000000000ULL);
    ASSERT_U64_EQ(A222MaxSpeedBps((uint16_t)A222_MAC_SPEED_25G_BIT), 25000000000ULL);
    ASSERT_U64_EQ(A222MaxSpeedBps((uint16_t)A222_MAC_SPEED_40G_BIT), 40000000000ULL);
    ASSERT_U64_EQ(A222MaxSpeedBps((uint16_t)A222_MAC_SPEED_50G_R1_BIT), 50000000000ULL);
    ASSERT_U64_EQ(A222MaxSpeedBps((uint16_t)A222_MAC_SPEED_50G_R2_BIT), 50000000000ULL);
    ASSERT_U64_EQ(A222MaxSpeedBps((uint16_t)A222_MAC_SPEED_100G_R2_BIT), 100000000000ULL);
    ASSERT_U64_EQ(A222MaxSpeedBps((uint16_t)A222_MAC_SPEED_100G_R4_BIT), 100000000000ULL);
    ASSERT_U64_EQ(A222MaxSpeedBps((uint16_t)A222_MAC_SPEED_200G_R4_BIT), 200000000000ULL);
    ASSERT_U64_EQ(A222MaxSpeedBps((uint16_t)A222_MAC_SPEED_200G_R4_EXT_BIT), 200000000000ULL);

    /* Combined bitmasks must return the highest supported speed */
    ASSERT_U64_EQ(A222MaxSpeedBps((uint16_t)(A222_MAC_SPEED_10M_BIT | A222_MAC_SPEED_100M_BIT | A222_MAC_SPEED_1G_BIT)), 1000000000ULL);
    ASSERT_U64_EQ(A222MaxSpeedBps((uint16_t)(A222_MAC_SPEED_1G_BIT | A222_MAC_SPEED_10G_BIT | A222_MAC_SPEED_25G_BIT)), 25000000000ULL);
    ASSERT_U64_EQ(A222MaxSpeedBps((uint16_t)(A222_MAC_SPEED_10M_BIT | A222_MAC_SPEED_200G_R4_BIT)), 200000000000ULL);
}

static void TestPktBufCalc(void) {
    A222PktBufCfg cfg;

    /* 1. D920L11 7d:00.0 (A222, DCB=true): Buf=16224<<7, Tx=426<<7, Dv=280<<7 */
    static const uint32_t port0Mtus[2] = { 1500u, 9000u };
    for (size_t idx = 0u; idx < sizeof(port0Mtus) / sizeof(port0Mtus[0]); idx++) {
        uint32_t mps = A222MtuToMps(port0Mtus[idx]);
        memset(&cfg, 0xCC, sizeof(cfg));
        ASSERT_TRUE(A222CalcPacketBuffers(16224u << 7, 426u << 7, 280u << 7, mps, A222_TRUE, &cfg));
        AssertPktBufValidBits(&cfg);

        ASSERT_EQ(cfg.TxBufUnits[0], 0x81AAu);
        ASSERT_EQ(cfg.RxPrivUnits[0], 0xB78Au);
        ASSERT_EQ(cfg.RxSharedUnits, 0x8000u);
        ASSERT_EQ(cfg.RxPrivWlHigh[0], 0xB672u);
        ASSERT_EQ(cfg.RxPrivWlLow[0], 0xB642u);
        ASSERT_EQ(cfg.RxComWlHigh, 0x8000u);
        ASSERT_EQ(cfg.RxComWlLow, 0x8000u);
        ASSERT_EQ(cfg.SendDcbWl, A222_TRUE);

        /* Waterline invariants against allocated TC0 private pool */
        ASSERT_TRUE((cfg.RxPrivWlHigh[0] & 0x7FFFu) > (cfg.RxPrivWlLow[0] & 0x7FFFu));
        ASSERT_TRUE((cfg.RxPrivWlHigh[0] & 0x7FFFu) <= (cfg.RxPrivUnits[0] & 0x7FFFu));

        for (uint32_t tc = 1u; tc < 8u; tc++) {
            ASSERT_EQ(cfg.TxBufUnits[tc], 0x8000u);
            ASSERT_EQ(cfg.RxPrivUnits[tc], 0x8000u);
            ASSERT_EQ(cfg.RxPrivWlHigh[tc], 0x8000u);
            ASSERT_EQ(cfg.RxPrivWlLow[tc], 0x8000u);
        }
        for (uint32_t tc = 0u; tc < 8u; tc++) {
            ASSERT_EQ(cfg.RxComThrdHigh[tc], 0x8000u);
            ASSERT_EQ(cfg.RxComThrdLow[tc], 0x8000u);
        }
    }

    /* 2. D920L11 7d:00.1 (A221, DCB=false): Buf=632<<7, Tx=284<<7, Dv=200<<7 */
    static const struct {
        uint32_t mtu;
        uint16_t expComWlHigh;
        uint16_t expComWlLow;
        uint16_t expComThrdHigh;
        uint16_t expComThrdLow;
    } port1Cases[2] = {
        { 1500u, 0x8150u, 0x8128u, 0x8034u, 0x800Cu },
        { 9000u, 0x8114u, 0x80ECu, 0x8070u, 0x8048u }
    };

    for (size_t idx = 0u; idx < sizeof(port1Cases) / sizeof(port1Cases[0]); idx++) {
        uint32_t mps = A222MtuToMps(port1Cases[idx].mtu);
        memset(&cfg, 0xCC, sizeof(cfg));
        ASSERT_TRUE(A222CalcPacketBuffers(632u << 7, 284u << 7, 200u << 7, mps, A222_FALSE, &cfg));
        AssertPktBufValidBits(&cfg);

        ASSERT_EQ(cfg.TxBufUnits[0], 0x811Cu);
        ASSERT_EQ(cfg.RxSharedUnits, 0x815Cu);
        ASSERT_EQ(cfg.RxComWlHigh, port1Cases[idx].expComWlHigh);
        ASSERT_EQ(cfg.RxComWlLow, port1Cases[idx].expComWlLow);
        ASSERT_EQ(cfg.SendDcbWl, A222_FALSE);

        /* Waterline and threshold invariants against allocated shared pool */
        ASSERT_TRUE((cfg.RxComWlHigh & 0x7FFFu) > (cfg.RxComWlLow & 0x7FFFu));
        ASSERT_TRUE((cfg.RxComWlHigh & 0x7FFFu) <= (cfg.RxSharedUnits & 0x7FFFu));

        for (uint32_t tc = 1u; tc < 8u; tc++) {
            ASSERT_EQ(cfg.TxBufUnits[tc], 0x8000u);
        }
        for (uint32_t tc = 0u; tc < 8u; tc++) {
            ASSERT_EQ(cfg.RxPrivUnits[tc], 0x8000u);
            ASSERT_EQ(cfg.RxComThrdHigh[tc], port1Cases[idx].expComThrdHigh);
            ASSERT_EQ(cfg.RxComThrdLow[tc], port1Cases[idx].expComThrdLow);
            ASSERT_TRUE((cfg.RxComThrdHigh[tc] & 0x7FFFu) > (cfg.RxComThrdLow[tc] & 0x7FFFu));
            ASSERT_TRUE((cfg.RxComThrdHigh[tc] & 0x7FFFu) <= (cfg.RxSharedUnits & 0x7FFFu));
        }
    }

    /* 3. DCB fallback tier 0 (priv0 = 2 * alignedMps + dvAlloc, remainder to shared) */
    memset(&cfg, 0xCC, sizeof(cfg));
    ASSERT_TRUE(A222CalcPacketBuffers(4096u + 8192u, 4096u, 256u, 1526u, A222_TRUE, &cfg));
    AssertPktBufValidBits(&cfg);
    ASSERT_EQ(cfg.TxBufUnits[0], (uint16_t)((4096u >> 7) | 0x8000u));
    ASSERT_EQ(cfg.RxPrivUnits[0], (uint16_t)((3328u >> 7) | 0x8000u));
    ASSERT_EQ(cfg.RxPrivWlHigh[0], (uint16_t)((3072u >> 7) | 0x8000u));
    ASSERT_EQ(cfg.RxPrivWlLow[0], 0x8000u);
    ASSERT_EQ(cfg.RxSharedUnits, (uint16_t)((4864u >> 7) | 0x8000u));
    ASSERT_TRUE((cfg.RxComWlHigh & 0x7FFFu) > (cfg.RxComWlLow & 0x7FFFu));
    ASSERT_TRUE((cfg.RxComWlHigh & 0x7FFFu) <= (cfg.RxSharedUnits & 0x7FFFu));
    ASSERT_TRUE((cfg.RxComThrdHigh[0] & 0x7FFFu) > (cfg.RxComThrdLow[0] & 0x7FFFu));
    ASSERT_TRUE((cfg.RxComThrdHigh[0] & 0x7FFFu) <= (cfg.RxComWlHigh & 0x7FFFu));
    ASSERT_EQ(cfg.SendDcbWl, A222_TRUE);

    /* 4. DCB fallback tier 1 (priv0 = alignedMps + dvAlloc, remainder to shared) */
    memset(&cfg, 0xCC, sizeof(cfg));
    ASSERT_TRUE(A222CalcPacketBuffers(4096u + 5632u, 4096u, 256u, 1526u, A222_TRUE, &cfg));
    AssertPktBufValidBits(&cfg);
    ASSERT_EQ(cfg.TxBufUnits[0], (uint16_t)((4096u >> 7) | 0x8000u));
    ASSERT_EQ(cfg.RxPrivUnits[0], (uint16_t)((1792u >> 7) | 0x8000u));
    ASSERT_EQ(cfg.RxPrivWlHigh[0], (uint16_t)((1536u >> 7) | 0x8000u));
    ASSERT_EQ(cfg.RxPrivWlLow[0], 0x8000u);
    ASSERT_EQ(cfg.RxSharedUnits, (uint16_t)((3840u >> 7) | 0x8000u));
    ASSERT_TRUE((cfg.RxComWlHigh & 0x7FFFu) > (cfg.RxComWlLow & 0x7FFFu));
    ASSERT_TRUE((cfg.RxComWlHigh & 0x7FFFu) <= (cfg.RxSharedUnits & 0x7FFFu));
    ASSERT_EQ(cfg.SendDcbWl, A222_TRUE);

    /* 5. DCB fallback tier 2 (drops TC0 priv to 0, puts all RX into shared pool) */
    memset(&cfg, 0xCC, sizeof(cfg));
    ASSERT_TRUE(A222CalcPacketBuffers(16384u + 32768u, 16384u, 25600u, 1526u, A222_TRUE, &cfg));
    AssertPktBufValidBits(&cfg);
    ASSERT_EQ(cfg.TxBufUnits[0], (uint16_t)((16384u >> 7) | 0x8000u));
    ASSERT_EQ(cfg.RxPrivUnits[0], 0x8000u);
    ASSERT_EQ(cfg.RxSharedUnits, (uint16_t)((32768u >> 7) | 0x8000u));
    ASSERT_EQ(cfg.RxComWlHigh, (uint16_t)(((32768u - 25600u) >> 7) | 0x8000u));
    ASSERT_EQ(cfg.RxComWlLow, (uint16_t)(((32768u - 25600u - 768u) >> 7) | 0x8000u));
    ASSERT_TRUE((cfg.RxComWlHigh & 0x7FFFu) > (cfg.RxComWlLow & 0x7FFFu));
    ASSERT_TRUE((cfg.RxComWlHigh & 0x7FFFu) <= (cfg.RxSharedUnits & 0x7FFFu));
    ASSERT_EQ(cfg.SendDcbWl, A222_TRUE);

    /* 6. Default txBuf (0x4000) and dvBuf (0xA000) when 0 passed */
    memset(&cfg, 0xCC, sizeof(cfg));
    ASSERT_TRUE(A222CalcPacketBuffers(0x108000u, 0u, 0u, 1526u, A222_TRUE, &cfg));
    AssertPktBufValidBits(&cfg);
    ASSERT_EQ(cfg.TxBufUnits[0], (uint16_t)((0x4000u >> 7) | 0x8000u));
    ASSERT_TRUE((cfg.RxPrivUnits[0] & 0x7FFFu) > 0u);
    ASSERT_EQ(cfg.RxSharedUnits, 0x8000u);
    ASSERT_TRUE((cfg.RxPrivWlHigh[0] & 0x7FFFu) > (cfg.RxPrivWlLow[0] & 0x7FFFu));
    ASSERT_TRUE((cfg.RxPrivWlHigh[0] & 0x7FFFu) <= (cfg.RxPrivUnits[0] & 0x7FFFu));

    /* 7. Error rejections: NULL, zero/oversize args, insufficient RAM */
    ASSERT_FALSE(A222CalcPacketBuffers(16224u << 7, 426u << 7, 280u << 7, 1526u, A222_TRUE, NULL));
    ASSERT_FALSE(A222CalcPacketBuffers(0u, 426u << 7, 280u << 7, 1526u, A222_TRUE, &cfg));
    ASSERT_FALSE(A222CalcPacketBuffers(16224u << 7, 426u << 7, 280u << 7, 0u, A222_TRUE, &cfg));
    ASSERT_FALSE(A222CalcPacketBuffers(16224u << 7, 426u << 7, 280u << 7, 0x01000000u, A222_TRUE, &cfg));
    ASSERT_FALSE(A222CalcPacketBuffers(16224u << 7, 0x10000000u, 280u << 7, 1526u, A222_TRUE, &cfg));
    ASSERT_FALSE(A222CalcPacketBuffers(16224u << 7, 426u << 7, 0x10000000u, 1526u, A222_TRUE, &cfg));
    ASSERT_FALSE(A222CalcPacketBuffers(426u << 7, 426u << 7, 280u << 7, 1526u, A222_TRUE, &cfg));
    ASSERT_FALSE(A222CalcPacketBuffers(400u << 7, 426u << 7, 280u << 7, 1526u, A222_TRUE, &cfg));
    ASSERT_FALSE(A222CalcPacketBuffers(284u << 7, 284u << 7, 200u << 7, 1526u, A222_FALSE, &cfg));
    /* Non-DCB: rxTotal smaller than minShared (1536 + 5120 + 25600 = 32256) */
    ASSERT_FALSE(A222CalcPacketBuffers((284u << 7) + 32000u, 284u << 7, 200u << 7, 1526u, A222_FALSE, &cfg));
    /* DCB: rxTotal smaller than minShared (2 * 1536 + 25600 = 28672) */
    ASSERT_FALSE(A222CalcPacketBuffers((284u << 7) + 28416u, 284u << 7, 200u << 7, 1526u, A222_TRUE, &cfg));
}

static void TestShaperParamCalc(void) {
    /* Zero rate or zero tick returns 0 */
    ASSERT_EQ(A222CalcShaperParam(0u, 48u), 0u);
    ASSERT_EQ(A222CalcShaperParam(0u, 192u), 0u);
    ASSERT_EQ(A222CalcShaperParam(0u, 1536u), 0u);
    ASSERT_EQ(A222CalcShaperParam(10000u, 0u), 0u);
    ASSERT_EQ(A222CalcShaperParam(0u, 0u), 0u);

    static const uint32_t rates[] = {
        10u, 100u, 1000u, 10000u, 25000u, 40000u, 50000u, 100000u, 200000u
    };
    static const uint32_t ticks[] = { 48u, 192u, 1536u };

    for (size_t rateIdx = 0u; rateIdx < sizeof(rates) / sizeof(rates[0]); rateIdx++) {
        for (size_t tickIdx = 0u; tickIdx < sizeof(ticks) / sizeof(ticks[0]); tickIdx++) {
            uint32_t rateMbps = rates[rateIdx];
            uint32_t tick = ticks[tickIdx];
            uint32_t word = A222CalcShaperParam(rateMbps, tick);

            uint32_t irB = (word >> 0) & 0xFFu;
            uint32_t irU = (word >> 8) & 0x0Fu;
            uint32_t irS = (word >> 12) & 0x0Fu;
            uint32_t bsB = (word >> 16) & 0x1Fu;
            uint32_t bsS = (word >> 21) & 0x1Fu;

            ASSERT_EQ(bsB, 5u);
            ASSERT_EQ(bsS, 20u);
            ASSERT_EQ(word >> 26, 0u);
            ASSERT_TRUE(irB >= 1u && irB <= 255u);
            ASSERT_TRUE(irU <= 15u);
            ASSERT_TRUE(irS <= 15u);

            double achievedRate = ((double)irB * (double)(1u << irU) * 8000.0) /
                                  ((double)tick * (double)(1u << irS));
            double diff = achievedRate - (double)rateMbps;
            if (diff < 0.0) {
                diff = -diff;
            }
            double relErr = diff / (double)rateMbps;
            ASSERT_TRUE(relErr < 0.005);
        }
    }

    /* Exact match case: target = 21000 * 48 = 1008000 = 126 * 8000 */
    {
        uint32_t exactWord = A222CalcShaperParam(21000u, 48u);
        uint32_t irB = (exactWord >> 0) & 0xFFu;
        uint32_t irU = (exactWord >> 8) & 0x0Fu;
        uint32_t irS = (exactWord >> 12) & 0x0Fu;
        uint32_t bsB = (exactWord >> 16) & 0x1Fu;
        uint32_t bsS = (exactWord >> 21) & 0x1Fu;
        double achievedRate = ((double)irB * (double)(1u << irU) * 8000.0) /
                              (48.0 * (double)(1u << irS));
        ASSERT_EQ(bsB, 5u);
        ASSERT_EQ(bsS, 20u);
        ASSERT_TRUE(irB >= 1u && irB <= 255u);
        ASSERT_TRUE(achievedRate == 21000.0);
    }

    /* Saturation on huge rates (target >= 255 * 8000 * 2^15) */
    {
        uint32_t satWord = A222CalcShaperParam(0xFFFFFFFFu, 1536u);
        ASSERT_EQ((satWord >> 0) & 0xFFu, 255u);
        ASSERT_EQ((satWord >> 8) & 0x0Fu, 15u);
        ASSERT_EQ((satWord >> 12) & 0x0Fu, 0u);
        ASSERT_EQ((satWord >> 16) & 0x1Fu, 5u);
        ASSERT_EQ((satWord >> 21) & 0x1Fu, 20u);
        ASSERT_EQ(satWord >> 26, 0u);
    }
}

static void TestSpeedConversions(void) {
    static const struct {
        uint8_t fw;
        uint32_t mbps;
    } table[] = {
        { 0u, 1000u },
        { 1u, 10000u },
        { 2u, 25000u },
        { 3u, 40000u },
        { 4u, 50000u },
        { 5u, 100000u },
        { 6u, 10u },
        { 7u, 100u },
        { 8u, 200000u },
    };

    for (size_t idx = 0u; idx < sizeof(table) / sizeof(table[0]); idx++) {
        ASSERT_EQ(A222FwSpeedToMbps(table[idx].fw), table[idx].mbps);
        ASSERT_EQ(A222MbpsToFwSpeed(table[idx].mbps), table[idx].fw);
    }

    ASSERT_EQ(A222FwSpeedToMbps(9u), 0u);
    ASSERT_EQ(A222FwSpeedToMbps(0xFFu), 0u);
    ASSERT_EQ(A222MbpsToFwSpeed(0u), 0xFFu);
    ASSERT_EQ(A222MbpsToFwSpeed(2500u), 0xFFu);

    /* Speed/duplex command byte encoding */
    ASSERT_EQ(A222EncodeSpeedDupByte(1u, A222_TRUE), 0x81u);  /* 10G Full */
    ASSERT_EQ(A222EncodeSpeedDupByte(0u, A222_TRUE), 0x80u);  /* 1G Full */
    ASSERT_EQ(A222EncodeSpeedDupByte(7u, A222_FALSE), 0x07u); /* 100M Half */
    ASSERT_EQ(A222EncodeSpeedDupByte(0xFFu, A222_FALSE), 0x3Fu);
}

static void TestVectorAndRssEncoders(void) {
    /* Vector ring entries: (type & 3) | ((tqpIdx & 0x7FF) << 2) | ((glIdx & 3) << 13) */
    ASSERT_EQ(A222EncodeVectorRingEntry(0u, 0u, 1u), 0x2000u); /* TX q0 GL1 */
    ASSERT_EQ(A222EncodeVectorRingEntry(1u, 0u, 0u), 0x0001u); /* RX q0 GL0 */
    ASSERT_EQ(A222EncodeVectorRingEntry(1u, 5u, 2u), 0x4015u); /* RX q5 GL2 */
    ASSERT_EQ(A222EncodeVectorRingEntry(2u, 0x7FFu, 3u), 0x7FFEu); /* max fields */

    /* RSS TC mode: valid(bit15) | sizeLog2[2:0](bits 14:12) | sizeLog2[3](bit 11) | offset(bits 10:0) */
    ASSERT_EQ(A222EncodeRssTcMode(A222_TRUE, 0u, 1u), 0x8000u);
    ASSERT_EQ(A222EncodeRssTcMode(A222_TRUE, 0u, 8u), 0xB000u);
    ASSERT_EQ(A222EncodeRssTcMode(A222_TRUE, 8u, 4u), 0xA008u);
    ASSERT_EQ(A222EncodeRssTcMode(A222_TRUE, 0u, 5u), 0xB000u);   /* next power-of-2 of 5 is 8 -> log2=3 */
    ASSERT_EQ(A222EncodeRssTcMode(A222_TRUE, 0u, 256u), 0x8800u); /* log2=8 -> MSB bit 11 set */
    ASSERT_EQ(A222EncodeRssTcMode(A222_FALSE, 0u, 1u), 0x0000u);
}

static void TestRingAndDescriptorHelpers(void) {
    /* Ring advance */
    ASSERT_EQ(A222RingAdvance(0u, 1u, 512u), 1u);
    ASSERT_EQ(A222RingAdvance(511u, 1u, 512u), 0u);
    ASSERT_EQ(A222RingAdvance(510u, 5u, 512u), 3u);
    ASSERT_EQ(A222RingAdvance(70u, 4u, 72u), 2u);
    ASSERT_EQ(A222RingAdvance(10u, 1u, 0u), 0u);

    /* Ring free count (1 sentinel slot reserved to distinguish full from empty) */
    ASSERT_EQ(A222RingFreeCount(0u, 0u, 512u), 511u);     /* empty */
    ASSERT_EQ(A222RingFreeCount(100u, 100u, 512u), 511u); /* empty mid-ring */
    ASSERT_EQ(A222RingFreeCount(10u, 5u, 512u), 506u);    /* 5 in-flight */
    ASSERT_EQ(A222RingFreeCount(511u, 0u, 512u), 0u);     /* full at end */
    ASSERT_EQ(A222RingFreeCount(0u, 1u, 512u), 0u);       /* full wrapped */
    ASSERT_EQ(A222RingFreeCount(2u, 500u, 512u), 497u);   /* wrapped with 14 in-flight */
    ASSERT_EQ(A222RingFreeCount(10u, 11u, 512u), 0u);     /* full mid-ring */
    ASSERT_EQ(A222RingFreeCount(0u, 0u, 0u), 0u);
    ASSERT_EQ(A222RingFreeCount(0u, 0u, 1u), 0u);
    ASSERT_EQ(A222RingFreeCount(512u, 0u, 512u), 0u);

    /* TX descriptor flags and done check */
    ASSERT_EQ(A222TxBdFlags(A222_FALSE), 0x0100u);
    ASSERT_EQ(A222TxBdFlags(A222_TRUE), 0x0110u);
    ASSERT_FALSE(A222TxBdIsDone(0x0100u));
    ASSERT_FALSE(A222TxBdIsDone(0x0110u));
    ASSERT_TRUE(A222TxBdIsDone(0x0000u));
    ASSERT_TRUE(A222TxBdIsDone(0x0010u));

    /* RX descriptor valid, FE, and error checks */
    ASSERT_FALSE(A222RxBdIsValid(0x00000000u));
    ASSERT_TRUE(A222RxBdIsValid(A222_RXD_VLD_MASK));
    ASSERT_TRUE(A222RxBdIsValid(A222_RXD_VLD_MASK | A222_RXD_FE_MASK));

    ASSERT_FALSE(A222RxBdIsFe(A222_RXD_VLD_MASK));
    ASSERT_TRUE(A222RxBdIsFe(A222_RXD_FE_MASK));
    ASSERT_TRUE(A222RxBdIsFe(A222_RXD_VLD_MASK | A222_RXD_FE_MASK));

    ASSERT_FALSE(A222RxBdHasError(0u, 60u, 2048u));
    ASSERT_FALSE(A222RxBdHasError(0u, 2048u, 2048u));
    ASSERT_FALSE(A222RxBdHasError(0x00060000u, 1514u, 2048u)); /* L3E|L4E do not drop */
    ASSERT_TRUE(A222RxBdHasError(0u, 0u, 2048u));              /* zero length */
    ASSERT_TRUE(A222RxBdHasError(0u, 2049u, 2048u));           /* > maxLen */
    ASSERT_TRUE(A222RxBdHasError(A222_RXD_L2E_MASK, 100u, 2048u));
    ASSERT_TRUE(A222RxBdHasError(A222_RXD_TRUNCAT_MASK, 100u, 2048u));
    ASSERT_TRUE(A222RxBdHasError(A222_RXD_ERR_DROP_MASK, 100u, 2048u));
}

static void TestMtuToMpsAndJumboPktBuf(void) {
    /* Clamping and overflow protection */
    ASSERT_EQ(A222MtuToMps(0u), A222_MPS_MIN);
    ASSERT_EQ(A222MtuToMps(68u), A222_MPS_MIN);
    ASSERT_EQ(A222MtuToMps(1499u), A222_MPS_MIN);
    ASSERT_EQ(A222MtuToMps(1500u), 1526u);
    ASSERT_EQ(A222MtuToMps(4074u), 4100u);
    ASSERT_EQ(A222MtuToMps(9000u), 9026u);
    ASSERT_EQ(A222MtuToMps(9702u), A222_MPS_MAX);
    ASSERT_EQ(A222MtuToMps(9703u), A222_MPS_MAX);
    ASSERT_EQ(A222MtuToMps(65535u), A222_MPS_MAX);
    ASSERT_EQ(A222MtuToMps(0xFFFFFFFFu), A222_MPS_MAX);

    /* D920L11 A222 (DCB) and A221 (non-DCB) packet buffer split across jumbo MTUs */
    static const uint32_t mtus[] = { 1500u, 4074u, 9000u, 9702u };
    for (size_t idx = 0u; idx < sizeof(mtus) / sizeof(mtus[0]); idx++) {
        uint32_t mps = A222MtuToMps(mtus[idx]);
        A222PktBufCfg cfgA222;
        A222PktBufCfg cfgA221;

        ASSERT_EQ(mps, mtus[idx] + A222_MTU_OVERHEAD);

        /* A222 (port 0, DCB): Buf=16224<<7, Tx=426<<7, Dv=280<<7 */
        ASSERT_TRUE(A222CalcPacketBuffers(16224u << 7, 426u << 7, 280u << 7, mps, A222_TRUE, &cfgA222));
        AssertPktBufValidBits(&cfgA222);
        ASSERT_EQ(cfgA222.TxBufUnits[0], 0x81AAu);
        ASSERT_EQ(cfgA222.SendDcbWl, A222_TRUE);
        ASSERT_TRUE((cfgA222.RxPrivUnits[0] & 0x7FFFu) > 0u);
        ASSERT_TRUE((cfgA222.RxPrivWlHigh[0] & 0x7FFFu) > (cfgA222.RxPrivWlLow[0] & 0x7FFFu));
        ASSERT_TRUE((cfgA222.RxPrivWlHigh[0] & 0x7FFFu) <= (cfgA222.RxPrivUnits[0] & 0x7FFFu));

        /* A221 (port 1, non-DCB): Buf=632<<7, Tx=284<<7, Dv=200<<7 (rxTotal = 44544 B) */
        ASSERT_TRUE(A222CalcPacketBuffers(632u << 7, 284u << 7, 200u << 7, mps, A222_FALSE, &cfgA221));
        AssertPktBufValidBits(&cfgA221);
        ASSERT_EQ(cfgA221.TxBufUnits[0], 0x811Cu);
        ASSERT_EQ(cfgA221.RxSharedUnits, 0x815Cu);
        ASSERT_EQ(cfgA221.SendDcbWl, A222_FALSE);
        ASSERT_TRUE((cfgA221.RxComWlHigh & 0x7FFFu) > (cfgA221.RxComWlLow & 0x7FFFu));
        ASSERT_TRUE((cfgA221.RxComWlHigh & 0x7FFFu) <= (cfgA221.RxSharedUnits & 0x7FFFu));
    }
}

static void TestMcBitmap(void) {
    uint32_t d1[6];
    uint32_t d2[6];
    memset(d1, 0, sizeof(d1));
    memset(d2, 0, sizeof(d2));

    ASSERT_TRUE(A222McBitmapIsEmpty(d1, d2));
    ASSERT_FALSE(A222McBitmapIsEmpty(NULL, d2));
    ASSERT_FALSE(A222McBitmapIsEmpty(d1, NULL));

    /* Invalid args */
    ASSERT_FALSE(A222McBitmapUpdate(NULL, d2, 0u, A222_TRUE));
    ASSERT_FALSE(A222McBitmapUpdate(d1, NULL, 0u, A222_TRUE));
    ASSERT_FALSE(A222McBitmapUpdate(d1, d2, 256u, A222_TRUE));
    ASSERT_FALSE(A222McBitmapUpdate(d1, d2, 0xFFFFu, A222_TRUE));
    ASSERT_TRUE(A222McBitmapIsEmpty(d1, d2));

    /* Boundary vports: 0, 191, 192, 255 */
    ASSERT_TRUE(A222McBitmapUpdate(d1, d2, 0u, A222_TRUE));
    ASSERT_EQ(d1[0], 0x00000001u);
    ASSERT_FALSE(A222McBitmapIsEmpty(d1, d2));

    ASSERT_TRUE(A222McBitmapUpdate(d1, d2, 191u, A222_TRUE));
    ASSERT_EQ(d1[5], 0x80000000u);

    ASSERT_TRUE(A222McBitmapUpdate(d1, d2, 192u, A222_TRUE));
    ASSERT_EQ(d2[0], 0x00000001u);

    ASSERT_TRUE(A222McBitmapUpdate(d1, d2, 255u, A222_TRUE));
    ASSERT_EQ(d2[1], 0x80000000u);

    /* Shared vport preservation: clearing PF (0) keeps other vports intact */
    ASSERT_TRUE(A222McBitmapUpdate(d1, d2, 0u, A222_FALSE));
    ASSERT_EQ(d1[0], 0u);
    ASSERT_EQ(d1[5], 0x80000000u);
    ASSERT_EQ(d2[0], 0x00000001u);
    ASSERT_EQ(d2[1], 0x80000000u);
    ASSERT_FALSE(A222McBitmapIsEmpty(d1, d2));

    /* Clear remaining bits */
    ASSERT_TRUE(A222McBitmapUpdate(d1, d2, 191u, A222_FALSE));
    ASSERT_TRUE(A222McBitmapUpdate(d1, d2, 192u, A222_FALSE));
    ASSERT_FALSE(A222McBitmapIsEmpty(d1, d2));
    ASSERT_TRUE(A222McBitmapUpdate(d1, d2, 255u, A222_FALSE));
    ASSERT_TRUE(A222McBitmapIsEmpty(d1, d2));

    /* Non-zero bits in desc2[2..5] also make bitmap non-empty */
    d2[5] = 1u;
    ASSERT_FALSE(A222McBitmapIsEmpty(d1, d2));
    d2[5] = 0u;
    ASSERT_TRUE(A222McBitmapIsEmpty(d1, d2));
}

static void TestTxCsumEncode(void) {
    /* No checksum requested -> 0 */
    ASSERT_EQ(A222TxCsumEncode(A222_TXD_L3T_IPV4, A222_TXD_L4T_TCP,
                               A222_FALSE, A222_FALSE, 14u, 20u, 20u),
              0u);

    /* IPv4 + TCP (14B Eth -> 7, 20B IPv4 -> 5, 20B TCP -> 5) */
    ASSERT_EQ(A222TxCsumEncode(A222_TXD_L3T_IPV4, A222_TXD_L4T_TCP,
                               A222_TRUE, A222_TRUE, 14u, 20u, 20u),
              0x05050736u);

    /* IPv4 + UDP (14B Eth -> 7, 20B IPv4 -> 5, 8B UDP -> 2) */
    ASSERT_EQ(A222TxCsumEncode(A222_TXD_L3T_IPV4, A222_TXD_L4T_UDP,
                               A222_TRUE, A222_TRUE, 14u, 20u, 8u),
              0x0205073Au);

    /* IPv6 + TCP (14B Eth -> 7, 40B IPv6 -> 10, 20B TCP -> 5; L3CS stays 0 even if l3Csum is true) */
    ASSERT_EQ(A222TxCsumEncode(A222_TXD_L3T_IPV6, A222_TXD_L4T_TCP,
                               A222_FALSE, A222_TRUE, 14u, 40u, 20u),
              0x050A0725u);
    ASSERT_EQ(A222TxCsumEncode(A222_TXD_L3T_IPV6, A222_TXD_L4T_TCP,
                               A222_TRUE, A222_TRUE, 14u, 40u, 20u),
              0x050A0725u);

    /* IPv6 + UDP (14B Eth -> 7, 40B IPv6 -> 10, 8B UDP -> 2) */
    ASSERT_EQ(A222TxCsumEncode(A222_TXD_L3T_IPV6, A222_TXD_L4T_UDP,
                               A222_FALSE, A222_TRUE, 14u, 40u, 8u),
              0x020A0729u);

    /* IPv6 with l3Csum=true and l4Csum=false has no L3 checksum to offload -> 0 */
    ASSERT_EQ(A222TxCsumEncode(A222_TXD_L3T_IPV6, A222_TXD_L4T_UNKNOWN,
                               A222_TRUE, A222_FALSE, 14u, 40u, 0u),
              0u);

    /* IPv4-only (L4T/L4CS/L4LEN must be 0 even if non-zero L4 args passed) */
    ASSERT_EQ(A222TxCsumEncode(A222_TXD_L3T_IPV4, A222_TXD_L4T_UDP,
                               A222_TRUE, A222_FALSE, 14u, 20u, 8u),
              0x00050712u);

    /* VLAN L2 = 18B -> L2LEN = 9 */
    ASSERT_EQ(A222TxCsumEncode(A222_TXD_L3T_IPV4, A222_TXD_L4T_TCP,
                               A222_TRUE, A222_TRUE, 18u, 20u, 20u),
              0x05050936u);

    /* IPv4 with options L3 = 24B -> L3LEN = 6 */
    ASSERT_EQ(A222TxCsumEncode(A222_TXD_L3T_IPV4, A222_TXD_L4T_TCP,
                               A222_TRUE, A222_TRUE, 14u, 24u, 20u),
              0x05060736u);

    /* TCP with options L4 = 32B -> L4LEN = 8 */
    ASSERT_EQ(A222TxCsumEncode(A222_TXD_L3T_IPV4, A222_TXD_L4T_TCP,
                               A222_TRUE, A222_TRUE, 14u, 20u, 32u),
              0x08050736u);
}

static void TestV2UdpCsumBugPorts(void) {
    ASSERT_TRUE(A222IsV2UdpCsumBugPort(4789u));
    ASSERT_TRUE(A222IsV2UdpCsumBugPort(4790u));
    ASSERT_TRUE(A222IsV2UdpCsumBugPort(6081u));

    ASSERT_FALSE(A222IsV2UdpCsumBugPort(0u));
    ASSERT_FALSE(A222IsV2UdpCsumBugPort(53u));
    ASSERT_FALSE(A222IsV2UdpCsumBugPort(443u));
    ASSERT_FALSE(A222IsV2UdpCsumBugPort(4788u));
    ASSERT_FALSE(A222IsV2UdpCsumBugPort(4791u));
    ASSERT_FALSE(A222IsV2UdpCsumBugPort(6080u));
    ASSERT_FALSE(A222IsV2UdpCsumBugPort(6082u));
    ASSERT_FALSE(A222IsV2UdpCsumBugPort(65535u));
}

static void TestSwUdpChecksumIpv4Ipv6AndSg(void) {
    /*
     * Real IPv4 UDP packet (src 192.168.1.1:12345 -> dst 192.168.1.2:4789,
     * odd payload "hello", UDP len = 13). Expected RFC 768 checksum = 0xF5BF.
     */
    const uint8_t ipv4Pseudo[12] = {
        192u, 168u, 1u, 1u,
        192u, 168u, 1u, 2u,
        0u, 17u,
        0u, 13u
    };
    uint8_t ipv4Udp[13] = {
        0x30u, 0x39u, /* src port 12345 */
        0x12u, 0xB5u, /* dst port 4789 (VXLAN) */
        0x00u, 0x0Du, /* len 13 */
        0x00u, 0x00u, /* csum placeholder */
        'h', 'e', 'l', 'l', 'o'
    };

    uint32_t sum = A222CsumAddBytes(0u, ipv4Pseudo, (uint32_t)sizeof(ipv4Pseudo), A222_FALSE);
    sum = A222CsumAddBytes(sum, ipv4Udp, (uint32_t)sizeof(ipv4Udp), A222_FALSE);
    uint16_t csumV4 = A222CsumFoldUdp(sum);
    ASSERT_EQ(csumV4, 0xF5BFu);

    /* Same IPv4 UDP packet split across odd-length SG fragments: 3 + 5 + 1 + 4 = 13 */
    uint32_t sgSum = A222CsumAddBytes(0u, ipv4Pseudo, 12u, A222_FALSE);
    sgSum = A222CsumAddBytes(sgSum, &ipv4Udp[0], 3u, A222_FALSE);
    sgSum = A222CsumAddBytes(sgSum, &ipv4Udp[3], 5u, A222_TRUE);
    sgSum = A222CsumAddBytes(sgSum, &ipv4Udp[8], 1u, A222_FALSE);
    sgSum = A222CsumAddBytes(sgSum, &ipv4Udp[9], 4u, A222_TRUE);
    ASSERT_EQ(A222CsumFoldUdp(sgSum), 0xF5BFu);

    /* Write checksum in wire (network big-endian) order and verify RFC 1071 round-trip */
    ipv4Udp[6] = (uint8_t)(csumV4 >> 8);
    ipv4Udp[7] = (uint8_t)(csumV4 & 0xFFu);
    uint32_t verifyV4 = A222CsumAddBytes(0u, ipv4Pseudo, 12u, A222_FALSE);
    verifyV4 = A222CsumAddBytes(verifyV4, ipv4Udp, 13u, A222_FALSE);
    while ((verifyV4 >> 16) != 0u) {
        verifyV4 = (verifyV4 & 0xFFFFu) + (verifyV4 >> 16);
    }
    ASSERT_EQ(verifyV4, 0xFFFFu);

    /* NDIS TX checksum offload pre-fills udp[6..7] with the ones'-complement
     * pseudo-header sum (without final inversion); folding over UDP bytes alone
     * must produce the exact same final wire checksum 0xF5BF. */
    uint32_t phSum = A222CsumAddBytes(0u, ipv4Pseudo, 12u, A222_FALSE);
    while ((phSum >> 16) != 0u) {
        phSum = (phSum & 0xFFFFu) + (phSum >> 16);
    }
    uint8_t ndisUdp[13];
    memcpy(ndisUdp, ipv4Udp, sizeof(ndisUdp));
    ndisUdp[6] = (uint8_t)((phSum >> 8) & 0xFFu);
    ndisUdp[7] = (uint8_t)(phSum & 0xFFu);
    uint32_t ndisSum = A222CsumAddBytes(0u, ndisUdp, (uint32_t)sizeof(ndisUdp), A222_FALSE);
    ASSERT_EQ(A222CsumFoldUdp(ndisSum), 0xF5BFu);

    /*
     * Real IPv6 UDP packet (2001:db8::1:54321 -> 2001:db8::2:6081,
     * odd payload 0xAA 0xBB 0xCC, UDP len = 11). Expected checksum = 0x41B4.
     */
    const uint8_t ipv6Pseudo[40] = {
        0x20u, 0x01u, 0x0Du, 0xB8u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0x01u,
        0x20u, 0x01u, 0x0Du, 0xB8u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0x02u,
        0u, 0u, 0u, 11u,
        0u, 0u, 0u, 17u
    };
    uint8_t ipv6Udp[11] = {
        0xD4u, 0x31u, /* src port 54321 */
        0x17u, 0xC1u, /* dst port 6081 (Geneve) */
        0x00u, 0x0Bu, /* len 11 */
        0x00u, 0x00u, /* csum placeholder */
        0xAAu, 0xBBu, 0xCCu
    };

    uint32_t sum6 = A222CsumAddBytes(0u, ipv6Pseudo, (uint32_t)sizeof(ipv6Pseudo), A222_FALSE);
    sum6 = A222CsumAddBytes(sum6, ipv6Udp, (uint32_t)sizeof(ipv6Udp), A222_FALSE);
    uint16_t csumV6 = A222CsumFoldUdp(sum6);
    ASSERT_EQ(csumV6, 0x41B4u);

    /* Same IPv6 UDP split across odd-length SG fragments: 1 + 2 + 3 + 5 = 11 */
    uint32_t sgSum6 = A222CsumAddBytes(0u, ipv6Pseudo, 40u, A222_FALSE);
    sgSum6 = A222CsumAddBytes(sgSum6, &ipv6Udp[0], 1u, A222_FALSE);
    sgSum6 = A222CsumAddBytes(sgSum6, &ipv6Udp[1], 2u, A222_TRUE);
    sgSum6 = A222CsumAddBytes(sgSum6, &ipv6Udp[3], 3u, A222_TRUE);
    sgSum6 = A222CsumAddBytes(sgSum6, &ipv6Udp[6], 5u, A222_FALSE);
    ASSERT_EQ(A222CsumFoldUdp(sgSum6), 0x41B4u);

    /* RFC 1071 verify round-trip for IPv6 UDP */
    ipv6Udp[6] = (uint8_t)(csumV6 >> 8);
    ipv6Udp[7] = (uint8_t)(csumV6 & 0xFFu);
    uint32_t verifyV6 = A222CsumAddBytes(0u, ipv6Pseudo, 40u, A222_FALSE);
    verifyV6 = A222CsumAddBytes(verifyV6, ipv6Udp, 11u, A222_FALSE);
    while ((verifyV6 >> 16) != 0u) {
        verifyV6 = (verifyV6 & 0xFFFFu) + (verifyV6 >> 16);
    }
    ASSERT_EQ(verifyV6, 0xFFFFu);

    /* Zero checksum result must map to 0xFFFF per RFC 768 */
    ASSERT_EQ(A222CsumFoldUdp(0xFFFFu), 0xFFFFu);
    ASSERT_EQ(A222CsumFoldUdp(0x0001FFFEu), 0xFFFFu);
    const uint8_t zeroPkt[4] = { 0x12u, 0x34u, 0xEDu, 0xCBu }; /* 0x1234 + 0xEDCB = 0xFFFF */
    ASSERT_EQ(A222CsumFoldUdp(A222CsumAddBytes(0u, zeroPkt, 4u, A222_FALSE)), 0xFFFFu);

    /* NULL/empty buffer leaves sum unchanged */
    ASSERT_EQ(A222CsumAddBytes(0x1234u, NULL, 10u, A222_FALSE), 0x1234u);
    ASSERT_EQ(A222CsumAddBytes(0x1234u, zeroPkt, 0u, A222_TRUE), 0x1234u);
}

static uint32_t MakeRxL234(uint8_t l3Id, uint8_t l4Id, uint32_t flags) {
    return (((uint32_t)(l3Id & A222_RXD_L3ID_MASK)) << A222_RXD_L3ID_SHIFT) |
           (((uint32_t)(l4Id & A222_RXD_L4ID_MASK)) << A222_RXD_L4ID_SHIFT) |
           flags;
}

static void TestRxCsumEval(void) {
    A222RxCsumResult res;
    const uint32_t baseParsed = A222_RXD_VLD_MASK | A222_RXD_FE_MASK | A222_RXD_L3L4P_MASK;

    /* NULL out safe */
    A222RxCsumEval(baseParsed, MakeRxL234(A222_RX_L3_IPV4, A222_RX_L4_TCP, 0u),
                   0u, A222_TRUE, A222_TRUE, A222_TRUE, NULL);

    /* L3L4P == 0 -> NotChecked */
    A222RxCsumEval(A222_RXD_VLD_MASK | A222_RXD_FE_MASK,
                   MakeRxL234(A222_RX_L3_IPV4, A222_RX_L4_TCP, 0u),
                   0u, A222_TRUE, A222_TRUE, A222_TRUE, &res);
    ASSERT_EQ(res.L3Eval, A222_CSUM_EVAL_NOT_CHECKED);
    ASSERT_EQ(res.L4Eval, A222_CSUM_EVAL_NOT_CHECKED);
    ASSERT_EQ(res.L3Id, A222_RX_L3_IPV4);
    ASSERT_EQ(res.L4Id, A222_RX_L4_TCP);
    ASSERT_EQ(res.IsFrag, A222_FALSE);

    /* OL4ID != 0 (tunneled) -> NotChecked */
    A222RxCsumEval(baseParsed,
                   MakeRxL234(A222_RX_L3_IPV4, A222_RX_L4_UDP, 0u),
                   (1u << A222_RXD_OL4ID_SHIFT),
                   A222_TRUE, A222_TRUE, A222_TRUE, &res);
    ASSERT_EQ(res.L3Eval, A222_CSUM_EVAL_NOT_CHECKED);
    ASSERT_EQ(res.L4Eval, A222_CSUM_EVAL_NOT_CHECKED);

    /* IPv4 + TCP valid */
    A222RxCsumEval(baseParsed,
                   MakeRxL234(A222_RX_L3_IPV4, A222_RX_L4_TCP, 0u),
                   0u, A222_TRUE, A222_TRUE, A222_TRUE, &res);
    ASSERT_EQ(res.L3Eval, A222_CSUM_EVAL_VALID);
    ASSERT_EQ(res.L4Eval, A222_CSUM_EVAL_VALID);

    /* IPv4 + TCP invalid L4 */
    A222RxCsumEval(baseParsed,
                   MakeRxL234(A222_RX_L3_IPV4, A222_RX_L4_TCP, A222_RXD_L4E_MASK),
                   0u, A222_TRUE, A222_TRUE, A222_TRUE, &res);
    ASSERT_EQ(res.L3Eval, A222_CSUM_EVAL_VALID);
    ASSERT_EQ(res.L4Eval, A222_CSUM_EVAL_INVALID);

    /* IPv4 + UDP valid, invalid, and UDP0 */
    A222RxCsumEval(baseParsed,
                   MakeRxL234(A222_RX_L3_IPV4, A222_RX_L4_UDP, 0u),
                   0u, A222_TRUE, A222_TRUE, A222_TRUE, &res);
    ASSERT_EQ(res.L3Eval, A222_CSUM_EVAL_VALID);
    ASSERT_EQ(res.L4Eval, A222_CSUM_EVAL_VALID);

    A222RxCsumEval(baseParsed,
                   MakeRxL234(A222_RX_L3_IPV4, A222_RX_L4_UDP, A222_RXD_L4E_MASK),
                   0u, A222_TRUE, A222_TRUE, A222_TRUE, &res);
    ASSERT_EQ(res.L3Eval, A222_CSUM_EVAL_VALID);
    ASSERT_EQ(res.L4Eval, A222_CSUM_EVAL_INVALID);

    A222RxCsumEval(baseParsed | A222_RXD_UDP0_MASK,
                   MakeRxL234(A222_RX_L3_IPV4, A222_RX_L4_UDP, 0u),
                   0u, A222_TRUE, A222_TRUE, A222_TRUE, &res);
    ASSERT_EQ(res.L3Eval, A222_CSUM_EVAL_VALID);
    ASSERT_EQ(res.L4Eval, A222_CSUM_EVAL_NOT_CHECKED);

    /* IPv6 + TCP valid (L3 always NotChecked for IPv6) */
    A222RxCsumEval(baseParsed,
                   MakeRxL234(A222_RX_L3_IPV6, A222_RX_L4_TCP, 0u),
                   0u, A222_TRUE, A222_TRUE, A222_TRUE, &res);
    ASSERT_EQ(res.L3Eval, A222_CSUM_EVAL_NOT_CHECKED);
    ASSERT_EQ(res.L4Eval, A222_CSUM_EVAL_VALID);

    /* Fragment: IPv4 L3 valid, L4 NotChecked */
    A222RxCsumEval(baseParsed,
                   MakeRxL234(A222_RX_L3_IPV4, A222_RX_L4_UDP, A222_RXD_FRAG_MASK),
                   0u, A222_TRUE, A222_TRUE, A222_TRUE, &res);
    ASSERT_EQ(res.IsFrag, A222_TRUE);
    ASSERT_EQ(res.L3Eval, A222_CSUM_EVAL_VALID);
    ASSERT_EQ(res.L4Eval, A222_CSUM_EVAL_NOT_CHECKED);

    /* L3E blocks L4 valid (L4E=0 -> NotChecked; L4E=1 -> Invalid) */
    A222RxCsumEval(baseParsed,
                   MakeRxL234(A222_RX_L3_IPV4, A222_RX_L4_TCP, A222_RXD_L3E_MASK),
                   0u, A222_TRUE, A222_TRUE, A222_TRUE, &res);
    ASSERT_EQ(res.L3Eval, A222_CSUM_EVAL_INVALID);
    ASSERT_EQ(res.L4Eval, A222_CSUM_EVAL_NOT_CHECKED);

    A222RxCsumEval(baseParsed,
                   MakeRxL234(A222_RX_L3_IPV4, A222_RX_L4_TCP,
                              A222_RXD_L3E_MASK | A222_RXD_L4E_MASK),
                   0u, A222_TRUE, A222_TRUE, A222_TRUE, &res);
    ASSERT_EQ(res.L3Eval, A222_CSUM_EVAL_INVALID);
    ASSERT_EQ(res.L4Eval, A222_CSUM_EVAL_INVALID);

    /* OL3E/OL4E also block L4 valid */
    A222RxCsumEval(baseParsed,
                   MakeRxL234(A222_RX_L3_IPV6, A222_RX_L4_UDP, A222_RXD_OL3E_MASK),
                   0u, A222_TRUE, A222_TRUE, A222_TRUE, &res);
    ASSERT_EQ(res.L4Eval, A222_CSUM_EVAL_NOT_CHECKED);

    /* Offload disabled gating */
    A222RxCsumEval(baseParsed,
                   MakeRxL234(A222_RX_L3_IPV4, A222_RX_L4_TCP, 0u),
                   0u, A222_FALSE, A222_TRUE, A222_TRUE, &res);
    ASSERT_EQ(res.L3Eval, A222_CSUM_EVAL_NOT_CHECKED);
    ASSERT_EQ(res.L4Eval, A222_CSUM_EVAL_VALID);

    A222RxCsumEval(baseParsed,
                   MakeRxL234(A222_RX_L3_IPV4, A222_RX_L4_TCP, 0u),
                   0u, A222_TRUE, A222_FALSE, A222_TRUE, &res);
    ASSERT_EQ(res.L3Eval, A222_CSUM_EVAL_VALID);
    ASSERT_EQ(res.L4Eval, A222_CSUM_EVAL_NOT_CHECKED);

    A222RxCsumEval(baseParsed,
                   MakeRxL234(A222_RX_L3_IPV4, A222_RX_L4_UDP, 0u),
                   0u, A222_TRUE, A222_TRUE, A222_FALSE, &res);
    ASSERT_EQ(res.L3Eval, A222_CSUM_EVAL_VALID);
    ASSERT_EQ(res.L4Eval, A222_CSUM_EVAL_NOT_CHECKED);

    /* Conservative: IPv4 options (L3Id=4) -> NotChecked */
    A222RxCsumEval(baseParsed,
                   MakeRxL234(A222_RX_L3_IPV4_OPT, A222_RX_L4_TCP, 0u),
                   0u, A222_TRUE, A222_TRUE, A222_TRUE, &res);
    ASSERT_EQ(res.L3Eval, A222_CSUM_EVAL_NOT_CHECKED);
    ASSERT_EQ(res.L4Eval, A222_CSUM_EVAL_NOT_CHECKED);
}

static void TestRssHashProtocolAndTuples(void) {
    const uint32_t all4Tuple = A222_RSS_PROTO_IPV4 | A222_RSS_PROTO_IPV6 |
                               A222_RSS_PROTO_TCP  | A222_RSS_PROTO_UDP;
    const uint32_t all2Tuple = A222_RSS_PROTO_IPV4 | A222_RSS_PROTO_IPV6;

    /* 4-tuple active */
    ASSERT_EQ(A222RxHashProtocolType(MakeRxL234(A222_RX_L3_IPV4, A222_RX_L4_TCP, 0u), all4Tuple),
              A222_RSS_PROTO_IPV4 | A222_RSS_PROTO_TCP);
    ASSERT_EQ(A222RxHashProtocolType(MakeRxL234(A222_RX_L3_IPV4, A222_RX_L4_UDP, 0u), all4Tuple),
              A222_RSS_PROTO_IPV4 | A222_RSS_PROTO_UDP);
    ASSERT_EQ(A222RxHashProtocolType(MakeRxL234(A222_RX_L3_IPV4_OPT, A222_RX_L4_TCP, 0u), all4Tuple),
              A222_RSS_PROTO_IPV4 | A222_RSS_PROTO_TCP);
    ASSERT_EQ(A222RxHashProtocolType(MakeRxL234(A222_RX_L3_IPV4, 5u /* ICMP */, 0u), all4Tuple),
              A222_RSS_PROTO_IPV4);
    ASSERT_EQ(A222RxHashProtocolType(MakeRxL234(A222_RX_L3_IPV4, A222_RX_L4_TCP, A222_RXD_FRAG_MASK), all4Tuple),
              A222_RSS_PROTO_IPV4);

    ASSERT_EQ(A222RxHashProtocolType(MakeRxL234(A222_RX_L3_IPV6, A222_RX_L4_TCP, 0u), all4Tuple),
              A222_RSS_PROTO_IPV6 | A222_RSS_PROTO_TCP);
    ASSERT_EQ(A222RxHashProtocolType(MakeRxL234(A222_RX_L3_IPV6, A222_RX_L4_UDP, 0u), all4Tuple),
              A222_RSS_PROTO_IPV6 | A222_RSS_PROTO_UDP);
    ASSERT_EQ(A222RxHashProtocolType(MakeRxL234(A222_RX_L3_IPV6_EXT, A222_RX_L4_UDP, 0u), all4Tuple),
              A222_RSS_PROTO_IPV6 | A222_RSS_PROTO_UDP);
    ASSERT_EQ(A222RxHashProtocolType(MakeRxL234(A222_RX_L3_IPV6, A222_RX_L4_UDP, A222_RXD_FRAG_MASK), all4Tuple),
              A222_RSS_PROTO_IPV6);

    /* ARP (L3Id=2) -> NONE */
    ASSERT_EQ(A222RxHashProtocolType(MakeRxL234(2u, 0u, 0u), all4Tuple),
              A222_RSS_PROTO_NONE);

    /* 2-tuple active: L4 not requested -> report L3 only */
    ASSERT_EQ(A222RxHashProtocolType(MakeRxL234(A222_RX_L3_IPV4, A222_RX_L4_TCP, 0u), all2Tuple),
              A222_RSS_PROTO_IPV4);
    ASSERT_EQ(A222RxHashProtocolType(MakeRxL234(A222_RX_L3_IPV6, A222_RX_L4_UDP, 0u), all2Tuple),
              A222_RSS_PROTO_IPV6);

    /* Selective: IPv4 + TCP only */
    ASSERT_EQ(A222RxHashProtocolType(MakeRxL234(A222_RX_L3_IPV4, A222_RX_L4_UDP, 0u),
                                     A222_RSS_PROTO_IPV4 | A222_RSS_PROTO_TCP),
              A222_RSS_PROTO_IPV4);
    ASSERT_EQ(A222RxHashProtocolType(MakeRxL234(A222_RX_L3_IPV6, A222_RX_L4_TCP, 0u),
                                     A222_RSS_PROTO_IPV4 | A222_RSS_PROTO_TCP),
              A222_RSS_PROTO_NONE);
    ASSERT_EQ(A222RxHashProtocolType(MakeRxL234(A222_RX_L3_IPV4, A222_RX_L4_TCP, 0u),
                                     A222_RSS_PROTO_NONE),
              A222_RSS_PROTO_NONE);

    /* Tuple builder (0x0D02) */
    A222RssTuples tuples;
    ASSERT_EQ(sizeof(tuples), 8u);

    A222RssBuildTuples(all4Tuple, &tuples);
    ASSERT_EQ(tuples.Ipv4TcpEn, 0x0Fu);
    ASSERT_EQ(tuples.Ipv4UdpEn, 0x0Fu);
    ASSERT_EQ(tuples.Ipv4SctpEn, 0x0Cu);
    ASSERT_EQ(tuples.Ipv4FragmentEn, 0x0Cu);
    ASSERT_EQ(tuples.Ipv6TcpEn, 0x0Fu);
    ASSERT_EQ(tuples.Ipv6UdpEn, 0x0Fu);
    ASSERT_EQ(tuples.Ipv6SctpEn, 0x0Cu); /* No port bits on rev2 */
    ASSERT_EQ(tuples.Ipv6FragmentEn, 0x0Cu);

    A222RssBuildTuples(all2Tuple, &tuples);
    ASSERT_EQ(tuples.Ipv4TcpEn, 0x0Cu);
    ASSERT_EQ(tuples.Ipv4UdpEn, 0x0Cu);
    ASSERT_EQ(tuples.Ipv4SctpEn, 0x0Cu);
    ASSERT_EQ(tuples.Ipv4FragmentEn, 0x0Cu);
    ASSERT_EQ(tuples.Ipv6TcpEn, 0x0Cu);
    ASSERT_EQ(tuples.Ipv6UdpEn, 0x0Cu);
    ASSERT_EQ(tuples.Ipv6SctpEn, 0x0Cu);
    ASSERT_EQ(tuples.Ipv6FragmentEn, 0x0Cu);

    A222RssBuildTuples(A222_RSS_PROTO_IPV4 | A222_RSS_PROTO_TCP, &tuples);
    ASSERT_EQ(tuples.Ipv4TcpEn, 0x0Fu);
    ASSERT_EQ(tuples.Ipv4UdpEn, 0x0Cu);
    ASSERT_EQ(tuples.Ipv4SctpEn, 0x0Cu);
    ASSERT_EQ(tuples.Ipv4FragmentEn, 0x0Cu);
    ASSERT_EQ(tuples.Ipv6TcpEn, 0x00u);
    ASSERT_EQ(tuples.Ipv6UdpEn, 0x00u);
    ASSERT_EQ(tuples.Ipv6SctpEn, 0x00u);
    ASSERT_EQ(tuples.Ipv6FragmentEn, 0x00u);

    A222RssBuildTuples(A222_RSS_PROTO_NONE, &tuples);
    ASSERT_EQ(tuples.Ipv4TcpEn, 0x00u);
    ASSERT_EQ(tuples.Ipv6FragmentEn, 0x00u);
}

static void TestRxValidateSgLengths(void) {
    const uint16_t sg1Bd[1] = { 1514u };
    const uint16_t sg3Bd[3] = { 4096u, 4096u, 822u };
    const uint16_t sg5Bd[5] = { 2048u, 2048u, 2048u, 2048u, 822u };
    const uint16_t sgZero[3] = { 2048u, 0u, 822u };
    const uint16_t sgOver[2] = { 2049u, 100u };

    /* Valid 1-BD, 3-BD (9014B @ 4096B), and 5-BD (9014B @ 2048B) */
    ASSERT_TRUE(A222RxValidateSgLengths(sg1Bd, 1u, 1514u, 2048u, 1526u));
    ASSERT_TRUE(A222RxValidateSgLengths(sg3Bd, 3u, 9014u, 4096u, 9026u));
    ASSERT_TRUE(A222RxValidateSgLengths(sg5Bd, 5u, 9014u, 2048u, 9026u));

    /* Mismatched sums */
    ASSERT_FALSE(A222RxValidateSgLengths(sg3Bd, 3u, 9015u, 4096u, 9026u));
    ASSERT_FALSE(A222RxValidateSgLengths(sg3Bd, 3u, 9013u, 4096u, 9026u));

    /* Zero-size BD and oversize BD */
    ASSERT_FALSE(A222RxValidateSgLengths(sgZero, 3u, 2870u, 2048u, 9026u));
    ASSERT_FALSE(A222RxValidateSgLengths(sgOver, 2u, 2149u, 2048u, 9026u));

    /* Invalid header/edge args */
    ASSERT_FALSE(A222RxValidateSgLengths(NULL, 1u, 64u, 2048u, 1526u));
    ASSERT_FALSE(A222RxValidateSgLengths(sg1Bd, 0u, 1514u, 2048u, 1526u));
    ASSERT_FALSE(A222RxValidateSgLengths(sg1Bd, 1u, 0u, 2048u, 1526u));
    ASSERT_FALSE(A222RxValidateSgLengths(sg1Bd, 1u, 1514u, 2048u, 1500u));
    ASSERT_FALSE(A222RxValidateSgLengths(sg1Bd, 1u, 1514u, 0u, 1526u));
}

static void TestTxTsoEncode(void) {
    uint32_t typeWord = 0u;
    uint32_t paylen = 0u;
    uint16_t mssField = 0u;

    /* IPv4 TCP TSO: 14B Eth (7), 20B IPv4 (5), 20B TCP (5), total 64054B -> paylen 64000, MSS 1460 */
    ASSERT_TRUE(A222TxTsoEncode(A222_TXD_L3T_IPV4, 14u, 20u, 20u, 64054u, 1460u,
                                &typeWord, &paylen, &mssField));
    /* L3T=2, L4T=1<<2 (4), L3CS=0x10, L4CS=0x20, TSO=0x80 -> low byte 0xB6; L2=7, L3=5, L4=5 */
    ASSERT_EQ(typeWord, 0x050507B6u);
    ASSERT_EQ(paylen, 64000u);
    ASSERT_EQ(mssField, 1460u);

    /* IPv6 TCP TSO: 14B Eth (7), 40B IPv6 (10), 32B TCP (8), total 32854B -> paylen 32768, MSS 1440 */
    ASSERT_TRUE(A222TxTsoEncode(A222_TXD_L3T_IPV6, 14u, 40u, 32u, 32854u, 1440u,
                                &typeWord, &paylen, &mssField));
    /* L3T=1, L4T=1<<2 (4), L3CS=0, L4CS=0x20, TSO=0x80 -> low byte 0xA5; L2=7, L3=10(0x0A), L4=8 */
    ASSERT_EQ(typeWord, 0x080A07A5u);
    ASSERT_EQ(paylen, 32768u);
    ASSERT_EQ(mssField, 1440u);

    /* Jumbo MSS boundary (9668) and min MSS boundary (256) */
    ASSERT_TRUE(A222TxTsoEncode(A222_TXD_L3T_IPV4, 14u, 20u, 20u, 20000u, 9668u,
                                &typeWord, &paylen, &mssField));
    ASSERT_EQ(mssField, 9668u);
    ASSERT_TRUE(A222TxTsoEncode(A222_TXD_L3T_IPV4, 14u, 20u, 20u, 600u, 256u,
                                &typeWord, &paylen, &mssField));
    ASSERT_EQ(mssField, 256u);

    /* Reject invalid MSS, header len > 480, zero paylen, invalid L3 type, unaligned lengths */
    ASSERT_FALSE(A222TxTsoEncode(A222_TXD_L3T_IPV4, 14u, 20u, 20u, 1000u, 255u,
                                 &typeWord, &paylen, &mssField));
    ASSERT_FALSE(A222TxTsoEncode(A222_TXD_L3T_IPV4, 14u, 20u, 20u, 20000u, 9669u,
                                 &typeWord, &paylen, &mssField));
    ASSERT_FALSE(A222TxTsoEncode(A222_TXD_L3T_IPV4, 14u, 20u, 20u, 54u, 1460u,
                                 &typeWord, &paylen, &mssField));
    ASSERT_FALSE(A222TxTsoEncode(A222_TXD_L3T_IPV6, 14u, 440u, 28u, 2000u, 1440u,
                                 &typeWord, &paylen, &mssField)); /* hdr 482 > 480 */
    ASSERT_FALSE(A222TxTsoEncode(A222_TXD_L3T_NONE, 14u, 20u, 20u, 2000u, 1460u,
                                 &typeWord, &paylen, &mssField));
    ASSERT_FALSE(A222TxTsoEncode(A222_TXD_L3T_IPV4, 15u, 20u, 20u, 2000u, 1460u,
                                 &typeWord, &paylen, &mssField));
    ASSERT_FALSE(A222TxTsoEncode(A222_TXD_L3T_IPV4, 14u, 20u, 64u, 2000u, 1460u,
                                 &typeWord, &paylen, &mssField)); /* TCP hdr > 60 */
    ASSERT_FALSE(A222TxTsoEncode(A222_TXD_L3T_IPV6, 14u, 20u, 20u, 2000u, 1440u,
                                 &typeWord, &paylen, &mssField)); /* IPv6 L3 < 40 */
}

static void TestTsoSlidingWindowCoalesce(void) {
    /* <= 8 BDs: never needs coalesce if each BD <= 65535 */
    const uint32_t small8[8] = { 54u, 100u, 100u, 100u, 100u, 100u, 100u, 100u };
    ASSERT_FALSE(A222TsoNeedsCoalesce(small8, 8u, 54u, 1460u));

    /* Standard 16x4KB page TSO (64KB): easily satisfies 8-BD window */
    uint32_t pages17[17];
    pages17[0] = 54u;
    for (int idx = 1; idx < 17; idx++) {
        pages17[idx] = 4096u;
    }
    ASSERT_FALSE(A222TsoNeedsCoalesce(pages17, 17u, 54u, 1460u));

    /* Violation 1: first 8 BDs sum < hdrLen + mss (54 + 1460 = 1514) */
    const uint32_t badFirstWin[9] = { 54u, 200u, 200u, 200u, 200u, 200u, 200u, 259u, 4096u };
    ASSERT_TRUE(A222TsoNeedsCoalesce(badFirstWin, 9u, 54u, 1460u)); /* sum=1513 < 1514 */

    /* Exact boundary pass on first 8 BDs (sum == 1514), and window [1..7] = 1460 >= 1460 */
    const uint32_t exactFirstWin[9] = { 54u, 200u, 200u, 200u, 200u, 200u, 200u, 260u, 100u };
    ASSERT_FALSE(A222TsoNeedsCoalesce(exactFirstWin, 9u, 54u, 1460u));

    /* Violation 2: middle 7-BD window [2..8] sum = 7*200 = 1400 < 1460 */
    const uint32_t badMidWin[10] = { 54u, 4096u, 200u, 200u, 200u, 200u, 200u, 200u, 200u, 4096u };
    ASSERT_TRUE(A222TsoNeedsCoalesce(badMidWin, 10u, 54u, 1460u));

    /* Trailing 7 BDs exempt from mss minimum (final segment can be short) */
    const uint32_t shortTail[10] = { 54u, 2000u, 2000u, 100u, 100u, 100u, 100u, 100u, 100u, 100u };
    ASSERT_FALSE(A222TsoNeedsCoalesce(shortTail, 10u, 54u, 1460u));

    /* Over 63 BDs or single BD > 65535 must coalesce */
    uint32_t over64[64];
    for (int idx = 0; idx < 64; idx++) {
        over64[idx] = 1024u;
    }
    ASSERT_TRUE(A222TsoNeedsCoalesce(over64, 64u, 54u, 1460u));

    const uint32_t overBdSize[1] = { 65536u };
    ASSERT_TRUE(A222TsoNeedsCoalesce(overBdSize, 1u, 54u, 1460u));
}

static void TestMdioPhyHelpers(void) {
    ASSERT_EQ(A222MdioCtrlByte(A222_FALSE), 0x0Bu);
    ASSERT_EQ(A222MdioCtrlByte(A222_TRUE), 0x13u);

    ASSERT_FALSE(A222PhyIdValid(0xFFFFu, 0xFFFFu));
    ASSERT_FALSE(A222PhyIdValid(0x0000u, 0x0000u));
    ASSERT_TRUE(A222PhyIdValid(0x0141u, 0x0DD1u)); /* Marvell 88E1512 */

    A222PhyLink link;

    /* Link down */
    A222PhyResolveLink(A222_BMCR_ANENABLE, 0x7949u, 0x01E1u, 0x45E1u, 0x0300u, 0x3800u, &link);
    ASSERT_FALSE(link.LinkUp);
    ASSERT_EQ(link.SpeedMbps, 0u);

    /* AN enabled but not yet complete -> treat link as down until ANEGCOMPLETE */
    A222PhyResolveLink(A222_BMCR_ANENABLE | A222_BMCR_SPEED100,
                       A222_BMSR_LSTATUS,
                       A222_ANAR_100FULL, A222_ANAR_100FULL,
                       A222_GBCR_1000FULL, A222_GBSR_1000FULL, &link);
    ASSERT_FALSE(link.LinkUp);
    ASSERT_EQ(link.SpeedMbps, 0u);

    /* 1000M Full + symmetric pause */
    A222PhyResolveLink(A222_BMCR_ANENABLE,
                       A222_BMSR_LSTATUS | A222_BMSR_ANEGCOMPLETE,
                       A222_ANAR_100FULL | A222_ANAR_PAUSE_CAP,
                       A222_ANAR_100FULL | A222_ANAR_PAUSE_CAP,
                       A222_GBCR_1000FULL,
                       A222_GBSR_1000FULL,
                       &link);
    ASSERT_TRUE(link.LinkUp);
    ASSERT_EQ(link.SpeedMbps, 1000u);
    ASSERT_TRUE(link.FullDuplex);
    ASSERT_TRUE(link.TxPause);
    ASSERT_TRUE(link.RxPause);

    /* 100M Half -> pause must be disabled */
    A222PhyResolveLink(A222_BMCR_ANENABLE,
                       A222_BMSR_LSTATUS | A222_BMSR_ANEGCOMPLETE,
                       A222_ANAR_100HALF | A222_ANAR_PAUSE_CAP,
                       A222_ANAR_100HALF | A222_ANAR_PAUSE_CAP,
                       0u, 0u, &link);
    ASSERT_TRUE(link.LinkUp);
    ASSERT_EQ(link.SpeedMbps, 100u);
    ASSERT_FALSE(link.FullDuplex);
    ASSERT_FALSE(link.TxPause);
    ASSERT_FALSE(link.RxPause);

    /* 10M Full + asymmetric RX-only pause (local PAUSE+ASYM, partner ASYM only) */
    A222PhyResolveLink(A222_BMCR_ANENABLE,
                       A222_BMSR_LSTATUS | A222_BMSR_ANEGCOMPLETE,
                       A222_ANAR_10FULL | A222_ANAR_PAUSE_CAP | A222_ANAR_PAUSE_ASYM,
                       A222_ANAR_10FULL | A222_ANAR_PAUSE_ASYM,
                       0u, 0u, &link);
    ASSERT_TRUE(link.LinkUp);
    ASSERT_EQ(link.SpeedMbps, 10u);
    ASSERT_TRUE(link.FullDuplex);
    ASSERT_FALSE(link.TxPause);
    ASSERT_TRUE(link.RxPause);

    /* Forced mode (AN disabled): 100M Full */
    A222PhyResolveLink(A222_BMCR_SPEED100 | A222_BMCR_FULLDPLX,
                       A222_BMSR_LSTATUS,
                       0u, 0u, 0u, 0u, &link);
    ASSERT_TRUE(link.LinkUp);
    ASSERT_EQ(link.SpeedMbps, 100u);
    ASSERT_TRUE(link.FullDuplex);
}

static void TestMiscResetClassify(void) {
    ASSERT_EQ(A222MiscResetClassify(0u), A222_RESET_NONE);
    ASSERT_EQ(A222MiscResetClassify(1u << 6), A222_RESET_CORE);
    ASSERT_EQ(A222MiscResetClassify(1u << 5), A222_RESET_GLOBAL);
    ASSERT_EQ(A222MiscResetClassify(1u << 7), A222_RESET_IMP);
    /* Priority: IMP > GLOBAL > CORE */
    ASSERT_EQ(A222MiscResetClassify((1u << 5) | (1u << 6)), A222_RESET_GLOBAL);
    ASSERT_EQ(A222MiscResetClassify((1u << 7) | (1u << 5) | (1u << 6)), A222_RESET_IMP);
}

static void TestVlan8021qHelpers(void) {
    uint16_t tci = 0u;
    uint8_t pcp = 0u;
    uint16_t vid = 0u;

    /* TCI bit layout (host LE): PCP[15:13] | DEI[12] | VID[11:0] */
    ASSERT_EQ(A222VlanTciEncode(5u, 0u, 100u), (uint16_t)((5u << 13) | 100u));
    ASSERT_EQ(A222VlanTciEncode(7u, 1u, 4094u), (uint16_t)((7u << 13) | (1u << 12) | 4094u));

    /* TX VLAN + Priority enabled (trunk mode, staticVid = 0) */
    ASSERT_EQ(A222TxVlanResolve(A222_TX_VLAN_FLAG_PRIORITY | A222_TX_VLAN_FLAG_VLAN,
                                3u, 100u, A222_TRUE, A222_TRUE, 0u, &tci),
              A222_TX_VLAN_INSERT);
    ASSERT_EQ(tci, (uint16_t)((3u << 13) | 100u));

    /* TX VLAN only (Priority disabled -> PCP forced 0) */
    ASSERT_EQ(A222TxVlanResolve(A222_TX_VLAN_FLAG_PRIORITY | A222_TX_VLAN_FLAG_VLAN,
                                6u, 200u, A222_FALSE, A222_TRUE, 0u, &tci),
              A222_TX_VLAN_INSERT);
    ASSERT_EQ(tci, 200u);

    /* TX Priority-only 802.1p (VID=0, PCP=4) */
    ASSERT_EQ(A222TxVlanResolve(A222_TX_VLAN_FLAG_PRIORITY,
                                4u, 999u, A222_TRUE, A222_TRUE, 0u, &tci),
              A222_TX_VLAN_INSERT);
    ASSERT_EQ(tci, (uint16_t)(4u << 13));

    /* TX Priority-only with PCP=0 still inserts 0x0000 tag when flag set */
    ASSERT_EQ(A222TxVlanResolve(A222_TX_VLAN_FLAG_PRIORITY,
                                0u, 0u, A222_TRUE, A222_FALSE, 0u, &tci),
              A222_TX_VLAN_INSERT);
    ASSERT_EQ(tci, 0u);

    /* TX untagged when flags=0 or VLAN disabled; reserved VID=4095 MUST DROP */
    ASSERT_EQ(A222TxVlanResolve(0u, 3u, 100u, A222_TRUE, A222_TRUE, 0u, &tci),
              A222_TX_VLAN_NONE);
    ASSERT_EQ(A222TxVlanResolve(A222_TX_VLAN_FLAG_VLAN, 3u, 100u, A222_TRUE, A222_FALSE, 0u, &tci),
              A222_TX_VLAN_NONE);
    ASSERT_EQ(A222TxVlanResolve(A222_TX_VLAN_FLAG_VLAN, 0u, 4095u, A222_TRUE, A222_TRUE, 0u, &tci),
              A222_TX_VLAN_DROP);

    /* TX Static VlanID mode (1..4094): stamps staticVid even when TxTagging == 0,
     * combines PCP when PriorityRequired is set, and honors per-packet VLAN override */
    ASSERT_EQ(A222TxVlanResolve(0u, 0u, 0u, A222_TRUE, A222_TRUE, 100u, &tci),
              A222_TX_VLAN_INSERT);
    ASSERT_EQ(tci, 100u);
    ASSERT_EQ(A222TxVlanResolve(A222_TX_VLAN_FLAG_PRIORITY, 5u, 0u, A222_TRUE, A222_TRUE, 100u, &tci),
              A222_TX_VLAN_INSERT);
    ASSERT_EQ(tci, (uint16_t)((5u << 13) | 100u));
    ASSERT_EQ(A222TxVlanResolve(A222_TX_VLAN_FLAG_VLAN, 0u, 200u, A222_TRUE, A222_TRUE, 100u, &tci),
              A222_TX_VLAN_INSERT);
    ASSERT_EQ(tci, 200u);
    ASSERT_EQ(A222TxVlanResolve(0u, 0u, 0u, A222_TRUE, A222_FALSE, 100u, &tci),
              A222_TX_VLAN_NONE);

    /* RX VLAN filter: Priority-only mode (*PriorityVLANTag=1) drops foreign VID!=0,
     * accepts untagged and true 802.1p (VID=0, PCP!=0) */
    uint8_t outPcp = 0u;
    uint16_t outVid = 0u;
    ASSERT_FALSE(A222RxVlanFilter(A222_TRUE, 3u, 100u, A222_TRUE, A222_FALSE, 0u, A222_FALSE, &outPcp, &outVid));
    ASSERT_TRUE(A222RxVlanFilter(A222_TRUE, 3u, 0u, A222_TRUE, A222_FALSE, 0u, A222_FALSE, &outPcp, &outVid));
    ASSERT_EQ(outPcp, 3u);
    ASSERT_EQ(outVid, 0u);
    ASSERT_TRUE(A222RxVlanFilter(A222_FALSE, 0u, 0u, A222_TRUE, A222_FALSE, 0u, A222_FALSE, &outPcp, &outVid));
    ASSERT_EQ(outPcp, 0u);
    ASSERT_EQ(outVid, 0u);

    /* RX VLAN filter: Trunk mode (staticVid=0, vlanEn=1) passes all VIDs intact */
    ASSERT_TRUE(A222RxVlanFilter(A222_TRUE, 4u, 300u, A222_TRUE, A222_TRUE, 0u, A222_FALSE, &outPcp, &outVid));
    ASSERT_EQ(outPcp, 4u);
    ASSERT_EQ(outVid, 300u);

    /* RX VLAN filter: Static VlanID=100 drops untagged and wrong VID, clears VID->0 for VID=100 */
    ASSERT_FALSE(A222RxVlanFilter(A222_FALSE, 0u, 0u, A222_TRUE, A222_TRUE, 100u, A222_FALSE, &outPcp, &outVid));
    ASSERT_FALSE(A222RxVlanFilter(A222_TRUE, 2u, 200u, A222_TRUE, A222_TRUE, 100u, A222_FALSE, &outPcp, &outVid));
    ASSERT_TRUE(A222RxVlanFilter(A222_TRUE, 5u, 100u, A222_TRUE, A222_TRUE, 100u, A222_FALSE, &outPcp, &outVid));
    ASSERT_EQ(outPcp, 5u);
    ASSERT_EQ(outVid, 0u);
    /* Promiscuous capture in Static VlanID mode still passes foreign VID intact */
    ASSERT_TRUE(A222RxVlanFilter(A222_TRUE, 2u, 200u, A222_TRUE, A222_TRUE, 100u, A222_TRUE, &outPcp, &outVid));
    ASSERT_EQ(outPcp, 2u);
    ASSERT_EQ(outVid, 200u);

    /* RX decode: strpTagp == 0 -> untagged */
    ASSERT_FALSE(A222RxVlanDecode(0u, 0x2064u, 0x40C80000u, &pcp, &vid));
    ASSERT_EQ(pcp, 0u);
    ASSERT_EQ(vid, 0u);

    /* RX decode: strpTagp == 2 (INNER/single) -> reads rxVlanTag */
    ASSERT_TRUE(A222RxVlanDecode(A222_RXD_STRP_INNER << A222_RXD_STRP_TAGP_SHIFT,
                                 A222VlanTciEncode(5u, 0u, 100u),
                                 0xFFFF0000u, &pcp, &vid));
    ASSERT_EQ(pcp, 5u);
    ASSERT_EQ(vid, 100u);

    /* RX decode: strpTagp == 1 (OUTER) -> reads upper 16 bits of olInfo */
    ASSERT_TRUE(A222RxVlanDecode(A222_RXD_STRP_OUTER << A222_RXD_STRP_TAGP_SHIFT,
                                 0x1234u,
                                 ((uint32_t)A222VlanTciEncode(2u, 1u, 4094u) << 16) | 0x00AAu,
                                 &pcp, &vid));
    ASSERT_EQ(pcp, 2u);
    ASSERT_EQ(vid, 4094u);

    /* RX decode: strpTagp == 3 (BOTH) -> reads outer tag from olInfo */
    ASSERT_TRUE(A222RxVlanDecode(A222_RXD_STRP_BOTH << A222_RXD_STRP_TAGP_SHIFT,
                                 A222VlanTciEncode(1u, 0u, 10u),
                                 ((uint32_t)A222VlanTciEncode(6u, 0u, 20u) << 16),
                                 &pcp, &vid));
    ASSERT_EQ(pcp, 6u);
    ASSERT_EQ(vid, 20u);

    /* RX decode: Priority-only frame (VID=0, PCP=3) MUST return A222_TRUE */
    ASSERT_TRUE(A222RxVlanDecode(A222_RXD_STRP_INNER << A222_RXD_STRP_TAGP_SHIFT,
                                 A222VlanTciEncode(3u, 0u, 0u),
                                 0u, &pcp, &vid));
    ASSERT_EQ(pcp, 3u);
    ASSERT_EQ(vid, 0u);

    /* PF VLAN filter bitmap position (0x1101) */
    uint8_t offset = 0u;
    uint8_t byteIdx = 0u;
    uint8_t bitMask = 0u;
    ASSERT_TRUE(A222VlanPfFilterPos(0u, &offset, &byteIdx, &bitMask));
    ASSERT_EQ(offset, 0u);
    ASSERT_EQ(byteIdx, 0u);
    ASSERT_EQ(bitMask, 0x01u);

    ASSERT_TRUE(A222VlanPfFilterPos(160u, &offset, &byteIdx, &bitMask));
    ASSERT_EQ(offset, 1u);
    ASSERT_EQ(byteIdx, 0u);
    ASSERT_EQ(bitMask, 0x01u);

    ASSERT_TRUE(A222VlanPfFilterPos(4094u, &offset, &byteIdx, &bitMask));
    ASSERT_EQ(offset, 25u);
    ASSERT_EQ(byteIdx, 11u);
    ASSERT_EQ(bitMask, (uint8_t)(1u << 6));

    ASSERT_FALSE(A222VlanPfFilterPos(4096u, &offset, &byteIdx, &bitMask));
}

static void TestRxGroDecode(void) {
    A222RxGroInfo gro;

    /* Normal non-GRO packet */
    A222RxGroDecode(0x00000003u, 0x00000020u, &gro);
    ASSERT_FALSE(gro.IsGro);
    ASSERT_EQ(gro.GroSize, 0u);
    ASSERT_EQ(gro.GroCount, 0u);

    /* Single-segment GRO metadata (GroCount == 1) -> not coalesced */
    A222RxGroDecode((1460u << A222_RXD_GRO_SIZE_SHIFT) | 3u,
                    (1u << A222_RXD_GRO_COUNT_SHIFT), &gro);
    ASSERT_FALSE(gro.IsGro);
    ASSERT_EQ(gro.GroSize, 1460u);
    ASSERT_EQ(gro.GroCount, 1u);

    /* Coalesced 16-segment IPv4 TCP packet (MSS=1460, normal incrementing IP-ID) */
    A222RxGroDecode((1460u << A222_RXD_GRO_SIZE_SHIFT) | 3u,
                    (16u << A222_RXD_GRO_COUNT_SHIFT), &gro);
    ASSERT_TRUE(gro.IsGro);
    ASSERT_EQ(gro.GroSize, 1460u);
    ASSERT_EQ(gro.GroCount, 16u);
    ASSERT_FALSE(gro.IsFixId);
    ASSERT_FALSE(gro.IsEcn);

    /* Coalesced 44-segment max 64KB with FIXID + ECN bits */
    A222RxGroDecode((1448u << A222_RXD_GRO_SIZE_SHIFT) | 3u,
                    (44u << A222_RXD_GRO_COUNT_SHIFT) |
                        A222_RXD_GRO_FIXID_BIT | A222_RXD_GRO_ECN_BIT,
                    &gro);
    ASSERT_TRUE(gro.IsGro);
    ASSERT_EQ(gro.GroSize, 1448u);
    ASSERT_EQ(gro.GroCount, 44u);
    ASSERT_TRUE(gro.IsFixId);
    ASSERT_TRUE(gro.IsEcn);
}

static void TestSpecialOpcodeAndMacStatsUnpack(void) {
    A222ProtoCmdDesc descs[22];
    uint64_t accum[A222_MAC_STATS_MAX_V1];
    uint16_t errIdx = 0xFFFFu;

    memset(descs, 0, sizeof(descs));
    memset(accum, 0, sizeof(accum));

    descs[0].opcode = 0x0034u;
    descs[0].flags = 0x0019u;
    descs[0].ret = 0u;
    /* desc[0] holds 3 u64s in data[0..5] */
    descs[0].data[0] = 10u; /* counter 0: TX pause frames */
    descs[0].data[1] = 0u;
    descs[0].data[2] = 20u; /* counter 1: RX pause frames */
    descs[0].data[3] = 0u;
    descs[0].data[4] = 0u;  /* counter 2: reserved */
    descs[0].data[5] = 0u;

    /* Put non-zero data in desc[1].ret position (bytes 4..5 of raw payload) to verify
     * special-opcode check does NOT false-fail on stat payload bytes. */
    uint64_t d1[4] = { 0x0000123400000005ULL, 6ULL, 7ULL, 8ULL };
    memcpy(&descs[1], d1, sizeof(d1));

    /* Last descriptor (desc[21]) holds indices 83..86 */
    uint64_t d21[4] = { 830ULL, 840ULL, 850ULL, 860ULL };
    memcpy(&descs[21], d21, sizeof(d21));

    ASSERT_TRUE(A222CsqIsSpecialOpcode(0x0034u));
    ASSERT_TRUE(A222CsqIsSpecialOpcode(0x0032u));
    ASSERT_TRUE(A222CsqIsSpecialOpcode(0x1511u));
    ASSERT_TRUE(A222CsqIsSpecialOpcode(0x1512u));
    ASSERT_TRUE(A222CsqIsSpecialOpcode(0x1514u));
    ASSERT_TRUE(A222CsqIsSpecialOpcode(0x1515u));
    ASSERT_TRUE(A222CsqIsSpecialOpcode(0x1517u));
    ASSERT_FALSE(A222CsqIsSpecialOpcode(0x1510u));
    ASSERT_FALSE(A222CsqIsSpecialOpcode(0x1513u));
    ASSERT_FALSE(A222CsqIsSpecialOpcode(0x7100u));
    ASSERT_EQ(A222CsqCheckRetval(descs, 22u, A222_FALSE, &errIdx), 0u);

    /* Bulk RAS/MSI-X special opcodes must ignore raw payload bytes in desc[1..N-1] */
    {
        A222ProtoCmdDesc rasDescs[10];
        memset(rasDescs, 0xFF, sizeof(rasDescs));
        rasDescs[0].opcode = 0x1511u;
        rasDescs[0].flags = 0x0019u;
        rasDescs[0].ret = 0u;
        ASSERT_EQ(A222CsqCheckRetval(rasDescs, 10u, A222_FALSE, &errIdx), 0u);

        rasDescs[0].opcode = 0x1514u;
        rasDescs[0].ret = 2u;
        ASSERT_EQ(A222CsqCheckRetval(rasDescs, 10u, A222_FALSE, &errIdx), 2u);
        ASSERT_EQ(errIdx, 0u);
    }

    /* Non-zero desc[0].ret must still be reported as an error */
    descs[0].ret = 2u;
    ASSERT_EQ(A222CsqCheckRetval(descs, 22u, A222_FALSE, &errIdx), 2u);
    ASSERT_EQ(errIdx, 0u);
    descs[0].ret = 0u;

    /* Accumulate twice to verify clear-on-read cumulative semantics */
    ASSERT_EQ(A222MacStatsUnpackAccumulate(descs, 22u, accum, A222_MAC_STATS_MAX_V1), 87u);
    ASSERT_EQ(A222MacStatsUnpackAccumulate(descs, 22u, accum, A222_MAC_STATS_MAX_V1), 87u);
    ASSERT_U64_EQ(accum[0], 20ULL);
    ASSERT_U64_EQ(accum[1], 40ULL);
    ASSERT_U64_EQ(accum[3], 2ULL * 0x0000123400000005ULL);
    ASSERT_U64_EQ(accum[4], 12ULL);
    ASSERT_U64_EQ(accum[83], 1660ULL);
    ASSERT_U64_EQ(accum[86], 1720ULL);
}

static void TestInfTuningHelpers(void) {
    /* MAC address unicast validation */
    const uint8_t validMac[6] = { 0x02u, 0x11u, 0x22u, 0x33u, 0x44u, 0x55u };
    const uint8_t zeroMac[6]  = { 0u, 0u, 0u, 0u, 0u, 0u };
    const uint8_t mcMac[6]    = { 0x01u, 0x00u, 0x5Eu, 0x00u, 0x00u, 0x01u };
    const uint8_t bcMac[6]    = { 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu };
    ASSERT_TRUE(A222MacAddrIsValidUnicast(validMac));
    ASSERT_FALSE(A222MacAddrIsValidUnicast(zeroMac));
    ASSERT_FALSE(A222MacAddrIsValidUnicast(mcMac));
    ASSERT_FALSE(A222MacAddrIsValidUnicast(bcMac));

    /* Flow control decode + IEEE 802.3 ANAR pause mapping */
    A222Bool txEn = A222_FALSE;
    A222Bool rxEn = A222_FALSE;
    A222FlowControlDecode(A222_FLOW_CTRL_DISABLED, &txEn, &rxEn);
    ASSERT_TRUE(!txEn && !rxEn);
    ASSERT_EQ(A222PhyAnarPauseBits(txEn, rxEn), 0x0000u);

    A222FlowControlDecode(A222_FLOW_CTRL_TX_ONLY, &txEn, &rxEn);
    ASSERT_TRUE(txEn && !rxEn);
    ASSERT_EQ(A222PhyAnarPauseBits(txEn, rxEn), A222_ANAR_PAUSE_ASYM);

    A222FlowControlDecode(A222_FLOW_CTRL_RX_ONLY, &txEn, &rxEn);
    ASSERT_TRUE(!txEn && rxEn);
    ASSERT_EQ(A222PhyAnarPauseBits(txEn, rxEn), A222_ANAR_PAUSE_CAP | A222_ANAR_PAUSE_ASYM);

    A222FlowControlDecode(A222_FLOW_CTRL_RX_TX, &txEn, &rxEn);
    ASSERT_TRUE(txEn && rxEn);
    ASSERT_EQ(A222PhyAnarPauseBits(txEn, rxEn), A222_ANAR_PAUSE_CAP);

    /* Interrupt moderation rev2 GL register mapping (2us units) */
    ASSERT_EQ(A222IntGlRegValV2(A222_FALSE, A222_ITR_HIGH), 0u);
    ASSERT_EQ(A222IntGlRegValV2(A222_TRUE, A222_ITR_OFF), 0u);
    ASSERT_EQ(A222IntGlRegValV2(A222_TRUE, A222_ITR_MINIMAL), 0x0Au);
    ASSERT_EQ(A222IntGlRegValV2(A222_TRUE, A222_ITR_LOW), 0x19u);
    ASSERT_EQ(A222IntGlRegValV2(A222_TRUE, A222_ITR_MEDIUM), 0x32u);
    ASSERT_EQ(A222IntGlRegValV2(A222_TRUE, A222_ITR_HIGH), 0x3Eu);
    ASSERT_EQ(A222IntGlRegValV2(A222_TRUE, A222_ITR_EXTREME), 0x7Du);
    ASSERT_EQ(A222IntGlRegValV2(A222_TRUE, A222_ITR_ADAPTIVE), 0x0Au);
    ASSERT_EQ(A222IntGlRegValV2(A222_FALSE, A222_ITR_ADAPTIVE), 0u);

    /* *SpeedDuplex resolution on Fiber (0x0003 = 1G|10G) */
    A222SpeedDuplexPlan sp;
    A222SpeedDuplexResolve(A222_SPEED_DUPLEX_1G_FULL, A222_MEDIA_FIBER, 0x0003u, 1u, &sp);
    ASSERT_TRUE(sp.Valid && sp.Forced && !sp.Autoneg && sp.FullDuplex);
    ASSERT_EQ(sp.SpeedMbps, 1000u);
    ASSERT_EQ(sp.FwSpeed, 0u);

    A222SpeedDuplexResolve(A222_SPEED_DUPLEX_100M_FULL, A222_MEDIA_FIBER, 0x0003u, 1u, &sp);
    ASSERT_FALSE(sp.Valid);
    ASSERT_EQ(sp.SpeedMbps, 10000u);

    /* *SpeedDuplex 25G Full on Fiber: rejected without 25G bit, accepted with 0x0007 */
    A222SpeedDuplexResolve(A222_SPEED_DUPLEX_25G_FULL, A222_MEDIA_FIBER, 0x0003u, 1u, &sp);
    ASSERT_FALSE(sp.Valid);
    A222SpeedDuplexResolve(A222_SPEED_DUPLEX_25G_FULL, A222_MEDIA_FIBER, 0x0007u, 1u, &sp);
    ASSERT_TRUE(sp.Valid && sp.Forced && !sp.Autoneg && sp.FullDuplex);
    ASSERT_EQ(sp.SpeedMbps, 25000u);
    ASSERT_EQ(sp.FwSpeed, 2u);

    /* *SpeedDuplex on Copper (0x00C1 = 10M|100M|1G) */
    A222PhyRegPlan phy;
    /* 1G Full -> restricted autoneg (ANAR clears 10/100, GBCR sets 1000FULL) */
    A222PhyBuildSpeedRegs(0x1140u, 0x0DE1u, 0x0300u,
                          A222_SPEED_DUPLEX_1G_FULL, 0x00C1u,
                          A222_TRUE, A222_FALSE, &phy);
    ASSERT_EQ(phy.Anar, 0x0801u);
    ASSERT_EQ(phy.Gbcr, 0x0200u);
    ASSERT_TRUE(phy.WriteAnar && phy.WriteGbcr);
    ASSERT_TRUE((phy.Bmcr & (A222_BMCR_ANENABLE | A222_BMCR_ANRESTART)) ==
                (A222_BMCR_ANENABLE | A222_BMCR_ANRESTART));

    /* Forced 100M Half -> AN disabled, SPEED100 set, FULLDPLX clear */
    A222PhyBuildSpeedRegs(0x1140u, 0x0DE1u, 0x0200u,
                          A222_SPEED_DUPLEX_100M_HALF, 0x00C1u,
                          A222_TRUE, A222_TRUE, &phy);
    ASSERT_EQ(phy.Bmcr, A222_BMCR_SPEED100);
    ASSERT_TRUE(!phy.WriteAnar && !phy.WriteGbcr);

    /* Unsupported 10G on 1G copper -> falls back to full Auto */
    A222PhyBuildSpeedRegs(0x2100u, 0x0001u, 0x0000u,
                          A222_SPEED_DUPLEX_10G_FULL, 0x00C1u,
                          A222_TRUE, A222_TRUE, &phy);
    ASSERT_EQ(phy.Anar, 0x05E1u);
    ASSERT_EQ(phy.Gbcr, 0x0200u);
    ASSERT_TRUE((phy.Bmcr & (A222_BMCR_ANENABLE | A222_BMCR_ANRESTART)) ==
                (A222_BMCR_ANENABLE | A222_BMCR_ANRESTART));
}

static void TestSfpEepromUnpackAndSff8472Parse(void) {
    A222ProtoCmdDesc descs[A222_SFP_CMD_DESC_NUM];
    uint8_t chunk[A222_SFP_MAX_CHUNK_LEN];
    uint8_t eeprom[512];
    A222SfpParsed info;

    ASSERT_EQ(A222SfpEepromExpectedLen(0x03u), 512u);
    ASSERT_EQ(A222SfpEepromExpectedLen(0x11u), 640u);
    ASSERT_EQ(A222SfpEepromExpectedLen(0x00u), 256u);

    /* Verify 6-descriptor 140-byte chunk unpack */
    memset(descs, 0, sizeof(descs));
    for (uint16_t idx = 0u; idx < A222_SFP_BD0_DATA_LEN; idx++) {
        ((uint8_t *)descs[0].data)[4u + idx] = (uint8_t)(idx + 1u);
    }
    for (uint16_t descIdx = 1u; descIdx < A222_SFP_CMD_DESC_NUM; descIdx++) {
        for (uint16_t byteIdx = 0u; byteIdx < A222_SFP_BDX_DATA_LEN; byteIdx++) {
            ((uint8_t *)descs[descIdx].data)[byteIdx] =
                (uint8_t)(20u + (descIdx - 1u) * 24u + byteIdx + 1u);
        }
    }
    memset(chunk, 0, sizeof(chunk));
    ASSERT_EQ(A222SfpEepromUnpackChunk(descs, chunk, sizeof(chunk), 140u), 140u);
    for (uint16_t idx = 0u; idx < 140u; idx++) {
        ASSERT_EQ(chunk[idx], (uint8_t)(idx + 1u));
    }

    /* Build synthetic SFF-8472 25G SFP28 AOC EEPROM with negative temp (-10.5C) */
    memset(eeprom, ' ', sizeof(eeprom));
    eeprom[0] = 0x03u;  /* SFP/SFP+/SFP28 */
    eeprom[2] = 0x07u;  /* LC */
    eeprom[8] = 0x00u;  /* Optical (not copper cable) */
    eeprom[12] = 0xFFu; /* >25.4G -> use byte 66 * 250 Mbps */
    eeprom[66] = 103u;  /* 25750 Mbps */
    memcpy(&eeprom[20], "ACME-OPTICS     ", 16u);
    eeprom[37] = 0x00u;
    eeprom[38] = 0x1Bu;
    eeprom[39] = 0x21u;
    memcpy(&eeprom[40], "SFP28-AOC-3M    ", 16u);
    memcpy(&eeprom[56], "A1  ", 4u);
    eeprom[60] = 0x03u;
    eeprom[61] = 0x52u; /* 850 nm */
    memcpy(&eeprom[68], "SN12345678      ", 16u);
    memcpy(&eeprom[84], "260115  ", 8u);
    eeprom[92] = 0x60u; /* DDM implemented + internally calibrated */
    eeprom[94] = 0x05u; /* SFF-8472 rev 11.0 */

    /* A2h+96: -10.5 C = -2688 (0xF580); Vcc = 3.3000V (33000 = 0x80E8);
     * Bias = 6.000 mA (3000 = 0x0BB8); TX = 500.0 uW (5000 = 0x1388);
     * RX = 400.0 uW (4000 = 0x0FA0) */
    eeprom[256u + 96u] = 0xF5u;
    eeprom[256u + 97u] = 0x80u;
    eeprom[256u + 98u] = 0x80u;
    eeprom[256u + 99u] = 0xE8u;
    eeprom[256u + 100u] = 0x0Bu;
    eeprom[256u + 101u] = 0xB8u;
    eeprom[256u + 102u] = 0x13u;
    eeprom[256u + 103u] = 0x88u;
    eeprom[256u + 104u] = 0x0Fu;
    eeprom[256u + 105u] = 0xA0u;
    eeprom[256u + 110u] = 0x02u; /* RxLos */
    eeprom[256u + 112u] = 0x00u;
    eeprom[256u + 113u] = 0x01u;
    eeprom[256u + 116u] = 0x00u;
    eeprom[256u + 117u] = 0x02u;

    ASSERT_TRUE(A222SfpParseSff8472(eeprom, sizeof(eeprom), &info));
    ASSERT_EQ(info.Identifier, 0x03u);
    ASSERT_EQ(info.Connector, 0x07u);
    ASSERT_EQ(info.NominalBitrateMbps, 25750u);
    ASSERT_EQ(info.WavelengthNm, 850u);
    ASSERT_EQ(strcmp(info.VendorName, "ACME-OPTICS"), 0);
    ASSERT_EQ(strcmp(info.PartNumber, "SFP28-AOC-3M"), 0);
    ASSERT_EQ(strcmp(info.VendorRev, "A1"), 0);
    ASSERT_EQ(strcmp(info.SerialNumber, "SN12345678"), 0);
    ASSERT_EQ(strcmp(info.DateCode, "260115"), 0);
    ASSERT_TRUE(info.DdmValid && !info.DdmExtCal);
    ASSERT_EQ((uint32_t)info.TempMilliC, (uint32_t)(-10500));
    ASSERT_EQ(info.VccUv, 3300000u);
    ASSERT_EQ(info.TxBiasUa, 6000u);
    ASSERT_EQ(info.TxPowerTenthUw, 5000u);
    ASSERT_EQ(info.RxPowerTenthUw, 4000u);
    ASSERT_EQ(info.StatusCtrl, 0x02u);
    ASSERT_EQ(info.AlarmFlags, 0x0001u);
    ASSERT_EQ(info.WarningFlags, 0x0002u);

    /* Address-change-required bit (0x04) must disable A2h DDM decoding */
    eeprom[92] = 0x64u;
    ASSERT_TRUE(A222SfpParseSff8472(eeprom, sizeof(eeprom), &info));
    ASSERT_FALSE(info.DdmValid);

    /* Externally calibrated only (0x50: DDM+ExtCal, no IntCal) must not apply internal scale */
    eeprom[92] = 0x50u;
    ASSERT_TRUE(A222SfpParseSff8472(eeprom, sizeof(eeprom), &info));
    ASSERT_TRUE(!info.DdmValid && info.DdmExtCal);

    /* Modular CSQ slot completion check across wrap-around with concurrent submitter */
    ASSERT_FALSE(A222CsqSlotCompleted(1020u, 6u, 1020u, 2u, 1024u));
    ASSERT_FALSE(A222CsqSlotCompleted(1020u, 6u, 1u, 5u, 1024u));
    ASSERT_TRUE(A222CsqSlotCompleted(1020u, 6u, 2u, 2u, 1024u));
    ASSERT_TRUE(A222CsqSlotCompleted(1020u, 6u, 2u, 5u, 1024u));
    ASSERT_TRUE(A222CsqSlotCompleted(1020u, 6u, 5u, 5u, 1024u));
}

static void TestSpeedAbilityClampCapAndFecResolve(void) {
    /* D920S10 FW 1.9.19.2 MAC2: DefaultSpeed=2 (25G) with SpeedAbility=0x0001 (1G only) */
    ASSERT_EQ(A222ClampFwSpeedToAbility(A222_FW_SPEED_25G, 0x0001u), A222_FW_SPEED_1G);

    /* D920S10 1G copper (10M|100M|1G = 0x00C1) */
    ASSERT_EQ(A222ClampFwSpeedToAbility(A222_FW_SPEED_1G, 0x00C1u), A222_FW_SPEED_1G);
    ASSERT_EQ(A222ClampFwSpeedToAbility(A222_FW_SPEED_25G, 0x00C1u), A222_FW_SPEED_1G);
    ASSERT_EQ(A222ClampFwSpeedToAbility(A222_FW_SPEED_100M, 0x00C1u), A222_FW_SPEED_100M);
    ASSERT_EQ(A222ClampFwSpeedToAbility(A222_FW_SPEED_10M, 0x00C1u), A222_FW_SPEED_10M);

    /* D920L11 10G/25G fiber (1G|10G|25G = 0x0007 and 1G|10G = 0x0003) */
    ASSERT_EQ(A222ClampFwSpeedToAbility(A222_FW_SPEED_25G, 0x0007u), A222_FW_SPEED_25G);
    ASSERT_EQ(A222ClampFwSpeedToAbility(A222_FW_SPEED_10G, 0x0007u), A222_FW_SPEED_10G);
    ASSERT_EQ(A222ClampFwSpeedToAbility(A222_FW_SPEED_1G, 0x0007u), A222_FW_SPEED_1G);
    ASSERT_EQ(A222ClampFwSpeedToAbility(A222_FW_SPEED_25G, 0x0003u), A222_FW_SPEED_10G);
    ASSERT_EQ(A222ClampFwSpeedToAbility(0xFFu, 0x0003u), A222_FW_SPEED_10G);

    /* Lower-speed-only & zero-ability fallbacks */
    ASSERT_EQ(A222ClampFwSpeedToAbility(A222_FW_SPEED_1G, 0x00C0u), A222_FW_SPEED_100M);
    ASSERT_EQ(A222ClampFwSpeedToAbility(A222_FW_SPEED_1G, 0x0080u), A222_FW_SPEED_10M);
    ASSERT_EQ(A222ClampFwSpeedToAbility(A222_FW_SPEED_25G, 0x0000u), A222_FW_SPEED_1G);
    ASSERT_EQ(A222ClampFwSpeedToAbility(0xFFu, 0x0000u), A222_FW_SPEED_1G);

    /* Higher-speed abilities */
    ASSERT_EQ(A222ClampFwSpeedToAbility(A222_FW_SPEED_100G, 0x001Fu), A222_FW_SPEED_100G);
    ASSERT_EQ(A222ClampFwSpeedToAbility(0xFFu, A222_MAC_SPEED_40G_BIT), A222_FW_SPEED_40G);
    ASSERT_EQ(A222ClampFwSpeedToAbility(0xFFu, A222_MAC_SPEED_50G_R1_BIT), A222_FW_SPEED_50G);
    ASSERT_EQ(A222ClampFwSpeedToAbility(0xFFu, A222_MAC_SPEED_200G_R4_BIT), A222_FW_SPEED_200G);

    /* A222CapFwSpeedBelow25G across 25G/10G/1G/100M/10M/0 masks */
    ASSERT_EQ(A222CapFwSpeedBelow25G(0x0007u), A222_FW_SPEED_10G);
    ASSERT_EQ(A222CapFwSpeedBelow25G(0x0006u), A222_FW_SPEED_10G);
    ASSERT_EQ(A222CapFwSpeedBelow25G(0x0003u), A222_FW_SPEED_10G);
    ASSERT_EQ(A222CapFwSpeedBelow25G(0x0004u), A222_FW_SPEED_1G); /* 25G-only without 10G bit */
    ASSERT_EQ(A222CapFwSpeedBelow25G(0x0001u), A222_FW_SPEED_1G);
    ASSERT_EQ(A222CapFwSpeedBelow25G(0x00C1u), A222_FW_SPEED_1G);
    ASSERT_EQ(A222CapFwSpeedBelow25G(0x00C0u), A222_FW_SPEED_100M);
    ASSERT_EQ(A222CapFwSpeedBelow25G(0x0080u), A222_FW_SPEED_10M);
    ASSERT_EQ(A222CapFwSpeedBelow25G(0x0000u), A222_FW_SPEED_1G);

    /* A222ResolveFecModeForSpeed across AUTO/OFF/BASER/RS and 1G/10G/25G */
    ASSERT_EQ(A222ResolveFecModeForSpeed(A222_REG_FEC_AUTO, A222_FW_SPEED_25G), A222_FEC_MODE_RS);
    ASSERT_EQ(A222ResolveFecModeForSpeed(A222_REG_FEC_AUTO, A222_FW_SPEED_10G), A222_FEC_MODE_OFF);
    ASSERT_EQ(A222ResolveFecModeForSpeed(A222_REG_FEC_AUTO, A222_FW_SPEED_1G), A222_FEC_MODE_OFF);

    ASSERT_EQ(A222ResolveFecModeForSpeed(A222_REG_FEC_OFF, A222_FW_SPEED_25G), A222_FEC_MODE_OFF);
    ASSERT_EQ(A222ResolveFecModeForSpeed(A222_REG_FEC_OFF, A222_FW_SPEED_10G), A222_FEC_MODE_OFF);
    ASSERT_EQ(A222ResolveFecModeForSpeed(A222_REG_FEC_OFF, A222_FW_SPEED_1G), A222_FEC_MODE_OFF);

    ASSERT_EQ(A222ResolveFecModeForSpeed(A222_REG_FEC_RS, A222_FW_SPEED_25G), A222_FEC_MODE_RS);
    ASSERT_EQ(A222ResolveFecModeForSpeed(A222_REG_FEC_RS, A222_FW_SPEED_10G), A222_FEC_MODE_OFF);
    ASSERT_EQ(A222ResolveFecModeForSpeed(A222_REG_FEC_RS, A222_FW_SPEED_1G), A222_FEC_MODE_OFF);

    ASSERT_EQ(A222ResolveFecModeForSpeed(A222_REG_FEC_BASER, A222_FW_SPEED_25G), A222_FEC_MODE_BASER);
    ASSERT_EQ(A222ResolveFecModeForSpeed(A222_REG_FEC_BASER, A222_FW_SPEED_10G), A222_FEC_MODE_BASER);
    ASSERT_EQ(A222ResolveFecModeForSpeed(A222_REG_FEC_BASER, A222_FW_SPEED_1G), A222_FEC_MODE_OFF);

    /* Unknown registry FecMode falls back to AUTO semantics */
    ASSERT_EQ(A222ResolveFecModeForSpeed(99u, A222_FW_SPEED_25G), A222_FEC_MODE_RS);
    ASSERT_EQ(A222ResolveFecModeForSpeed(99u, A222_FW_SPEED_10G), A222_FEC_MODE_OFF);
}

int main(void) {
    RUN_TEST(TestStructLayout);
    RUN_TEST(TestCsqNextIndex);
    RUN_TEST(TestCsqNormalCopyInOut);
    RUN_TEST(TestCsqExactBoundaryWrap);
    RUN_TEST(TestCsqWrapAroundSpanningZero);
    RUN_TEST(TestCsqFullRingCopy);
    RUN_TEST(TestCsqInvalidArgs);
    RUN_TEST(TestCsqFirstError);
    RUN_TEST(TestParseCfgParamD920l11Port0);
    RUN_TEST(TestParseCfgParamD920l11Port1);
    RUN_TEST(TestParseCfgParamExtSpeedAndPfRss);
    RUN_TEST(TestMaxSpeedBps);
    RUN_TEST(TestPktBufCalc);
    RUN_TEST(TestShaperParamCalc);
    RUN_TEST(TestSpeedConversions);
    RUN_TEST(TestVectorAndRssEncoders);
    RUN_TEST(TestRingAndDescriptorHelpers);
    RUN_TEST(TestMtuToMpsAndJumboPktBuf);
    RUN_TEST(TestMcBitmap);
    RUN_TEST(TestTxCsumEncode);
    RUN_TEST(TestV2UdpCsumBugPorts);
    RUN_TEST(TestSwUdpChecksumIpv4Ipv6AndSg);
    RUN_TEST(TestRxCsumEval);
    RUN_TEST(TestRssHashProtocolAndTuples);
    RUN_TEST(TestRxValidateSgLengths);
    RUN_TEST(TestTxTsoEncode);
    RUN_TEST(TestTsoSlidingWindowCoalesce);
    RUN_TEST(TestMdioPhyHelpers);
    RUN_TEST(TestMiscResetClassify);
    RUN_TEST(TestVlan8021qHelpers);
    RUN_TEST(TestRxGroDecode);
    RUN_TEST(TestSpecialOpcodeAndMacStatsUnpack);
    RUN_TEST(TestInfTuningHelpers);
    RUN_TEST(TestSfpEepromUnpackAndSff8472Parse);
    RUN_TEST(TestSpeedAbilityClampCapAndFecResolve);

    TEST_SUMMARY();
    return gTestsFailed == 0 ? 0 : 1;
}
