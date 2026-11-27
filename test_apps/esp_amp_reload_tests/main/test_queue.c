/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */

#include <string.h>
#include "unity.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "reload_test.h"
#include "clients.h"

TEST_CASE("an unpublished TX buffer can be released while an unmanaged ring is open", "[queue]")
{
    uint32_t storage[2] = {0};
    esp_amp_queue_desc_t descriptors[2] = {0};
    esp_amp_queue_conf_t config = {0};
    esp_amp_queue_t tx = {0}, rx = {0};
    TEST_ESP_OK(esp_amp_queue_init_buffer(&config, 2, sizeof(uint32_t), descriptors, storage));
    TEST_ESP_OK(esp_amp_queue_create(&tx, &config, NULL, NULL, true));
    TEST_ESP_OK(esp_amp_queue_create(&rx, &config, NULL, NULL, false));

    void *first, *second, *reclaimed, *received;
    uint16_t len;
    TEST_ESP_OK(esp_amp_queue_alloc_try(&tx, &first, sizeof(uint32_t)));
    TEST_ESP_OK(esp_amp_queue_alloc_try(&tx, &second, sizeof(uint32_t)));
    TEST_ASSERT_EQUAL_INT(ESP_ERR_NOT_FOUND, esp_amp_queue_alloc_try(&tx, &reclaimed, sizeof(uint32_t)));
    /* Release the earlier borrow while the ring is open and confirm the slot can be reused. */
    TEST_ESP_OK(esp_amp_queue_release_tx_buffer(&tx, first));
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_ARG, esp_amp_queue_release_tx_buffer(&tx, first));

    *(uint32_t *)second = 0x1111;
    TEST_ESP_OK(esp_amp_queue_send_try(&tx, second, sizeof(uint32_t)));
    TEST_ESP_OK(esp_amp_queue_alloc_try(&tx, &reclaimed, sizeof(uint32_t)));
    TEST_ASSERT_EQUAL_PTR(first, reclaimed);
    *(uint32_t *)reclaimed = 0x2222;
    TEST_ESP_OK(esp_amp_queue_send_try(&tx, reclaimed, sizeof(uint32_t)));

    TEST_ESP_OK(esp_amp_queue_recv_try(&rx, &received, &len));
    TEST_ASSERT_EQUAL_UINT16(sizeof(uint32_t), len);
    TEST_ASSERT_EQUAL_UINT32(0x1111, *(uint32_t *)received);
    TEST_ESP_OK(esp_amp_queue_free_try(&rx, received));

    TEST_ESP_OK(esp_amp_queue_recv_try(&rx, &received, &len));
    TEST_ASSERT_EQUAL_UINT16(sizeof(uint32_t), len);
    TEST_ASSERT_EQUAL_UINT32(0x2222, *(uint32_t *)received);
    TEST_ESP_OK(esp_amp_queue_free_try(&rx, received));
}

#if CONFIG_ESP_AMP_SUBCORE_RELOAD
/* Use both ends of one raw ring to observe what was actually published. */
typedef struct {
    uint32_t storage[2];
    esp_amp_queue_desc_t descriptors[2];
    esp_amp_queue_conf_t config;
    esp_amp_queue_t tx, rx;
    esp_amp_queue_link_t link;
} raw_queue_t;

static void open_raw_queue(raw_queue_t *q)
{
    TEST_ESP_OK(esp_amp_queue_init_buffer(&q->config, 2, sizeof(uint32_t), q->descriptors, q->storage));
    TEST_ESP_OK(esp_amp_queue_create(&q->tx, &q->config, NULL, NULL, true));
    TEST_ESP_OK(esp_amp_queue_create(&q->rx, &q->config, NULL, NULL, false));
    esp_amp_queue_bind_link(&q->tx, &q->link);
    esp_amp_queue_bind_link(&q->rx, &q->link);
    esp_amp_queue_link_set_up(&q->link, true);
}

TEST_CASE("closing a NULL or uninitialized queue pair is a no-op", "[queue]")
{
    esp_amp_queue_pair_t uninitialized = {0};
    esp_amp_queue_pair_close(NULL);
    esp_amp_queue_pair_close(&uninitialized);
}

