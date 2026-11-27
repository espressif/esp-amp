/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */

#include "unity.h"
#include <stdio.h>
#include <string.h>
#include "esp_amp.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "probe.h"
#include "reload_test.h"
#include "clients.h"

#if CONFIG_ESP_AMP_SUBCORE_RELOAD

static esp_amp_rpmsg_dev_t sample_link;
static esp_amp_queue_pair_t queues;
static esp_amp_queue_pair_config_t queue_config = {
    .reloadable = true,
    .main_to_sub_id = SYS_INFO_RESERVED_ID_RPMSG_MAIN_TO_SUB, .sub_to_main_id = SYS_INFO_RESERVED_ID_RPMSG_SUB_TO_MAIN,
    .intr_id = SW_INTR_RESERVED_ID_RPMSG, .queue_len = 4, .item_size = 32,
};
static esp_amp_rpmsg_ept_t control_endpoint;
static probe_message_t rx;
static atomic_bool control_received;
static atomic_uint control_count;
static atomic_bool receive_error;
static bool irq_rx;
static TaskHandle_t lifecycle_task;
enum {
    APP_CLIENT_ERROR = BIT8,
    APP_SAMPLE_DONE = BIT0,
    APP_CALIBRATION_DONE = BIT1,
    APP_LINK_DOWN = BIT6,
    APP_LINK_READY = BIT7,
};

typedef struct {
    TaskHandle_t task;
    StaticTask_t storage;
    StackType_t stack[3072 / sizeof(StackType_t)];
    uint32_t done_bit;
    probe_message_t request;
    unsigned endpoint_mask;
} client_t;

static client_t sample = {.done_bit = APP_SAMPLE_DONE};
static client_t calibration = {.done_bit = APP_CALIBRATION_DONE};

/* Each address has one application owner. The poller dispatches replies. */
static struct client_endpoint {
    uint16_t address;
    client_t *owner;
    esp_amp_rpmsg_ept_t endpoint;
} clients[] = {
    { .address = PROBE_SAMPLE_EPT, .owner = &sample },
    { .address = PROBE_STATUS_EPT, .owner = &sample },
    { .address = PROBE_CALIBRATION_EPT, .owner = &calibration },
};

static int receive_reply(void *data, uint16_t len, uint16_t src, void *arg)
{
    struct client_endpoint *local = arg;
    probe_message_t reply;
    bool valid = len == sizeof(reply) && src == PROBE_SUBCORE_EPT;
    if (valid) {
        memcpy(&reply, data, sizeof(reply));
        valid = reply.type == PROBE_PONG && reply.round == local->owner->request.round &&
                reply.image == local->owner->request.image;
    }
    int ret = esp_amp_rpmsg_release_rx_buffer(&sample_link, data);
    if (!valid || ret != ESP_OK || esp_amp_env_in_isr() != irq_rx) {
        atomic_store(&receive_error, true);
    }
    if (irq_rx) {
        xTaskNotifyFromISR(local->owner->task, 1u << local->address, eSetBits, NULL);
    } else {
        xTaskNotify(local->owner->task, 1u << local->address, eSetBits);
    }
    return 0;
}

static void sample_client_task(void *arg)
{
    client_t *client = arg;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        esp_amp_rpmsg_ept_t *endpoint = NULL;
        for (size_t i = 0; i < sizeof(clients) / sizeof(clients[0]); i++) {
            if (clients[i].owner == client) {
                endpoint = &clients[i].endpoint;
                ESP_ERROR_CHECK(esp_amp_rpmsg_send(&sample_link, endpoint, PROBE_SUBCORE_EPT,
                                                   &client->request, sizeof(client->request)));
            }
        }
        unsigned pending = client->endpoint_mask;
        bool ok = true;
        while (pending) {
            uint32_t result;
            if (xTaskNotifyWait(0, UINT32_MAX, &result, pdMS_TO_TICKS(2000)) != pdTRUE) {
                ok = false;
                break;
            }
            if (result == APP_LINK_DOWN) {
                int ret = esp_amp_rpmsg_send(&sample_link, endpoint, PROBE_SUBCORE_EPT,
                                             &client->request, sizeof(client->request));
                ok = client->request.type == PROBE_DEFER_REPLY && pending == client->endpoint_mask &&
                     ret == ESP_AMP_ERR_LINK_DOWN;
                break;
            }
            if (!result || (result & ~pending) || client->request.type != PROBE_PING) {
                ok = false;
                break;
            }
            pending &= ~result;
        }
        printf("RELOAD APP %s round=%u endpoints=%x\n", pending ? "link down" : "reply",
               (unsigned)client->request.round, client->endpoint_mask);
        xTaskNotify(lifecycle_task, ok ? client->done_bit : APP_CLIENT_ERROR, eSetBits);
    }
}

