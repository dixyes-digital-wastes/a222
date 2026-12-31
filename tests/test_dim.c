// SPDX-License-Identifier: AGPL-3.0-or-later

#include "a222_proto.h"
#include "dim.h"
#include "test_framework.h"

static void TestDimUsecToV2GlReg(void) {
    ASSERT_EQ(A222DimUsecToV2GlReg(0u), 0u);
    ASSERT_EQ(A222DimUsecToV2GlReg(1u), 0u);
    ASSERT_EQ(A222DimUsecToV2GlReg(2u), 1u);
    ASSERT_EQ(A222DimUsecToV2GlReg(8u), 4u);
    ASSERT_EQ(A222DimUsecToV2GlReg(20u), 0x0Au);
    ASSERT_EQ(A222DimUsecToV2GlReg(64u), 32u);
    ASSERT_EQ(A222DimUsecToV2GlReg(128u), 64u);
    ASSERT_EQ(A222DimUsecToV2GlReg(256u), 128u);
    ASSERT_EQ(A222DimUsecToV2GlReg(8160u), A222_DIM_MAX_GL_REG);
    ASSERT_EQ(A222DimUsecToV2GlReg(8161u), A222_DIM_MAX_GL_REG);
    ASSERT_EQ(A222DimUsecToV2GlReg(8162u), A222_DIM_MAX_GL_REG);
    ASSERT_EQ(A222DimUsecToV2GlReg(99999u), A222_DIM_MAX_GL_REG);
    ASSERT_EQ(A222DimUsecToV2GlReg(0xFFFFFFFFu), A222_DIM_MAX_GL_REG);

    /* Verify EQE-mode RX and TX profile register tables */
    ASSERT_EQ(A222DimProfileGlReg(0u, 0u), 0u);
    ASSERT_EQ(A222DimProfileGlReg(0u, 1u), 4u);
    ASSERT_EQ(A222DimProfileGlReg(0u, 2u), 32u);
    ASSERT_EQ(A222DimProfileGlReg(0u, 3u), 64u);
    ASSERT_EQ(A222DimProfileGlReg(0u, 4u), 128u);
    ASSERT_EQ(A222DimProfileGlReg(0u, 99u), 128u);

    ASSERT_EQ(A222DimProfileGlReg(1u, 0u), 4u);
    ASSERT_EQ(A222DimProfileGlReg(1u, 1u), 8u);
    ASSERT_EQ(A222DimProfileGlReg(1u, 2u), 16u);
    ASSERT_EQ(A222DimProfileGlReg(1u, 3u), 32u);
    ASSERT_EQ(A222DimProfileGlReg(1u, 4u), 64u);
    ASSERT_EQ(A222DimProfileGlReg(1u, 99u), 64u);
}

static void TestCalcMinTxFrameLen(void) {
    ASSERT_EQ(A222_ITR_ADAPTIVE, 6u);
    ASSERT_EQ(A222_MIN_TX_LEN, 33u);
    ASSERT_EQ(A222_MIN_TUN_TX_LEN, 65u);

    ASSERT_EQ(A222CalcMinTxFrameLen(0u), 33u);
    ASSERT_EQ(A222CalcMinTxFrameLen(A222_FALSE), 33u);
    ASSERT_EQ(A222CalcMinTxFrameLen(1u), 65u);
    ASSERT_EQ(A222CalcMinTxFrameLen(A222_TRUE), 65u);
    ASSERT_EQ(A222CalcMinTxFrameLen(2u), 65u);

    /* Coexistence check with a222_proto.h V2 UDP tunnel-port erratum helper */
    ASSERT_EQ(A222CalcMinTxFrameLen(A222IsV2UdpCsumBugPort(4789u)), 65u);
    ASSERT_EQ(A222CalcMinTxFrameLen(A222IsV2UdpCsumBugPort(4790u)), 65u);
    ASSERT_EQ(A222CalcMinTxFrameLen(A222IsV2UdpCsumBugPort(6081u)), 65u);
    ASSERT_EQ(A222CalcMinTxFrameLen(A222IsV2UdpCsumBugPort(443u)), 33u);
    ASSERT_EQ(A222CalcMinTxFrameLen(A222IsV2UdpCsumBugPort(53u)), 33u);
}

