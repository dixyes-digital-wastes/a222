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

#include "../include/a222_ioctl.h"
#include "../a222/a222_proto.h"

#define A222_DIAG_MAX_ADAPTERS 16
#define A222_DIAG_PATH_LEN     512

static const char *const kMacStatNames[] = {
    "TxMacPauseFrames",
    "RxMacPauseFrames",
    NULL, /* Reserved slot 2 */
    "TxPfcPri0Frames",
    "TxPfcPri1Frames",
    "TxPfcPri2Frames",
    "TxPfcPri3Frames",
    "TxPfcPri4Frames",
    "TxPfcPri5Frames",
    "TxPfcPri6Frames",
    "TxPfcPri7Frames",
    "RxPfcPri0Frames",
    "RxPfcPri1Frames",
    "RxPfcPri2Frames",
    "RxPfcPri3Frames",
    "RxPfcPri4Frames",
    "RxPfcPri5Frames",
    "RxPfcPri6Frames",
    "RxPfcPri7Frames",
    "TxTotalFrames",
    "TxTotalBytes",
    "TxGoodFrames",
    "TxBadFrames",
    "TxGoodBytes",
    "TxBadBytes",
    "TxUnicastFrames",
    "TxMulticastFrames",
    "TxBroadcastFrames",
    "TxUndersizeFrames",
    "TxOversizeFrames",
    "TxFrames64B",
    "TxFrames65To127B",
    "TxFrames128To255B",
    "TxFrames256To511B",
    "TxFrames512To1023B",
    "TxFrames1024To1518B",
    "TxFrames1519To2047B",
    "TxFrames2048To4095B",
    "TxFrames4096To8191B",
    NULL, /* Reserved slot 39 */
    "TxFrames8192To9216B",
    "TxFrames9217To12287B",
    "TxFrames12288To16383B",
    "TxFrames1519ToMaxGood",
    "TxFrames1519ToMaxBad",
    "RxTotalFrames",
    "RxTotalBytes",
    "RxGoodFrames",
    "RxBadFrames",
    "RxGoodBytes",
    "RxBadBytes",
    "RxUnicastFrames",
    "RxMulticastFrames",
    "RxBroadcastFrames",
    "RxUndersizeFrames",
    "RxOversizeFrames",
    "RxFrames64B",
    "RxFrames65To127B",
    "RxFrames128To255B",
    "RxFrames256To511B",
    "RxFrames512To1023B",
    "RxFrames1024To1518B",
    "RxFrames1519To2047B",
    "RxFrames2048To4095B",
    "RxFrames4096To8191B",
    NULL, /* Reserved slot 65 */
    "RxFrames8192To9216B",
    "RxFrames9217To12287B",
    "RxFrames12288To16383B",
    "RxFrames1519ToMaxGood",
    "RxFrames1519ToMaxBad",
    "TxFragmentFrames",
    "TxBelowMinFrames",
    "TxJabberFrames",
    "TxErrorFrames",
    "TxHostGoodFrames",
    "TxHostBadFrames",
    "RxFragmentFrames",
    "RxBelowMinFrames",
    "RxJabberFrames",
    "RxFcsErrorFrames",
    "RxToHostGoodFrames",
    "RxToHostBadFrames",
    "TxPfcPauseFrames",
    "RxPfcPauseFrames",
    "TxControlFrames",
    "RxControlFrames",
};

A222_STATIC_ASSERT(
    sizeof(kMacStatNames) / sizeof(kMacStatNames[0]) == A222_MAC_STATS_MAX_V1,
    "kMacStatNames must match A222_MAC_STATS_MAX_V1"
);