/* The lifecycle task owns submission. It grants a job only after fresh READY. */
static void wait_lifecycle_signal(uint32_t expected)
{
    uint32_t signals;
    while (expected) {
        TEST_ASSERT(xTaskNotifyWait(0, UINT32_MAX, &signals, pdMS_TO_TICKS(2000)) == pdTRUE);
        TEST_ASSERT(signals && !(signals & ~expected));
        expected &= ~signals;
    }
}

static int link_ready(void *arg)
{
    BaseType_t woken = pdFALSE;
    xTaskNotifyFromISR((TaskHandle_t)arg, APP_LINK_READY, eSetBits, &woken);
    return woken == pdTRUE;
}

static int receive_sample(void *data, uint16_t len, uint16_t src, void *arg)
{
    (void)arg;
    if (len == sizeof(rx) && src == PROBE_SUBCORE_EPT && !atomic_load(&control_received)) {
        memcpy(&rx, data, sizeof(rx));
    } else {
        atomic_store(&receive_error, true);
    }
    int ret = esp_amp_rpmsg_release_rx_buffer(&sample_link, data);
    if (ret != ESP_OK || esp_amp_env_in_isr() != irq_rx || rx.type == PROBE_OLD) {
        atomic_store(&receive_error, true);
    }
    atomic_fetch_add(&control_count, 1);
    atomic_store(&control_received, true);
    return 0;
}

static bool wait_control(unsigned type, unsigned round, unsigned image, unsigned timeout_ms)
{
    int64_t deadline = esp_timer_get_time() + timeout_ms * 1000;
    while (!atomic_load(&control_received)) {
        if (!irq_rx) {
            esp_amp_rpmsg_poll(&sample_link);
        }
        if (esp_timer_get_time() >= deadline) {
            return false;
        }
        vTaskDelay(1);
    }
    TEST_ASSERT_FALSE(atomic_load(&receive_error));
    TEST_ASSERT(rx.type == type && rx.round == round && rx.image == image);
    atomic_store(&control_received, false);
    return true;
}

static esp_amp_queue_pair_t other_queues;
static const esp_amp_queue_pair_config_t other_config = {
    .reloadable = true,
    .main_to_sub_id = PROBE_SHARED_ID + 1, .sub_to_main_id = PROBE_SHARED_ID + 2,
    .intr_id = SW_INTR_RESERVED_ID_RPMSG, .queue_len = 1, .item_size = 12,
};
static esp_amp_rpmsg_dev_t other_device;

void clients_setup(void)
{
    lifecycle_task = xTaskGetCurrentTaskHandle();
    queue_config.on_ready = link_ready;
    queue_config.ready_arg = lifecycle_task;
    sample.task = xTaskCreateStatic(sample_client_task, "sample", sizeof(sample.stack), &sample,
                                    tskIDLE_PRIORITY + 2, sample.stack, &sample.storage);
    calibration.task = xTaskCreateStatic(sample_client_task, "calibration", sizeof(calibration.stack), &calibration,
                                         tskIDLE_PRIORITY + 2, calibration.stack, &calibration.storage);
    TEST_ASSERT(sample.task && calibration.task);
    for (size_t j = 0; j < sizeof(clients) / sizeof(clients[0]); j++) {
        clients[j].owner->endpoint_mask |= 1u << clients[j].address;
    }
}

