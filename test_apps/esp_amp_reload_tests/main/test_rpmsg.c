/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */

#include <string.h>
#include "unity.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "reload_test.h"
#include "clients.h"

typedef struct {
    esp_amp_rpmsg_dev_t *dev;
    TaskHandle_t receiver;
} irq_receiver_t;

static int receive_one_byte(void *data, uint16_t len, uint16_t src, void *arg)
{
    irq_receiver_t *ctx = arg;
    uint32_t value = len == 1 ? *(uint8_t *)data : 0;
    esp_amp_rpmsg_release_rx_buffer(ctx->dev, data);
    BaseType_t woken = pdFALSE;
    xTaskNotifyFromISR(ctx->receiver, value, eSetValueWithOverwrite, &woken);
    return woken == pdTRUE;
}

static int idle_listener(void *arg)
{
    (void)arg;
    return 0;
}

TEST_CASE("enabling RPMsg RX returns NOT_FINISHED until an interrupt slot is free", "[rpmsg][sw_intr]")
{
    esp_amp_queue_pair_t pair = {0};
    esp_amp_rpmsg_dev_t dev = {0};
    const esp_amp_queue_pair_config_t config = {
        .main_to_sub_id = PROBE_ECHO_MAIN_TO_SUB_ID, .sub_to_main_id = PROBE_ECHO_SUB_TO_MAIN_ID,
        .queue_len = 2, .item_size = 32, .intr_id = SW_INTR_ID_0,
    };
    TEST_ESP_OK(esp_amp_init());
    TEST_ESP_OK(esp_amp_queue_pair_init(&pair, &config));
    TEST_ESP_OK(esp_amp_rpmsg_init(&dev, &pair));
    esp_amp_sw_intr_handle_t handles[CONFIG_ESP_AMP_SW_INTR_HANDLER_TABLE_LEN];
    size_t count = 0;
    while (count < CONFIG_ESP_AMP_SW_INTR_HANDLER_TABLE_LEN &&
            esp_amp_sw_intr_add_handler(SW_INTR_ID_0, idle_listener, NULL, &handles[count]) == ESP_OK) {
        ++count;
    }
    TEST_ASSERT_TRUE(count > 0);
    TEST_ASSERT_EQUAL_INT(ESP_ERR_NOT_FINISHED, esp_amp_rpmsg_intr_enable(&dev));
    esp_amp_sw_intr_delete_handler(handles[--count]);
    TEST_ESP_OK(esp_amp_rpmsg_intr_enable(&dev));
    while (count) {
        esp_amp_sw_intr_delete_handler(handles[--count]);
    }
    TEST_ESP_OK(esp_amp_rpmsg_deinit(&dev));
}

