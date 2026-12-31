// SPDX-License-Identifier: AGPL-3.0-or-later

#include "a222pll_logic.h"
#include "test_framework.h"

static void TestPllDecodeFreqMHz(void) {
    // Stock Hi1620S desktop 1000 MHz (postdiv1=2, postdiv2=1, fbdiv=20, refdiv=1)
    ASSERT_EQ(A222PllDecodeFreqMHz(A222PLL_CTRL_1G, 0u), 1000u);

    // Native Hi1620 2000 MHz (postdiv1=1, postdiv2=1, fbdiv=20, refdiv=1)
    ASSERT_EQ(A222PllDecodeFreqMHz(A222PLL_CTRL_2G, 0u), 2000u);

    // IO PLL 1200 MHz (fbdiv=24, postdiv1=2, postdiv2=1, refdiv=1)
    ASSERT_EQ(A222PllDecodeFreqMHz(0x04280601u, 0u), 1200u);

    // Powered-down PLL (BIT(25) set) reports 0 MHz
    ASSERT_EQ(A222PllDecodeFreqMHz(A222PLL_CTRL_1G | A222PLL_CTRL_PD_BIT, 0u), 0u);
    ASSERT_EQ(A222PllDecodeFreqMHz(A222PLL_CTRL_2G | A222PLL_CTRL_PD_BIT, 0u), 0u);

    // Zero dividers must not divide by zero
    ASSERT_EQ(A222PllDecodeFreqMHz(0x04240500u, 0u), 0u); // refdiv=0
    ASSERT_EQ(A222PllDecodeFreqMHz(0x04200501u, 0u), 0u); // postdiv1=0
    ASSERT_EQ(A222PllDecodeFreqMHz(0x04040501u, 0u), 0u); // postdiv2=0

    // Fractional divider (+0.5 fbdiv -> +25 MHz at postdiv1=2)
    ASSERT_EQ(A222PllDecodeFreqMHz(A222PLL_CTRL_1G, 0x00800000u), 1025u);
}

static void TestMidrHi1620(void) {
    // Hi1620 TSV110 (Implementer=0x48, PartNum=0xD01) across variants/revisions
    ASSERT_TRUE(A222PllIsHi1620Midr(0x480FD010ULL));
    ASSERT_TRUE(A222PllIsHi1620Midr(0x481FD010ULL));
    ASSERT_TRUE(A222PllIsHi1620Midr(0x482FD013ULL));
    ASSERT_TRUE(A222PllIsHi1620Midr(0x4800D010ULL));

    // Non-Hi1620 CPUs must be rejected
    ASSERT_FALSE(A222PllIsHi1620Midr(0x00000000ULL));
    ASSERT_FALSE(A222PllIsHi1620Midr(0x410FD083ULL)); // ARM Cortex-A72
    ASSERT_FALSE(A222PllIsHi1620Midr(0x411FD0C0ULL)); // ARM Neoverse N1
    ASSERT_FALSE(A222PllIsHi1620Midr(0x700F6620ULL)); // Phytium
    ASSERT_FALSE(A222PllIsHi1620Midr(0x480FD020ULL)); // Different HiSilicon part
}

static void TestKnownConfigCheck(void) {
    ASSERT_TRUE(A222PllIsKnownConfig(A222PLL_CTRL_1G, 0u));
    ASSERT_TRUE(A222PllIsKnownConfig(A222PLL_CTRL_2G, 0u));

    // Non-zero frac must be rejected
    ASSERT_FALSE(A222PllIsKnownConfig(A222PLL_CTRL_1G, 1u));
    ASSERT_FALSE(A222PllIsKnownConfig(A222PLL_CTRL_2G, 0x00800000u));

    // Unknown ctrl or powered-down ctrl must be rejected
    ASSERT_FALSE(A222PllIsKnownConfig(0x04280601u, 0u));
    ASSERT_FALSE(A222PllIsKnownConfig(A222PLL_CTRL_1G | A222PLL_CTRL_PD_BIT, 0u));
    ASSERT_FALSE(A222PllIsKnownConfig(0u, 0u));
    ASSERT_FALSE(A222PllIsKnownConfig(0xFFFFFFFFu, 0u));
}