void clients_check_late_attach(probe_state_t *state, const esp_partition_t *image_b)
{
    TEST_ESP_OK(esp_amp_queue_pair_init(&queues, &queue_config));
    TEST_ESP_OK(esp_amp_rpmsg_init(&sample_link, &queues));
    /* Cancel while the subcore is waiting to attach, then let its real ACK arrive. */
    atomic_store(&state->command, PROBE_ATTACH_ONLY);
    load_test_image(1, image_b);
    TEST_ESP_OK(esp_amp_start_subcore());
    int64_t deadline = esp_timer_get_time() + 2000000;
    while (!atomic_load(&state->attach_pending)) {
        TEST_ASSERT(esp_timer_get_time() < deadline);
        vTaskDelay(1);
    }
    esp_amp_queue_pair_close(&queues);
    atomic_store(&state->attach_pending, 0);
    while (!atomic_load(&state->late_attach_done)) {
        TEST_ASSERT(esp_timer_get_time() < deadline);
        vTaskDelay(1);
    }
    uint32_t unexpected;
    TEST_ASSERT(xTaskNotifyWait(0, UINT32_MAX, &unexpected, pdMS_TO_TICKS(20)) == pdFALSE);
    TEST_ASSERT_EQUAL_INT(ESP_AMP_ERR_LINK_DOWN, esp_amp_rpmsg_poll(&sample_link));
    TEST_ESP_OK(esp_amp_stop_subcore());
    TEST_ESP_OK(esp_amp_rpmsg_deinit(&sample_link));
    TEST_ESP_OK(esp_amp_queue_pair_deinit(&queues));
}

static void delete_endpoints(void)
{
    TEST_ASSERT(esp_amp_rpmsg_delete_endpoint(&sample_link, PROBE_CONTROL_EPT) == &control_endpoint);
    for (size_t j = 0; j < sizeof(clients) / sizeof(clients[0]); j++) {
        TEST_ASSERT(esp_amp_rpmsg_delete_endpoint(&sample_link, clients[j].address) == &clients[j].endpoint);
    }
}

void clients_detach(void)
{
    delete_endpoints();
    TEST_ESP_OK(esp_amp_rpmsg_deinit(&sample_link));
    TEST_ESP_OK(esp_amp_queue_pair_deinit(&queues));
}

/* Keep a real application task parked with a writable payload while the supervisor stops the subcore. */
static void hold_tx_buffer(void *arg)
{
    TaskHandle_t supervisor = arg;
    void *buffer;
    ESP_ERROR_CHECK(esp_amp_rpmsg_alloc_tx_buffer(&sample_link, sizeof(uint32_t), &buffer));
    uint32_t *payload = buffer;
    *payload = 17;
    xTaskNotifyGive(supervisor);
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    /* The failed teardown left this pointer and its RPMsg device valid. */
    *payload = 23;
    ESP_ERROR_CHECK(esp_amp_rpmsg_release_tx_buffer(&sample_link, payload));
    xTaskNotifyGive(supervisor);
    vTaskDelete(NULL);
}

void clients_check_held_tx(void)
{
    TaskHandle_t holder;
    TEST_ASSERT_EQUAL(pdPASS, xTaskCreate(hold_tx_buffer, "tx_holder", 3072, xTaskGetCurrentTaskHandle(), 2, &holder));
    TEST_ASSERT_EQUAL_UINT(1, ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(2000)));
    esp_amp_queue_pair_close(&queues);
    TEST_ESP_OK(esp_amp_stop_subcore());
    delete_endpoints(); /* An empty endpoint list says nothing about borrowed memory. */
    TEST_ASSERT_EQUAL_INT(ESP_ERR_NOT_FINISHED, esp_amp_rpmsg_deinit(&sample_link));
    TEST_ASSERT_EQUAL_INT(ESP_ERR_NOT_FINISHED, esp_amp_queue_pair_deinit(&queues));
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_STATE, esp_amp_queue_pair_init(&queues, &queue_config));
    xTaskNotifyGive(holder);
    TEST_ASSERT_EQUAL_UINT(1, ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(2000)));
    TEST_ESP_OK(esp_amp_rpmsg_deinit(&sample_link));
    TEST_ESP_OK(esp_amp_queue_pair_deinit(&queues));
}

