// SPDX-License-Identifier: AGPL-3.0-or-later

#include "selftest_logic.h"
#include "test_framework.h"

static void TestLedHoldRefcountAndAutoRestore(void) {
    A222LedHoldState state;
    A222LedHandleState h1;
    A222LedHandleState h2;
    uint8_t needOn = 0u;
    uint8_t needOff = 0u;

    A222LedStateInit(&state);
    A222LedHandleInit(&h1);
    A222LedHandleInit(&h2);

    ASSERT_EQ(state.ActiveHolds, 0u);
    ASSERT_EQ(state.Generation, 1u);
    ASSERT_FALSE(h1.Holding);

    // 0 -> 1 transition triggers HW ON
    ASSERT_TRUE(A222LedBeginHold(&state, &h1, &needOn));
    ASSERT_EQ(needOn, 1u);
    ASSERT_EQ(state.ActiveHolds, 1u);
    ASSERT_TRUE(h1.Holding);
    ASSERT_EQ(h1.Generation, 1u);

    // Second acquire on same handle is idempotent (stays 1, no duplicate HW ON)
    needOn = 0xFFu;
    ASSERT_TRUE(A222LedBeginHold(&state, &h1, &needOn));
    ASSERT_EQ(needOn, 0u);
    ASSERT_EQ(state.ActiveHolds, 1u);

    // Second handle acquires: 1 -> 2, LED already ON so needOn == 0
    ASSERT_TRUE(A222LedBeginHold(&state, &h2, &needOn));
    ASSERT_EQ(needOn, 0u);
    ASSERT_EQ(state.ActiveHolds, 2u);
    ASSERT_TRUE(h2.Holding);

    // Release h1: 2 -> 1, LED stays ON
    needOff = 0xFFu;
    A222LedReleaseHold(&state, &h1, &needOff);
    ASSERT_EQ(needOff, 0u);
    ASSERT_EQ(state.ActiveHolds, 1u);
    ASSERT_FALSE(h1.Holding);

    // Duplicate release on h1 is a safe no-op
    A222LedReleaseHold(&state, &h1, &needOff);
    ASSERT_EQ(needOff, 0u);
    ASSERT_EQ(state.ActiveHolds, 1u);

    // Simulate EvtFileCleanup on h2 (e.g. Ctrl+C / process crash): 1 -> 0 turns LED OFF
    A222LedReleaseHold(&state, &h2, &needOff);
    ASSERT_EQ(needOff, 1u);
    ASSERT_EQ(state.ActiveHolds, 0u);
    ASSERT_FALSE(h2.Holding);

    // Releasing again is idempotent no-op
    A222LedReleaseHold(&state, &h2, &needOff);
    ASSERT_EQ(needOff, 0u);
    ASSERT_EQ(state.ActiveHolds, 0u);
}

static void TestLedHoldRollbackOnNotSupported(void) {
    A222LedHoldState state;
    A222LedHandleState h1;
    uint8_t needOn = 0u;
    uint8_t needOff = 0u;

    A222LedStateInit(&state);
    A222LedHandleInit(&h1);

    ASSERT_TRUE(A222LedBeginHold(&state, &h1, &needOn));
    ASSERT_EQ(needOn, 1u);
    ASSERT_EQ(state.ActiveHolds, 1u);

    // Simulate 0xB000 returning NOT_SUPPORTED -> rollback restores 0 holds
    A222LedRollbackHold(&state, &h1);
    ASSERT_FALSE(h1.Holding);
    ASSERT_EQ(h1.Generation, 0u);
    ASSERT_EQ(state.ActiveHolds, 0u);

    // Subsequent EvtFileCleanup on rolled-back handle must not touch HW
    A222LedReleaseHold(&state, &h1, &needOff);
    ASSERT_EQ(needOff, 0u);
    ASSERT_EQ(state.ActiveHolds, 0u);

    // Retry still sees 0 -> 1
    ASSERT_TRUE(A222LedBeginHold(&state, &h1, &needOn));
    ASSERT_EQ(needOn, 1u);
    ASSERT_EQ(state.ActiveHolds, 1u);
}

