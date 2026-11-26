/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <stdatomic.h>

#define TEST_SYS_INFO_ID 0x1234
#define EVENT_TEST_DONE (1 << 0)
#define TEST_FLAG_NONE (1 << 0)
#define TEST_FLAG_ROUTED (1 << 1)
#define TEST_COMPLETE 0xabcdef01U

typedef struct {
    atomic_uint mode;
    atomic_uint flags;
    atomic_uint result;
} stdio_test_state_t;
