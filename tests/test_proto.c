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

static void test_mtu_to_mps_and_jumbo_pkt_buf(void) {
    /* Clamping & overflow protection */
    ASSERT_EQ(hns3_mtu_to_mps(0u), HNS3_MPS_MIN);
    ASSERT_EQ(hns3_mtu_to_mps(68u), HNS3_MPS_MIN);
    ASSERT_EQ(hns3_mtu_to_mps(1499u), HNS3_MPS_MIN);
    ASSERT_EQ(hns3_mtu_to_mps(1500u), 1526u);
    ASSERT_EQ(hns3_mtu_to_mps(4074u), 4100u);
    ASSERT_EQ(hns3_mtu_to_mps(9000u), 9026u);
    ASSERT_EQ(hns3_mtu_to_mps(9702u), HNS3_MPS_MAX);
    ASSERT_EQ(hns3_mtu_to_mps(9703u), HNS3_MPS_MAX);
    ASSERT_EQ(hns3_mtu_to_mps(65535u), HNS3_MPS_MAX);
    ASSERT_EQ(hns3_mtu_to_mps(0xFFFFFFFFu), HNS3_MPS_MAX);

    /* D920L11 A222 (DCB) and A221 (non-DCB) packet buffer split across jumbo MTUs */
    static const uint32_t mtus[] = { 1500u, 4074u, 9000u, 9702u };
    for (size_t i = 0; i < sizeof(mtus) / sizeof(mtus[0]); i++) {
        uint32_t mps = hns3_mtu_to_mps(mtus[i]);
        hns3_pkt_buf_cfg_t cfg_a222;
        hns3_pkt_buf_cfg_t cfg_a221;

        ASSERT_EQ(mps, mtus[i] + HNS3_MTU_OVERHEAD);

        /* A222 (port 0, DCB): Buf=16224<<7, Tx=426<<7, Dv=280<<7 */
        ASSERT_TRUE(hns3_calc_pkt_buf(16224u << 7, 426u << 7, 280u << 7, mps, HNS3_TRUE, &cfg_a222));
        ASSERT_EQ(cfg_a222.tx_buf_units[0], 0x81AAu);
        ASSERT_EQ(cfg_a222.send_dcb_wl, HNS3_TRUE);
        ASSERT_TRUE(cfg_a222.rx_priv_units[0] > 0x8000u);

        /* A221 (port 1, non-DCB): Buf=632<<7, Tx=284<<7, Dv=200<<7 (rx_all = 44544 B) */
        ASSERT_TRUE(hns3_calc_pkt_buf(632u << 7, 284u << 7, 200u << 7, mps, HNS3_FALSE, &cfg_a221));
        ASSERT_EQ(cfg_a221.tx_buf_units[0], 0x811Cu);
        ASSERT_EQ(cfg_a221.rx_shared_units, 0x815Cu);
        ASSERT_EQ(cfg_a221.send_dcb_wl, HNS3_FALSE);
        ASSERT_TRUE(cfg_a221.rx_com_wl_high > cfg_a221.rx_com_wl_low);
    }
}

static void test_mc_bitmap(void) {
    uint32_t d1[6];
    uint32_t d2[6];
    memset(d1, 0, sizeof(d1));
    memset(d2, 0, sizeof(d2));

    ASSERT_TRUE(hns3_mc_bitmap_is_empty(d1, d2));
    ASSERT_TRUE(!hns3_mc_bitmap_is_empty(NULL, d2));
    ASSERT_TRUE(!hns3_mc_bitmap_is_empty(d1, NULL));

    /* Invalid args */
    ASSERT_TRUE(!hns3_mc_bitmap_update(NULL, d2, 0u, HNS3_TRUE));
    ASSERT_TRUE(!hns3_mc_bitmap_update(d1, NULL, 0u, HNS3_TRUE));
    ASSERT_TRUE(!hns3_mc_bitmap_update(d1, d2, 256u, HNS3_TRUE));
    ASSERT_TRUE(!hns3_mc_bitmap_update(d1, d2, 0xFFFFu, HNS3_TRUE));
    ASSERT_TRUE(hns3_mc_bitmap_is_empty(d1, d2));

    /* Boundary vports: 0, 191, 192, 255 */
    ASSERT_TRUE(hns3_mc_bitmap_update(d1, d2, 0u, HNS3_TRUE));
    ASSERT_EQ(d1[0], 0x00000001u);
    ASSERT_TRUE(!hns3_mc_bitmap_is_empty(d1, d2));

    ASSERT_TRUE(hns3_mc_bitmap_update(d1, d2, 191u, HNS3_TRUE));
    ASSERT_EQ(d1[5], 0x80000000u);

    ASSERT_TRUE(hns3_mc_bitmap_update(d1, d2, 192u, HNS3_TRUE));
    ASSERT_EQ(d2[0], 0x00000001u);

    ASSERT_TRUE(hns3_mc_bitmap_update(d1, d2, 255u, HNS3_TRUE));
    ASSERT_EQ(d2[1], 0x80000000u);

    /* Shared vport preservation: clearing PF (0) keeps other vports intact */
    ASSERT_TRUE(hns3_mc_bitmap_update(d1, d2, 0u, HNS3_FALSE));
    ASSERT_EQ(d1[0], 0u);
    ASSERT_EQ(d1[5], 0x80000000u);
    ASSERT_EQ(d2[0], 0x00000001u);
    ASSERT_EQ(d2[1], 0x80000000u);
    ASSERT_TRUE(!hns3_mc_bitmap_is_empty(d1, d2));

    /* Clear remaining bits */
    ASSERT_TRUE(hns3_mc_bitmap_update(d1, d2, 191u, HNS3_FALSE));
    ASSERT_TRUE(hns3_mc_bitmap_update(d1, d2, 192u, HNS3_FALSE));
    ASSERT_TRUE(!hns3_mc_bitmap_is_empty(d1, d2));
    ASSERT_TRUE(hns3_mc_bitmap_update(d1, d2, 255u, HNS3_FALSE));
    ASSERT_TRUE(hns3_mc_bitmap_is_empty(d1, d2));

    /* Non-zero bits in desc2[2..5] also make bitmap non-empty */
    d2[5] = 1u;
    ASSERT_TRUE(!hns3_mc_bitmap_is_empty(d1, d2));
    d2[5] = 0u;
    ASSERT_TRUE(hns3_mc_bitmap_is_empty(d1, d2));
}

static void test_tx_csum_encode(void) {
    /* No checksum requested -> 0 */
    ASSERT_EQ(hns3_tx_csum_encode(HNS3_TXD_L3T_IPV4, HNS3_TXD_L4T_TCP,
                                  HNS3_FALSE, HNS3_FALSE, 14u, 20u, 20u),
              0u);

    /* IPv4 + TCP (14B Eth -> 7, 20B IPv4 -> 5, 20B TCP -> 5) */
    ASSERT_EQ(hns3_tx_csum_encode(HNS3_TXD_L3T_IPV4, HNS3_TXD_L4T_TCP,
                                  HNS3_TRUE, HNS3_TRUE, 14u, 20u, 20u),
              0x05050736u);

    /* IPv4 + UDP (14B Eth -> 7, 20B IPv4 -> 5, 8B UDP -> 2) */
    ASSERT_EQ(hns3_tx_csum_encode(HNS3_TXD_L3T_IPV4, HNS3_TXD_L4T_UDP,
                                  HNS3_TRUE, HNS3_TRUE, 14u, 20u, 8u),
              0x0205073Au);

    /* IPv6 + TCP (14B Eth -> 7, 40B IPv6 -> 10, 20B TCP -> 5; L3CS must stay 0 even if l3_csum=true) */
    ASSERT_EQ(hns3_tx_csum_encode(HNS3_TXD_L3T_IPV6, HNS3_TXD_L4T_TCP,
                                  HNS3_FALSE, HNS3_TRUE, 14u, 40u, 20u),
              0x050A0725u);
    ASSERT_EQ(hns3_tx_csum_encode(HNS3_TXD_L3T_IPV6, HNS3_TXD_L4T_TCP,
                                  HNS3_TRUE, HNS3_TRUE, 14u, 40u, 20u),
              0x050A0725u);

    /* IPv6 + UDP (14B Eth -> 7, 40B IPv6 -> 10, 8B UDP -> 2) */
    ASSERT_EQ(hns3_tx_csum_encode(HNS3_TXD_L3T_IPV6, HNS3_TXD_L4T_UDP,
                                  HNS3_FALSE, HNS3_TRUE, 14u, 40u, 8u),
              0x020A0729u);

    /* IPv6 with l3_csum=true and l4_csum=false has no L3 checksum to offload -> 0 */
    ASSERT_EQ(hns3_tx_csum_encode(HNS3_TXD_L3T_IPV6, HNS3_TXD_L4T_UNKNOWN,
                                  HNS3_TRUE, HNS3_FALSE, 14u, 40u, 0u),
              0u);

    /* IPv4-only (L4T/L4CS/L4LEN must be 0 even if non-zero l4 args passed) */
    ASSERT_EQ(hns3_tx_csum_encode(HNS3_TXD_L3T_IPV4, HNS3_TXD_L4T_UDP,
                                  HNS3_TRUE, HNS3_FALSE, 14u, 20u, 8u),
              0x00050712u);

    /* VLAN L2 = 18B -> L2LEN = 9 */
    ASSERT_EQ(hns3_tx_csum_encode(HNS3_TXD_L3T_IPV4, HNS3_TXD_L4T_TCP,
                                  HNS3_TRUE, HNS3_TRUE, 18u, 20u, 20u),
              0x05050936u);

    /* IPv4 with options L3 = 24B -> L3LEN = 6 */
    ASSERT_EQ(hns3_tx_csum_encode(HNS3_TXD_L3T_IPV4, HNS3_TXD_L4T_TCP,
                                  HNS3_TRUE, HNS3_TRUE, 14u, 24u, 20u),
              0x05060736u);

    /* TCP with options L4 = 32B -> L4LEN = 8 */
    ASSERT_EQ(hns3_tx_csum_encode(HNS3_TXD_L3T_IPV4, HNS3_TXD_L4T_TCP,
                                  HNS3_TRUE, HNS3_TRUE, 14u, 20u, 32u),
              0x08050736u);
}

