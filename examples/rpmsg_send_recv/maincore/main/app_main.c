/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: CC0-1.0
 */
#include <stdlib.h>
#include <string.h>
#include <sys/queue.h>
#include "esp_amp.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "event.h"

/* READY is held for the whole session. DRAINED means no task owns an endpoint. */
enum { READY = BIT0, DRAINED = BIT1, CLOSING = BIT2, START = BIT3, STOP = BIT4 };
enum { LINK_DOWN = -1 }; /* Addition replies are nonnegative. */

typedef struct client {
#if CONFIG_ESP_AMP_SUBCORE_RELOAD
    LIST_ENTRY(client) entry;
#endif
    uint16_t address;
    QueueHandle_t inbox;
    esp_amp_rpmsg_ept_t endpoint;
} client_t;

static SemaphoreHandle_t lock;
static unsigned generation;
static esp_amp_rpmsg_dev_t rpmsg;
static esp_amp_queue_pair_t queues;
#if CONFIG_ESP_AMP_SUBCORE_RELOAD
static EventGroupHandle_t events;
static LIST_HEAD(, client) active = LIST_HEAD_INITIALIZER(active);
#endif

#if CONFIG_EXAMPLE_RPMSG_ENABLE_INTERRUPT_ON_MAINCORE
#define POLL_RX false
#else
#define POLL_RX true
#endif

static void check_ok(esp_err_t result)
{
    if (result != ESP_OK) {
        ESP_LOGE("rpmsg", "%s", esp_err_to_name(result));
        abort();
    }
}

#if CONFIG_ESP_AMP_SUBCORE_RELOAD
static int IRAM_ATTR attached(void *supervisor)
{
    BaseType_t woken = pdFALSE;
    vTaskNotifyGiveFromISR((TaskHandle_t)supervisor, &woken);
    return woken == pdTRUE;
}
#endif

static int IRAM_ATTR receive_sum(void *data, uint16_t size, uint16_t src, void *arg)
{
    client_t *client = arg;
    int sum;
    if (src != ADD_SERVICE_ADDR || size != sizeof(sum)) {
        abort();
    }
    memcpy(&sum, data, sizeof(sum));
    if (esp_amp_rpmsg_release_rx_buffer(&rpmsg, data) != ESP_OK) {
        abort();
    }
    if (POLL_RX) {
        if (xQueueSend(client->inbox, &sum, 0) != pdTRUE) {
            abort();
        }
        return 0;
    }
    BaseType_t woken = pdFALSE;
    if (xQueueSendFromISR(client->inbox, &sum, &woken) != pdTRUE) {
        abort();
    }
    portYIELD_FROM_ISR(woken);
    return 0;
}

static unsigned open_endpoint(client_t *client)
{
    xSemaphoreTake(lock, portMAX_DELAY);
#if CONFIG_ESP_AMP_SUBCORE_RELOAD
    while (!(xEventGroupGetBits(events) & READY)) {
        xSemaphoreGive(lock);
        ESP_LOGI("client", "%u waiting for service", client->address);
        xEventGroupWaitBits(events, READY, pdFALSE, pdTRUE, portMAX_DELAY);
        /* Stop may have cleared READY after the wait. Recheck under the close mutex. */
        xSemaphoreTake(lock, portMAX_DELAY);
    }
    LIST_INSERT_HEAD(&active, client, entry);
    xEventGroupClearBits(events, DRAINED);
#endif
    if (!esp_amp_rpmsg_create_endpoint(&rpmsg, client->address, receive_sum, client, &client->endpoint)) {
        abort();
    }
    unsigned boot = generation;
    xSemaphoreGive(lock);
    return boot;
}

static void close_endpoint(client_t *client)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    if (esp_amp_rpmsg_delete_endpoint(&rpmsg, client->address) != &client->endpoint) {
        abort();
    }
