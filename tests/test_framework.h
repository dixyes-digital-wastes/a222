#ifndef TEST_FRAMEWORK_H
#define TEST_FRAMEWORK_H

#include <stdio.h>
#include <stdint.h>
#include <string.h>

#define TF_COLOR_GREEN "\033[32m"
#define TF_COLOR_RED   "\033[31m"
#define TF_COLOR_RESET "\033[0m"

static int tf_tests_run = 0;
static int tf_tests_failed = 0;
static int tf_current_failed = 0;

#define ASSERT_TRUE(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "  " TF_COLOR_RED "ASSERT_TRUE failed" TF_COLOR_RESET \
                " at %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        tf_current_failed = 1; \
        return; \
    } \
} while (0)

#define ASSERT_EQ(actual, expected) do { \
    unsigned long long _tf_act = (unsigned long long)(actual); \
    unsigned long long _tf_exp = (unsigned long long)(expected); \
    if (_tf_act != _tf_exp) { \
        fprintf(stderr, "  " TF_COLOR_RED "ASSERT_EQ failed" TF_COLOR_RESET \
                " at %s:%d: %s == %llu (0x%llx), expected %s == %llu (0x%llx)\n", \
                __FILE__, __LINE__, #actual, _tf_act, _tf_act, \
                #expected, _tf_exp, _tf_exp); \
        tf_current_failed = 1; \
        return; \
    } \
} while (0)

#define ASSERT_MEM_EQ(actual, expected, len) do { \
    const void *_tf_mact = (const void *)(actual); \
    const void *_tf_mexp = (const void *)(expected); \
    size_t _tf_mlen = (size_t)(len); \
    if (memcmp(_tf_mact, _tf_mexp, _tf_mlen) != 0) { \
        const uint8_t *_tf_ba = (const uint8_t *)_tf_mact; \
        const uint8_t *_tf_be = (const uint8_t *)_tf_mexp; \
        size_t _tf_i = 0; \
        for (; _tf_i < _tf_mlen; _tf_i++) { \
            if (_tf_ba[_tf_i] != _tf_be[_tf_i]) { \
                break; \
            } \
        } \
        fprintf(stderr, "  " TF_COLOR_RED "ASSERT_MEM_EQ failed" TF_COLOR_RESET \
                " at %s:%d: %s vs %s (%zu bytes), first diff at byte %zu: 0x%02x != 0x%02x\n", \
                __FILE__, __LINE__, #actual, #expected, _tf_mlen, _tf_i, \
                _tf_ba[_tf_i], _tf_be[_tf_i]); \
        tf_current_failed = 1; \
        return; \
    } \
} while (0)

#define RUN_TEST(fn) do { \
    tf_tests_run++; \
    tf_current_failed = 0; \
    fn(); \
    if (tf_current_failed) { \
        tf_tests_failed++; \
        printf("[" TF_COLOR_RED "FAIL" TF_COLOR_RESET "] %s\n", #fn); \
    } else { \
        printf("[" TF_COLOR_GREEN "PASS" TF_COLOR_RESET "] %s\n", #fn); \
    } \
} while (0)

#define TEST_SUMMARY() do { \
    int _tf_passed = tf_tests_run - tf_tests_failed; \
    if (tf_tests_failed == 0) { \
        printf("\n" TF_COLOR_GREEN "ALL %d TESTS PASSED" TF_COLOR_RESET "\n", _tf_passed); \
    } else { \
        printf("\n" TF_COLOR_RED "%d/%d TESTS FAILED" TF_COLOR_RESET " (%d passed)\n", \
               tf_tests_failed, tf_tests_run, _tf_passed); \
    } \
} while (0)

#endif /* TEST_FRAMEWORK_H */
