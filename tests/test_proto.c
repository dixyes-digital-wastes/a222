#include "hns3_proto.h"
#include "test_framework.h"

static hns3_cmd_desc_t make_desc(uint16_t opcode, uint16_t flags, uint16_t ret, uint32_t seed) {
    hns3_cmd_desc_t d;
    memset(&d, 0, sizeof(d));
    d.opcode = opcode;
    d.flags = flags;
    d.ret = ret;
    d.reserved = (uint16_t)(seed ^ 0x5A5Au);
    for (uint32_t i = 0; i < 6u; i++) {
        d.data[i] = (seed << 8) | i;
    }
    return d;
}

static void fill_ring_sentinel(hns3_cmd_desc_t *ring, uint16_t ring_size) {
    memset(ring, 0xA5, (size_t)ring_size * sizeof(hns3_cmd_desc_t));
}

static void test_struct_layout(void) {
    ASSERT_EQ(sizeof(hns3_cmd_desc_t), 32u);
    ASSERT_EQ(sizeof(hns3_cfg_param_raw_t), 32u);
    ASSERT_EQ(HNS3_CMQ_DESC_NUM, 1024u);
    ASSERT_EQ(offsetof(hns3_cmd_desc_t, data), 8u);
    ASSERT_EQ(offsetof(hns3_cfg_param_raw_t, mac_addr), 8u);
    ASSERT_EQ(offsetof(hns3_cfg_param_raw_t, numa_node_map), 16u);
    ASSERT_EQ(offsetof(hns3_cfg_param_raw_t, speed_ability), 20u);
    ASSERT_EQ(offsetof(hns3_cfg_param_raw_t, vlan_and_ext_speed), 21u);
    ASSERT_EQ(offsetof(hns3_cfg_param_raw_t, pf_rss_and_tx_spare), 24u);
}

static void test_csq_next_index(void) {
    ASSERT_EQ(hns3_csq_next_index(0u, 1u, HNS3_CMQ_DESC_NUM), 1u);
    ASSERT_EQ(hns3_csq_next_index(100u, 5u, HNS3_CMQ_DESC_NUM), 105u);
    ASSERT_EQ(hns3_csq_next_index(1022u, 2u, HNS3_CMQ_DESC_NUM), 0u);
    ASSERT_EQ(hns3_csq_next_index(1022u, 5u, HNS3_CMQ_DESC_NUM), 3u);
    ASSERT_EQ(hns3_csq_next_index(0u, 1024u, HNS3_CMQ_DESC_NUM), 0u);
    ASSERT_EQ(hns3_csq_next_index(500u, 1024u, HNS3_CMQ_DESC_NUM), 500u);
    ASSERT_EQ(hns3_csq_next_index(1023u, 1u, HNS3_CMQ_DESC_NUM), 0u);
    ASSERT_EQ(hns3_csq_next_index(10u, 5u, 0u), 0u);
}

static void test_csq_normal_copy_in_out(void) {
    hns3_cmd_desc_t ring[HNS3_CMQ_DESC_NUM];
    hns3_cmd_desc_t sentinel;
    memset(&sentinel, 0xA5, sizeof(sentinel));
    fill_ring_sentinel(ring, HNS3_CMQ_DESC_NUM);

    hns3_cmd_desc_t src[3];
    for (uint16_t i = 0; i < 3u; i++) {
        src[i] = make_desc((uint16_t)(0x0020u + i), 0x0019u, 0u, (uint32_t)(10u + i));
    }

    uint16_t new_ntu = 0xFFFFu;
    ASSERT_TRUE(hns3_csq_copy_in(ring, HNS3_CMQ_DESC_NUM, 10u, src, 3u, &new_ntu));
    ASSERT_EQ(new_ntu, 13u);

    /* Verify descriptors written at [10..12] and neighbors untouched */
    ASSERT_MEM_EQ(&ring[9], &sentinel, sizeof(sentinel));
    ASSERT_MEM_EQ(&ring[10], &src[0], 3u * sizeof(hns3_cmd_desc_t));
    ASSERT_MEM_EQ(&ring[13], &sentinel, sizeof(sentinel));

    /* Simulate firmware updating response payload in ring */
    for (uint16_t i = 0; i < 3u; i++) {
        ring[10u + i].data[5] = 0xDEAD0000u + i;
    }

    hns3_cmd_desc_t dst[3];
    memset(dst, 0, sizeof(dst));
    ASSERT_TRUE(hns3_csq_copy_out(ring, HNS3_CMQ_DESC_NUM, 10u, dst, 3u));
    ASSERT_MEM_EQ(dst, &ring[10], 3u * sizeof(hns3_cmd_desc_t));
    ASSERT_EQ(dst[0].data[5], 0xDEAD0000u);
    ASSERT_EQ(dst[2].data[5], 0xDEAD0002u);
}