TEST_CASE("enabling RPMsg RX interrupts delivers a packet queued while detached", "[rpmsg]")
{
    esp_amp_queue_pair_t pair = {0};
    esp_amp_rpmsg_dev_t dev = {0};
    const esp_amp_queue_pair_config_t cfg = {
        .main_to_sub_id = PROBE_ECHO_MAIN_TO_SUB_ID, .sub_to_main_id = PROBE_ECHO_SUB_TO_MAIN_ID,
        .queue_len = 2, .item_size = 32, .intr_id = SW_INTR_ID_0,
    };
    TEST_ESP_OK(esp_amp_init());
    TEST_ESP_OK(esp_amp_queue_pair_init(&pair, &cfg));
    TEST_ESP_OK(esp_amp_rpmsg_init(&dev, &pair));
    TEST_ESP_OK(esp_amp_rpmsg_deinit(&dev));

    /* Drive the peer TX ring locally so no later peer interrupt can wake the receiver. */
    esp_amp_queue_t peer_tx;
    esp_amp_queue_conf_t *ring = esp_amp_sys_info_get(cfg.sub_to_main_id, NULL, SYS_INFO_CAP_HP);
    TEST_ASSERT_NOT_NULL(ring);
    TEST_ESP_OK(esp_amp_queue_create(&peer_tx, ring, NULL, NULL, true));
    void *buffer;
    uint16_t size = sizeof(esp_amp_rpmsg_head_t) + 1;
    TEST_ESP_OK(esp_amp_queue_alloc_try(&peer_tx, &buffer, size));
    esp_amp_rpmsg_t *msg = buffer;
    msg->msg_head = (esp_amp_rpmsg_head_t) {
        .src_addr = PROBE_SUBCORE_EPT, .dst_addr = PROBE_SAMPLE_EPT, .data_len = 1
    };
    msg->msg_data[0] = 42;
    TEST_ESP_OK(esp_amp_queue_send_try(&peer_tx, buffer, size));

    TEST_ESP_OK(esp_amp_rpmsg_init(&dev, &pair));
    esp_amp_rpmsg_ept_t endpoint;
    irq_receiver_t ctx = {.dev = &dev, .receiver = xTaskGetCurrentTaskHandle()};
    TEST_ASSERT_NOT_NULL(esp_amp_rpmsg_create_endpoint(&dev, PROBE_SAMPLE_EPT, receive_one_byte, &ctx, &endpoint));
    TEST_ESP_OK(esp_amp_rpmsg_intr_enable(&dev));
    uint32_t value;
    TEST_ASSERT_EQUAL(pdTRUE, xTaskNotifyWait(0, UINT32_MAX, &value, pdMS_TO_TICKS(1000)));
    TEST_ASSERT_EQUAL_UINT32(42, value);
    TEST_ASSERT_EQUAL_PTR(&endpoint, esp_amp_rpmsg_delete_endpoint(&dev, PROBE_SAMPLE_EPT));
    TEST_ESP_OK(esp_amp_rpmsg_deinit(&dev));
}

TEST_CASE("an unpublished RPMsg TX buffer can be released while a one-shot device is open", "[rpmsg][queue]")
{
    esp_amp_queue_pair_t pair = {0};
    esp_amp_rpmsg_dev_t dev = {0};
    const esp_amp_queue_pair_config_t cfg = {
        .main_to_sub_id = PROBE_ECHO_MAIN_TO_SUB_ID, .sub_to_main_id = PROBE_ECHO_SUB_TO_MAIN_ID,
        .queue_len = 2, .item_size = 32, .intr_id = SW_INTR_ID_0,
    };
    TEST_ESP_OK(esp_amp_init());
    TEST_ESP_OK(esp_amp_queue_pair_init(&pair, &cfg));
    TEST_ESP_OK(esp_amp_rpmsg_init(&dev, &pair));

    void *first, *second, *reclaimed;
    TEST_ESP_OK(esp_amp_rpmsg_alloc_tx_buffer(&dev, 4, &first));
    TEST_ESP_OK(esp_amp_rpmsg_alloc_tx_buffer(&dev, 4, &second));
    TEST_ASSERT_EQUAL_INT(ESP_ERR_NOT_FOUND, esp_amp_rpmsg_alloc_tx_buffer(&dev, 4, &reclaimed));
    TEST_ESP_OK(esp_amp_rpmsg_release_tx_buffer(&dev, first));
    TEST_ESP_OK(esp_amp_rpmsg_alloc_tx_buffer(&dev, 4, &reclaimed));
    TEST_ASSERT_EQUAL_PTR(first, reclaimed);
    TEST_ESP_OK(esp_amp_rpmsg_release_tx_buffer(&dev, second));
    TEST_ESP_OK(esp_amp_rpmsg_release_tx_buffer(&dev, reclaimed));
    TEST_ESP_OK(esp_amp_rpmsg_deinit(&dev));
}

