// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef A222_DIM_H
#define A222_DIM_H

/* Pure-C per-queue Dynamic Interrupt Moderation (DIM) engine and HNS3 v2
 * (rev 0x21) TX minimum frame length helpers. Compiles cleanly under both
 * WDK kernel mode and host C11 (GCC/MSVC) for standalone unit tests. */

#if defined(_KERNEL_MODE) || defined(_NTDDK_)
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

#ifndef A222_ITR_ADAPTIVE
#define A222_ITR_ADAPTIVE          6u
#endif

#ifndef A222_MIN_TX_LEN
#define A222_MIN_TX_LEN            33u
#endif

/* HNS3 v2 (rev 0x21) non-encapsulated UDP tunnel-port erratum minimum wire
 * frame length (dst ports 4789 VXLAN, 4790 VXLAN-GPE, 6081 Geneve). */
#define A222_MIN_TUN_TX_LEN        65u

/* HNS3 v2 EQE-mode DIM profile & register limits (2 us per GL unit). */
#define A222_DIM_PROFILE_COUNT     5u
#define A222_DIM_INITIAL_GL_REG    0x0Au    /* 20 us in V2 2-us units */
#define A222_DIM_MAX_GL_REG        0x0FF0u  /* 8160 us in V2 2-us units */
#define A222_DIM_NEVENTS           64u      /* interrupt events per sample window */
#define A222_DIM_MIN_ELAPSED_US    1000u    /* >= 1 ms guard against sub-ms bursts */
#define A222_DIM_IDLE_TIMEOUT_US   2000000u /* 2 s idle timeout -> drop to min latency */
#define A222_DIM_IDLE_PPS_THRD     2000u    /* < 2000 pps considered low-rate/idle */
#define A222_DIM_IDLE_BPS_THRD     1000000u /* < 1 MB/s (~8 Mbps) considered low-rate */
#define A222_DIM_SIGNIFICANT_PCT   10u      /* > 10% delta required to judge step */
#define A222_DIM_SHIFT_PCT         25u      /* > 25% pps/bps shift wakes parked DIM */
#define A222_DIM_HIGH_EPMS_THRD    16u      /* >= 16K IRQs/s keeps probing right on tie */
#define A222_DIM_TIRED_STEPS       10u      /* max steps in one run before parking */

typedef enum A222DimTuneState {
    A222_DIM_START_MEASURE = 0u,
    A222_DIM_MEASURE_IN_PROGRESS = 1u,
    A222_DIM_APPLY_NEW_PROFILE = 2u
} A222DimTuneState;

typedef enum A222DimStepDir {
    A222_DIM_STEP_STAY = 0u,
    A222_DIM_STEP_RIGHT = 1u, /* higher coalescing / lower IRQ rate */
    A222_DIM_STEP_LEFT = 2u   /* lower coalescing / lower latency */
} A222DimStepDir;

typedef struct A222DimState {
    uint8_t ProfileIx;
    uint8_t PrevProfileIx;
    uint8_t TuneState;
    uint8_t StepsRight;
    uint8_t StepsLeft;
    uint8_t Tired;
    uint16_t CurrentGlReg;

    uint64_t StartTimeUs;
    uint64_t StartPkts;
    uint64_t StartBytes;
    uint64_t StartEvents;

    uint64_t PrevPps;
    uint64_t PrevBps;
    uint64_t PrevEpms;

    uint8_t HasPrevStats;
    uint8_t LastStepDir;
    uint8_t Reserved[6];
} A222DimState;

/* Minimum wire TX frame length: 65B for HNS3 v2 UDP tunnel-port erratum,
 * 33B for normal non-TSO frames. */
static inline uint32_t A222CalcMinTxFrameLen(uint8_t isV2UdpCsumBug) {
    return (isV2UdpCsumBug != 0u) ? A222_MIN_TUN_TX_LEN : A222_MIN_TX_LEN;
}

/* Convert microseconds to HNS3 v2 GL register units (2 us per unit),
 * clamped to [0 .. A222_DIM_MAX_GL_REG]. */