static int EnumerateDevices(char paths[A222_DIAG_MAX_ADAPTERS][A222_DIAG_PATH_LEN]) {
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
    for (DWORD idx = 0u; count < A222_DIAG_MAX_ADAPTERS; idx++) {
        SP_DEVICE_INTERFACE_DATA ifData;
        memset(&ifData, 0, sizeof(ifData));
        ifData.cbSize = (DWORD)sizeof(ifData);
        if (!SetupDiEnumDeviceInterfaces(devInfo, NULL, &GUID_DEVINTERFACE_A222_DIAG, idx, &ifData)) {
            break;
        }

        DWORD reqSize = 0u;
        SetupDiGetDeviceInterfaceDetailA(devInfo, &ifData, NULL, 0u, &reqSize, NULL);
        if (reqSize == 0u || reqSize > 1024u) {
            continue;
        }

        DWORD detailBuf[256];
        PSP_DEVICE_INTERFACE_DETAIL_DATA_A detail = (PSP_DEVICE_INTERFACE_DETAIL_DATA_A)detailBuf;
        memset(detailBuf, 0, sizeof(detailBuf));
        detail->cbSize = (DWORD)sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_A);
        if (SetupDiGetDeviceInterfaceDetailA(devInfo, &ifData, detail, reqSize, NULL, NULL)) {
            strncpy_s(paths[count], A222_DIAG_PATH_LEN, detail->DevicePath, _TRUNCATE);
            count++;
        }
    }

    SetupDiDestroyDeviceInfoList(devInfo);
    return count;
}

static HANDLE OpenAdapter(const char *path) {
    HANDLE handle = CreateFileA(
        path,
        GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        NULL,
        OPEN_EXISTING,
        0u,
        NULL
    );
    if (handle == INVALID_HANDLE_VALUE) {
        fprintf(stderr, "Failed to open %s (err=%lu)\n", path, GetLastError());
    }
    return handle;
}

static const char *GetMediaName(UINT8 media) {
    switch (media) {
    case A222_MEDIA_FIBER:  return "FIBER";
    case A222_MEDIA_COPPER: return "COPPER";
    case 3u:                return "BACKPLANE";
    default:                return "UNKNOWN";
    }
}

static const char *GetConnectorName(uint8_t conn) {
    switch (conn) {
    case 0x07u: return "LC";
    case 0x0Bu: return "Optical pigtail";
    case 0x21u: return "Copper pigtail";
    case 0x22u: return "RJ45";
    case 0x23u: return "No separable connector (AOC/DAC)";
    default:    return "Other";
    }
}

static double TenthUwToDbm(uint32_t valTenthUw) {
    if (valTenthUw == 0u) {
        return -40.0;
    }
    double mw = (double)valTenthUw * 0.0001;
    return 10.0 * log10(mw);
}

static int CmdInfo(const char *path, int idx) {
    HANDLE handle = OpenAdapter(path);
    if (handle == INVALID_HANDLE_VALUE) {
        return 1;
    }

    A222_DIAG_INFO info;
    DWORD bytes = 0u;
    BOOL ok = DeviceIoControl(handle, IOCTL_A222_GET_INFO, NULL, 0u, &info, (DWORD)sizeof(info), &bytes, NULL);
    DWORD err = ok ? ERROR_SUCCESS : GetLastError();
    CloseHandle(handle);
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
            GetMediaName(info.MediaType), info.PhyAddress, info.DcbSupported,
            info.SpeedAbility, info.ConfiguredSpeedDuplex);
    } else {
        printf("    Media: %s (PHY=none)  DCB=%u  SpeedAbility=0x%04X  SpeedDuplexCfg=%u\n",
            GetMediaName(info.MediaType), info.DcbSupported,
            info.SpeedAbility, info.ConfiguredSpeedDuplex);
    }
    printf("    Link: %s  %u Mbps %s  Pause(tx=%u rx=%u cfg=%u)\n",
        info.LinkUp ? "UP" : "DOWN",
        info.CurrentSpeedMbps,
        info.FullDuplex ? "Full" : "Half",
        info.TxPauseEnabled, info.RxPauseEnabled, info.ConfiguredFlowControl);
    printf("    Queues: %u/%u  MTU=%u  RxBuf=%u  HwGro=%u  IntMod=%u(ITR=%u GL=0x%X/%uus)\n",
        info.ActiveQueueCount, info.TqpNum, info.MtuSize, info.RxBufSize, info.HwGroEnabled,
        info.IntModerationEnabled, info.IntModerationRate, info.IntGlRegVal, info.IntGlRegVal * 2u);
    if (info.MediaType == A222_MEDIA_FIBER) {
        printf("    SFP(0x7104): active=%u Mbps ability=0x%08X modType=0x%X fec=%u(cap=0x%X) an=%u(cap=%u) lanes=%u\n",
            info.SfpActiveSpeed, info.SfpSpeedAbility, info.SfpModuleType,
            info.SfpActiveFec, info.SfpFecAbility, info.SfpAutoneg, info.SfpAutonegAbility, info.SfpLaneNum);
    }
    return 0;
}