static void TestVoteRefcountBoot1G(void) {
    A222PllVoteState state;
    A222PllVoteInit(&state, A222PLL_CTRL_1G, 0u, A222PLL_FALSE);

    ASSERT_TRUE(state.CanSwitch);
    ASSERT_FALSE(state.BootWas2G);
    ASSERT_FALSE(state.ForcedRoot);
    ASSERT_EQ(state.ActiveVotes, 0u);
    ASSERT_EQ(state.Generation, 1u);
    ASSERT_EQ(A222PllVoteNeedReleaseOnTeardown(&state), A222PLL_ACTION_NONE);

    A222PllBool h1 = A222PLL_FALSE;
    A222PllBool h2 = A222PLL_FALSE;
    uint32_t g1 = 0u;
    uint32_t g2 = 0u;

    // 0 -> 1: switch to 2G
    ASSERT_EQ(A222PllVoteAcquire2G(&state, &h1, &g1), A222PLL_ACTION_SWITCH_TO_2G);
    ASSERT_TRUE(h1);
    ASSERT_EQ(g1, 1u);
    ASSERT_EQ(state.ActiveVotes, 1u);

    // 1 -> 2: already 2G, no HW switch
    ASSERT_EQ(A222PllVoteAcquire2G(&state, &h2, &g2), A222PLL_ACTION_NONE);
    ASSERT_TRUE(h2);
    ASSERT_EQ(g2, 1u);
    ASSERT_EQ(state.ActiveVotes, 2u);
    ASSERT_EQ(A222PllVoteNeedReleaseOnTeardown(&state), A222PLL_ACTION_SWITCH_TO_1G);

    // 2 -> 1: still 1 active vote, stay 2G
    ASSERT_EQ(A222PllVoteRelease2G(&state, &h1, &g1), A222PLL_ACTION_NONE);
    ASSERT_FALSE(h1);
    ASSERT_EQ(g1, 0u);
    ASSERT_EQ(state.ActiveVotes, 1u);

    // 1 -> 0: last vote released, drop back to 1G
    ASSERT_EQ(A222PllVoteRelease2G(&state, &h2, &g2), A222PLL_ACTION_SWITCH_TO_1G);
    ASSERT_FALSE(h2);
    ASSERT_EQ(g2, 0u);
    ASSERT_EQ(state.ActiveVotes, 0u);
    ASSERT_EQ(A222PllVoteNeedReleaseOnTeardown(&state), A222PLL_ACTION_NONE);
}

static void TestVoteRollbackOnSwitchFailure(void) {
    A222PllVoteState state;
    A222PllVoteInit(&state, A222PLL_CTRL_1G, 0u, A222PLL_TRUE);
    ASSERT_TRUE(state.ForcedRoot);

    A222PllBool h1 = A222PLL_FALSE;
    uint32_t g1 = 0u;
    ASSERT_EQ(A222PllVoteAcquire2G(&state, &h1, &g1), A222PLL_ACTION_SWITCH_TO_2G);
    ASSERT_EQ(state.ActiveVotes, 1u);

    // Simulate HW timeout -> rollback leaves vote count & handle clean
    A222PllVoteRollbackAcquire2G(&state, &h1, &g1);
    ASSERT_FALSE(h1);
    ASSERT_EQ(g1, 0u);
    ASSERT_EQ(state.ActiveVotes, 0u);

    // Retry later still triggers 0 -> 1 switch
    ASSERT_EQ(A222PllVoteAcquire2G(&state, &h1, &g1), A222PLL_ACTION_SWITCH_TO_2G);
    ASSERT_TRUE(h1);
    ASSERT_EQ(g1, 1u);
    ASSERT_EQ(state.ActiveVotes, 1u);
}

