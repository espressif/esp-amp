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

#if CONFIG_ESP_AMP_SUBCORE_RELOAD

TEST_CASE("replacing the subcore image preserves the SysInfo entry and its boot counter", "[sys_info]")
{
    probe_state_t *state = setup_component_probe();
    for (unsigned image = 1; image <= 2; image++) {
        start_component_probe(image);
        int64_t deadline = esp_timer_get_time() + 2000000;
        while (atomic_load(&state->boots) != image) {
            TEST_ASSERT(esp_timer_get_time() < deadline);
            vTaskDelay(1);
        }
        TEST_ESP_OK(esp_amp_stop_subcore());
        uint16_t size = 0;
        TEST_ASSERT_EQUAL_PTR(state, esp_amp_sys_info_get(PROBE_SHARED_ID, &size, SYS_INFO_CAP_HP));
        TEST_ASSERT_EQUAL_UINT(sizeof(*state), size);
        TEST_ASSERT_EQUAL_UINT(image, atomic_load(&state->boots));
    }
}
#endif
