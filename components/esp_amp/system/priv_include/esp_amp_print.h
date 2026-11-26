/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <stdarg.h>

int esp_amp_subcore_vprintf(const char *format, va_list args);
int esp_amp_subcore_putchar(int ch);
