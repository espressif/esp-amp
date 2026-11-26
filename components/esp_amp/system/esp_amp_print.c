/*
 * SPDX-FileCopyrightText: 2024 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "sdkconfig.h"
#include <stdio.h>
#include <stdarg.h>

#if !IS_MAIN_CORE
#include <string.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include "esp_amp_platform.h"
#include "esp_amp_service.h"
#include "esp_amp_print.h"

#if CONFIG_ESP_AMP_SUBCORE_TYPE_LP_CORE
#include "ulp_lp_core_print.h"
#if CONFIG_ULP_HP_UART_CONSOLE_PRINT && !CONFIG_ESP_CONSOLE_NONE
#include "hal/uart_ll.h"
#endif
#else
#if !CONFIG_ESP_CONSOLE_NONE
#if !CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
#include "hal/uart_ll.h"
#endif
#if CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG || CONFIG_ESP_CONSOLE_SECONDARY_USB_SERIAL_JTAG
#include "hal/usb_serial_jtag_ll.h"
#endif
#endif
#endif /* CONFIG_ESP_AMP_SUBCORE_TYPE_LP_CORE */

#define is_digit(c) ((c >= '0') && (c <= '9'))

static const char *_cvt(unsigned long long val, char *buf, long radix, const char *digits, int *length)
{
    /* The caller's buffer holds at least 20 decimal digits plus the terminator.
     * Hexadecimal needs at most 16 digits. Return the populated suffix directly.
     */
    char *end = buf + 20;
    char *start = end;
    *start = '\0';
    do {
        /* q * radix <= val, so subtraction gives the exact remainder without
         * retaining a second 64-bit division runtime helper.
         */
        unsigned long long quotient = val / radix;
        *--start = digits[val - quotient * radix];
        val = quotient;
    } while (val);
    *length = end - start;
    return start;
}

/* Bound diagnostic fields without adding a full libc formatter or allocation. */
#define MAX_FORMAT_FIELD 1024

static int format_field(const char **format)
{
    int value = 0;
    while (is_digit(**format)) {
        int digit = *(*format)++ - '0';
        if (value > (MAX_FORMAT_FIELD - digit) / 10) {
            return -1;
        }
        value = value * 10 + digit;
    }
    return value;
}

