// SPDX-License-Identifier: MIT
#ifndef A222_SFP_H
#define A222_SFP_H

// Shared SFF-8472 / SFF-8436 SFP EEPROM constants and parser.
// Compiles cleanly under both WDK kernel mode and user-mode C11.

#ifdef _KERNEL_MODE
#ifndef A222_BOOL_DEFINED
#define A222_BOOL_DEFINED
typedef UINT8   uint8_t;
typedef UINT16  uint16_t;
typedef UINT32  uint32_t;
typedef UINT64  uint64_t;
typedef INT16   int16_t;
typedef INT32   int32_t;
typedef uint8_t A222Bool;
#define A222_TRUE  ((A222Bool)1u)
#define A222_FALSE ((A222Bool)0u)
#define A222_MEMCPY(dst, src, len) RtlCopyMemory((dst), (src), (len))
#define A222_MEMZERO(dst, len)     RtlZeroMemory((dst), (len))
#endif
#else
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#ifndef A222_BOOL_DEFINED
#define A222_BOOL_DEFINED
typedef uint8_t A222Bool;
#define A222_TRUE  ((A222Bool)1u)
#define A222_FALSE ((A222Bool)0u)
#define A222_MEMCPY(dst, src, len) memcpy((dst), (src), (len))
#define A222_MEMZERO(dst, len)     memset((dst), 0, (len))
#endif
#endif

#ifndef A222_STATIC_ASSERT
#if defined(__cplusplus)
#define A222_STATIC_ASSERT(cond, msg) static_assert((cond), msg)
#elif defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
#define A222_STATIC_ASSERT(cond, msg) _Static_assert((cond), msg)
#else
#define A222_STATIC_ASSERT_JOIN2(a, b) a##b
#define A222_STATIC_ASSERT_JOIN(a, b) A222_STATIC_ASSERT_JOIN2(a, b)
#define A222_STATIC_ASSERT(cond, msg) \
    typedef char A222_STATIC_ASSERT_JOIN(A222StaticAssertLine, __LINE__)[(cond) ? 1 : -1]
#endif
#endif

#define A222_SFP_EEPROM_MAX_LEN   640u

static inline uint16_t A222SfpEepromExpectedLen(uint8_t idByte) {
    if (idByte == 0x03u) {
        return 512u; /* SFF-8472 SFP/SFP+/SFP28: A0h (256B) + A2h (256B) */
    }
    if (idByte == 0x0Cu || idByte == 0x0Du || idByte == 0x11u) {
        return 640u; /* SFF-8436/8636 QSFP/QSFP28 */
    }
    return 256u;
}

typedef struct A222SfpParsed {
    uint8_t Identifier;
    uint8_t Connector;
    uint32_t NominalBitrateMbps;
    uint16_t WavelengthNm;
    uint8_t VendorOui[3];
    char VendorName[17];
    char PartNumber[17];
    char VendorRev[5];
    char SerialNumber[17];
    char DateCode[9];
    uint8_t DiagMonType;
    uint8_t Sff8472Rev;
    A222Bool DdmValid;
    A222Bool DdmExtCal;
    int32_t TempMilliC;       /* signed milli-Celsius */
    uint32_t VccUv;           /* micro-Volts */
    uint32_t TxBiasUa;        /* micro-Amperes */
    uint32_t TxPowerTenthUw;  /* 0.1 micro-Watt units */
    uint32_t RxPowerTenthUw;  /* 0.1 micro-Watt units */
    uint8_t StatusCtrl;       /* A2h+110 (bit2=TX_FAULT, bit1=RX_LOS) */
    uint16_t AlarmFlags;      /* A2h+112..113 */
    uint16_t WarningFlags;    /* A2h+116..117 */
} A222SfpParsed;

static inline void A222CopyTrimmedAscii(
    char *dst,
    const uint8_t *src,
    uint16_t len
) {
    uint16_t end = len;
    uint16_t idx;

    while (end > 0u && (src[end - 1u] == ' ' || src[end - 1u] == '\0')) {
        end--;
    }
    for (idx = 0u; idx < end; idx++) {
        uint8_t ch = src[idx];
        dst[idx] = (ch >= 0x20u && ch <= 0x7Eu) ? (char)ch : '?';
    }
    dst[end] = '\0';
}