static void TestVoteBoot2GNoDowngrade(void) {
    A222PllVoteState state;
    A222PllVoteInit(&state, A222PLL_CTRL_2G, 0u, A222PLL_FALSE);

    ASSERT_TRUE(state.CanSwitch);
    ASSERT_TRUE(state.BootWas2G);
    ASSERT_EQ(state.ActiveVotes, 0u);

    A222PllBool h1 = A222PLL_FALSE;
    A222PllBool h2 = A222PLL_FALSE;
    uint32_t g1 = 0u;
    uint32_t g2 = 0u;

    // Acquire increments votes without touching HW
    ASSERT_EQ(A222PllVoteAcquire2G(&state, &h1, &g1), A222PLL_ACTION_NONE);
    ASSERT_EQ(state.ActiveVotes, 1u);
    ASSERT_EQ(A222PllVoteAcquire2G(&state, &h2, &g2), A222PLL_ACTION_NONE);
    ASSERT_EQ(state.ActiveVotes, 2u);

    // Teardown never downgrades a 2G boot
    ASSERT_EQ(A222PllVoteNeedReleaseOnTeardown(&state), A222PLL_ACTION_NONE);

    // Releasing down to 0 never downgrades a 2G boot
    ASSERT_EQ(A222PllVoteRelease2G(&state, &h1, &g1), A222PLL_ACTION_NONE);
    ASSERT_EQ(state.ActiveVotes, 1u);
    ASSERT_EQ(A222PllVoteRelease2G(&state, &h2, &g2), A222PLL_ACTION_NONE);
    ASSERT_EQ(state.ActiveVotes, 0u);
}

static void TestVoteUnknownConfigReadOnly(void) {
    A222PllVoteState state;
    A222PllVoteInit(&state, 0x04280601u, 0u, A222PLL_FALSE);

    ASSERT_FALSE(state.CanSwitch);
    ASSERT_FALSE(state.BootWas2G);

    A222PllBool h1 = A222PLL_FALSE;
    uint32_t g1 = 0u;
    ASSERT_EQ(A222PllVoteAcquire2G(&state, &h1, &g1), A222PLL_ACTION_UNSUPPORTED);
    ASSERT_FALSE(h1);
    ASSERT_EQ(g1, 0u);
    ASSERT_EQ(state.ActiveVotes, 0u);
    ASSERT_EQ(A222PllVoteRestoreAfterResume(&state, A222PLL_CTRL_1G, 0u), A222PLL_ACTION_NONE);
}

static void TestPerHandleIdempotencyAndCloseCleanup(void) {
    A222PllVoteState state;
    A222PllVoteInit(&state, A222PLL_CTRL_1G, 0u, A222PLL_FALSE);

    A222PllBool h1 = A222PLL_FALSE;
    A222PllBool h2 = A222PLL_FALSE;
    uint32_t g1 = 0u;
    uint32_t g2 = 0u;

    // Duplicate acquires on same handle are idempotent
    ASSERT_EQ(A222PllVoteAcquire2G(&state, &h1, &g1), A222PLL_ACTION_SWITCH_TO_2G);
    ASSERT_EQ(A222PllVoteAcquire2G(&state, &h1, &g1), A222PLL_ACTION_NONE);
    ASSERT_EQ(state.ActiveVotes, 1u);

    // Release on non-holding handle is a no-op
    ASSERT_EQ(A222PllVoteRelease2G(&state, &h2, &g2), A222PLL_ACTION_NONE);
    ASSERT_EQ(state.ActiveVotes, 1u);

    // Simulate EvtFileCleanup / EvtFileClose releasing h1's vote automatically
    ASSERT_EQ(A222PllVoteRelease2G(&state, &h1, &g1), A222PLL_ACTION_SWITCH_TO_1G);
    ASSERT_FALSE(h1);
    ASSERT_EQ(g1, 0u);
    ASSERT_EQ(state.ActiveVotes, 0u);

    // Second release on h1 is idempotent no-op
    ASSERT_EQ(A222PllVoteRelease2G(&state, &h1, &g1), A222PLL_ACTION_NONE);
    ASSERT_EQ(state.ActiveVotes, 0u);
}