static void TestLedHoldSaturationAndTeardownGeneration(void) {
    A222LedHoldState state;
    A222LedHandleState h1;
    A222LedHandleState h2;
    uint8_t needOn = 0u;
    uint8_t needOff = 0u;

    // Saturation guard prevents uint32 wrap-around
    A222LedStateInit(&state);
    A222LedHandleInit(&h1);
    state.ActiveHolds = 0xFFFFFFFFu;

    ASSERT_FALSE(A222LedBeginHold(&state, &h1, &needOn));
    ASSERT_EQ(needOn, 0u);
    ASSERT_FALSE(h1.Holding);
    ASSERT_EQ(state.ActiveHolds, 0xFFFFFFFFu);

    // Teardown generation invalidation protects post-resume handles from stale close
    A222LedStateInit(&state);
    A222LedHandleInit(&h1);
    A222LedHandleInit(&h2);

    ASSERT_TRUE(A222LedBeginHold(&state, &h1, &needOn));
    ASSERT_EQ(needOn, 1u);

    // D0Exit / ReleaseHardware forces OFF and bumps generation
    A222LedResetOnTeardown(&state, &needOff);
    ASSERT_EQ(needOff, 1u);
    ASSERT_EQ(state.ActiveHolds, 0u);
    ASSERT_EQ(state.Generation, 2u);

    // New handle acquires in generation 2
    ASSERT_TRUE(A222LedBeginHold(&state, &h2, &needOn));
    ASSERT_EQ(needOn, 1u);
    ASSERT_EQ(state.ActiveHolds, 1u);

    // Stale h1 (gen 1) closes -> must NOT decrement gen 2 ActiveHolds or turn OFF
    A222LedReleaseHold(&state, &h1, &needOff);
    ASSERT_EQ(needOff, 0u);
    ASSERT_FALSE(h1.Holding);
    ASSERT_EQ(state.ActiveHolds, 1u);

    // h2 closes -> cleanly drops 1 -> 0 and turns OFF
    A222LedReleaseHold(&state, &h2, &needOff);
    ASSERT_EQ(needOff, 1u);
    ASSERT_EQ(state.ActiveHolds, 0u);

    // Generation wrap-around skips 0
    state.Generation = 0xFFFFFFFFu;
    A222LedResetOnTeardown(&state, &needOff);
    ASSERT_EQ(needOff, 0u);
    ASSERT_EQ(state.Generation, 1u);

    // NULL argument guards
    ASSERT_FALSE(A222LedBeginHold(NULL, &h1, &needOn));
    ASSERT_FALSE(A222LedBeginHold(&state, NULL, &needOn));
    ASSERT_FALSE(A222LedBeginHold(&state, &h1, NULL));
}

static void TestBuildLedStatusCmd(void) {
    uint32_t data[6];
    uint8_t expected[24];

    // Pre-fill with garbage to verify zeroing of all other bytes
    memset(data, 0xAA, sizeof(data));
    memset(expected, 0, sizeof(expected));
    expected[3] = A222_LED_ON;

    A222BuildLedStatusCmd(1u, data);
    ASSERT_MEM_EQ(data, expected, sizeof(expected));
    ASSERT_EQ(((const uint8_t *)data)[3], 1u);

    // Any non-zero ledOn value normalizes to 1
    memset(data, 0x55, sizeof(data));
    A222BuildLedStatusCmd(0xFFu, data);
    ASSERT_MEM_EQ(data, expected, sizeof(expected));

    // OFF sets byte 3 = 0 and all other bytes 0
    memset(data, 0xFF, sizeof(data));
    memset(expected, 0, sizeof(expected));
    A222BuildLedStatusCmd(0u, data);
    ASSERT_MEM_EQ(data, expected, sizeof(expected));
}

