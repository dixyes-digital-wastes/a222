#ifndef HNS3_PROTO_H
#define HNS3_PROTO_H

#ifdef _KERNEL_MODE
/* WDK kernel mode provides fixed-width types and Rtl* memory helpers via <ntddk.h>;
 * avoid MSVC user-mode <stdint.h>/<stdbool.h> which pull in vcruntime.h and conflict with km/crt/crtdefs.h. */
typedef UINT8   uint8_t;
typedef UINT16  uint16_t;
typedef UINT32  uint32_t;
typedef UINT64  uint64_t;
typedef INT16   int16_t;
typedef INT32   int32_t;
typedef BOOLEAN hns3_bool_t;
#define HNS3_TRUE  ((hns3_bool_t)1)
#define HNS3_FALSE ((hns3_bool_t)0)
#define HNS3_MEMCPY(dst, src, len) RtlCopyMemory((dst), (src), (len))
#define HNS3_MEMZERO(dst, len)     RtlZeroMemory((dst), (len))
#else
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
typedef bool hns3_bool_t;
#define HNS3_TRUE  true
#define HNS3_FALSE false
#define HNS3_MEMCPY(dst, src, len) memcpy((dst), (src), (len))
#define HNS3_MEMZERO(dst, len)     memset((dst), 0, (len))
#endif

#if defined(__cplusplus)
#define HNS3_STATIC_ASSERT(cond, msg) static_assert((cond), msg)
#elif defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
#define HNS3_STATIC_ASSERT(cond, msg) _Static_assert((cond), msg)
#else
#define HNS3_STATIC_ASSERT_JOIN2(a, b) a##b
#define HNS3_STATIC_ASSERT_JOIN(a, b) HNS3_STATIC_ASSERT_JOIN2(a, b)
#define HNS3_STATIC_ASSERT(cond, msg) \
    typedef char HNS3_STATIC_ASSERT_JOIN(hns3_static_assert_line_, __LINE__)[(cond) ? 1 : -1]
#endif

#define HNS3_CMQ_DESC_NUM 1024u
#define HNS3_CMD_FLAG_NEXT (1u << 2)

#define HNS3_MAC_SPEED_1G_BIT          (1u << 0)
#define HNS3_MAC_SPEED_10G_BIT         (1u << 1)
#define HNS3_MAC_SPEED_25G_BIT         (1u << 2)
#define HNS3_MAC_SPEED_50G_R2_BIT      (1u << 3)
#define HNS3_MAC_SPEED_100G_R4_BIT     (1u << 4)
#define HNS3_MAC_SPEED_40G_BIT         (1u << 5)
#define HNS3_MAC_SPEED_100M_BIT        (1u << 6)
#define HNS3_MAC_SPEED_10M_BIT         (1u << 7)
#define HNS3_MAC_SPEED_200G_R4_EXT_BIT (1u << 8)
#define HNS3_MAC_SPEED_50G_R1_BIT      (1u << 9)
#define HNS3_MAC_SPEED_100G_R2_BIT     (1u << 10)
#define HNS3_MAC_SPEED_200G_R4_BIT     (1u << 11)

#pragma pack(push, 1)

typedef struct hns3_cmd_desc {
    uint16_t opcode;
    uint16_t flags;
    uint16_t ret;
    uint16_t reserved;
    uint32_t data[6];
} hns3_cmd_desc_t;

typedef struct hns3_cfg_param_raw {
    uint8_t vmdq_vport_num;
    uint8_t tc_count;
    uint16_t tqp_desc_num;
    uint8_t phy_address;
    uint8_t media_type;
    uint16_t rx_buf_size;
    uint8_t mac_addr[6];
    uint8_t default_speed;
    uint8_t vf_rss_size_max;
    uint32_t numa_node_map;
    uint8_t speed_ability;
    uint8_t vlan_and_ext_speed;
    uint16_t umv_space;
    uint16_t pf_rss_and_tx_spare;
    uint16_t reserved1;
    uint32_t reserved2;
} hns3_cfg_param_raw_t;

#pragma pack(pop)

HNS3_STATIC_ASSERT(sizeof(hns3_cmd_desc_t) == 32, "hns3_cmd_desc_t must be 32 bytes");
HNS3_STATIC_ASSERT(sizeof(hns3_cfg_param_raw_t) == 32, "hns3_cfg_param_raw_t must be 32 bytes");

typedef struct hns3_parsed_cfg {
    uint8_t mac_addr[6];
    uint32_t numa_node_map;
    uint32_t vf_rss_size_max;
    uint32_t pf_rss_size_max;
    uint32_t tx_spare_buf_size;
    uint16_t tqp_desc_num;
    uint16_t rx_buf_size;
    uint16_t umv_space;
    uint16_t speed_ability;
    uint8_t tc_count;
    uint8_t phy_address;
    uint8_t default_speed;
    uint8_t media_type;
    uint8_t vlan_filtering_cap;
} hns3_parsed_cfg_t;

static inline uint16_t hns3_csq_next_index(
    uint16_t cur,
    uint16_t count,
    uint16_t ring_size
) {
    if (ring_size == 0u) {
        return 0u;
    }
    return (uint16_t)(((uint32_t)cur + (uint32_t)count) % (uint32_t)ring_size);
}

static inline hns3_bool_t hns3_csq_copy_in(
    hns3_cmd_desc_t *ring,
    uint16_t ring_size,
    uint16_t start,
    const hns3_cmd_desc_t *src,
    uint16_t count,
    uint16_t *new_ntu
) {
    if (ring == NULL || src == NULL || new_ntu == NULL ||
        ring_size == 0u || start >= ring_size ||
        count == 0u || count > ring_size) {
        return HNS3_FALSE;
    }

    uint32_t tail_space = (uint32_t)ring_size - (uint32_t)start;
    if ((uint32_t)count <= tail_space) {
        HNS3_MEMCPY(&ring[start], src, (size_t)count * sizeof(hns3_cmd_desc_t));
    } else {
        uint32_t second_chunk = (uint32_t)count - tail_space;
        HNS3_MEMCPY(&ring[start], src, (size_t)tail_space * sizeof(hns3_cmd_desc_t));
        HNS3_MEMCPY(&ring[0], &src[tail_space], (size_t)second_chunk * sizeof(hns3_cmd_desc_t));
    }

    *new_ntu = hns3_csq_next_index(start, count, ring_size);
    return HNS3_TRUE;
}

static inline hns3_bool_t hns3_csq_copy_out(
    const hns3_cmd_desc_t *ring,
    uint16_t ring_size,
    uint16_t start,
    hns3_cmd_desc_t *dst,
    uint16_t count
) {
    if (ring == NULL || dst == NULL ||
        ring_size == 0u || start >= ring_size ||
        count == 0u || count > ring_size) {
        return HNS3_FALSE;
    }

    uint32_t tail_space = (uint32_t)ring_size - (uint32_t)start;
    if ((uint32_t)count <= tail_space) {
        HNS3_MEMCPY(dst, &ring[start], (size_t)count * sizeof(hns3_cmd_desc_t));
    } else {
        uint32_t second_chunk = (uint32_t)count - tail_space;
        HNS3_MEMCPY(dst, &ring[start], (size_t)tail_space * sizeof(hns3_cmd_desc_t));
        HNS3_MEMCPY(&dst[tail_space], &ring[0], (size_t)second_chunk * sizeof(hns3_cmd_desc_t));
    }

    return HNS3_TRUE;
}

static inline hns3_bool_t hns3_csq_is_special_opcode(uint16_t opcode) {
    /* HNS3 special opcodes (stats bulk reads) pack raw payload across desc[1..N-1]
     * with no 8-byte header; firmware writes status only in desc[0].ret. */
    return (opcode == 0x0030u || opcode == 0x0031u ||
            opcode == 0x0032u || opcode == 0x0034u)
               ? HNS3_TRUE
               : HNS3_FALSE;
}

static inline hns3_bool_t hns3_csq_slot_completed(
    uint16_t old_ntu,
    uint16_t count,
    uint16_t hw_head,
    uint16_t cur_ntu,
    uint16_t ring_size
) {
    uint32_t dist_head;
    uint32_t dist_cur;

    if (ring_size == 0u || count == 0u || count > ring_size) {
        return HNS3_FALSE;
    }
    if (hw_head == cur_ntu) {
        return HNS3_TRUE;
    }
    dist_head = ((uint32_t)hw_head + (uint32_t)ring_size - (uint32_t)old_ntu) % (uint32_t)ring_size;
    dist_cur = ((uint32_t)cur_ntu + (uint32_t)ring_size - (uint32_t)old_ntu) % (uint32_t)ring_size;
    if (dist_cur == 0u) {
        dist_cur = ring_size;
    }
    return (dist_head >= (uint32_t)count && dist_head <= dist_cur) ? HNS3_TRUE : HNS3_FALSE;
}

static inline uint16_t hns3_csq_check_retval(
    const hns3_cmd_desc_t *descs,
    uint16_t count,
    hns3_bool_t is_chained,
    uint16_t *error_index
) {
    if (descs == NULL || count == 0u) {
        return 0u;
    }
    if (hns3_csq_is_special_opcode(descs[0].opcode)) {
        if (descs[0].ret != 0u) {
            if (error_index != NULL) {
                *error_index = 0u;
            }
            return descs[0].ret;
        }
        return 0u;
    }
    if (is_chained) {
        /* For chained multi-descriptor commands (NEXT set before send), IMP firmware
         * overwrites intermediate desc flags/retval (e.g. ret=4) and reports the
         * final command status in the last descriptor (matching hclge_comm_cmd.c). */
        uint16_t last = (uint16_t)(count - 1u);
        if (descs[last].ret != 0u) {
            if (error_index != NULL) {
                *error_index = last;
            }
            return descs[last].ret;
        }
        return 0u;
    }
    for (uint16_t i = 0u; i < count; i++) {
        if (descs[i].ret != 0u) {
            if (error_index != NULL) {
                *error_index = i;
            }
            return descs[i].ret;
        }
    }
    return 0u;
}

static inline uint16_t hns3_csq_first_error(
    const hns3_cmd_desc_t *descs,
    uint16_t count,
    uint16_t *error_index
) {
    hns3_bool_t is_chained = (descs != NULL && count > 1u &&
                              (descs[0].flags & HNS3_CMD_FLAG_NEXT) != 0u)
                                 ? HNS3_TRUE
                                 : HNS3_FALSE;
    return hns3_csq_check_retval(descs, count, is_chained, error_index);
}

static inline void hns3_parse_cfg_param(
    const uint32_t desc0_data[6],
    const uint32_t desc1_data[6],
    hns3_parsed_cfg_t *out
) {
    if (desc0_data == NULL || desc1_data == NULL || out == NULL) {
        return;
    }

    hns3_cfg_param_raw_t raw;
    uint8_t raw_bytes[sizeof(hns3_cfg_param_raw_t)];
    HNS3_MEMCPY(raw_bytes, &desc0_data[2], 16u);
    HNS3_MEMCPY(raw_bytes + 16u, &desc1_data[2], 16u);
    HNS3_MEMCPY(&raw, raw_bytes, sizeof(raw));

    uint8_t vlan_cap = (uint8_t)(raw.vlan_and_ext_speed & 0x03u);
    uint8_t ext_speed = (uint8_t)((raw.vlan_and_ext_speed >> 2) & 0x3Fu);
    uint16_t pf_rss_shift = (uint16_t)(raw.pf_rss_and_tx_spare & 0x0Fu);
    uint16_t tx_spare_4k = (uint16_t)((raw.pf_rss_and_tx_spare >> 4) & 0x0FFFu);

    HNS3_MEMZERO(out, sizeof(*out));
    HNS3_MEMCPY(out->mac_addr, raw.mac_addr, sizeof(out->mac_addr));
    out->numa_node_map = raw.numa_node_map;
    out->vf_rss_size_max = (uint32_t)raw.vf_rss_size_max;
    out->pf_rss_size_max = pf_rss_shift != 0u ? (1u << pf_rss_shift) : (uint32_t)raw.vf_rss_size_max;
    out->tx_spare_buf_size = (uint32_t)tx_spare_4k * 4096u;
    out->tqp_desc_num = raw.tqp_desc_num;
    out->rx_buf_size = raw.rx_buf_size;
    out->umv_space = raw.umv_space;
    out->speed_ability = (uint16_t)((uint16_t)raw.speed_ability | (uint16_t)((uint16_t)ext_speed << 8));
    out->tc_count = raw.tc_count;
    out->phy_address = raw.phy_address;
    out->default_speed = raw.default_speed;
    out->media_type = raw.media_type;
    out->vlan_filtering_cap = vlan_cap;
}

