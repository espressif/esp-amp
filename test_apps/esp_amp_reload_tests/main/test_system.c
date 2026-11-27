/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdio.h>
#include <string.h>
#include "unity.h"
#include "esp_amp.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "reload_test.h"

#if CONFIG_ESP_AMP_SUBCORE_RELOAD
static TaskHandle_t s_print_owner;
static StaticSemaphore_t s_print_gate_storage;
static SemaphoreHandle_t s_print_gate;
static atomic_bool s_print_done;
static char s_service_line[64];
static atomic_uint s_service_prints;
static atomic_bool s_stale_print;

void setup_system_print_capture(void)
{
    s_print_owner = xTaskGetCurrentTaskHandle();
    s_print_gate = xSemaphoreCreateBinaryStatic(&s_print_gate_storage);
    TEST_ASSERT_NOT_NULL(s_print_gate);
}

void expect_service_print(unsigned round, unsigned image)
{
    snprintf(s_service_line, sizeof(s_service_line), "RELOAD SERVICE round=%u image=%u\n", round, image);
}

void check_system_prints(unsigned count)
{
    TEST_ASSERT_EQUAL_UINT(count, atomic_load(&s_service_prints));
    TEST_ASSERT_FALSE_MESSAGE(atomic_load(&s_stale_print), "System delivered old output");
}

void release_held_print(void)
{
    TEST_ASSERT_FALSE(atomic_load(&s_print_done));
    TEST_ASSERT_EQUAL_INT(pdTRUE, xSemaphoreGive(s_print_gate));
}

void check_held_print_done(void)
{
    TEST_ASSERT_TRUE(atomic_load(&s_print_done));
}

void __real_esp_amp_system_service_print(void *param, uint16_t len);

void __wrap_esp_amp_system_service_print(void *param, uint16_t len)
{
    bool held = len == sizeof(HELD_PRINT) - 1 && memcmp(param, HELD_PRINT, len) == 0;
    if (held) {
        xTaskNotifyGive(s_print_owner);
        if (xSemaphoreTake(s_print_gate, pdMS_TO_TICKS(2500)) != pdTRUE || memcmp(param, HELD_PRINT, len) != 0) {
            atomic_store(&s_stale_print, true);
        }
    }
    if (len == strlen(s_service_line) && memcmp(param, s_service_line, len) == 0) {
        atomic_fetch_add(&s_service_prints, 1);
    } else if (!held && memmem(param, len, "RELOAD ", sizeof("RELOAD ") - 1)) {
        atomic_store(&s_stale_print, true);
    }
    __real_esp_amp_system_service_print(param, len);
    if (held) {
        atomic_store(&s_print_done, true);
    }
}

TEST_CASE("System forwards only the current subcore image's print output", "[system]")
{
    probe_state_t *state = setup_component_probe();
    for (unsigned image = 1; image <= 2; image++) {
        snprintf(s_service_line, sizeof(s_service_line), "RELOAD IMAGE %u\n", image);
        start_component_probe(image);
        atomic_store(&state->command, PROBE_PRINT_IMAGE);
        int64_t deadline = esp_timer_get_time() + 2000000;
        while (atomic_load(&s_service_prints) != image) {
            TEST_ASSERT(esp_timer_get_time() < deadline);
            vTaskDelay(1);
        }
        TEST_ESP_OK(esp_amp_stop_subcore());
        TEST_ASSERT_FALSE(atomic_load(&s_stale_print));
    }
}
#endif