static void test_v2_udp_csum_bug_ports(void) {
    ASSERT_TRUE(hns3_is_v2_udp_csum_bug_port(4789u));
    ASSERT_TRUE(hns3_is_v2_udp_csum_bug_port(4790u));
    ASSERT_TRUE(hns3_is_v2_udp_csum_bug_port(6081u));

    ASSERT_TRUE(!hns3_is_v2_udp_csum_bug_port(0u));
    ASSERT_TRUE(!hns3_is_v2_udp_csum_bug_port(53u));
    ASSERT_TRUE(!hns3_is_v2_udp_csum_bug_port(443u));
    ASSERT_TRUE(!hns3_is_v2_udp_csum_bug_port(4788u));
    ASSERT_TRUE(!hns3_is_v2_udp_csum_bug_port(4791u));
    ASSERT_TRUE(!hns3_is_v2_udp_csum_bug_port(6080u));
    ASSERT_TRUE(!hns3_is_v2_udp_csum_bug_port(6082u));
    ASSERT_TRUE(!hns3_is_v2_udp_csum_bug_port(65535u));
}

static void test_sw_udp_checksum_ipv4_ipv6_and_sg(void) {
    /*
     * Real IPv4 UDP packet (src 192.168.1.1:12345 -> dst 192.168.1.2:4789,
     * odd payload "hello", UDP len = 13). Expected RFC 768 checksum = 0xF5BF.
     */
    const uint8_t ipv4_pseudo[12] = {
        192u, 168u, 1u, 1u,
        192u, 168u, 1u, 2u,
        0u, 17u,
        0u, 13u
    };
    uint8_t ipv4_udp[13] = {
        0x30u, 0x39u, /* src port 12345 */
        0x12u, 0xB5u, /* dst port 4789 (VXLAN) */
        0x00u, 0x0Du, /* len 13 */
        0x00u, 0x00u, /* csum placeholder */
        'h', 'e', 'l', 'l', 'o'
    };

    uint32_t sum = hns3_csum_add_bytes(0u, ipv4_pseudo, (uint32_t)sizeof(ipv4_pseudo), HNS3_FALSE);
    sum = hns3_csum_add_bytes(sum, ipv4_udp, (uint32_t)sizeof(ipv4_udp), HNS3_FALSE);
    uint16_t csum_v4 = hns3_csum_fold_udp(sum);
    ASSERT_EQ(csum_v4, 0xF5BFu);

    /* Same IPv4 UDP packet split across odd-length SG fragments: 3 + 5 + 1 + 4 = 13 */
    uint32_t sg_sum = hns3_csum_add_bytes(0u, ipv4_pseudo, 12u, HNS3_FALSE);
    sg_sum = hns3_csum_add_bytes(sg_sum, &ipv4_udp[0], 3u, HNS3_FALSE);
    sg_sum = hns3_csum_add_bytes(sg_sum, &ipv4_udp[3], 5u, HNS3_TRUE);
    sg_sum = hns3_csum_add_bytes(sg_sum, &ipv4_udp[8], 1u, HNS3_FALSE);
    sg_sum = hns3_csum_add_bytes(sg_sum, &ipv4_udp[9], 4u, HNS3_TRUE);
    ASSERT_EQ(hns3_csum_fold_udp(sg_sum), 0xF5BFu);

    /* Write checksum in wire (network big-endian) order and verify RFC 1071 round-trip */
    ipv4_udp[6] = (uint8_t)(csum_v4 >> 8);
    ipv4_udp[7] = (uint8_t)(csum_v4 & 0xFFu);
    uint32_t verify_v4 = hns3_csum_add_bytes(0u, ipv4_pseudo, 12u, HNS3_FALSE);
    verify_v4 = hns3_csum_add_bytes(verify_v4, ipv4_udp, 13u, HNS3_FALSE);
    while ((verify_v4 >> 16) != 0u) {
        verify_v4 = (verify_v4 & 0xFFFFu) + (verify_v4 >> 16);
    }
    ASSERT_EQ(verify_v4, 0xFFFFu);

    /* NDIS TX checksum offload pre-fills udp[6..7] with the 1's-complement
     * pseudo-header sum (without final inversion); folding over UDP bytes alone
     * must produce the exact same final wire checksum 0xF5BF. */
    uint32_t ph_sum = hns3_csum_add_bytes(0u, ipv4_pseudo, 12u, HNS3_FALSE);
    while ((ph_sum >> 16) != 0u) {
        ph_sum = (ph_sum & 0xFFFFu) + (ph_sum >> 16);
    }
    uint8_t ndis_udp[13];
    memcpy(ndis_udp, ipv4_udp, sizeof(ndis_udp));
    ndis_udp[6] = (uint8_t)((ph_sum >> 8) & 0xFFu);
    ndis_udp[7] = (uint8_t)(ph_sum & 0xFFu);
    uint32_t ndis_sum = hns3_csum_add_bytes(0u, ndis_udp, (uint32_t)sizeof(ndis_udp), HNS3_FALSE);
    ASSERT_EQ(hns3_csum_fold_udp(ndis_sum), 0xF5BFu);

    /*
     * Real IPv6 UDP packet (2001:db8::1:54321 -> 2001:db8::2:6081,
     * odd payload 0xAA 0xBB 0xCC, UDP len = 11). Expected checksum = 0x41B4.
     */
    const uint8_t ipv6_pseudo[40] = {
        0x20u, 0x01u, 0x0Du, 0xB8u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0x01u,
        0x20u, 0x01u, 0x0Du, 0xB8u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0x02u,
        0u, 0u, 0u, 11u,
        0u, 0u, 0u, 17u
    };
    uint8_t ipv6_udp[11] = {
        0xD4u, 0x31u, /* src port 54321 */
        0x17u, 0xC1u, /* dst port 6081 (Geneve) */
        0x00u, 0x0Bu, /* len 11 */
        0x00u, 0x00u, /* csum placeholder */
        0xAAu, 0xBBu, 0xCCu
    };

    uint32_t sum6 = hns3_csum_add_bytes(0u, ipv6_pseudo, (uint32_t)sizeof(ipv6_pseudo), HNS3_FALSE);
    sum6 = hns3_csum_add_bytes(sum6, ipv6_udp, (uint32_t)sizeof(ipv6_udp), HNS3_FALSE);
    uint16_t csum_v6 = hns3_csum_fold_udp(sum6);
    ASSERT_EQ(csum_v6, 0x41B4u);

    /* Same IPv6 UDP split across odd-length SG fragments: 1 + 2 + 3 + 5 = 11 */
    uint32_t sg_sum6 = hns3_csum_add_bytes(0u, ipv6_pseudo, 40u, HNS3_FALSE);
    sg_sum6 = hns3_csum_add_bytes(sg_sum6, &ipv6_udp[0], 1u, HNS3_FALSE);
    sg_sum6 = hns3_csum_add_bytes(sg_sum6, &ipv6_udp[1], 2u, HNS3_TRUE);
    sg_sum6 = hns3_csum_add_bytes(sg_sum6, &ipv6_udp[3], 3u, HNS3_TRUE);
    sg_sum6 = hns3_csum_add_bytes(sg_sum6, &ipv6_udp[6], 5u, HNS3_FALSE);
    ASSERT_EQ(hns3_csum_fold_udp(sg_sum6), 0x41B4u);

    /* RFC 1071 verify round-trip for IPv6 UDP */
    ipv6_udp[6] = (uint8_t)(csum_v6 >> 8);
    ipv6_udp[7] = (uint8_t)(csum_v6 & 0xFFu);
    uint32_t verify_v6 = hns3_csum_add_bytes(0u, ipv6_pseudo, 40u, HNS3_FALSE);
    verify_v6 = hns3_csum_add_bytes(verify_v6, ipv6_udp, 11u, HNS3_FALSE);
    while ((verify_v6 >> 16) != 0u) {
        verify_v6 = (verify_v6 & 0xFFFFu) + (verify_v6 >> 16);
    }
    ASSERT_EQ(verify_v6, 0xFFFFu);

    /* Zero checksum result must map to 0xFFFF per RFC 768 */
    ASSERT_EQ(hns3_csum_fold_udp(0xFFFFu), 0xFFFFu);
    ASSERT_EQ(hns3_csum_fold_udp(0x0001FFFEu), 0xFFFFu);
    const uint8_t zero_pkt[4] = { 0x12u, 0x34u, 0xEDu, 0xCBu }; /* 0x1234 + 0xEDCB = 0xFFFF */
    ASSERT_EQ(hns3_csum_fold_udp(hns3_csum_add_bytes(0u, zero_pkt, 4u, HNS3_FALSE)), 0xFFFFu);

    /* NULL/empty buffer leaves sum unchanged */
    ASSERT_EQ(hns3_csum_add_bytes(0x1234u, NULL, 10u, HNS3_FALSE), 0x1234u);
    ASSERT_EQ(hns3_csum_add_bytes(0x1234u, zero_pkt, 0u, HNS3_TRUE), 0x1234u);
}

static uint32_t make_rx_l234(uint8_t l3_id, uint8_t l4_id, uint32_t flags) {
    return (((uint32_t)(l3_id & HNS3_RXD_L3ID_MASK)) << HNS3_RXD_L3ID_SHIFT) |
           (((uint32_t)(l4_id & HNS3_RXD_L4ID_MASK)) << HNS3_RXD_L4ID_SHIFT) |
           flags;
}

