#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winioctl.h>
#include <setupapi.h>
#include <initguid.h>

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../a222_ioctl.h"
#include "../hns3_proto.h"

#define MAX_ADAPTERS 16

static const char *const kMacStatNames[HNS3_MAC_STATS_MAX_V1] = {
    "mac_tx_mac_pause_num",
    "mac_rx_mac_pause_num",
    "rsv0",
    "mac_tx_pfc_pri0_pkt_num",
    "mac_tx_pfc_pri1_pkt_num",
    "mac_tx_pfc_pri2_pkt_num",
    "mac_tx_pfc_pri3_pkt_num",
    "mac_tx_pfc_pri4_pkt_num",
    "mac_tx_pfc_pri5_pkt_num",
    "mac_tx_pfc_pri6_pkt_num",
    "mac_tx_pfc_pri7_pkt_num",
    "mac_rx_pfc_pri0_pkt_num",
    "mac_rx_pfc_pri1_pkt_num",
    "mac_rx_pfc_pri2_pkt_num",
    "mac_rx_pfc_pri3_pkt_num",
    "mac_rx_pfc_pri4_pkt_num",
    "mac_rx_pfc_pri5_pkt_num",
    "mac_rx_pfc_pri6_pkt_num",
    "mac_rx_pfc_pri7_pkt_num",
    "mac_tx_total_pkt_num",
    "mac_tx_total_oct_num",
    "mac_tx_good_pkt_num",
    "mac_tx_bad_pkt_num",
    "mac_tx_good_oct_num",
    "mac_tx_bad_oct_num",
    "mac_tx_uni_pkt_num",
    "mac_tx_multi_pkt_num",
    "mac_tx_broad_pkt_num",
    "mac_tx_undersize_pkt_num",
    "mac_tx_oversize_pkt_num",
    "mac_tx_64_oct_pkt_num",
    "mac_tx_65_127_oct_pkt_num",
    "mac_tx_128_255_oct_pkt_num",
    "mac_tx_256_511_oct_pkt_num",
    "mac_tx_512_1023_oct_pkt_num",
    "mac_tx_1024_1518_oct_pkt_num",
    "mac_tx_1519_2047_oct_pkt_num",
    "mac_tx_2048_4095_oct_pkt_num",
    "mac_tx_4096_8191_oct_pkt_num",
    "rsv1",
    "mac_tx_8192_9216_oct_pkt_num",
    "mac_tx_9217_12287_oct_pkt_num",
    "mac_tx_12288_16383_oct_pkt_num",
    "mac_tx_1519_max_good_oct_pkt_num",
    "mac_tx_1519_max_bad_oct_pkt_num",
    "mac_rx_total_pkt_num",
    "mac_rx_total_oct_num",
    "mac_rx_good_pkt_num",
    "mac_rx_bad_pkt_num",
    "mac_rx_good_oct_num",
    "mac_rx_bad_oct_num",
    "mac_rx_uni_pkt_num",
    "mac_rx_multi_pkt_num",
    "mac_rx_broad_pkt_num",
    "mac_rx_undersize_pkt_num",
    "mac_rx_oversize_pkt_num",
    "mac_rx_64_oct_pkt_num",
    "mac_rx_65_127_oct_pkt_num",
    "mac_rx_128_255_oct_pkt_num",
    "mac_rx_256_511_oct_pkt_num",
    "mac_rx_512_1023_oct_pkt_num",
    "mac_rx_1024_1518_oct_pkt_num",
    "mac_rx_1519_2047_oct_pkt_num",
    "mac_rx_2048_4095_oct_pkt_num",
    "mac_rx_4096_8191_oct_pkt_num",
    "rsv2",
    "mac_rx_8192_9216_oct_pkt_num",
    "mac_rx_9217_12287_oct_pkt_num",
    "mac_rx_12288_16383_oct_pkt_num",
    "mac_rx_1519_max_good_oct_pkt_num",
    "mac_rx_1519_max_bad_oct_pkt_num",
    "mac_tx_fragment_pkt_num",
    "mac_tx_undermin_pkt_num",
    "mac_tx_jabber_pkt_num",
    "mac_tx_err_all_pkt_num",
    "mac_tx_from_app_good_pkt_num",
    "mac_tx_from_app_bad_pkt_num",
    "mac_rx_fragment_pkt_num",
    "mac_rx_undermin_pkt_num",
    "mac_rx_jabber_pkt_num",
    "mac_rx_fcs_err_pkt_num",
    "mac_rx_send_app_good_pkt_num",
    "mac_rx_send_app_bad_pkt_num",
    "mac_tx_pfc_pause_pkt_num",
    "mac_rx_pfc_pause_pkt_num",
    "mac_tx_ctrl_pkt_num",
    "mac_rx_ctrl_pkt_num",
};