static void test_csq_exact_boundary_wrap(void) {
    hns3_cmd_desc_t ring[HNS3_CMQ_DESC_NUM];
    hns3_cmd_desc_t sentinel;
    memset(&sentinel, 0xA5, sizeof(sentinel));
    fill_ring_sentinel(ring, HNS3_CMQ_DESC_NUM);

    hns3_cmd_desc_t src[2];
    src[0] = make_desc(0x0025u, 0x0019u, 0u, 0x11u);
    src[1] = make_desc(0x0025u, 0x0019u, 0u, 0x22u);

    uint16_t new_ntu = 0xFFFFu;
    ASSERT_TRUE(hns3_csq_copy_in(ring, HNS3_CMQ_DESC_NUM, 1022u, src, 2u, &new_ntu));
    ASSERT_EQ(new_ntu, 0u);

    ASSERT_MEM_EQ(&ring[1021], &sentinel, sizeof(sentinel));
    ASSERT_MEM_EQ(&ring[1022], &src[0], sizeof(hns3_cmd_desc_t));
    ASSERT_MEM_EQ(&ring[1023], &src[1], sizeof(hns3_cmd_desc_t));
    ASSERT_MEM_EQ(&ring[0], &sentinel, sizeof(sentinel));

    ring[1022].data[0] = 0xCAFE0001u;
    ring[1023].data[0] = 0xCAFE0002u;

    hns3_cmd_desc_t dst[2];
    memset(dst, 0, sizeof(dst));
    ASSERT_TRUE(hns3_csq_copy_out(ring, HNS3_CMQ_DESC_NUM, 1022u, dst, 2u));
    ASSERT_MEM_EQ(&dst[0], &ring[1022], sizeof(hns3_cmd_desc_t));
    ASSERT_MEM_EQ(&dst[1], &ring[1023], sizeof(hns3_cmd_desc_t));
    ASSERT_EQ(dst[0].data[0], 0xCAFE0001u);
    ASSERT_EQ(dst[1].data[0], 0xCAFE0002u);
}

static void test_csq_wrap_around_spanning_zero(void) {
    hns3_cmd_desc_t ring[HNS3_CMQ_DESC_NUM];
    hns3_cmd_desc_t sentinel;
    memset(&sentinel, 0xA5, sizeof(sentinel));
    fill_ring_sentinel(ring, HNS3_CMQ_DESC_NUM);

    hns3_cmd_desc_t src[5];
    for (uint16_t i = 0; i < 5u; i++) {
        src[i] = make_desc((uint16_t)(0x1000u + i), 0x0019u, 0u, (uint32_t)(0x30u + i));
    }

    uint16_t new_ntu = 0xFFFFu;
    ASSERT_TRUE(hns3_csq_copy_in(ring, HNS3_CMQ_DESC_NUM, 1022u, src, 5u, &new_ntu));
    ASSERT_EQ(new_ntu, 3u);

    /* Verify all 5 slots copied in across wrap boundary */
    ASSERT_MEM_EQ(&ring[1021], &sentinel, sizeof(sentinel));
    ASSERT_MEM_EQ(&ring[1022], &src[0], sizeof(hns3_cmd_desc_t));
    ASSERT_MEM_EQ(&ring[1023], &src[1], sizeof(hns3_cmd_desc_t));
    ASSERT_MEM_EQ(&ring[0], &src[2], sizeof(hns3_cmd_desc_t));
    ASSERT_MEM_EQ(&ring[1], &src[3], sizeof(hns3_cmd_desc_t));
    ASSERT_MEM_EQ(&ring[2], &src[4], sizeof(hns3_cmd_desc_t));
    ASSERT_MEM_EQ(&ring[3], &sentinel, sizeof(sentinel));

    /* Mutate all 5 slots (especially the last wrapped slot ring[2] which old nextToUse-1 bug missed) */
    ring[1022].data[3] = 0xBEEF0000u;
    ring[1023].data[3] = 0xBEEF0001u;
    ring[0].data[3]    = 0xBEEF0002u;
    ring[1].data[3]    = 0xBEEF0003u;
    ring[2].data[3]    = 0xBEEF0004u;

    hns3_cmd_desc_t dst[5];
    memset(dst, 0x55, sizeof(dst));
    ASSERT_TRUE(hns3_csq_copy_out(ring, HNS3_CMQ_DESC_NUM, 1022u, dst, 5u));

    ASSERT_MEM_EQ(&dst[0], &ring[1022], sizeof(hns3_cmd_desc_t));
    ASSERT_MEM_EQ(&dst[1], &ring[1023], sizeof(hns3_cmd_desc_t));
    ASSERT_MEM_EQ(&dst[2], &ring[0], sizeof(hns3_cmd_desc_t));
    ASSERT_MEM_EQ(&dst[3], &ring[1], sizeof(hns3_cmd_desc_t));
    ASSERT_MEM_EQ(&dst[4], &ring[2], sizeof(hns3_cmd_desc_t));
    ASSERT_EQ(dst[4].data[3], 0xBEEF0004u);
}

