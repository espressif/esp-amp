/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <assert.h>
#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "esp_amp.h"

#define EVENT_STDIO_COMPLETE (1 << 0)

static int print_args(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    int result = vprintf(format, args);
    va_end(args);
    return result;
}

static void test_formats(void)
{
    assert(printf("STDIO_PERCENT %%\n") == 16);
    assert(printf("STDIO_MIN %lld\n", LLONG_MIN) == 31);
    assert(printf("STDIO_MAX %llu %llx\n", ULLONG_MAX, ULLONG_MAX) == 48);
    assert(printf("STDIO_FIELDS [%05d][%-5u][%.2s][%.0u]\n", -7, 12U, "xyz", 0U) == 34);
    assert(printf("STDIO_ZERO [%.0s][%.2u][%08x]\n", "hidden", 0U, 0xabU) == 28);
    assert(printf("STDIO_PTR %p\n", (void *)0x1234) == 21);
    assert(print_args("STDIO_BITS %4b\n", 5U) == 16);
    assert(printf("STDIO_CHAR [%3c]\n", 'Z') == 17);

    /* Exercise carries between 32-bit halves and decimal digit boundaries. */
    const unsigned long long boundaries[] = {
        0ULL, 9ULL, 10ULL, 4294967295ULL, 4294967296ULL,
        9999999999999999999ULL, 10000000000000000000ULL,
        18446744073709551615ULL,
    };
    for (unsigned i = 0; i < sizeof(boundaries) / sizeof(boundaries[0]); i++) {
        assert(printf("STDIO_U64 %llu %llx\n", boundaries[i], boundaries[i]) > 0);
    }
    assert(print_args("STDIO_BITS64 %64llb\n", 0x8000000000000001ULL) == 78);

#define ASSERT_FORMAT_ERROR(call) do { \
    errno = 0; \
    assert((call) == -1); \
    assert(errno == EINVAL); \
} while (0)
    int untouched = 77;
    ASSERT_FORMAT_ERROR(print_args("%"));
    ASSERT_FORMAT_ERROR(print_args("%08"));
    ASSERT_FORMAT_ERROR(print_args("%1025d", 7));
    ASSERT_FORMAT_ERROR(print_args("%2147483648d", 7));
    ASSERT_FORMAT_ERROR(print_args("%65b", 5U));
    ASSERT_FORMAT_ERROR(print_args("%f", 1.5));
    ASSERT_FORMAT_ERROR(print_args("%n", &untouched));
    assert(untouched == 77);
    assert(printf("STDIO_ERRORS_OK\n") == 16);
    assert(errno == EINVAL);
#undef ASSERT_FORMAT_ERROR
}

int main(void)
{
    assert(esp_amp_init() == 0);
    errno = EACCES;
    assert(printf("STDIO printf %d\n", 7) == 15);
    assert(print_args("STDIO vprintf %s\n", "ok") == 17);
    assert(fprintf(stdout, "STDIO stdout %u\n", 5U) == 15);
    assert(fprintf(stderr, "STDIO stderr %s\n", "err") == 17);
    assert((putc)('P', stdout) == 'P');
    assert(putc('Q', stderr) == 'Q');
    assert(putchar('R') == 'R');
    assert((putchar)('S') == 'S');
    assert(putchar(0x141) == 'A');
    assert(printf(" STDIO_CHARS\n") == 13);
    assert(puts("STDIO_PUTS") >= 0);
    assert(printf("STDIO_AFTER\n") == 12);
    assert(errno == EACCES);
    test_formats();
    char long_line[201];
    memset(long_line, 'A', 200);
    long_line[200] = '\0';
    assert(printf("STDIO_LONG %s\n", long_line) == 212);
    assert(printf("STDIO_EOL\r\n") == 11);

    errno = 0;
    assert(fprintf(stdin, "%s", "unexpected") == -1);
    assert(errno == EBADF);
    errno = 0;
    assert(putc('x', stdin) == EOF);
    assert(errno == EBADF);

    esp_amp_event_notify(EVENT_STDIO_COMPLETE);
    while (1) {
        esp_amp_platform_delay_ms(1000);
    }
}