static int CmdStats(const char *path, int idx, int showAll) {
    HANDLE handle = OpenAdapter(path);
    if (handle == INVALID_HANDLE_VALUE) {
        return 1;
    }

    A222_DIAG_HW_STATS stats;
    DWORD bytes = 0u;
    BOOL ok = DeviceIoControl(handle, IOCTL_A222_GET_HW_STATS, NULL, 0u, &stats, (DWORD)sizeof(stats), &bytes, NULL);
    DWORD err = ok ? ERROR_SUCCESS : GetLastError();
    CloseHandle(handle);
    if (!ok || bytes < sizeof(stats)) {
        fprintf(stderr, "[%d] IOCTL_A222_GET_HW_STATS failed (err=%lu)\n", idx, err);
        return 1;
    }
    if (stats.Version != A222_DIAG_VERSION || stats.Size != sizeof(stats)) {
        fprintf(stderr, "[%d] IOCTL_A222_GET_HW_STATS ABI mismatch (ver=%u size=%u)\n",
            idx, stats.Version, stats.Size);
        return 1;
    }

    UINT32 statLimit = stats.MacStatsCount;
    if (statLimit > A222_MAC_STATS_MAX_V2) {
        statLimit = A222_MAC_STATS_MAX_V2;
    }
    if (statLimit > A222_DIAG_MAX_MAC_STATS) {
        statLimit = A222_DIAG_MAX_MAC_STATS;
    }

    printf("[%d] A222 HW MAC Stats (%u counters):\n", idx, statLimit);
    for (UINT32 i = 0u; i < statLimit; i++) {
        const char *label = (i < A222_MAC_STATS_MAX_V1) ? kMacStatNames[i] : NULL;
        if (label == NULL) {
            continue;
        }
        if (!showAll && stats.MacStats[i] == 0ULL) {
            continue;
        }
        printf("    [%02u] %-28s %llu\n", i, label, (unsigned long long)stats.MacStats[i]);
    }

    printf("[%d] Per-TQP HW Packet Counters (%u TQPs):\n", idx, stats.TqpCount);
    for (UINT32 q = 0u; q < stats.TqpCount && q < A222_DIAG_MAX_QUEUES; q++) {
        printf("    TQP %u: TxPkts=%-16llu RxPkts=%llu\n",
            q, (unsigned long long)stats.TqpTxHwPkts[q], (unsigned long long)stats.TqpRxHwPkts[q]);
    }
    return 0;
}