static void test_rx_csum_eval(void) {
    hns3_rx_csum_result_t r;
    const uint32_t base_parsed = HNS3_RXD_VLD_MASK | HNS3_RXD_FE_MASK | HNS3_RXD_L3L4P_MASK;

    /* NULL out safe */
    hns3_rx_csum_eval(base_parsed, make_rx_l234(HNS3_RX_L3_IPV4, HNS3_RX_L4_TCP, 0u),
                      0u, HNS3_TRUE, HNS3_TRUE, HNS3_TRUE, NULL);

    /* L3L4P == 0 -> NotChecked */
    hns3_rx_csum_eval(HNS3_RXD_VLD_MASK | HNS3_RXD_FE_MASK,
                      make_rx_l234(HNS3_RX_L3_IPV4, HNS3_RX_L4_TCP, 0u),
                      0u, HNS3_TRUE, HNS3_TRUE, HNS3_TRUE, &r);
    ASSERT_EQ(r.l3_eval, HNS3_CSUM_EVAL_NOT_CHECKED);
    ASSERT_EQ(r.l4_eval, HNS3_CSUM_EVAL_NOT_CHECKED);
    ASSERT_EQ(r.l3_id, HNS3_RX_L3_IPV4);
    ASSERT_EQ(r.l4_id, HNS3_RX_L4_TCP);
    ASSERT_EQ(r.is_frag, HNS3_FALSE);

    /* OL4ID != 0 (tunneled) -> NotChecked */
    hns3_rx_csum_eval(base_parsed,
                      make_rx_l234(HNS3_RX_L3_IPV4, HNS3_RX_L4_UDP, 0u),
                      (1u << HNS3_RXD_OL4ID_SHIFT),
                      HNS3_TRUE, HNS3_TRUE, HNS3_TRUE, &r);
    ASSERT_EQ(r.l3_eval, HNS3_CSUM_EVAL_NOT_CHECKED);
    ASSERT_EQ(r.l4_eval, HNS3_CSUM_EVAL_NOT_CHECKED);

    /* IPv4 + TCP valid */
    hns3_rx_csum_eval(base_parsed,
                      make_rx_l234(HNS3_RX_L3_IPV4, HNS3_RX_L4_TCP, 0u),
                      0u, HNS3_TRUE, HNS3_TRUE, HNS3_TRUE, &r);
    ASSERT_EQ(r.l3_eval, HNS3_CSUM_EVAL_VALID);
    ASSERT_EQ(r.l4_eval, HNS3_CSUM_EVAL_VALID);

    /* IPv4 + TCP invalid L4 */
    hns3_rx_csum_eval(base_parsed,
                      make_rx_l234(HNS3_RX_L3_IPV4, HNS3_RX_L4_TCP, HNS3_RXD_L4E_MASK),
                      0u, HNS3_TRUE, HNS3_TRUE, HNS3_TRUE, &r);
    ASSERT_EQ(r.l3_eval, HNS3_CSUM_EVAL_VALID);
    ASSERT_EQ(r.l4_eval, HNS3_CSUM_EVAL_INVALID);

    /* IPv4 + UDP valid, invalid, and UDP0 */
    hns3_rx_csum_eval(base_parsed,
                      make_rx_l234(HNS3_RX_L3_IPV4, HNS3_RX_L4_UDP, 0u),
                      0u, HNS3_TRUE, HNS3_TRUE, HNS3_TRUE, &r);
    ASSERT_EQ(r.l3_eval, HNS3_CSUM_EVAL_VALID);
    ASSERT_EQ(r.l4_eval, HNS3_CSUM_EVAL_VALID);

    hns3_rx_csum_eval(base_parsed,
                      make_rx_l234(HNS3_RX_L3_IPV4, HNS3_RX_L4_UDP, HNS3_RXD_L4E_MASK),
                      0u, HNS3_TRUE, HNS3_TRUE, HNS3_TRUE, &r);
    ASSERT_EQ(r.l3_eval, HNS3_CSUM_EVAL_VALID);
    ASSERT_EQ(r.l4_eval, HNS3_CSUM_EVAL_INVALID);

    hns3_rx_csum_eval(base_parsed | HNS3_RXD_UDP0_MASK,
                      make_rx_l234(HNS3_RX_L3_IPV4, HNS3_RX_L4_UDP, 0u),
                      0u, HNS3_TRUE, HNS3_TRUE, HNS3_TRUE, &r);
    ASSERT_EQ(r.l3_eval, HNS3_CSUM_EVAL_VALID);
    ASSERT_EQ(r.l4_eval, HNS3_CSUM_EVAL_NOT_CHECKED);

    /* IPv6 + TCP / UDP valid (L3 always NotChecked for IPv6) */
    hns3_rx_csum_eval(base_parsed,
                      make_rx_l234(HNS3_RX_L3_IPV6, HNS3_RX_L4_TCP, 0u),
                      0u, HNS3_TRUE, HNS3_TRUE, HNS3_TRUE, &r);
    ASSERT_EQ(r.l3_eval, HNS3_CSUM_EVAL_NOT_CHECKED);
    ASSERT_EQ(r.l4_eval, HNS3_CSUM_EVAL_VALID);

    /* Fragment: IPv4 L3 valid, L4 NotChecked */
    hns3_rx_csum_eval(base_parsed,
                      make_rx_l234(HNS3_RX_L3_IPV4, HNS3_RX_L4_UDP, HNS3_RXD_FRAG_MASK),
                      0u, HNS3_TRUE, HNS3_TRUE, HNS3_TRUE, &r);
    ASSERT_EQ(r.is_frag, HNS3_TRUE);
    ASSERT_EQ(r.l3_eval, HNS3_CSUM_EVAL_VALID);
    ASSERT_EQ(r.l4_eval, HNS3_CSUM_EVAL_NOT_CHECKED);

    /* L3E blocks L4 valid (L4E=0 -> NotChecked; L4E=1 -> Invalid) */
    hns3_rx_csum_eval(base_parsed,
                      make_rx_l234(HNS3_RX_L3_IPV4, HNS3_RX_L4_TCP, HNS3_RXD_L3E_MASK),
                      0u, HNS3_TRUE, HNS3_TRUE, HNS3_TRUE, &r);
    ASSERT_EQ(r.l3_eval, HNS3_CSUM_EVAL_INVALID);
    ASSERT_EQ(r.l4_eval, HNS3_CSUM_EVAL_NOT_CHECKED);

    hns3_rx_csum_eval(base_parsed,
                      make_rx_l234(HNS3_RX_L3_IPV4, HNS3_RX_L4_TCP,
                                   HNS3_RXD_L3E_MASK | HNS3_RXD_L4E_MASK),
                      0u, HNS3_TRUE, HNS3_TRUE, HNS3_TRUE, &r);
    ASSERT_EQ(r.l3_eval, HNS3_CSUM_EVAL_INVALID);
    ASSERT_EQ(r.l4_eval, HNS3_CSUM_EVAL_INVALID);

    /* OL3E/OL4E also block L4 valid */
    hns3_rx_csum_eval(base_parsed,
                      make_rx_l234(HNS3_RX_L3_IPV6, HNS3_RX_L4_UDP, HNS3_RXD_OL3E_MASK),
                      0u, HNS3_TRUE, HNS3_TRUE, HNS3_TRUE, &r);
    ASSERT_EQ(r.l4_eval, HNS3_CSUM_EVAL_NOT_CHECKED);

    /* Offload disabled gating */
    hns3_rx_csum_eval(base_parsed,
                      make_rx_l234(HNS3_RX_L3_IPV4, HNS3_RX_L4_TCP, 0u),
                      0u, HNS3_FALSE, HNS3_TRUE, HNS3_TRUE, &r);
    ASSERT_EQ(r.l3_eval, HNS3_CSUM_EVAL_NOT_CHECKED);
    ASSERT_EQ(r.l4_eval, HNS3_CSUM_EVAL_VALID);

    hns3_rx_csum_eval(base_parsed,
                      make_rx_l234(HNS3_RX_L3_IPV4, HNS3_RX_L4_TCP, 0u),
                      0u, HNS3_TRUE, HNS3_FALSE, HNS3_TRUE, &r);
    ASSERT_EQ(r.l3_eval, HNS3_CSUM_EVAL_VALID);
    ASSERT_EQ(r.l4_eval, HNS3_CSUM_EVAL_NOT_CHECKED);

    hns3_rx_csum_eval(base_parsed,
                      make_rx_l234(HNS3_RX_L3_IPV4, HNS3_RX_L4_UDP, 0u),
                      0u, HNS3_TRUE, HNS3_TRUE, HNS3_FALSE, &r);
    ASSERT_EQ(r.l3_eval, HNS3_CSUM_EVAL_VALID);
    ASSERT_EQ(r.l4_eval, HNS3_CSUM_EVAL_NOT_CHECKED);

    /* Conservative: IPV4_OPT (4) -> NotChecked */
    hns3_rx_csum_eval(base_parsed,
                      make_rx_l234(HNS3_RX_L3_IPV4_OPT, HNS3_RX_L4_TCP, 0u),
                      0u, HNS3_TRUE, HNS3_TRUE, HNS3_TRUE, &r);
    ASSERT_EQ(r.l3_eval, HNS3_CSUM_EVAL_NOT_CHECKED);
    ASSERT_EQ(r.l4_eval, HNS3_CSUM_EVAL_NOT_CHECKED);
}

