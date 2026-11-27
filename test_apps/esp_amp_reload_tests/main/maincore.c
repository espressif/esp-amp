/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */

#include "unity.h"
#include "unity_test_runner.h"
#include "esp_amp.h"
#include "reload_test.h"

extern const uint8_t reload_image_a_end[] asm("_binary_reload_a_bin_end");

size_t reload_image_a_size(void)
{
    return (uintptr_t)reload_image_a_end - (uintptr_t)reload_image_a;
}

#if CONFIG_ESP_AMP_SUBCORE_RELOAD
void load_test_image(unsigned image, const esp_partition_t *image_b)
{
    TEST_ASSERT(image == 1 || image == 2);
    TEST_ESP_OK(image == 1 ? esp_amp_load_subcore_image_from_buffer(reload_image_a, reload_image_a_size())
                : esp_amp_load_subcore_image_from_partition(image_b));
}

probe_state_t *setup_component_probe(void)
{
    TEST_ESP_OK(esp_amp_init());
    TEST_ESP_OK(esp_amp_stop_subcore());
    probe_state_t *state = esp_amp_sys_info_alloc(PROBE_SHARED_ID, sizeof(*state), SYS_INFO_CAP_HP);
    TEST_ASSERT_NOT_NULL(state);
    state->component_only = true;
    atomic_init(&state->boots, 0);
    atomic_init(&state->command, 0);
    return state;
}

void start_component_probe(unsigned image)
{
    load_test_image(image, test_image_partition());
    TEST_ESP_OK(esp_amp_start_subcore());
}

void check_running_subcore(const esp_partition_t *image_b)
{
    TEST_ASSERT(!esp_amp_subcore_panic());
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_STATE, esp_amp_start_subcore());
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_STATE, esp_amp_load_subcore_image_from_buffer(reload_image_a, reload_image_a_size()));
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_STATE, esp_amp_load_subcore_image_from_partition(image_b));
}

#endif

const esp_partition_t *test_image_partition(void)
{
    const esp_partition_t *image_b = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, 0x40, "reload_b");
    TEST_ASSERT_NOT_NULL(image_b);
    return image_b;
}

void app_main(void)
{
    unity_run_menu();
}