TEST_CASE("detached or NULL RPMsg operations fail safely without dereferencing a pair", "[rpmsg]")
{
    esp_amp_rpmsg_dev_t detached = {0};
    esp_amp_rpmsg_ept_t endpoint = {.addr = PROBE_SAMPLE_EPT};
    uint8_t byte = 7;

    TEST_ASSERT_EQUAL_INT(-1, esp_amp_rpmsg_poll(NULL));
    TEST_ASSERT_EQUAL_INT(-1, esp_amp_rpmsg_poll(&detached));
    TEST_ASSERT_EQUAL_UINT16(0, esp_amp_rpmsg_get_max_size(NULL));
    TEST_ASSERT_EQUAL_UINT16(0, esp_amp_rpmsg_get_max_size(&detached));
    TEST_ASSERT_EQUAL_INT(ESP_FAIL, esp_amp_rpmsg_send(NULL, &endpoint, PROBE_SUBCORE_EPT, &byte, sizeof(byte)));
    TEST_ASSERT_EQUAL_INT(ESP_FAIL, esp_amp_rpmsg_send(&detached, NULL, PROBE_SUBCORE_EPT, &byte, sizeof(byte)));
    TEST_ASSERT_EQUAL_INT(ESP_FAIL, esp_amp_rpmsg_send(&detached, &endpoint, PROBE_SUBCORE_EPT, &byte, sizeof(byte)));
    TEST_ASSERT_EQUAL_INT(ESP_FAIL, esp_amp_rpmsg_send_nocopy(NULL, &endpoint, PROBE_SUBCORE_EPT, &byte, sizeof(byte)));
    TEST_ASSERT_EQUAL_INT(ESP_FAIL, esp_amp_rpmsg_send_nocopy(&detached, NULL, PROBE_SUBCORE_EPT, &byte, sizeof(byte)));
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_STATE, esp_amp_rpmsg_send_nocopy(&detached, &endpoint, PROBE_SUBCORE_EPT, &byte, sizeof(byte)));
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_STATE, esp_amp_rpmsg_release_tx_buffer(&detached, &byte));
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_STATE, esp_amp_rpmsg_release_rx_buffer(&detached, &byte));
    TEST_ASSERT_NULL(esp_amp_rpmsg_search_endpoint(NULL, PROBE_SAMPLE_EPT));
    TEST_ASSERT_NULL(esp_amp_rpmsg_create_endpoint(NULL, PROBE_SAMPLE_EPT, NULL, NULL, &endpoint));
    TEST_ASSERT_NULL(esp_amp_rpmsg_delete_endpoint(NULL, PROBE_SAMPLE_EPT));
    TEST_ASSERT_NULL(esp_amp_rpmsg_rebind_endpoint(NULL, PROBE_SAMPLE_EPT, NULL, NULL));
}

#if CONFIG_ESP_AMP_SUBCORE_RELOAD
typedef struct {
    esp_amp_rpmsg_dev_t *dev;
    unsigned calls;
    uint8_t last_byte;
} outer_rx_probe_t;

static int record_outer_rx(void *data, uint16_t len, uint16_t src, void *arg)
{
    (void)src;
    outer_rx_probe_t *probe = arg;
    probe->calls++;
    if (len >= 1) {
        probe->last_byte = *(uint8_t *)data;
    }
    TEST_ESP_OK(esp_amp_rpmsg_release_rx_buffer(probe->dev, data));
    return 0;
}