static int enumerate_devices(char paths[MAX_ADAPTERS][512]) {
    HDEVINFO devInfo = SetupDiGetClassDevsA(
        &GUID_DEVINTERFACE_A222_DIAG,
        NULL,
        NULL,
        DIGCF_PRESENT | DIGCF_DEVICEINTERFACE
    );
    if (devInfo == INVALID_HANDLE_VALUE) {
        return 0;
    }

    int count = 0;
    for (DWORD idx = 0; count < MAX_ADAPTERS; idx++) {
        SP_DEVICE_INTERFACE_DATA ifData;
        memset(&ifData, 0, sizeof(ifData));
        ifData.cbSize = sizeof(ifData);
        if (!SetupDiEnumDeviceInterfaces(devInfo, NULL, &GUID_DEVINTERFACE_A222_DIAG, idx, &ifData)) {
            break;
        }

        DWORD reqSize = 0;
        SetupDiGetDeviceInterfaceDetailA(devInfo, &ifData, NULL, 0, &reqSize, NULL);
        if (reqSize == 0 || reqSize > 1024) {
            continue;
        }

        DWORD detailBuf[256];
        PSP_DEVICE_INTERFACE_DETAIL_DATA_A detail = (PSP_DEVICE_INTERFACE_DETAIL_DATA_A)detailBuf;
        memset(detailBuf, 0, sizeof(detailBuf));
        detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_A);
        if (SetupDiGetDeviceInterfaceDetailA(devInfo, &ifData, detail, reqSize, NULL, NULL)) {
            strncpy_s(paths[count], 512, detail->DevicePath, _TRUNCATE);
            count++;
        }
    }

    SetupDiDestroyDeviceInfoList(devInfo);
    return count;
}

static HANDLE open_adapter(const char *path) {
    HANDLE h = CreateFileA(
        path,
        GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        NULL,
        OPEN_EXISTING,
        0,
        NULL
    );
    if (h == INVALID_HANDLE_VALUE) {
        fprintf(stderr, "Failed to open %s (err=%lu)\n", path, GetLastError());
    }
    return h;
}

static const char *media_name(UINT8 media) {
    switch (media) {
    case 1: return "FIBER";
    case 2: return "COPPER";
    case 3: return "BACKPLANE";
    default: return "UNKNOWN";
    }
}

static const char *connector_name(uint8_t conn) {
    switch (conn) {
    case 0x07: return "LC";
    case 0x0B: return "Optical pigtail";
    case 0x21: return "Copper pigtail";
    case 0x22: return "RJ45";
    case 0x23: return "No separable connector (AOC/DAC)";
    default:   return "Other";
    }
}

static double uw01_to_dbm(uint32_t val_01uw) {
    if (val_01uw == 0u) {
        return -40.0;
    }
    double mw = (double)val_01uw * 0.0001;
    return 10.0 * log10(mw);
}