TEST_CASE("a closed raw queue returns LINK_DOWN on allocate, send and receive", "[queue]")
{
    raw_queue_t q = {0};
    open_raw_queue(&q);
    void *pending, *data;
    uint16_t len;
    TEST_ASSERT_EQUAL_INT(ESP_ERR_NOT_FOUND, esp_amp_queue_recv_try(&q.rx, &data, &len));
    TEST_ESP_OK(esp_amp_queue_alloc_try(&q.tx, &pending, sizeof(uint32_t)));
    esp_amp_queue_link_set_up(&q.link, false);
    TEST_ASSERT_EQUAL_INT(ESP_AMP_ERR_LINK_DOWN, esp_amp_queue_send_try(&q.tx, pending, sizeof(uint32_t)));
    TEST_ASSERT_EQUAL_INT(ESP_AMP_ERR_LINK_DOWN, esp_amp_queue_recv_try(&q.rx, &data, &len));
    TEST_ASSERT_NULL(data);
    TEST_ASSERT_EQUAL_UINT16(0, len);
    TEST_ASSERT_EQUAL_INT(ESP_AMP_ERR_LINK_DOWN, esp_amp_queue_alloc_try(&q.tx, &data, sizeof(uint32_t)));
    TEST_ASSERT_NULL(data);
    TEST_ESP_OK(esp_amp_queue_release_tx_buffer(&q.tx, pending));
    esp_amp_queue_bind_link(&q.rx, NULL);
    TEST_ASSERT_EQUAL_INT(ESP_ERR_NOT_FOUND, esp_amp_queue_recv_try(&q.rx, &data, &len));
}

TEST_CASE("a borrowed RX buffer blocks raw queue reset until it is returned", "[queue]")
{
    raw_queue_t q = {0};
    open_raw_queue(&q);
    void *data;
    uint16_t len;
    TEST_ESP_OK(esp_amp_queue_alloc_try(&q.tx, &data, sizeof(uint32_t)));
    TEST_ESP_OK(esp_amp_queue_send_try(&q.tx, data, sizeof(uint32_t)));
    TEST_ESP_OK(esp_amp_queue_recv_try(&q.rx, &data, &len));
    esp_amp_queue_link_set_up(&q.link, false);
    TEST_ASSERT_EQUAL_INT(ESP_ERR_NOT_FINISHED, esp_amp_queue_reset(&q.rx, &q.config));
    TEST_ESP_OK(esp_amp_queue_free_try(&q.rx, data));
    TEST_ESP_OK(esp_amp_queue_reset(&q.rx, &q.config));
}

TEST_CASE("a closed TX ring can reset after its last borrowed buffer is returned", "[queue]")
{
    uint32_t storage[4];
    esp_amp_queue_desc_t descriptors[4];
    esp_amp_queue_conf_t config;
    esp_amp_queue_t tx;
    esp_amp_queue_link_t link = {0};
    TEST_ESP_OK(esp_amp_queue_init_buffer(&config, 4, sizeof(uint32_t), descriptors, storage));
    TEST_ESP_OK(esp_amp_queue_create(&tx, &config, NULL, NULL, true));
    esp_amp_queue_bind_link(&tx, &link);
    esp_amp_queue_link_set_up(&link, true);
    void *a, *b, *c, *d;
    TEST_ESP_OK(esp_amp_queue_alloc_try(&tx, &a, 4));
    TEST_ESP_OK(esp_amp_queue_alloc_try(&tx, &b, 4));
    TEST_ESP_OK(esp_amp_queue_alloc_try(&tx, &c, 4));
    TEST_ESP_OK(esp_amp_queue_alloc_try(&tx, &d, 4));
    TEST_ESP_OK(esp_amp_queue_send_try(&tx, c, 4));
    esp_amp_queue_link_set_up(&link, false);
    TEST_ASSERT_NOT_EQUAL(ESP_OK, esp_amp_queue_release_tx_buffer(&tx, c)); /* Already published. */
    TEST_ESP_OK(esp_amp_queue_release_tx_buffer(&tx, a));
    TEST_ASSERT_NOT_EQUAL(ESP_OK, esp_amp_queue_release_tx_buffer(&tx, a));
    TEST_ESP_OK(esp_amp_queue_release_tx_buffer(&tx, d));
    TEST_ASSERT_EQUAL_INT(ESP_ERR_NOT_FINISHED, esp_amp_queue_reset(&tx, &config));
    TEST_ESP_OK(esp_amp_queue_release_tx_buffer(&tx, b));
    TEST_ESP_OK(esp_amp_queue_reset(&tx, &config));
    esp_amp_queue_link_set_up(&link, true);
    TEST_ESP_OK(esp_amp_queue_alloc_try(&tx, &a, 4));
    TEST_ASSERT_EQUAL_PTR(storage, a);
    TEST_ESP_OK(esp_amp_queue_send_try(&tx, a, 4));
}