static void test_csq_full_ring_copy(void) {
    hns3_cmd_desc_t ring[HNS3_CMQ_DESC_NUM];
    hns3_cmd_desc_t src[HNS3_CMQ_DESC_NUM];
    hns3_cmd_desc_t dst[HNS3_CMQ_DESC_NUM];

    for (uint16_t i = 0; i < HNS3_CMQ_DESC_NUM; i++) {
        src[i] = make_desc(i, 0x0011u, 0u, (uint32_t)i + 1u);
    }

    /* Full ring from start = 0 */
    fill_ring_sentinel(ring, HNS3_CMQ_DESC_NUM);
    uint16_t new_ntu = 0xFFFFu;
    ASSERT_TRUE(hns3_csq_copy_in(ring, HNS3_CMQ_DESC_NUM, 0u, src, HNS3_CMQ_DESC_NUM, &new_ntu));
    ASSERT_EQ(new_ntu, 0u);
    memset(dst, 0, sizeof(dst));
    ASSERT_TRUE(hns3_csq_copy_out(ring, HNS3_CMQ_DESC_NUM, 0u, dst, HNS3_CMQ_DESC_NUM));
    ASSERT_MEM_EQ(dst, src, sizeof(src));

    /* Full ring from non-zero start = 777 */
    fill_ring_sentinel(ring, HNS3_CMQ_DESC_NUM);
    new_ntu = 0xFFFFu;
    ASSERT_TRUE(hns3_csq_copy_in(ring, HNS3_CMQ_DESC_NUM, 777u, src, HNS3_CMQ_DESC_NUM, &new_ntu));
    ASSERT_EQ(new_ntu, 777u);
    ASSERT_MEM_EQ(&ring[777], &src[0], sizeof(hns3_cmd_desc_t));
    ASSERT_MEM_EQ(&ring[776], &src[HNS3_CMQ_DESC_NUM - 1u], sizeof(hns3_cmd_desc_t));
    memset(dst, 0, sizeof(dst));
    ASSERT_TRUE(hns3_csq_copy_out(ring, HNS3_CMQ_DESC_NUM, 777u, dst, HNS3_CMQ_DESC_NUM));
    ASSERT_MEM_EQ(dst, src, sizeof(src));
}

static void test_csq_invalid_args(void) {
    hns3_cmd_desc_t ring[16];
    hns3_cmd_desc_t buf[16];
    uint16_t new_ntu = 42u;

    memset(ring, 0, sizeof(ring));
    memset(buf, 0, sizeof(buf));

    /* copy_in invalid arguments */
    ASSERT_TRUE(!hns3_csq_copy_in(NULL, 16u, 0u, buf, 1u, &new_ntu));
    ASSERT_TRUE(!hns3_csq_copy_in(ring, 16u, 0u, NULL, 1u, &new_ntu));
    ASSERT_TRUE(!hns3_csq_copy_in(ring, 16u, 0u, buf, 1u, NULL));
    ASSERT_TRUE(!hns3_csq_copy_in(ring, 0u, 0u, buf, 1u, &new_ntu));
    ASSERT_TRUE(!hns3_csq_copy_in(ring, 16u, 16u, buf, 1u, &new_ntu));
    ASSERT_TRUE(!hns3_csq_copy_in(ring, 16u, 100u, buf, 1u, &new_ntu));
    ASSERT_TRUE(!hns3_csq_copy_in(ring, 16u, 0u, buf, 0u, &new_ntu));
    ASSERT_TRUE(!hns3_csq_copy_in(ring, 16u, 0u, buf, 17u, &new_ntu));
    ASSERT_EQ(new_ntu, 42u);

    /* copy_out invalid arguments */
    ASSERT_TRUE(!hns3_csq_copy_out(NULL, 16u, 0u, buf, 1u));
    ASSERT_TRUE(!hns3_csq_copy_out(ring, 16u, 0u, NULL, 1u));
    ASSERT_TRUE(!hns3_csq_copy_out(ring, 0u, 0u, buf, 1u));
    ASSERT_TRUE(!hns3_csq_copy_out(ring, 16u, 16u, buf, 1u));
    ASSERT_TRUE(!hns3_csq_copy_out(ring, 16u, 100u, buf, 1u));
    ASSERT_TRUE(!hns3_csq_copy_out(ring, 16u, 0u, buf, 0u));
    ASSERT_TRUE(!hns3_csq_copy_out(ring, 16u, 0u, buf, 17u));
}

static void test_csq_first_error(void) {
    hns3_cmd_desc_t descs[4];
    for (uint16_t i = 0; i < 4u; i++) {
        descs[i] = make_desc(0x0001u, 0x0019u, 0u, i);
    }

    uint16_t err_idx = 0xFFFFu;
    ASSERT_EQ(hns3_csq_first_error(descs, 4u, &err_idx), 0u);
    ASSERT_EQ(err_idx, 0xFFFFu);

    ASSERT_EQ(hns3_csq_first_error(NULL, 4u, &err_idx), 0u);
    ASSERT_EQ(hns3_csq_first_error(descs, 0u, &err_idx), 0u);

    /* Error at last element */
    descs[3].ret = 0x0005u;
    ASSERT_EQ(hns3_csq_first_error(descs, 4u, &err_idx), 0x0005u);
    ASSERT_EQ(err_idx, 3u);

    /* Earlier error takes precedence */
    descs[1].ret = 0x0002u;
    ASSERT_EQ(hns3_csq_first_error(descs, 4u, &err_idx), 0x0002u);

    /* Chained multi-descriptor command where FW clears NEXT flag on writeback and leaves ret=4 on desc[0] */
    hns3_cmd_desc_t chain[2];
    chain[0] = make_desc(0x0903u, 0x0011u, 0x0004u, 1u);
    chain[1] = make_desc(0x0903u, 0x0011u, 0x0000u, 2u);
    err_idx = 0xFFFFu;
    ASSERT_EQ(hns3_csq_check_retval(chain, 2u, HNS3_TRUE, &err_idx), 0u);
    ASSERT_EQ(err_idx, 0xFFFFu);

    /* Final descriptor error in NEXT chain is still reported */
    chain[1].ret = 0x0006u;
    ASSERT_EQ(hns3_csq_check_retval(chain, 2u, HNS3_TRUE, &err_idx), 0x0006u);
    ASSERT_EQ(err_idx, 1u);
    ASSERT_EQ(err_idx, 1u);

    /* Error at index 0 with NULL error_index */
    descs[0].ret = 0x0001u;
    ASSERT_EQ(hns3_csq_first_error(descs, 4u, NULL), 0x0001u);
    ASSERT_EQ(hns3_csq_first_error(descs, 4u, &err_idx), 0x0001u);
    ASSERT_EQ(err_idx, 0u);
}

