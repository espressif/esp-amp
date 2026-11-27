/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/uart.h"
#include "soc/uart_pins.h"
#include "driver/usb_serial_jtag.h"
#include "esp_amp.h"
#include "esp_amp_platform.h"
#include "esp_rom_sys.h"
#include "test_protocol.h"

extern const uint8_t subcore_stdio_console_bin_start[] asm("_binary_subcore_stdio_console_bin_start");
extern const uint8_t subcore_stdio_console_bin_end[] asm("_binary_subcore_stdio_console_bin_end");

/* This explicit test channel remains usable with the product console disabled.
 * It does not use printf, ROM printf hooks, or the subcore output implementation.
 */
static void control_init(void)
{
#if CONFIG_AMP_TEST_USB_SERIAL_JTAG_CONTROL
    if (!usb_serial_jtag_is_driver_installed()) {
        usb_serial_jtag_driver_config_t config = {.tx_buffer_size = 1024, .rx_buffer_size = 256};
        ESP_ERROR_CHECK(usb_serial_jtag_driver_install(&config));
    }
#else
    uart_config_t config = {
        .baud_rate = 115200, .data_bits = UART_DATA_8_BITS, .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1, .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    if (!uart_is_driver_installed(UART_NUM_0)) {
        ESP_ERROR_CHECK(uart_driver_install(UART_NUM_0, 256, 0, 0, NULL, 0));
    }
    ESP_ERROR_CHECK(uart_param_config(UART_NUM_0, &config));
    ESP_ERROR_CHECK(uart_set_pin(UART_NUM_0, U0TXD_GPIO_NUM, U0RXD_GPIO_NUM,
                                 UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE));
#endif
}

static void control_write(const char *text)
{
#if CONFIG_AMP_TEST_USB_SERIAL_JTAG_CONTROL
    usb_serial_jtag_write_bytes(text, strlen(text), pdMS_TO_TICKS(1000));
#else
    uart_write_bytes(UART_NUM_0, text, strlen(text));
#endif
}

static int control_read(void)
{
    TickType_t start = xTaskGetTickCount();
    TickType_t timeout = pdMS_TO_TICKS(10000);
    while (true) {
        TickType_t elapsed = xTaskGetTickCount() - start;
        if (elapsed >= timeout) {
            return -1;
        }
        uint8_t value;
        TickType_t remaining = timeout - elapsed;
#if CONFIG_AMP_TEST_USB_SERIAL_JTAG_CONTROL
        int size = usb_serial_jtag_read_bytes(&value, 1, remaining);
#else
        int size = uart_read_bytes(UART_NUM_0, &value, 1, remaining);
#endif
        if (size == 1 && value != '\r' && value != '\n') {
            return value;
        }
    }
}

#if CONFIG_IDF_TARGET_ESP32P4 && !CONFIG_ESP_CONSOLE_NONE
static volatile unsigned hook_count;
static volatile bool wrong_hook_core;

static void maincore_rom_putc(char c)
{
    hook_count++;
    wrong_hook_core |= esp_amp_platform_get_core_id() != 0;
}
#endif

void app_main(void)
{
    control_init();
    control_write("STDIO_CONTROL_READY\n");
    int command = control_read();
    if (command < '0' || command > '2' || esp_amp_init() != 0) {
        control_write("STDIO_CONTROL_FAIL\n");
        return;
    }
    unsigned mode = command - '0';
    stdio_test_state_t *state = esp_amp_sys_info_alloc(TEST_SYS_INFO_ID, sizeof(*state), SYS_INFO_CAP_HP);
    if (!state) {
        control_write("STDIO_CONTROL_FAIL\n");
        return;
    }
    atomic_init(&state->mode, mode);
    atomic_init(&state->flags, 0);
    atomic_init(&state->result, 0);
#if CONFIG_IDF_TARGET_ESP32P4 && !CONFIG_ESP_CONSOLE_NONE
    esp_rom_install_channel_putc(1, maincore_rom_putc);
#endif
    size_t image_size = (uintptr_t)subcore_stdio_console_bin_end - (uintptr_t)subcore_stdio_console_bin_start;
    if (esp_amp_load_subcore_image_from_buffer(subcore_stdio_console_bin_start, image_size) != ESP_OK || esp_amp_start_subcore() != 0) {
        control_write("STDIO_CONTROL_FAIL\n");
        return;
    }

    bool complete = false;
    if (mode == 0) {
        complete = esp_amp_event_wait(EVENT_TEST_DONE, true, true, 5000) == EVENT_TEST_DONE;
    } else {
        for (int i = 0; i < 500; i++) {
#if CONFIG_ESP_AMP_SYSTEM_ENABLE_SUPPLICANT
            complete = esp_amp_subcore_panic();
#else
            /* Without a supplicant there is no panic notification. The host
             * acknowledges only after observing the complete direct dump.
             */
            complete = atomic_load(&state->result) == TEST_COMPLETE;
#endif
            if (complete) {
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(10));
        }
    }
    unsigned expected_flags = 0;
#if CONFIG_ESP_CONSOLE_NONE
    expected_flags |= TEST_FLAG_NONE;
#endif
#if CONFIG_ESP_AMP_ROUTE_SUBCORE_PRINT
    expected_flags |= TEST_FLAG_ROUTED;
#endif
    if (!complete || atomic_load(&state->result) != TEST_COMPLETE ||
            atomic_load(&state->flags) != expected_flags) {
        control_write("STDIO_CONTROL_FAIL\n");
        return;
    }
    if (mode == 0) {
#if CONFIG_IDF_TARGET_ESP32P4 && !CONFIG_ESP_CONSOLE_NONE
        hook_count = 0;
        esp_rom_printf("H");
        if (!hook_count || wrong_hook_core) {
            control_write("STDIO_CONTROL_FAIL\n");
            return;
        }
#endif
        control_write("STDIO_CONTROL_QUEUED\n");
    }
    /* UART transcript acknowledgement proves delivery, rather than a delay. */
    if (control_read() != 'd') {
        control_write("STDIO_CONTROL_FAIL\n");
        return;
    }
    esp_amp_stop_subcore();
    control_write("STDIO_CONTROL_PASS\n");
}
