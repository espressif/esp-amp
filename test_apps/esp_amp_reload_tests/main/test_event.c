/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */

#include "unity.h"
#include "esp_amp.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "reload_test.h"

#if CONFIG_ESP_AMP_SUBCORE_RELOAD

TEST_CASE("after reload an event reaches only its newly bound event group", "[event]")
{
    probe_state_t *state = setup_component_probe();
    TEST_ESP_OK(esp_amp_event_create(PROBE_EVENT_ID));
    static StaticEventGroup_t first_storage, next_storage;
    EventGroupHandle_t first = xEventGroupCreateStatic(&first_storage);
    EventGroupHandle_t next = xEventGroupCreateStatic(&next_storage);
    TEST_ESP_OK(esp_amp_event_bind_handle(PROBE_EVENT_ID, first));
    start_component_probe(1);
    atomic_store(&state->command, PROBE_EVENT);
    TEST_ASSERT_EQUAL_UINT(1, esp_amp_event_wait_by_id(PROBE_EVENT_ID, 1, true, true, 2000));

    TEST_ESP_OK(esp_amp_stop_subcore());
    esp_amp_event_unbind_handle(PROBE_EVENT_ID);
    TEST_ESP_OK(esp_amp_event_bind_handle(PROBE_EVENT_ID, next));
    start_component_probe(2);
    atomic_store(&state->command, PROBE_EVENT);
    TEST_ASSERT_EQUAL_UINT(2, esp_amp_event_wait_by_id(PROBE_EVENT_ID, 2, true, true, 2000));
    TEST_ASSERT_EQUAL_UINT(0, xEventGroupGetBits(first) & 2);
    TEST_ESP_OK(esp_amp_stop_subcore());
    esp_amp_event_unbind_handle(PROBE_EVENT_ID);
}

TEST_CASE("removing another event binding preserves the binding for ID zero", "[event]")
{
    TEST_ESP_OK(esp_amp_init());
    TEST_ESP_OK(esp_amp_event_create(PROBE_EVENT_ID));
    TEST_ESP_OK(esp_amp_event_create(0));
    static StaticEventGroup_t first_storage, zero_storage;
    EventGroupHandle_t first = xEventGroupCreateStatic(&first_storage);
    EventGroupHandle_t zero = xEventGroupCreateStatic(&zero_storage);
    TEST_ESP_OK(esp_amp_event_bind_handle(PROBE_EVENT_ID, first));
    TEST_ESP_OK(esp_amp_event_bind_handle(0, zero));

    esp_amp_event_unbind_handle(PROBE_EVENT_ID);
    xEventGroupSetBits(zero, 1);
    TEST_ASSERT_EQUAL_UINT(1, esp_amp_event_wait_by_id(0, 1, true, true, 0));
    esp_amp_event_unbind_handle(0);
}

static int count_event_interrupt(void *arg)
{
    atomic_fetch_add((atomic_uint *)arg, 1);
    return 0;
}

TEST_CASE("replacing a listener on the Event interrupt keeps event delivery working", "[event][sw_intr]")
{
    probe_state_t *state = setup_component_probe();
    TEST_ESP_OK(esp_amp_event_create(PROBE_EVENT_ID));
    static StaticEventGroup_t storage;
    EventGroupHandle_t group = xEventGroupCreateStatic(&storage);
    TEST_ESP_OK(esp_amp_event_bind_handle(PROBE_EVENT_ID, group));
    start_component_probe(1);
    /* Finish startup before counting interrupts on Event's shared interrupt ID. */
    atomic_store(&state->command, PROBE_EVENT);
    TEST_ASSERT_EQUAL_UINT(1, esp_amp_event_wait_by_id(PROBE_EVENT_ID, 1, true, true, 2000));

    static atomic_uint first, next;
    esp_amp_sw_intr_handle_t handle;
    TEST_ESP_OK(esp_amp_sw_intr_add_handler(SW_INTR_RESERVED_ID_EVENT, count_event_interrupt, &first, &handle));
    atomic_store(&state->command, PROBE_EVENT);
    TEST_ASSERT_EQUAL_UINT(1, esp_amp_event_wait_by_id(PROBE_EVENT_ID, 1, true, true, 2000));
    TEST_ASSERT_EQUAL_UINT(1, atomic_load(&first));
    esp_amp_sw_intr_delete_handler(handle);
    TEST_ESP_OK(esp_amp_sw_intr_add_handler(SW_INTR_RESERVED_ID_EVENT, count_event_interrupt, &next, &handle));
    atomic_store(&state->command, PROBE_EVENT);
    TEST_ASSERT_EQUAL_UINT(1, esp_amp_event_wait_by_id(PROBE_EVENT_ID, 1, true, true, 2000));
    TEST_ASSERT_EQUAL_UINT(1, atomic_load(&first));
    TEST_ASSERT_EQUAL_UINT(1, atomic_load(&next));
    TEST_ESP_OK(esp_amp_stop_subcore());
    esp_amp_sw_intr_delete_handler(handle);
    esp_amp_event_unbind_handle(PROBE_EVENT_ID);
}
#endif