static inline uint16_t A222ReadBe16(const uint8_t *p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static inline A222Bool A222SfpParseSff8472(
    const uint8_t *eeprom,
    uint16_t len,
    A222SfpParsed *out
) {
    if (eeprom == NULL || out == NULL || len < 96u) {
        return A222_FALSE;
    }

    A222_MEMZERO(out, sizeof(*out));
    out->Identifier = eeprom[0];
    out->Connector = eeprom[2];
    if (eeprom[12] == 0xFFu && eeprom[66] != 0u) {
        out->NominalBitrateMbps = (uint32_t)eeprom[66] * 250u;
    } else {
        out->NominalBitrateMbps = (uint32_t)eeprom[12] * 100u;
    }
    /* SFF-8472: bytes 60..61 hold optical wavelength only for optical modules;
     * for passive/active copper DACs (byte 8 bits[3:2] or connector 0x21) they
     * hold cable compliance bits instead. */
    if ((eeprom[8] & 0x0Cu) != 0u || eeprom[2] == 0x21u) {
        out->WavelengthNm = 0u;
    } else {
        out->WavelengthNm = A222ReadBe16(&eeprom[60]);
    }
    out->VendorOui[0] = eeprom[37];
    out->VendorOui[1] = eeprom[38];
    out->VendorOui[2] = eeprom[39];
    A222CopyTrimmedAscii(out->VendorName, &eeprom[20], 16u);
    A222CopyTrimmedAscii(out->PartNumber, &eeprom[40], 16u);
    A222CopyTrimmedAscii(out->VendorRev, &eeprom[56], 4u);
    A222CopyTrimmedAscii(out->SerialNumber, &eeprom[68], 16u);
    A222CopyTrimmedAscii(out->DateCode, &eeprom[84], 8u);
    out->DiagMonType = eeprom[92];
    out->Sff8472Rev = eeprom[94];

    /* A2h DDM page (offsets 256..511): valid when bit 6 (DDM impl) is set,
     * bit 5 (internally calibrated) is set, bit 2 (address-change required)
     * is clear, and buffer covers A2h+118. Externally calibrated-only modules
     * store raw ADC counts requiring A2h+56..91 polynomials. */
    out->DdmExtCal = ((out->DiagMonType & 0x10u) != 0u) ? A222_TRUE : A222_FALSE;
    if (out->Identifier == 0x03u &&
        len >= 374u &&
        (out->DiagMonType & 0x40u) != 0u &&
        (out->DiagMonType & 0x20u) != 0u &&
        (out->DiagMonType & 0x04u) == 0u) {
        int16_t rawTemp = (int16_t)A222ReadBe16(&eeprom[256u + 96u]);
        uint16_t rawVcc = A222ReadBe16(&eeprom[256u + 98u]);
        uint16_t rawBias = A222ReadBe16(&eeprom[256u + 100u]);
        uint16_t rawTxp = A222ReadBe16(&eeprom[256u + 102u]);
        uint16_t rawRxp = A222ReadBe16(&eeprom[256u + 104u]);

        out->DdmValid = A222_TRUE;
        out->TempMilliC = ((int32_t)rawTemp * 1000) / 256;
        out->VccUv = (uint32_t)rawVcc * 100u;
        out->TxBiasUa = (uint32_t)rawBias * 2u;
        out->TxPowerTenthUw = (uint32_t)rawTxp;
        out->RxPowerTenthUw = (uint32_t)rawRxp;
        out->StatusCtrl = eeprom[256u + 110u];
        out->AlarmFlags = A222ReadBe16(&eeprom[256u + 112u]);
        out->WarningFlags = A222ReadBe16(&eeprom[256u + 116u]);
    }

    return A222_TRUE;
}

#endif /* A222_SFP_H */
