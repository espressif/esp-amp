/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_amp.h"
#include "unity.h"
#include "unity_test_runner.h"

#if CONFIG_IDF_TARGET_ESP32P4 && !CONFIG_ESP_CONSOLE_NONE
#include <stdatomic.h>
#include "esp_amp_platform.h"
#include "esp_rom_sys.h"

static atomic_uint rom_hook_calls;
static atomic_bool rom_hook_wrong_core;

static void maincore_rom_putc(char c)
{
    atomic_fetch_add(&rom_hook_calls, 1);
    if (esp_amp_platform_get_core_id() != 0) {
        atomic_store(&rom_hook_wrong_core, true);
    }
}
#endif

extern const uint8_t subcore_test_stdio_bin_start[] asm("_binary_subcore_test_stdio_bin_start");
extern const uint8_t subcore_test_stdio_bin_end[] asm("_binary_subcore_test_stdio_bin_end");

#define EVENT_STDIO_COMPLETE (1 << 0)

TEST_CASE("stdio output on subcore", "[esp_amp]")
{
    TEST_ASSERT_EQUAL(ESP_OK, esp_amp_init());
#if CONFIG_IDF_TARGET_ESP32P4 && !CONFIG_ESP_CONSOLE_NONE
    atomic_store(&rom_hook_calls, 0);
    atomic_store(&rom_hook_wrong_core, false);
    esp_rom_install_channel_putc(1, maincore_rom_putc);
#endif
    size_t image_size = (uintptr_t)subcore_test_stdio_bin_end - (uintptr_t)subcore_test_stdio_bin_start;
    esp_err_t load_result = esp_amp_load_subcore_image_from_buffer(subcore_test_stdio_bin_start, image_size);
    int start_result = -1;
    uint32_t events = 0;
    if (load_result == ESP_OK) {
        start_result = esp_amp_start_subcore();
        if (start_result == 0) {
            events = esp_amp_event_wait(EVENT_STDIO_COMPLETE, true, true, 5000);
        }
    }
    if (events == EVENT_STDIO_COMPLETE) {
        vTaskDelay(pdMS_TO_TICKS(1000)); /* Drain queued output before the next test. */
    }
#if CONFIG_IDF_TARGET_ESP32P4 && !CONFIG_ESP_CONSOLE_NONE
    /* Startup must preserve the maincore's hook, and subcore output must not call it. */
    atomic_store(&rom_hook_calls, 0);
    esp_rom_printf("H");
    unsigned calls = atomic_load(&rom_hook_calls);
    bool wrong_core = atomic_load(&rom_hook_wrong_core);
    esp_rom_install_uart_printf();
#endif
    /* Restore the ROM printer before any failure can abort this test case. */
    TEST_ASSERT_EQUAL(ESP_OK, load_result);
    TEST_ASSERT_EQUAL(0, start_result);
    TEST_ASSERT_EQUAL(EVENT_STDIO_COMPLETE, events);
#if CONFIG_IDF_TARGET_ESP32P4 && !CONFIG_ESP_CONSOLE_NONE
    TEST_ASSERT_GREATER_THAN(0, calls);
    TEST_ASSERT_FALSE(wrong_core);
#endif
    esp_amp_stop_subcore();
}