static void TestDimInit(void) {
    A222DimState rxDim;
    A222DimState txDim;

    /* Fill with garbage before init to verify full zeroing */
    memset(&rxDim, 0xA5, sizeof(rxDim));
    memset(&txDim, 0x5A, sizeof(txDim));

    A222DimInit(&rxDim, 0u);
    ASSERT_EQ(rxDim.ProfileIx, 1u);
    ASSERT_EQ(rxDim.PrevProfileIx, 1u);
    ASSERT_EQ(rxDim.TuneState, A222_DIM_START_MEASURE);
    ASSERT_EQ(rxDim.StepsRight, 0u);
    ASSERT_EQ(rxDim.StepsLeft, 0u);
    ASSERT_EQ(rxDim.Tired, 0u);
    ASSERT_EQ(rxDim.CurrentGlReg, A222_DIM_INITIAL_GL_REG);
    ASSERT_EQ(A222DimGetGlReg(&rxDim, 0u), A222_DIM_INITIAL_GL_REG);

    A222DimInit(&txDim, 1u);
    ASSERT_EQ(txDim.ProfileIx, 1u);
    ASSERT_EQ(txDim.PrevProfileIx, 1u);
    ASSERT_EQ(txDim.TuneState, A222_DIM_START_MEASURE);
    ASSERT_EQ(txDim.Tired, 0u);
    ASSERT_EQ(txDim.CurrentGlReg, A222_DIM_INITIAL_GL_REG);
    ASSERT_EQ(A222DimGetGlReg(&txDim, 1u), A222_DIM_INITIAL_GL_REG);

    /* NULL safety */
    A222DimInit(NULL, 0u);
    ASSERT_EQ(A222DimGetGlReg(NULL, 0u), 0u);
    ASSERT_EQ(A222DimGetGlReg(NULL, 1u), 4u);
    ASSERT_FALSE(A222DimEvaluate(NULL, 0u, 1000ULL, 100ULL, 150000ULL, 64ULL, NULL));
}

/* Helper simulating realistic closed-loop hardware IRQ pacing under active GL:
 * at steady bulk rate (bytesPerSec, pktsPerSec), interrupts fire every
 * max(glUs, 2 us), accumulating at least 64 events and >= 1000 us elapsed. */
static void AdvanceBulkWindow(
    uint16_t curGlReg,
    uint64_t targetPps,
    uint64_t targetBps,
    uint64_t *ioNowUs,
    uint64_t *ioPkts,
    uint64_t *ioBytes,
    uint64_t *ioEvents
) {
    uint64_t intervalUs = (uint64_t)curGlReg * 2ULL;
    if (intervalUs < 2ULL) {
        intervalUs = 2ULL;
    }
    uint64_t dtUs = (uint64_t)A222_DIM_NEVENTS * intervalUs;
    uint64_t dEvents = A222_DIM_NEVENTS;
    if (dtUs < A222_DIM_MIN_ELAPSED_US) {
        dtUs = A222_DIM_MIN_ELAPSED_US;
        dEvents = dtUs / intervalUs;
    }
    *ioNowUs += dtUs;
    *ioEvents += dEvents;
    *ioPkts += (targetPps * dtUs) / 1000000ULL;
    *ioBytes += (targetBps * dtUs) / 1000000ULL;
}

