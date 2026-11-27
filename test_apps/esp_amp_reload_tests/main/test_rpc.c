/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */

#include <string.h>
#include "esp_amp.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "reload_test.h"
#include "unity.h"

#if CONFIG_ESP_AMP_SUBCORE_RELOAD
static int pair_ready(void *owner)
{
    BaseType_t woken = pdFALSE;
    vTaskNotifyGiveFromISR(owner, &woken);
    return woken == pdTRUE;
}

static void count_reply(esp_amp_rpc_client_t client, esp_amp_rpc_cmd_t *cmd, void *arg)
{
    (*(unsigned *)arg)++;
}

static void wait_for_count(atomic_uint *counter, unsigned count)
{
    int64_t deadline = esp_timer_get_time() + 2000000;
    while (atomic_load(counter) != count) {
        TEST_ASSERT(esp_timer_get_time() < deadline);
        vTaskDelay(1);
    }
}

typedef struct {
    esp_amp_queue_pair_t pair;
    esp_amp_rpmsg_dev_t dev;
    _Alignas(esp_amp_rpc_client_inst_t) esp_amp_rpc_client_stg_t storage;
} rpc_fixture_t;

static esp_amp_rpc_client_t open_client(rpc_fixture_t *f)
{
    esp_amp_rpc_client_cfg_t cfg = {
        .rpmsg_dev = &f->dev, .client_id = PROBE_RPC_CLIENT, .server_id = PROBE_RPC_SERVER, .stg = &f->storage,
    };
    esp_amp_rpc_client_t client = esp_amp_rpc_client_init(&cfg);
    TEST_ASSERT_NOT_NULL(client);
    return client;
}

static esp_amp_rpc_client_t start_server(rpc_fixture_t *f, probe_state_t *state, unsigned image, bool hold_reply)
{
    atomic_init(&state->queued, 0);
    atomic_init(&state->request_pending, 0);
    state->withhold_service = hold_reply;
    const esp_amp_queue_pair_config_t config = {
        .reloadable = true,
        .main_to_sub_id = PROBE_ECHO_MAIN_TO_SUB_ID, .sub_to_main_id = PROBE_ECHO_SUB_TO_MAIN_ID,
        .intr_id = SW_INTR_ID_0, .queue_len = 4, .item_size = 32,
        .on_ready = pair_ready, .ready_arg = xTaskGetCurrentTaskHandle(),
    };
    TEST_ESP_OK(esp_amp_queue_pair_init(&f->pair, &config));
    TEST_ESP_OK(esp_amp_rpmsg_init(&f->dev, &f->pair));
    esp_amp_rpc_client_t client = open_client(f);
    start_component_probe(image);
    atomic_store(&state->command, PROBE_SERVE_RPC);
    TEST_ASSERT_EQUAL_UINT(1, ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(2000)));
    return client;
}

static void init_local_transport(esp_amp_queue_pair_t *pair, esp_amp_rpmsg_dev_t *dev)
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
}

/* Leave the peer stopped so it cannot consume a request or complete a pending call. */
static esp_amp_rpc_client_t open_client_without_peer(rpc_fixture_t *f)
{
    init_local_transport(&f->pair, &f->dev);
    return open_client(f);
}

static void close_local_client(rpc_fixture_t *f, esp_amp_rpc_client_t client)
{
    esp_amp_rpc_client_deinit(client);
    TEST_ESP_OK(esp_amp_rpmsg_deinit(&f->dev));
    esp_amp_queue_pair_close(&f->pair);
    TEST_ESP_OK(esp_amp_queue_pair_deinit(&f->pair));
}

