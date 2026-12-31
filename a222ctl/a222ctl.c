// SPDX-License-Identifier: MIT

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winioctl.h>
#include <setupapi.h>
#include <initguid.h>
#include <devguid.h>

#include <errno.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "a222_ioctl.h"
#include "a222pll_ioctl.h"
#include "a222_sfp.h"

#define A222_DIAG_MAX_ADAPTERS 16
#define A222_DIAG_PATH_LEN     512
#define A222_INSTALLFLAG_FORCE 0x00000001u

typedef BOOL (WINAPI *PFN_UPDATE_DRIVER_FOR_PNP_W)(
    HWND hwndParent,
    LPCWSTR hardwareId,
    LPCWSTR fullInfPath,
    DWORD installFlags,
    PBOOL rebootRequired
);

static HANDLE volatile gPllHoldStopEvent = NULL;
static HANDLE volatile gLedStopEvent = NULL;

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
    sizeof(kMacStatNames) / sizeof(kMacStatNames[0]) == A222_DIAG_MAC_STATS_V1,
    "kMacStatNames must match A222_DIAG_MAC_STATS_V1"
);

static int EnumerateInterfacePaths(
    const GUID *interfaceGuid,
    char paths[A222_DIAG_MAX_ADAPTERS][A222_DIAG_PATH_LEN],
    int maxCount
) {
    HDEVINFO devInfo = SetupDiGetClassDevsA(
        interfaceGuid,
        NULL,
        NULL,
        DIGCF_PRESENT | DIGCF_DEVICEINTERFACE
    );
    if (devInfo == INVALID_HANDLE_VALUE) {
        return 0;
    }

    int count = 0;
    for (DWORD idx = 0u; count < maxCount; idx++) {
        SP_DEVICE_INTERFACE_DATA ifData;
        memset(&ifData, 0, sizeof(ifData));
        ifData.cbSize = (DWORD)sizeof(ifData);
        if (!SetupDiEnumDeviceInterfaces(devInfo, NULL, interfaceGuid, idx, &ifData)) {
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
            if (strlen(detail->DevicePath) < A222_DIAG_PATH_LEN) {
                strcpy_s(paths[count], A222_DIAG_PATH_LEN, detail->DevicePath);
                count++;
            }
        }
    }

    SetupDiDestroyDeviceInfoList(devInfo);
    return count;
}