TEST_CASE("RPMsg drops frames with invalid outer lengths and delivers the next valid packet", "[rpmsg]")
{
    esp_amp_queue_pair_t pair = {0};
    esp_amp_rpmsg_dev_t dev = {0};
    esp_amp_rpmsg_ept_t ept = {0};
    const esp_amp_queue_pair_config_t cfg = {
        .reloadable = true,
        .main_to_sub_id = PROBE_ECHO_MAIN_TO_SUB_ID, .sub_to_main_id = PROBE_ECHO_SUB_TO_MAIN_ID,
        .queue_len = 2, .item_size = 32, .intr_id = SW_INTR_ID_0,
    };
    TEST_ESP_OK(esp_amp_init());
    TEST_ESP_OK(esp_amp_stop_subcore());
    TEST_ESP_OK(esp_amp_queue_pair_init(&pair, &cfg));
    TEST_ESP_OK(esp_amp_rpmsg_init(&dev, &pair));

    outer_rx_probe_t probe = {.dev = &dev};
    TEST_ASSERT_NOT_NULL(esp_amp_rpmsg_create_endpoint(&dev, PROBE_SAMPLE_EPT, record_outer_rx, &probe, &ept));

    esp_amp_queue_t peer_tx = {0};
    TEST_ESP_OK(esp_amp_queue_create(&peer_tx, pair.sub_to_main, NULL, NULL, true));
    esp_amp_queue_link_set_up(&pair.link, true);

    /* Fill both RX slots with malformed outer frames: truncated header targeting the live endpoint, then oversized data_len. */
    void *buf, *slot0, *slot1;
    const uint16_t short_hdr = sizeof(esp_amp_rpmsg_head_t) - 1;
    TEST_ESP_OK(esp_amp_queue_alloc_try(&peer_tx, &buf, sizeof(esp_amp_rpmsg_head_t)));
    esp_amp_rpmsg_t *msg = buf;
    msg->msg_head = (esp_amp_rpmsg_head_t) {
        .src_addr = PROBE_SUBCORE_EPT, .dst_addr = PROBE_SAMPLE_EPT, .data_len = 0,
    };
    TEST_ESP_OK(esp_amp_queue_send_try(&peer_tx, buf, short_hdr));

    const uint16_t over_hdr = sizeof(esp_amp_rpmsg_head_t) + 1;
    TEST_ESP_OK(esp_amp_queue_alloc_try(&peer_tx, &buf, over_hdr));
    msg = buf;
    msg->msg_head = (esp_amp_rpmsg_head_t) {
        .src_addr = PROBE_SUBCORE_EPT, .dst_addr = PROBE_SAMPLE_EPT, .data_len = 8,
    };
    msg->msg_data[0] = 0xee;
    TEST_ESP_OK(esp_amp_queue_send_try(&peer_tx, buf, over_hdr));
    TEST_ASSERT_EQUAL_INT(ESP_ERR_NOT_FOUND, esp_amp_queue_alloc_try(&peer_tx, &slot0, over_hdr));

    TEST_ESP_OK(esp_amp_rpmsg_poll(&dev));
    TEST_ESP_OK(esp_amp_rpmsg_poll(&dev));
    TEST_ASSERT_EQUAL_UINT(0, probe.calls);

    /* Both RX slots must already be reusable before deinit, and the next valid packet must arrive. */
    TEST_ESP_OK(esp_amp_queue_alloc_try(&peer_tx, &slot0, over_hdr));
    TEST_ESP_OK(esp_amp_queue_alloc_try(&peer_tx, &slot1, over_hdr));
    TEST_ESP_OK(esp_amp_queue_release_tx_buffer(&peer_tx, slot1));

    msg = slot0;
    msg->msg_head = (esp_amp_rpmsg_head_t) {
        .src_addr = PROBE_SUBCORE_EPT, .dst_addr = PROBE_SAMPLE_EPT, .data_len = 1,
    };
    msg->msg_data[0] = 0x5a;
    TEST_ESP_OK(esp_amp_queue_send_try(&peer_tx, slot0, over_hdr));
    TEST_ESP_OK(esp_amp_rpmsg_poll(&dev));
    TEST_ASSERT_EQUAL_UINT(1, probe.calls);
    TEST_ASSERT_EQUAL_UINT8(0x5a, probe.last_byte);

    TEST_ASSERT_EQUAL_PTR(&ept, esp_amp_rpmsg_delete_endpoint(&dev, PROBE_SAMPLE_EPT));
    TEST_ESP_OK(esp_amp_rpmsg_deinit(&dev));
    esp_amp_queue_pair_close(&pair);
    TEST_ESP_OK(esp_amp_queue_pair_deinit(&pair));
}
TEST_CASE("a one-shot RPMsg device can send before the subcore starts", "[rpmsg]")
{
    static esp_amp_queue_pair_t pair;
    static esp_amp_rpmsg_dev_t dev;
    TEST_ESP_OK(esp_amp_init());
    TEST_ESP_OK(esp_amp_stop_subcore());
    const esp_amp_queue_pair_config_t config = {
        .main_to_sub_id = PROBE_ECHO_MAIN_TO_SUB_ID, .sub_to_main_id = PROBE_ECHO_SUB_TO_MAIN_ID,
        .queue_len = 2, .item_size = 32, .intr_id = SW_INTR_ID_0,
    };
    TEST_ESP_OK(esp_amp_queue_pair_init(&pair, &config));
    TEST_ESP_OK(esp_amp_rpmsg_init(&dev, &pair));
    TEST_ASSERT_EQUAL_PTR(&pair, dev.pair);
    TEST_ESP_OK(esp_amp_rpmsg_intr_enable(&dev));
    TEST_ESP_OK(esp_amp_rpmsg_deinit(&dev));
    TEST_ESP_OK(esp_amp_rpmsg_init(&dev, &pair));

    esp_amp_rpmsg_ept_t endpoint = {.addr = PROBE_SAMPLE_EPT};
    uint8_t value = 42;
    TEST_ESP_OK(esp_amp_rpmsg_send(&dev, &endpoint, PROBE_SUBCORE_EPT, &value, sizeof(value)));
}