static void test_rss_hash_protocol_and_tuples(void) {
    const uint32_t all_4tuple = HNS3_RSS_PROTO_IPV4 | HNS3_RSS_PROTO_IPV6 |
                                HNS3_RSS_PROTO_TCP  | HNS3_RSS_PROTO_UDP;
    const uint32_t all_2tuple = HNS3_RSS_PROTO_IPV4 | HNS3_RSS_PROTO_IPV6;

    /* 4-tuple active */
    ASSERT_EQ(hns3_rx_hash_protocol_type(make_rx_l234(HNS3_RX_L3_IPV4, HNS3_RX_L4_TCP, 0u), all_4tuple),
              HNS3_RSS_PROTO_IPV4 | HNS3_RSS_PROTO_TCP);
    ASSERT_EQ(hns3_rx_hash_protocol_type(make_rx_l234(HNS3_RX_L3_IPV4, HNS3_RX_L4_UDP, 0u), all_4tuple),
              HNS3_RSS_PROTO_IPV4 | HNS3_RSS_PROTO_UDP);
    ASSERT_EQ(hns3_rx_hash_protocol_type(make_rx_l234(HNS3_RX_L3_IPV4_OPT, HNS3_RX_L4_TCP, 0u), all_4tuple),
              HNS3_RSS_PROTO_IPV4 | HNS3_RSS_PROTO_TCP);
    ASSERT_EQ(hns3_rx_hash_protocol_type(make_rx_l234(HNS3_RX_L3_IPV4, 5u /* ICMP */, 0u), all_4tuple),
              HNS3_RSS_PROTO_IPV4);
    ASSERT_EQ(hns3_rx_hash_protocol_type(make_rx_l234(HNS3_RX_L3_IPV4, HNS3_RX_L4_TCP, HNS3_RXD_FRAG_MASK), all_4tuple),
              HNS3_RSS_PROTO_IPV4);

    ASSERT_EQ(hns3_rx_hash_protocol_type(make_rx_l234(HNS3_RX_L3_IPV6, HNS3_RX_L4_TCP, 0u), all_4tuple),
              HNS3_RSS_PROTO_IPV6 | HNS3_RSS_PROTO_TCP);
    ASSERT_EQ(hns3_rx_hash_protocol_type(make_rx_l234(HNS3_RX_L3_IPV6, HNS3_RX_L4_UDP, 0u), all_4tuple),
              HNS3_RSS_PROTO_IPV6 | HNS3_RSS_PROTO_UDP);
    ASSERT_EQ(hns3_rx_hash_protocol_type(make_rx_l234(HNS3_RX_L3_IPV6_EXT, HNS3_RX_L4_UDP, 0u), all_4tuple),
              HNS3_RSS_PROTO_IPV6 | HNS3_RSS_PROTO_UDP);
    ASSERT_EQ(hns3_rx_hash_protocol_type(make_rx_l234(HNS3_RX_L3_IPV6, HNS3_RX_L4_UDP, HNS3_RXD_FRAG_MASK), all_4tuple),
              HNS3_RSS_PROTO_IPV6);

    /* ARP (L3ID=2) -> NONE */
    ASSERT_EQ(hns3_rx_hash_protocol_type(make_rx_l234(2u, 0u, 0u), all_4tuple),
              HNS3_RSS_PROTO_NONE);

    /* 2-tuple active: L4 not requested -> report L3 only */
    ASSERT_EQ(hns3_rx_hash_protocol_type(make_rx_l234(HNS3_RX_L3_IPV4, HNS3_RX_L4_TCP, 0u), all_2tuple),
              HNS3_RSS_PROTO_IPV4);
    ASSERT_EQ(hns3_rx_hash_protocol_type(make_rx_l234(HNS3_RX_L3_IPV6, HNS3_RX_L4_UDP, 0u), all_2tuple),
              HNS3_RSS_PROTO_IPV6);

    /* Selective: IPv4 + TCP only */
    ASSERT_EQ(hns3_rx_hash_protocol_type(make_rx_l234(HNS3_RX_L3_IPV4, HNS3_RX_L4_UDP, 0u),
                                         HNS3_RSS_PROTO_IPV4 | HNS3_RSS_PROTO_TCP),
              HNS3_RSS_PROTO_IPV4);
    ASSERT_EQ(hns3_rx_hash_protocol_type(make_rx_l234(HNS3_RX_L3_IPV6, HNS3_RX_L4_TCP, 0u),
                                         HNS3_RSS_PROTO_IPV4 | HNS3_RSS_PROTO_TCP),
              HNS3_RSS_PROTO_NONE);
    ASSERT_EQ(hns3_rx_hash_protocol_type(make_rx_l234(HNS3_RX_L3_IPV4, HNS3_RX_L4_TCP, 0u),
                                         HNS3_RSS_PROTO_NONE),
              HNS3_RSS_PROTO_NONE);

    /* Tuple builder (0x0D02) */
    hns3_rss_tuples_t t;
    ASSERT_EQ(sizeof(t), 8u);

    hns3_rss_build_tuples(all_4tuple, &t);
    ASSERT_EQ(t.ipv4_tcp_en, 0x0Fu);
    ASSERT_EQ(t.ipv4_udp_en, 0x0Fu);
    ASSERT_EQ(t.ipv4_sctp_en, 0x0Cu);
    ASSERT_EQ(t.ipv4_fragment_en, 0x0Cu);
    ASSERT_EQ(t.ipv6_tcp_en, 0x0Fu);
    ASSERT_EQ(t.ipv6_udp_en, 0x0Fu);
    ASSERT_EQ(t.ipv6_sctp_en, 0x0Cu); /* No port bits on V2 */
    ASSERT_EQ(t.ipv6_fragment_en, 0x0Cu);

    hns3_rss_build_tuples(all_2tuple, &t);
    ASSERT_EQ(t.ipv4_tcp_en, 0x0Cu);
    ASSERT_EQ(t.ipv4_udp_en, 0x0Cu);
    ASSERT_EQ(t.ipv4_sctp_en, 0x0Cu);
    ASSERT_EQ(t.ipv4_fragment_en, 0x0Cu);
    ASSERT_EQ(t.ipv6_tcp_en, 0x0Cu);
    ASSERT_EQ(t.ipv6_udp_en, 0x0Cu);
    ASSERT_EQ(t.ipv6_sctp_en, 0x0Cu);
    ASSERT_EQ(t.ipv6_fragment_en, 0x0Cu);

    hns3_rss_build_tuples(HNS3_RSS_PROTO_IPV4 | HNS3_RSS_PROTO_TCP, &t);
    ASSERT_EQ(t.ipv4_tcp_en, 0x0Fu);
    ASSERT_EQ(t.ipv4_udp_en, 0x0Cu);
    ASSERT_EQ(t.ipv4_sctp_en, 0x0Cu);
    ASSERT_EQ(t.ipv4_fragment_en, 0x0Cu);
    ASSERT_EQ(t.ipv6_tcp_en, 0x00u);
    ASSERT_EQ(t.ipv6_udp_en, 0x00u);
    ASSERT_EQ(t.ipv6_sctp_en, 0x00u);
    ASSERT_EQ(t.ipv6_fragment_en, 0x00u);

    hns3_rss_build_tuples(HNS3_RSS_PROTO_NONE, &t);
    ASSERT_EQ(t.ipv4_tcp_en, 0x00u);
    ASSERT_EQ(t.ipv6_fragment_en, 0x00u);
}

static void test_rx_validate_sg_lengths(void) {
    const uint16_t sg_1bd[1] = { 1514u };
    const uint16_t sg_3bd[3] = { 4096u, 4096u, 822u };
    const uint16_t sg_5bd[5] = { 2048u, 2048u, 2048u, 2048u, 822u };
    const uint16_t sg_zero[3] = { 2048u, 0u, 822u };
    const uint16_t sg_over[2] = { 2049u, 100u };

    /* Valid 1-BD, 3-BD (9014B @ 4096B), and 5-BD (9014B @ 2048B) */
    ASSERT_TRUE(hns3_rx_validate_sg_lengths(sg_1bd, 1u, 1514u, 2048u, 1526u));
    ASSERT_TRUE(hns3_rx_validate_sg_lengths(sg_3bd, 3u, 9014u, 4096u, 9026u));
    ASSERT_TRUE(hns3_rx_validate_sg_lengths(sg_5bd, 5u, 9014u, 2048u, 9026u));

    /* Mismatched sums */
    ASSERT_TRUE(!hns3_rx_validate_sg_lengths(sg_3bd, 3u, 9015u, 4096u, 9026u));
    ASSERT_TRUE(!hns3_rx_validate_sg_lengths(sg_3bd, 3u, 9013u, 4096u, 9026u));

    /* Zero-size BD & oversize BD */
    ASSERT_TRUE(!hns3_rx_validate_sg_lengths(sg_zero, 3u, 2870u, 2048u, 9026u));
    ASSERT_TRUE(!hns3_rx_validate_sg_lengths(sg_over, 2u, 2149u, 2048u, 9026u));

    /* Invalid header/edge args */
    ASSERT_TRUE(!hns3_rx_validate_sg_lengths(NULL, 1u, 64u, 2048u, 1526u));
    ASSERT_TRUE(!hns3_rx_validate_sg_lengths(sg_1bd, 0u, 1514u, 2048u, 1526u));
    ASSERT_TRUE(!hns3_rx_validate_sg_lengths(sg_1bd, 1u, 0u, 2048u, 1526u));
    ASSERT_TRUE(!hns3_rx_validate_sg_lengths(sg_1bd, 1u, 1514u, 2048u, 1500u));
    ASSERT_TRUE(!hns3_rx_validate_sg_lengths(sg_1bd, 1u, 1514u, 0u, 1526u));
}