static void TestResumeRestoreAfterD0Entry(void) {
    A222PllVoteState state;
    A222PllVoteInit(&state, A222PLL_CTRL_1G, 0u, A222PLL_FALSE);

    // With 0 active votes, hardware at 1G needs no restore
    ASSERT_EQ(A222PllVoteRestoreAfterResume(&state, A222PLL_CTRL_1G, 0u), A222PLL_ACTION_NONE);

    A222PllBool h1 = A222PLL_FALSE;
    uint32_t g1 = 0u;
    ASSERT_EQ(A222PllVoteAcquire2G(&state, &h1, &g1), A222PLL_ACTION_SWITCH_TO_2G);

    // With ActiveVotes > 0 and HW dropped back to 1G after S3/S4 -> restore 2G
    ASSERT_EQ(A222PllVoteRestoreAfterResume(&state, A222PLL_CTRL_1G, 0u), A222PLL_ACTION_SWITCH_TO_2G);

    // If HW stayed at 2G -> no-op
    ASSERT_EQ(A222PllVoteRestoreAfterResume(&state, A222PLL_CTRL_2G, 0u), A222PLL_ACTION_NONE);

    // Non-zero frac or unknown HW state -> no-op (do not touch unknown PLL state)
    ASSERT_EQ(A222PllVoteRestoreAfterResume(&state, A222PLL_CTRL_1G, 1u), A222PLL_ACTION_NONE);
    ASSERT_EQ(A222PllVoteRestoreAfterResume(&state, 0x04280601u, 0u), A222PLL_ACTION_NONE);
}

static void TestVoteSaturationGuard(void) {
    A222PllVoteState state;
    A222PllVoteInit(&state, A222PLL_CTRL_1G, 0u, A222PLL_FALSE);
    state.ActiveVotes = 0xFFFFFFFFu;

    A222PllBool h1 = A222PLL_FALSE;
    uint32_t g1 = 0u;

    // Must refuse acquire instead of wrapping ActiveVotes to 0
    ASSERT_EQ(A222PllVoteAcquire2G(&state, &h1, &g1), A222PLL_ACTION_UNSUPPORTED);
    ASSERT_FALSE(h1);
    ASSERT_EQ(g1, 0u);
    ASSERT_EQ(state.ActiveVotes, 0xFFFFFFFFu);
}

static void TestVoteGenerationInvalidationAcrossRebalance(void) {
    A222PllVoteState state;
    A222PllVoteInit(&state, A222PLL_CTRL_1G, 0u, A222PLL_FALSE);
    ASSERT_EQ(state.Generation, 1u);

    A222PllBool h1 = A222PLL_FALSE;
    A222PllBool h2 = A222PLL_FALSE;
    A222PllBool h3 = A222PLL_FALSE;
    uint32_t g1 = 0u;
    uint32_t g2 = 0u;
    uint32_t g3 = 0u;

    // Generation 1: h1 and h3 acquire 2G votes
    ASSERT_EQ(A222PllVoteAcquire2G(&state, &h1, &g1), A222PLL_ACTION_SWITCH_TO_2G);
    ASSERT_EQ(A222PllVoteAcquire2G(&state, &h3, &g3), A222PLL_ACTION_NONE);
    ASSERT_EQ(state.ActiveVotes, 2u);
    ASSERT_EQ(g1, 1u);
    ASSERT_EQ(g3, 1u);

    // Simulate PnP stop (ReleaseHardware) -> Generation 2, ActiveVotes reset to 0
    A222PllVoteAdvanceGeneration(&state);
    ASSERT_EQ(state.ActiveVotes, 0u);
    ASSERT_EQ(state.Generation, 2u);

    // Simulate PnP restart (PrepareHardware) -> Generation 3, ActiveVotes = 0
    A222PllVoteReinit(&state, A222PLL_CTRL_1G, 0u, A222PLL_FALSE);
    ASSERT_EQ(state.ActiveVotes, 0u);
    ASSERT_EQ(state.Generation, 3u);

    // New handle h2 acquires vote in Generation 3 -> 0 -> 1 triggers switch to 2G
    ASSERT_EQ(A222PllVoteAcquire2G(&state, &h2, &g2), A222PLL_ACTION_SWITCH_TO_2G);
    ASSERT_EQ(state.ActiveVotes, 1u);
    ASSERT_EQ(g2, 3u);

    // Stale h1 (from Generation 1) closes/releases -> MUST NOT decrement Generation 3 ActiveVotes!
    ASSERT_EQ(A222PllVoteRelease2G(&state, &h1, &g1), A222PLL_ACTION_NONE);
    ASSERT_FALSE(h1);
    ASSERT_EQ(g1, 0u);
    ASSERT_EQ(state.ActiveVotes, 1u);

    // Stale h3 (from Generation 1) re-acquires in Generation 3 -> acquires fresh vote (1 -> 2)
    ASSERT_EQ(A222PllVoteAcquire2G(&state, &h3, &g3), A222PLL_ACTION_NONE);
    ASSERT_TRUE(h3);
    ASSERT_EQ(g3, 3u);
    ASSERT_EQ(state.ActiveVotes, 2u);

    // Releasing h2 and h3 cleanly drops 2 -> 1 -> 0 and switches back to 1G
    ASSERT_EQ(A222PllVoteRelease2G(&state, &h2, &g2), A222PLL_ACTION_NONE);
    ASSERT_EQ(state.ActiveVotes, 1u);
    ASSERT_EQ(A222PllVoteRelease2G(&state, &h3, &g3), A222PLL_ACTION_SWITCH_TO_1G);
    ASSERT_EQ(state.ActiveVotes, 0u);

    // Generation wrap-around skips 0 and wraps to 1
    state.Generation = 0xFFFFFFFFu;
    A222PllVoteAdvanceGeneration(&state);
    ASSERT_EQ(state.Generation, 1u);
}