static void wait_for_probe(atomic_uint *value, unsigned expected)
{
    TickType_t start = xTaskGetTickCount();
    while (atomic_load(value) != expected) {
        TEST_ASSERT(xTaskGetTickCount() - start < pdMS_TO_TICKS(2000));
        vTaskDelay(1);
    }
}

static int notify_peer_attached(void *task)
{
    BaseType_t woken = pdFALSE;
    vTaskNotifyGiveFromISR(task, &woken);
    return woken == pdTRUE;
}

TEST_CASE("the subcore receives an RPMsg packet queued before boot when it enables RX interrupts", "[queue][rpmsg]")
{
    probe_state_t *state = setup_reload();
    state->withhold_service = true; /* No polling or service-ready traffic in this test. */
    esp_amp_queue_pair_t pair = {0};
    esp_amp_rpmsg_dev_t dev = {0};
    esp_amp_rpmsg_ept_t endpoint = {.addr = PROBE_CONTROL_EPT};
    const esp_amp_queue_pair_config_t config = {
        .reloadable = true, .queue_len = 2, .item_size = 32, .intr_id = SW_INTR_RESERVED_ID_RPMSG,
        .main_to_sub_id = SYS_INFO_RESERVED_ID_RPMSG_MAIN_TO_SUB, .sub_to_main_id = SYS_INFO_RESERVED_ID_RPMSG_SUB_TO_MAIN,
        .notify = true, .on_ready = notify_peer_attached, .ready_arg = xTaskGetCurrentTaskHandle(),
    };
    for (unsigned boot = 1; boot <= 2; ++boot) {
        TEST_ESP_OK(esp_amp_queue_pair_init(&pair, &config));
        TEST_ESP_OK(esp_amp_rpmsg_init(&dev, &pair));
        probe_message_t message = {.type = PROBE_ECHO, .round = boot, .image = boot};
        TEST_ESP_OK(esp_amp_rpmsg_send(&dev, &endpoint, PROBE_SUBCORE_EPT, &message, sizeof(message)));
        TEST_ASSERT_EQUAL_INT(ESP_AMP_ERR_LINK_DOWN, esp_amp_rpmsg_poll(&dev));
        TEST_ASSERT_EQUAL_UINT(0, ulTaskNotifyTake(pdTRUE, 0));

        /* Hold RX disabled through attachment. Enabling it must deliver the old kick's data without another send or poll. */
        state->one_shot_receiver = boot == 2;
        reset_boot_queue();
        start_component_probe(boot);
        wait_for_probe(&state->attach_pending, 1);
        atomic_store(&state->attach_pending, 0);
        TEST_ASSERT_EQUAL_UINT(1, ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(2000)));
        TEST_ASSERT_EQUAL_UINT(boot - 1, atomic_load(&state->queued));
        atomic_store(&state->command, PROBE_ENABLE_RX_IRQ);
        wait_for_probe(&state->queued, boot);
        TEST_ASSERT_EQUAL_UINT(0, ulTaskNotifyTake(pdTRUE, 0));
        esp_amp_queue_pair_close(&pair);
        TEST_ASSERT_EQUAL_INT(ESP_AMP_ERR_LINK_DOWN, esp_amp_rpmsg_send(&dev, &endpoint, PROBE_SUBCORE_EPT, &message, sizeof(message)));
        TEST_ESP_OK(esp_amp_stop_subcore());
        TEST_ESP_OK(esp_amp_rpmsg_deinit(&dev));
        TEST_ESP_OK(esp_amp_queue_pair_deinit(&pair));
    }
}

