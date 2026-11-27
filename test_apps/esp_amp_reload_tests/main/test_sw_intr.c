/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */

#include "unity.h"
#include "esp_amp.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "reload_test.h"

static int noop_interrupt(void *arg)
{
    (void)arg;
    return 0;
}

TEST_CASE("deleting a NULL or out-of-range interrupt handle is a no-op", "[sw_intr]")
{
    esp_amp_sw_intr_handle_t handle = NULL;
    esp_amp_sw_intr_delete_handler(NULL);
    esp_amp_sw_intr_delete_handler((esp_amp_sw_intr_handle_t)(uintptr_t)0x1234);
    TEST_ESP_OK(esp_amp_sw_intr_add_handler(SW_INTR_ID_0, noop_interrupt, NULL, &handle));
    TEST_ASSERT_NOT_NULL(handle);
    esp_amp_sw_intr_delete_handler(handle);
}

#if CONFIG_ESP_AMP_SUBCORE_RELOAD

static int count_interrupt(void *arg)
{
    atomic_fetch_add((atomic_uint *)arg, 1);
    return 0;
}

static void wait_for_count(atomic_uint *count, unsigned expected)
{
    int64_t deadline = esp_timer_get_time() + 2000000;
    while (atomic_load(count) != expected) {
        TEST_ASSERT(esp_timer_get_time() < deadline);
        vTaskDelay(1);
    }
}

TEST_CASE("only registered listeners receive the subcore interrupt after reload", "[sw_intr]")
{
    probe_state_t *state = setup_component_probe();
    static atomic_uint old, other, replacement;
    esp_amp_sw_intr_handle_t handle, other_handle;
    TEST_ESP_OK(esp_amp_sw_intr_add_handler(SW_INTR_ID_0, count_interrupt, &old, &handle));
    TEST_ESP_OK(esp_amp_sw_intr_add_handler(SW_INTR_ID_0, count_interrupt, &other, &other_handle));
    start_component_probe(1);
    atomic_store(&state->command, PROBE_SW_INTR);
    wait_for_count(&other, 1);
    TEST_ASSERT_EQUAL_UINT(1, atomic_load(&old));

    TEST_ESP_OK(esp_amp_stop_subcore());
    esp_amp_sw_intr_delete_handler(handle);
    TEST_ESP_OK(esp_amp_sw_intr_add_handler(SW_INTR_ID_0, count_interrupt, &replacement, &handle));
    start_component_probe(2);
    atomic_store(&state->command, PROBE_SW_INTR);
    wait_for_count(&other, 2);
    wait_for_count(&replacement, 1);
    TEST_ASSERT_EQUAL_UINT(1, atomic_load(&old));
    TEST_ESP_OK(esp_amp_stop_subcore());
    esp_amp_sw_intr_delete_handler(other_handle);
    esp_amp_sw_intr_delete_handler(handle);
}

TEST_CASE("removing one of two identical interrupt registrations leaves the other active", "[sw_intr]")
{
    probe_state_t *state = setup_component_probe();
    atomic_uint calls = 0;
    esp_amp_sw_intr_handle_t first, second;
    TEST_ESP_OK(esp_amp_sw_intr_add_handler(SW_INTR_ID_0, count_interrupt, &calls, &first));
    TEST_ESP_OK(esp_amp_sw_intr_add_handler(SW_INTR_ID_0, count_interrupt, &calls, &second));
    start_component_probe(1);
    atomic_store(&state->command, PROBE_SW_INTR);
    wait_for_count(&calls, 2);

    esp_amp_sw_intr_delete_handler(first);
    atomic_store(&state->command, PROBE_SW_INTR);
    wait_for_count(&calls, 3);
    esp_amp_sw_intr_delete_handler(second);
    TEST_ESP_OK(esp_amp_stop_subcore());
}
#endif
