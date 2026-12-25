/*
 * SPDX-FileCopyrightText: 2026 static-vfs contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Minimal check-based test harness (no Unity dependency).
 */
#pragma once

#include <stdio.h>
#include "vfs_os_posix.h"

static int test_failures = 0;

#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);               \
            test_failures++;                                                     \
        }                                                                        \
    } while (0)

#define CHECK_EQ(a, b)                                                           \
    do {                                                                         \
        long long _va = (long long)(a), _vb = (long long)(b);                    \
        if (_va != _vb) {                                                        \
            printf("FAIL %s:%d: %s == %s (%lld != %lld)\n", __FILE__, __LINE__,  \
                   #a, #b, _va, _vb);                                            \
            test_failures++;                                                     \
        }                                                                        \
    } while (0)
#define CHECK_NE(a, b) CHECK((a) != (b))
#define CHECK_LT(a, b) CHECK((a) < (b))
#define CHECK_LE(a, b) CHECK((a) <= (b))
#define CHECK_GT(a, b) CHECK((a) > (b))
#define CHECK_GE(a, b) CHECK((a) >= (b))
#define CHECK_TRUE(a) CHECK((a))
#define CHECK_FALSE(a) CHECK(!(a))
#define CHECK_INT_ZERO(a) CHECK((a) == 0)

#define CHECK_STR_EQ(a, b)                                                       \
    do {                                                                         \
        const char *_a = (a), *_b = (b);                                         \
        if (_a == NULL || _b == NULL || strcmp(_a, _b) != 0) {                   \
            printf("FAIL %s:%d: \"%s\" != \"%s\"\n", __FILE__, __LINE__,         \
                   _a ? _a : "(null)", _b ? _b : "(null)");                      \
            test_failures++;                                                     \
        }                                                                        \
    } while (0)

#define TEST_DONE()                                                              \
    do {                                                                         \
        if (test_failures) {                                                     \
            printf("FAILED: %d check(s)\n", test_failures);                      \
            return 1;                                                            \
        }                                                                        \
        printf("PASSED: %s\n", __FILE__);                                        \
        return 0;                                                                \
    } while (0)