static void TestDimBulkTrafficRampsUpRx(void) {
    A222DimState dim;
    uint16_t newGl = 0u;
    uint64_t nowUs = 100000ULL;
    uint64_t pkts = 0ULL;
    uint64_t bytes = 0ULL;
    uint64_t events = 0ULL;
    const uint64_t bulkPps = 800000ULL;      /* 800 kpps */
    const uint64_t bulkBps = 1200000000ULL;  /* 1.2 GB/s (~9.6 Gbps) */

    A222DimInit(&dim, 0u);

    /* First call only establishes baseline */
    ASSERT_FALSE(A222DimEvaluate(&dim, 0u, nowUs, pkts, bytes, events, &newGl));
    ASSERT_EQ(newGl, A222_DIM_INITIAL_GL_REG);
    ASSERT_EQ(dim.TuneState, A222_DIM_MEASURE_IN_PROGRESS);

    /* Window 1 (20 us): ramps to profile 2 (64 us -> GL 32) */
    AdvanceBulkWindow(dim.CurrentGlReg, bulkPps, bulkBps, &nowUs, &pkts, &bytes, &events);
    ASSERT_TRUE(A222DimEvaluate(&dim, 0u, nowUs, pkts, bytes, events, &newGl));
    ASSERT_EQ(newGl, 32u);
    ASSERT_EQ(dim.ProfileIx, 2u);
    ASSERT_EQ(A222DimGetGlReg(&dim, 0u), 32u);

    /* Window 2 (64 us): epms drops -> ramps to profile 3 (128 us -> GL 64) */
    AdvanceBulkWindow(dim.CurrentGlReg, bulkPps, bulkBps, &nowUs, &pkts, &bytes, &events);
    ASSERT_TRUE(A222DimEvaluate(&dim, 0u, nowUs, pkts, bytes, events, &newGl));
    ASSERT_EQ(newGl, 64u);
    ASSERT_EQ(dim.ProfileIx, 3u);

    /* Window 3 (128 us): epms drops -> ramps to profile 4 (256 us -> GL 128) */
    AdvanceBulkWindow(dim.CurrentGlReg, bulkPps, bulkBps, &nowUs, &pkts, &bytes, &events);
    ASSERT_TRUE(A222DimEvaluate(&dim, 0u, nowUs, pkts, bytes, events, &newGl));
    ASSERT_EQ(newGl, 128u);
    ASSERT_EQ(dim.ProfileIx, 4u);

    /* Window 4 (256 us): already at top profile -> parks with no further MMIO write */
    AdvanceBulkWindow(dim.CurrentGlReg, bulkPps, bulkBps, &nowUs, &pkts, &bytes, &events);
    ASSERT_FALSE(A222DimEvaluate(&dim, 0u, nowUs, pkts, bytes, events, &newGl));
    ASSERT_EQ(newGl, 128u);
    ASSERT_EQ(dim.Tired, 1u);
}

static void TestDimBulkTrafficRampsUpTx(void) {
    A222DimState dim;
    uint16_t newGl = 0u;
    uint64_t nowUs = 500000ULL;
    uint64_t pkts = 0ULL;
    uint64_t bytes = 0ULL;
    uint64_t events = 0ULL;
    const uint64_t bulkPps = 600000ULL;
    const uint64_t bulkBps = 1000000000ULL;

    A222DimInit(&dim, 1u);
    ASSERT_FALSE(A222DimEvaluate(&dim, 1u, nowUs, pkts, bytes, events, &newGl));

    /* 20 us -> 32 us (GL 16) */
    AdvanceBulkWindow(dim.CurrentGlReg, bulkPps, bulkBps, &nowUs, &pkts, &bytes, &events);
    ASSERT_TRUE(A222DimEvaluate(&dim, 1u, nowUs, pkts, bytes, events, &newGl));
    ASSERT_EQ(newGl, 16u);
    ASSERT_EQ(dim.ProfileIx, 2u);

    /* 32 us -> 64 us (GL 32) */
    AdvanceBulkWindow(dim.CurrentGlReg, bulkPps, bulkBps, &nowUs, &pkts, &bytes, &events);
    ASSERT_TRUE(A222DimEvaluate(&dim, 1u, nowUs, pkts, bytes, events, &newGl));
    ASSERT_EQ(newGl, 32u);
    ASSERT_EQ(dim.ProfileIx, 3u);

    /* 64 us -> 128 us (GL 64) */
    AdvanceBulkWindow(dim.CurrentGlReg, bulkPps, bulkBps, &nowUs, &pkts, &bytes, &events);
    ASSERT_TRUE(A222DimEvaluate(&dim, 1u, nowUs, pkts, bytes, events, &newGl));
    ASSERT_EQ(newGl, 64u);
    ASSERT_EQ(dim.ProfileIx, 4u);

    /* Settled at max TX profile */
    AdvanceBulkWindow(dim.CurrentGlReg, bulkPps, bulkBps, &nowUs, &pkts, &bytes, &events);
    ASSERT_FALSE(A222DimEvaluate(&dim, 1u, nowUs, pkts, bytes, events, &newGl));
    ASSERT_EQ(newGl, 64u);
    ASSERT_EQ(dim.Tired, 1u);
}