static inline uint64_t hns3_max_speed_bps(uint16_t speed_ability) {
    if ((speed_ability & (HNS3_MAC_SPEED_200G_R4_BIT | HNS3_MAC_SPEED_200G_R4_EXT_BIT)) != 0u) {
        return 200000000000ULL;
    }
    if ((speed_ability & (HNS3_MAC_SPEED_100G_R4_BIT | HNS3_MAC_SPEED_100G_R2_BIT)) != 0u) {
        return 100000000000ULL;
    }
    if ((speed_ability & (HNS3_MAC_SPEED_50G_R2_BIT | HNS3_MAC_SPEED_50G_R1_BIT)) != 0u) {
        return 50000000000ULL;
    }
    if ((speed_ability & HNS3_MAC_SPEED_40G_BIT) != 0u) {
        return 40000000000ULL;
    }
    if ((speed_ability & HNS3_MAC_SPEED_25G_BIT) != 0u) {
        return 25000000000ULL;
    }
    if ((speed_ability & HNS3_MAC_SPEED_10G_BIT) != 0u) {
        return 10000000000ULL;
    }
    if ((speed_ability & HNS3_MAC_SPEED_1G_BIT) != 0u) {
        return 1000000000ULL;
    }
    if ((speed_ability & HNS3_MAC_SPEED_100M_BIT) != 0u) {
        return 100000000ULL;
    }
    if ((speed_ability & HNS3_MAC_SPEED_10M_BIT) != 0u) {
        return 10000000ULL;
    }
    return 0ULL;
}

/* ---------- Stage 1: Packet buffer split calculator ---------- */

typedef struct hns3_pkt_buf_cfg {
    uint16_t tx_buf_units[8];
    uint16_t rx_priv_units[8];
    uint16_t rx_shared_units;
    uint16_t rx_priv_wl_high[8];
    uint16_t rx_priv_wl_low[8];
    uint16_t rx_com_thrd_high[8];
    uint16_t rx_com_thrd_low[8];
    uint16_t rx_com_wl_high;
    uint16_t rx_com_wl_low;
    hns3_bool_t send_dcb_wl;
} hns3_pkt_buf_cfg_t;

static inline uint16_t hns3_pkt_buf_encode_unit(uint32_t bytes) {
    return (uint16_t)((bytes >> 7) | 0x8000u);
}

static inline hns3_bool_t hns3_pkt_buf_rx_ok(
    uint32_t rx_all,
    uint32_t rx_priv0,
    uint32_t dv_buf,
    uint32_t aligned_mps,
    hns3_bool_t dcb_supported,
    uint32_t *shared_bytes,
    uint32_t *com_wl_hi,
    uint32_t *com_wl_lo,
    uint32_t com_thrd_hi[8],
    uint32_t com_thrd_lo[8]
) {
    uint32_t shared_buf_min;
    uint32_t shared_buf_tc = 2u * aligned_mps; /* num_tc = 1: (1 + 1) * aligned_mps */
    uint32_t shared_std;
    uint32_t shared_buf;
    uint32_t hi_thrd;
    uint32_t lo_thrd;
    uint32_t i;

    if (dcb_supported) {
        shared_buf_min = 2u * aligned_mps + dv_buf;
    } else {
        shared_buf_min = aligned_mps + 0x1400u + dv_buf;
    }

    shared_std = (shared_buf_min > shared_buf_tc) ? shared_buf_min : shared_buf_tc;
    shared_std = (shared_std + 255u) & ~255u;

    if (rx_all < rx_priv0 || (rx_all - rx_priv0) < shared_std) {
        return HNS3_FALSE;
    }

    shared_buf = (rx_all - rx_priv0) & ~255u;
    *shared_bytes = shared_buf;

    if (dcb_supported) {
        uint32_t half_aligned_mps = aligned_mps / 2u;
        uint32_t wl_gap = (half_aligned_mps + 255u) & ~255u;

        *com_wl_hi = shared_buf - dv_buf;
        *com_wl_lo = *com_wl_hi - wl_gap;

        hi_thrd = shared_buf - dv_buf;
        hi_thrd = (uint32_t)(((uint64_t)hi_thrd * 90u) / 100u);
        if (hi_thrd < 2u * aligned_mps) {
            hi_thrd = 2u * aligned_mps;
        }
        hi_thrd = hi_thrd & ~255u;
        lo_thrd = hi_thrd - half_aligned_mps;
    } else {
        *com_wl_hi = aligned_mps + 0x1400u;
        *com_wl_lo = aligned_mps;
        hi_thrd = aligned_mps + 0x1400u;
        lo_thrd = aligned_mps;
    }

    for (i = 0u; i < 8u; i++) {
        com_thrd_hi[i] = hi_thrd;
        com_thrd_lo[i] = lo_thrd;
    }

    return HNS3_TRUE;
}

static inline hns3_bool_t hns3_calc_pkt_buf(
    uint32_t pkt_buf_size,
    uint32_t tx_buf_size,
    uint32_t dv_buf_size,
    uint32_t mps,
    hns3_bool_t dcb_supported,
    hns3_pkt_buf_cfg_t *out
) {
    uint32_t tx_buf;
    uint32_t dv_buf;
    uint32_t rx_all;
    uint32_t aligned_mps;
    uint32_t half_mps;
    uint32_t tx_bytes[8];
    uint32_t priv_bytes[8];
    uint32_t priv_wl_hi[8];
    uint32_t priv_wl_lo[8];
    uint32_t com_thrd_hi[8];
    uint32_t com_thrd_lo[8];
    uint32_t shared_bytes = 0u;
    uint32_t com_wl_hi = 0u;
    uint32_t com_wl_lo = 0u;
    hns3_bool_t ok = HNS3_FALSE;
    uint32_t i;

    if (out == NULL || mps == 0u ||
        mps > 0xFFFF0000u || tx_buf_size > 0xFFFF0000u || dv_buf_size > 0xFFFF0000u) {
        return HNS3_FALSE;
    }

    HNS3_MEMZERO(out, sizeof(*out));
    HNS3_MEMZERO(tx_bytes, sizeof(tx_bytes));
    HNS3_MEMZERO(priv_bytes, sizeof(priv_bytes));
    HNS3_MEMZERO(priv_wl_hi, sizeof(priv_wl_hi));
    HNS3_MEMZERO(priv_wl_lo, sizeof(priv_wl_lo));
    HNS3_MEMZERO(com_thrd_hi, sizeof(com_thrd_hi));
    HNS3_MEMZERO(com_thrd_lo, sizeof(com_thrd_lo));

    tx_buf = (tx_buf_size != 0u) ? tx_buf_size : 0x4000u;
    tx_buf = (tx_buf + 255u) & ~255u;

    dv_buf = (dv_buf_size != 0u) ? dv_buf_size : 0xA000u;
    dv_buf = (dv_buf + 255u) & ~255u;

    if (pkt_buf_size <= tx_buf) {
        return HNS3_FALSE;
    }

    tx_bytes[0] = tx_buf;
    rx_all = pkt_buf_size - tx_buf;
    aligned_mps = (mps + 255u) & ~255u;
    half_mps = mps >> 1;

    if (dcb_supported) {
        uint32_t rx_priv = (uint32_t)(((uint64_t)rx_all * 90u) / 100u);
        uint32_t min_rx_priv = (dv_buf + 0x3C00u + 5u * half_mps + 255u) & ~255u;

        rx_priv = rx_priv & ~255u;
        if (rx_priv >= min_rx_priv) {
            priv_bytes[0] = rx_priv;
            priv_wl_hi[0] = rx_priv - dv_buf;
            priv_wl_lo[0] = priv_wl_hi[0] - 0x1800u;
            shared_bytes = 0u;
            ok = HNS3_TRUE;
        } else {
            /* Fallback 1: hclge_rx_buf_calc_all(max=true), TC0 non-PFC */
            priv_wl_lo[0] = 0u;
            priv_wl_hi[0] = aligned_mps * 2u;
            priv_bytes[0] = priv_wl_hi[0] + dv_buf;
            ok = hns3_pkt_buf_rx_ok(rx_all, priv_bytes[0], dv_buf, aligned_mps,
                                    HNS3_TRUE, &shared_bytes, &com_wl_hi, &com_wl_lo,
                                    com_thrd_hi, com_thrd_lo);

            if (!ok) {
                /* Fallback 2: hclge_rx_buf_calc_all(max=false), TC0 non-PFC */
                priv_wl_lo[0] = 0u;
                priv_wl_hi[0] = aligned_mps;
                priv_bytes[0] = priv_wl_hi[0] + dv_buf;
                ok = hns3_pkt_buf_rx_ok(rx_all, priv_bytes[0], dv_buf, aligned_mps,
                                        HNS3_TRUE, &shared_bytes, &com_wl_hi, &com_wl_lo,
                                        com_thrd_hi, com_thrd_lo);
            }

            if (!ok) {
                /* Fallback 3: hclge_drop_nopfc_buf_till_fit (clear TC0 private buffer) */
                priv_wl_lo[0] = 0u;
                priv_wl_hi[0] = 0u;
                priv_bytes[0] = 0u;
                ok = hns3_pkt_buf_rx_ok(rx_all, 0u, dv_buf, aligned_mps,
                                        HNS3_TRUE, &shared_bytes, &com_wl_hi, &com_wl_lo,
                                        com_thrd_hi, com_thrd_lo);
            }
        }
    } else {
        ok = hns3_pkt_buf_rx_ok(rx_all, 0u, dv_buf, aligned_mps,
                                HNS3_FALSE, &shared_bytes, &com_wl_hi, &com_wl_lo,
                                com_thrd_hi, com_thrd_lo);
    }

    if (!ok) {
        return HNS3_FALSE;
    }

    for (i = 0u; i < 8u; i++) {
        out->tx_buf_units[i]     = hns3_pkt_buf_encode_unit(tx_bytes[i]);
        out->rx_priv_units[i]    = hns3_pkt_buf_encode_unit(priv_bytes[i]);
        out->rx_priv_wl_high[i]  = hns3_pkt_buf_encode_unit(priv_wl_hi[i]);
        out->rx_priv_wl_low[i]   = hns3_pkt_buf_encode_unit(priv_wl_lo[i]);
        out->rx_com_thrd_high[i] = hns3_pkt_buf_encode_unit(com_thrd_hi[i]);
        out->rx_com_thrd_low[i]  = hns3_pkt_buf_encode_unit(com_thrd_lo[i]);
    }
    out->rx_shared_units = hns3_pkt_buf_encode_unit(shared_bytes);
    out->rx_com_wl_high  = hns3_pkt_buf_encode_unit(com_wl_hi);
    out->rx_com_wl_low   = hns3_pkt_buf_encode_unit(com_wl_lo);
    out->send_dcb_wl     = dcb_supported ? HNS3_TRUE : HNS3_FALSE;

    return HNS3_TRUE;
}

/* ---------- Stage 1: Shaper parameter calculator ---------- */

