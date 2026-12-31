// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef A222PLL_LOGIC_H
#define A222PLL_LOGIC_H

// Pure C logic for Hi1620 NIC_SUBCTRL / NIC_PLL1 frequency decode, hardware
// validation, and vote refcounting. Compiles cleanly under both WDK kernel mode
// and host C11 (Linux GCC / Windows MSVC) for standalone unit tests.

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

typedef uint8_t A222PllBool;
#define A222PLL_TRUE  ((A222PllBool)1u)
#define A222PLL_FALSE ((A222PllBool)0u)

// Hi1620 NIC_SUBCTRL physical base & MMIO size
#define A222PLL_SUBCTRL_PA         0x148070000ULL
#define A222PLL_SUBCTRL_SIZE       0x10000u
#define A222PLL_MIN_MMIO_SIZE      0x6000u

// Register offsets inside NIC_SUBCTRL
#define A222PLL_REG_PLL1_CTRL      0x0010u
#define A222PLL_REG_PLL1_FRAC      0x0014u
#define A222PLL_REG_PLL_BYPASS0    0x00A0u
#define A222PLL_REG_PLL_BYPASS1    0x00A4u
#define A222PLL_REG_PLL_LOCK       0x5000u

// Validated Hi1620 NIC_PLL1_CTRL values (Fref=100 MHz, refdiv=1, fbdiv=20, postdiv2=1)
#define A222PLL_CTRL_1G            0x04280501u  // postdiv1=2 -> 1000 MHz
#define A222PLL_CTRL_2G            0x04240501u  // postdiv1=1 -> 2000 MHz
#define A222PLL_CTRL_PD_BIT        (1u << 25)   // Power-down bit

// Bypass & lock bits for NIC_PLL1
#define A222PLL_BYPASS_PLL1_BIT    (1u << 1)
#define A222PLL_LOCK_PLL1_BIT      (1u << 1)
#define A222PLL_LOCK_MIN_MASK      0x00000003u  // PLL0 & PLL1 locked

// Reference oscillator frequency (MHz)
#define A222PLL_REF_FREQ_MHZ       100u

// ARM64 MIDR_EL1 match for HiSilicon Hi1620 TSV110
// Implementer = 0x48 (HiSilicon), PartNum = 0xD01 (TSV110)
#define A222PLL_MIDR_MASK          0xFF00FFF0ULL
#define A222PLL_MIDR_HI1620_TSV110 0x4800D010ULL

typedef enum _A222PllAction {
    A222PLL_ACTION_NONE = 0,
    A222PLL_ACTION_SWITCH_TO_2G = 1,
    A222PLL_ACTION_SWITCH_TO_1G = 2,
    A222PLL_ACTION_UNSUPPORTED = 3
} A222PllAction;

typedef struct _A222PllVoteState {
    uint32_t BootPll1Ctrl;
    uint32_t BootPll1Frac;
    uint32_t ActiveVotes;
    uint32_t Generation;
    A222PllBool CanSwitch;
    A222PllBool BootWas2G;
    A222PllBool ForcedRoot;
} A222PllVoteState;

static inline uint32_t A222PllDecodeFreqMHz(
    uint32_t ctrl,
    uint32_t frac
) {
    if ((ctrl & A222PLL_CTRL_PD_BIT) != 0u) {
        return 0u;
    }

    uint32_t refDiv = ctrl & 0x3Fu;
    uint32_t fbDiv = (ctrl >> 6) & 0xFFFu;
    uint32_t postDiv1 = (ctrl >> 18) & 0x07u;
    uint32_t postDiv2 = (ctrl >> 21) & 0x07u;

    if (refDiv == 0u || postDiv1 == 0u || postDiv2 == 0u) {
        return 0u;
    }

    uint64_t denom = (uint64_t)refDiv * (uint64_t)postDiv1 * (uint64_t)postDiv2;
    uint32_t frac24 = frac & 0x00FFFFFFu;

    if (frac24 == 0u) {
        return (uint32_t)(((uint64_t)A222PLL_REF_FREQ_MHZ * (uint64_t)fbDiv) / denom);
    }

    uint64_t scaledFb = ((uint64_t)fbDiv << 24) + (uint64_t)frac24;
    return (uint32_t)(((uint64_t)A222PLL_REF_FREQ_MHZ * scaledFb) / (denom << 24));
}

static inline A222PllBool A222PllIsHi1620Midr(
    uint64_t midr
) {
    return ((midr & A222PLL_MIDR_MASK) == A222PLL_MIDR_HI1620_TSV110)
        ? A222PLL_TRUE
        : A222PLL_FALSE;
}

static inline A222PllBool A222PllIsKnownConfig(
    uint32_t ctrl,
    uint32_t frac
) {
    if (frac != 0u) {
        return A222PLL_FALSE;
    }
    if (ctrl == A222PLL_CTRL_1G || ctrl == A222PLL_CTRL_2G) {
        return A222PLL_TRUE;
    }
    return A222PLL_FALSE;
}