static inline uint16_t A222DimUsecToV2GlReg(uint32_t usec) {
    uint32_t reg = usec >> 1;
    if (reg > A222_DIM_MAX_GL_REG) {
        return (uint16_t)A222_DIM_MAX_GL_REG;
    }
    return (uint16_t)reg;
}

/* Lookup V2 GL register value for an EQE-mode RX or TX profile index.
 *   RX profiles (us): { 0, 8, 64, 128, 256 } -> GL0 { 0, 4, 32, 64, 128 }
 *   TX profiles (us): { 8, 16, 32, 64, 128 } -> GL1 { 4, 8, 16, 32, 64 } */
static inline uint16_t A222DimProfileGlReg(uint8_t isTx, uint8_t profileIx) {
    static const uint16_t kRxProfilesUs[A222_DIM_PROFILE_COUNT] = {
        0u, 8u, 64u, 128u, 256u
    };
    static const uint16_t kTxProfilesUs[A222_DIM_PROFILE_COUNT] = {
        8u, 16u, 32u, 64u, 128u
    };
    uint8_t ix = (profileIx < A222_DIM_PROFILE_COUNT)
                     ? profileIx
                     : (uint8_t)(A222_DIM_PROFILE_COUNT - 1u);
    uint32_t usec = (isTx != 0u)
                        ? (uint32_t)kTxProfilesUs[ix]
                        : (uint32_t)kRxProfilesUs[ix];
    return A222DimUsecToV2GlReg(usec);
}

static inline void A222DimInit(A222DimState *dim, uint8_t isTx) {
    if (dim == NULL) {
        return;
    }
    (void)isTx;
    A222_MEMZERO(dim, sizeof(*dim));
    dim->ProfileIx = 1u;
    dim->PrevProfileIx = 1u;
    dim->TuneState = (uint8_t)A222_DIM_START_MEASURE;
    dim->CurrentGlReg = (uint16_t)A222_DIM_INITIAL_GL_REG;
}

static inline uint16_t A222DimGetGlReg(const A222DimState *dim, uint8_t isTx) {
    if (dim == NULL) {
        return A222DimProfileGlReg(isTx, 0u);
    }
    if (dim->CurrentGlReg > A222_DIM_MAX_GL_REG) {
        return (uint16_t)A222_DIM_MAX_GL_REG;
    }
    return dim->CurrentGlReg;
}

/* Overflow-safe (count * scale) / denom in unsigned 64-bit arithmetic. */
static inline uint64_t A222DimScaleDivU64(
    uint64_t count,
    uint64_t scale,
    uint64_t denom
) {
    const uint64_t u64Max = ~(uint64_t)0u;

    if (denom == 0u || scale == 0u) {
        return 0u;
    }
    if (count <= u64Max / scale) {
        return (count * scale) / denom;
    }

    uint64_t q = count / denom;
    uint64_t r = count % denom;
    uint64_t hi = (q <= u64Max / scale) ? (q * scale) : u64Max;
    uint64_t lo = (r <= u64Max / scale) ? ((r * scale) / denom) : ((r / denom) * scale);
    if (hi > u64Max - lo) {
        return u64Max;
    }
    return hi + lo;
}

/* Compare curr vs prev with a strict > pct% threshold (overflow-safe).
 * Returns +1 if curr > prev by > pct%, -1 if curr < prev by > pct%, else 0. */
static inline int32_t A222DimCmpSignificant(
    uint64_t curr,
    uint64_t prev,
    uint32_t pct
) {
    if (prev == 0u) {
        return (curr == 0u) ? 0 : 1;
    }

    uint64_t diff = (curr >= prev) ? (curr - prev) : (prev - curr);
    uint64_t thresh = (prev / 100u) * (uint64_t)pct +
                      (((prev % 100u) * (uint64_t)pct) / 100u);
    if (diff <= thresh) {
        return 0;
    }
    return (curr > prev) ? 1 : -1;
}

/* Judge whether current sample improved (+1), degraded (-1), or stayed
 * statistically unchanged (0) relative to previous sample (> 10% threshold). */