static void TestDimLowRateAndIdleDropsToMinLatency(void) {
    A222DimState rxDim;
    A222DimState txDim;
    uint16_t newGl = 0u;
    uint64_t nowUs = 100000ULL;
    uint64_t pkts = 0ULL;
    uint64_t bytes = 0ULL;
    uint64_t events = 0ULL;

    /* Part A: Ramp RX to 256 us, then drop to low-rate interactive traffic (500 pps, 50 KB/s) */
    A222DimInit(&rxDim, 0u);
    ASSERT_FALSE(A222DimEvaluate(&rxDim, 0u, nowUs, pkts, bytes, events, &newGl));
    for (int i = 0; i < 3; i++) {
        AdvanceBulkWindow(rxDim.CurrentGlReg, 800000ULL, 1200000000ULL, &nowUs, &pkts, &bytes, &events);
        ASSERT_TRUE(A222DimEvaluate(&rxDim, 0u, nowUs, pkts, bytes, events, &newGl));
    }
    ASSERT_EQ(rxDim.CurrentGlReg, 128u); /* 256 us */
    ASSERT_EQ(rxDim.ProfileIx, 4u);

    /* Step down through 3 -> 2 -> 1 -> 0 on low-rate windows (< 2000 pps & < 1 MB/s) */
    for (int step = 0; step < 4; step++) {
        nowUs += 200000ULL; /* 200 ms */
        events += A222_DIM_NEVENTS;
        pkts += 100ULL;     /* 500 pps */
        bytes += 10000ULL;  /* 50 KB/s */
        ASSERT_TRUE(A222DimEvaluate(&rxDim, 0u, nowUs, pkts, bytes, events, &newGl));
    }
    ASSERT_EQ(rxDim.ProfileIx, 0u);
    ASSERT_EQ(rxDim.CurrentGlReg, 0u); /* 0 us lowest RX latency */
    ASSERT_EQ(newGl, 0u);

    /* Continued low-rate stays cleanly at profile 0 without spurious MMIO writes */
    nowUs += 200000ULL;
    events += A222_DIM_NEVENTS;
    pkts += 100ULL;
    bytes += 10000ULL;
    ASSERT_FALSE(A222DimEvaluate(&rxDim, 0u, nowUs, pkts, bytes, events, &newGl));
    ASSERT_EQ(newGl, 0u);

    /* Part B: Ramp TX to 128 us, then trigger 2-second idle timeout with only 2 events */
    nowUs = 100000ULL;
    pkts = 0ULL;
    bytes = 0ULL;
    events = 0ULL;
    A222DimInit(&txDim, 1u);
    ASSERT_FALSE(A222DimEvaluate(&txDim, 1u, nowUs, pkts, bytes, events, &newGl));
    for (int i = 0; i < 3; i++) {
        AdvanceBulkWindow(txDim.CurrentGlReg, 600000ULL, 1000000000ULL, &nowUs, &pkts, &bytes, &events);
        ASSERT_TRUE(A222DimEvaluate(&txDim, 1u, nowUs, pkts, bytes, events, &newGl));
    }
    ASSERT_EQ(txDim.CurrentGlReg, 64u); /* 128 us */

    /* Idle for 2.5 seconds with only 2 ping packets -> immediate drop to profile 0 (8 us -> GL 4) */
    nowUs += 2500000ULL;
    events += 2ULL;
    pkts += 2ULL;
    bytes += 196ULL;
    ASSERT_TRUE(A222DimEvaluate(&txDim, 1u, nowUs, pkts, bytes, events, &newGl));
    ASSERT_EQ(txDim.ProfileIx, 0u);
    ASSERT_EQ(newGl, 4u);
    ASSERT_EQ(A222DimGetGlReg(&txDim, 1u), 4u);
}