static void TestVoteStaleGenerationRollback(void) {
    A222PllVoteState state;
    A222PllVoteInit(&state, A222PLL_CTRL_1G, 0u, A222PLL_FALSE);
    ASSERT_EQ(state.Generation, 1u);

    A222PllBool h1 = A222PLL_FALSE;
    A222PllBool h2 = A222PLL_FALSE;
    uint32_t g1 = 0u;
    uint32_t g2 = 0u;

    // Handle h1 acquires vote in Generation 1
    ASSERT_EQ(A222PllVoteAcquire2G(&state, &h1, &g1), A222PLL_ACTION_SWITCH_TO_2G);
    ASSERT_TRUE(h1);
    ASSERT_EQ(g1, 1u);
    ASSERT_EQ(state.ActiveVotes, 1u);

    // Advance generation (PnP stop + restart) -> Generation 3, ActiveVotes = 0
    A222PllVoteAdvanceGeneration(&state);
    A222PllVoteReinit(&state, A222PLL_CTRL_1G, 0u, A222PLL_FALSE);
    ASSERT_EQ(state.Generation, 3u);
    ASSERT_EQ(state.ActiveVotes, 0u);

    // Fresh handle h2 acquires vote in Generation 3
    ASSERT_EQ(A222PllVoteAcquire2G(&state, &h2, &g2), A222PLL_ACTION_SWITCH_TO_2G);
    ASSERT_TRUE(h2);
    ASSERT_EQ(g2, 3u);
    ASSERT_EQ(state.ActiveVotes, 1u);

    // Rollback on stale handle h1 (Generation 1) must clear h1/g1 without
    // decrementing Generation 3 ActiveVotes!
    A222PllVoteRollbackAcquire2G(&state, &h1, &g1);
    ASSERT_FALSE(h1);
    ASSERT_EQ(g1, 0u);
    ASSERT_EQ(state.ActiveVotes, 1u);

    // Rollback on matching Generation 3 handle h2 clears h2/g2 and decrements ActiveVotes
    A222PllVoteRollbackAcquire2G(&state, &h2, &g2);
    ASSERT_FALSE(h2);
    ASSERT_EQ(g2, 0u);
    ASSERT_EQ(state.ActiveVotes, 0u);
}

int main(void) {
    RUN_TEST(TestPllDecodeFreqMHz);
    RUN_TEST(TestMidrHi1620);
    RUN_TEST(TestKnownConfigCheck);
    RUN_TEST(TestVoteRefcountBoot1G);
    RUN_TEST(TestVoteRollbackOnSwitchFailure);
    RUN_TEST(TestVoteBoot2GNoDowngrade);
    RUN_TEST(TestVoteUnknownConfigReadOnly);
    RUN_TEST(TestPerHandleIdempotencyAndCloseCleanup);
    RUN_TEST(TestResumeRestoreAfterD0Entry);
    RUN_TEST(TestVoteSaturationGuard);
    RUN_TEST(TestVoteGenerationInvalidationAcrossRebalance);
    RUN_TEST(TestVoteStaleGenerationRollback);

    TEST_SUMMARY();
    return (gTestsFailed == 0) ? 0 : 1;
}
