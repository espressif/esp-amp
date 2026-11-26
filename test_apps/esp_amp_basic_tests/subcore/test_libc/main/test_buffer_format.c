/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "esp_amp.h"
#include "esp_amp_platform.h"

#include "libc_test_common.h"

static int format_args(char *buffer, size_t size, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    int result = vsnprintf(buffer, size, format, args);
    va_end(args);
    return result;
}

void test_buffer_format(void)
{
    uintptr_t stack_pointer;
    asm volatile("mv %0, sp" : "=r"(stack_pointer));
    assert((stack_pointer & 15U) == 0); /* RISC-V ILP32 ABI. */
    char buffer[96];
    /* Exercise libc even when the compiler could fold a literal format. */
    int (*volatile format)(char *, size_t, const char *, ...) = snprintf;
    assert(format(buffer, sizeof(buffer), "%d:%u:%08x", -123, 456U, 0xabU) == 17);
    assert(strcmp(buffer, "-123:456:000000ab") == 0);
    assert(format_args(buffer, sizeof(buffer), "[%05d][%-5u][%.2s]", -7, 12U, "xyz") == 18);
    assert(strcmp(buffer, "[-0007][12   ][xy]") == 0);

    char truncated[5];
    assert(format(truncated, sizeof(truncated), "%s=%d", "item", 12345) == 10);
    assert(strcmp(truncated, "item") == 0);
    assert(format(NULL, 0, "%s=%d", "item", 12345) == 10);
#if CONFIG_LIBC_PICOLIBC
    assert(format_args(buffer, sizeof(buffer), "%lld:%llu", LLONG_MIN, ULLONG_MAX) == 41);
    assert(strcmp(buffer, "-9223372036854775808:18446744073709551615") == 0);
#endif
#if CONFIG_ESP_AMP_SUBCORE_LIBC_FLOAT_FORMAT
    assert(format(buffer, sizeof(buffer), "%.2f", 1.25) == 4);
    assert(strcmp(buffer, "1.25") == 0);
#endif
}