static HANDLE OpenDevicePath(const char *path, DWORD desiredAccess) {
    HANDLE handle = CreateFileA(
        path,
        desiredAccess,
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

static const char *GetItrName(UINT8 itr) {
    switch (itr) {
    case A222_DIAG_ITR_OFF:      return "Off";
    case A222_DIAG_ITR_MINIMAL:  return "Minimal";
    case A222_DIAG_ITR_LOW:      return "Low";
    case A222_DIAG_ITR_MEDIUM:   return "Medium";
    case A222_DIAG_ITR_HIGH:     return "High";
    case A222_DIAG_ITR_EXTREME:  return "Extreme";
    case A222_DIAG_ITR_ADAPTIVE: return "Adaptive";
    default:                     return "Unknown";
    }
}

static const char *GetRasModuleName(UINT8 mod) {
    static const char *const kNames[A222_DIAG_RAS_MOD_COUNT] = {
        "COMMON", "IGU_EGU", "PPP", "PPU", "SSU",
        "TM_SCH", "TM_QCN", "MAC", "NCSI", "ROCEE"
    };
    return (mod < A222_DIAG_RAS_MOD_COUNT) ? kNames[mod] : "UNKNOWN";
}

static const char *GetRasSourceName(UINT8 src) {
    switch (src) {
    case A222_DIAG_RAS_SRC_MPF_RAS:   return "MPF_RAS";
    case A222_DIAG_RAS_SRC_PF_RAS:    return "PF_RAS";
    case A222_DIAG_RAS_SRC_MPF_MSIX:  return "MPF_MSIX";
    case A222_DIAG_RAS_SRC_PF_MSIX:   return "PF_MSIX";
    case A222_DIAG_RAS_SRC_MAC_TNL:   return "MAC_TNL";
    case A222_DIAG_RAS_SRC_ROCEE_RAS: return "ROCEE_RAS";
    default:                          return "UNKNOWN";
    }
}

static const char *GetRasResetLevelName(UINT8 level) {
    switch (level) {
    case A222_DIAG_RAS_RESET_NONE:   return "NONE";
    case A222_DIAG_RAS_RESET_FUNC:   return "FUNC_RESET";
    case A222_DIAG_RAS_RESET_GLOBAL: return "GLOBAL_RESET";
    default:                         return "UNKNOWN";
    }
}

static const char *GetRasRegName(UINT32 regIndex) {
    static const char *const kRegs[] = {
        "UNKNOWN_REG",
        "IMP_TCM_ECC_INT_STS",
        "CMDQ_MEM_ECC_INT_STS",
        "IMP_RD_POISON_INT_STS",
        "TQP_INT_ECC_INT_STS",
        "MSIX_ECC_INT_STS",
        "SSU_ECC_MULTI_BIT_INT_0",
        "SSU_ECC_MULTI_BIT_INT_1",
        "SSU_COMMON_ERR_INT",
        "IGU_INT_STS",
        "PPP_MPF_ABNORMAL_INT_ST1",
        "PPP_MPF_ABNORMAL_INT_ST3",
        "PPU_MPF_ABNORMAL_INT_ST1",
        "PPU_MPF_ABNORMAL_INT_ST2",
        "PPU_MPF_ABNORMAL_INT_ST3",
        "TM_SCH_RINT",
        "QCN_FIFO_RINT",
        "QCN_ECC_RINT",
        "NCSI_ECC_INT_RPT",
        "SSU_PORT_BASED_ERR_INT",
        "SSU_FIFO_OVERFLOW_INT",
        "SSU_ETS_TCG_INT",
        "IGU_EGU_TNL_INT_STS",
        "PPU_PF_ABNORMAL_INT_ST0",
        "MAC_AFIFO_TNL_INT_R",
        "PPP_PF_ABNORMAL_INT_ST0",
        "MAC_TNL_INT_STS",
        "ROCEE_RAS_INT_STS"
    };
    return (regIndex < (UINT32)(sizeof(kRegs) / sizeof(kRegs[0]))) ? kRegs[regIndex] : "UNKNOWN_REG";
}

static const char *GetMediaName(UINT8 media) {
    switch (media) {
    case A222_DIAG_MEDIA_FIBER:     return "FIBER";
    case A222_DIAG_MEDIA_COPPER:    return "COPPER";
    case A222_DIAG_MEDIA_BACKPLANE: return "BACKPLANE";
    default:                        return "UNKNOWN";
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
    HANDLE handle = OpenDevicePath(path, GENERIC_READ);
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
    printf("    Queues: %u/%u  MTU=%u  RxBuf=%u  HwGro=%u  IntMod=%u(ITR=%u (%s), GL0=%uus / GL1=%uus)\n",
        info.ActiveQueueCount, info.TqpNum, info.MtuSize, info.RxBufSize, info.HwGroEnabled,
        info.IntModerationEnabled, info.IntModerationRate, GetItrName(info.IntModerationRate),
        (unsigned int)info.RxGlReg * 2u, (unsigned int)info.TxGlReg * 2u);
    if (info.MediaType == A222_DIAG_MEDIA_FIBER) {
        printf("    SFP(0x7104): active=%u Mbps ability=0x%08X modType=0x%X fec=%u(cap=0x%X) an=%u(cap=%u) lanes=%u\n",
            info.SfpActiveSpeed, info.SfpSpeedAbility, info.SfpModuleType,
            info.SfpActiveFec, info.SfpFecAbility, info.SfpAutoneg, info.SfpAutonegAbility, info.SfpLaneNum);
    }
    return 0;
}

static int CmdStats(const char *path, int idx, int showAll) {
    HANDLE handle = OpenDevicePath(path, GENERIC_READ);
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
    if (statLimit > A222_DIAG_MAX_MAC_STATS) {
        statLimit = A222_DIAG_MAX_MAC_STATS;
    }

    printf("[%d] A222 HW MAC Stats (%u counters):\n", idx, statLimit);
    for (UINT32 i = 0u; i < statLimit; i++) {
        const char *label = (i < A222_DIAG_MAC_STATS_V1) ? kMacStatNames[i] : NULL;
        if (label == NULL) {
            continue;
        }
        if (!showAll && stats.MacStats[i] == 0ULL) {
            continue;
        }
        printf("    [%02u] %-28s %llu\n", i, label, (unsigned long long)stats.MacStats[i]);
    }

    UINT32 tqpLimit = stats.TqpCount;
    if (tqpLimit > A222_DIAG_MAX_QUEUES) {
        tqpLimit = A222_DIAG_MAX_QUEUES;
    }

    printf("[%d] Per-TQP HW Packet Counters (%u TQPs):\n", idx, tqpLimit);
    for (UINT32 q = 0u; q < tqpLimit; q++) {
        printf("    TQP %u: TxPkts=%-16llu RxPkts=%llu\n",
            q, (unsigned long long)stats.TqpTxHwPkts[q], (unsigned long long)stats.TqpRxHwPkts[q]);
    }
    return 0;
}

static int CmdSfp(const char *path, int idx, int showRaw) {
    HANDLE handle = OpenDevicePath(path, GENERIC_READ);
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
    if (sfp.MediaType != A222_DIAG_MEDIA_FIBER) {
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

static int CmdRas(const char *path, int idx) {
    HANDLE handle = OpenDevicePath(path, GENERIC_READ);
    if (handle == INVALID_HANDLE_VALUE) {
        return 1;
    }

    A222_DIAG_RAS_LOG ras;
    memset(&ras, 0, sizeof(ras));
    DWORD bytes = 0u;
    BOOL ok = DeviceIoControl(handle, IOCTL_A222_GET_RAS_LOG, NULL, 0u, &ras, (DWORD)sizeof(ras), &bytes, NULL);
    DWORD err = ok ? ERROR_SUCCESS : GetLastError();
    CloseHandle(handle);
    if (!ok || bytes < sizeof(ras)) {
        fprintf(stderr, "[%d] IOCTL_A222_GET_RAS_LOG failed (err=%lu)\n", idx, err);
        return 1;
    }
    if (ras.Version != A222_DIAG_VERSION || ras.Size != sizeof(ras)) {
        fprintf(stderr, "[%d] IOCTL_A222_GET_RAS_LOG ABI mismatch (ver=%u size=%u)\n",
            idx, ras.Version, ras.Size);
        return 1;
    }

    printf("[%d] RAS / MSI-X Hardware Error Log:\n", idx);
    printf("    Enabled    : %s  (RAS BD: MPF=%u PF=%u | MSI-X BD: MPF=%u PF=%u)\n",
        ras.Enabled ? "yes" : "no",
        ras.MpfRasBdNum, ras.PfRasBdNum, ras.MpfMsixBdNum, ras.PfMsixBdNum);
    printf("    Totals     : total=%llu  nonFatal=%llu  funcReset=%llu  globalReset=%llu\n",
        (unsigned long long)ras.TotalEvents,
        (unsigned long long)ras.NonFatalCount,
        (unsigned long long)ras.FuncResetCount,
        (unsigned long long)ras.GlobalResetCount);
    printf("    LastMasks  : MPF_RAS=0x%08X  PF_RAS=0x%08X  MSIX=0x%08X\n",
        ras.LastMpfRasMask, ras.LastPfRasMask, ras.LastMsixMask);

    int anyMod = 0;
    for (UINT8 m = 0u; m < A222_DIAG_RAS_MOD_COUNT; m++) {
        if (ras.ModuleCounts[m] != 0ULL) {
            if (!anyMod) {
                printf("    ByModule   :");
                anyMod = 1;
            }
            printf(" %s=%llu", GetRasModuleName(m), (unsigned long long)ras.ModuleCounts[m]);
        }
    }
    if (anyMod) {
        printf("\n");
    }

    UINT32 count = (ras.Count > A222_DIAG_RAS_LOG_CAPACITY) ? A222_DIAG_RAS_LOG_CAPACITY : ras.Count;
    if (count == 0u) {
        printf("    Events     : (none)\n");
        return 0;
    }

    printf("    Recent Events (%u):\n", count);
    UINT32 oldestIdx = ((ras.Head % A222_DIAG_RAS_LOG_CAPACITY) + A222_DIAG_RAS_LOG_CAPACITY - count) %
                       A222_DIAG_RAS_LOG_CAPACITY;
    for (UINT32 i = 0u; i < count; i++) {
        const A222_DIAG_RAS_EVENT *evt = &ras.Events[(oldestIdx + i) % A222_DIAG_RAS_LOG_CAPACITY];
        printf("      #%llu t=%llu.%04llus %-9s %-7s %-24s raw=0x%08X bits=0x%08X [%s]\n",
            (unsigned long long)evt->Seq,
            (unsigned long long)(evt->Timestamp100ns / 10000000ULL),
            (unsigned long long)((evt->Timestamp100ns % 10000000ULL) / 1000ULL),
            GetRasSourceName(evt->Source),
            GetRasModuleName(evt->Module),
            GetRasRegName(evt->RegIndex),
            evt->RawMask,
            evt->BitMask,
            GetRasResetLevelName(evt->ResetLevel));
    }
    return 0;
}

static BOOL WINAPI LedCtrlHandler(DWORD ctrlType) {
    switch (ctrlType) {
    case CTRL_C_EVENT:
    case CTRL_BREAK_EVENT:
    case CTRL_CLOSE_EVENT: {
        HANDLE ev = InterlockedCompareExchangePointer(
            (PVOID volatile *)&gLedStopEvent,
            NULL,
            NULL
        );
        if (ev != NULL) {
            SetEvent(ev);
        }
        return TRUE;
    }
    default:
        return FALSE;
    }
}

static int CmdLed(const char *path, int idx, unsigned long seconds) {
    HANDLE handle = OpenDevicePath(path, GENERIC_READ | GENERIC_WRITE);
    if (handle == INVALID_HANDLE_VALUE) {
        return 1;
    }

    A222_DIAG_LED_REQ req;
    memset(&req, 0, sizeof(req));
    req.Version = A222_DIAG_VERSION;
    req.Size = sizeof(req);
    req.Enable = 1u;

    DWORD bytes = 0u;
    if (!DeviceIoControl(handle, IOCTL_A222_SET_LED, &req, (DWORD)sizeof(req), NULL, 0u, &bytes, NULL)) {
        fprintf(stderr, "[%d] IOCTL_A222_SET_LED(ON) failed (err=%lu)\n", idx, GetLastError());
        CloseHandle(handle);
        return 1;
    }

    HANDLE stopEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (stopEvent == NULL) {
        fprintf(stderr, "CreateEventW failed (err=%lu)\n", GetLastError());
        req.Enable = 0u;
        DeviceIoControl(handle, IOCTL_A222_SET_LED, &req, (DWORD)sizeof(req), NULL, 0u, &bytes, NULL);
        CloseHandle(handle);
        return 1;
    }

    InterlockedExchangePointer((PVOID volatile *)&gLedStopEvent, stopEvent);
    SetConsoleCtrlHandler(LedCtrlHandler, TRUE);

    if (seconds == 0ul) {
        printf("[%d] Port LED identify ON. Press Ctrl+C to stop...\n", idx);
        fflush(stdout);
        WaitForSingleObject(stopEvent, INFINITE);
    } else {
        printf("[%d] Port LED identify ON for %lu second(s) (press Ctrl+C to stop early)...\n",
            idx, seconds);
        fflush(stdout);
        unsigned long remSec = seconds;
        while (remSec > 0ul) {
            DWORD chunkSec = (remSec > 3600ul) ? 3600u : (DWORD)remSec;
            DWORD waitRes = WaitForSingleObject(stopEvent, chunkSec * 1000u);
            if (waitRes == WAIT_OBJECT_0) {
                break;
            }
            remSec -= chunkSec;
        }
    }

    SetConsoleCtrlHandler(LedCtrlHandler, FALSE);
    {
        HANDLE evToClose = InterlockedExchangePointer((PVOID volatile *)&gLedStopEvent, NULL);
        if (evToClose != NULL) {
            CloseHandle(evToClose);
        }
    }

    req.Enable = 0u;
    int rc = 0;
    if (!DeviceIoControl(handle, IOCTL_A222_SET_LED, &req, (DWORD)sizeof(req), NULL, 0u, &bytes, NULL)) {
        fprintf(stderr, "[%d] IOCTL_A222_SET_LED(OFF) failed (err=%lu)\n", idx, GetLastError());
        rc = 1;
    } else {
        printf("[%d] Port LED identify OFF.\n", idx);
    }

    CloseHandle(handle);
    return rc;
}

static int CmdSelftest(const char *path, int idx, UINT32 modeMask) {
    static const char *const kModeNames[A222_DIAG_SELFTEST_MODE_COUNT] = {
        "app",
        "serdes-serial",
        "serdes-parallel",
        "phy"
    };

    HANDLE handle = OpenDevicePath(path, GENERIC_READ | GENERIC_WRITE);
    if (handle == INVALID_HANDLE_VALUE) {
        return 1;
    }

    A222_DIAG_SELFTEST_REQ req;
    A222_DIAG_SELFTEST_RESP resp;
    memset(&req, 0, sizeof(req));
    memset(&resp, 0, sizeof(resp));
    req.Version = A222_DIAG_VERSION;
    req.Size = sizeof(req);
    req.ModeMask = modeMask;

    DWORD bytes = 0u;
    BOOL ok = DeviceIoControl(
        handle,
        IOCTL_A222_RUN_SELFTEST,
        &req,
        (DWORD)sizeof(req),
        &resp,
        (DWORD)sizeof(resp),
        &bytes,
        NULL
    );
    DWORD err = ok ? ERROR_SUCCESS : GetLastError();
    CloseHandle(handle);
    if (!ok || bytes < sizeof(resp)) {
        fprintf(stderr, "[%d] IOCTL_A222_RUN_SELFTEST failed (err=%lu)\n", idx, err);
        return 1;
    }
    if (resp.Version != A222_DIAG_VERSION || resp.Size != sizeof(resp)) {
        fprintf(stderr, "[%d] IOCTL_A222_RUN_SELFTEST ABI mismatch (ver=%u size=%u)\n",
            idx, resp.Version, resp.Size);
        return 1;
    }

    printf("[%d] Offline Loopback Self-Test Results (tested=0x%X passed=0x%X failed=0x%X skipped=0x%X):\n",
        idx, resp.TestedMask, resp.PassedMask, resp.FailedMask, resp.SkippedMask);
    UINT32 reportMask = (modeMask != 0u) ? modeMask : A222_DIAG_SELFTEST_MODE_ALL;
    for (UINT32 i = 0u; i < A222_DIAG_SELFTEST_MODE_COUNT; i++) {
        UINT32 bit = (1u << i);
        if ((reportMask & bit) == 0u && ((resp.TestedMask | resp.SkippedMask) & bit) == 0u) {
            continue;
        }
        if ((resp.PassedMask & bit) != 0u) {
            printf("    %-16s PASS  status=0x%08X  latency=%u us\n",
                kModeNames[i], (unsigned int)resp.Status[i], resp.LatencyUs[i]);
        } else if ((resp.FailedMask & bit) != 0u) {
            printf("    %-16s FAIL  status=0x%08X  latency=%u us\n",
                kModeNames[i], (unsigned int)resp.Status[i], resp.LatencyUs[i]);
        } else {
            printf("    %-16s SKIP  status=0x%08X\n",
                kModeNames[i], (unsigned int)resp.Status[i]);
        }
    }

    return (resp.FailedMask != 0u || resp.TestedMask == 0u) ? 1 : 0;
}

static void PrintPllState(const A222PLL_STATE *st) {
    const char *mode = ((st->Flags & A222PLL_FLAG_FORCED_ROOT) != 0u)
        ? "Forced ROOT\\A222PLL"
        : "ACPI\\DIXY9201";
    printf("a222pll (%s):\n", mode);
    printf("    CurrentFreq : %u MHz (boot=%u MHz%s)\n",
        st->CurrentFreqMHz,
        st->BootFreqMHz,
        ((st->Flags & A222PLL_FLAG_BOOT_WAS_2G) != 0u) ? ", boot-was-2G" : "");
    printf("    Locked      : %s\n", ((st->Flags & A222PLL_FLAG_LOCKED) != 0u) ? "yes" : "no");
    printf("    CanSwitch   : %s\n", ((st->Flags & A222PLL_FLAG_CAN_SWITCH) != 0u) ? "yes" : "no");
    printf("    ActiveVotes : %u\n", st->ActiveVotes);
    printf("    RawRegs     : PLL1_CTRL=0x%08X  BYPASS0=0x%08X  LOCK=0x%08X\n",
        st->RawPll1Ctrl, st->RawBypass0, st->RawLockStatus);
}

static BOOL QueryPllStateHandle(HANDLE handle, A222PLL_STATE *st) {
    memset(st, 0, sizeof(*st));
    DWORD bytes = 0u;
    if (!DeviceIoControl(
            handle,
            IOCTL_A222PLL_QUERY_STATE,
            NULL,
            0u,
            st,
            (DWORD)sizeof(*st),
            &bytes,
            NULL)) {
        fprintf(stderr, "IOCTL_A222PLL_QUERY_STATE failed (err=%lu)\n", GetLastError());
        return FALSE;
    }
    if (bytes < sizeof(*st) || st->AbiVersion != A222PLL_ABI_VERSION || st->Size != sizeof(*st)) {
        fprintf(stderr, "IOCTL_A222PLL_QUERY_STATE ABI mismatch (ver=%u size=%u)\n",
            st->AbiVersion, st->Size);
        return FALSE;
    }
    return TRUE;
}

static int CmdPllQuery(void) {
    char paths[A222_DIAG_MAX_ADAPTERS][A222_DIAG_PATH_LEN];
    int count = EnumerateInterfacePaths(&GUID_DEVINTERFACE_A222_NIC_PLL, paths, A222_DIAG_MAX_ADAPTERS);
    if (count <= 0) {
        fprintf(stderr, "No a222pll interface found (driver not loaded or device missing).\n");
        return 1;
    }

    int rc = 0;
    for (int i = 0; i < count; i++) {
        HANDLE handle = OpenDevicePath(paths[i], GENERIC_READ);
        if (handle == INVALID_HANDLE_VALUE) {
            rc = 1;
            continue;
        }
        A222PLL_STATE st;
        if (QueryPllStateHandle(handle, &st)) {
            PrintPllState(&st);
        } else {
            rc = 1;
        }
        CloseHandle(handle);
    }
    return rc;
}

static BOOL WINAPI PllHoldCtrlHandler(DWORD ctrlType) {
    switch (ctrlType) {
    case CTRL_C_EVENT:
    case CTRL_BREAK_EVENT:
    case CTRL_CLOSE_EVENT: {
        HANDLE ev = InterlockedCompareExchangePointer(
            (PVOID volatile *)&gPllHoldStopEvent,
            NULL,
            NULL
        );
        if (ev != NULL) {
            SetEvent(ev);
        }
        return TRUE;
    }
    default:
        return FALSE;
    }
}

static int CmdPllHold(void) {
    char paths[A222_DIAG_MAX_ADAPTERS][A222_DIAG_PATH_LEN];
    int count = EnumerateInterfacePaths(&GUID_DEVINTERFACE_A222_NIC_PLL, paths, 1);
    if (count <= 0) {
        fprintf(stderr, "No a222pll interface found (driver not loaded or device missing).\n");
        return 1;
    }

    HANDLE handle = OpenDevicePath(paths[0], GENERIC_READ | GENERIC_WRITE);
    if (handle == INVALID_HANDLE_VALUE) {
        return 1;
    }

    A222PLL_STATE st;
    memset(&st, 0, sizeof(st));
    DWORD bytes = 0u;
    if (!DeviceIoControl(
            handle,
            IOCTL_A222PLL_ACQUIRE_2G,
            NULL,
            0u,
            &st,
            (DWORD)sizeof(st),
            &bytes,
            NULL)) {
        fprintf(stderr, "IOCTL_A222PLL_ACQUIRE_2G failed (err=%lu)\n", GetLastError());
        CloseHandle(handle);
        return 1;
    }

    if (bytes >= sizeof(st) && st.AbiVersion == A222PLL_ABI_VERSION) {
        PrintPllState(&st);
    } else if (QueryPllStateHandle(handle, &st)) {
        PrintPllState(&st);
    }

    HANDLE stopEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (stopEvent == NULL) {
        fprintf(stderr, "CreateEventW failed (err=%lu)\n", GetLastError());
        DeviceIoControl(handle, IOCTL_A222PLL_RELEASE_2G, NULL, 0u, NULL, 0u, &bytes, NULL);
        CloseHandle(handle);
        return 1;
    }
    InterlockedExchangePointer((PVOID volatile *)&gPllHoldStopEvent, stopEvent);

    SetConsoleCtrlHandler(PllHoldCtrlHandler, TRUE);
    printf("Holding NIC_PLL1 2000 MHz vote. Press Ctrl+C to release...\n");
    fflush(stdout);

    WaitForSingleObject(stopEvent, INFINITE);

    SetConsoleCtrlHandler(PllHoldCtrlHandler, FALSE);
    {
        HANDLE evToClose = InterlockedExchangePointer((PVOID volatile *)&gPllHoldStopEvent, NULL);
        if (evToClose != NULL) {
            CloseHandle(evToClose);
        }
    }

    printf("\nReleasing NIC_PLL1 2000 MHz vote...\n");
    bytes = 0u;
    if (!DeviceIoControl(
            handle,
            IOCTL_A222PLL_RELEASE_2G,
            NULL,
            0u,
            &st,
            (DWORD)sizeof(st),
            &bytes,
            NULL)) {
        fprintf(stderr, "IOCTL_A222PLL_RELEASE_2G failed (err=%lu)\n", GetLastError());
        CloseHandle(handle);
        return 1;
    }

    if (bytes >= sizeof(st) && st.AbiVersion == A222PLL_ABI_VERSION) {
        PrintPllState(&st);
    } else if (QueryPllStateHandle(handle, &st)) {
        PrintPllState(&st);
    }

    CloseHandle(handle);
    return 0;
}

static BOOL DeviceHasHardwareIdW(
    HDEVINFO devInfo,
    PSP_DEVINFO_DATA devInfoData,
    PCWSTR targetId
) {
    WCHAR buf[512];
    DWORD reqSize = 0u;
    DWORD regType = 0u;
    memset(buf, 0, sizeof(buf));
    if (!SetupDiGetDeviceRegistryPropertyW(
            devInfo,
            devInfoData,
            SPDRP_HARDWAREID,
            &regType,
            (PBYTE)buf,
            (DWORD)(sizeof(buf) - 2u * sizeof(WCHAR)),
            &reqSize)) {
        return FALSE;
    }
    if (regType != REG_MULTI_SZ && regType != REG_SZ) {
        return FALSE;
    }

    for (PCWSTR p = buf; p[0] != L'\0'; p += wcslen(p) + 1u) {
        if (_wcsicmp(p, targetId) == 0) {
            return TRUE;
        }
        if (regType == REG_SZ) {
            break;
        }
    }
    return FALSE;
}

static BOOL AcpiDixy9201Exists(void) {
    HDEVINFO devInfo = SetupDiGetClassDevsW(
        NULL,
        L"ACPI",
        NULL,
        DIGCF_ALLCLASSES | DIGCF_PRESENT
    );
    if (devInfo == INVALID_HANDLE_VALUE) {
        return FALSE;
    }

    BOOL found = FALSE;
    SP_DEVINFO_DATA devInfoData;
    memset(&devInfoData, 0, sizeof(devInfoData));
    devInfoData.cbSize = (DWORD)sizeof(devInfoData);
    for (DWORD idx = 0u; SetupDiEnumDeviceInfo(devInfo, idx, &devInfoData); idx++) {
        if (DeviceHasHardwareIdW(devInfo, &devInfoData, L"ACPI\\DIXY9201") ||
            DeviceHasHardwareIdW(devInfo, &devInfoData, L"ACPI\\VEN_DIXY&DEV_9201")) {
            found = TRUE;
            break;
        }
    }

    SetupDiDestroyDeviceInfoList(devInfo);
    return found;
}

static BOOL RootA222PllExists(void) {
    HDEVINFO devInfo = SetupDiGetClassDevsW(NULL, L"ROOT", NULL, DIGCF_ALLCLASSES);
    if (devInfo == INVALID_HANDLE_VALUE) {
        return FALSE;
    }

    BOOL found = FALSE;
    SP_DEVINFO_DATA devInfoData;
    memset(&devInfoData, 0, sizeof(devInfoData));
    devInfoData.cbSize = (DWORD)sizeof(devInfoData);
    for (DWORD idx = 0u; SetupDiEnumDeviceInfo(devInfo, idx, &devInfoData); idx++) {
        if (DeviceHasHardwareIdW(devInfo, &devInfoData, L"ROOT\\A222PLL")) {
            found = TRUE;
            break;
        }
    }

    SetupDiDestroyDeviceInfoList(devInfo);
    return found;
}

static BOOL QueryPllStateQuiet(const char *path, A222PLL_STATE *st) {
    HANDLE h = CreateFileA(
        path,
        GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        NULL,
        OPEN_EXISTING,
        0u,
        NULL
    );
    if (h == INVALID_HANDLE_VALUE) {
        return FALSE;
    }

    memset(st, 0, sizeof(*st));
    DWORD bytes = 0u;
    BOOL ok = DeviceIoControl(
        h,
        IOCTL_A222PLL_QUERY_STATE,
        NULL,
        0u,
        st,
        (DWORD)sizeof(*st),
        &bytes,
        NULL
    );
    CloseHandle(h);
    return (ok &&
            bytes >= sizeof(*st) &&
            st->AbiVersion == A222PLL_ABI_VERSION &&
            st->Size == sizeof(*st)) ? TRUE : FALSE;
}

static int CmdPllInstallRoot(const char *infPathArg) {
    // Refuse to install a duplicate ROOT\A222PLL devnode if a present ACPI\DIXY9201
    // devnode exists (even before its driver is loaded) or an ACPI instance is active.
    if (AcpiDixy9201Exists()) {
        fprintf(
            stderr,
            "ERROR: Present ACPI\\DIXY9201 devnode detected in ACPI.\n"
            "Install a222pll.inf with 'pnputil /add-driver <inf> /install' instead of creating a duplicate ROOT\\A222PLL devnode.\n"
        );
        return 1;
    }
    {
        char pllPaths[A222_DIAG_MAX_ADAPTERS][A222_DIAG_PATH_LEN];
        int pllCount = EnumerateInterfacePaths(
            &GUID_DEVINTERFACE_A222_NIC_PLL,
            pllPaths,
            A222_DIAG_MAX_ADAPTERS
        );
        for (int i = 0; i < pllCount; i++) {
            A222PLL_STATE st;
            if (QueryPllStateQuiet(pllPaths[i], &st) &&
                (st.Flags & A222PLL_FLAG_FORCED_ROOT) == 0u) {
                fprintf(
                    stderr,
                    "ERROR: ACPI\\DIXY9201 a222pll instance is already active (%u MHz).\n"
                    "Refusing to install duplicate ROOT\\A222PLL devnode.\n",
                    st.CurrentFreqMHz
                );
                return 1;
            }
        }
    }

    WCHAR rawInfPath[MAX_PATH];
    WCHAR fullInfPath[MAX_PATH];
    // main(int argc, char **argv) receives active code page (CP_ACP) strings on Windows.
    int wlen = MultiByteToWideChar(
        CP_ACP,
        0u,
        infPathArg,
        -1,
        rawInfPath,
        MAX_PATH
    );
    if (wlen <= 0) {
        fprintf(stderr, "Invalid INF path: %s\n", infPathArg);
        return 1;
    }

    DWORD fullLen = GetFullPathNameW(rawInfPath, MAX_PATH, fullInfPath, NULL);
    if (fullLen == 0u || fullLen >= MAX_PATH) {
        fprintf(stderr, "Failed to resolve INF path: %s (err=%lu)\n", infPathArg, GetLastError());
        return 1;
    }

    DWORD attrs = GetFileAttributesW(fullInfPath);
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0u) {
        fprintf(stderr, "INF file not found: %ls\n", fullInfPath);
        return 1;
    }

    // Dynamically load newdev.dll so a222ctl.exe runs cleanly on stripped WinPE images
    // without a static import dependency on newdev.dll.
    HMODULE newdevMod = LoadLibraryW(L"newdev.dll");
    if (newdevMod == NULL) {
        fprintf(
            stderr,
            "Failed to load newdev.dll (err=%lu); install-root requires Windows Setup/PnP components.\n",
            GetLastError()
        );
        return 1;
    }
    PFN_UPDATE_DRIVER_FOR_PNP_W fnUpdateDriver = NULL;
    {
        FARPROC rawProc = GetProcAddress(newdevMod, "UpdateDriverForPlugAndPlayDevicesW");
        memcpy(&fnUpdateDriver, &rawProc, sizeof(fnUpdateDriver));
    }
    if (fnUpdateDriver == NULL) {
        fprintf(
            stderr,
            "UpdateDriverForPlugAndPlayDevicesW not found in newdev.dll (err=%lu)\n",
            GetLastError()
        );
        FreeLibrary(newdevMod);
        return 1;
    }

    HDEVINFO createdDevInfo = INVALID_HANDLE_VALUE;
    SP_DEVINFO_DATA createdDevData;
    memset(&createdDevData, 0, sizeof(createdDevData));
    BOOL createdNew = FALSE;

    if (RootA222PllExists()) {
        printf("Existing ROOT\\A222PLL devnode found; updating driver...\n");
    } else {
        createdDevInfo = SetupDiCreateDeviceInfoList(&GUID_DEVCLASS_SYSTEM, NULL);
        if (createdDevInfo == INVALID_HANDLE_VALUE) {
            fprintf(stderr, "SetupDiCreateDeviceInfoList failed (err=%lu)\n", GetLastError());
            FreeLibrary(newdevMod);
            return 1;
        }

        createdDevData.cbSize = (DWORD)sizeof(createdDevData);
        if (!SetupDiCreateDeviceInfoW(
                createdDevInfo,
                L"System",
                &GUID_DEVCLASS_SYSTEM,
                L"Hi1620 NIC PLL1 Helper (Forced Root)",
                NULL,
                DICD_GENERATE_ID,
                &createdDevData)) {
            fprintf(stderr, "SetupDiCreateDeviceInfoW failed (err=%lu)\n", GetLastError());
            SetupDiDestroyDeviceInfoList(createdDevInfo);
            FreeLibrary(newdevMod);
            return 1;
        }

        static const WCHAR kHwIdMultiSz[] = L"ROOT\\A222PLL\0";
        if (!SetupDiSetDeviceRegistryPropertyW(
                createdDevInfo,
                &createdDevData,
                SPDRP_HARDWAREID,
                (const BYTE *)kHwIdMultiSz,
                (DWORD)sizeof(kHwIdMultiSz))) {
            fprintf(stderr, "SetupDiSetDeviceRegistryPropertyW failed (err=%lu)\n", GetLastError());
            SetupDiDestroyDeviceInfoList(createdDevInfo);
            FreeLibrary(newdevMod);
            return 1;
        }

        if (!SetupDiCallClassInstaller(DIF_REGISTERDEVICE, createdDevInfo, &createdDevData)) {
            fprintf(stderr, "SetupDiCallClassInstaller(DIF_REGISTERDEVICE) failed (err=%lu)\n", GetLastError());
            SetupDiDestroyDeviceInfoList(createdDevInfo);
            FreeLibrary(newdevMod);
            return 1;
        }
        createdNew = TRUE;
        printf("Created ROOT\\A222PLL devnode; installing driver from %ls...\n", fullInfPath);
    }

    BOOL rebootRequired = FALSE;
    if (!fnUpdateDriver(
            NULL,
            L"ROOT\\A222PLL",
            fullInfPath,
            A222_INSTALLFLAG_FORCE,
            &rebootRequired)) {
        DWORD err = GetLastError();
        fprintf(stderr, "UpdateDriverForPlugAndPlayDevicesW failed (err=%lu)\n", err);
        if (createdNew && createdDevInfo != INVALID_HANDLE_VALUE) {
            SetupDiCallClassInstaller(DIF_REMOVE, createdDevInfo, &createdDevData);
        }
        if (createdDevInfo != INVALID_HANDLE_VALUE) {
            SetupDiDestroyDeviceInfoList(createdDevInfo);
        }
        FreeLibrary(newdevMod);
        return 1;
    }

    if (createdDevInfo != INVALID_HANDLE_VALUE) {
        SetupDiDestroyDeviceInfoList(createdDevInfo);
    }
    FreeLibrary(newdevMod);

    printf("Driver package installed on ROOT\\A222PLL.%s\n",
        rebootRequired ? " (Reboot required)" : "");

    // Brief probe (~1s) to verify the driver actually started and exposed its interface.
    BOOL interfaceReady = FALSE;
    A222PLL_STATE startedState;
    memset(&startedState, 0, sizeof(startedState));
    for (int attempt = 0; attempt < 10; attempt++) {
        char pllPaths[A222_DIAG_MAX_ADAPTERS][A222_DIAG_PATH_LEN];
        int pllCount = EnumerateInterfacePaths(
            &GUID_DEVINTERFACE_A222_NIC_PLL,
            pllPaths,
            A222_DIAG_MAX_ADAPTERS
        );
        for (int i = 0; i < pllCount; i++) {
            if (QueryPllStateQuiet(pllPaths[i], &startedState)) {
                interfaceReady = TRUE;
                break;
            }
        }
        if (interfaceReady) {
            break;
        }
        Sleep(100u);
    }

    if (interfaceReady) {
        PrintPllState(&startedState);
        return 0;
    }

    fprintf(
        stderr,
        "WARNING: ROOT\\A222PLL installed, but GUID_DEVINTERFACE_A222_NIC_PLL did not appear.\n"
        "The driver may have failed to start (e.g. Code 10 / non-Hi1620 MIDR or MMIO validation).\n"
        "Check Device Manager or run 'a222ctl pll' after reboot.\n"
    );

    return rebootRequired ? 0 : 1;
}

static int CmdPllUninstallRoot(void) {
    HDEVINFO devInfo = SetupDiGetClassDevsW(NULL, L"ROOT", NULL, DIGCF_ALLCLASSES);
    if (devInfo == INVALID_HANDLE_VALUE) {
        fprintf(stderr, "SetupDiGetClassDevsW failed (err=%lu)\n", GetLastError());
        return 1;
    }

    int removed = 0;
    int failed = 0;
    SP_DEVINFO_DATA devInfoData;
    memset(&devInfoData, 0, sizeof(devInfoData));
    devInfoData.cbSize = (DWORD)sizeof(devInfoData);

    for (DWORD idx = 0u; SetupDiEnumDeviceInfo(devInfo, idx, &devInfoData); idx++) {
        if (!DeviceHasHardwareIdW(devInfo, &devInfoData, L"ROOT\\A222PLL")) {
            continue;
        }
        if (SetupDiCallClassInstaller(DIF_REMOVE, devInfo, &devInfoData)) {
            removed++;
        } else {
            fprintf(stderr, "SetupDiCallClassInstaller(DIF_REMOVE) failed (err=%lu)\n", GetLastError());
            failed++;
        }
    }

    SetupDiDestroyDeviceInfoList(devInfo);

    if (removed == 0 && failed == 0) {
        printf("No ROOT\\A222PLL devnodes found.\n");
        return 0;
    }

    printf("Removed %d ROOT\\A222PLL devnode(s)%s.\n",
        removed, (failed > 0) ? " (some removals failed)" : "");
    return (failed > 0) ? 1 : 0;
}

static void PrintUsage(void) {
    printf("Usage:\n");
    printf("  a222ctl info [idx]\n");
    printf("  a222ctl stats [idx] [--all]\n");
    printf("  a222ctl sfp [idx] [--raw]\n");
    printf("  a222ctl ras [idx]\n");
    printf("  a222ctl led <idx> [seconds]           (default 5s; 0 = wait until Ctrl+C)\n");
    printf("  a222ctl selftest <idx> [all|app|serdes-serial|serdes-parallel|phy]\n");
    printf("  a222ctl pll\n");
    printf("  a222ctl pll hold\n");
    printf("  a222ctl pll install-root <path-to-a222pll.inf>\n");
    printf("  a222ctl pll uninstall-root\n");
}

static int HandlePllSubcommand(int argc, char **argv) {
    if (argc == 2) {
        return CmdPllQuery();
    }
    if (strcmp(argv[2], "hold") == 0 && argc == 3) {
        return CmdPllHold();
    }
    if (strcmp(argv[2], "install-root") == 0 && argc == 4) {
        return CmdPllInstallRoot(argv[3]);
    }
    if (strcmp(argv[2], "uninstall-root") == 0 && argc == 3) {
        return CmdPllUninstallRoot();
    }
    PrintUsage();
    return 1;
}

int main(int argc, char **argv) {
    const char *cmd = (argc >= 2) ? argv[1] : "info";

    if (strcmp(cmd, "-h") == 0 || strcmp(cmd, "--help") == 0 || strcmp(cmd, "help") == 0) {
        PrintUsage();
        return 0;
    }

    if (strcmp(cmd, "pll") == 0) {
        return HandlePllSubcommand(argc, argv);
    }

    if (strcmp(cmd, "led") == 0) {
        if (argc < 3 || argc > 4) {
            PrintUsage();
            return 1;
        }
        char *endPtr = NULL;
        long idxVal = strtol(argv[2], &endPtr, 10);
        if (argv[2][0] == '\0' || endPtr == NULL || *endPtr != '\0' ||
            idxVal < 0 || idxVal >= A222_DIAG_MAX_ADAPTERS) {
            PrintUsage();
            return 1;
        }
        unsigned long seconds = 5ul;
        if (argc == 4) {
            if (argv[3][0] < '0' || argv[3][0] > '9') {
                PrintUsage();
                return 1;
            }
            errno = 0;
            endPtr = NULL;
            unsigned long secVal = strtoul(argv[3], &endPtr, 10);
            if (errno == ERANGE || endPtr == NULL || *endPtr != '\0') {
                PrintUsage();
                return 1;
            }
            seconds = secVal;
        }
        char paths[A222_DIAG_MAX_ADAPTERS][A222_DIAG_PATH_LEN];
        int count = EnumerateInterfacePaths(&GUID_DEVINTERFACE_A222_DIAG, paths, A222_DIAG_MAX_ADAPTERS);
        if (count <= 0) {
            fprintf(stderr, "No a222 diagnostic interfaces found.\n");
            return 1;
        }
        if (idxVal >= count) {
            fprintf(stderr, "Adapter index %ld out of range (found %d)\n", idxVal, count);
            return 1;
        }
        return CmdLed(paths[idxVal], (int)idxVal, seconds);
    }

    if (strcmp(cmd, "selftest") == 0) {
        if (argc < 3 || argc > 4) {
            PrintUsage();
            return 1;
        }
        char *endPtr = NULL;
        long idxVal = strtol(argv[2], &endPtr, 10);
        if (argv[2][0] == '\0' || endPtr == NULL || *endPtr != '\0' ||
            idxVal < 0 || idxVal >= A222_DIAG_MAX_ADAPTERS) {
            PrintUsage();
            return 1;
        }
        UINT32 modeMask = 0u;
        if (argc == 4) {
            if (strcmp(argv[3], "all") == 0) {
                modeMask = 0u;
            } else if (strcmp(argv[3], "app") == 0) {
                modeMask = A222_DIAG_SELFTEST_MODE_APP;
            } else if (strcmp(argv[3], "serdes-serial") == 0) {
                modeMask = A222_DIAG_SELFTEST_MODE_SERDES_SERIAL;
            } else if (strcmp(argv[3], "serdes-parallel") == 0) {
                modeMask = A222_DIAG_SELFTEST_MODE_SERDES_PARALLEL;
            } else if (strcmp(argv[3], "phy") == 0) {
                modeMask = A222_DIAG_SELFTEST_MODE_PHY;
            } else {
                PrintUsage();
                return 1;
            }
        }
        char paths[A222_DIAG_MAX_ADAPTERS][A222_DIAG_PATH_LEN];
        int count = EnumerateInterfacePaths(&GUID_DEVINTERFACE_A222_DIAG, paths, A222_DIAG_MAX_ADAPTERS);
        if (count <= 0) {
            fprintf(stderr, "No a222 diagnostic interfaces found.\n");
            return 1;
        }
        if (idxVal >= count) {
            fprintf(stderr, "Adapter index %ld out of range (found %d)\n", idxVal, count);
            return 1;
        }
        return CmdSelftest(paths[idxVal], (int)idxVal, modeMask);
    }

    enum {
        A222_CMD_INFO = 0,
        A222_CMD_STATS = 1,
        A222_CMD_SFP = 2,
        A222_CMD_RAS = 3
    } subcmd;

    if (strcmp(cmd, "info") == 0) {
        subcmd = A222_CMD_INFO;
    } else if (strcmp(cmd, "stats") == 0) {
        subcmd = A222_CMD_STATS;
    } else if (strcmp(cmd, "sfp") == 0) {
        subcmd = A222_CMD_SFP;
    } else if (strcmp(cmd, "ras") == 0) {
        subcmd = A222_CMD_RAS;
    } else {
        PrintUsage();
        return 1;
    }

    int targetIdx = -1;
    int flag = 0;

    for (int i = 2; i < argc; i++) {
        if (subcmd == A222_CMD_STATS && strcmp(argv[i], "--all") == 0) {
            flag = 1;
        } else if (subcmd == A222_CMD_SFP && strcmp(argv[i], "--raw") == 0) {
            flag = 1;
        } else {
            char *endPtr = NULL;
            long val = strtol(argv[i], &endPtr, 10);
            if (targetIdx >= 0 || argv[i][0] == '\0' || endPtr == NULL || *endPtr != '\0' ||
                val < 0 || val >= A222_DIAG_MAX_ADAPTERS) {
                PrintUsage();
                return 1;
            }
            targetIdx = (int)val;
        }
    }

    char paths[A222_DIAG_MAX_ADAPTERS][A222_DIAG_PATH_LEN];
    int count = EnumerateInterfacePaths(&GUID_DEVINTERFACE_A222_DIAG, paths, A222_DIAG_MAX_ADAPTERS);
    if (count <= 0) {
        fprintf(stderr, "No a222 diagnostic interfaces found.\n");
        return 1;
    }

    if (targetIdx >= count) {
        fprintf(stderr, "Adapter index %d out of range (found %d)\n", targetIdx, count);
        return 1;
    }

    int start = (targetIdx >= 0) ? targetIdx : 0;
    int end = (targetIdx >= 0) ? (targetIdx + 1) : count;
    int rc = 0;

    for (int i = start; i < end; i++) {
        if (subcmd == A222_CMD_INFO) {
            rc |= CmdInfo(paths[i], i);
        } else if (subcmd == A222_CMD_STATS) {
            rc |= CmdStats(paths[i], i, flag);
        } else if (subcmd == A222_CMD_SFP) {
            rc |= CmdSfp(paths[i], i, flag);
        } else {
            rc |= CmdRas(paths[i], i);
        }
    }

    return rc;
}