static void TestDimDegradationReversalAndParkedHysteresis(void) {
    A222DimState dim;
    uint16_t newGl = 0u;
    uint64_t nowUs = 100000ULL;
    uint64_t pkts = 0ULL;
    uint64_t bytes = 0ULL;
    uint64_t events = 0ULL;

    A222DimInit(&dim, 0u);
    ASSERT_FALSE(A222DimEvaluate(&dim, 0u, nowUs, pkts, bytes, events, &newGl));

    /* Window 1 at 20 us -> step RIGHT to profile 2 (64 us, GL 32) */
    AdvanceBulkWindow(dim.CurrentGlReg, 500000ULL, 1000000000ULL, &nowUs, &pkts, &bytes, &events);
    ASSERT_TRUE(A222DimEvaluate(&dim, 0u, nowUs, pkts, bytes, events, &newGl));
    ASSERT_EQ(newGl, 32u);
    ASSERT_EQ(dim.ProfileIx, 2u);

    /* Window 2 at 64 us: same 1 GB/s, lower epms -> step RIGHT to profile 3 (128 us, GL 64) */
    AdvanceBulkWindow(dim.CurrentGlReg, 500000ULL, 1000000000ULL, &nowUs, &pkts, &bytes, &events);
    ASSERT_TRUE(A222DimEvaluate(&dim, 0u, nowUs, pkts, bytes, events, &newGl));
    ASSERT_EQ(newGl, 64u);
    ASSERT_EQ(dim.ProfileIx, 3u);

    /* Window 3 at 128 us: simulated throughput degrades by 30% (700 MB/s) ->
     * must step BACK to profile 2 (64 us, GL 32) and park (Tired=1)! */
    AdvanceBulkWindow(dim.CurrentGlReg, 350000ULL, 700000000ULL, &nowUs, &pkts, &bytes, &events);
    ASSERT_TRUE(A222DimEvaluate(&dim, 0u, nowUs, pkts, bytes, events, &newGl));
    ASSERT_EQ(newGl, 32u);
    ASSERT_EQ(dim.ProfileIx, 2u);
    ASSERT_EQ(dim.Tired, 1u);

    /* Steady traffic back at profile 2 (1 GB/s): must stay parked with ZERO oscillation! */
    for (int i = 0; i < 20; i++) {
        AdvanceBulkWindow(dim.CurrentGlReg, 500000ULL, 1000000000ULL, &nowUs, &pkts, &bytes, &events);
        ASSERT_FALSE(A222DimEvaluate(&dim, 0u, nowUs, pkts, bytes, events, &newGl));
        ASSERT_EQ(newGl, 32u);
        ASSERT_EQ(dim.ProfileIx, 2u);
        ASSERT_EQ(dim.Tired, 1u);
    }

    /* Minor jitter (< 25%, e.g. +15%) must NOT wake parked DIM */
    AdvanceBulkWindow(dim.CurrentGlReg, 550000ULL, 1150000000ULL, &nowUs, &pkts, &bytes, &events);
    ASSERT_FALSE(A222DimEvaluate(&dim, 0u, nowUs, pkts, bytes, events, &newGl));
    ASSERT_EQ(dim.ProfileIx, 2u);
    ASSERT_EQ(dim.Tired, 1u);
}