static void test_parse_cfg_param_d920l11_port0(void) {
    /* Captured from D920L11 7d:00.0 (A222) */
    const uint32_t desc0[6] = {
        0x04000000u, 0x00000000u,
        0x04000400u, 0x080001ffu, 0x0d65c4c8u, 0x08014f66u
    };
    const uint32_t desc1[6] = {
        0x04000010u, 0x00000000u,
        0x000000ffu, 0x00000003u, 0x00000000u, 0x00000000u
    };
    const uint8_t expected_mac[6] = { 0xc8u, 0xc4u, 0x65u, 0x0du, 0x66u, 0x4fu };

    hns3_parsed_cfg_t cfg;
    memset(&cfg, 0xCC, sizeof(cfg));
    hns3_parse_cfg_param(desc0, desc1, &cfg);

    ASSERT_MEM_EQ(cfg.mac_addr, expected_mac, 6u);
    ASSERT_EQ(cfg.tc_count, 4u);
    ASSERT_EQ(cfg.tqp_desc_num, 1024u);
    ASSERT_EQ(cfg.phy_address, 0xffu);
    ASSERT_EQ(cfg.media_type, 1u);
    ASSERT_EQ(cfg.rx_buf_size, 2048u);
    ASSERT_EQ(cfg.default_speed, 1u);
    ASSERT_EQ(cfg.vf_rss_size_max, 8u);
    ASSERT_EQ(cfg.pf_rss_size_max, 8u);
    ASSERT_EQ(cfg.numa_node_map, 0xffu);
    ASSERT_EQ(cfg.speed_ability, 0x03u);
    ASSERT_EQ(cfg.vlan_filtering_cap, 0u);
    ASSERT_EQ(cfg.umv_space, 0u);
    ASSERT_EQ(cfg.tx_spare_buf_size, 0u);
    ASSERT_EQ(hns3_max_speed_bps(cfg.speed_ability), 10000000000ULL);
}

static void test_parse_cfg_param_d920l11_port1(void) {
    /* Captured from D920L11 7d:00.1 (A221) */
    const uint32_t desc0[6] = {
        0x04000000u, 0x00000000u,
        0x04000100u, 0x08000201u, 0x0d65c4c8u, 0x01005066u
    };
    const uint32_t desc1[6] = {
        0x04000010u, 0x00000000u,
        0x0000ff00u, 0x000000c1u, 0x00000000u, 0x00000000u
    };
    const uint8_t expected_mac[6] = { 0xc8u, 0xc4u, 0x65u, 0x0du, 0x66u, 0x50u };

    hns3_parsed_cfg_t cfg;
    memset(&cfg, 0xCC, sizeof(cfg));
    hns3_parse_cfg_param(desc0, desc1, &cfg);

    ASSERT_MEM_EQ(cfg.mac_addr, expected_mac, 6u);
    ASSERT_EQ(cfg.tc_count, 1u);
    ASSERT_EQ(cfg.tqp_desc_num, 1024u);
    ASSERT_EQ(cfg.phy_address, 0x01u);
    ASSERT_EQ(cfg.media_type, 2u);
    ASSERT_EQ(cfg.rx_buf_size, 2048u);
    ASSERT_EQ(cfg.default_speed, 0u);
    ASSERT_EQ(cfg.vf_rss_size_max, 1u);
    ASSERT_EQ(cfg.pf_rss_size_max, 1u);
    ASSERT_EQ(cfg.numa_node_map, 0xff00u);
    ASSERT_EQ(cfg.speed_ability, 0xc1u);
    ASSERT_EQ(cfg.vlan_filtering_cap, 0u);
    ASSERT_EQ(cfg.umv_space, 0u);
    ASSERT_EQ(cfg.tx_spare_buf_size, 0u);
    ASSERT_EQ(hns3_max_speed_bps(cfg.speed_ability), 1000000000ULL);
}