static inline uint32_t A222PllNextGeneration(uint32_t curGen) {
    uint32_t next = curGen + 1u;
    return (next == 0u) ? 1u : next;
}

static inline void A222PllVoteInit(
    A222PllVoteState *state,
    uint32_t bootCtrl,
    uint32_t bootFrac,
    A222PllBool forcedRoot
) {
    state->BootPll1Ctrl = bootCtrl;
    state->BootPll1Frac = bootFrac;
    state->ActiveVotes = 0u;
    state->Generation = 1u;
    state->CanSwitch = A222PllIsKnownConfig(bootCtrl, bootFrac);
    state->BootWas2G = (state->CanSwitch && bootCtrl == A222PLL_CTRL_2G)
        ? A222PLL_TRUE
        : A222PLL_FALSE;
    state->ForcedRoot = forcedRoot ? A222PLL_TRUE : A222PLL_FALSE;
}

static inline void A222PllVoteReinit(
    A222PllVoteState *state,
    uint32_t bootCtrl,
    uint32_t bootFrac,
    A222PllBool forcedRoot
) {
    uint32_t nextGen = A222PllNextGeneration(state->Generation);
    A222PllVoteInit(state, bootCtrl, bootFrac, forcedRoot);
    state->Generation = nextGen;
}

static inline void A222PllVoteAdvanceGeneration(
    A222PllVoteState *state
) {
    state->ActiveVotes = 0u;
    state->Generation = A222PllNextGeneration(state->Generation);
}

static inline A222PllAction A222PllVoteAcquire2G(
    A222PllVoteState *state,
    A222PllBool *handleHasVote,
    uint32_t *handleVoteGen
) {
    if (!state->CanSwitch) {
        return A222PLL_ACTION_UNSUPPORTED;
    }
    if (*handleHasVote && *handleVoteGen == state->Generation) {
        return A222PLL_ACTION_NONE;
    }
    if (*handleHasVote && *handleVoteGen != state->Generation) {
        *handleHasVote = A222PLL_FALSE;
        *handleVoteGen = 0u;
    }
    if (state->ActiveVotes == 0xFFFFFFFFu) {
        return A222PLL_ACTION_UNSUPPORTED;
    }

    *handleHasVote = A222PLL_TRUE;
    *handleVoteGen = state->Generation;
    uint32_t prevVotes = state->ActiveVotes;
    state->ActiveVotes++;

    if (prevVotes == 0u && !state->BootWas2G) {
        return A222PLL_ACTION_SWITCH_TO_2G;
    }
    return A222PLL_ACTION_NONE;
}

static inline void A222PllVoteRollbackAcquire2G(
    A222PllVoteState *state,
    A222PllBool *handleHasVote,
    uint32_t *handleVoteGen
) {
    if (*handleHasVote) {
        A222PllBool sameGen = (*handleVoteGen == state->Generation)
            ? A222PLL_TRUE
            : A222PLL_FALSE;
        *handleHasVote = A222PLL_FALSE;
        *handleVoteGen = 0u;
        if (sameGen && state->ActiveVotes > 0u) {
            state->ActiveVotes--;
        }
    }
}

static inline A222PllAction A222PllVoteRelease2G(
    A222PllVoteState *state,
    A222PllBool *handleHasVote,
    uint32_t *handleVoteGen
) {
    if (!*handleHasVote) {
        return A222PLL_ACTION_NONE;
    }

    A222PllBool sameGen = (*handleVoteGen == state->Generation)
        ? A222PLL_TRUE
        : A222PLL_FALSE;
    *handleHasVote = A222PLL_FALSE;
    *handleVoteGen = 0u;
    if (!sameGen) {
        return A222PLL_ACTION_NONE;
    }

    if (state->ActiveVotes > 0u) {
        state->ActiveVotes--;
    }

    if (state->ActiveVotes == 0u && state->CanSwitch && !state->BootWas2G) {
        return A222PLL_ACTION_SWITCH_TO_1G;
    }
    return A222PLL_ACTION_NONE;
}

static inline A222PllAction A222PllVoteRestoreAfterResume(
    const A222PllVoteState *state,
    uint32_t curCtrl,
    uint32_t curFrac
) {
    if (!state->CanSwitch) {
        return A222PLL_ACTION_NONE;
    }
    if (state->ActiveVotes > 0u && curFrac == 0u && curCtrl == A222PLL_CTRL_1G) {
        return A222PLL_ACTION_SWITCH_TO_2G;
    }
    return A222PLL_ACTION_NONE;
}

static inline A222PllAction A222PllVoteNeedReleaseOnTeardown(
    const A222PllVoteState *state
) {
    if (state->CanSwitch && !state->BootWas2G && state->ActiveVotes > 0u) {
        return A222PLL_ACTION_SWITCH_TO_1G;
    }
    return A222PLL_ACTION_NONE;
}

#endif /* A222PLL_LOGIC_H */