static void test_tx_tso_encode(void) {
    uint32_t type_word = 0u;
    uint32_t paylen = 0u;
    uint16_t mss_field = 0u;

    /* IPv4 TCP TSO: 14B Eth (7), 20B IPv4 (5), 20B TCP (5), total 64054B -> paylen 64000, MSS 1460 */
    ASSERT_TRUE(hns3_tx_tso_encode(HNS3_TXD_L3T_IPV4, 14u, 20u, 20u, 64054u, 1460u,
                                   &type_word, &paylen, &mss_field));
    /* L3T=2, L4T=1<<2 (4), L3CS=0x10, L4CS=0x20, TSO=0x80 -> low byte 0xB6; L2=7, L3=5, L4=5 */
    ASSERT_EQ(type_word, 0x050507B6u);
    ASSERT_EQ(paylen, 64000u);
    ASSERT_EQ(mss_field, 1460u);

    /* IPv6 TCP TSO: 14B Eth (7), 40B IPv6 (10), 32B TCP (8), total 32854B -> paylen 32768, MSS 1440 */
    ASSERT_TRUE(hns3_tx_tso_encode(HNS3_TXD_L3T_IPV6, 14u, 40u, 32u, 32854u, 1440u,
                                   &type_word, &paylen, &mss_field));
    /* L3T=1, L4T=1<<2 (4), L3CS=0, L4CS=0x20, TSO=0x80 -> low byte 0xA5; L2=7, L3=10(0x0A), L4=8 */
    ASSERT_EQ(type_word, 0x080A07A5u);
    ASSERT_EQ(paylen, 32768u);
    ASSERT_EQ(mss_field, 1440u);

    /* Jumbo MSS boundary (9668) and min MSS boundary (256) */
    ASSERT_TRUE(hns3_tx_tso_encode(HNS3_TXD_L3T_IPV4, 14u, 20u, 20u, 20000u, 9668u,
                                   &type_word, &paylen, &mss_field));
    ASSERT_EQ(mss_field, 9668u);
    ASSERT_TRUE(hns3_tx_tso_encode(HNS3_TXD_L3T_IPV4, 14u, 20u, 20u, 600u, 256u,
                                   &type_word, &paylen, &mss_field));
    ASSERT_EQ(mss_field, 256u);

    /* Reject invalid MSS, header len > 480, zero paylen, invalid L3 type, unaligned lengths */
    ASSERT_TRUE(!hns3_tx_tso_encode(HNS3_TXD_L3T_IPV4, 14u, 20u, 20u, 1000u, 255u,
                                    &type_word, &paylen, &mss_field));
    ASSERT_TRUE(!hns3_tx_tso_encode(HNS3_TXD_L3T_IPV4, 14u, 20u, 20u, 20000u, 9669u,
                                    &type_word, &paylen, &mss_field));
    ASSERT_TRUE(!hns3_tx_tso_encode(HNS3_TXD_L3T_IPV4, 14u, 20u, 20u, 54u, 1460u,
                                    &type_word, &paylen, &mss_field));
    ASSERT_TRUE(!hns3_tx_tso_encode(HNS3_TXD_L3T_IPV6, 14u, 440u, 28u, 2000u, 1440u,
                                    &type_word, &paylen, &mss_field)); /* hdr 482 > 480 */
    ASSERT_TRUE(!hns3_tx_tso_encode(HNS3_TXD_L3T_NONE, 14u, 20u, 20u, 2000u, 1460u,
                                    &type_word, &paylen, &mss_field));
    ASSERT_TRUE(!hns3_tx_tso_encode(HNS3_TXD_L3T_IPV4, 15u, 20u, 20u, 2000u, 1460u,
                                    &type_word, &paylen, &mss_field));
    ASSERT_TRUE(!hns3_tx_tso_encode(HNS3_TXD_L3T_IPV4, 14u, 20u, 64u, 2000u, 1460u,
                                    &type_word, &paylen, &mss_field)); /* TCP hdr > 60 */
    ASSERT_TRUE(!hns3_tx_tso_encode(HNS3_TXD_L3T_IPV6, 14u, 20u, 20u, 2000u, 1440u,
                                    &type_word, &paylen, &mss_field)); /* IPv6 L3 < 40 */
}

static void test_tso_sliding_window_linearize(void) {
    /* <= 8 BDs: never needs linearize if each BD <= 65535 */
    const uint32_t small_8[8] = { 54u, 100u, 100u, 100u, 100u, 100u, 100u, 100u };
    ASSERT_TRUE(!hns3_tso_needs_linearize(small_8, 8u, 54u, 1460u));

    /* Standard 16x4KB page TSO (64KB): easily satisfies 8-BD window */
    uint32_t pages_17[17];
    pages_17[0] = 54u;
    for (int i = 1; i < 17; i++) pages_17[i] = 4096u;
    ASSERT_TRUE(!hns3_tso_needs_linearize(pages_17, 17u, 54u, 1460u));

    /* Violation 1: first 8 BDs sum < hdr_len + mss (54 + 1460 = 1514) */
    const uint32_t bad_first_win[9] = { 54u, 200u, 200u, 200u, 200u, 200u, 200u, 259u, 4096u };
    ASSERT_TRUE(hns3_tso_needs_linearize(bad_first_win, 9u, 54u, 1460u)); /* sum=1513 < 1514 */

    /* Exact boundary pass on first 8 BDs (sum == 1514), and window [1..7] = 1460 >= 1460 */
    const uint32_t exact_first_win[9] = { 54u, 200u, 200u, 200u, 200u, 200u, 200u, 260u, 100u };
    ASSERT_TRUE(!hns3_tso_needs_linearize(exact_first_win, 9u, 54u, 1460u));

    /* Violation 2: middle 7-BD window [2..8] sum = 7*200 = 1400 < 1460 */
    const uint32_t bad_mid_win[10] = { 54u, 4096u, 200u, 200u, 200u, 200u, 200u, 200u, 200u, 4096u };
    ASSERT_TRUE(hns3_tso_needs_linearize(bad_mid_win, 10u, 54u, 1460u));

    /* Trailing 7 BDs exempt from mss minimum (final segment can be short) */
    const uint32_t short_tail[10] = { 54u, 2000u, 2000u, 100u, 100u, 100u, 100u, 100u, 100u, 100u };
    ASSERT_TRUE(!hns3_tso_needs_linearize(short_tail, 10u, 54u, 1460u));

    /* Over 63 BDs or single BD > 65535 must linearize */
    uint32_t over_64[64];
    for (int i = 0; i < 64; i++) over_64[i] = 1024u;
    ASSERT_TRUE(hns3_tso_needs_linearize(over_64, 64u, 54u, 1460u));

    const uint32_t over_bd_size[1] = { 65536u };
    ASSERT_TRUE(hns3_tso_needs_linearize(over_bd_size, 1u, 54u, 1460u));
}

static void test_mdio_phy_helpers(void) {
    ASSERT_EQ(hns3_mdio_ctrl_byte(HNS3_FALSE), 0x0Bu);
    ASSERT_EQ(hns3_mdio_ctrl_byte(HNS3_TRUE), 0x13u);

    ASSERT_TRUE(!hns3_phy_id_valid(0xFFFFu, 0xFFFFu));
    ASSERT_TRUE(!hns3_phy_id_valid(0x0000u, 0x0000u));
    ASSERT_TRUE(hns3_phy_id_valid(0x0141u, 0x0DD1u)); /* Marvell 88E1512 */

    hns3_phy_link_t link;

    /* Link down */
    hns3_phy_resolve_link(HNS3_BMCR_ANENABLE, 0x7949u, 0x01E1u, 0x45E1u, 0x0300u, 0x3800u, &link);
    ASSERT_TRUE(!link.link_up);
    ASSERT_EQ(link.speed_mbps, 0u);

    /* AN enabled but not yet complete -> treat link as down until ANEGCOMPLETE */
    hns3_phy_resolve_link(HNS3_BMCR_ANENABLE | HNS3_BMCR_SPEED100,
                          HNS3_BMSR_LSTATUS,
                          HNS3_ANAR_100FULL, HNS3_ANAR_100FULL,
                          HNS3_GBCR_1000FULL, HNS3_GBSR_1000FULL, &link);
    ASSERT_TRUE(!link.link_up);
    ASSERT_EQ(link.speed_mbps, 0u);

    /* 1000M Full + symmetric pause */
    hns3_phy_resolve_link(HNS3_BMCR_ANENABLE,
                          HNS3_BMSR_LSTATUS | HNS3_BMSR_ANEGCOMPLETE,
                          HNS3_ANAR_100FULL | HNS3_ANAR_PAUSE_CAP,
                          HNS3_ANAR_100FULL | HNS3_ANAR_PAUSE_CAP,
                          HNS3_GBCR_1000FULL,
                          HNS3_GBSR_1000FULL,
                          &link);
    ASSERT_TRUE(link.link_up);
    ASSERT_EQ(link.speed_mbps, 1000u);
    ASSERT_TRUE(link.full_duplex);
    ASSERT_TRUE(link.tx_pause);
    ASSERT_TRUE(link.rx_pause);

    /* 100M Half -> pause must be disabled */
    hns3_phy_resolve_link(HNS3_BMCR_ANENABLE,
                          HNS3_BMSR_LSTATUS | HNS3_BMSR_ANEGCOMPLETE,
                          HNS3_ANAR_100HALF | HNS3_ANAR_PAUSE_CAP,
                          HNS3_ANAR_100HALF | HNS3_ANAR_PAUSE_CAP,
                          0u, 0u, &link);
    ASSERT_TRUE(link.link_up);
    ASSERT_EQ(link.speed_mbps, 100u);
    ASSERT_TRUE(!link.full_duplex);
    ASSERT_TRUE(!link.tx_pause);
    ASSERT_TRUE(!link.rx_pause);

    /* 10M Full + asymmetric RX-only pause (local PAUSE+ASYM, partner ASYM only) */
    hns3_phy_resolve_link(HNS3_BMCR_ANENABLE,
                          HNS3_BMSR_LSTATUS | HNS3_BMSR_ANEGCOMPLETE,
                          HNS3_ANAR_10FULL | HNS3_ANAR_PAUSE_CAP | HNS3_ANAR_PAUSE_ASYM,
                          HNS3_ANAR_10FULL | HNS3_ANAR_PAUSE_ASYM,
                          0u, 0u, &link);
    ASSERT_TRUE(link.link_up);
    ASSERT_EQ(link.speed_mbps, 10u);
    ASSERT_TRUE(link.full_duplex);
    ASSERT_TRUE(!link.tx_pause);
    ASSERT_TRUE(link.rx_pause);

    /* Forced mode (AN disabled): 100M Full */
    hns3_phy_resolve_link(HNS3_BMCR_SPEED100 | HNS3_BMCR_FULLDPLX,
                          HNS3_BMSR_LSTATUS,
                          0u, 0u, 0u, 0u, &link);
    ASSERT_TRUE(link.link_up);
    ASSERT_EQ(link.speed_mbps, 100u);
    ASSERT_TRUE(link.full_duplex);
}

static void test_misc_reset_classify(void) {
    ASSERT_EQ(hns3_misc_reset_classify(0u), HNS3_RESET_NONE);
    ASSERT_EQ(hns3_misc_reset_classify(1u << 6), HNS3_RESET_CORE);
    ASSERT_EQ(hns3_misc_reset_classify(1u << 5), HNS3_RESET_GLOBAL);
    ASSERT_EQ(hns3_misc_reset_classify(1u << 7), HNS3_RESET_IMP);
    /* Priority: IMP > GLOBAL > CORE */
    ASSERT_EQ(hns3_misc_reset_classify((1u << 5) | (1u << 6)), HNS3_RESET_GLOBAL);
    ASSERT_EQ(hns3_misc_reset_classify((1u << 7) | (1u << 5) | (1u << 6)), HNS3_RESET_IMP);
}