static inline uint32_t hns3_shaper_para_calc(uint32_t ir_mbps, uint32_t tick) {
    const uint32_t default_ir_b = 126u;
    const uint64_t divisor_clk = 8000ULL;
    const uint64_t default_divisor_ir_b = 1008000ULL; /* 126 * 1000 * 8 */
    const uint32_t bs_base = ((5u & 0x1Fu) << 16) | ((20u & 0x1Fu) << 21); /* 0x02850000u */
    uint32_t ir_b = 0u;
    uint32_t ir_u = 0u;
    uint32_t ir_s = 0u;
    uint64_t ir_calc;

    if (ir_mbps == 0u || tick == 0u) {
        return bs_base;
    }

    ir_calc = (default_divisor_ir_b + (uint64_t)(tick >> 1) - 1ULL) / (uint64_t)tick;

    if (ir_calc == (uint64_t)ir_mbps) {
        ir_b = default_ir_b;
    } else if (ir_calc > (uint64_t)ir_mbps) {
        while (ir_calc >= (uint64_t)ir_mbps && ir_s < 15u) {
            ir_s++;
            ir_calc = default_divisor_ir_b / ((uint64_t)tick * (1ULL << ir_s));
        }
        ir_b = (uint32_t)(((uint64_t)ir_mbps * (uint64_t)tick * (1ULL << ir_s) +
                           (divisor_clk >> 1)) / divisor_clk);
    } else {
        while (ir_calc < (uint64_t)ir_mbps && ir_u < 15u) {
            uint64_t numerator;
            ir_u++;
            numerator = default_divisor_ir_b * (1ULL << ir_u);
            ir_calc = (numerator + (uint64_t)(tick >> 1)) / (uint64_t)tick;
        }
        if (ir_calc == (uint64_t)ir_mbps) {
            ir_b = default_ir_b;
        } else {
            uint64_t denominator;
            if (ir_u > 0u) {
                ir_u--;
            }
            denominator = divisor_clk * (1ULL << ir_u);
            ir_b = (uint32_t)(((uint64_t)ir_mbps * (uint64_t)tick +
                               (denominator >> 1)) / denominator);
        }
    }

    return bs_base |
           ((ir_b & 0xFFu) << 0) |
           ((ir_u & 0x0Fu) << 8) |
           ((ir_s & 0x0Fu) << 12);
}

/* ---------- Stage 1: Speed conversion helpers ---------- */

static inline uint32_t hns3_fw_speed_to_mbps(uint8_t fw_speed) {
    switch (fw_speed) {
    case 0u: return 1000u;
    case 1u: return 10000u;
    case 2u: return 25000u;
    case 3u: return 40000u;
    case 4u: return 50000u;
    case 5u: return 100000u;
    case 6u: return 10u;
    case 7u: return 100u;
    case 8u: return 200000u;
    default: return 0u;
    }
}

static inline uint8_t hns3_mbps_to_fw_speed(uint32_t mbps) {
    switch (mbps) {
    case 1000u:   return 0u;
    case 10000u:  return 1u;
    case 25000u:  return 2u;
    case 40000u:  return 3u;
    case 50000u:  return 4u;
    case 100000u: return 5u;
    case 10u:     return 6u;
    case 100u:    return 7u;
    case 200000u: return 8u;
    default:      return 0xFFu;
    }
}

static inline uint8_t hns3_speed_dup_byte(uint8_t fw_speed, hns3_bool_t full_duplex) {
    return (uint8_t)((fw_speed & 0x3Fu) | (full_duplex ? 0x80u : 0x00u));
}

/* ---------- Stage 1 & 2: Vector & RSS encoders ---------- */

static inline uint16_t hns3_encode_vector_ring_entry(
    uint8_t ring_type,
    uint16_t tqp_idx,
    uint8_t gl_idx
) {
    return (uint16_t)(((uint32_t)(ring_type & 0x03u)) |
                      (((uint32_t)(tqp_idx & 0x07FFu)) << 2) |
                      (((uint32_t)(gl_idx & 0x03u)) << 13));
}

static inline uint16_t hns3_encode_rss_tc_mode(
    hns3_bool_t valid,
    uint16_t tc_offset,
    uint16_t rss_size
) {
    uint32_t size_log2 = 0u;
    if (rss_size > 1u) {
        uint32_t v = (uint32_t)rss_size - 1u;
        while (v != 0u && size_log2 < 15u) {
            v >>= 1;
            size_log2++;
        }
    }

    return (uint16_t)((valid ? (1u << 15) : 0u) |
                      ((size_log2 & 0x07u) << 12) |
                      (((size_log2 >> 3) & 0x01u) << 11) |
                      ((uint32_t)tc_offset & 0x07FFu));
}

/* ---------- Stage 2: TX/RX descriptor & ring math helpers ---------- */

#define HNS3_TXD_FE_MASK       0x0010u
#define HNS3_TXD_VLD_MASK      0x0100u
#define HNS3_RXD_VLD_MASK      0x00000010u
#define HNS3_RXD_FE_MASK       0x00000100u
#define HNS3_RXD_L2E_MASK      0x00010000u
#define HNS3_RXD_TRUNCAT_MASK  0x00080000u
#define HNS3_RXD_ERR_DROP_MASK (HNS3_RXD_L2E_MASK | HNS3_RXD_TRUNCAT_MASK)

static inline uint16_t hns3_ring_advance(uint16_t idx, uint16_t delta, uint16_t size) {
    if (size == 0u) {
        return 0u;
    }
    return (uint16_t)(((uint32_t)idx + (uint32_t)delta) % (uint32_t)size);
}

static inline uint16_t hns3_ring_free_count(uint16_t ntu, uint16_t ntc, uint16_t size) {
    if (size <= 1u || ntu >= size || ntc >= size) {
        return 0u;
    }
    if (ntu >= ntc) {
        return (uint16_t)(((uint32_t)size - (uint32_t)ntu + (uint32_t)ntc) - 1u);
    }
    return (uint16_t)(((uint32_t)ntc - (uint32_t)ntu) - 1u);
}

static inline uint16_t hns3_tx_bd_flags(hns3_bool_t is_last) {
    return (uint16_t)(HNS3_TXD_VLD_MASK | (is_last ? HNS3_TXD_FE_MASK : 0u));
}

static inline hns3_bool_t hns3_tx_bd_is_done(uint16_t bdtp_fe_sc_vld_ra_ri) {
    return ((bdtp_fe_sc_vld_ra_ri & HNS3_TXD_VLD_MASK) == 0u) ? HNS3_TRUE : HNS3_FALSE;
}

static inline hns3_bool_t hns3_rx_bd_is_valid(uint32_t bd_base_info) {
    return ((bd_base_info & HNS3_RXD_VLD_MASK) != 0u) ? HNS3_TRUE : HNS3_FALSE;
}

static inline hns3_bool_t hns3_rx_bd_is_fe(uint32_t bd_base_info) {
    return ((bd_base_info & HNS3_RXD_FE_MASK) != 0u) ? HNS3_TRUE : HNS3_FALSE;
}

static inline hns3_bool_t hns3_rx_bd_has_error(
    uint32_t l234_info,
    uint16_t pkt_len,
    uint16_t max_len
) {
    if (pkt_len == 0u || pkt_len > max_len ||
        (l234_info & HNS3_RXD_ERR_DROP_MASK) != 0u) {
        return HNS3_TRUE;
    }
    return HNS3_FALSE;
}

/* ---------- Stage 3: MTU/MPS, MC bitmap, TX/RX checksum, RSS, RX SG ---------- */

#define HNS3_MPS_MIN                  1526u
#define HNS3_MPS_MAX                  9728u
#define HNS3_MTU_OVERHEAD             26u

#define HNS3_TXD_L3T_NONE             0u
#define HNS3_TXD_L3T_IPV6             1u
#define HNS3_TXD_L3T_IPV4             2u
#define HNS3_TXD_L4T_UNKNOWN          0u
#define HNS3_TXD_L4T_TCP              1u
#define HNS3_TXD_L4T_UDP              2u
#define HNS3_TXD_L4T_SCTP             3u
#define HNS3_TXD_L3CS_BIT             (1u << 4)
#define HNS3_TXD_L4CS_BIT             (1u << 5)

#define HNS3_RXD_UDP0_MASK            (1u << 5)
#define HNS3_RXD_L3L4P_MASK           (1u << 11)
#define HNS3_RXD_L3ID_SHIFT           4u
#define HNS3_RXD_L3ID_MASK            0x0Fu
#define HNS3_RXD_L4ID_SHIFT           8u
#define HNS3_RXD_L4ID_MASK            0x0Fu
#define HNS3_RXD_FRAG_MASK            (1u << 12)
#define HNS3_RXD_L3E_MASK             (1u << 17)
#define HNS3_RXD_L4E_MASK             (1u << 18)
#define HNS3_RXD_OL3E_MASK            (1u << 22)
#define HNS3_RXD_OL4E_MASK            (1u << 23)
#define HNS3_RXD_OL4ID_SHIFT          8u
#define HNS3_RXD_OL4ID_MASK           0x0Fu

#define HNS3_RX_L3_IPV4               0u
#define HNS3_RX_L3_IPV6               1u
#define HNS3_RX_L3_IPV4_OPT           4u
#define HNS3_RX_L3_IPV6_EXT           5u

#define HNS3_RX_L4_UDP                0u
#define HNS3_RX_L4_TCP                1u

#define HNS3_CSUM_EVAL_NOT_CHECKED    0u
#define HNS3_CSUM_EVAL_VALID          1u
#define HNS3_CSUM_EVAL_INVALID        2u

#define HNS3_RSS_PROTO_NONE           0x0000u
#define HNS3_RSS_PROTO_IPV4           0x0001u
#define HNS3_RSS_PROTO_IPV4_OPTIONS   0x0002u
#define HNS3_RSS_PROTO_IPV6           0x0004u
#define HNS3_RSS_PROTO_IPV6_EXT       0x0008u
#define HNS3_RSS_PROTO_TCP            0x0010u
#define HNS3_RSS_PROTO_UDP            0x0020u

typedef struct hns3_rx_csum_result {
    uint8_t l3_eval;
    uint8_t l4_eval;
    uint8_t l3_id;
    uint8_t l4_id;
    hns3_bool_t is_frag;
} hns3_rx_csum_result_t;

typedef struct hns3_rss_tuples {
    uint8_t ipv4_tcp_en;
    uint8_t ipv4_udp_en;
    uint8_t ipv4_sctp_en;
    uint8_t ipv4_fragment_en;
    uint8_t ipv6_tcp_en;
    uint8_t ipv6_udp_en;
    uint8_t ipv6_sctp_en;
    uint8_t ipv6_fragment_en;
} hns3_rss_tuples_t;

HNS3_STATIC_ASSERT(sizeof(hns3_rss_tuples_t) == 8, "hns3_rss_tuples_t must be 8 bytes");

static inline uint32_t hns3_mtu_to_mps(uint32_t mtu) {
    uint32_t mps;

    if (mtu >= HNS3_MPS_MAX - HNS3_MTU_OVERHEAD) {
        return HNS3_MPS_MAX;
    }
    mps = mtu + HNS3_MTU_OVERHEAD;
    if (mps < HNS3_MPS_MIN) {
        return HNS3_MPS_MIN;
    }
    return mps;
}

static inline hns3_bool_t hns3_mc_bitmap_update(
    uint32_t desc1_data[6],
    uint32_t desc2_data[6],
    uint16_t vport_id,
    hns3_bool_t set_bit
) {
    uint32_t word_idx;
    uint32_t bit_mask;
    uint32_t *target;

    if (desc1_data == NULL || desc2_data == NULL || vport_id >= 256u) {
        return HNS3_FALSE;
    }

    if (vport_id < 192u) {
        word_idx = (uint32_t)vport_id >> 5;
        bit_mask = 1u << ((uint32_t)vport_id & 31u);
        target = &desc1_data[word_idx];
    } else {
        uint32_t rel = (uint32_t)vport_id - 192u;
        word_idx = rel >> 5;
        bit_mask = 1u << (rel & 31u);
        target = &desc2_data[word_idx];
    }

    if (set_bit) {
        *target |= bit_mask;
    } else {
        *target &= ~bit_mask;
    }
    return HNS3_TRUE;
}