static void create_endpoints(void)
{
    TEST_ASSERT(esp_amp_rpmsg_create_endpoint(&sample_link, PROBE_CONTROL_EPT, receive_sample, NULL, &control_endpoint));
    for (size_t j = 0; j < sizeof(clients) / sizeof(clients[0]); j++) {
        TEST_ASSERT(esp_amp_rpmsg_create_endpoint(&sample_link, clients[j].address, receive_reply,
                                                  &clients[j], &clients[j].endpoint));
    }
}

/* The peer publishes the tag only after putting this reply in the RX ring. */
void clients_queue_echo(probe_state_t *state, unsigned tag)
{
    probe_message_t message = {PROBE_ECHO, tag, 1};
    TEST_ESP_OK(esp_amp_rpmsg_send(&sample_link, &control_endpoint, PROBE_SUBCORE_EPT, &message, sizeof(message)));
    int64_t deadline = esp_timer_get_time() + 2000000;
    while (atomic_load(&state->queued) != tag) {
        TEST_ASSERT(esp_timer_get_time() < deadline);
        vTaskDelay(1);
    }
}

void clients_check_fresh_queue(probe_state_t *state)
{
    unsigned delivered = atomic_load(&control_count);
    TEST_ASSERT_EQUAL_INT(-1, esp_amp_rpmsg_poll(&sample_link));
    clients_queue_echo(state, 11);
    TEST_ASSERT_TRUE(wait_control(PROBE_ECHO, 11, 1, 2000));
    TEST_ASSERT_EQUAL_UINT(delivered + 1, atomic_load(&control_count));
}

void clients_check_local_rebuild(probe_state_t *state)
{
    unsigned delivered = atomic_load(&control_count);
    clients_queue_echo(state, 10);
    delete_endpoints();
    TEST_ESP_OK(esp_amp_rpmsg_deinit(&sample_link));
    TEST_ESP_OK(esp_amp_rpmsg_init(&sample_link, &queues));
    create_endpoints();
    irq_rx = true;
    TEST_ESP_OK(esp_amp_rpmsg_intr_enable(&sample_link));
    TEST_ASSERT_TRUE(wait_control(PROBE_ECHO, 10, 1, 2000));
    clients_queue_echo(state, 11);
    TEST_ASSERT_TRUE(wait_control(PROBE_ECHO, 11, 1, 2000));
    TEST_ASSERT_EQUAL_UINT(delivered + 2, atomic_load(&control_count));
}

void clients_open(bool interrupt_rx)
{
    irq_rx = interrupt_rx;
    TEST_ESP_OK(esp_amp_queue_pair_init(&queues, &queue_config));
    TEST_ESP_OK(esp_amp_rpmsg_init(&sample_link, &queues));
    if (irq_rx) {
        TEST_ESP_OK(esp_amp_rpmsg_intr_enable(&sample_link));
    }
    create_endpoints();
    if (irq_rx) {
        TEST_ESP_OK(esp_amp_queue_pair_init(&other_queues, &other_config));
        TEST_ESP_OK(esp_amp_rpmsg_init(&other_device, &other_queues));
        TEST_ESP_OK(esp_amp_rpmsg_intr_enable(&other_device));
    }
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_STATE, esp_amp_rpmsg_deinit(&sample_link));
}

void clients_expect_peer_busy(void)
{
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_STATE, esp_amp_queue_pair_init(&queues, &queue_config));
}

void clients_expect_down(void)
{
    TEST_ASSERT_EQUAL_INT(ESP_AMP_ERR_LINK_DOWN, esp_amp_rpmsg_poll(&sample_link));
}

void clients_close(void)
{
    esp_amp_queue_pair_close(&queues);
    clients_expect_down();
}