static int CmdSfp(const char *path, int idx, int showRaw) {
    HANDLE handle = OpenAdapter(path);
    if (handle == INVALID_HANDLE_VALUE) {
        return 1;
    }

    A222_DIAG_SFP_EEPROM sfp;
    DWORD bytes = 0u;
    BOOL ok = DeviceIoControl(handle, IOCTL_A222_GET_SFP_EEPROM, NULL, 0u, &sfp, (DWORD)sizeof(sfp), &bytes, NULL);
    DWORD err = ok ? ERROR_SUCCESS : GetLastError();
    CloseHandle(handle);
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
        idx, GetMediaName(sfp.MediaType), sfp.Present, sfp.EepromLen);
    if (sfp.MediaType != A222_MEDIA_FIBER) {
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

    A222SfpParsed parsed;
    if (A222SfpParseSff8472(sfp.Eeprom, sfp.EepromLen, &parsed)) {
        printf("    Identifier : 0x%02X  Connector: 0x%02X (%s)\n",
            parsed.Identifier, parsed.Connector, GetConnectorName(parsed.Connector));
        printf("    Vendor     : %s (OUI %02X:%02X:%02X)\n",
            parsed.VendorName, parsed.VendorOui[0], parsed.VendorOui[1], parsed.VendorOui[2]);
        printf("    Part Number: %s (Rev %s)\n", parsed.PartNumber, parsed.VendorRev);
        printf("    Serial     : %s (Date %s)\n", parsed.SerialNumber, parsed.DateCode);
        if (parsed.WavelengthNm > 0u) {
            printf("    Nominal    : %u Mbps  Wavelength: %u nm\n",
                parsed.NominalBitrateMbps, parsed.WavelengthNm);
        } else {
            printf("    Nominal    : %u Mbps  Media: Passive/Active Copper\n",
                parsed.NominalBitrateMbps);
        }
        if (parsed.DdmValid) {
            printf("    DDM (SFF-8472 rev 0x%02X, %s cal):\n",
                parsed.Sff8472Rev, parsed.DdmExtCal ? "external" : "internal");
            printf("      Temperature : %.2f C\n", (double)parsed.TempMilliC / 1000.0);
            printf("      Vcc         : %.4f V\n", (double)parsed.VccUv / 1000000.0);
            printf("      TX Bias     : %.3f mA\n", (double)parsed.TxBiasUa / 1000.0);
            printf("      TX Power    : %.2f dBm (%.1f uW)\n",
                TenthUwToDbm(parsed.TxPowerTenthUw), (double)parsed.TxPowerTenthUw * 0.1);
            printf("      RX Power    : %.2f dBm (%.1f uW)\n",
                TenthUwToDbm(parsed.RxPowerTenthUw), (double)parsed.RxPowerTenthUw * 0.1);
            printf("      Status/Flags: ctrl=0x%02X (TxFault=%u RxLos=%u) alarms=0x%04X warns=0x%04X\n",
                parsed.StatusCtrl,
                (parsed.StatusCtrl >> 2) & 1u,
                (parsed.StatusCtrl >> 1) & 1u,
                parsed.AlarmFlags,
                parsed.WarningFlags);
        } else {
            printf("    DDM        : Not available (diagMon=0x%02X)\n", parsed.DiagMonType);
        }
    }

    if (showRaw) {
        printf("    Raw EEPROM (%u bytes):\n", sfp.EepromLen);
        for (UINT32 off = 0u; off < sfp.EepromLen; off += 16u) {
            printf("      %04X:", off);
            for (UINT32 j = 0u; j < 16u && (off + j) < sfp.EepromLen; j++) {
                printf(" %02X", sfp.Eeprom[off + j]);
            }
            printf("\n");
        }
    }
    return 0;
}

static void PrintUsage(void) {
    printf("Usage: a222diag [info | stats [idx] [--all] | sfp [idx] [--raw]]\n");
}

int main(int argc, char **argv) {
    char paths[A222_DIAG_MAX_ADAPTERS][A222_DIAG_PATH_LEN];
    int count = EnumerateDevices(paths);
    if (count <= 0) {
        fprintf(stderr, "No a222 diagnostic interfaces found.\n");
        return 1;
    }

    const char *cmd = (argc >= 2) ? argv[1] : "info";
    int targetIdx = -1;
    int flag = 0;

    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--all") == 0 || strcmp(argv[i], "--raw") == 0) {
            flag = 1;
        } else {
            char *endPtr = NULL;
            long val = strtol(argv[i], &endPtr, 10);
            if (argv[i][0] == '\0' || endPtr == NULL || *endPtr != '\0' ||
                val < 0 || val >= A222_DIAG_MAX_ADAPTERS) {
                PrintUsage();
                return 1;
            }
            targetIdx = (int)val;
        }
    }

    if (targetIdx >= count) {
        fprintf(stderr, "Adapter index %d out of range (found %d)\n", targetIdx, count);
        return 1;
    }

    int start = (targetIdx >= 0) ? targetIdx : 0;
    int end = (targetIdx >= 0) ? (targetIdx + 1) : count;
    int rc = 0;

    for (int i = start; i < end; i++) {
        if (strcmp(cmd, "info") == 0) {
            rc |= CmdInfo(paths[i], i);
        } else if (strcmp(cmd, "stats") == 0) {
            rc |= CmdStats(paths[i], i, flag);
        } else if (strcmp(cmd, "sfp") == 0) {
            rc |= CmdSfp(paths[i], i, flag);
        } else {
            PrintUsage();
            return 1;
        }
    }

    return rc;
}