static void TestDimTrafficRegimeShiftWakesParked(void) {
    A222DimState dim;
    uint16_t newGl = 0u;
    uint64_t nowUs = 100000ULL;
    uint64_t pkts = 0ULL;
    uint64_t bytes = 0ULL;
    uint64_t events = 0ULL;

    /* Start idle -> park at profile 0 (0 us) */
    A222DimInit(&dim, 0u);
    ASSERT_FALSE(A222DimEvaluate(&dim, 0u, nowUs, pkts, bytes, events, &newGl));

    nowUs += 2500000ULL;
    events += 1ULL;
    pkts += 1ULL;
    bytes += 64ULL;
    ASSERT_TRUE(A222DimEvaluate(&dim, 0u, nowUs, pkts, bytes, events, &newGl));
    ASSERT_EQ(dim.ProfileIx, 0u);
    ASSERT_EQ(newGl, 0u);
    ASSERT_EQ(dim.Tired, 1u);

    /* Traffic regime shifts massively from idle to bulk 10 Gbps -> must wake up and ramp! */
    AdvanceBulkWindow(dim.CurrentGlReg, 800000ULL, 1200000000ULL, &nowUs, &pkts, &bytes, &events);
    ASSERT_TRUE(A222DimEvaluate(&dim, 0u, nowUs, pkts, bytes, events, &newGl));
    ASSERT_EQ(dim.Tired, 0u);
    ASSERT_EQ(dim.ProfileIx, 1u);
    ASSERT_EQ(newGl, 4u);

    /* Continue ramping up under bulk load */
    AdvanceBulkWindow(dim.CurrentGlReg, 800000ULL, 1200000000ULL, &nowUs, &pkts, &bytes, &events);
    ASSERT_TRUE(A222DimEvaluate(&dim, 0u, nowUs, pkts, bytes, events, &newGl));
    ASSERT_EQ(dim.ProfileIx, 2u);
    ASSERT_EQ(newGl, 32u);

    /* Park at profile 2 via degradation at profile 3 */
    AdvanceBulkWindow(dim.CurrentGlReg, 800000ULL, 1200000000ULL, &nowUs, &pkts, &bytes, &events);
    ASSERT_TRUE(A222DimEvaluate(&dim, 0u, nowUs, pkts, bytes, events, &newGl));
    ASSERT_EQ(dim.ProfileIx, 3u);

    AdvanceBulkWindow(dim.CurrentGlReg, 400000ULL, 600000000ULL, &nowUs, &pkts, &bytes, &events);
    ASSERT_TRUE(A222DimEvaluate(&dim, 0u, nowUs, pkts, bytes, events, &newGl));
    ASSERT_EQ(dim.ProfileIx, 2u);
    ASSERT_EQ(dim.Tired, 1u);

    /* Now traffic regime drops by > 25% (from 1.2 GB/s to 400 MB/s, still above idle) ->
     * wakes parked DIM and probes lower coalescing profile 1! */
    AdvanceBulkWindow(dim.CurrentGlReg, 300000ULL, 400000000ULL, &nowUs, &pkts, &bytes, &events);
    ASSERT_TRUE(A222DimEvaluate(&dim, 0u, nowUs, pkts, bytes, events, &newGl));
    ASSERT_EQ(dim.Tired, 0u);
    ASSERT_EQ(dim.ProfileIx, 1u);
    ASSERT_EQ(newGl, 4u);
}

