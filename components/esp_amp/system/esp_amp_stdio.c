/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "sdkconfig.h"

#if !IS_MAIN_CORE
#include <errno.h>
#include <stdio.h>
#include "esp_amp_print.h"

/* Keep FILE references separate: unused wrappers must not pull stdio buffers
 * and finalizers into subcore images that only use the small printf transport.
 */
int __wrap_fprintf(FILE *stream, const char *format, ...)
{
    if (stream != stdout && stream != stderr) {
        errno = EBADF;
        return -1;
    }

    va_list args;
    va_start(args, format);
    int result = esp_amp_subcore_vprintf(format, args);
    va_end(args);
    return result;
}

int __wrap_putc(int ch, FILE *stream)
{
    if (stream != stdout && stream != stderr) {
        errno = EBADF;
        return EOF;
    }
    return esp_amp_subcore_putchar(ch);
}

/* Picolibc expands both putc and putchar macros to fputc. */
int __wrap_fputc(int ch, FILE *stream) __attribute__((alias("__wrap_putc")));

#endif