static inline hns3_bool_t hns3_mc_bitmap_is_empty(
    const uint32_t desc1_data[6],
    const uint32_t desc2_data[6]
) {
    uint32_t i;

    if (desc1_data == NULL || desc2_data == NULL) {
        return HNS3_FALSE;
    }

    for (i = 0u; i < 6u; i++) {
        if (desc1_data[i] != 0u || desc2_data[i] != 0u) {
            return HNS3_FALSE;
        }
    }
    return HNS3_TRUE;
}

static inline uint32_t hns3_tx_csum_encode(
    uint8_t l3_type,
    uint8_t l4_type,
    hns3_bool_t l3_csum,
    hns3_bool_t l4_csum,
    uint16_t l2_len_bytes,
    uint16_t l3_len_bytes,
    uint16_t l4_len_bytes
) {
    hns3_bool_t do_l3 = (l3_csum && l3_type == HNS3_TXD_L3T_IPV4) ? HNS3_TRUE : HNS3_FALSE;
    uint32_t val = 0u;

    if (!do_l3 && !l4_csum) {
        return 0u;
    }

    val |= (uint32_t)(l3_type & 0x03u);
    if (do_l3) {
        val |= HNS3_TXD_L3CS_BIT;
    }
    if (l4_csum) {
        val |= ((uint32_t)(l4_type & 0x03u)) << 2;
        val |= HNS3_TXD_L4CS_BIT;
        val |= (((uint32_t)l4_len_bytes >> 2) & 0xFFu) << 24;
    }
    val |= (((uint32_t)l2_len_bytes >> 1) & 0xFFu) << 8;
    val |= (((uint32_t)l3_len_bytes >> 2) & 0xFFu) << 16;
    return val;
}

static inline hns3_bool_t hns3_is_v2_udp_csum_bug_port(uint16_t dst_port_host) {
    return (dst_port_host == 4789u ||
            dst_port_host == 4790u ||
            dst_port_host == 6081u)
               ? HNS3_TRUE
               : HNS3_FALSE;
}

/* Accumulate 16-bit big-endian (network byte order) words into an RFC 1071
 * ones'-complement sum. Set odd_start = HNS3_TRUE when this fragment begins at
 * an odd byte offset relative to the start of the checksummed region. */
static inline uint32_t hns3_csum_add_bytes(
    uint32_t sum,
    const uint8_t *buf,
    uint32_t len,
    hns3_bool_t odd_start
) {
    uint32_t i = 0u;

    if (buf == NULL || len == 0u) {
        return sum;
    }

    if (odd_start) {
        sum += (uint32_t)buf[0];
        i = 1u;
    }

    while (i + 1u < len) {
        sum += ((uint32_t)buf[i] << 8) | (uint32_t)buf[i + 1u];
        i += 2u;
        if (sum >= 0x80000000u) {
            sum = (sum & 0xFFFFu) + (sum >> 16);
        }
    }

    if (i < len) {
        sum += (uint32_t)buf[i] << 8;
    }

    return sum;
}

/* Fold a 32-bit RFC 1071 accumulator into a 16-bit RFC 768 UDP checksum.
 * Byte-order convention: returns the network-order 16-bit checksum value in
 * host integer form, so the caller writes wire bytes as:
 *   wire[0] = (uint8_t)(res >> 8);
 *   wire[1] = (uint8_t)(res & 0xFFu);
 * Per RFC 768, an all-zero checksum result is mapped to 0xFFFF. */
static inline uint16_t hns3_csum_fold_udp(uint32_t sum) {
    uint16_t res;

    while ((sum >> 16) != 0u) {
        sum = (sum & 0xFFFFu) + (sum >> 16);
    }
    res = (uint16_t)((~sum) & 0xFFFFu);
    return (res == 0u) ? 0xFFFFu : res;
}

static inline void hns3_rx_csum_eval(
    uint32_t bd_base_info,
    uint32_t l234_info,
    uint32_t ol_info,
    hns3_bool_t ipv4_en,
    hns3_bool_t tcp_en,
    hns3_bool_t udp_en,
    hns3_rx_csum_result_t *out
) {
    uint8_t l3_id;
    uint8_t l4_id;
    uint8_t ol4_id;
    hns3_bool_t is_frag;
    hns3_bool_t l3_err;
    hns3_bool_t l4_err;
    hns3_bool_t ol_err;

    if (out == NULL) {
        return;
    }

    l3_id = (uint8_t)((l234_info >> HNS3_RXD_L3ID_SHIFT) & HNS3_RXD_L3ID_MASK);
    l4_id = (uint8_t)((l234_info >> HNS3_RXD_L4ID_SHIFT) & HNS3_RXD_L4ID_MASK);
    is_frag = ((l234_info & HNS3_RXD_FRAG_MASK) != 0u) ? HNS3_TRUE : HNS3_FALSE;

    out->l3_eval = HNS3_CSUM_EVAL_NOT_CHECKED;
    out->l4_eval = HNS3_CSUM_EVAL_NOT_CHECKED;
    out->l3_id = l3_id;
    out->l4_id = l4_id;
    out->is_frag = is_frag;

    ol4_id = (uint8_t)((ol_info >> HNS3_RXD_OL4ID_SHIFT) & HNS3_RXD_OL4ID_MASK);
    if ((bd_base_info & HNS3_RXD_L3L4P_MASK) == 0u || ol4_id != 0u) {
        return;
    }

    l3_err = ((l234_info & HNS3_RXD_L3E_MASK) != 0u) ? HNS3_TRUE : HNS3_FALSE;
    l4_err = ((l234_info & HNS3_RXD_L4E_MASK) != 0u) ? HNS3_TRUE : HNS3_FALSE;
    ol_err = ((l234_info & (HNS3_RXD_OL3E_MASK | HNS3_RXD_OL4E_MASK)) != 0u)
                 ? HNS3_TRUE
                 : HNS3_FALSE;

    if (ipv4_en && l3_id == HNS3_RX_L3_IPV4) {
        out->l3_eval = l3_err ? HNS3_CSUM_EVAL_INVALID : HNS3_CSUM_EVAL_VALID;
    }

    if (!is_frag && (l3_id == HNS3_RX_L3_IPV4 || l3_id == HNS3_RX_L3_IPV6)) {
        hns3_bool_t l4_enabled = HNS3_FALSE;
        if (l4_id == HNS3_RX_L4_TCP) {
            l4_enabled = tcp_en;
        } else if (l4_id == HNS3_RX_L4_UDP) {
            l4_enabled = udp_en;
        }

        if (l4_enabled) {
            if (l3_err || ol_err) {
                out->l4_eval = l4_err ? HNS3_CSUM_EVAL_INVALID : HNS3_CSUM_EVAL_NOT_CHECKED;
            } else if (l4_err) {
                out->l4_eval = HNS3_CSUM_EVAL_INVALID;
            } else if (l4_id == HNS3_RX_L4_UDP &&
                       (bd_base_info & HNS3_RXD_UDP0_MASK) != 0u) {
                out->l4_eval = HNS3_CSUM_EVAL_NOT_CHECKED;
            } else {
                out->l4_eval = HNS3_CSUM_EVAL_VALID;
            }
        }
    }
}

static inline uint16_t hns3_rx_hash_protocol_type(
    uint32_t l234_info,
    uint32_t active_rss_proto
) {
    uint8_t l3_id = (uint8_t)((l234_info >> HNS3_RXD_L3ID_SHIFT) & HNS3_RXD_L3ID_MASK);
    uint8_t l4_id = (uint8_t)((l234_info >> HNS3_RXD_L4ID_SHIFT) & HNS3_RXD_L4ID_MASK);
    hns3_bool_t is_frag = ((l234_info & HNS3_RXD_FRAG_MASK) != 0u) ? HNS3_TRUE : HNS3_FALSE;
    uint16_t proto = HNS3_RSS_PROTO_NONE;

    if (l3_id == HNS3_RX_L3_IPV4 || l3_id == HNS3_RX_L3_IPV4_OPT) {
        if ((active_rss_proto & HNS3_RSS_PROTO_IPV4) == 0u) {
            return HNS3_RSS_PROTO_NONE;
        }
        proto = HNS3_RSS_PROTO_IPV4;
    } else if (l3_id == HNS3_RX_L3_IPV6 || l3_id == HNS3_RX_L3_IPV6_EXT) {
        if ((active_rss_proto & HNS3_RSS_PROTO_IPV6) == 0u) {
            return HNS3_RSS_PROTO_NONE;
        }
        proto = HNS3_RSS_PROTO_IPV6;
    } else {
        return HNS3_RSS_PROTO_NONE;
    }

    if (!is_frag) {
        if (l4_id == HNS3_RX_L4_TCP && (active_rss_proto & HNS3_RSS_PROTO_TCP) != 0u) {
            proto |= HNS3_RSS_PROTO_TCP;
        } else if (l4_id == HNS3_RX_L4_UDP && (active_rss_proto & HNS3_RSS_PROTO_UDP) != 0u) {
            proto |= HNS3_RSS_PROTO_UDP;
        }
    }

    return proto;
}

static inline void hns3_rss_build_tuples(
    uint32_t rss_proto,
    hns3_rss_tuples_t *out
) {
    if (out == NULL) {
        return;
    }

    HNS3_MEMZERO(out, sizeof(*out));

    if ((rss_proto & HNS3_RSS_PROTO_IPV4) != 0u) {
        out->ipv4_tcp_en      = ((rss_proto & HNS3_RSS_PROTO_TCP) != 0u) ? 0x0Fu : 0x0Cu;
        out->ipv4_udp_en      = ((rss_proto & HNS3_RSS_PROTO_UDP) != 0u) ? 0x0Fu : 0x0Cu;
        out->ipv4_sctp_en     = 0x0Cu;
        out->ipv4_fragment_en = 0x0Cu;
    }

    if ((rss_proto & HNS3_RSS_PROTO_IPV6) != 0u) {
        out->ipv6_tcp_en      = ((rss_proto & HNS3_RSS_PROTO_TCP) != 0u) ? 0x0Fu : 0x0Cu;
        out->ipv6_udp_en      = ((rss_proto & HNS3_RSS_PROTO_UDP) != 0u) ? 0x0Fu : 0x0Cu;
        out->ipv6_sctp_en     = 0x0Cu;
        out->ipv6_fragment_en = 0x0Cu;
    }
}

static inline hns3_bool_t hns3_rx_validate_sg_lengths(
    const uint16_t *bd_sizes,
    uint16_t bd_count,
    uint16_t pkt_len,
    uint16_t rx_buf_size,
    uint16_t max_frame_len
) {
    uint32_t sum = 0u;
    uint16_t k;

    if (bd_sizes == NULL || bd_count == 0u ||
        pkt_len == 0u || pkt_len > max_frame_len ||
        rx_buf_size == 0u) {
        return HNS3_FALSE;
    }

    for (k = 0u; k < bd_count; k++) {
        if (bd_sizes[k] == 0u || bd_sizes[k] > rx_buf_size) {
            return HNS3_FALSE;
        }
        sum += (uint32_t)bd_sizes[k];
        if (sum > (uint32_t)pkt_len) {
            return HNS3_FALSE;
        }
    }

    return (sum == (uint32_t)pkt_len) ? HNS3_TRUE : HNS3_FALSE;
}

/* ---------- Stage 4: TX TSO / GSO helpers (HNS3 v2) ---------- */

#define HNS3_TXD_TSO_BIT          (1u << 7)
#define HNS3_TSO_MSS_MIN          256u
#define HNS3_TSO_MSS_MAX          9668u
#define HNS3_MAX_NON_TSO_BD_NUM   8u
#define HNS3_MAX_TSO_BD_NUM       63u
#define HNS3_MAX_TSO_SIZE         1048576u
#define HNS3_MAX_TSO_HDR_LEN      480u
#define HNS3_MAX_BD_SIZE          65535u