static void test_vlan_8021q_helpers(void) {
    uint16_t tci = 0u;
    uint8_t pcp = 0u;
    uint16_t vid = 0u;

    /* TCI bit layout (host LE): PCP[15:13] | DEI[12] | VID[11:0] */
    ASSERT_EQ(hns3_vlan_tci_encode(5u, 0u, 100u), (uint16_t)((5u << 13) | 100u));
    ASSERT_EQ(hns3_vlan_tci_encode(7u, 1u, 4094u), (uint16_t)((7u << 13) | (1u << 12) | 4094u));

    /* TX VLAN + Priority enabled (trunk mode, static_vid = 0) */
    ASSERT_EQ(hns3_tx_vlan_resolve(HNS3_TX_VLAN_FLAG_PRIORITY | HNS3_TX_VLAN_FLAG_VLAN,
                                   3u, 100u, HNS3_TRUE, HNS3_TRUE, 0u, &tci),
              HNS3_TX_VLAN_INSERT);
    ASSERT_EQ(tci, (uint16_t)((3u << 13) | 100u));

    /* TX VLAN only (Priority disabled -> PCP forced 0) */
    ASSERT_EQ(hns3_tx_vlan_resolve(HNS3_TX_VLAN_FLAG_PRIORITY | HNS3_TX_VLAN_FLAG_VLAN,
                                   6u, 200u, HNS3_FALSE, HNS3_TRUE, 0u, &tci),
              HNS3_TX_VLAN_INSERT);
    ASSERT_EQ(tci, 200u);

    /* TX Priority-only 802.1p (VID=0, PCP=4) */
    ASSERT_EQ(hns3_tx_vlan_resolve(HNS3_TX_VLAN_FLAG_PRIORITY,
                                   4u, 999u, HNS3_TRUE, HNS3_TRUE, 0u, &tci),
              HNS3_TX_VLAN_INSERT);
    ASSERT_EQ(tci, (uint16_t)(4u << 13));

    /* TX Priority-only with PCP=0 still inserts 0x0000 tag when flag set */
    ASSERT_EQ(hns3_tx_vlan_resolve(HNS3_TX_VLAN_FLAG_PRIORITY,
                                   0u, 0u, HNS3_TRUE, HNS3_FALSE, 0u, &tci),
              HNS3_TX_VLAN_INSERT);
    ASSERT_EQ(tci, 0u);

    /* TX untagged when flags=0 or VLAN disabled; reserved VID=4095 MUST DROP */
    ASSERT_EQ(hns3_tx_vlan_resolve(0u, 3u, 100u, HNS3_TRUE, HNS3_TRUE, 0u, &tci),
              HNS3_TX_VLAN_NONE);
    ASSERT_EQ(hns3_tx_vlan_resolve(HNS3_TX_VLAN_FLAG_VLAN, 3u, 100u, HNS3_TRUE, HNS3_FALSE, 0u, &tci),
              HNS3_TX_VLAN_NONE);
    ASSERT_EQ(hns3_tx_vlan_resolve(HNS3_TX_VLAN_FLAG_VLAN, 0u, 4095u, HNS3_TRUE, HNS3_TRUE, 0u, &tci),
              HNS3_TX_VLAN_DROP);

    /* TX Static VlanID mode (1..4094): stamps static_vid even when TxTagging == 0,
     * combines PCP when PriorityRequired is set, and honors per-packet VLAN override */
    ASSERT_EQ(hns3_tx_vlan_resolve(0u, 0u, 0u, HNS3_TRUE, HNS3_TRUE, 100u, &tci),
              HNS3_TX_VLAN_INSERT);
    ASSERT_EQ(tci, 100u);
    ASSERT_EQ(hns3_tx_vlan_resolve(HNS3_TX_VLAN_FLAG_PRIORITY, 5u, 0u, HNS3_TRUE, HNS3_TRUE, 100u, &tci),
              HNS3_TX_VLAN_INSERT);
    ASSERT_EQ(tci, (uint16_t)((5u << 13) | 100u));
    ASSERT_EQ(hns3_tx_vlan_resolve(HNS3_TX_VLAN_FLAG_VLAN, 0u, 200u, HNS3_TRUE, HNS3_TRUE, 100u, &tci),
              HNS3_TX_VLAN_INSERT);
    ASSERT_EQ(tci, 200u);
    ASSERT_EQ(hns3_tx_vlan_resolve(0u, 0u, 0u, HNS3_TRUE, HNS3_FALSE, 100u, &tci),
              HNS3_TX_VLAN_NONE);

    /* RX VLAN filter: Priority-only mode (*PriorityVLANTag=1) drops foreign VID!=0,
     * accepts untagged and true 802.1p (VID=0, PCP!=0) */
    uint8_t out_pcp = 0u;
    uint16_t out_vid = 0u;
    ASSERT_TRUE(!hns3_rx_vlan_filter(HNS3_TRUE, 3u, 100u, HNS3_TRUE, HNS3_FALSE, 0u, HNS3_FALSE, &out_pcp, &out_vid));
    ASSERT_TRUE(hns3_rx_vlan_filter(HNS3_TRUE, 3u, 0u, HNS3_TRUE, HNS3_FALSE, 0u, HNS3_FALSE, &out_pcp, &out_vid));
    ASSERT_EQ(out_pcp, 3u); ASSERT_EQ(out_vid, 0u);
    ASSERT_TRUE(hns3_rx_vlan_filter(HNS3_FALSE, 0u, 0u, HNS3_TRUE, HNS3_FALSE, 0u, HNS3_FALSE, &out_pcp, &out_vid));
    ASSERT_EQ(out_pcp, 0u); ASSERT_EQ(out_vid, 0u);

    /* RX VLAN filter: Trunk mode (static_vid=0, vlan_en=1) passes all VIDs intact */
    ASSERT_TRUE(hns3_rx_vlan_filter(HNS3_TRUE, 4u, 300u, HNS3_TRUE, HNS3_TRUE, 0u, HNS3_FALSE, &out_pcp, &out_vid));
    ASSERT_EQ(out_pcp, 4u); ASSERT_EQ(out_vid, 300u);

    /* RX VLAN filter: Static VlanID=100 drops untagged & wrong VID, clears VID->0 for VID=100 */
    ASSERT_TRUE(!hns3_rx_vlan_filter(HNS3_FALSE, 0u, 0u, HNS3_TRUE, HNS3_TRUE, 100u, HNS3_FALSE, &out_pcp, &out_vid));
    ASSERT_TRUE(!hns3_rx_vlan_filter(HNS3_TRUE, 2u, 200u, HNS3_TRUE, HNS3_TRUE, 100u, HNS3_FALSE, &out_pcp, &out_vid));
    ASSERT_TRUE(hns3_rx_vlan_filter(HNS3_TRUE, 5u, 100u, HNS3_TRUE, HNS3_TRUE, 100u, HNS3_FALSE, &out_pcp, &out_vid));
    ASSERT_EQ(out_pcp, 5u); ASSERT_EQ(out_vid, 0u);
    /* Promiscuous capture in Static VlanID mode still passes foreign VID intact */
    ASSERT_TRUE(hns3_rx_vlan_filter(HNS3_TRUE, 2u, 200u, HNS3_TRUE, HNS3_TRUE, 100u, HNS3_TRUE, &out_pcp, &out_vid));
    ASSERT_EQ(out_pcp, 2u); ASSERT_EQ(out_vid, 200u);

    /* RX decode: STRP_TAGP == 0 -> untagged */
    ASSERT_TRUE(!hns3_rx_vlan_decode(0u, 0x2064u, 0x40C80000u, &pcp, &vid));
    ASSERT_EQ(pcp, 0u);
    ASSERT_EQ(vid, 0u);

    /* RX decode: STRP_TAGP == 2 (INNER/single) -> reads rx_vlan_tag */
    ASSERT_TRUE(hns3_rx_vlan_decode(HNS3_RXD_STRP_INNER << HNS3_RXD_STRP_TAGP_SHIFT,
                                    hns3_vlan_tci_encode(5u, 0u, 100u),
                                    0xFFFF0000u, &pcp, &vid));
    ASSERT_EQ(pcp, 5u);
    ASSERT_EQ(vid, 100u);

    /* RX decode: STRP_TAGP == 1 (OUTER) -> reads upper 16 bits of ol_info */
    ASSERT_TRUE(hns3_rx_vlan_decode(HNS3_RXD_STRP_OUTER << HNS3_RXD_STRP_TAGP_SHIFT,
                                    0x1234u,
                                    ((uint32_t)hns3_vlan_tci_encode(2u, 1u, 4094u) << 16) | 0x00AAu,
                                    &pcp, &vid));
    ASSERT_EQ(pcp, 2u);
    ASSERT_EQ(vid, 4094u);

    /* RX decode: STRP_TAGP == 3 (BOTH) -> reads outer tag from ol_info */
    ASSERT_TRUE(hns3_rx_vlan_decode(HNS3_RXD_STRP_BOTH << HNS3_RXD_STRP_TAGP_SHIFT,
                                    hns3_vlan_tci_encode(1u, 0u, 10u),
                                    ((uint32_t)hns3_vlan_tci_encode(6u, 0u, 20u) << 16),
                                    &pcp, &vid));
    ASSERT_EQ(pcp, 6u);
    ASSERT_EQ(vid, 20u);

    /* RX decode: Priority-only frame (VID=0, PCP=3) MUST return HNS3_TRUE */
    ASSERT_TRUE(hns3_rx_vlan_decode(HNS3_RXD_STRP_INNER << HNS3_RXD_STRP_TAGP_SHIFT,
                                    hns3_vlan_tci_encode(3u, 0u, 0u),
                                    0u, &pcp, &vid));
    ASSERT_EQ(pcp, 3u);
    ASSERT_EQ(vid, 0u);

    /* PF VLAN filter bitmap position (0x1101) */
    uint8_t off = 0u, bidx = 0u, mask = 0u;
    ASSERT_TRUE(hns3_vlan_pf_filter_pos(0u, &off, &bidx, &mask));
    ASSERT_EQ(off, 0u); ASSERT_EQ(bidx, 0u); ASSERT_EQ(mask, 0x01u);

    ASSERT_TRUE(hns3_vlan_pf_filter_pos(160u, &off, &bidx, &mask));
    ASSERT_EQ(off, 1u); ASSERT_EQ(bidx, 0u); ASSERT_EQ(mask, 0x01u);

    ASSERT_TRUE(hns3_vlan_pf_filter_pos(4094u, &off, &bidx, &mask));
    ASSERT_EQ(off, 25u); ASSERT_EQ(bidx, 11u); ASSERT_EQ(mask, (uint8_t)(1u << 6));

    ASSERT_TRUE(!hns3_vlan_pf_filter_pos(4096u, &off, &bidx, &mask));
}