static int unused_handler(void *arg)
{
    (void)arg;
    return 0;
}

static const esp_amp_queue_pair_config_t pair_config = {
    .reloadable = true,
    .main_to_sub_id = SYS_INFO_RESERVED_ID_RPMSG_MAIN_TO_SUB, .sub_to_main_id = SYS_INFO_RESERVED_ID_RPMSG_SUB_TO_MAIN,
    .intr_id = SW_INTR_RESERVED_ID_RPMSG, .queue_len = 4, .item_size = 32,
};

static void init_stopped_maincore(void)
{
    TEST_ESP_OK(esp_amp_init());
    TEST_ESP_OK(esp_amp_stop_subcore());
}

static void close_pair(esp_amp_queue_pair_t *pair)
{
    esp_amp_queue_pair_close(pair);
    TEST_ESP_OK(esp_amp_queue_pair_deinit(pair));
}

TEST_CASE("an active queue pair rejects a second owner of its ring IDs", "[queue]")
{
    esp_amp_queue_pair_t owner = {0}, other = {0};
    init_stopped_maincore();
    TEST_ESP_OK(esp_amp_queue_pair_init(&owner, &pair_config));
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_STATE, esp_amp_queue_pair_init(&other, &pair_config));
    close_pair(&owner);
}

TEST_CASE("recreating a queue pair reuses both original rings", "[queue]")
{
    esp_amp_queue_pair_t pair = {0};
    init_stopped_maincore();
    TEST_ESP_OK(esp_amp_queue_pair_init(&pair, &pair_config));
    esp_amp_queue_desc_t *tx = pair.tx.desc, *rx = pair.rx.desc;
    close_pair(&pair);

    esp_amp_queue_pair_config_t changed = pair_config;
    changed.queue_len = 2;
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_ARG, esp_amp_queue_pair_init(&pair, &changed));
    TEST_ESP_OK(esp_amp_queue_pair_init(&pair, &pair_config));
    TEST_ASSERT_EQUAL_PTR(tx, pair.tx.desc);
    TEST_ASSERT_EQUAL_PTR(rx, pair.rx.desc);
    close_pair(&pair);
}

TEST_CASE("a full interrupt handler table leaves queue pair IDs available for retry", "[queue][sw_intr]")
{
    esp_amp_queue_pair_t pair = {0};
    init_stopped_maincore();
    esp_amp_sw_intr_handle_t handles[CONFIG_ESP_AMP_SW_INTR_HANDLER_TABLE_LEN];
    size_t count = 0;
    while (count < CONFIG_ESP_AMP_SW_INTR_HANDLER_TABLE_LEN &&
            esp_amp_sw_intr_add_handler(SW_INTR_ID_0, unused_handler, NULL, &handles[count]) == ESP_OK) {
        ++count;
    }
    TEST_ASSERT_TRUE(count > 0);
    TEST_ASSERT_EQUAL_INT(ESP_ERR_NO_MEM, esp_amp_queue_pair_init(&pair, &pair_config));
    TEST_ASSERT_NULL(esp_amp_sys_info_get(pair_config.main_to_sub_id, NULL, SYS_INFO_CAP_HP));
    TEST_ASSERT_NULL(esp_amp_sys_info_get(pair_config.sub_to_main_id, NULL, SYS_INFO_CAP_HP));
    esp_amp_sw_intr_delete_handler(handles[--count]);
    TEST_ESP_OK(esp_amp_queue_pair_init(&pair, &pair_config));
    close_pair(&pair);
    while (count) {
        esp_amp_sw_intr_delete_handler(handles[--count]);
    }
}

TEST_CASE("a zero queue length is rejected before the ring IDs are reserved", "[queue]")
{
    esp_amp_queue_pair_t pair = {0};
    esp_amp_queue_pair_config_t invalid = pair_config;
    invalid.queue_len = 0;
    init_stopped_maincore();
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_SIZE, esp_amp_queue_pair_init(&pair, &invalid));
    TEST_ESP_OK(esp_amp_queue_pair_init(&pair, &pair_config));
    close_pair(&pair);
}