static inline hns3_bool_t hns3_tx_tso_encode(
    uint8_t l3_type,
    uint16_t l2_len_bytes,
    uint16_t l3_len_bytes,
    uint16_t l4_len_bytes,
    uint32_t total_len_bytes,
    uint32_t mss_bytes,
    uint32_t *out_type_cs_tso_len,
    uint32_t *out_paylen,
    uint16_t *out_mss_field
) {
    uint32_t hdr_len;
    uint32_t paylen;
    uint32_t val;

    if (out_type_cs_tso_len == NULL || out_paylen == NULL || out_mss_field == NULL) {
        return HNS3_FALSE;
    }

    if (l3_type != HNS3_TXD_L3T_IPV4 && l3_type != HNS3_TXD_L3T_IPV6) {
        return HNS3_FALSE;
    }
    if (l2_len_bytes == 0u || l2_len_bytes > 510u || (l2_len_bytes & 1u) != 0u) {
        return HNS3_FALSE;
    }
    if (l3_len_bytes < 20u || l3_len_bytes > 1020u || (l3_len_bytes & 3u) != 0u) {
        return HNS3_FALSE;
    }
    if (l3_type == HNS3_TXD_L3T_IPV6 && l3_len_bytes < 40u) {
        return HNS3_FALSE;
    }
    if (l4_len_bytes < 20u || l4_len_bytes > 60u || (l4_len_bytes & 3u) != 0u) {
        return HNS3_FALSE;
    }

    hdr_len = (uint32_t)l2_len_bytes + (uint32_t)l3_len_bytes + (uint32_t)l4_len_bytes;
    if (hdr_len > HNS3_MAX_TSO_HDR_LEN || total_len_bytes <= hdr_len) {
        return HNS3_FALSE;
    }

    paylen = total_len_bytes - hdr_len;
    if (paylen == 0u || paylen > HNS3_MAX_TSO_SIZE) {
        return HNS3_FALSE;
    }
    if (mss_bytes < HNS3_TSO_MSS_MIN || mss_bytes > HNS3_TSO_MSS_MAX) {
        return HNS3_FALSE;
    }

    val = (uint32_t)(l3_type & 0x03u);
    val |= ((uint32_t)(HNS3_TXD_L4T_TCP & 0x03u)) << 2;
    if (l3_type == HNS3_TXD_L3T_IPV4) {
        val |= HNS3_TXD_L3CS_BIT;
    }
    val |= HNS3_TXD_L4CS_BIT;
    val |= HNS3_TXD_TSO_BIT;
    val |= (((uint32_t)l2_len_bytes >> 1) & 0xFFu) << 8;
    val |= (((uint32_t)l3_len_bytes >> 2) & 0xFFu) << 16;
    val |= (((uint32_t)l4_len_bytes >> 2) & 0xFFu) << 24;

    *out_type_cs_tso_len = val;
    *out_paylen = paylen;
    *out_mss_field = (uint16_t)(mss_bytes & 0x3FFFu);
    return HNS3_TRUE;
}

/* HNS3 v2 TSO sliding-window erratum check (mirrors Linux hns3_skb_need_linearized):
 * When bd_count > 8, HW fetches BDs in 8-BD windows and requires:
 *   1. bd_count <= 63 (HNS3_MAX_TSO_BD_NUM)
 *   2. sum(bd_sizes[0..7]) >= hdr_len + mss
 *   3. For every i in [0 .. bd_count - 9]: sum(bd_sizes[i+1..i+7]) >= mss
 * Also returns HNS3_TRUE if any single BD exceeds HNS3_MAX_BD_SIZE (65535). */
static inline hns3_bool_t hns3_tso_needs_linearize(
    const uint32_t *bd_sizes,
    uint16_t bd_count,
    uint32_t hdr_len,
    uint32_t mss
) {
    uint16_t i;
    uint32_t win_sum;

    if (bd_sizes == NULL || bd_count == 0u || bd_count > HNS3_MAX_TSO_BD_NUM || mss == 0u) {
        return HNS3_TRUE;
    }

    for (i = 0u; i < bd_count; i++) {
        if (bd_sizes[i] == 0u || bd_sizes[i] > HNS3_MAX_BD_SIZE) {
            return HNS3_TRUE;
        }
    }

    if (bd_count <= HNS3_MAX_NON_TSO_BD_NUM) {
        return HNS3_FALSE;
    }

    win_sum = 0u;
    for (i = 0u; i < HNS3_MAX_NON_TSO_BD_NUM; i++) {
        win_sum += bd_sizes[i];
    }
    if (win_sum < hdr_len + mss) {
        return HNS3_TRUE;
    }

    for (i = 0u; i + HNS3_MAX_NON_TSO_BD_NUM < bd_count; i++) {
        win_sum -= bd_sizes[i];
        if (win_sum < mss) {
            return HNS3_TRUE;
        }
        win_sum += bd_sizes[i + HNS3_MAX_NON_TSO_BD_NUM];
    }

    return HNS3_FALSE;
}

/* ---------- Stage 4: Clause-22 MDIO PHY helpers ---------- */

#define HNS3_MDIO_CTRL_WRITE      0x0Bu /* START(1) | ST_C22(1<<1) | OP_WR(1<<3) */
#define HNS3_MDIO_CTRL_READ       0x13u /* START(1) | ST_C22(1<<1) | OP_RD(2<<3) */
#define HNS3_MDIO_MAX_PHY_ADDR    32u

#define HNS3_PHY_REG_BMCR         0x00u
#define HNS3_PHY_REG_BMSR         0x01u
#define HNS3_PHY_REG_PHYSID1      0x02u
#define HNS3_PHY_REG_PHYSID2      0x03u
#define HNS3_PHY_REG_ANAR         0x04u
#define HNS3_PHY_REG_ANLPAR       0x05u
#define HNS3_PHY_REG_GBCR         0x09u
#define HNS3_PHY_REG_GBSR         0x0Au

#define HNS3_BMCR_SPEED1000       0x0040u
#define HNS3_BMCR_FULLDPLX        0x0100u
#define HNS3_BMCR_ANRESTART       0x0200u
#define HNS3_BMCR_PDOWN           0x0800u
#define HNS3_BMCR_ANENABLE        0x1000u
#define HNS3_BMCR_SPEED100        0x2000u
#define HNS3_BMCR_LOOPBACK        0x4000u
#define HNS3_BMCR_RESET           0x8000u

#define HNS3_BMSR_LSTATUS         0x0004u
#define HNS3_BMSR_ANEGCOMPLETE    0x0020u

#define HNS3_ANAR_10HALF          0x0020u
#define HNS3_ANAR_10FULL          0x0040u
#define HNS3_ANAR_100HALF         0x0080u
#define HNS3_ANAR_100FULL         0x0100u
#define HNS3_ANAR_PAUSE_CAP       0x0400u
#define HNS3_ANAR_PAUSE_ASYM      0x0800u

#define HNS3_GBCR_1000HALF        0x0100u
#define HNS3_GBCR_1000FULL        0x0200u
#define HNS3_GBSR_1000HALF        0x0400u
#define HNS3_GBSR_1000FULL        0x0800u

typedef struct hns3_phy_link {
    hns3_bool_t link_up;
    uint32_t speed_mbps;
    hns3_bool_t full_duplex;
    hns3_bool_t tx_pause;
    hns3_bool_t rx_pause;
} hns3_phy_link_t;

static inline uint8_t hns3_mdio_ctrl_byte(hns3_bool_t is_read) {
    return is_read ? HNS3_MDIO_CTRL_READ : HNS3_MDIO_CTRL_WRITE;
}

static inline hns3_bool_t hns3_phy_id_valid(uint16_t id1, uint16_t id2) {
    if (id1 == 0xFFFFu && id2 == 0xFFFFu) {
        return HNS3_FALSE;
    }
    if (id1 == 0u && id2 == 0u) {
        return HNS3_FALSE;
    }
    return HNS3_TRUE;
}

static inline void hns3_phy_resolve_link(
    uint16_t bmcr,
    uint16_t bmsr,
    uint16_t anar,
    uint16_t anlpar,
    uint16_t gbcr,
    uint16_t gbsr,
    hns3_phy_link_t *out
) {
    if (out == NULL) {
        return;
    }

    HNS3_MEMZERO(out, sizeof(*out));

    if ((bmsr & HNS3_BMSR_LSTATUS) == 0u) {
        return;
    }

    if ((bmcr & HNS3_BMCR_ANENABLE) != 0u) {
        if ((bmsr & HNS3_BMSR_ANEGCOMPLETE) == 0u) {
            return;
        }
        out->link_up = HNS3_TRUE;
        if ((gbcr & HNS3_GBCR_1000FULL) != 0u && (gbsr & HNS3_GBSR_1000FULL) != 0u) {
            out->speed_mbps = 1000u;
            out->full_duplex = HNS3_TRUE;
        } else if ((gbcr & HNS3_GBCR_1000HALF) != 0u && (gbsr & HNS3_GBSR_1000HALF) != 0u) {
            out->speed_mbps = 1000u;
            out->full_duplex = HNS3_FALSE;
        } else {
            uint16_t common = (uint16_t)(anar & anlpar);
            if ((common & HNS3_ANAR_100FULL) != 0u) {
                out->speed_mbps = 100u;
                out->full_duplex = HNS3_TRUE;
            } else if ((common & HNS3_ANAR_100HALF) != 0u) {
                out->speed_mbps = 100u;
                out->full_duplex = HNS3_FALSE;
            } else if ((common & HNS3_ANAR_10FULL) != 0u) {
                out->speed_mbps = 10u;
                out->full_duplex = HNS3_TRUE;
            } else if ((common & HNS3_ANAR_10HALF) != 0u) {
                out->speed_mbps = 10u;
                out->full_duplex = HNS3_FALSE;
            } else {
                out->speed_mbps = 10u;
                out->full_duplex = HNS3_FALSE;
            }
        }

        /* IEEE 802.3 Table 28B-3 pause resolution (full duplex only). */
        if (out->full_duplex) {
            hns3_bool_t l_p = ((anar & HNS3_ANAR_PAUSE_CAP) != 0u) ? HNS3_TRUE : HNS3_FALSE;
            hns3_bool_t l_a = ((anar & HNS3_ANAR_PAUSE_ASYM) != 0u) ? HNS3_TRUE : HNS3_FALSE;
            hns3_bool_t r_p = ((anlpar & HNS3_ANAR_PAUSE_CAP) != 0u) ? HNS3_TRUE : HNS3_FALSE;
            hns3_bool_t r_a = ((anlpar & HNS3_ANAR_PAUSE_ASYM) != 0u) ? HNS3_TRUE : HNS3_FALSE;

            if (l_p && r_p) {
                out->tx_pause = HNS3_TRUE;
                out->rx_pause = HNS3_TRUE;
            } else if (l_a && r_a) {
                if (l_p && !r_p) {
                    out->rx_pause = HNS3_TRUE;
                } else if (!l_p && r_p) {
                    out->tx_pause = HNS3_TRUE;
                }
            }
        }
    } else {
        out->link_up = HNS3_TRUE;
        if ((bmcr & HNS3_BMCR_SPEED1000) != 0u && (bmcr & HNS3_BMCR_SPEED100) == 0u) {
            out->speed_mbps = 1000u;
        } else if ((bmcr & HNS3_BMCR_SPEED100) != 0u && (bmcr & HNS3_BMCR_SPEED1000) == 0u) {
            out->speed_mbps = 100u;
        } else {
            out->speed_mbps = 10u;
        }
        out->full_duplex = ((bmcr & HNS3_BMCR_FULLDPLX) != 0u) ? HNS3_TRUE : HNS3_FALSE;
    }
}

/* ---------- Stage 4: Misc Vector Reset Classification ---------- */

