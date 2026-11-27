/*
 * SPDX-FileCopyrightText: 2024-2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: CC0-1.0
 */

#include <inttypes.h>
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_amp.h"
#include "sys_info.h"

/* Local receiver notifications. Only the producer writes samples to the ring. */
enum { QUEUE_CHANGED = BIT0, COLLECT_BATCH = BIT1, FINISH = BIT2 };
static esp_amp_queue_t rx;

static int IRAM_ATTR wake_receiver(void *receiver)
{
    BaseType_t woken = pdFALSE;
    xTaskNotifyFromISR(receiver, QUEUE_CHANGED, eSetBits, &woken);
    return woken == pdTRUE;
}

static esp_err_t read_sample(uint32_t *sample)
{
    void *data;
    uint16_t size;
    esp_err_t err = esp_amp_queue_recv_try(&rx, &data, &size);
    if (err != ESP_OK) {
        return err;
    }
    if (size != sizeof(*sample)) {
        ESP_ERROR_CHECK(esp_amp_queue_free_try(&rx, data));
        return ESP_ERR_INVALID_SIZE;
    }
    *sample = *(uint32_t *)data;
    return esp_amp_queue_free_try(&rx, data);
}

static void receiver_task(void *supervisor)
{
    unsigned batch = 0;
    unsigned received = 0;
    bool online = false;
    for (;;) {
        uint32_t events;
        xTaskNotifyWait(0, UINT32_MAX, &events, portMAX_DELAY);
        if (events & FINISH) {
            break;
        }
        if (events & COLLECT_BATCH) {
            online = true;
            batch++;
            received = 0;
            esp_amp_event_notify(EVENT_COLLECT_SAMPLES);
        }
        if (!online) {
            continue;
        }
        uint32_t sample;
        esp_err_t err;
        while ((err = read_sample(&sample)) == ESP_OK) {
            printf("Batch %u received sample %" PRIu32 "\n", batch, sample);
            if (++received == SAMPLES_PER_BATCH) {
                xTaskNotifyGive(supervisor);
            }
        }
        if (err == ESP_AMP_ERR_LINK_DOWN) {
            online = false; /* Ignore old RX wakeups until the supervisor admits new work. */
            puts("Receiver saw LINK_DOWN");
            xTaskNotifyGive(supervisor);
        } else if (err != ESP_ERR_NOT_FOUND) {
            ESP_ERROR_CHECK(err);
        }
    }
    puts("Receiver finished");
    vTaskDelete(NULL);
}

static void start_producer(const esp_partition_t *image)
{
    ESP_ERROR_CHECK(esp_amp_load_subcore_image_from_partition(image));
    ESP_ERROR_CHECK(esp_amp_start_subcore());
    if (!(esp_amp_event_wait(EVENT_PRODUCER_READY, true, true, 5000) & EVENT_PRODUCER_READY)) {
        ESP_ERROR_CHECK(ESP_ERR_TIMEOUT);
    }
}

void app_main(void)
{
    /* Stage 1: Prepare the maincore receiver and its queue. The RX callback needs the receiver task handle. */
    ESP_ERROR_CHECK(esp_amp_init());
    TaskHandle_t receiver;
    if (xTaskCreate(receiver_task, "sample_receiver", 3072, xTaskGetCurrentTaskHandle(), 2, &receiver) != pdPASS) {
        ESP_ERROR_CHECK(ESP_ERR_NO_MEM);
    }
    ESP_ERROR_CHECK(esp_amp_queue_main_init(&rx, 16, sizeof(uint32_t), wake_receiver, receiver, false, SYS_INFO_ID_VQUEUE_EXAMPLE));
#if CONFIG_ESP_AMP_SUBCORE_RELOAD
    static esp_amp_queue_link_t link;
    esp_amp_queue_bind_link(&rx, &link);
    esp_amp_queue_link_set_up(&link, true);
#endif
    esp_amp_sw_intr_handle_t rx_interrupt;
    ESP_ERROR_CHECK(esp_amp_queue_intr_enable(&rx, SW_INTR_ID_VQUEUE_EXAMPLE, &rx_interrupt));

    /* Stage 2: Start the producer and wait for it to attach before requesting the first batch. */
    const esp_partition_t *image = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, 0x40, NULL);
    start_producer(image);

    xTaskNotify(receiver, COLLECT_BATCH, eSetBits);
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY); /* First batch complete. */

    /* Stage 3: Run the second batch, restarting the producer first if reload is enabled. */
#if CONFIG_ESP_AMP_SUBCORE_RELOAD
    esp_amp_queue_link_set_up(&link, false);
    xTaskNotify(receiver, QUEUE_CHANGED, eSetBits);
    ESP_ERROR_CHECK(esp_amp_stop_subcore());
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY); /* Receiver has seen LINK_DOWN and released the ring. */

    /* Reset shared storage only after hardware stop and the receiver acknowledgement. */
    esp_amp_queue_conf_t *ring = esp_amp_sys_info_get(SYS_INFO_ID_VQUEUE_EXAMPLE, NULL, SYS_INFO_CAP_HP);
    ESP_ERROR_CHECK(ring ? ESP_OK : ESP_ERR_NOT_FOUND);
    ESP_ERROR_CHECK(esp_amp_queue_reset(&rx, ring));
    esp_amp_queue_link_set_up(&link, true);
    start_producer(image);
    puts("Supervisor restarted producer");
#endif
    xTaskNotify(receiver, COLLECT_BATCH, eSetBits);
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY); /* Second batch complete. */
    /* The interrupt must release its task handle before FINISH lets the receiver exit. */
    esp_amp_sw_intr_delete_handler(rx_interrupt);
    xTaskNotify(receiver, FINISH, eSetBits);
}