static int cmd_info(const char *path, int idx) {
    HANDLE h = open_adapter(path);
    if (h == INVALID_HANDLE_VALUE) {
        return 1;
    }

    A222_DIAG_INFO info;
    DWORD bytes = 0;
    BOOL ok = DeviceIoControl(h, IOCTL_A222_GET_INFO, NULL, 0, &info, sizeof(info), &bytes, NULL);
    DWORD err = ok ? ERROR_SUCCESS : GetLastError();
    CloseHandle(h);
    if (!ok || bytes < sizeof(info)) {
        fprintf(stderr, "[%d] IOCTL_A222_GET_INFO failed (err=%lu)\n", idx, err);
        return 1;
    }
    if (info.Version != A222_DIAG_VERSION || info.Size != sizeof(info)) {
        fprintf(stderr, "[%d] IOCTL_A222_GET_INFO ABI mismatch (ver=%u size=%u)\n",
            idx, info.Version, info.Size);
        return 1;
    }

    printf("[%d] PCI 19E5:%04X (rev 0x%02X)  MACId=%u  FW=%u.%u.%u.%u\n",
        idx, info.PciDeviceId, info.HardwareRevision, info.MacId,
        (info.FirmwareVersion >> 24) & 0xFFu,
        (info.FirmwareVersion >> 16) & 0xFFu,
        (info.FirmwareVersion >> 8) & 0xFFu,
        info.FirmwareVersion & 0xFFu);
    printf("    MAC: %02x:%02x:%02x:%02x:%02x:%02x (perm %02x:%02x:%02x:%02x:%02x:%02x%s)\n",
        info.CurrentMac[0], info.CurrentMac[1], info.CurrentMac[2],
        info.CurrentMac[3], info.CurrentMac[4], info.CurrentMac[5],
        info.PermanentMac[0], info.PermanentMac[1], info.PermanentMac[2],
        info.PermanentMac[3], info.PermanentMac[4], info.PermanentMac[5],
        info.OverrideMac ? ", OVERRIDDEN" : "");
    if (info.PhyAddress < 32u) {
        printf("    Media: %s (PHY=%u)  DCB=%u  SpeedAbility=0x%04X  SpeedDuplexCfg=%u\n",
            media_name(info.MediaType), info.PhyAddress, info.DcbSupported,
            info.SpeedAbility, info.ConfiguredSpeedDuplex);
    } else {
        printf("    Media: %s (PHY=none)  DCB=%u  SpeedAbility=0x%04X  SpeedDuplexCfg=%u\n",
            media_name(info.MediaType), info.DcbSupported,
            info.SpeedAbility, info.ConfiguredSpeedDuplex);
    }
    printf("    Link: %s  %u Mbps %s  Pause(tx=%u rx=%u cfg=%u)\n",
        info.LinkUp ? "UP" : "DOWN",
        info.CurrentSpeedMbps,
        info.FullDuplex ? "Full" : "Half",
        info.TxPauseEnabled, info.RxPauseEnabled, info.ConfiguredFlowControl);
    printf("    Queues: %u/%u  MTU=%u  RxBuf=%u  HW_GRO=%u  IntMod=%u(ITR=%u GL=0x%X/%uus)\n",
        info.ActiveQueueCount, info.TqpNum, info.MtuSize, info.RxBufSize, info.HwGroEnabled,
        info.IntModerationEnabled, info.IntModerationRate, info.IntGlRegVal, info.IntGlRegVal * 2u);
    if (info.MediaType == 1) {
        printf("    SFP(0x7104): active=%u Mbps ability=0x%08X modType=0x%X fec=%u(cap=0x%X) an=%u(cap=%u) lanes=%u\n",
            info.SfpActiveSpeed, info.SfpSpeedAbility, info.SfpModuleType,
            info.SfpActiveFec, info.SfpFecAbility, info.SfpAutoneg, info.SfpAutonegAbility, info.SfpLaneNum);
    }
    return 0;
}