TEST_CASE("RPC returns BUSY while the same client has a pending call", "[rpc]")
{
    rpc_fixture_t f = {0};
    esp_amp_rpc_client_t client = open_client_without_peer(&f);
    uint8_t reply;
    esp_amp_rpc_cmd_t first = {.cmd_id = PROBE_RPC_ECHO, .resp_data = &reply, .resp_len = 1};
    esp_amp_rpc_cmd_t second = first;
    TEST_ASSERT_EQUAL_INT(ESP_AMP_RPC_OK, esp_amp_rpc_client_execute_cmd(client, &first));
    TEST_ASSERT_EQUAL_INT(ESP_AMP_RPC_ERR_BUSY, esp_amp_rpc_client_execute_cmd(client, &second));
    TEST_ASSERT_EQUAL_INT(ESP_AMP_RPC_ERR_NOT_FOUND, esp_amp_rpc_client_abort_cmd(client, &second));
    TEST_ASSERT_EQUAL_INT(ESP_AMP_RPC_OK, esp_amp_rpc_client_abort_cmd(client, &first));
    close_local_client(&f, client);
}

TEST_CASE("RPC returns NO_MEM without a pending call when the TX ring is full", "[rpc][queue]")
{
    rpc_fixture_t f = {0};
    esp_amp_rpc_client_t client = open_client_without_peer(&f);
    esp_amp_rpc_cmd_t one_way = {.cmd_id = PROBE_RPC_ECHO};
    for (unsigned i = 0; i < f.pair.tx.size; i++) {
        TEST_ASSERT_EQUAL_INT(ESP_AMP_RPC_OK, esp_amp_rpc_client_execute_cmd(client, &one_way));
    }
    uint8_t reply;
    esp_amp_rpc_cmd_t cmd = {.cmd_id = PROBE_RPC_ECHO, .resp_data = &reply, .resp_len = 1};
    TEST_ASSERT_EQUAL_INT(ESP_AMP_RPC_ERR_NO_MEM, esp_amp_rpc_client_execute_cmd(client, &cmd));
    TEST_ASSERT_EQUAL_INT(ESP_AMP_RPC_ERR_NOT_FOUND, esp_amp_rpc_client_abort_cmd(client, &cmd));
    close_local_client(&f, client);
}

TEST_CASE("RPC returns LINK_DOWN without a pending call when the queue pair is closed", "[rpc][queue]")
{
    rpc_fixture_t f = {0};
    esp_amp_rpc_client_t client = open_client_without_peer(&f);
    uint8_t reply;
    esp_amp_rpc_cmd_t cmd = {.cmd_id = PROBE_RPC_ECHO, .resp_data = &reply, .resp_len = 1};
    esp_amp_queue_pair_close(&f.pair);
    TEST_ASSERT_EQUAL_INT(ESP_AMP_RPC_ERR_LINK_DOWN, esp_amp_rpc_client_execute_cmd(client, &cmd));
    TEST_ASSERT_EQUAL_INT(ESP_AMP_RPC_ERR_NOT_FOUND, esp_amp_rpc_client_abort_cmd(client, &cmd));
    close_local_client(&f, client);
}