static void test_parse_cfg_param_ext_speed_and_pf_rss(void) {
    /*
     * Synthetic descriptor verifying:
     * - ExtSpeedAbility = 0x05 (goes into speed_ability[13:8], NOT numa_node_map)
     * - VLANFilteringCapability = 2
     * - SpeedAbility low byte = 0x03
     * - UMVSpace = 0x0240
     * - PFRSSShift = 4 -> pf_rss_size_max = 1 << 4 = 16
     * - TxSpare = 3 -> tx_spare_buf_size = 3 * 4096 = 12288
     * - NUMANodeMap = 0x000000A5u (must remain unpolluted)
     */
    const uint8_t ext_speed = 0x05u;
    const uint8_t vlan_cap = 2u;
    const uint8_t vlan_and_ext = (uint8_t)((ext_speed << 2) | vlan_cap);
    const uint16_t umv_space = 0x0240u;
    const uint16_t pf_rss_and_tx_spare = (uint16_t)(4u | (3u << 4));

    const uint32_t desc0[6] = {
        0x04000000u, 0x00000000u,
        0x02000200u, /* vmdq=0, tc=2, tqp_desc_num=512 */
        0x10000107u, /* phy=7, media=1, rx_buf_size=4096 */
        0x44332211u, /* mac[0..3] = 11:22:33:44 */
        0x04026655u  /* mac[4..5] = 55:66, default_speed=2, vf_rss_size_max=4 */
    };
    const uint32_t desc1[6] = {
        0x04000010u, 0x00000000u,
        0x000000A5u,
        0x03u | ((uint32_t)vlan_and_ext << 8) | ((uint32_t)umv_space << 16),
        (uint32_t)pf_rss_and_tx_spare,
        0x00000000u
    };
    const uint8_t expected_mac[6] = { 0x11u, 0x22u, 0x33u, 0x44u, 0x55u, 0x66u };

    hns3_parsed_cfg_t cfg;
    memset(&cfg, 0xEE, sizeof(cfg));
    hns3_parse_cfg_param(desc0, desc1, &cfg);

    ASSERT_MEM_EQ(cfg.mac_addr, expected_mac, 6u);
    ASSERT_EQ(cfg.tc_count, 2u);
    ASSERT_EQ(cfg.tqp_desc_num, 512u);
    ASSERT_EQ(cfg.phy_address, 7u);
    ASSERT_EQ(cfg.media_type, 1u);
    ASSERT_EQ(cfg.rx_buf_size, 4096u);
    ASSERT_EQ(cfg.default_speed, 2u);
    ASSERT_EQ(cfg.vf_rss_size_max, 4u);
    ASSERT_EQ(cfg.pf_rss_size_max, 16u);
    ASSERT_EQ(cfg.tx_spare_buf_size, 12288u);
    ASSERT_EQ(cfg.umv_space, 0x0240u);
    ASSERT_EQ(cfg.vlan_filtering_cap, 2u);
    ASSERT_EQ(cfg.numa_node_map, 0x000000A5u);
    ASSERT_EQ(cfg.speed_ability, 0x0503u);
    /* ext_speed 0x05 sets bit 8 (200G_R4_EXT) and bit 10 (100G_R2) -> max 200Gbps */
    ASSERT_EQ(hns3_max_speed_bps(cfg.speed_ability), 200000000000ULL);
}

static void test_max_speed_bps(void) {
    ASSERT_EQ(hns3_max_speed_bps(0u), 0ULL);
    ASSERT_EQ(hns3_max_speed_bps(0xF000u), 0ULL);
    ASSERT_EQ(hns3_max_speed_bps((uint16_t)HNS3_MAC_SPEED_10M_BIT), 10000000ULL);
    ASSERT_EQ(hns3_max_speed_bps((uint16_t)HNS3_MAC_SPEED_100M_BIT), 100000000ULL);
    ASSERT_EQ(hns3_max_speed_bps((uint16_t)HNS3_MAC_SPEED_1G_BIT), 1000000000ULL);
    ASSERT_EQ(hns3_max_speed_bps((uint16_t)HNS3_MAC_SPEED_10G_BIT), 10000000000ULL);
    ASSERT_EQ(hns3_max_speed_bps((uint16_t)HNS3_MAC_SPEED_25G_BIT), 25000000000ULL);
    ASSERT_EQ(hns3_max_speed_bps((uint16_t)HNS3_MAC_SPEED_40G_BIT), 40000000000ULL);
    ASSERT_EQ(hns3_max_speed_bps((uint16_t)HNS3_MAC_SPEED_50G_R1_BIT), 50000000000ULL);
    ASSERT_EQ(hns3_max_speed_bps((uint16_t)HNS3_MAC_SPEED_50G_R2_BIT), 50000000000ULL);
    ASSERT_EQ(hns3_max_speed_bps((uint16_t)HNS3_MAC_SPEED_100G_R2_BIT), 100000000000ULL);
    ASSERT_EQ(hns3_max_speed_bps((uint16_t)HNS3_MAC_SPEED_100G_R4_BIT), 100000000000ULL);
    ASSERT_EQ(hns3_max_speed_bps((uint16_t)HNS3_MAC_SPEED_200G_R4_BIT), 200000000000ULL);
    ASSERT_EQ(hns3_max_speed_bps((uint16_t)HNS3_MAC_SPEED_200G_R4_EXT_BIT), 200000000000ULL);

    /* Combined bitmasks must return the highest supported speed */
    ASSERT_EQ(hns3_max_speed_bps((uint16_t)(HNS3_MAC_SPEED_10M_BIT | HNS3_MAC_SPEED_100M_BIT | HNS3_MAC_SPEED_1G_BIT)), 1000000000ULL);
    ASSERT_EQ(hns3_max_speed_bps((uint16_t)(HNS3_MAC_SPEED_1G_BIT | HNS3_MAC_SPEED_10G_BIT | HNS3_MAC_SPEED_25G_BIT)), 25000000000ULL);
    ASSERT_EQ(hns3_max_speed_bps((uint16_t)(HNS3_MAC_SPEED_10M_BIT | HNS3_MAC_SPEED_200G_R4_BIT)), 200000000000ULL);
}