static void test_rx_gro_decode(void) {
    hns3_rx_gro_info_t g;

    /* Normal non-GRO packet */
    hns3_rx_gro_decode(0x00000003u, 0x00000020u, &g);
    ASSERT_TRUE(!g.is_gro);
    ASSERT_EQ(g.gro_size, 0u);
    ASSERT_EQ(g.gro_count, 0u);

    /* Single-segment GRO metadata (gro_count == 1) -> not coalesced */
    hns3_rx_gro_decode((1460u << HNS3_RXD_GRO_SIZE_SHIFT) | 3u,
                       (1u << HNS3_RXD_GRO_COUNT_SHIFT), &g);
    ASSERT_TRUE(!g.is_gro);
    ASSERT_EQ(g.gro_size, 1460u);
    ASSERT_EQ(g.gro_count, 1u);

    /* Coalesced 16-segment IPv4 TCP packet (MSS=1460, normal incrementing IP-ID) */
    hns3_rx_gro_decode((1460u << HNS3_RXD_GRO_SIZE_SHIFT) | 3u,
                       (16u << HNS3_RXD_GRO_COUNT_SHIFT), &g);
    ASSERT_TRUE(g.is_gro);
    ASSERT_EQ(g.gro_size, 1460u);
    ASSERT_EQ(g.gro_count, 16u);
    ASSERT_TRUE(!g.is_fixid);
    ASSERT_TRUE(!g.is_ecn);

    /* Coalesced 44-segment max 64KB with FIXID + ECN bits */
    hns3_rx_gro_decode((1448u << HNS3_RXD_GRO_SIZE_SHIFT) | 3u,
                       (44u << HNS3_RXD_GRO_COUNT_SHIFT) |
                           HNS3_RXD_GRO_FIXID_BIT | HNS3_RXD_GRO_ECN_BIT,
                       &g);
    ASSERT_TRUE(g.is_gro);
    ASSERT_EQ(g.gro_size, 1448u);
    ASSERT_EQ(g.gro_count, 44u);
    ASSERT_TRUE(g.is_fixid);
    ASSERT_TRUE(g.is_ecn);
}

static void test_special_opcode_and_mac_stats_unpack(void) {
    hns3_cmd_desc_t descs[22];
    uint64_t accum[HNS3_MAC_STATS_MAX_V1];
    uint16_t err_idx = 0xFFFFu;

    memset(descs, 0, sizeof(descs));
    memset(accum, 0, sizeof(accum));

    descs[0].opcode = 0x0034u;
    descs[0].flags = 0x0019u;
    descs[0].ret = 0u;
    /* desc[0] holds 3 u64s in data[0..5] */
    descs[0].data[0] = 10u; /* idx 0: mac_tx_mac_pause_num */
    descs[0].data[1] = 0u;
    descs[0].data[2] = 20u; /* idx 1: mac_rx_mac_pause_num */
    descs[0].data[3] = 0u;
    descs[0].data[4] = 0u;  /* idx 2: rsv0 */
    descs[0].data[5] = 0u;

    /* Put non-zero data in desc[1].ret position (bytes 4..5 of raw payload) to verify
     * special-opcode check does NOT false-fail on stat payload bytes! */
    uint64_t d1[4] = { 0x0000123400000005ULL, 6ULL, 7ULL, 8ULL };
    memcpy(&descs[1], d1, sizeof(d1));

    /* Last descriptor (desc[21]) holds indices 83..86 */
    uint64_t d21[4] = { 830ULL, 840ULL, 850ULL, 860ULL };
    memcpy(&descs[21], d21, sizeof(d21));

    ASSERT_TRUE(hns3_csq_is_special_opcode(0x0034u));
    ASSERT_TRUE(hns3_csq_is_special_opcode(0x0032u));
    ASSERT_TRUE(!hns3_csq_is_special_opcode(0x7100u));
    ASSERT_EQ(hns3_csq_check_retval(descs, 22u, HNS3_FALSE, &err_idx), 0u);

    /* Non-zero desc[0].ret must still be reported as an error */
    descs[0].ret = 2u;
    ASSERT_EQ(hns3_csq_check_retval(descs, 22u, HNS3_FALSE, &err_idx), 2u);
    ASSERT_EQ(err_idx, 0u);
    descs[0].ret = 0u;

    /* Accumulate twice to verify clear-on-read cumulative semantics */
    ASSERT_EQ(hns3_mac_stats_unpack_accumulate(descs, 22u, accum, HNS3_MAC_STATS_MAX_V1), 87u);
    ASSERT_EQ(hns3_mac_stats_unpack_accumulate(descs, 22u, accum, HNS3_MAC_STATS_MAX_V1), 87u);
    ASSERT_EQ(accum[0], 20ULL);
    ASSERT_EQ(accum[1], 40ULL);
    ASSERT_EQ(accum[3], 2ULL * 0x0000123400000005ULL);
    ASSERT_EQ(accum[4], 12ULL);
    ASSERT_EQ(accum[83], 1660ULL);
    ASSERT_EQ(accum[86], 1720ULL);
}

static void test_inf_tuning_helpers(void) {
    /* MAC address unicast validation */
    const uint8_t valid_mac[6] = { 0x02u, 0x11u, 0x22u, 0x33u, 0x44u, 0x55u };
    const uint8_t zero_mac[6]  = { 0u, 0u, 0u, 0u, 0u, 0u };
    const uint8_t mc_mac[6]    = { 0x01u, 0x00u, 0x5Eu, 0x00u, 0x00u, 0x01u };
    const uint8_t bc_mac[6]    = { 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu };
    ASSERT_TRUE(hns3_mac_addr_is_valid_unicast(valid_mac));
    ASSERT_TRUE(!hns3_mac_addr_is_valid_unicast(zero_mac));
    ASSERT_TRUE(!hns3_mac_addr_is_valid_unicast(mc_mac));
    ASSERT_TRUE(!hns3_mac_addr_is_valid_unicast(bc_mac));

    /* Flow control decode + IEEE 802.3 ANAR pause mapping */
    hns3_bool_t tx_en = HNS3_FALSE, rx_en = HNS3_FALSE;
    hns3_flow_control_decode(HNS3_FLOW_CTRL_DISABLED, &tx_en, &rx_en);
    ASSERT_TRUE(!tx_en && !rx_en);
    ASSERT_EQ(hns3_phy_anar_pause_bits(tx_en, rx_en), 0x0000u);

    hns3_flow_control_decode(HNS3_FLOW_CTRL_TX_ONLY, &tx_en, &rx_en);
    ASSERT_TRUE(tx_en && !rx_en);
    ASSERT_EQ(hns3_phy_anar_pause_bits(tx_en, rx_en), HNS3_ANAR_PAUSE_ASYM);

    hns3_flow_control_decode(HNS3_FLOW_CTRL_RX_ONLY, &tx_en, &rx_en);
    ASSERT_TRUE(!tx_en && rx_en);
    ASSERT_EQ(hns3_phy_anar_pause_bits(tx_en, rx_en), HNS3_ANAR_PAUSE_CAP | HNS3_ANAR_PAUSE_ASYM);

    hns3_flow_control_decode(HNS3_FLOW_CTRL_RX_TX, &tx_en, &rx_en);
    ASSERT_TRUE(tx_en && rx_en);
    ASSERT_EQ(hns3_phy_anar_pause_bits(tx_en, rx_en), HNS3_ANAR_PAUSE_CAP);

    /* Interrupt moderation v2 GL register mapping (2us units) */
    ASSERT_EQ(hns3_int_gl_reg_val_v2(HNS3_FALSE, HNS3_ITR_HIGH), 0u);
    ASSERT_EQ(hns3_int_gl_reg_val_v2(HNS3_TRUE, HNS3_ITR_OFF), 0u);
    ASSERT_EQ(hns3_int_gl_reg_val_v2(HNS3_TRUE, HNS3_ITR_MINIMAL), 0x0Au);
    ASSERT_EQ(hns3_int_gl_reg_val_v2(HNS3_TRUE, HNS3_ITR_LOW), 0x19u);
    ASSERT_EQ(hns3_int_gl_reg_val_v2(HNS3_TRUE, HNS3_ITR_MEDIUM), 0x32u);
    ASSERT_EQ(hns3_int_gl_reg_val_v2(HNS3_TRUE, HNS3_ITR_HIGH), 0x3Eu);
    ASSERT_EQ(hns3_int_gl_reg_val_v2(HNS3_TRUE, HNS3_ITR_EXTREME), 0x7Du);

    /* *SpeedDuplex resolution on Fiber (0x0003 = 1G|10G) */
    hns3_speed_duplex_plan_t sp;
    hns3_speed_duplex_resolve(HNS3_SPEED_DUPLEX_1G_FULL, HNS3_MEDIA_FIBER, 0x0003u, 1u, &sp);
    ASSERT_TRUE(sp.valid && sp.forced && !sp.autoneg && sp.full_duplex);
    ASSERT_EQ(sp.speed_mbps, 1000u);
    ASSERT_EQ(sp.fw_speed, 0u);

    hns3_speed_duplex_resolve(HNS3_SPEED_DUPLEX_100M_FULL, HNS3_MEDIA_FIBER, 0x0003u, 1u, &sp);
    ASSERT_TRUE(!sp.valid);
    ASSERT_EQ(sp.speed_mbps, 10000u);

    /* *SpeedDuplex on Copper (0x00C1 = 10M|100M|1G) */
    hns3_phy_reg_plan_t phy;
    /* 1G Full -> restricted autoneg (ANAR clears 10/100, GBCR sets 1000FULL) */
    hns3_phy_build_speed_regs(0x1140u, 0x0DE1u, 0x0300u,
                              HNS3_SPEED_DUPLEX_1G_FULL, 0x00C1u,
                              HNS3_TRUE, HNS3_FALSE, &phy);
    ASSERT_EQ(phy.anar, 0x0801u);
    ASSERT_EQ(phy.gbcr, 0x0200u);
    ASSERT_TRUE(phy.write_anar && phy.write_gbcr);
    ASSERT_TRUE((phy.bmcr & (HNS3_BMCR_ANENABLE | HNS3_BMCR_ANRESTART)) ==
                (HNS3_BMCR_ANENABLE | HNS3_BMCR_ANRESTART));

    /* Forced 100M Half -> AN disabled, SPEED100 set, FULLDPLX clear */
    hns3_phy_build_speed_regs(0x1140u, 0x0DE1u, 0x0200u,
                              HNS3_SPEED_DUPLEX_100M_HALF, 0x00C1u,
                              HNS3_TRUE, HNS3_TRUE, &phy);
    ASSERT_EQ(phy.bmcr, HNS3_BMCR_SPEED100);
    ASSERT_TRUE(!phy.write_anar && !phy.write_gbcr);

    /* Unsupported 10G on 1G copper -> falls back to full Auto */
    hns3_phy_build_speed_regs(0x2100u, 0x0001u, 0x0000u,
                              HNS3_SPEED_DUPLEX_10G_FULL, 0x00C1u,
                              HNS3_TRUE, HNS3_TRUE, &phy);
    ASSERT_EQ(phy.anar, 0x05E1u);
    ASSERT_EQ(phy.gbcr, 0x0200u);
    ASSERT_TRUE((phy.bmcr & (HNS3_BMCR_ANENABLE | HNS3_BMCR_ANRESTART)) ==
                (HNS3_BMCR_ANENABLE | HNS3_BMCR_ANRESTART));
}