TEST_CASE("draining the old reply before reopening an RPC client prevents a false completion", "[rpc][rpmsg]")
{
    probe_state_t *state = setup_component_probe();
    rpc_fixture_t f = {0};
    esp_amp_rpc_client_t client = start_server(&f, state, 1, false);
    unsigned old_calls = 0, new_calls = 0;
    uint8_t old_request = 17, old_response = 0, new_request = 42, new_response = 0;
    esp_amp_rpc_cmd_t old = {
        .cmd_id = PROBE_RPC_ECHO, .req_data = &old_request, .req_len = 1, .resp_data = &old_response, .resp_len = 1,
        .cb = count_reply, .cb_arg = &old_calls,
    };
    TEST_ASSERT_EQUAL_INT(ESP_AMP_RPC_OK, esp_amp_rpc_client_execute_cmd(client, &old));
    wait_for_count(&state->queued, 1);
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_STATE, esp_amp_rpmsg_deinit(&f.dev));
    TEST_ASSERT_EQUAL_INT(ESP_AMP_RPC_OK, esp_amp_rpc_client_abort_cmd(client, &old));
    esp_amp_rpc_client_deinit(client);
    TEST_ESP_OK(esp_amp_rpmsg_deinit(&f.dev));
    TEST_ESP_OK(esp_amp_rpmsg_init(&f.dev, &f.pair));

    /* The old reply is already in the preserved ring. Drain it before reusing the endpoint and request ID. */
    TEST_ESP_OK(esp_amp_rpmsg_poll(&f.dev));
    TEST_ASSERT_EQUAL_INT(-1, esp_amp_rpmsg_poll(&f.dev));
    client = open_client(&f);
    esp_amp_rpc_cmd_t fresh = {
        .cmd_id = PROBE_RPC_ECHO, .req_data = &new_request, .req_len = 1, .resp_data = &new_response, .resp_len = 1,
        .cb = count_reply, .cb_arg = &new_calls,
    };
    TEST_ASSERT_EQUAL_INT(ESP_AMP_RPC_OK, esp_amp_rpc_client_execute_cmd(client, &fresh));
    wait_for_count(&state->queued, 2);
    TEST_ESP_OK(esp_amp_rpmsg_poll(&f.dev));
    TEST_ASSERT_EQUAL_UINT(0, old_calls);
    TEST_ASSERT_EQUAL_UINT8(0, old_response);
    TEST_ASSERT_EQUAL_UINT(1, new_calls);
    TEST_ASSERT_EQUAL_UINT(ESP_AMP_RPC_STATUS_OK, fresh.status);
    TEST_ASSERT_EQUAL_UINT8(new_request, new_response);
    esp_amp_rpc_client_deinit(client);
    esp_amp_queue_pair_close(&f.pair);
    TEST_ESP_OK(esp_amp_stop_subcore());
    TEST_ESP_OK(esp_amp_rpmsg_deinit(&f.dev));
    TEST_ESP_OK(esp_amp_queue_pair_deinit(&f.pair));
}

TEST_CASE("after subcore replacement only the new RPC call receives a reply", "[rpc][queue]")
{
    probe_state_t *state = setup_component_probe();
    rpc_fixture_t f = {0};
    esp_amp_rpc_client_t client = start_server(&f, state, 1, true);
    unsigned old_calls = 0, fresh_calls = 0;
    uint8_t first = 17, second = 42, old_response = 0, fresh_response = 0;
    esp_amp_rpc_cmd_t old = {
        .cmd_id = PROBE_RPC_ECHO, .req_data = &first, .req_len = 1, .resp_data = &old_response, .resp_len = 1,
        .cb = count_reply, .cb_arg = &old_calls,
    };
    esp_amp_rpc_cmd_t fresh = {
        .cmd_id = PROBE_RPC_ECHO, .req_data = &second, .req_len = 1, .resp_data = &fresh_response, .resp_len = 1,
        .cb = count_reply, .cb_arg = &fresh_calls,
    };
    TEST_ASSERT_EQUAL_INT(ESP_AMP_RPC_OK, esp_amp_rpc_client_execute_cmd(client, &old));
    wait_for_count(&state->request_pending, 1);
    TEST_ASSERT_EQUAL_INT(ESP_AMP_RPC_OK, esp_amp_rpc_client_abort_cmd(client, &old));
    TEST_ASSERT_EQUAL_UINT(0, atomic_load(&state->queued));
    esp_amp_queue_pair_close(&f.pair);
    TEST_ESP_OK(esp_amp_stop_subcore());
    esp_amp_rpc_client_deinit(client);
    TEST_ESP_OK(esp_amp_rpmsg_deinit(&f.dev));
    TEST_ESP_OK(esp_amp_queue_pair_deinit(&f.pair));

    /* Both instances start with the same endpoint addresses and first request ID. */
    client = start_server(&f, state, 2, false);
    TEST_ASSERT_EQUAL_INT(ESP_AMP_RPC_OK, esp_amp_rpc_client_execute_cmd(client, &fresh));
    wait_for_count(&state->queued, 1);
    TEST_ESP_OK(esp_amp_rpmsg_poll(&f.dev));
    TEST_ASSERT_EQUAL_INT(ESP_AMP_RPC_ERR_NOT_FOUND, esp_amp_rpc_client_abort_cmd(client, &fresh));
    TEST_ASSERT_EQUAL_UINT(0, old_calls);
    TEST_ASSERT_EQUAL_UINT8(0, old_response);
    TEST_ASSERT_EQUAL_UINT(1, fresh_calls);
    TEST_ASSERT_EQUAL_UINT8(second, fresh_response);
    TEST_ASSERT_EQUAL_UINT(ESP_AMP_RPC_STATUS_OK, fresh.status);
    esp_amp_queue_pair_close(&f.pair);
    TEST_ESP_OK(esp_amp_stop_subcore());
    esp_amp_rpc_client_deinit(client);
    TEST_ESP_OK(esp_amp_rpmsg_deinit(&f.dev));
    TEST_ESP_OK(esp_amp_queue_pair_deinit(&f.pair));
}