#define HNS3_RESET_NONE   0u
#define HNS3_RESET_CORE   1u
#define HNS3_RESET_GLOBAL 2u
#define HNS3_RESET_IMP    3u

static inline uint32_t hns3_misc_reset_classify(uint32_t int_sts) {
    if ((int_sts & (1u << 7)) != 0u) {
        return HNS3_RESET_IMP;
    }
    if ((int_sts & (1u << 5)) != 0u) {
        return HNS3_RESET_GLOBAL;
    }
    if ((int_sts & (1u << 6)) != 0u) {
        return HNS3_RESET_CORE;
    }
    return HNS3_RESET_NONE;
}

/* ---------- Stage 5: IEEE 802.1Q VLAN / Priority Tagging helpers (HNS3 v2) ---------- */

#define HNS3_TXD_VLAN_BIT            (1u << 6)
#define HNS3_TXD_OVLAN_BIT           (1u << 2)

#define HNS3_RXD_STRP_TAGP_SHIFT     13u
#define HNS3_RXD_STRP_TAGP_MASK      0x03u
#define HNS3_RXD_STRP_NONE           0u
#define HNS3_RXD_STRP_OUTER          1u
#define HNS3_RXD_STRP_INNER          2u
#define HNS3_RXD_STRP_BOTH           3u

#define HNS3_VLAN_VID_MASK           0x0FFFu
#define HNS3_VLAN_PCP_SHIFT          13u
#define HNS3_VLAN_PCP_MASK           0x07u
#define HNS3_VLAN_DEI_BIT            (1u << 12)
#define HNS3_VLAN_MAX_VALID_VID      4094u

/* Match NET_PACKET_TX_IEEE8021Q_ACTION_FLAGS (verified via C_ASSERT in queue.c). */
#define HNS3_TX_VLAN_FLAG_PRIORITY   0x01u
#define HNS3_TX_VLAN_FLAG_VLAN       0x02u

#define HNS3_VPORT_TX_CFG_DEF        0xE3u
#define HNS3_VPORT_RX_STRIP_TAG2     0x02u
#define HNS3_VLAN_FILTER_TYPE_VF     0u
#define HNS3_VLAN_FILTER_TYPE_PORT   1u
#define HNS3_VLAN_FILTER_FE_INGRESS  0x05u
#define HNS3_VLAN_FILTER_FE_EGRESS   0x0Au

static inline uint16_t hns3_vlan_tci_encode(
    uint8_t pcp,
    uint8_t dei,
    uint16_t vid
) {
    return (uint16_t)((((uint16_t)(pcp & HNS3_VLAN_PCP_MASK)) << HNS3_VLAN_PCP_SHIFT) |
                      (((uint16_t)(dei & 1u)) << 12) |
                      (vid & HNS3_VLAN_VID_MASK));
}

/* TX VLAN resolution result codes */
#define HNS3_TX_VLAN_NONE    0u /* transmit untagged */
#define HNS3_TX_VLAN_INSERT  1u /* insert *out_tci via HW descriptor */
#define HNS3_TX_VLAN_DROP    2u /* invalid/reserved VID (e.g. 4095): drop packet */

/* Encode host little-endian 802.1Q TCI for HNS3 v2 TX descriptor (tx.vlanTag / outerVLANTag).
 * Supports both per-packet NetAdapterCx IEEE 802.1Q offload (static_vid == 0) and
 * static adapter VlanID mode (static_vid in 1..4094). */
static inline uint32_t hns3_tx_vlan_resolve(
    uint8_t tx_tagging,
    uint8_t pcp,
    uint16_t vid,
    hns3_bool_t prio_en,
    hns3_bool_t vlan_en,
    uint16_t static_vid,
    uint16_t *out_tci
) {
    hns3_bool_t want_prio;
    hns3_bool_t want_pkt_vlan;
    hns3_bool_t want_static_vlan;
    uint8_t eff_pcp;
    uint16_t eff_vid;

    if (out_tci == NULL) {
        return HNS3_TX_VLAN_DROP;
    }

    *out_tci = 0u;
    want_prio = (((tx_tagging & HNS3_TX_VLAN_FLAG_PRIORITY) != 0u) && prio_en)
                    ? HNS3_TRUE : HNS3_FALSE;
    want_pkt_vlan = (((tx_tagging & HNS3_TX_VLAN_FLAG_VLAN) != 0u) && vlan_en)
                        ? HNS3_TRUE : HNS3_FALSE;
    want_static_vlan = (!want_pkt_vlan && vlan_en &&
                        static_vid > 0u && static_vid <= HNS3_VLAN_MAX_VALID_VID)
                           ? HNS3_TRUE : HNS3_FALSE;

    /* IEEE 802.1Q reserves VID 0xFFF (4095); drop instead of leaking untagged. */
    if (want_pkt_vlan && vid > HNS3_VLAN_MAX_VALID_VID) {
        return HNS3_TX_VLAN_DROP;
    }

    if (!want_prio && !want_pkt_vlan && !want_static_vlan) {
        return HNS3_TX_VLAN_NONE;
    }

    eff_pcp = want_prio ? (uint8_t)(pcp & HNS3_VLAN_PCP_MASK) : 0u;
    if (want_pkt_vlan) {
        eff_vid = (uint16_t)(vid & HNS3_VLAN_VID_MASK);
    } else if (want_static_vlan) {
        eff_vid = (uint16_t)(static_vid & HNS3_VLAN_VID_MASK);
    } else {
        eff_vid = 0u;
    }

    *out_tci = hns3_vlan_tci_encode(eff_pcp, 0u, eff_vid);
    return HNS3_TX_VLAN_INSERT;
}

/* Decide whether an RX frame should be accepted and what PCP/VID to report to OS.
 * Prevents cross-VLAN leakage in priority-only mode (*PriorityVLANTag == 1) and
 * enforces static adapter VlanID filtering when static_vid in 1..4094. */
static inline hns3_bool_t hns3_rx_vlan_filter(
    hns3_bool_t rx_has_vlan,
    uint8_t rx_pcp,
    uint16_t rx_vid,
    hns3_bool_t prio_en,
    hns3_bool_t vlan_en,
    uint16_t static_vid,
    hns3_bool_t promisc_uc,
    uint8_t *out_pcp,
    uint16_t *out_vid
) {
    if (out_pcp == NULL || out_vid == NULL) {
        return HNS3_FALSE;
    }

    *out_pcp = 0u;
    *out_vid = 0u;

    /* Priority-only mode (*PriorityVLANTag == 1): drop foreign non-zero VLANs so HW
     * stripping does not silently leak them into native/untagged traffic. */
    if (rx_has_vlan && !vlan_en && rx_vid != 0u) {
        return HNS3_FALSE;
    }

    /* Static adapter VlanID mode (1..4094): accept only matching VID (unless UC promisc),
     * and clear reported VID to 0 for matching frames so bare host TCP/IP accepts them. */
    if (vlan_en && static_vid > 0u && static_vid <= HNS3_VLAN_MAX_VALID_VID) {
        if (!rx_has_vlan || rx_vid != static_vid) {
            if (!promisc_uc) {
                return HNS3_FALSE;
            }
            if (rx_has_vlan) {
                *out_pcp = prio_en ? (uint8_t)(rx_pcp & HNS3_VLAN_PCP_MASK) : 0u;
                *out_vid = (uint16_t)(rx_vid & HNS3_VLAN_VID_MASK);
            }
            return HNS3_TRUE;
        }
        *out_pcp = prio_en ? (uint8_t)(rx_pcp & HNS3_VLAN_PCP_MASK) : 0u;
        *out_vid = 0u;
        return HNS3_TRUE;
    }

    if (rx_has_vlan) {
        *out_pcp = prio_en ? (uint8_t)(rx_pcp & HNS3_VLAN_PCP_MASK) : 0u;
        *out_vid = vlan_en ? (uint16_t)(rx_vid & HNS3_VLAN_VID_MASK) : 0u;
    }
    return HNS3_TRUE;
}

/* Decode HW-stripped 802.1Q tag from HNS3 v2 (rev 0x21) RX descriptor.
 * Mirrors Linux hns3_parse_vlan_tag: gates on STRP_TAGP bits [14:13] of l234_info
 * so priority-only frames (VID=0, PCP!=0) are decoded accurately. */
static inline hns3_bool_t hns3_rx_vlan_decode(
    uint32_t l234_info,
    uint16_t rx_vlan_tag,
    uint32_t ol_info,
    uint8_t *out_pcp,
    uint16_t *out_vid
) {
    uint32_t strp_tagp;
    uint16_t tci;

    if (out_pcp == NULL || out_vid == NULL) {
        return HNS3_FALSE;
    }

    *out_pcp = 0u;
    *out_vid = 0u;

    strp_tagp = (l234_info >> HNS3_RXD_STRP_TAGP_SHIFT) & HNS3_RXD_STRP_TAGP_MASK;
    switch (strp_tagp) {
    case HNS3_RXD_STRP_OUTER:
    case HNS3_RXD_STRP_BOTH:
        /* ot_vlan_tag occupies the upper 16 bits of ol_info (host LE). */
        tci = (uint16_t)((ol_info >> 16) & 0xFFFFu);
        break;
    case HNS3_RXD_STRP_INNER:
        tci = rx_vlan_tag;
        break;
    default:
        return HNS3_FALSE;
    }

    *out_pcp = (uint8_t)((tci >> HNS3_VLAN_PCP_SHIFT) & HNS3_VLAN_PCP_MASK);
    *out_vid = (uint16_t)(tci & HNS3_VLAN_VID_MASK);
    return HNS3_TRUE;
}

/* Compute 0x1101 (VLAN_FILTER_PF_CFG) offset, byte index, and bit mask for a VID. */
static inline hns3_bool_t hns3_vlan_pf_filter_pos(
    uint16_t vid,
    uint8_t *out_offset,
    uint8_t *out_byte_idx,
    uint8_t *out_bit_mask
) {
    uint16_t rem;

    if (vid >= 4096u || out_offset == NULL || out_byte_idx == NULL || out_bit_mask == NULL) {
        return HNS3_FALSE;
    }

    *out_offset = (uint8_t)(vid / 160u);
    rem = (uint16_t)(vid % 160u);
    *out_byte_idx = (uint8_t)(rem / 8u);
    *out_bit_mask = (uint8_t)(1u << (rem % 8u));
    return HNS3_TRUE;
}

/* ---------- Stage 6: Hardware GRO / RSC RX helpers (HNS3 v2) ---------- */

#define HNS3_RXD_GRO_COUNT_SHIFT 24u
#define HNS3_RXD_GRO_COUNT_MASK  0x3Fu
#define HNS3_RXD_GRO_FIXID_BIT   (1u << 30)
#define HNS3_RXD_GRO_ECN_BIT     (1u << 31)
#define HNS3_RXD_GRO_SIZE_SHIFT  16u
#define HNS3_RXD_GRO_SIZE_MASK   0x3FFFu
#define HNS3_MAX_GRO_PKT_LEN     65535u

typedef struct hns3_rx_gro_info {
    hns3_bool_t is_gro;
    uint16_t gro_size;
    uint16_t gro_count;
    hns3_bool_t is_fixid;
    hns3_bool_t is_ecn;
} hns3_rx_gro_info_t;

/* Decode HNS3 v2 HW GRO metadata from the last (FE=1) RX descriptor.
 * Mirrors Linux hns3_set_gro_and_checksum: gro_size > 0 && gro_count > 1
 * indicates a hardware-coalesced TCP segment. */