TEST_CASE("a queue pair accepts only one local RPMsg receiver", "[rpmsg][queue]")
{
    esp_amp_queue_pair_t pair = {0};
    esp_amp_rpmsg_dev_t first = {0}, second = {0};
    init_stopped_maincore();
    TEST_ESP_OK(esp_amp_queue_pair_init(&pair, &pair_config));
    TEST_ESP_OK(esp_amp_rpmsg_init(&first, &pair));
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_STATE, esp_amp_rpmsg_init(&second, &pair));
    TEST_ESP_OK(esp_amp_rpmsg_deinit(&first));
    TEST_ESP_OK(esp_amp_rpmsg_init(&second, &pair));
    TEST_ESP_OK(esp_amp_rpmsg_deinit(&second));
    close_pair(&pair);
}

TEST_CASE("queue pair deinit requires its local RPMsg receiver to detach", "[queue][rpmsg]")
{
    esp_amp_queue_pair_t pair = {0};
    esp_amp_rpmsg_dev_t dev = {0};
    init_stopped_maincore();
    TEST_ESP_OK(esp_amp_queue_pair_init(&pair, &pair_config));
    TEST_ESP_OK(esp_amp_rpmsg_init(&dev, &pair));
    esp_amp_queue_pair_close(&pair);
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_STATE, esp_amp_queue_pair_deinit(&pair));
    TEST_ESP_OK(esp_amp_rpmsg_deinit(&dev));
    TEST_ESP_OK(esp_amp_queue_pair_deinit(&pair));
}

TEST_CASE("an oversized RPMsg allocation leaves its default ring IDs available", "[rpmsg][queue]")
{
    esp_amp_queue_pair_t pair = {0};
    esp_amp_rpmsg_dev_t dev = {0};
    init_stopped_maincore();
    TEST_ASSERT_NOT_EQUAL(0, esp_amp_rpmsg_main_init(&dev, 32768, 65528, false));
    TEST_ESP_OK(esp_amp_queue_pair_init(&pair, &pair_config));
    close_pair(&pair);
}

TEST_CASE("a failed queue pair reservation leaves both SysInfo IDs unchanged", "[queue]")
{
    esp_amp_queue_pair_t pair = {0};
    esp_amp_queue_pair_config_t config = {
        .reloadable = true,
        .main_to_sub_id = 0x680, .sub_to_main_id = 0x681,
        .intr_id = SW_INTR_ID_0,
        .queue_len = 2, .item_size = sizeof(uint32_t),
    };
    TEST_ESP_OK(esp_amp_init());
    TEST_ESP_OK(esp_amp_stop_subcore());
    uint32_t *occupied = esp_amp_sys_info_alloc(config.sub_to_main_id, sizeof(*occupied), SYS_INFO_CAP_HP);
    TEST_ASSERT_NOT_NULL(occupied);
    *occupied = 1234;
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_STATE, esp_amp_queue_pair_init(&pair, &config));
    TEST_ASSERT_NULL(esp_amp_sys_info_get(config.main_to_sub_id, NULL, SYS_INFO_CAP_HP));
    TEST_ASSERT_EQUAL_UINT32(1234, *occupied);
    config.sub_to_main_id = config.main_to_sub_id;
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_ARG, esp_amp_queue_pair_init(&pair, &config));
    config.sub_to_main_id = (esp_amp_sys_info_id_t)(0x10000u + config.main_to_sub_id);
    TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_ARG, esp_amp_queue_pair_init(&pair, &config));
    config.sub_to_main_id = 0x682;
    /* Two slots in each direction consume the entire HP pool before adding descriptors. */
    config.item_size = CONFIG_ESP_AMP_HP_SHARED_MEM_SIZE / 4;
    TEST_ASSERT_EQUAL_INT(ESP_ERR_NO_MEM, esp_amp_queue_pair_init(&pair, &config));
    TEST_ASSERT_NULL(esp_amp_sys_info_get(config.main_to_sub_id, NULL, SYS_INFO_CAP_HP));
    TEST_ASSERT_NULL(esp_amp_sys_info_get(config.sub_to_main_id, NULL, SYS_INFO_CAP_HP));
    config.item_size = sizeof(uint32_t);
    TEST_ESP_OK(esp_amp_queue_pair_init(&pair, &config));
    esp_amp_queue_conf_t *tx = esp_amp_sys_info_get(config.main_to_sub_id, NULL, SYS_INFO_CAP_HP);
    esp_amp_queue_conf_t *rx = esp_amp_sys_info_get(config.sub_to_main_id, NULL, SYS_INFO_CAP_HP);
    TEST_ASSERT_NOT_NULL(tx);
    TEST_ASSERT_NOT_NULL(rx);
    TEST_ASSERT_EQUAL_PTR(tx->queue_desc, pair.tx.desc);
    TEST_ASSERT_EQUAL_PTR(rx->queue_desc, pair.rx.desc);
    esp_amp_queue_pair_close(&pair);
    TEST_ESP_OK(esp_amp_queue_pair_deinit(&pair));
}