static void test_calc_pkt_buf_d920l11_port0(void) {
    /* D920L11 7d:00.0 (A222): Buf=16224<<7, Tx=426<<7, Dv=280<<7, mps=1526, dcb=true */
    hns3_pkt_buf_cfg_t cfg;
    memset(&cfg, 0xCC, sizeof(cfg));

    ASSERT_TRUE(hns3_calc_pkt_buf(16224u << 7, 426u << 7, 280u << 7, 1526u, HNS3_TRUE, &cfg));
    ASSERT_EQ(cfg.tx_buf_units[0], 0x81AAu);
    ASSERT_EQ(cfg.rx_priv_units[0], 0xB78Au);
    ASSERT_EQ(cfg.rx_shared_units, 0x8000u);
    ASSERT_EQ(cfg.rx_priv_wl_high[0], 0xB672u);
    ASSERT_EQ(cfg.rx_priv_wl_low[0], 0xB642u);
    ASSERT_EQ(cfg.rx_com_wl_high, 0x8000u);
    ASSERT_EQ(cfg.rx_com_wl_low, 0x8000u);
    ASSERT_EQ(cfg.send_dcb_wl, HNS3_TRUE);

    for (uint32_t i = 1u; i < 8u; i++) {
        ASSERT_EQ(cfg.tx_buf_units[i], 0x8000u);
        ASSERT_EQ(cfg.rx_priv_units[i], 0x8000u);
        ASSERT_EQ(cfg.rx_priv_wl_high[i], 0x8000u);
        ASSERT_EQ(cfg.rx_priv_wl_low[i], 0x8000u);
    }
    for (uint32_t i = 0u; i < 8u; i++) {
        ASSERT_EQ(cfg.rx_com_thrd_high[i], 0x8000u);
        ASSERT_EQ(cfg.rx_com_thrd_low[i], 0x8000u);
    }
}

static void test_calc_pkt_buf_d920l11_port1(void) {
    /* D920L11 7d:00.1 (A221): Buf=632<<7, Tx=284<<7, Dv=200<<7, mps=1526, dcb=false */
    hns3_pkt_buf_cfg_t cfg;
    memset(&cfg, 0xCC, sizeof(cfg));

    ASSERT_TRUE(hns3_calc_pkt_buf(632u << 7, 284u << 7, 200u << 7, 1526u, HNS3_FALSE, &cfg));
    ASSERT_EQ(cfg.tx_buf_units[0], 0x811Cu);
    ASSERT_EQ(cfg.rx_shared_units, 0x815Cu);
    ASSERT_EQ(cfg.rx_com_wl_high, 0x8034u);
    ASSERT_EQ(cfg.rx_com_wl_low, 0x800Cu);
    ASSERT_EQ(cfg.send_dcb_wl, HNS3_FALSE);

    for (uint32_t i = 1u; i < 8u; i++) {
        ASSERT_EQ(cfg.tx_buf_units[i], 0x8000u);
    }
    for (uint32_t i = 0u; i < 8u; i++) {
        ASSERT_EQ(cfg.rx_priv_units[i], 0x8000u);
    }
}

static void test_calc_pkt_buf_dcb_fallback_and_errors(void) {
    hns3_pkt_buf_cfg_t cfg;

    /* Invalid / too small inputs */
    ASSERT_TRUE(!hns3_calc_pkt_buf(16224u << 7, 426u << 7, 280u << 7, 1526u, HNS3_TRUE, NULL));
    ASSERT_TRUE(!hns3_calc_pkt_buf(16224u << 7, 426u << 7, 280u << 7, 0u, HNS3_TRUE, &cfg));
    ASSERT_TRUE(!hns3_calc_pkt_buf(426u << 7, 426u << 7, 280u << 7, 1526u, HNS3_TRUE, &cfg));
    ASSERT_TRUE(!hns3_calc_pkt_buf(400u << 7, 426u << 7, 280u << 7, 1526u, HNS3_TRUE, &cfg));
    ASSERT_TRUE(!hns3_calc_pkt_buf(284u << 7, 284u << 7, 200u << 7, 1526u, HNS3_FALSE, &cfg));
    /* Non-DCB: rx_all smaller than shared_std (1536 + 5120 + 25600 = 32256) */
    ASSERT_TRUE(!hns3_calc_pkt_buf((284u << 7) + 32000u, 284u << 7, 200u << 7, 1526u, HNS3_FALSE, &cfg));
    /* DCB: rx_all smaller than shared_std (2 * 1536 + 25600 = 28672) */
    ASSERT_TRUE(!hns3_calc_pkt_buf((284u << 7) + 28416u, 284u << 7, 200u << 7, 1526u, HNS3_TRUE, &cfg));

    /* DCB fallback when rx_priv < min_rx_priv, but shared buffer fits (drops TC0 priv to 0) */
    /* tx_buf=16384, dv_buf=25600, mps=1526 (aligned=1536, half=763):
     * min_rx_priv = roundup(25600 + 15360 + 5*763, 256) = 44800.
     * rx_all = 32768 -> rx_priv = rounddown(29491, 256) = 29440 < 44800.
     * Fallback 1/2 need priv0 >= 25600+1536 = 27136 plus shared_std=28672 > 32768.
     * Fallback 3 drops priv0=0 -> shared_buf = 32768 >= 28672 -> succeeds! */
    ASSERT_TRUE(hns3_calc_pkt_buf(16384u + 32768u, 16384u, 25600u, 1526u, HNS3_TRUE, &cfg));
    ASSERT_EQ(cfg.tx_buf_units[0], (uint16_t)((16384u >> 7) | 0x8000u));
    ASSERT_EQ(cfg.rx_priv_units[0], 0x8000u);
    ASSERT_EQ(cfg.rx_shared_units, (uint16_t)((32768u >> 7) | 0x8000u));
    ASSERT_EQ(cfg.rx_com_wl_high, (uint16_t)(((32768u - 25600u) >> 7) | 0x8000u));
    ASSERT_EQ(cfg.rx_com_wl_low, (uint16_t)(((32768u - 25600u - 768u) >> 7) | 0x8000u));
    ASSERT_EQ(cfg.send_dcb_wl, HNS3_TRUE);

    /* Default tx_buf (0x4000) and dv_buf (0xA000) when 0 passed */
    ASSERT_TRUE(hns3_calc_pkt_buf(0x108000u, 0u, 0u, 1526u, HNS3_TRUE, &cfg));
    ASSERT_EQ(cfg.tx_buf_units[0], (uint16_t)((0x4000u >> 7) | 0x8000u));
    ASSERT_TRUE(cfg.rx_priv_units[0] > 0x8000u);
    ASSERT_EQ(cfg.rx_shared_units, 0x8000u);
}