static inline void hns3_rx_gro_decode(
    uint32_t bd_base_info,
    uint32_t l234_info,
    hns3_rx_gro_info_t *out
) {
    uint16_t gro_size;
    uint16_t gro_count;

    if (out == NULL) {
        return;
    }

    HNS3_MEMZERO(out, sizeof(*out));
    gro_size = (uint16_t)((bd_base_info >> HNS3_RXD_GRO_SIZE_SHIFT) & HNS3_RXD_GRO_SIZE_MASK);
    gro_count = (uint16_t)((l234_info >> HNS3_RXD_GRO_COUNT_SHIFT) & HNS3_RXD_GRO_COUNT_MASK);

    out->gro_size = gro_size;
    out->gro_count = gro_count;
    out->is_fixid = ((l234_info & HNS3_RXD_GRO_FIXID_BIT) != 0u) ? HNS3_TRUE : HNS3_FALSE;
    out->is_ecn = ((l234_info & HNS3_RXD_GRO_ECN_BIT) != 0u) ? HNS3_TRUE : HNS3_FALSE;
    out->is_gro = (gro_size > 0u && gro_count > 1u) ? HNS3_TRUE : HNS3_FALSE;
}

/* ---------- Stage 7: INF Tuning, HW MAC Stats & SFP EEPROM/DDM helpers ---------- */

#define HNS3_FLOW_CTRL_DISABLED 0u
#define HNS3_FLOW_CTRL_TX_ONLY  1u
#define HNS3_FLOW_CTRL_RX_ONLY  2u
#define HNS3_FLOW_CTRL_RX_TX    3u

#define HNS3_SPEED_DUPLEX_AUTO       0u
#define HNS3_SPEED_DUPLEX_10M_HALF   1u
#define HNS3_SPEED_DUPLEX_10M_FULL   2u
#define HNS3_SPEED_DUPLEX_100M_HALF  3u
#define HNS3_SPEED_DUPLEX_100M_FULL  4u
#define HNS3_SPEED_DUPLEX_1G_FULL    6u
#define HNS3_SPEED_DUPLEX_10G_FULL   7u

#define HNS3_MEDIA_FIBER  1u
#define HNS3_MEDIA_COPPER 2u

#define HNS3_ITR_OFF     0u
#define HNS3_ITR_MINIMAL 1u /* 20 us (50K ints/s) -> v2 reg 0x0A */
#define HNS3_ITR_LOW     2u /* 50 us (20K ints/s) -> v2 reg 0x19 */
#define HNS3_ITR_MEDIUM  3u /* 100 us (10K ints/s) -> v2 reg 0x32 */
#define HNS3_ITR_HIGH    4u /* 124 us (~8K ints/s) -> v2 reg 0x3E */
#define HNS3_ITR_EXTREME 5u /* 250 us (4K ints/s) -> v2 reg 0x7D */

#define HNS3_MAC_STATS_MAX_V1 87u
#define HNS3_MAC_STATS_MAX_V2 105u
#define HNS3_MAC_STATS_LEGACY_V1 83u

#define HNS3_SFP_CMD_DESC_NUM     6u
#define HNS3_SFP_BD0_DATA_LEN     20u
#define HNS3_SFP_BDX_DATA_LEN     24u
#define HNS3_SFP_MAX_CHUNK_LEN    140u
#define HNS3_SFP_EEPROM_MAX_LEN   640u

static inline hns3_bool_t hns3_mac_addr_is_valid_unicast(const uint8_t mac[6]) {
    uint8_t all_or;

    if (mac == NULL) {
        return HNS3_FALSE;
    }
    if ((mac[0] & 0x01u) != 0u) {
        return HNS3_FALSE;
    }
    all_or = (uint8_t)(mac[0] | mac[1] | mac[2] | mac[3] | mac[4] | mac[5]);
    return (all_or != 0u) ? HNS3_TRUE : HNS3_FALSE;
}

static inline void hns3_flow_control_decode(
    uint32_t fc_cfg,
    hns3_bool_t *out_tx_en,
    hns3_bool_t *out_rx_en
) {
    uint32_t eff = (fc_cfg <= HNS3_FLOW_CTRL_RX_TX) ? fc_cfg : HNS3_FLOW_CTRL_RX_TX;
    if (out_tx_en != NULL) {
        *out_tx_en = ((eff & 1u) != 0u) ? HNS3_TRUE : HNS3_FALSE;
    }
    if (out_rx_en != NULL) {
        *out_rx_en = ((eff & 2u) != 0u) ? HNS3_TRUE : HNS3_FALSE;
    }
}

/* IEEE 802.3 Table 28B-2 ANAR pause advertisement bits:
 * PAUSE_CAP = rx_en, PAUSE_ASYM = rx_en ^ tx_en. */
static inline uint16_t hns3_phy_anar_pause_bits(
    hns3_bool_t tx_en,
    hns3_bool_t rx_en
) {
    uint16_t bits = 0u;
    if (rx_en) {
        bits |= HNS3_ANAR_PAUSE_CAP;
    }
    if ((rx_en ? 1u : 0u) ^ (tx_en ? 1u : 0u)) {
        bits |= HNS3_ANAR_PAUSE_ASYM;
    }
    return bits;
}

/* Convert *InterruptModeration + ITR level into HNS3 v2 GL register value (2us units). */
static inline uint32_t hns3_int_gl_reg_val_v2(
    hns3_bool_t mod_enabled,
    uint32_t itr_level
) {
    if (!mod_enabled) {
        return 0u;
    }
    switch (itr_level) {
    case HNS3_ITR_OFF:     return 0u;
    case HNS3_ITR_MINIMAL: return 0x0Au; /* 20 us */
    case HNS3_ITR_LOW:     return 0x19u; /* 50 us */
    case HNS3_ITR_MEDIUM:  return 0x32u; /* 100 us */
    case HNS3_ITR_HIGH:    return 0x3Eu; /* 124 us */
    case HNS3_ITR_EXTREME: return 0x7Du; /* 250 us */
    default:               return 0x0Au;
    }
}

typedef struct hns3_speed_duplex_plan {
    hns3_bool_t valid;
    hns3_bool_t autoneg;
    hns3_bool_t forced;
    hns3_bool_t full_duplex;
    uint32_t speed_mbps;
    uint8_t fw_speed;
} hns3_speed_duplex_plan_t;

static inline void hns3_speed_duplex_resolve(
    uint32_t speed_duplex_cfg,
    uint8_t media_type,
    uint16_t speed_ability,
    uint8_t default_fw_speed,
    hns3_speed_duplex_plan_t *out
) {
    if (out == NULL) {
        return;
    }
    HNS3_MEMZERO(out, sizeof(*out));
    out->autoneg = HNS3_TRUE;
    out->forced = HNS3_FALSE;
    out->full_duplex = HNS3_TRUE;
    out->fw_speed = default_fw_speed;
    out->speed_mbps = hns3_fw_speed_to_mbps(default_fw_speed);
    if (out->speed_mbps == 0u) {
        out->speed_mbps = 1000u;
        out->fw_speed = 0u;
    }
    out->valid = HNS3_TRUE;

    if (speed_duplex_cfg == HNS3_SPEED_DUPLEX_AUTO) {
        return;
    }

    if (media_type == HNS3_MEDIA_FIBER) {
        if (speed_duplex_cfg == HNS3_SPEED_DUPLEX_1G_FULL &&
            (speed_ability & HNS3_MAC_SPEED_1G_BIT) != 0u) {
            out->autoneg = HNS3_FALSE;
            out->forced = HNS3_TRUE;
            out->full_duplex = HNS3_TRUE;
            out->speed_mbps = 1000u;
            out->fw_speed = 0u; /* HCLGE_FW_MAC_SPEED_1G */
            return;
        }
        if (speed_duplex_cfg == HNS3_SPEED_DUPLEX_10G_FULL &&
            (speed_ability & HNS3_MAC_SPEED_10G_BIT) != 0u) {
            out->autoneg = HNS3_FALSE;
            out->forced = HNS3_TRUE;
            out->full_duplex = HNS3_TRUE;
            out->speed_mbps = 10000u;
            out->fw_speed = 1u; /* HCLGE_FW_MAC_SPEED_10G */
            return;
        }
        out->valid = HNS3_FALSE;
        return;
    }

    if (media_type == HNS3_MEDIA_COPPER) {
        switch (speed_duplex_cfg) {
        case HNS3_SPEED_DUPLEX_10M_HALF:
            if ((speed_ability & HNS3_MAC_SPEED_10M_BIT) != 0u) {
                out->autoneg = HNS3_FALSE;
                out->forced = HNS3_TRUE;
                out->full_duplex = HNS3_FALSE;
                out->speed_mbps = 10u;
                out->fw_speed = 6u;
                return;
            }
            break;
        case HNS3_SPEED_DUPLEX_10M_FULL:
            if ((speed_ability & HNS3_MAC_SPEED_10M_BIT) != 0u) {
                out->autoneg = HNS3_FALSE;
                out->forced = HNS3_TRUE;
                out->full_duplex = HNS3_TRUE;
                out->speed_mbps = 10u;
                out->fw_speed = 6u;
                return;
            }
            break;
        case HNS3_SPEED_DUPLEX_100M_HALF:
            if ((speed_ability & HNS3_MAC_SPEED_100M_BIT) != 0u) {
                out->autoneg = HNS3_FALSE;
                out->forced = HNS3_TRUE;
                out->full_duplex = HNS3_FALSE;
                out->speed_mbps = 100u;
                out->fw_speed = 7u;
                return;
            }
            break;
        case HNS3_SPEED_DUPLEX_100M_FULL:
            if ((speed_ability & HNS3_MAC_SPEED_100M_BIT) != 0u) {
                out->autoneg = HNS3_FALSE;
                out->forced = HNS3_TRUE;
                out->full_duplex = HNS3_TRUE;
                out->speed_mbps = 100u;
                out->fw_speed = 7u;
                return;
            }
            break;
        case HNS3_SPEED_DUPLEX_1G_FULL:
            if ((speed_ability & HNS3_MAC_SPEED_1G_BIT) != 0u) {
                /* 1000BASE-T requires autoneg for Master/Slave training; restrict advert to 1G Full. */
                out->autoneg = HNS3_TRUE;
                out->forced = HNS3_TRUE;
                out->full_duplex = HNS3_TRUE;
                out->speed_mbps = 1000u;
                out->fw_speed = 0u;
                return;
            }
            break;
        default:
            break;
        }
        out->valid = HNS3_FALSE;
        return;
    }

    out->valid = HNS3_FALSE;
}

typedef struct hns3_phy_reg_plan {
    uint16_t bmcr;
    uint16_t anar;
    uint16_t gbcr;
    hns3_bool_t write_anar;
    hns3_bool_t write_gbcr;
} hns3_phy_reg_plan_t;

