/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */

#include <string.h>
#include "unity.h"
#include "esp_amp.h"
#include "esp_app_format.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "reload_test.h"

#if CONFIG_ESP_AMP_SUBCORE_RELOAD
TEST_CASE("stopping the subcore before AMP initialization returns INVALID_STATE", "[loader]")
{
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_STATE, esp_amp_stop_subcore());
}

TEST_CASE("the subcore cannot start until an image has been loaded", "[loader]")
{
    TEST_ESP_OK(esp_amp_init());
    TEST_ESP_OK(esp_amp_stop_subcore());
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_STATE, esp_amp_start_subcore());
}

TEST_CASE("the reload loader rejects image sources without a readable extent", "[loader]")
{
    TEST_ESP_OK(esp_amp_init());
    TEST_ESP_OK(esp_amp_stop_subcore());
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_SIZE, esp_amp_load_subcore_image_from_buffer(reload_image_a, 1));
    esp_partition_t unreadable = *test_image_partition();
    unreadable.flash_chip = NULL;
    TEST_ASSERT_EQUAL_INT(ESP_ERR_NOT_SUPPORTED, esp_amp_load_subcore_image_from_partition(&unreadable));
}

TEST_CASE("a truncated second segment leaves the staged image untouched", "[loader]")
{
    TEST_ESP_OK(esp_amp_init());
    TEST_ESP_OK(esp_amp_stop_subcore());
    TEST_ESP_OK(esp_amp_load_subcore_image_from_buffer(reload_image_a, reload_image_a_size()));

    struct {
        esp_image_header_t header;
        esp_image_segment_header_t first;
        uint32_t replacement;
        esp_image_segment_header_t second;
    } truncated;
    memcpy(&truncated.header, reload_image_a, sizeof(truncated.header));
    truncated.header.segment_count = 2;
    const void *entry = (const void *)(uintptr_t)truncated.header.entry_addr;
    uint32_t original;
    memcpy(&original, entry, sizeof(original));
    truncated.first = (esp_image_segment_header_t) {
        .load_addr = truncated.header.entry_addr, .data_len = sizeof(original)
    };
    truncated.replacement = ~original;
    truncated.second = truncated.first; /* Its declared payload is missing. */

    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_SIZE, esp_amp_load_subcore_image_from_buffer(&truncated, sizeof(truncated)));
    TEST_ASSERT_EQUAL_MEMORY(&original, entry, sizeof(original));
}
#else
TEST_CASE("a truncated buffer leaves the one-shot loader available for a valid image", "[loader]")
{
    TEST_ESP_OK(esp_amp_init());
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_SIZE, esp_amp_load_subcore_image_from_buffer(reload_image_a, sizeof(esp_image_header_t)));
    TEST_ESP_OK(esp_amp_load_subcore_image_from_buffer(reload_image_a, reload_image_a_size()));
}

TEST_CASE("the one-shot loader rejects a truncated partition image", "[loader]")
{
    TEST_ESP_OK(esp_amp_init());
    const esp_partition_t *image_b = test_image_partition();
    esp_partition_t truncated = *image_b;
    truncated.size = sizeof(esp_image_header_t);
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_SIZE, esp_amp_load_subcore_image_from_partition(&truncated));
}

TEST_CASE("the one-shot loader preserves the first image when a second load is attempted", "[loader]")
{
    TEST_ESP_OK(esp_amp_init());
    const esp_partition_t *image_b = test_image_partition();
    probe_state_t *shared = esp_amp_sys_info_alloc(PROBE_SHARED_ID, sizeof(*shared), SYS_INFO_CAP_HP);
    TEST_ASSERT(shared);
    shared->round = 1;
    atomic_init(&shared->heartbeat, 0);
    atomic_init(&shared->command, 0);
    esp_amp_queue_t rx;
    TEST_ESP_OK(esp_amp_queue_main_init(&rx, BOOT_QUEUE_SLOTS, sizeof(boot_record_t),
                                        NULL, NULL, false, BOOT_QUEUE_ID));
    TEST_ESP_OK(esp_amp_load_subcore_image_from_buffer(reload_image_a, reload_image_a_size()));
    size_t heap = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_STATE, esp_amp_load_subcore_image_from_partition(image_b));
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_STATE, esp_amp_load_subcore_image_from_buffer(reload_image_a, reload_image_a_size()));
    TEST_ASSERT(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) == heap);
    TEST_ESP_OK(esp_amp_start_subcore());
    int64_t deadline = esp_timer_get_time() + 2000000;
    while (atomic_load(&shared->heartbeat) == 0) {
        TEST_ASSERT(esp_timer_get_time() < deadline);
        vTaskDelay(1);
    }
#if CONFIG_IDF_TARGET_ESP32P4
    /* One-shot CPU1 dispatch requires the core to be parked. */
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_STATE, esp_amp_start_subcore());
#endif
    TEST_ASSERT(heap_caps_check_integrity_all(true));
}
#endif
