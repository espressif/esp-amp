/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: CC0-1.0
 */
#include <stdlib.h>
#include <string.h>
#include "esp_amp.h"
#include "esp_amp_platform.h"
#include "event.h"

#if CONFIG_EXAMPLE_RPMSG_ENABLE_INTERRUPT_ON_SUBCORE
#define POLL_RX false
#else
#define POLL_RX true
#endif

static esp_amp_rpmsg_dev_t rpmsg;
static esp_amp_rpmsg_ept_t service;

static int add(void *data, uint16_t size, uint16_t source, void *arg)
{
    add_request_t request;
    if (size != sizeof(request)) {
        abort();
    }
    memcpy(&request, data, sizeof(request));
    if (esp_amp_rpmsg_release_rx_buffer(&rpmsg, data) != ESP_OK) {
        abort();
    }

    int sum = request.a + request.b;
    if (esp_amp_rpmsg_send(&rpmsg, &service, source, &sum, sizeof(sum)) != ESP_OK) {
        abort();
    }
    return 0;
}

int main(void)
{
    /* Stage 1: Initialize AMP and bind RPMsg to the shared queues. */
    if (esp_amp_init() != ESP_OK) {
        abort();
    }
    static esp_amp_queue_pair_t queues;
    const esp_amp_queue_pair_config_t config = {
#if CONFIG_ESP_AMP_SUBCORE_RELOAD
        .reloadable = true,
#endif
        .main_to_sub_id = SYS_INFO_RESERVED_ID_RPMSG_MAIN_TO_SUB, .sub_to_main_id = SYS_INFO_RESERVED_ID_RPMSG_SUB_TO_MAIN,
        .intr_id = SW_INTR_RESERVED_ID_RPMSG, .notify = true,
    };
    if (esp_amp_queue_pair_init(&queues, &config) != ESP_OK) {
        abort();
    }
    if (esp_amp_rpmsg_init(&rpmsg, &queues) != ESP_OK) {
        abort();
    }

    /* Stage 2: Register the handler before enabling RX interrupts or announcing service readiness. */
    if (!esp_amp_rpmsg_create_endpoint(&rpmsg, ADD_SERVICE_ADDR, add, NULL, &service)) {
        abort();
    }
    if (!POLL_RX && esp_amp_rpmsg_intr_enable(&rpmsg) != ESP_OK) {
        abort();
    }
    esp_amp_event_notify(EVENT_SUBCORE_READY);

    /* Stage 3: Poll for requests when configured. In interrupt mode the RX handler dispatches them. */
    for (;;) {
        while (POLL_RX && esp_amp_rpmsg_poll(&rpmsg) == ESP_OK) {
        }
        esp_amp_platform_delay_us(1000);
    }
}