static int notify_not_found(void *arg)
{
    return ESP_ERR_NOT_FOUND;
}

TEST_CASE("a late reply after RPC notification failure cannot complete the next call", "[rpc]")
{
    probe_state_t *state = setup_component_probe();
    rpc_fixture_t f = {0};
    esp_amp_rpc_client_t client = start_server(&f, state, 1, false);
    uint8_t request = 17, response = 0;
    unsigned calls = 0;
    esp_amp_rpc_cmd_t cmd = {
        .cmd_id = PROBE_RPC_ECHO, .req_data = &request, .req_len = 1, .resp_data = &response, .resp_len = 1,
        .cb = count_reply, .cb_arg = &calls,
    };
    f.pair.tx.notify_fc = notify_not_found;
    TEST_ASSERT_EQUAL_INT(ESP_AMP_RPC_FAIL, esp_amp_rpc_client_execute_cmd(client, &cmd));
    wait_for_count(&state->queued, 1);
    TEST_ASSERT_EQUAL_INT(ESP_AMP_RPC_ERR_NOT_FOUND, esp_amp_rpc_client_abort_cmd(client, &cmd));

    /* The peer polls both requests. Only the second echo may complete the new call. */
    f.pair.tx.notify_fc = NULL;
    request = 42;
    TEST_ASSERT_EQUAL_INT(ESP_AMP_RPC_OK, esp_amp_rpc_client_execute_cmd(client, &cmd));
    wait_for_count(&state->queued, 2);
    TEST_ESP_OK(esp_amp_rpmsg_poll(&f.dev));
    TEST_ASSERT_EQUAL_UINT(0, calls);
    TEST_ESP_OK(esp_amp_rpmsg_poll(&f.dev));
    TEST_ASSERT_EQUAL_UINT(1, calls);
    TEST_ASSERT_EQUAL_UINT8(request, response);

    esp_amp_rpc_client_deinit(client);
    esp_amp_queue_pair_close(&f.pair);
    TEST_ESP_OK(esp_amp_stop_subcore());
    TEST_ESP_OK(esp_amp_rpmsg_deinit(&f.dev));
    TEST_ESP_OK(esp_amp_queue_pair_deinit(&f.pair));
}

static int close_after_reservation(esp_amp_queue_t *tx, void **buffer, uint16_t size)
{
    int ret = esp_amp_queue_alloc_try(tx, buffer, size);
    if (ret == ESP_OK) {
        esp_amp_queue_link_set_up(tx->link, false);
    }
    return ret;
}

TEST_CASE("RPC returns its borrowed TX buffer when the queue closes before publication", "[rpc]")
{
    probe_state_t *state = setup_component_probe();
    rpc_fixture_t f = {0};
    esp_amp_rpc_client_t client = start_server(&f, state, 1, false);
    f.dev.queue_ops.q_tx_alloc = close_after_reservation;
    uint8_t response;
    esp_amp_rpc_cmd_t cmd = {.cmd_id = PROBE_RPC_ECHO, .resp_data = &response, .resp_len = 1};
    TEST_ASSERT_EQUAL_INT(ESP_AMP_RPC_ERR_LINK_DOWN, esp_amp_rpc_client_execute_cmd(client, &cmd));
    TEST_ASSERT_EQUAL_INT(ESP_AMP_RPC_ERR_NOT_FOUND, esp_amp_rpc_client_abort_cmd(client, &cmd));
    esp_amp_queue_pair_close(&f.pair);
    TEST_ESP_OK(esp_amp_stop_subcore());
    esp_amp_rpc_client_deinit(client);
    TEST_ESP_OK(esp_amp_rpmsg_deinit(&f.dev));
    TEST_ESP_OK(esp_amp_queue_pair_deinit(&f.pair));
}