#if CONFIG_ESP_AMP_SUBCORE_RELOAD
    LIST_REMOVE(client, entry);
    if (LIST_EMPTY(&active)) {
        xEventGroupSetBits(events, DRAINED);
    }
#endif
    xSemaphoreGive(lock);
}

static void client_task(void *arg)
{
    client_t client = {.address = (uint16_t)(uintptr_t)arg};
    /* One outstanding reply and one local shutdown message can coexist. */
    client.inbox = xQueueCreate(2, sizeof(int));
    if (!client.inbox) {
        abort();
    }

    unsigned round = 1;
    while (round <= 3) {
        unsigned boot = open_endpoint(&client);
        ESP_LOGI("client", "%u opened on boot %u", client.address, boot);
        while (round <= 3) {
            add_request_t request = {.a = (int)round, .b = 38 + client.address};
            xSemaphoreTake(lock, portMAX_DELAY);
            int ret = esp_amp_rpmsg_send(&rpmsg, &client.endpoint, ADD_SERVICE_ADDR, &request, sizeof(request));
            xSemaphoreGive(lock);
            if (ret != ESP_AMP_ERR_LINK_DOWN) {
                check_ok(ret);
            }
            int message;
            xQueueReceive(client.inbox, &message, portMAX_DELAY);
            if (message == LINK_DOWN) {
                break;
            }
            if (message != request.a + request.b) {
                abort();
            }
            ESP_LOGI("client", "%u round %u sum %d", client.address, round, message);
            round++;
            /* Wait for the next measurement. Closing the link wakes this same inbox. */
            if (round <= 3 && xQueueReceive(client.inbox, &message, pdMS_TO_TICKS(1000)) == pdTRUE) {
                if (message != LINK_DOWN) {
                    abort();
                }
                break;
            }
        }
        close_endpoint(&client);
        if (round <= 3) {
            ESP_LOGI("client", "%u closed after LINK_DOWN on boot %u", client.address, boot);
        }
    }
    vQueueDelete(client.inbox);
    vTaskDelete(NULL);
}

static void start_service(void)
{
    const esp_amp_queue_pair_config_t config = {
        .main_to_sub_id = SYS_INFO_RESERVED_ID_RPMSG_MAIN_TO_SUB, .sub_to_main_id = SYS_INFO_RESERVED_ID_RPMSG_SUB_TO_MAIN,
        .intr_id = SW_INTR_RESERVED_ID_RPMSG,
        .queue_len = 8, .item_size = 32, .notify = true,
#if CONFIG_ESP_AMP_SUBCORE_RELOAD
        .reloadable = true, .on_ready = attached, .ready_arg = xTaskGetCurrentTaskHandle(),
#endif
    };
    check_ok(esp_amp_queue_pair_init(&queues, &config));
    check_ok(esp_amp_rpmsg_init(&rpmsg, &queues));
    if (!POLL_RX) {
        check_ok(esp_amp_rpmsg_intr_enable(&rpmsg));
    }

    /* The subcore attaches to the maincore rings during startup. */
    const esp_partition_t *image = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, 0x40, NULL);
    check_ok(esp_amp_load_subcore_image_from_partition(image));
    check_ok(esp_amp_start_subcore());
#if CONFIG_ESP_AMP_SUBCORE_RELOAD
    if (!ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(5000))) {
        check_ok(ESP_ERR_TIMEOUT);
    }
#endif
    if (!(esp_amp_event_wait(EVENT_SUBCORE_READY, true, true, 5000) & EVENT_SUBCORE_READY)) {
        check_ok(ESP_ERR_TIMEOUT);
    }
    /* Admit clients only after service readiness and, with reload, acknowledgement of this queue generation. */
    xSemaphoreTake(lock, portMAX_DELAY);
    ++generation;
    ESP_LOGI("supervisor", "Boot %u ready", generation);
#if CONFIG_ESP_AMP_SUBCORE_RELOAD
    xEventGroupClearBits(events, CLOSING);
    xEventGroupSetBits(events, READY);