static int subcore_vprintf(void (*emit)(char c), const char *fmt, va_list ap)
{
    int result = 0;
    while (*fmt) {
        if (*fmt != '%') {
            emit(*fmt++);
            result++;
            continue;
        }
        fmt++;
        if (*fmt == '%') {
            emit(*fmt++);
            result++;
            continue;
        }

        bool left = false;
        bool zero_pad = false;
        while (*fmt == '-' || *fmt == '0') {
            left |= *fmt == '-';
            zero_pad |= *fmt == '0';
            fmt++;
        }
        int width = format_field(&fmt);
        if (width < 0) {
            goto invalid_format;
        }
        int precision = -1;
        if (*fmt == '.') {
            fmt++;
            precision = format_field(&fmt);
            if (precision < 0) {
                goto invalid_format;
            }
        }
        int longs = 0;
        if (*fmt == 'l') {
            fmt++;
            longs = 1;
            if (*fmt == 'l') {
                fmt++;
                longs = 2;
            }
        }
        char conversion = *fmt;
        if (!conversion) {
            goto invalid_format;
        }
        fmt++;

        char buffer[32]; /* uint64 decimal/hex digits, or a single character. */
        const char *text = buffer;
        char prefix[2];
        int prefix_length = 0;
        int length = 0;
        int zeroes = 0;
        if (conversion == 's' || conversion == 'S') {
            if (longs) {
                goto invalid_format;
            }
            text = va_arg(ap, const char *);
            if (!text) {
                text = "<null>";
            }
            while ((precision < 0 || length < precision) && text[length]) {
                length++;
            }
            zero_pad = false;
        } else if (conversion == 'c' || conversion == 'C') {
            if (longs || precision >= 0) {
                goto invalid_format;
            }
            buffer[0] = (unsigned char)va_arg(ap, int);
            length = 1;
            zero_pad = false;
        } else {
            unsigned long long value;
            switch (conversion) {
            case 'p':
                if (longs || precision >= 0) {
                    goto invalid_format;
                }
                value = (uintptr_t)va_arg(ap, void *);
                prefix[0] = '0';
                prefix[1] = 'x';
                prefix_length = 2;
                precision = sizeof(uintptr_t) * 2;
                break;
            case 'd':
            case 'D':
            case 'i': {
                long long signed_value;
                if (longs == 2) {
                    signed_value = va_arg(ap, long long);
                } else if (longs == 1) {
                    signed_value = va_arg(ap, long);
                } else {
                    signed_value = va_arg(ap, int);
                }
                value = (unsigned long long)signed_value;
                if (signed_value < 0) {
                    prefix[0] = '-';
                    prefix_length = 1;
                    value = 0ULL - value; /* Also defined for LLONG_MIN. */
                }
                break;
            }
            case 'u':
            case 'U':
            case 'x':
            case 'X':
            case 'b':
            case 'B':
                if (longs == 2) {
                    value = va_arg(ap, unsigned long long);
                } else if (longs == 1) {
                    value = va_arg(ap, unsigned long);
                } else {
                    value = va_arg(ap, unsigned int);
                }
                break;
            default:
                goto invalid_format;
            }

            if (conversion == 'b' || conversion == 'B') {
                /* Preserve the legacy diagnostic notation: LSB first, '.' for 0. */
                int bits = width ? width : (longs == 2 ? 64 : 32);
                if (bits > 64 || precision >= 0) {
                    goto invalid_format;
                }
                for (int bit = 0; bit < bits; bit++) {
                    emit(value & 1 ? '1' : '.');
                    value >>= 1;
                    result++;
                }
                continue;
            }
            int radix = (conversion == 'x' || conversion == 'X' || conversion == 'p') ? 16 : 10;
            text = _cvt(value, buffer, radix,
                        conversion == 'X' ? "0123456789ABCDEF" : "0123456789abcdef", &length);
            if (precision == 0 && value == 0) {
                length = 0;
            }
            if (precision > length) {
                zeroes = precision - length;
            }
            zero_pad &= precision < 0;
        }

        int padding = width - prefix_length - zeroes - length;
        if (!left && !zero_pad) {
            while (padding-- > 0) {
                emit(' ');
                result++;
            }
        }
        for (int i = 0; i < prefix_length; i++) {
            emit(prefix[i]);
            result++;
        }
        if (!left && zero_pad) {
            while (padding-- > 0) {
                emit('0');
                result++;
            }
        }
        while (zeroes-- > 0) {
            emit('0');
            result++;
        }
        for (int i = 0; i < length; i++) {
            emit(text[i]);
            result++;
        }
        if (left) {
            while (padding-- > 0) {
                emit(' ');
                result++;
            }
        }
    }
    return result;

invalid_format:
    errno = EINVAL;
    return -1;
}

#if !CONFIG_ESP_CONSOLE_NONE && (CONFIG_ESP_AMP_SUBCORE_TYPE_HP_CORE || CONFIG_ULP_HP_UART_CONSOLE_PRINT)
#define DIRECT_OUTPUT_TIMEOUT_MS 10

#if CONFIG_ESP_AMP_SUBCORE_TYPE_LP_CORE || (!CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG)
static void hp_uart_putchar(char c)
{
#if defined(CONFIG_ESP_CONSOLE_UART_NUM) && CONFIG_ESP_CONSOLE_UART_NUM >= 0
    uart_dev_t *uart = UART_LL_GET_HW(CONFIG_ESP_CONSOLE_UART_NUM);
#else
    uart_dev_t *uart = UART_LL_GET_HW(0); /* Standalone default. */
#endif
    uint32_t start = esp_amp_platform_get_time_ms();
    while (uart_ll_get_txfifo_len(uart) == 0) {
        if ((uint32_t)esp_amp_platform_get_time_ms() - start >= DIRECT_OUTPUT_TIMEOUT_MS) {
            return;
        }
    }
    uart_ll_write_txfifo(uart, (const uint8_t *)&c, 1);
}
#endif

#if CONFIG_ESP_AMP_SUBCORE_TYPE_HP_CORE && (CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG || CONFIG_ESP_CONSOLE_SECONDARY_USB_SERIAL_JTAG)
static void hp_usb_serial_jtag_putchar(char c)
{
    uint32_t start = esp_amp_platform_get_time_ms();
    while (!usb_serial_jtag_ll_txfifo_writable()) {
        if ((uint32_t)esp_amp_platform_get_time_ms() - start >= DIRECT_OUTPUT_TIMEOUT_MS) {
            return;
        }
    }
    usb_serial_jtag_ll_write_txfifo((const uint8_t *)&c, 1);
    usb_serial_jtag_ll_txfifo_flush();
}
#endif