static void check_echo_queue(esp_amp_queue_pair_t *pair, uint32_t tag)
{
    void *data;
    TEST_ESP_OK(esp_amp_queue_alloc_try(&pair->tx, &data, sizeof(tag)));
    memcpy(data, &tag, sizeof(tag));
    TEST_ESP_OK(esp_amp_queue_send_try(&pair->tx, data, sizeof(tag)));
    uint16_t len;
    int64_t deadline = esp_timer_get_time() + 2000000;
    esp_err_t ret;
    while ((ret = esp_amp_queue_recv_try(&pair->rx, &data, &len)) == ESP_ERR_NOT_FOUND) {
        TEST_ASSERT(esp_timer_get_time() < deadline);
        vTaskDelay(1);
    }
    TEST_ESP_OK(ret);
    TEST_ASSERT_EQUAL_UINT(sizeof(tag), len);
    TEST_ASSERT_EQUAL_UINT32(tag, *(uint32_t *)data);
    TEST_ESP_OK(esp_amp_queue_free_try(&pair->rx, data));
}

static void start_rpmsg_peer(probe_state_t *state)
{
    state->round = 1;
    state->withhold_service = 0;
    clients_open(false);
    load_test_image(1, test_image_partition());
    TEST_ESP_OK(esp_amp_start_subcore());
    clients_attach(state);
    TEST_ASSERT_TRUE(clients_request(1, 1, 2000));
}

static void release_rpmsg_pair_on_both_cores(probe_state_t *state)
{
    clients_close();
    clients_detach();
    clients_expect_peer_busy();
    atomic_store(&state->command, PROBE_REBUILD_QUEUE);
    int64_t deadline = esp_timer_get_time() + 2000000;
    while (!atomic_load(&state->attach_pending)) {
        TEST_ASSERT(esp_timer_get_time() < deadline);
        vTaskDelay(1);
    }
}

TEST_CASE("rebuilding the queue pair discards a pending RPMsg reply", "[queue][rpmsg]")
{
    probe_state_t *state = setup_reload();
    start_rpmsg_peer(state);
    clients_queue_echo(state, 10);
    release_rpmsg_pair_on_both_cores(state);
    clients_open(false);
    clients_attach(state);
    clients_check_fresh_queue(state);

    clients_close();
    TEST_ESP_OK(esp_amp_stop_subcore());
    clients_detach();
}

TEST_CASE("rebuilding one queue pair leaves another pair exchanging messages", "[queue]")
{
    probe_state_t *state = setup_reload();
    esp_amp_queue_pair_t echo = {0};
    const esp_amp_queue_pair_config_t config = {
        .reloadable = true,
        .main_to_sub_id = PROBE_ECHO_MAIN_TO_SUB_ID, .sub_to_main_id = PROBE_ECHO_SUB_TO_MAIN_ID,
        .intr_id = SW_INTR_ID_0, .queue_len = 2, .item_size = sizeof(uint32_t),
    };
    state->use_echo_queue = true;
    TEST_ESP_OK(esp_amp_queue_pair_init(&echo, &config));
    start_rpmsg_peer(state);
    check_echo_queue(&echo, 1);
    release_rpmsg_pair_on_both_cores(state);
    check_echo_queue(&echo, 2);
    clients_open(false);
    clients_attach(state);
    check_echo_queue(&echo, 3);

    esp_amp_queue_pair_close(&echo);
    clients_close();
    TEST_ESP_OK(esp_amp_stop_subcore());
    clients_detach();
    TEST_ESP_OK(esp_amp_queue_pair_deinit(&echo));
}
#endif