void clients_check_rings(const esp_amp_queue_conf_t *tx, const esp_amp_queue_conf_t *rx)
{
    TEST_ASSERT(sample_link.pair->tx.desc == tx->queue_desc);
    TEST_ASSERT(sample_link.pair->rx.desc == rx->queue_desc);
}

void clients_attach(probe_state_t *state)
{
    int64_t attach_deadline = esp_timer_get_time() + 2000000;
    while (!atomic_load(&state->attach_pending)) {
        TEST_ASSERT(esp_timer_get_time() < attach_deadline);
        vTaskDelay(1);
    }
    TEST_ASSERT_EQUAL_INT(ESP_AMP_ERR_LINK_DOWN, esp_amp_rpmsg_poll(&sample_link));
    uint32_t signals;
    TEST_ASSERT(xTaskNotifyWait(0, UINT32_MAX, &signals, pdMS_TO_TICKS(20)) == pdFALSE);
    atomic_store(&state->attach_pending, 0);
    wait_lifecycle_signal(APP_LINK_READY);
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_STATE, esp_amp_rpmsg_deinit(&sample_link));
    if (irq_rx) {
        /* Both devices use the same RX ISR. The active device must keep receiving replies. */
        esp_amp_queue_pair_close(&other_queues);
        TEST_ESP_OK(esp_amp_rpmsg_deinit(&other_device));
        TEST_ESP_OK(esp_amp_queue_pair_deinit(&other_queues));
        TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_STATE, esp_amp_queue_pair_init(&other_queues, &other_config));
    }
}

bool clients_request(unsigned round, unsigned image, unsigned timeout_ms)
{
    if (!wait_control(PROBE_READY, round, image, timeout_ms)) {
        return false;
    }
    client_t *owners[] = {&sample, &calibration};
    for (size_t j = 0; j < sizeof(owners) / sizeof(owners[0]); j++) {
        client_t *client = owners[j];
        client->request = (probe_message_t) {
            PROBE_PING, round, image
        };
        xTaskNotifyGive(client->task);
        /* Each request gets one reply. A single task polls the RX ring. */
        uint32_t signals;
        int64_t deadline = esp_timer_get_time() + 2000000;
        while (xTaskNotifyWait(0, UINT32_MAX, &signals, 0) != pdTRUE) {
            TEST_ASSERT(esp_timer_get_time() < deadline);
            if (irq_rx || esp_amp_rpmsg_poll(&sample_link) != 0) {
                vTaskDelay(1);
            }
        }
        TEST_ASSERT_EQUAL_UINT(client->done_bit, signals);
        TEST_ASSERT_FALSE(atomic_load(&receive_error));
    }
    return true;
}

void clients_defer(probe_state_t *state, unsigned round, unsigned image)
{
    client_t *owners[] = {&sample, &calibration};
    for (size_t j = 0; j < sizeof(owners) / sizeof(owners[0]); j++) {
        client_t *client = owners[j];
        client->request = (probe_message_t) {
            PROBE_DEFER_REPLY, round, image
        };
        xTaskNotifyGive(client->task);
        int64_t deadline = esp_timer_get_time() + 1000000;
        while ((atomic_load(&state->request_pending) & client->endpoint_mask) != client->endpoint_mask) {
            TEST_ASSERT(esp_timer_get_time() < deadline);
            vTaskDelay(1);
        }
        TEST_ASSERT(eTaskGetState(client->task) == eBlocked);
    }
}

void clients_wake(void)
{
    esp_amp_queue_pair_close(&queues);
    xTaskNotify(sample.task, APP_LINK_DOWN, eSetBits);
    xTaskNotify(calibration.task, APP_LINK_DOWN, eSetBits);
    wait_lifecycle_signal(APP_SAMPLE_DONE | APP_CALIBRATION_DONE);
}

void clients_queue_old_request(unsigned round, unsigned image)
{
    probe_message_t request = {PROBE_OLD, round, image};
    TEST_ASSERT(esp_amp_rpmsg_send(&sample_link, &control_endpoint, PROBE_SUBCORE_EPT, &request, sizeof(request)) ==
                (irq_rx ? ESP_AMP_ERR_LINK_DOWN : ESP_OK));
}
#endif