static void TestDimZeroElapsedAndWraparoundSafety(void) {
    A222DimState dim;
    uint16_t newGl = 0u;

    A222DimInit(&dim, 0u);
    ASSERT_FALSE(A222DimEvaluate(&dim, 0u, 10000ULL, 0ULL, 0ULL, 0ULL, &newGl));

    /* Zero elapsed time with >= 64 events: must NOT divide by zero */
    ASSERT_FALSE(A222DimEvaluate(&dim, 0u, 10000ULL, 1000ULL, 1500000ULL, 100ULL, &newGl));
    ASSERT_EQ(newGl, A222_DIM_INITIAL_GL_REG);

    /* Sub-millisecond elapsed time (< 1000 us): must defer evaluation */
    ASSERT_FALSE(A222DimEvaluate(&dim, 0u, 10500ULL, 1000ULL, 1500000ULL, 100ULL, &newGl));
    ASSERT_EQ(newGl, A222_DIM_INITIAL_GL_REG);

    /* Backward clock jump: must safely re-baseline without bogus rates */
    ASSERT_FALSE(A222DimEvaluate(&dim, 0u, 5000ULL, 2000ULL, 3000000ULL, 200ULL, &newGl));
    ASSERT_EQ(dim.StartTimeUs, 5000ULL);
    ASSERT_EQ(dim.StartEvents, 200ULL);

    /* Genuine 64-bit counter wraparound across UINT64_MAX on all counters */
    A222DimInit(&dim, 0u);
    uint64_t t0 = (~(uint64_t)0ULL) - 1000ULL;
    uint64_t p0 = (~(uint64_t)0ULL) - 500ULL;
    uint64_t b0 = (~(uint64_t)0ULL) - 500000ULL;
    uint64_t e0 = (~(uint64_t)0ULL) - 20ULL;
    ASSERT_FALSE(A222DimEvaluate(&dim, 0u, t0, p0, b0, e0, &newGl));

    /* Advance across UINT64_MAX wrap boundary by 2000 us, 64 events, 1000 pkts, 1.5 MB */
    uint64_t t1 = t0 + 2000ULL;
    uint64_t p1 = p0 + 1000ULL;
    uint64_t b1 = b0 + 1500000ULL;
    uint64_t e1 = e0 + 64ULL;
    ASSERT_TRUE(t1 < t0);
    ASSERT_TRUE(p1 < p0);
    ASSERT_TRUE(b1 < b0);
    ASSERT_TRUE(e1 < e0);

    ASSERT_TRUE(A222DimEvaluate(&dim, 0u, t1, p1, b1, e1, &newGl));
    ASSERT_EQ(dim.ProfileIx, 2u);
    ASSERT_EQ(newGl, 32u);

    /* Overflow-safe rate math with extreme byte count (near 2^61 bytes in 1 s) */
    uint64_t hugeBytes = ((uint64_t)1ULL) << 60;
    uint64_t scaled = A222DimScaleDivU64(hugeBytes, 1000000ULL, 1000000ULL);
    ASSERT_U64_EQ(scaled, hugeBytes);
    ASSERT_U64_EQ(A222DimScaleDivU64(100ULL, 1000000ULL, 0ULL), 0ULL);
}

static void TestDimEventByEventDpcFlow(void) {
    A222DimState dim;
    uint16_t newGl = 0u;
    uint64_t nowUs = 1000000ULL;
    uint64_t pkts = 0ULL;
    uint64_t bytes = 0ULL;
    uint64_t events = 0ULL;
    uint32_t glChanges = 0u;

    A222DimInit(&dim, 0u);

    /* Simulate 400 individual interrupt DPC callbacks under bulk 10 Gbps RX load.
     * Verify MMIO GL register writes happen ONLY on actual profile changes (3 times:
     * 0x0A -> 32 -> 64 -> 128), and then DIM parks cleanly. */
    for (uint32_t irq = 0u; irq < 400u; irq++) {
        uint64_t stepUs = (uint64_t)A222DimGetGlReg(&dim, 0u) * 2ULL;
        if (stepUs < 20ULL) {
            stepUs = 20ULL;
        }
        nowUs += stepUs;
        events += 1ULL;
        pkts += (800000ULL * stepUs) / 1000000ULL;
        bytes += (1200000000ULL * stepUs) / 1000000ULL;

        if (A222DimEvaluate(&dim, 0u, nowUs, pkts, bytes, events, &newGl)) {
            glChanges++;
            ASSERT_EQ(dim.TuneState, A222_DIM_APPLY_NEW_PROFILE);
        }
    }

    ASSERT_EQ(glChanges, 3u);
    ASSERT_EQ(dim.ProfileIx, 4u);
    ASSERT_EQ(dim.CurrentGlReg, 128u);
    ASSERT_EQ(dim.Tired, 1u);
}

int main(void) {
    RUN_TEST(TestDimUsecToV2GlReg);
    RUN_TEST(TestCalcMinTxFrameLen);
    RUN_TEST(TestDimInit);
    RUN_TEST(TestDimBulkTrafficRampsUpRx);
    RUN_TEST(TestDimBulkTrafficRampsUpTx);
    RUN_TEST(TestDimLowRateAndIdleDropsToMinLatency);
    RUN_TEST(TestDimDegradationReversalAndParkedHysteresis);
    RUN_TEST(TestDimTrafficRegimeShiftWakesParked);
    RUN_TEST(TestDimZeroElapsedAndWraparoundSafety);
    RUN_TEST(TestDimEventByEventDpcFlow);

    TEST_SUMMARY();
    return (gTestsFailed == 0) ? 0 : 1;
}