TEST_CASE("a late subcore attachment cannot reopen a closed RPMsg link", "[rpmsg]")
{
    probe_state_t *shared = setup_reload();
    clients_check_late_attach(shared, test_image_partition());
}

TEST_CASE("rebinding RPMsg on the same queue pair preserves a pending reply", "[rpmsg]")
{
    probe_state_t *state = setup_reload();
    state->round = 1;
    state->withhold_service = 0;
    clients_open(false);
    load_test_image(1, test_image_partition());
    TEST_ESP_OK(esp_amp_start_subcore());
    clients_attach(state);
    TEST_ASSERT_TRUE(clients_request(1, 1, 2000));
    clients_check_local_rebuild(state);
    clients_close();
    TEST_ESP_OK(esp_amp_stop_subcore());
    clients_detach();
}

TEST_CASE("a borrowed RPMsg TX buffer delays ring reuse but allows subcore stop", "[queue][rpmsg]")
{
    probe_state_t *state = setup_reload();
    for (unsigned round = 1; round <= 2; round++) {
        state->round = round;
        state->withhold_service = 0;
        reset_boot_queue();
        clients_open(false);
        load_test_image(1, test_image_partition());
        TEST_ESP_OK(esp_amp_start_subcore());
        clients_attach(state);
        TEST_ASSERT_TRUE(clients_request(round, 1, 2000));
        if (round == 1) {
            clients_check_held_tx();
        } else {
            clients_close();
            TEST_ESP_OK(esp_amp_stop_subcore());
            clients_detach();
        }
    }
}

static int close_before_publish(esp_amp_queue_t *tx, void *data, uint16_t len)
{
    esp_amp_queue_link_set_up(tx->link, false);
    return esp_amp_queue_send_try(tx, data, len);
}

static int notify_timeout(void *arg)
{
    return ESP_ERR_TIMEOUT;
}

static void open_local_rpmsg(esp_amp_queue_pair_t *pair, esp_amp_rpmsg_dev_t *dev)
{
    const esp_amp_queue_pair_config_t cfg = {
        .reloadable = true,
        .main_to_sub_id = PROBE_ECHO_MAIN_TO_SUB_ID, .sub_to_main_id = PROBE_ECHO_SUB_TO_MAIN_ID,
        .intr_id = SW_INTR_ID_0, .queue_len = 2, .item_size = 32,
    };
    TEST_ESP_OK(esp_amp_init());
    TEST_ESP_OK(esp_amp_stop_subcore());
    TEST_ESP_OK(esp_amp_queue_pair_init(pair, &cfg));
    TEST_ESP_OK(esp_amp_rpmsg_init(dev, pair));
    esp_amp_queue_link_set_up(&pair->link, true);
}

TEST_CASE("RPMsg TX allocation distinguishes a full ring from a closed link", "[rpmsg][queue]")
{
    esp_amp_queue_pair_t pair = {0};
    esp_amp_rpmsg_dev_t dev = {0};
    open_local_rpmsg(&pair, &dev);
    void *first, *second;
    TEST_ESP_OK(esp_amp_rpmsg_alloc_tx_buffer(&dev, 1, &first));
    TEST_ESP_OK(esp_amp_rpmsg_alloc_tx_buffer(&dev, 1, &second));
    void *payload = first;
    TEST_ASSERT_EQUAL_INT(ESP_ERR_NOT_FOUND, esp_amp_rpmsg_alloc_tx_buffer(&dev, 1, &payload));
    TEST_ASSERT_NULL(payload);
    esp_amp_queue_pair_close(&pair);
    payload = first;
    TEST_ASSERT_EQUAL_INT(ESP_AMP_ERR_LINK_DOWN, esp_amp_rpmsg_alloc_tx_buffer(&dev, 1, &payload));
    TEST_ASSERT_NULL(payload);
    TEST_ESP_OK(esp_amp_rpmsg_release_tx_buffer(&dev, first));
    TEST_ESP_OK(esp_amp_rpmsg_release_tx_buffer(&dev, second));
    TEST_ESP_OK(esp_amp_rpmsg_deinit(&dev));
    TEST_ESP_OK(esp_amp_queue_pair_deinit(&pair));
}

