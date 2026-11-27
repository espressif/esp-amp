/*
 * SPDX-FileCopyrightText: 2024-2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: CC0-1.0
 */

#pragma once

#define EVENT_SUBCORE_READY (1 << 0)

#define ADD_SERVICE_ADDR 1

typedef struct {
    int a;
    int b;
} add_request_t;