#endif
    xSemaphoreGive(lock);
}

#if CONFIG_ESP_AMP_SUBCORE_RELOAD
static void supervisor_task(void *unused)
{
    for (;;) {
        xEventGroupWaitBits(events, START, pdTRUE, pdTRUE, portMAX_DELAY);
        start_service();
        xEventGroupWaitBits(events, STOP, pdTRUE, pdTRUE, portMAX_DELAY);
        xSemaphoreTake(lock, portMAX_DELAY);
        xEventGroupClearBits(events, READY);
        esp_amp_queue_pair_close(&queues);
        const int down = LINK_DOWN;
        client_t *client;
        LIST_FOREACH(client, &active, entry) {
            if (xQueueSend(client->inbox, &down, 0) != pdTRUE) {
                abort();
            }
        }
        xEventGroupSetBits(events, CLOSING);
        xSemaphoreGive(lock);

        /* Stop can proceed while clients exit. Release RPMsg after its endpoints, then release its queues. */
        check_ok(esp_amp_stop_subcore());
        xEventGroupWaitBits(events, DRAINED, pdFALSE, pdTRUE, portMAX_DELAY);
        check_ok(esp_amp_rpmsg_deinit(&rpmsg));
        check_ok(esp_amp_queue_pair_deinit(&queues));
        ESP_LOGI("supervisor", "Boot %u stopped and all endpoints released", generation);
    }
}
#endif

static void start_client(uint16_t address)
{
    if (xTaskCreate(client_task, "add_client", 3072, (void *)(uintptr_t)address, 2, NULL) != pdPASS) {
        abort();
    }
}

static void poll_task(void *unused)
{
    for (;;) {
        xSemaphoreTake(lock, portMAX_DELAY);
#if CONFIG_ESP_AMP_SUBCORE_RELOAD
        if (xEventGroupGetBits(events) & READY)
#endif
        {
            while (esp_amp_rpmsg_poll(&rpmsg) == ESP_OK) {
            }
        }
        xSemaphoreGive(lock);
        vTaskDelay(1);
    }
}

/* Demo workload. Only the application chooses how many tasks to start and when. */
void app_main(void)
{
    /* Stage 1: Create the synchronization objects shared by the supervisor and clients. */
    check_ok(esp_amp_init());
    lock = xSemaphoreCreateMutex();
    if (!lock) {
        abort();
    }
#if CONFIG_ESP_AMP_SUBCORE_RELOAD
    events = xEventGroupCreate();
    if (!events) {
        abort();
    }
    xEventGroupSetBits(events, DRAINED);
#endif

    /* Stage 2: Wait for service startup before polling RPMsg or admitting clients. */
#if CONFIG_ESP_AMP_SUBCORE_RELOAD
    if (xTaskCreate(supervisor_task, "amp_supervisor", 4096, NULL, 2, NULL) != pdPASS) {
        abort();
    }

    xEventGroupSetBits(events, START);
    xEventGroupWaitBits(events, READY, pdFALSE, pdTRUE, portMAX_DELAY);
#else
    start_service();
#endif
    if (POLL_RX && xTaskCreate(poll_task, "rpmsg_poll", 3072, NULL, 2, NULL) != pdPASS) {
        abort();
    }
    /* Stage 3: Launch two clients, then let a third join the same workload later. */
    start_client(2);
    start_client(3);
    vTaskDelay(pdMS_TO_TICKS(500));
#if CONFIG_ESP_AMP_SUBCORE_RELOAD
    /* Wait until admission closes so the late client opens its endpoint on the next boot. */
    xEventGroupSetBits(events, STOP);
    xEventGroupWaitBits(events, CLOSING, pdFALSE, pdTRUE, portMAX_DELAY);
#endif
    start_client(4);
#if CONFIG_ESP_AMP_SUBCORE_RELOAD
    xEventGroupSetBits(events, START);
#endif
}
