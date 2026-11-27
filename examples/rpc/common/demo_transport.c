/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: CC0-1.0
 */
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "demo_transport.h"
#include "event.h"

static esp_amp_queue_pair_t queues;

#if CONFIG_ESP_AMP_SUBCORE_RELOAD

static int IRAM_ATTR attached(void *task)
{
    BaseType_t woken = pdFALSE;
    vTaskNotifyGiveFromISR(task, &woken);
    return woken == pdTRUE;
}

void demo_stop_subcore(esp_amp_rpmsg_dev_t *rpmsg)
{
    /* Callers release their RPC endpoints first. Detach RPMsg before releasing its queue pair. */
    esp_amp_queue_pair_close(&queues);
    ESP_ERROR_CHECK(esp_amp_stop_subcore());
    ESP_ERROR_CHECK(esp_amp_rpmsg_deinit(rpmsg));
    ESP_ERROR_CHECK(esp_amp_queue_pair_deinit(&queues));
    puts("RPC transport stopped");
}
#endif

void demo_start_subcore(esp_amp_rpmsg_dev_t *rpmsg)
{
    const esp_amp_queue_pair_config_t config = {
        .main_to_sub_id = SYS_INFO_RESERVED_ID_RPMSG_MAIN_TO_SUB, .sub_to_main_id = SYS_INFO_RESERVED_ID_RPMSG_SUB_TO_MAIN,
        .intr_id = SW_INTR_RESERVED_ID_RPMSG,
        .queue_len = 16, .item_size = 128,
#if CONFIG_ESP_AMP_SUBCORE_RELOAD
        .reloadable = true, .on_ready = attached, .ready_arg = xTaskGetCurrentTaskHandle(),
#endif
    };
    ESP_ERROR_CHECK(esp_amp_queue_pair_init(&queues, &config));
    ESP_ERROR_CHECK(esp_amp_rpmsg_init(rpmsg, &queues));
    ESP_ERROR_CHECK(esp_amp_rpmsg_intr_enable(rpmsg));

    /* The subcore attaches to these rings during boot, so prepare them before starting it. */
    const esp_partition_t *image = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, 0x40, NULL);
    ESP_ERROR_CHECK(esp_amp_load_subcore_image_from_partition(image));
    ESP_ERROR_CHECK(esp_amp_start_subcore());

    /* Both queue attachment (reload only) and RPC setup on the subcore must finish before the first batch. */
#if CONFIG_ESP_AMP_SUBCORE_RELOAD
    if (!ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(5000))) {
        ESP_ERROR_CHECK(ESP_ERR_TIMEOUT);
    }
#endif
    if (!(esp_amp_event_wait(EVENT_SUBCORE_READY, true, true, 5000) & EVENT_SUBCORE_READY)) {
        ESP_ERROR_CHECK(ESP_ERR_TIMEOUT);
    }
    puts("RPC transport ready");
}