/* Fault injection for FreeRTOS server creation and the first receive during queue drain. */
static bool fail_next_queue_create;
static esp_amp_rpmsg_dev_t *poll_during_drain;
static int late_poll_result;
int __real_esp_amp_env_queue_create(void **queue, uint32_t len, uint32_t size);
int __real_esp_amp_env_queue_recv(void *queue, void *data, uint32_t timeout);

int __wrap_esp_amp_env_queue_create(void **queue, uint32_t len, uint32_t size)
{
    if (fail_next_queue_create) {
        fail_next_queue_create = false;
        return -1;
    }
    return __real_esp_amp_env_queue_create(queue, len, size);
}

int __wrap_esp_amp_env_queue_recv(void *queue, void *data, uint32_t timeout)
{
    if (poll_during_drain) {
        late_poll_result = esp_amp_rpmsg_poll(poll_during_drain);
        poll_during_drain = NULL;
    }
    return __real_esp_amp_env_queue_recv(queue, data, timeout);
}

typedef struct {
    esp_amp_queue_pair_t pair;
    esp_amp_rpmsg_dev_t dev;
    _Alignas(esp_amp_rpc_server_inst_t) esp_amp_rpc_server_stg_t storage;
    esp_amp_rpc_service_t service;
    uint8_t request, response;
} local_server_t;

static esp_amp_rpc_server_t open_local_server(local_server_t *f)
{
    esp_amp_rpc_server_cfg_t cfg = {
        .stg = &f->storage, .rpmsg_dev = &f->dev, .server_id = PROBE_RPC_SERVER,
        .req_buf = &f->request, .req_buf_len = 1, .resp_buf = &f->response, .resp_buf_len = 1,
        .srv_tbl_stg = (uint8_t *) &f->service, .srv_tbl_len = 1,
    };
    return esp_amp_rpc_server_init(&cfg);
}

TEST_CASE("an RPC server can reuse its endpoint address after queue allocation fails", "[rpc]")
{
    local_server_t f = {0};
    init_local_transport(&f.pair, &f.dev);
    fail_next_queue_create = true;
    TEST_ASSERT_NULL(open_local_server(&f));
    TEST_ASSERT_NULL(esp_amp_rpmsg_search_endpoint(&f.dev, PROBE_RPC_SERVER));
    esp_amp_rpc_server_t server = open_local_server(&f);
    TEST_ASSERT_NOT_NULL(server);
    esp_amp_rpc_server_deinit(server);
    TEST_ESP_OK(esp_amp_rpmsg_deinit(&f.dev));
    esp_amp_queue_pair_close(&f.pair);
    TEST_ESP_OK(esp_amp_queue_pair_deinit(&f.pair));
}

TEST_CASE("deinitializing an RPC server returns both queued and newly arriving RX buffers", "[rpc][rpmsg]")
{
    local_server_t f = {0};
    init_local_transport(&f.pair, &f.dev);
    esp_amp_rpc_server_t server = open_local_server(&f);
    TEST_ASSERT_NOT_NULL(server);

    /* Drive the peer's TX ring locally to place two messages at precise points in teardown. */
    esp_amp_queue_t peer_tx;
    TEST_ESP_OK(esp_amp_queue_create(&peer_tx, f.pair.sub_to_main, NULL, NULL, true));
    esp_amp_queue_link_set_up(&f.pair.link, true);
    for (unsigned i = 0; i < 2; ++i) {
        void *buf;
        const uint16_t size = sizeof(esp_amp_rpmsg_head_t) + sizeof(esp_amp_rpc_pkt_t);
        TEST_ESP_OK(esp_amp_queue_alloc_try(&peer_tx, &buf, size));
        esp_amp_rpmsg_t *msg = buf;
        msg->msg_head = (esp_amp_rpmsg_head_t) {
            .src_addr = PROBE_RPC_CLIENT, .dst_addr = PROBE_RPC_SERVER, .data_len = sizeof(esp_amp_rpc_pkt_t),
        };
        memset(msg->msg_data, 0, sizeof(esp_amp_rpc_pkt_t));
        TEST_ESP_OK(esp_amp_queue_send_try(&peer_tx, buf, size));
    }
    TEST_ESP_OK(esp_amp_rpmsg_poll(&f.dev)); /* The RPC server queue now owns the first borrow. */
    late_poll_result = ESP_FAIL;
    poll_during_drain = &f.dev;
    esp_amp_rpc_server_deinit(server);
    TEST_ESP_OK(late_poll_result);
    TEST_ESP_OK(esp_amp_rpmsg_deinit(&f.dev)); /* Both borrows must be returned, including the late packet. */
    esp_amp_queue_pair_close(&f.pair);
    TEST_ESP_OK(esp_amp_queue_pair_deinit(&f.pair));
}