static inline int32_t A222DimCompareStats(
    uint64_t pps,
    uint64_t bps,
    uint64_t epms,
    uint64_t prevPps,
    uint64_t prevBps,
    uint64_t prevEpms
) {
    int32_t bpsCmp = A222DimCmpSignificant(bps, prevBps, A222_DIM_SIGNIFICANT_PCT);
    if (bpsCmp != 0) {
        return bpsCmp;
    }

    int32_t ppsCmp = A222DimCmpSignificant(pps, prevPps, A222_DIM_SIGNIFICANT_PCT);
    if (ppsCmp != 0) {
        return ppsCmp;
    }

    int32_t epmsCmp = A222DimCmpSignificant(epms, prevEpms, A222_DIM_SIGNIFICANT_PCT);
    if (epmsCmp != 0) {
        /* Fewer interrupts per ms at equal throughput is BETTER. */
        return -epmsCmp;
    }

    return 0;
}

/* Evaluate per-direction DIM state with monotonic microsecond timestamp and
 * cumulative packet, byte, and interrupt-event counters.
 *
 * Returns A222_TRUE ONLY when CurrentGlReg actually changed (so callers write
 * MMIO GL0/GL1 only on real profile transitions). */
static inline A222Bool A222DimEvaluate(
    A222DimState *dim,
    uint8_t isTx,
    uint64_t nowUs,
    uint64_t pkts,
    uint64_t bytes,
    uint64_t events,
    uint16_t *outNewGlReg
) {
    const uint64_t backwardGuard = ((uint64_t)1u) << 62;

    if (dim == NULL) {
        return A222_FALSE;
    }

    if (dim->TuneState == (uint8_t)A222_DIM_START_MEASURE) {
        dim->StartTimeUs = nowUs;
        dim->StartPkts = pkts;
        dim->StartBytes = bytes;
        dim->StartEvents = events;
        dim->TuneState = (uint8_t)A222_DIM_MEASURE_IN_PROGRESS;
        if (outNewGlReg != NULL) {
            *outNewGlReg = dim->CurrentGlReg;
        }
        return A222_FALSE;
    }

    uint64_t elapsedUs = nowUs - dim->StartTimeUs;
    uint64_t dEvents = events - dim->StartEvents;
    uint64_t dPkts = pkts - dim->StartPkts;
    uint64_t dBytes = bytes - dim->StartBytes;

    /* Reset cleanly on non-monotonic backward jumps while allowing genuine
     * unsigned 64-bit wraparound across UINT64_MAX. */
    if (elapsedUs >= backwardGuard ||
        dEvents >= backwardGuard ||
        dPkts >= backwardGuard ||
        dBytes >= backwardGuard) {
        dim->StartTimeUs = nowUs;
        dim->StartPkts = pkts;
        dim->StartBytes = bytes;
        dim->StartEvents = events;
        dim->TuneState = (uint8_t)A222_DIM_MEASURE_IN_PROGRESS;
        if (outNewGlReg != NULL) {
            *outNewGlReg = dim->CurrentGlReg;
        }
        return A222_FALSE;
    }

    /* When called event-by-event right after programming a new GL register,
     * discard the single transition event so the next window measures purely
     * under the new coalescing setting. */
    if (dim->TuneState == (uint8_t)A222_DIM_APPLY_NEW_PROFILE) {
        if (dEvents < A222_DIM_NEVENTS && elapsedUs < A222_DIM_IDLE_TIMEOUT_US) {
            dim->StartTimeUs = nowUs;
            dim->StartPkts = pkts;
            dim->StartBytes = bytes;
            dim->StartEvents = events;
            dim->TuneState = (uint8_t)A222_DIM_MEASURE_IN_PROGRESS;
            if (outNewGlReg != NULL) {
                *outNewGlReg = dim->CurrentGlReg;
            }
            return A222_FALSE;
        }
        dim->TuneState = (uint8_t)A222_DIM_MEASURE_IN_PROGRESS;
    }

    if (elapsedUs < A222_DIM_MIN_ELAPSED_US) {
        if (outNewGlReg != NULL) {
            *outNewGlReg = dim->CurrentGlReg;
        }
        return A222_FALSE;
    }

    A222Bool idleTimeout = (elapsedUs >= A222_DIM_IDLE_TIMEOUT_US) ? A222_TRUE : A222_FALSE;
    if (dEvents < A222_DIM_NEVENTS && !idleTimeout) {
        if (outNewGlReg != NULL) {
            *outNewGlReg = dim->CurrentGlReg;
        }
        return A222_FALSE;
    }

    uint64_t pps = A222DimScaleDivU64(dPkts, 1000000ULL, elapsedUs);
    uint64_t bps = A222DimScaleDivU64(dBytes, 1000000ULL, elapsedUs);
    uint64_t epms = A222DimScaleDivU64(dEvents, 1000ULL, elapsedUs);

    A222Bool isLowRate = (pps < A222_DIM_IDLE_PPS_THRD && bps < A222_DIM_IDLE_BPS_THRD)
                             ? A222_TRUE
                             : A222_FALSE;
    A222Bool keepPrevStats = A222_FALSE;

    if (isLowRate) {
        if (dim->ProfileIx > 0u) {
            dim->PrevProfileIx = dim->ProfileIx;
            dim->ProfileIx = idleTimeout ? 0u : (uint8_t)(dim->ProfileIx - 1u);
            dim->LastStepDir = (uint8_t)A222_DIM_STEP_LEFT;
            dim->StepsRight = 0u;
            if (dim->StepsLeft < 255u) {
                dim->StepsLeft++;
            }
            dim->Tired = (dim->ProfileIx == 0u) ? 1u : 0u;
        } else {
            dim->Tired = 1u;
            dim->LastStepDir = (uint8_t)A222_DIM_STEP_STAY;
            dim->StepsRight = 0u;
            dim->StepsLeft = 0u;
        }
    } else if (dim->Tired != 0u) {
        int32_t bpsShift = A222DimCmpSignificant(bps, dim->PrevBps, A222_DIM_SHIFT_PCT);
        int32_t ppsShift = A222DimCmpSignificant(pps, dim->PrevPps, A222_DIM_SHIFT_PCT);
        if (bpsShift == 0 && ppsShift == 0) {
            keepPrevStats = A222_TRUE;
        } else {
            int32_t dirHint = (bpsShift != 0) ? bpsShift : ppsShift;
            dim->Tired = 0u;
            dim->StepsRight = 0u;
            dim->StepsLeft = 0u;
            if (dirHint > 0 && (uint32_t)dim->ProfileIx + 1u < A222_DIM_PROFILE_COUNT) {
                dim->PrevProfileIx = dim->ProfileIx;
                dim->ProfileIx = (uint8_t)(dim->ProfileIx + 1u);
                dim->LastStepDir = (uint8_t)A222_DIM_STEP_RIGHT;
                dim->StepsRight = 1u;
            } else if (dirHint < 0 && dim->ProfileIx > 0u) {
                dim->PrevProfileIx = dim->ProfileIx;
                dim->ProfileIx = (uint8_t)(dim->ProfileIx - 1u);
                dim->LastStepDir = (uint8_t)A222_DIM_STEP_LEFT;
                dim->StepsLeft = 1u;
            } else {
                dim->LastStepDir = (uint8_t)A222_DIM_STEP_STAY;
            }
        }
    } else if (dim->HasPrevStats == 0u || dim->LastStepDir == (uint8_t)A222_DIM_STEP_STAY) {
        if ((uint32_t)dim->ProfileIx + 1u < A222_DIM_PROFILE_COUNT) {
            dim->PrevProfileIx = dim->ProfileIx;
            dim->ProfileIx = (uint8_t)(dim->ProfileIx + 1u);
            dim->LastStepDir = (uint8_t)A222_DIM_STEP_RIGHT;
            dim->StepsRight = 1u;
            dim->StepsLeft = 0u;
        } else {
            dim->Tired = 1u;
            dim->LastStepDir = (uint8_t)A222_DIM_STEP_STAY;
        }
    } else {
        int32_t cmp = A222DimCompareStats(
            pps,
            bps,
            epms,
            dim->PrevPps,
            dim->PrevBps,
            dim->PrevEpms
        );

        if (cmp > 0) {
            if (dim->LastStepDir == (uint8_t)A222_DIM_STEP_RIGHT) {
                if ((uint32_t)dim->ProfileIx + 1u < A222_DIM_PROFILE_COUNT &&
                    dim->StepsRight < A222_DIM_TIRED_STEPS) {
                    dim->PrevProfileIx = dim->ProfileIx;
                    dim->ProfileIx = (uint8_t)(dim->ProfileIx + 1u);
                    dim->StepsRight++;
                    dim->StepsLeft = 0u;
                } else {
                    dim->Tired = 1u;
                    dim->LastStepDir = (uint8_t)A222_DIM_STEP_STAY;
                }
            } else {
                if (dim->ProfileIx > 0u && dim->StepsLeft < A222_DIM_TIRED_STEPS) {
                    dim->PrevProfileIx = dim->ProfileIx;
                    dim->ProfileIx = (uint8_t)(dim->ProfileIx - 1u);
                    dim->StepsLeft++;
                    dim->StepsRight = 0u;
                } else {
                    dim->Tired = 1u;
                    dim->LastStepDir = (uint8_t)A222_DIM_STEP_STAY;
                }
            }
        } else if (cmp < 0) {
            /* Last step degraded performance: revert and park on known-good stats. */
            dim->ProfileIx = dim->PrevProfileIx;
            dim->Tired = 1u;
            dim->LastStepDir = (uint8_t)A222_DIM_STEP_STAY;
            dim->StepsRight = 0u;
            dim->StepsLeft = 0u;
            keepPrevStats = A222_TRUE;
        } else {
            /* No significant (> 10%) difference: if still under heavy IRQ load
             * (>= 16K IRQs/s) while probing right, continue stepping past small
             * GL values (e.g. 8 us -> 64 us); otherwise avoid extra latency and
             * revert/park when stepping right, or prefer lower latency when left. */
            if (dim->LastStepDir == (uint8_t)A222_DIM_STEP_RIGHT) {
                if (epms >= A222_DIM_HIGH_EPMS_THRD &&
                    (uint32_t)dim->ProfileIx + 1u < A222_DIM_PROFILE_COUNT &&
                    dim->StepsRight < A222_DIM_TIRED_STEPS) {
                    dim->PrevProfileIx = dim->ProfileIx;
                    dim->ProfileIx = (uint8_t)(dim->ProfileIx + 1u);
                    dim->StepsRight++;
                    dim->StepsLeft = 0u;
                } else {
                    dim->ProfileIx = dim->PrevProfileIx;
                    dim->Tired = 1u;
                    dim->LastStepDir = (uint8_t)A222_DIM_STEP_STAY;
                    dim->StepsRight = 0u;
                    dim->StepsLeft = 0u;
                    keepPrevStats = A222_TRUE;
                }
            } else if (dim->ProfileIx > 0u && dim->StepsLeft < A222_DIM_TIRED_STEPS) {
                dim->PrevProfileIx = dim->ProfileIx;
                dim->ProfileIx = (uint8_t)(dim->ProfileIx - 1u);
                dim->StepsLeft++;
                dim->StepsRight = 0u;
            } else {
                dim->Tired = 1u;
                dim->LastStepDir = (uint8_t)A222_DIM_STEP_STAY;
            }
        }
    }

    if (!keepPrevStats) {
        dim->PrevPps = pps;
        dim->PrevBps = bps;
        dim->PrevEpms = epms;
        dim->HasPrevStats = 1u;
    }

    dim->StartTimeUs = nowUs;
    dim->StartPkts = pkts;
    dim->StartBytes = bytes;
    dim->StartEvents = events;

    uint16_t newGlReg = A222DimProfileGlReg(isTx, dim->ProfileIx);
    if (newGlReg != dim->CurrentGlReg) {
        dim->CurrentGlReg = newGlReg;
        dim->TuneState = (uint8_t)A222_DIM_APPLY_NEW_PROFILE;
        if (outNewGlReg != NULL) {
            *outNewGlReg = newGlReg;
        }
        return A222_TRUE;
    }

    dim->TuneState = (uint8_t)A222_DIM_MEASURE_IN_PROGRESS;
    if (outNewGlReg != NULL) {
        *outNewGlReg = dim->CurrentGlReg;
    }
    return A222_FALSE;
}

#endif /* A222_DIM_H */