static void TestPatchSsuLoopbackParam(void) {
    // Clearing BIT(1) preserves all other bits
    ASSERT_EQ(A222PatchSsuLoopbackParam(0xFFu, 0u), 0xFDu);
    ASSERT_EQ(A222PatchSsuLoopbackParam(0x02u, 0u), 0x00u);
    ASSERT_EQ(A222PatchSsuLoopbackParam(0xA5u, 0u), 0xA5u);
    ASSERT_EQ(A222PatchSsuLoopbackParam(0xA7u, 0u), 0xA5u);

    // Setting BIT(1) preserves all other bits
    ASSERT_EQ(A222PatchSsuLoopbackParam(0x00u, 1u), 0x02u);
    ASSERT_EQ(A222PatchSsuLoopbackParam(0xFDu, 1u), 0xFFu);
    ASSERT_EQ(A222PatchSsuLoopbackParam(0xA5u, 1u), 0xA7u);
    ASSERT_EQ(A222PatchSsuLoopbackParam(0xA7u, 0xFFu), 0xA7u);
}

static void TestPatchBmcrLoopback(void) {
    // Typical RTL8211F default BMCR: ANENABLE (0x1000) | FULLDPLX (0x0100) | SPEED1000 (0x0040) = 0x1140
    uint16_t enabled = A222PatchBmcrLoopback(0x1140u, 1u);
    ASSERT_EQ(enabled, 0x4140u);
    ASSERT_TRUE((enabled & A222_MDIO_BMCR_LOOPBACK) != 0u);
    ASSERT_TRUE((enabled & A222_MDIO_BMCR_ANENABLE) == 0u);
    ASSERT_TRUE((enabled & A222_MDIO_BMCR_SPEED1000) != 0u);
    ASSERT_TRUE((enabled & A222_MDIO_BMCR_FULLDPLX) != 0u);
    ASSERT_TRUE((enabled & A222_MDIO_BMCR_SPEED100) == 0u);

    // Powered-down + autoneg + restart + 100M + isolate + reset bits all cleared cleanly
    uint16_t fromDirty = A222PatchBmcrLoopback(0xBA00u, 1u);
    ASSERT_EQ(fromDirty, 0x4140u);

    // Zero BMCR still produces valid 1000M Full loopback (0x4140)
    ASSERT_EQ(A222PatchBmcrLoopback(0x0000u, 1u), 0x4140u);

    // Disabling clears only BIT(14) (0x4000) and preserves all other bits
    ASSERT_EQ(A222PatchBmcrLoopback(0x4140u, 0u), 0x0140u);
    ASSERT_EQ(A222PatchBmcrLoopback(0x5140u, 0u), 0x1140u);
    ASSERT_EQ(A222PatchBmcrLoopback(0x1140u, 0u), 0x1140u);
}

static void TestSelftestSupportedModes(void) {
    // Fiber: APP + SERDES_SERIAL + SERDES_PARALLEL
    ASSERT_EQ(
        A222SelftestSupportedModes(A222_SELFTEST_MEDIA_FIBER, 0u),
        A222_SELFTEST_MODE_APP |
        A222_SELFTEST_MODE_SERDES_SERIAL |
        A222_SELFTEST_MODE_SERDES_PARALLEL
    );
    ASSERT_EQ(
        A222SelftestSupportedModes(A222_SELFTEST_MEDIA_FIBER, 1u),
        A222_SELFTEST_MODE_APP |
        A222_SELFTEST_MODE_SERDES_SERIAL |
        A222_SELFTEST_MODE_SERDES_PARALLEL
    );

    // Copper with valid MDIO PHY: APP + PHY
    ASSERT_EQ(
        A222SelftestSupportedModes(A222_SELFTEST_MEDIA_COPPER, 1u),
        A222_SELFTEST_MODE_APP | A222_SELFTEST_MODE_PHY
    );

    // Copper without valid MDIO PHY: APP only
    ASSERT_EQ(
        A222SelftestSupportedModes(A222_SELFTEST_MEDIA_COPPER, 0u),
        A222_SELFTEST_MODE_APP
    );

    // Backplane / Unknown media: APP only
    ASSERT_EQ(A222SelftestSupportedModes(3u, 0u), A222_SELFTEST_MODE_APP);
    ASSERT_EQ(A222SelftestSupportedModes(0u, 1u), A222_SELFTEST_MODE_APP);
}