static unsigned malformed_handler_calls;

static void record_malformed_handler(esp_amp_rpc_cmd_t *cmd)
{
    malformed_handler_calls++;
    cmd->resp_data[0] = (uint8_t)(cmd->req_data[0] + 1);
    cmd->resp_len = 1;
    cmd->status = ESP_AMP_RPC_STATUS_OK;
}

TEST_CASE("an RPC server drops malformed request packets, returns RX slots and serves the next valid request", "[rpc]")
{
    local_server_t f = {0};
    init_local_transport(&f.pair, &f.dev);
    esp_amp_rpc_server_t server = open_local_server(&f);
    TEST_ASSERT_NOT_NULL(server);
    malformed_handler_calls = 0;
    TEST_ASSERT_EQUAL_INT(ESP_AMP_RPC_OK, esp_amp_rpc_server_add_service(server, PROBE_RPC_ECHO, record_malformed_handler));

    esp_amp_queue_t peer_tx = {0}, peer_rx = {0};
    TEST_ESP_OK(esp_amp_queue_create(&peer_tx, f.pair.sub_to_main, NULL, NULL, true));
    TEST_ESP_OK(esp_amp_queue_create(&peer_rx, f.pair.main_to_sub, NULL, NULL, false));
    esp_amp_queue_link_set_up(&f.pair.link, true);

    /* Packet 1: valid RPMsg frame, but payload shorter than esp_amp_rpc_pkt_t header. */
    void *buf, *slot0, *slot1;
    const uint16_t short_size = sizeof(esp_amp_rpmsg_head_t) + sizeof(esp_amp_rpc_pkt_t) - 1;
    TEST_ESP_OK(esp_amp_queue_alloc_try(&peer_tx, &buf, short_size));
    esp_amp_rpmsg_t *msg = buf;
    msg->msg_head = (esp_amp_rpmsg_head_t) {
        .src_addr = PROBE_RPC_CLIENT, .dst_addr = PROBE_RPC_SERVER, .data_len = sizeof(esp_amp_rpc_pkt_t) - 1,
    };
    memset(msg->msg_data, 0, sizeof(esp_amp_rpc_pkt_t) - 1);
    TEST_ESP_OK(esp_amp_queue_send_try(&peer_tx, buf, short_size));

    /* Packet 2: valid RPMsg frame and RPC header, but msg_len exceeds available payload bytes. */
    const uint16_t bad_len_size = sizeof(esp_amp_rpmsg_head_t) + sizeof(esp_amp_rpc_pkt_t);
    TEST_ESP_OK(esp_amp_queue_alloc_try(&peer_tx, &buf, bad_len_size));
    msg = buf;
    msg->msg_head = (esp_amp_rpmsg_head_t) {
        .src_addr = PROBE_RPC_CLIENT, .dst_addr = PROBE_RPC_SERVER, .data_len = sizeof(esp_amp_rpc_pkt_t),
    };
    esp_amp_rpc_pkt_t bad_hdr = {
        .msg_id = 1, .cmd_id = PROBE_RPC_ECHO, .status = ESP_AMP_RPC_STATUS_PENDING, .msg_len = 4,
    };
    memcpy(msg->msg_data, &bad_hdr, sizeof(bad_hdr));
    TEST_ESP_OK(esp_amp_queue_send_try(&peer_tx, buf, bad_len_size));
    TEST_ASSERT_EQUAL_INT(ESP_ERR_NOT_FOUND, esp_amp_queue_alloc_try(&peer_tx, &slot0, bad_len_size));

    TEST_ESP_OK(esp_amp_rpmsg_poll(&f.dev));
    TEST_ESP_OK(esp_amp_rpmsg_poll(&f.dev));

    /* Both RX slots must be returned before server_deinit, and neither bad packet may enter the server queue. */
    const uint16_t valid_size = sizeof(esp_amp_rpmsg_head_t) + sizeof(esp_amp_rpc_pkt_t) + 1;
    TEST_ESP_OK(esp_amp_queue_alloc_try(&peer_tx, &slot0, valid_size));
    TEST_ESP_OK(esp_amp_queue_alloc_try(&peer_tx, &slot1, valid_size));
    TEST_ESP_OK(esp_amp_queue_release_tx_buffer(&peer_tx, slot1));

    msg = slot0;
    msg->msg_head = (esp_amp_rpmsg_head_t) {
        .src_addr = PROBE_RPC_CLIENT, .dst_addr = PROBE_RPC_SERVER, .data_len = sizeof(esp_amp_rpc_pkt_t) + 1,
    };
    esp_amp_rpc_pkt_t valid_hdr = {
        .msg_id = 7, .cmd_id = PROBE_RPC_ECHO, .status = ESP_AMP_RPC_STATUS_PENDING, .msg_len = 1,
    };
    memcpy(msg->msg_data, &valid_hdr, sizeof(valid_hdr));
    msg->msg_data[sizeof(valid_hdr)] = 0x2a;
    TEST_ESP_OK(esp_amp_queue_send_try(&peer_tx, slot0, valid_size));
    TEST_ESP_OK(esp_amp_rpmsg_poll(&f.dev));

    /* One server_run() must immediately dispatch the valid request and produce its reply. */
    TEST_ASSERT_EQUAL_INT(ESP_AMP_RPC_OK, esp_amp_rpc_server_run(server, 0));
    TEST_ASSERT_EQUAL_UINT(1, malformed_handler_calls);
    void *reply_buf = NULL;
    uint16_t reply_len = 0;
    TEST_ESP_OK(esp_amp_queue_recv_try(&peer_rx, &reply_buf, &reply_len));
    TEST_ASSERT_GREATER_OR_EQUAL_UINT16(valid_size, reply_len);
    esp_amp_rpmsg_t *reply_msg = reply_buf;
    TEST_ASSERT_EQUAL_UINT16(sizeof(esp_amp_rpc_pkt_t) + 1, reply_msg->msg_head.data_len);
    esp_amp_rpc_pkt_t reply_pkt;
    memcpy(&reply_pkt, reply_msg->msg_data, sizeof(reply_pkt));
    TEST_ASSERT_EQUAL_UINT16(7, reply_pkt.msg_id);
    TEST_ASSERT_EQUAL_UINT16(PROBE_RPC_ECHO, reply_pkt.cmd_id);
    TEST_ASSERT_EQUAL_UINT16(ESP_AMP_RPC_STATUS_OK, reply_pkt.status);
    TEST_ASSERT_EQUAL_UINT16(1, reply_pkt.msg_len);
    TEST_ASSERT_EQUAL_UINT8(0x2b, reply_msg->msg_data[sizeof(reply_pkt)]);
    TEST_ESP_OK(esp_amp_queue_free_try(&peer_rx, reply_buf));

    /* No stray bad packet may remain queued. */
    TEST_ASSERT_EQUAL_INT(ESP_AMP_RPC_OK, esp_amp_rpc_server_run(server, 0));
    TEST_ASSERT_EQUAL_UINT(1, malformed_handler_calls);

    esp_amp_rpc_server_deinit(server);
    TEST_ESP_OK(esp_amp_rpmsg_deinit(&f.dev));
    esp_amp_queue_pair_close(&f.pair);
    TEST_ESP_OK(esp_amp_queue_pair_deinit(&f.pair));
}
#endif