static int cmd_stats(const char *path, int idx, int show_all) {
    HANDLE h = open_adapter(path);
    if (h == INVALID_HANDLE_VALUE) {
        return 1;
    }

    A222_DIAG_HW_STATS st;
    DWORD bytes = 0;
    BOOL ok = DeviceIoControl(h, IOCTL_A222_GET_HW_STATS, NULL, 0, &st, sizeof(st), &bytes, NULL);
    DWORD err = ok ? ERROR_SUCCESS : GetLastError();
    CloseHandle(h);
    if (!ok || bytes < sizeof(st)) {
        fprintf(stderr, "[%d] IOCTL_A222_GET_HW_STATS failed (err=%lu)\n", idx, err);
        return 1;
    }
    if (st.Version != A222_DIAG_VERSION || st.Size != sizeof(st)) {
        fprintf(stderr, "[%d] IOCTL_A222_GET_HW_STATS ABI mismatch (ver=%u size=%u)\n",
            idx, st.Version, st.Size);
        return 1;
    }

    printf("[%d] HNS3 HW MAC Stats (%u counters):\n", idx, st.MacStatsCount);
    for (UINT32 i = 0; i < st.MacStatsCount && i < HNS3_MAC_STATS_MAX_V1; i++) {
        if (!show_all && st.MacStats[i] == 0) {
            continue;
        }
        if (strcmp(kMacStatNames[i], "rsv0") == 0 ||
            strcmp(kMacStatNames[i], "rsv1") == 0 ||
            strcmp(kMacStatNames[i], "rsv2") == 0) {
            continue;
        }
        printf("    [%02u] %-34s %llu\n", i, kMacStatNames[i], (unsigned long long)st.MacStats[i]);
    }

    printf("[%d] Per-TQP HW Packet Counters (%u TQPs):\n", idx, st.TqpCount);
    for (UINT32 q = 0; q < st.TqpCount && q < A222_DIAG_MAX_QUEUES; q++) {
        printf("    TQP %u: tx_pkts=%-16llu rx_pkts=%llu\n",
            q, (unsigned long long)st.TqpTxHwPkts[q], (unsigned long long)st.TqpRxHwPkts[q]);
    }
    return 0;
}

static int cmd_sfp(const char *path, int idx, int show_raw) {
    HANDLE h = open_adapter(path);
    if (h == INVALID_HANDLE_VALUE) {
        return 1;
    }

    A222_DIAG_SFP_EEPROM sfp;
    DWORD bytes = 0;
    BOOL ok = DeviceIoControl(h, IOCTL_A222_GET_SFP_EEPROM, NULL, 0, &sfp, sizeof(sfp), &bytes, NULL);
    DWORD err = ok ? ERROR_SUCCESS : GetLastError();
    CloseHandle(h);
    if (!ok || bytes < sizeof(sfp)) {
        fprintf(stderr, "[%d] IOCTL_A222_GET_SFP_EEPROM failed (err=%lu)\n", idx, err);
        return 1;
    }
    if (sfp.Version != A222_DIAG_VERSION || sfp.Size != sizeof(sfp)) {
        fprintf(stderr, "[%d] IOCTL_A222_GET_SFP_EEPROM ABI mismatch (ver=%u size=%u)\n",
            idx, sfp.Version, sfp.Size);
        return 1;
    }
    if (sfp.EepromLen > A222_DIAG_SFP_MAX_EEPROM) {
        sfp.EepromLen = A222_DIAG_SFP_MAX_EEPROM;
    }

    printf("[%d] Media=%s  Present=%u  EepromLen=%u\n",
        idx, media_name(sfp.MediaType), sfp.Present, sfp.EepromLen);
    if (sfp.MediaType != 1) {
        printf("    Not an optical/SFP port.\n");
        return 0;
    }
    printf("    0x7104 Active=%u Mbps  Ability=0x%08X  ModType=0x%X  FEC=%u(cap=0x%X)  AN=%u(cap=%u)\n",
        sfp.SfpActiveSpeed, sfp.SfpSpeedAbility, sfp.SfpModuleType,
        sfp.SfpActiveFec, sfp.SfpFecAbility, sfp.SfpAutoneg, sfp.SfpAutonegAbility);

    if (!sfp.Present || sfp.EepromLen < 96u) {
        printf("    No SFP module EEPROM present.\n");
        return 0;
    }

    hns3_sfp_parsed_t p;
    if (hns3_sfp_parse_sff8472(sfp.Eeprom, sfp.EepromLen, &p)) {
        printf("    Identifier : 0x%02X  Connector: 0x%02X (%s)\n",
            p.identifier, p.connector, connector_name(p.connector));
        printf("    Vendor     : %s (OUI %02X:%02X:%02X)\n",
            p.vendor_name, p.vendor_oui[0], p.vendor_oui[1], p.vendor_oui[2]);
        printf("    Part Number: %s (Rev %s)\n", p.part_number, p.vendor_rev);
        printf("    Serial     : %s (Date %s)\n", p.serial_number, p.date_code);
        if (p.wavelength_nm > 0u) {
            printf("    Nominal    : %u Mbps  Wavelength: %u nm\n",
                p.nominal_bitrate_mbps, p.wavelength_nm);
        } else {
            printf("    Nominal    : %u Mbps  Media: Passive/Active Copper\n",
                p.nominal_bitrate_mbps);
        }
        if (p.ddm_valid) {
            printf("    DDM (SFF-8472 rev 0x%02X, %s cal):\n",
                p.sff8472_rev, p.ddm_ext_cal ? "external" : "internal");
            printf("      Temperature : %.2f C\n", (double)p.temp_millic / 1000.0);
            printf("      Vcc         : %.4f V\n", (double)p.vcc_uv / 1000000.0);
            printf("      TX Bias     : %.3f mA\n", (double)p.tx_bias_ua / 1000.0);
            printf("      TX Power    : %.2f dBm (%.1f uW)\n",
                uw01_to_dbm(p.tx_power_01uw), (double)p.tx_power_01uw * 0.1);
            printf("      RX Power    : %.2f dBm (%.1f uW)\n",
                uw01_to_dbm(p.rx_power_01uw), (double)p.rx_power_01uw * 0.1);
            printf("      Status/Flags: ctrl=0x%02X (TX_FAULT=%u RX_LOS=%u) alarms=0x%04X warns=0x%04X\n",
                p.status_ctrl,
                (p.status_ctrl >> 2) & 1u,
                (p.status_ctrl >> 1) & 1u,
                p.alarm_flags,
                p.warning_flags);
        } else {
            printf("    DDM        : Not available (diagMon=0x%02X)\n", p.diag_mon_type);
        }
    }

    if (show_raw) {
        printf("    Raw EEPROM (%u bytes):\n", sfp.EepromLen);
        for (UINT16 off = 0; off < sfp.EepromLen; off += 16u) {
            printf("      %04X:", off);
            for (UINT16 j = 0; j < 16u && (off + j) < sfp.EepromLen; j++) {
                printf(" %02X", sfp.Eeprom[off + j]);
            }
            printf("\n");
        }
    }
    return 0;
}