static inline void hns3_phy_build_speed_regs(
    uint16_t cur_bmcr,
    uint16_t cur_anar,
    uint16_t cur_gbcr,
    uint32_t speed_duplex_cfg,
    uint16_t speed_ability,
    hns3_bool_t tx_pause_en,
    hns3_bool_t rx_pause_en,
    hns3_phy_reg_plan_t *out
) {
    hns3_speed_duplex_plan_t plan;
    uint16_t anar_mask = (uint16_t)(HNS3_ANAR_10HALF | HNS3_ANAR_10FULL |
                                    HNS3_ANAR_100HALF | HNS3_ANAR_100FULL |
                                    HNS3_ANAR_PAUSE_CAP | HNS3_ANAR_PAUSE_ASYM);
    uint16_t gbcr_mask = (uint16_t)(HNS3_GBCR_1000HALF | HNS3_GBCR_1000FULL);
    uint16_t pause_bits = hns3_phy_anar_pause_bits(tx_pause_en, rx_pause_en);
    uint16_t bmcr;

    if (out == NULL) {
        return;
    }
    HNS3_MEMZERO(out, sizeof(*out));

    hns3_speed_duplex_resolve(speed_duplex_cfg, HNS3_MEDIA_COPPER, speed_ability, 0u, &plan);
    bmcr = (uint16_t)(cur_bmcr & (0xFFFFu ^ (HNS3_BMCR_LOOPBACK | HNS3_BMCR_PDOWN | HNS3_BMCR_RESET)));

    if (!plan.valid || !plan.forced) {
        /* Full Auto-Negotiation */
        uint16_t new_anar = (uint16_t)((cur_anar & (uint16_t)~anar_mask) | pause_bits);
        uint16_t new_gbcr = (uint16_t)(cur_gbcr & (uint16_t)~gbcr_mask);
        if ((speed_ability & HNS3_MAC_SPEED_10M_BIT) != 0u) {
            new_anar |= (uint16_t)(HNS3_ANAR_10HALF | HNS3_ANAR_10FULL);
        }
        if ((speed_ability & HNS3_MAC_SPEED_100M_BIT) != 0u) {
            new_anar |= (uint16_t)(HNS3_ANAR_100HALF | HNS3_ANAR_100FULL);
        }
        if ((speed_ability & HNS3_MAC_SPEED_1G_BIT) != 0u) {
            new_gbcr |= HNS3_GBCR_1000FULL;
        }
        out->anar = new_anar;
        out->gbcr = new_gbcr;
        out->write_anar = (new_anar != cur_anar) ? HNS3_TRUE : HNS3_FALSE;
        out->write_gbcr = (new_gbcr != cur_gbcr) ? HNS3_TRUE : HNS3_FALSE;
        bmcr |= HNS3_BMCR_ANENABLE;
        if (out->write_anar || out->write_gbcr || (cur_bmcr & HNS3_BMCR_ANENABLE) == 0u) {
            bmcr |= HNS3_BMCR_ANRESTART;
        }
        out->bmcr = bmcr;
        return;
    }

    if (plan.autoneg && plan.speed_mbps == 1000u) {
        /* Restricted Auto-Negotiation: 1000BASE-T Full only */
        uint16_t new_anar = (uint16_t)((cur_anar & (uint16_t)~anar_mask) | pause_bits);
        uint16_t new_gbcr = (uint16_t)((cur_gbcr & (uint16_t)~gbcr_mask) | HNS3_GBCR_1000FULL);
        out->anar = new_anar;
        out->gbcr = new_gbcr;
        out->write_anar = (new_anar != cur_anar) ? HNS3_TRUE : HNS3_FALSE;
        out->write_gbcr = (new_gbcr != cur_gbcr) ? HNS3_TRUE : HNS3_FALSE;
        bmcr |= HNS3_BMCR_ANENABLE;
        if (out->write_anar || out->write_gbcr || (cur_bmcr & HNS3_BMCR_ANENABLE) == 0u) {
            bmcr |= HNS3_BMCR_ANRESTART;
        }
        out->bmcr = bmcr;
        return;
    }

    /* Forced 10M / 100M Half/Full */
    bmcr &= (uint16_t)(0xFFFFu ^ (HNS3_BMCR_ANENABLE | HNS3_BMCR_ANRESTART |
                                  HNS3_BMCR_SPEED1000 | HNS3_BMCR_SPEED100 | HNS3_BMCR_FULLDPLX));
    if (plan.speed_mbps == 100u) {
        bmcr |= HNS3_BMCR_SPEED100;
    }
    if (plan.full_duplex) {
        bmcr |= HNS3_BMCR_FULLDPLX;
    }
    out->bmcr = bmcr;
    out->anar = cur_anar;
    out->gbcr = cur_gbcr;
}

/* Unpack special-opcode 0x0034 / 0x0032 response descriptors into cumulative 64-bit
 * MAC stats counters. Returns number of counters accumulated. */
static inline uint16_t hns3_mac_stats_unpack_accumulate(
    const hns3_cmd_desc_t *descs,
    uint16_t desc_count,
    uint64_t *accum,
    uint16_t max_regs
) {
    uint16_t idx = 0u;
    uint16_t d;

    if (descs == NULL || accum == NULL || desc_count == 0u || max_regs == 0u) {
        return 0u;
    }

    /* desc[0] holds 3 LE u64s in data[0..5]. */
    for (uint16_t k = 0u; k < 3u && idx < max_regs; k++, idx++) {
        uint64_t val = (uint64_t)descs[0].data[k * 2u] |
                       ((uint64_t)descs[0].data[k * 2u + 1u] << 32);
        accum[idx] += val;
    }

    /* desc[1..desc_count-1] have no 8-byte header: 32 bytes = 4 LE u64s each. */
    for (d = 1u; d < desc_count && idx < max_regs; d++) {
        uint64_t raw[4];
        HNS3_MEMCPY(raw, &descs[d], sizeof(raw));
        for (uint16_t k = 0u; k < 4u && idx < max_regs; k++, idx++) {
            accum[idx] += raw[k];
        }
    }

    return idx;
}

static inline uint16_t hns3_sfp_eeprom_expected_len(uint8_t id_byte) {
    if (id_byte == 0x03u) {
        return 512u; /* SFF-8472 SFP/SFP+/SFP28: A0h (256B) + A2h (256B) */
    }
    if (id_byte == 0x0Cu || id_byte == 0x0Du || id_byte == 0x11u) {
        return 640u; /* SFF-8436/8636 QSFP/QSFP28 */
    }
    return 256u;
}

static inline uint16_t hns3_sfp_eeprom_unpack_chunk(
    const hns3_cmd_desc_t descs[HNS3_SFP_CMD_DESC_NUM],
    uint8_t *dst,
    uint16_t dst_cap,
    uint16_t chunk_len
) {
    uint16_t copied = 0u;
    uint16_t to_copy;

    if (descs == NULL || dst == NULL || dst_cap == 0u || chunk_len == 0u) {
        return 0u;
    }
    if (chunk_len > HNS3_SFP_MAX_CHUNK_LEN) {
        chunk_len = HNS3_SFP_MAX_CHUNK_LEN;
    }
    if (chunk_len > dst_cap) {
        chunk_len = dst_cap;
    }

    /* desc[0].data: +0..1 offset, +2..3 read_len, +4..23 payload (20 bytes) */
    to_copy = (chunk_len < HNS3_SFP_BD0_DATA_LEN) ? chunk_len : HNS3_SFP_BD0_DATA_LEN;
    HNS3_MEMCPY(dst, ((const uint8_t *)descs[0].data) + 4u, to_copy);
    copied = (uint16_t)(copied + to_copy);

    for (uint16_t d = 1u; d < HNS3_SFP_CMD_DESC_NUM && copied < chunk_len; d++) {
        uint16_t rem = (uint16_t)(chunk_len - copied);
        to_copy = (rem < HNS3_SFP_BDX_DATA_LEN) ? rem : HNS3_SFP_BDX_DATA_LEN;
        HNS3_MEMCPY(dst + copied, (const uint8_t *)descs[d].data, to_copy);
        copied = (uint16_t)(copied + to_copy);
    }

    return copied;
}

typedef struct hns3_sfp_parsed {
    uint8_t identifier;
    uint8_t connector;
    uint32_t nominal_bitrate_mbps;
    uint16_t wavelength_nm;
    uint8_t vendor_oui[3];
    char vendor_name[17];
    char part_number[17];
    char vendor_rev[5];
    char serial_number[17];
    char date_code[9];
    uint8_t diag_mon_type;
    uint8_t sff8472_rev;
    hns3_bool_t ddm_valid;
    hns3_bool_t ddm_ext_cal;
    int32_t temp_millic;      /* signed milli-Celsius */
    uint32_t vcc_uv;          /* micro-Volts */
    uint32_t tx_bias_ua;      /* micro-Amperes */
    uint32_t tx_power_01uw;   /* 0.1 micro-Watt units */
    uint32_t rx_power_01uw;   /* 0.1 micro-Watt units */
    uint8_t status_ctrl;      /* A2h+110 (bit2=TX_FAULT, bit1=RX_LOS) */
    uint16_t alarm_flags;     /* A2h+112..113 */
    uint16_t warning_flags;   /* A2h+116..117 */
} hns3_sfp_parsed_t;

static inline void hns3_copy_trimmed_ascii(
    char *dst,
    const uint8_t *src,
    uint16_t len
) {
    uint16_t end = len;
    while (end > 0u && (src[end - 1u] == ' ' || src[end - 1u] == '\0')) {
        end--;
    }
    for (uint16_t i = 0u; i < end; i++) {
        uint8_t c = src[i];
        dst[i] = (c >= 0x20u && c <= 0x7Eu) ? (char)c : '?';
    }
    dst[end] = '\0';
}

static inline uint16_t hns3_read_be16(const uint8_t *p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static inline hns3_bool_t hns3_sfp_parse_sff8472(
    const uint8_t *eeprom,
    uint16_t len,
    hns3_sfp_parsed_t *out
) {
    if (eeprom == NULL || out == NULL || len < 96u) {
        return HNS3_FALSE;
    }

    HNS3_MEMZERO(out, sizeof(*out));
    out->identifier = eeprom[0];
    out->connector = eeprom[2];
    if (eeprom[12] == 0xFFu && eeprom[66] != 0u) {
        out->nominal_bitrate_mbps = (uint32_t)eeprom[66] * 250u;
    } else {
        out->nominal_bitrate_mbps = (uint32_t)eeprom[12] * 100u;
    }
    /* SFF-8472: bytes 60..61 hold optical wavelength only for optical modules;
     * for passive/active copper DACs (byte 8 bits[3:2] or connector 0x21) they
     * hold cable compliance bits instead. */
    if ((eeprom[8] & 0x0Cu) != 0u || eeprom[2] == 0x21u) {
        out->wavelength_nm = 0u;
    } else {
        out->wavelength_nm = hns3_read_be16(&eeprom[60]);
    }
    out->vendor_oui[0] = eeprom[37];
    out->vendor_oui[1] = eeprom[38];
    out->vendor_oui[2] = eeprom[39];
    hns3_copy_trimmed_ascii(out->vendor_name, &eeprom[20], 16u);
    hns3_copy_trimmed_ascii(out->part_number, &eeprom[40], 16u);
    hns3_copy_trimmed_ascii(out->vendor_rev, &eeprom[56], 4u);
    hns3_copy_trimmed_ascii(out->serial_number, &eeprom[68], 16u);
    hns3_copy_trimmed_ascii(out->date_code, &eeprom[84], 8u);
    out->diag_mon_type = eeprom[92];
    out->sff8472_rev = eeprom[94];

    /* A2h DDM page (offsets 256..511): valid when bit 6 (DDM impl) is set,
     * bit 5 (internally calibrated) is set, bit 2 (address-change required)
     * is clear, and buffer covers A2h+118. Externally calibrated-only modules
     * store raw ADC counts requiring A2h+56..91 polynomials. */
    out->ddm_ext_cal = ((out->diag_mon_type & 0x10u) != 0u) ? HNS3_TRUE : HNS3_FALSE;
    if (out->identifier == 0x03u &&
        len >= 374u &&
        (out->diag_mon_type & 0x40u) != 0u &&
        (out->diag_mon_type & 0x20u) != 0u &&
        (out->diag_mon_type & 0x04u) == 0u) {
        int16_t raw_temp = (int16_t)hns3_read_be16(&eeprom[256u + 96u]);
        uint16_t raw_vcc = hns3_read_be16(&eeprom[256u + 98u]);
        uint16_t raw_bias = hns3_read_be16(&eeprom[256u + 100u]);
        uint16_t raw_txp = hns3_read_be16(&eeprom[256u + 102u]);
        uint16_t raw_rxp = hns3_read_be16(&eeprom[256u + 104u]);

        out->ddm_valid = HNS3_TRUE;
        out->temp_millic = ((int32_t)raw_temp * 1000) / 256;
        out->vcc_uv = (uint32_t)raw_vcc * 100u;
        out->tx_bias_ua = (uint32_t)raw_bias * 2u;
        out->tx_power_01uw = (uint32_t)raw_txp;
        out->rx_power_01uw = (uint32_t)raw_rxp;
        out->status_ctrl = eeprom[256u + 110u];
        out->alarm_flags = hns3_read_be16(&eeprom[256u + 112u]);
        out->warning_flags = hns3_read_be16(&eeprom[256u + 116u]);
    }

    return HNS3_TRUE;
}

#endif /* HNS3_PROTO_H */