static void test_sfp_eeprom_unpack_and_sff8472_parse(void) {
    hns3_cmd_desc_t descs[HNS3_SFP_CMD_DESC_NUM];
    uint8_t chunk[HNS3_SFP_MAX_CHUNK_LEN];
    uint8_t eeprom[512];
    hns3_sfp_parsed_t info;

    ASSERT_EQ(hns3_sfp_eeprom_expected_len(0x03u), 512u);
    ASSERT_EQ(hns3_sfp_eeprom_expected_len(0x11u), 640u);
    ASSERT_EQ(hns3_sfp_eeprom_expected_len(0x00u), 256u);

    /* Verify 6-descriptor 140-byte chunk unpack */
    memset(descs, 0, sizeof(descs));
    for (uint16_t i = 0u; i < HNS3_SFP_BD0_DATA_LEN; i++) {
        ((uint8_t *)descs[0].data)[4u + i] = (uint8_t)(i + 1u);
    }
    for (uint16_t d = 1u; d < HNS3_SFP_CMD_DESC_NUM; d++) {
        for (uint16_t j = 0u; j < HNS3_SFP_BDX_DATA_LEN; j++) {
            ((uint8_t *)descs[d].data)[j] = (uint8_t)(20u + (d - 1u) * 24u + j + 1u);
        }
    }
    memset(chunk, 0, sizeof(chunk));
    ASSERT_EQ(hns3_sfp_eeprom_unpack_chunk(descs, chunk, sizeof(chunk), 140u), 140u);
    for (uint16_t i = 0u; i < 140u; i++) {
        ASSERT_EQ(chunk[i], (uint8_t)(i + 1u));
    }

    /* Build synthetic SFF-8472 25G SFP28 AOC EEPROM with negative temp (-10.5C) */
    memset(eeprom, ' ', sizeof(eeprom));
    eeprom[0] = 0x03u;  /* SFP/SFP+/SFP28 */
    eeprom[2] = 0x07u;  /* LC */
    eeprom[8] = 0x00u;  /* Optical (not copper cable) */
    eeprom[12] = 0xFFu; /* >25.4G -> use byte 66 * 250 Mbps */
    eeprom[66] = 103u;  /* 25750 Mbps */
    memcpy(&eeprom[20], "ACME-OPTICS     ", 16u);
    eeprom[37] = 0x00u; eeprom[38] = 0x1Bu; eeprom[39] = 0x21u;
    memcpy(&eeprom[40], "SFP28-AOC-3M    ", 16u);
    memcpy(&eeprom[56], "A1  ", 4u);
    eeprom[60] = 0x03u; eeprom[61] = 0x52u; /* 850 nm */
    memcpy(&eeprom[68], "SN12345678      ", 16u);
    memcpy(&eeprom[84], "260115  ", 8u);
    eeprom[92] = 0x60u; /* DDM implemented + internally calibrated */
    eeprom[94] = 0x05u; /* SFF-8472 rev 11.0 */

    /* A2h+96: -10.5 C = -2688 (0xF580); Vcc = 3.3000V (33000 = 0x80E8);
     * Bias = 6.000 mA (3000 = 0x0BB8); TX = 500.0 uW (5000 = 0x1388);
     * RX = 400.0 uW (4000 = 0x0FA0) */
    eeprom[256u + 96u] = 0xF5u; eeprom[256u + 97u] = 0x80u;
    eeprom[256u + 98u] = 0x80u; eeprom[256u + 99u] = 0xE8u;
    eeprom[256u + 100u] = 0x0Bu; eeprom[256u + 101u] = 0xB8u;
    eeprom[256u + 102u] = 0x13u; eeprom[256u + 103u] = 0x88u;
    eeprom[256u + 104u] = 0x0Fu; eeprom[256u + 105u] = 0xA0u;
    eeprom[256u + 110u] = 0x02u; /* RX_LOS */
    eeprom[256u + 112u] = 0x00u; eeprom[256u + 113u] = 0x01u;
    eeprom[256u + 116u] = 0x00u; eeprom[256u + 117u] = 0x02u;

    ASSERT_TRUE(hns3_sfp_parse_sff8472(eeprom, sizeof(eeprom), &info));
    ASSERT_EQ(info.identifier, 0x03u);
    ASSERT_EQ(info.connector, 0x07u);
    ASSERT_EQ(info.nominal_bitrate_mbps, 25750u);
    ASSERT_EQ(info.wavelength_nm, 850u);
    ASSERT_EQ(strcmp(info.vendor_name, "ACME-OPTICS"), 0);
    ASSERT_EQ(strcmp(info.part_number, "SFP28-AOC-3M"), 0);
    ASSERT_EQ(strcmp(info.vendor_rev, "A1"), 0);
    ASSERT_EQ(strcmp(info.serial_number, "SN12345678"), 0);
    ASSERT_EQ(strcmp(info.date_code, "260115"), 0);
    ASSERT_TRUE(info.ddm_valid && !info.ddm_ext_cal);
    ASSERT_EQ((uint32_t)info.temp_millic, (uint32_t)(-10500));
    ASSERT_EQ(info.vcc_uv, 3300000u);
    ASSERT_EQ(info.tx_bias_ua, 6000u);
    ASSERT_EQ(info.tx_power_01uw, 5000u);
    ASSERT_EQ(info.rx_power_01uw, 4000u);
    ASSERT_EQ(info.status_ctrl, 0x02u);
    ASSERT_EQ(info.alarm_flags, 0x0001u);
    ASSERT_EQ(info.warning_flags, 0x0002u);

    /* Address-change-required bit (0x04) must disable A2h DDM decoding */
    eeprom[92] = 0x64u;
    ASSERT_TRUE(hns3_sfp_parse_sff8472(eeprom, sizeof(eeprom), &info));
    ASSERT_TRUE(!info.ddm_valid);

    /* Externally calibrated only (0x50: DDM+ExtCal, no IntCal) must not apply internal scale */
    eeprom[92] = 0x50u;
    ASSERT_TRUE(hns3_sfp_parse_sff8472(eeprom, sizeof(eeprom), &info));
    ASSERT_TRUE(!info.ddm_valid && info.ddm_ext_cal);

    /* Modular CSQ slot completion check across wrap-around with concurrent submitter */
    ASSERT_TRUE(!hns3_csq_slot_completed(1020u, 6u, 1020u, 2u, 1024u));
    ASSERT_TRUE(!hns3_csq_slot_completed(1020u, 6u, 1u, 5u, 1024u));
    ASSERT_TRUE(hns3_csq_slot_completed(1020u, 6u, 2u, 2u, 1024u));
    ASSERT_TRUE(hns3_csq_slot_completed(1020u, 6u, 2u, 5u, 1024u));
    ASSERT_TRUE(hns3_csq_slot_completed(1020u, 6u, 5u, 5u, 1024u));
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
    RUN_TEST(test_mtu_to_mps_and_jumbo_pkt_buf);
    RUN_TEST(test_mc_bitmap);
    RUN_TEST(test_tx_csum_encode);
    RUN_TEST(test_v2_udp_csum_bug_ports);
    RUN_TEST(test_sw_udp_checksum_ipv4_ipv6_and_sg);
    RUN_TEST(test_rx_csum_eval);
    RUN_TEST(test_rss_hash_protocol_and_tuples);
    RUN_TEST(test_rx_validate_sg_lengths);
    RUN_TEST(test_tx_tso_encode);
    RUN_TEST(test_tso_sliding_window_linearize);
    RUN_TEST(test_mdio_phy_helpers);
    RUN_TEST(test_misc_reset_classify);
    RUN_TEST(test_vlan_8021q_helpers);
    RUN_TEST(test_rx_gro_decode);
    RUN_TEST(test_special_opcode_and_mac_stats_unpack);
    RUN_TEST(test_inf_tuning_helpers);
    RUN_TEST(test_sfp_eeprom_unpack_and_sff8472_parse);

    TEST_SUMMARY();
    return tf_tests_failed == 0 ? 0 : 1;
}
