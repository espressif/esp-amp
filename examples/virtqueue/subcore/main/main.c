/*
 * SPDX-FileCopyrightText: 2024-2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: CC0-1.0
 */

#include <stdint.h>
#include <stdlib.h>
#include "esp_amp.h"
#include "esp_amp_platform.h"
#include "sys_info.h"

static int notify_receiver(void *arg)
{
    esp_amp_sw_intr_trigger(SW_INTR_ID_VQUEUE_EXAMPLE);
    return ESP_OK;
}

int main(void)
{
    /* Stage 1: Initialize AMP and attach to the TX ring allocated by the maincore. */
    if (esp_amp_init() != ESP_OK) {
        abort();
    }
    esp_amp_queue_t tx;
    if (esp_amp_queue_sub_init(&tx, notify_receiver, NULL, true, SYS_INFO_ID_VQUEUE_EXAMPLE) != ESP_OK) {
        abort();
    }

    /* Stage 2: Signal readiness after attaching so the maincore can request samples. */
    esp_amp_event_notify(EVENT_PRODUCER_READY);

    /* Stage 3: Publish one batch per request. Fill each buffer before giving it to the receiver. */
    for (;;) {
        if (!(esp_amp_event_wait(EVENT_COLLECT_SAMPLES, true, true, 1000) & EVENT_COLLECT_SAMPLES)) {
            continue;
        }
        for (uint32_t sample = 0; sample < SAMPLES_PER_BATCH; sample++) {
            void *data;
            if (esp_amp_queue_alloc_try(&tx, &data, sizeof(sample)) != ESP_OK) {
                abort();
            }
            *(uint32_t *)data = sample;
            if (esp_amp_queue_send_try(&tx, data, sizeof(sample)) != ESP_OK) {
                abort();
            }
        }
    }
}