TEST_CASE("an unpublished RPMsg buffer stays with its sender after a rejected zero-copy send", "[rpmsg]")
{
    esp_amp_queue_pair_t pair = {0};
    esp_amp_rpmsg_dev_t dev = {0};
    open_local_rpmsg(&pair, &dev);
    esp_amp_rpmsg_ept_t endpoint = {.addr = PROBE_SAMPLE_EPT};
    void *payload;
    TEST_ESP_OK(esp_amp_rpmsg_alloc_tx_buffer(&dev, 1, &payload));
    TEST_ASSERT_EQUAL_INT(ESP_FAIL, esp_amp_rpmsg_send_nocopy(&dev, &endpoint, PROBE_SUBCORE_EPT, payload, 2));
    esp_amp_queue_pair_close(&pair);
    TEST_ASSERT_EQUAL_INT(ESP_AMP_ERR_LINK_DOWN, esp_amp_rpmsg_send_nocopy(&dev, &endpoint, PROBE_SUBCORE_EPT, payload, 1));
    TEST_ASSERT_EQUAL_INT(ESP_ERR_NOT_FINISHED, esp_amp_rpmsg_deinit(&dev));
    TEST_ESP_OK(esp_amp_rpmsg_release_tx_buffer(&dev, payload));
    TEST_ESP_OK(esp_amp_rpmsg_deinit(&dev));
    TEST_ESP_OK(esp_amp_queue_pair_deinit(&pair));
}

TEST_CASE("RPMsg copy-send releases its TX buffer when close prevents publication", "[rpmsg]")
{
    esp_amp_queue_pair_t pair = {0};
    esp_amp_rpmsg_dev_t dev = {0};
    open_local_rpmsg(&pair, &dev);
    esp_amp_rpmsg_ept_t endpoint = {.addr = PROBE_SAMPLE_EPT};
    uint8_t value = 42;
    dev.queue_ops.q_tx = close_before_publish;
    TEST_ASSERT_EQUAL_INT(ESP_AMP_ERR_LINK_DOWN, esp_amp_rpmsg_send(&dev, &endpoint, PROBE_SUBCORE_EPT, &value, sizeof(value)));
    TEST_ESP_OK(esp_amp_rpmsg_deinit(&dev));
    TEST_ESP_OK(esp_amp_queue_pair_deinit(&pair));
}

TEST_CASE("the peer can receive a published RPMsg packet after its notification fails", "[rpmsg]")
{
    esp_amp_queue_pair_t pair = {0};
    esp_amp_rpmsg_dev_t dev = {0};
    open_local_rpmsg(&pair, &dev);
    esp_amp_rpmsg_ept_t endpoint = {.addr = PROBE_SAMPLE_EPT};
    uint8_t value = 42;
    pair.tx.notify_fc = notify_timeout;
    TEST_ASSERT_EQUAL_INT(ESP_ERR_TIMEOUT, esp_amp_rpmsg_send(&dev, &endpoint, PROBE_SUBCORE_EPT, &value, sizeof(value)));
    esp_amp_queue_t peer_rx;
    TEST_ESP_OK(esp_amp_queue_create(&peer_rx, pair.main_to_sub, NULL, NULL, false));
    void *packet;
    uint16_t size;
    TEST_ESP_OK(esp_amp_queue_recv_try(&peer_rx, &packet, &size));
    esp_amp_rpmsg_t *msg = packet;
    TEST_ASSERT_EQUAL_UINT16(sizeof(value), msg->msg_head.data_len);
    TEST_ASSERT_EQUAL_UINT8(value, msg->msg_data[0]);
    TEST_ESP_OK(esp_amp_queue_free_try(&peer_rx, packet));
    esp_amp_queue_pair_close(&pair);
    TEST_ESP_OK(esp_amp_rpmsg_deinit(&dev));
    TEST_ESP_OK(esp_amp_queue_pair_deinit(&pair));
}
#endif