static void test_shaper_para_calc(void) {
    ASSERT_EQ(hns3_shaper_para_calc(0u, 48u), 0x02850000u);
    ASSERT_EQ(hns3_shaper_para_calc(0u, 192u), 0x02850000u);
    ASSERT_EQ(hns3_shaper_para_calc(0u, 1536u), 0x02850000u);
    ASSERT_EQ(hns3_shaper_para_calc(10000u, 0u), 0x02850000u);

    /* Golden values from Linux hclge_shaper_para_calc */
    ASSERT_EQ(hns3_shaper_para_calc(10000u, 48u), 0x028520F0u);
    ASSERT_EQ(hns3_shaper_para_calc(1000u, 48u), 0x028550C0u);
    ASSERT_EQ(hns3_shaper_para_calc(100000u, 192u), 0x02850496u);
    ASSERT_EQ(hns3_shaper_para_calc(100000u, 1536u), 0x02850796u);

    /* Exact ir_calc == ir match (1008000 + 23) / 48 = 21000 */
    ASSERT_EQ(hns3_shaper_para_calc(21000u, 48u), 0x0285007Eu);
}

static void test_speed_conversions(void) {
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

    for (size_t i = 0; i < sizeof(table) / sizeof(table[0]); i++) {
        ASSERT_EQ(hns3_fw_speed_to_mbps(table[i].fw), table[i].mbps);
        ASSERT_EQ(hns3_mbps_to_fw_speed(table[i].mbps), table[i].fw);
    }

    ASSERT_EQ(hns3_fw_speed_to_mbps(9u), 0u);
    ASSERT_EQ(hns3_fw_speed_to_mbps(0xFFu), 0u);
    ASSERT_EQ(hns3_mbps_to_fw_speed(0u), 0xFFu);
    ASSERT_EQ(hns3_mbps_to_fw_speed(2500u), 0xFFu);

    /* CONFIG_SPEED_DUP byte encoding */
    ASSERT_EQ(hns3_speed_dup_byte(1u, HNS3_TRUE), 0x81u);  /* 10G Full */
    ASSERT_EQ(hns3_speed_dup_byte(0u, HNS3_TRUE), 0x80u);  /* 1G Full */
    ASSERT_EQ(hns3_speed_dup_byte(7u, HNS3_FALSE), 0x07u); /* 100M Half */
    ASSERT_EQ(hns3_speed_dup_byte(0xFFu, HNS3_FALSE), 0x3Fu);
}

static void test_vector_and_rss_encoders(void) {
    /* Vector ring entries: (type & 3) | ((tqp_idx & 0x7FF) << 2) | ((gl_idx & 3) << 13) */
    ASSERT_EQ(hns3_encode_vector_ring_entry(0u, 0u, 1u), 0x2000u); /* TX q0 GL1 */
    ASSERT_EQ(hns3_encode_vector_ring_entry(1u, 0u, 0u), 0x0001u); /* RX q0 GL0 */
    ASSERT_EQ(hns3_encode_vector_ring_entry(1u, 5u, 2u), 0x4015u); /* RX q5 GL2 */
    ASSERT_EQ(hns3_encode_vector_ring_entry(2u, 0x7FFu, 3u), 0x7FFEu); /* max fields */

    /* RSS TC mode: valid(bit15) | size_log2[2:0](bits 14:12) | size_log2[3](bit 11) | offset(bits 10:0) */
    ASSERT_EQ(hns3_encode_rss_tc_mode(HNS3_TRUE, 0u, 1u), 0x8000u);
    ASSERT_EQ(hns3_encode_rss_tc_mode(HNS3_TRUE, 0u, 8u), 0xB000u);
    ASSERT_EQ(hns3_encode_rss_tc_mode(HNS3_TRUE, 8u, 4u), 0xA008u);
    ASSERT_EQ(hns3_encode_rss_tc_mode(HNS3_TRUE, 0u, 5u), 0xB000u);   /* roundup_pow2(5)=8 -> log2=3 */
    ASSERT_EQ(hns3_encode_rss_tc_mode(HNS3_TRUE, 0u, 256u), 0x8800u); /* log2=8 -> MSB bit 11 set */
    ASSERT_EQ(hns3_encode_rss_tc_mode(HNS3_FALSE, 0u, 1u), 0x0000u);
}