#if CONFIG_ESP_AMP_SUBCORE_TYPE_HP_CORE
static void hp_console_putchar(char c)
{
#if !CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
    hp_uart_putchar(c);
#endif
#if CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG || CONFIG_ESP_CONSOLE_SECONDARY_USB_SERIAL_JTAG
    hp_usb_serial_jtag_putchar(c);
#endif
}
#endif
#endif

void subcore_uart_putchar(char c)
{
#if CONFIG_ESP_CONSOLE_NONE
    return;
#elif CONFIG_ESP_AMP_SUBCORE_TYPE_LP_CORE
#if CONFIG_ULP_HP_UART_CONSOLE_PRINT
    hp_uart_putchar(c);
#else
    lp_core_print_char(c);
#endif
#else
    /* Maincore owns console setup. Direct diagnostics only touch TX FIFOs. */
    if (c == '\n') {
        hp_console_putchar('\r');
    }
    hp_console_putchar(c);
#endif
}

int esp_amp_subcore_early_printf(const char *format, ...)
{
    va_list args;
    va_start(args, format);

    int prt_bytes;
    prt_bytes = subcore_vprintf(subcore_uart_putchar, format, args);
    va_end(args);

    return prt_bytes;
}

#if CONFIG_ESP_AMP_ROUTE_SUBCORE_PRINT
void __attribute__((alias("virtqueue_send_char"))) subcore_putchar(char c);
static void virtqueue_send_char(char c)
{
    static char* buf = NULL;
    static uint16_t buf_len = 0;
    static uint16_t pos = 0;

    // ignore '\0'
    if (c == '\0') {
        return;
    }

    if (buf == NULL) {
        if (!esp_amp_system_service_is_ready()) {
            subcore_uart_putchar(c);
            return;
        }

        /* create buffer, try maximum 10ms */
        if (esp_amp_system_service_create_request((void **)&buf, &buf_len) != 0) {
            uint32_t cur_time = esp_amp_platform_get_time_ms();
            while (esp_amp_platform_get_time_ms() - cur_time < 10) {
                if (esp_amp_system_service_create_request((void **)&buf, &buf_len) == 0) {
                    break;
                }
            }
        }

        /* if still failed, drop the log */
        if (buf == NULL) {
            return;
        }
    }

    buf[pos++] = c;
    if ((pos == buf_len - 1) || (c == '\n')) {
        buf[pos] = '\0';
        /* Packet boundaries must not insert or remove application newlines. */
        esp_amp_system_service_send_request(SYSTEM_SERVICE_ID_PRINT, buf, pos);
        // release the sent buf
        buf = NULL;
        pos = 0;
    }
}
#else
void subcore_putchar(char c)
{
    subcore_uart_putchar(c);
}
#endif /* CONFIG_ESP_AMP_ROUTE_SUBCORE_PRINT */

int esp_amp_subcore_printf(const char *format, ...)
{
    va_list args;
    va_start(args, format);

    int prt_bytes;
    prt_bytes = subcore_vprintf(subcore_putchar, format, args);
    va_end(args);

    return prt_bytes;
}

int esp_amp_subcore_vprintf(const char *format, va_list args)
{
    return subcore_vprintf(subcore_putchar, format, args);
}

int __wrap_vprintf(const char *format, va_list args)
__attribute__((alias("esp_amp_subcore_vprintf")));

int esp_amp_subcore_puts(const char *s)
{
    while (*s != '\0') {
        subcore_putchar(*s);
        s++;
    }
    subcore_putchar('\n');
    return 0;
}

int esp_amp_subcore_putchar(int ch)
{
    unsigned char c = (unsigned char)ch;
    subcore_putchar(c);
    return c;
}

#else /* !IS_MAIN_CORE */
#if CONFIG_ESP_AMP_ROUTE_SUBCORE_PRINT
#include "stdio.h"

void esp_amp_system_service_print(void *param, uint16_t param_len)
{
    fwrite(param, 1, param_len, stdout);
}

#endif /* CONFIG_ESP_AMP_ROUTE_SUBCORE_PRINT */
#endif /* IS_MAIN_CORE */