static void TestSelftestBuildAndVerifyFrame(void) {
    const uint8_t hostMac[6] = { 0x44u, 0xA1u, 0x91u, 0x22u, 0x33u, 0x55u };
    const uint8_t zeroMac[6] = { 0u, 0u, 0u, 0u, 0u, 0u };
    uint8_t frame[160];

    // Buffer too small rejected
    ASSERT_FALSE(A222SelftestBuildFrame(hostMac, frame, A222_SELFTEST_FRAME_LEN - 1u));
    ASSERT_FALSE(A222SelftestBuildFrame(NULL, frame, sizeof(frame)));
    ASSERT_FALSE(A222SelftestBuildFrame(hostMac, NULL, sizeof(frame)));

    // Exact 142B frame build & verify
    memset(frame, 0xEE, sizeof(frame));
    ASSERT_TRUE(A222SelftestBuildFrame(hostMac, frame, A222_SELFTEST_FRAME_LEN));
    ASSERT_MEM_EQ(frame, hostMac, 6u);
    ASSERT_MEM_EQ(frame + 6u, zeroMac, 6u);
    ASSERT_EQ(frame[12], 0x08u);
    ASSERT_EQ(frame[13], 0x06u);
    for (uint32_t i = 0u; i < 128u; i++) {
        ASSERT_EQ(frame[14u + i], (uint8_t)i);
    }
    ASSERT_TRUE(A222SelftestVerifyFrame(hostMac, frame, A222_SELFTEST_FRAME_LEN));

    // 146B frame with trailing 4B FCS also accepted
    frame[142] = 0xDEu;
    frame[143] = 0xADu;
    frame[144] = 0xBEu;
    frame[145] = 0xEFu;
    ASSERT_TRUE(A222SelftestVerifyFrame(hostMac, frame, 146u));

    // Short frame rejected
    ASSERT_FALSE(A222SelftestVerifyFrame(hostMac, frame, 141u));
    ASSERT_FALSE(A222SelftestVerifyFrame(hostMac, frame, 0u));
    ASSERT_FALSE(A222SelftestVerifyFrame(NULL, frame, 142u));
    ASSERT_FALSE(A222SelftestVerifyFrame(hostMac, NULL, 142u));

    // Wrong DMAC rejected
    frame[5] ^= 0x01u;
    ASSERT_FALSE(A222SelftestVerifyFrame(hostMac, frame, 142u));
    frame[5] ^= 0x01u;
    ASSERT_TRUE(A222SelftestVerifyFrame(hostMac, frame, 142u));

    // Non-zero SMAC rejected
    frame[6] = 0x02u;
    ASSERT_FALSE(A222SelftestVerifyFrame(hostMac, frame, 142u));
    frame[6] = 0x00u;

    // Wrong EtherType rejected
    frame[13] = 0x00u;
    ASSERT_FALSE(A222SelftestVerifyFrame(hostMac, frame, 142u));
    frame[13] = 0x06u;

    // Single-bit payload corruption at start, middle, and last byte rejected
    frame[14] ^= 0x01u;
    ASSERT_FALSE(A222SelftestVerifyFrame(hostMac, frame, 142u));
    frame[14] ^= 0x01u;

    frame[77] ^= 0x80u;
    ASSERT_FALSE(A222SelftestVerifyFrame(hostMac, frame, 142u));
    frame[77] ^= 0x80u;

    frame[141] ^= 0x04u;
    ASSERT_FALSE(A222SelftestVerifyFrame(hostMac, frame, 142u));
    frame[141] ^= 0x04u;

    ASSERT_TRUE(A222SelftestVerifyFrame(hostMac, frame, 142u));
}

int main(void) {
    RUN_TEST(TestLedHoldRefcountAndAutoRestore);
    RUN_TEST(TestLedHoldRollbackOnNotSupported);
    RUN_TEST(TestLedHoldSaturationAndTeardownGeneration);
    RUN_TEST(TestBuildLedStatusCmd);
    RUN_TEST(TestPatchSsuLoopbackParam);
    RUN_TEST(TestPatchBmcrLoopback);
    RUN_TEST(TestSelftestSupportedModes);
    RUN_TEST(TestSelftestBuildAndVerifyFrame);

    TEST_SUMMARY();
    return (gTestsFailed == 0) ? 0 : 1;
}