static void test_ring_and_descriptor_helpers(void) {
    /* Ring advance */
    ASSERT_EQ(hns3_ring_advance(0u, 1u, 512u), 1u);
    ASSERT_EQ(hns3_ring_advance(511u, 1u, 512u), 0u);
    ASSERT_EQ(hns3_ring_advance(510u, 5u, 512u), 3u);
    ASSERT_EQ(hns3_ring_advance(70u, 4u, 72u), 2u);
    ASSERT_EQ(hns3_ring_advance(10u, 1u, 0u), 0u);

    /* Ring free count (Linux ring_space convention: 1 sentinel slot) */
    ASSERT_EQ(hns3_ring_free_count(0u, 0u, 512u), 511u);     /* empty */
    ASSERT_EQ(hns3_ring_free_count(100u, 100u, 512u), 511u); /* empty mid-ring */
    ASSERT_EQ(hns3_ring_free_count(10u, 5u, 512u), 506u);    /* 5 in-flight */
    ASSERT_EQ(hns3_ring_free_count(511u, 0u, 512u), 0u);     /* full at end */
    ASSERT_EQ(hns3_ring_free_count(0u, 1u, 512u), 0u);       /* full wrapped */
    ASSERT_EQ(hns3_ring_free_count(2u, 500u, 512u), 497u);   /* wrapped with 14 in-flight */
    ASSERT_EQ(hns3_ring_free_count(10u, 11u, 512u), 0u);     /* full mid-ring */
    ASSERT_EQ(hns3_ring_free_count(0u, 0u, 0u), 0u);
    ASSERT_EQ(hns3_ring_free_count(0u, 0u, 1u), 0u);
    ASSERT_EQ(hns3_ring_free_count(512u, 0u, 512u), 0u);

    /* TX descriptor flags and done check */
    ASSERT_EQ(hns3_tx_bd_flags(HNS3_FALSE), 0x0100u);
    ASSERT_EQ(hns3_tx_bd_flags(HNS3_TRUE), 0x0110u);
    ASSERT_TRUE(!hns3_tx_bd_is_done(0x0100u));
    ASSERT_TRUE(!hns3_tx_bd_is_done(0x0110u));
    ASSERT_TRUE(hns3_tx_bd_is_done(0x0000u));
    ASSERT_TRUE(hns3_tx_bd_is_done(0x0010u));

    /* RX descriptor valid, FE, and error checks */
    ASSERT_TRUE(!hns3_rx_bd_is_valid(0x00000000u));
    ASSERT_TRUE(hns3_rx_bd_is_valid(HNS3_RXD_VLD_MASK));
    ASSERT_TRUE(hns3_rx_bd_is_valid(HNS3_RXD_VLD_MASK | HNS3_RXD_FE_MASK));

    ASSERT_TRUE(!hns3_rx_bd_is_fe(HNS3_RXD_VLD_MASK));
    ASSERT_TRUE(hns3_rx_bd_is_fe(HNS3_RXD_FE_MASK));
    ASSERT_TRUE(hns3_rx_bd_is_fe(HNS3_RXD_VLD_MASK | HNS3_RXD_FE_MASK));

    ASSERT_TRUE(!hns3_rx_bd_has_error(0u, 60u, 2048u));
    ASSERT_TRUE(!hns3_rx_bd_has_error(0u, 2048u, 2048u));
    ASSERT_TRUE(!hns3_rx_bd_has_error(0x00060000u, 1514u, 2048u)); /* L3E|L4E do not drop */
    ASSERT_TRUE(hns3_rx_bd_has_error(0u, 0u, 2048u));              /* zero length */
    ASSERT_TRUE(hns3_rx_bd_has_error(0u, 2049u, 2048u));           /* > max_len */
    ASSERT_TRUE(hns3_rx_bd_has_error(HNS3_RXD_L2E_MASK, 100u, 2048u));
    ASSERT_TRUE(hns3_rx_bd_has_error(HNS3_RXD_TRUNCAT_MASK, 100u, 2048u));
    ASSERT_TRUE(hns3_rx_bd_has_error(HNS3_RXD_ERR_DROP_MASK, 100u, 2048u));
}

int main(void) {
    RUN_TEST(test_struct_layout);
    RUN_TEST(test_csq_next_index);
    RUN_TEST(test_csq_normal_copy_in_out);
    RUN_TEST(test_csq_exact_boundary_wrap);
    RUN_TEST(test_csq_wrap_around_spanning_zero);
    RUN_TEST(test_csq_full_ring_copy);
    RUN_TEST(test_csq_invalid_args);
    RUN_TEST(test_csq_first_error);
    RUN_TEST(test_parse_cfg_param_d920l11_port0);
    RUN_TEST(test_parse_cfg_param_d920l11_port1);
    RUN_TEST(test_parse_cfg_param_ext_speed_and_pf_rss);
    RUN_TEST(test_max_speed_bps);
    RUN_TEST(test_calc_pkt_buf_d920l11_port0);
    RUN_TEST(test_calc_pkt_buf_d920l11_port1);
    RUN_TEST(test_calc_pkt_buf_dcb_fallback_and_errors);
    RUN_TEST(test_shaper_para_calc);
    RUN_TEST(test_speed_conversions);
    RUN_TEST(test_vector_and_rss_encoders);
    RUN_TEST(test_ring_and_descriptor_helpers);

    TEST_SUMMARY();
    return tf_tests_failed == 0 ? 0 : 1;
}