static void usage(void) {
    printf("Usage: a222diag [info | stats [idx] [--all] | sfp [idx] [--raw]]\n");
}

int main(int argc, char **argv) {
    char paths[MAX_ADAPTERS][512];
    int count = enumerate_devices(paths);
    if (count <= 0) {
        fprintf(stderr, "No a222 diagnostic interfaces found.\n");
        return 1;
    }

    const char *cmd = (argc >= 2) ? argv[1] : "info";
    int target_idx = -1;
    int flag = 0;

    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--all") == 0 || strcmp(argv[i], "--raw") == 0) {
            flag = 1;
        } else {
            char *endp = NULL;
            long val = strtol(argv[i], &endp, 10);
            if (argv[i][0] == '\0' || endp == NULL || *endp != '\0' || val < 0 || val >= MAX_ADAPTERS) {
                usage();
                return 1;
            }
            target_idx = (int)val;
        }
    }

    if (target_idx >= count) {
        fprintf(stderr, "Adapter index %d out of range (found %d)\n", target_idx, count);
        return 1;
    }

    int start = (target_idx >= 0) ? target_idx : 0;
    int end = (target_idx >= 0) ? (target_idx + 1) : count;
    int rc = 0;

    for (int i = start; i < end; i++) {
        if (strcmp(cmd, "info") == 0) {
            rc |= cmd_info(paths[i], i);
        } else if (strcmp(cmd, "stats") == 0) {
            rc |= cmd_stats(paths[i], i, flag);
        } else if (strcmp(cmd, "sfp") == 0) {
            rc |= cmd_sfp(paths[i], i, flag);
        } else {
            usage();
            return 1;
        }
    }

    return rc;
}
