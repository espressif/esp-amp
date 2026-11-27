/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdio.h>
#include "unity.h"
#include "esp_amp.h"
#include "esp_amp_panic.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "reload_test.h"

#if CONFIG_ESP_AMP_SUBCORE_RELOAD
#include "esp_amp_sw_intr_priv.h"
#include "esp_amp_mem_priv.h"

static atomic_uint s_panics;
static TaskHandle_t s_panic_owner;

void watch_subcore_panics(void)
{
    s_panic_owner = xTaskGetCurrentTaskHandle();
}

unsigned subcore_panic_count(void)
{
    return atomic_load(&s_panics);
}

void esp_amp_subcore_panic_handler(void)
{
    printf("RELOAD PANIC count=%u\n", atomic_fetch_add(&s_panics, 1) + 1);
    xTaskNotifyGive(s_panic_owner);
}

TEST_CASE("a subcore panic remains visible through stop until the next boot", "[panic]")
{
    probe_state_t *state = setup_component_probe();
    watch_subcore_panics();
    start_component_probe(1);
    atomic_store(&state->command, PROBE_PANIC);
    TEST_ASSERT_EQUAL_UINT(1, ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(2000)));
    TEST_ESP_OK(esp_amp_stop_subcore());
    TEST_ASSERT_TRUE(esp_amp_subcore_panic());
    TEST_ASSERT_TRUE(g_esp_amp_subcore_panic_dump->is_abort);

    start_component_probe(2);
    int64_t deadline = esp_timer_get_time() + 2000000;
    while (atomic_load(&state->boots) != 2) {
        TEST_ASSERT(esp_timer_get_time() < deadline);
        vTaskDelay(1);
    }
    TEST_ASSERT_FALSE(esp_amp_subcore_panic());
    TEST_ASSERT_EQUAL_UINT(1, subcore_panic_count());
    TEST_ESP_OK(esp_amp_stop_subcore());
}

TEST_CASE("stop reports a masked subcore panic exactly once", "[panic]")
{
    probe_state_t *state = setup_component_probe();
    watch_subcore_panics();
    start_component_probe(1);
    esp_amp_platform_sw_intr_disable();
    atomic_store(&state->command, PROBE_PANIC);

    /* Wait for the actual dump publication while the maincore ISR cannot consume its bit. */
    esp_amp_sw_intr_st_t *interrupts = (void *)ESP_AMP_SW_INTR_BIT_ADDR;
    int64_t deadline = esp_timer_get_time() + 2000000;
    while (!(atomic_load(&interrupts->main_core_sw_intr_st) & BIT(SW_INTR_RESERVED_ID_PANIC))) {
        TEST_ASSERT(esp_timer_get_time() < deadline);
        vTaskDelay(1);
    }
    TEST_ASSERT_FALSE(esp_amp_subcore_panic());
    TEST_ESP_OK(esp_amp_stop_subcore());
    TEST_ASSERT_TRUE(esp_amp_subcore_panic());
    TEST_ASSERT_TRUE(g_esp_amp_subcore_panic_dump->is_abort);
    TEST_ASSERT_EQUAL_UINT(1, ulTaskNotifyTake(pdTRUE, 0));
    TEST_ESP_OK(esp_amp_stop_subcore());
    TEST_ASSERT_EQUAL_UINT(1, subcore_panic_count());

    start_component_probe(2);
    TEST_ASSERT_FALSE(esp_amp_subcore_panic());
    TEST_ESP_OK(esp_amp_stop_subcore());
    TEST_ASSERT_EQUAL_UINT(1, subcore_panic_count());
}
#endif
