/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_amp.h"
#include "esp_attr.h"
#include "probe.h"

/* Unity runs on the maincore test task only. Keep checks on the subcore active in every build. */
static inline void probe_check(bool passed)
{
    if (!passed) {
        abort();
    }
}

static volatile unsigned image_data = PROBE_DATA_BASE + RELOAD_IMAGE_ID;
static volatile unsigned image_bss;
#if CONFIG_ESP_AMP_SUBCORE_TYPE_LP_CORE
static RTC_DATA_ATTR volatile unsigned rtc_data = PROBE_RTC_DATA;
#if !CONFIG_ESP_AMP_SUBCORE_BUILD_TYPE_PURE_RTC_RAM_APP && RELOAD_IMAGE_ID == 2
/* Give B a larger HP segment than A. */
static volatile uint8_t image_b_data[3072] = {[3071] = 0x5a};
#endif
#endif
#if CONFIG_ESP_AMP_SUBCORE_RELOAD
static esp_amp_rpmsg_dev_t sample_link;
static esp_amp_rpmsg_ept_t sample_endpoint;
static probe_state_t *state;

static void send_sample(uint16_t dst, unsigned type)
{
    probe_message_t message = {type, state->round, RELOAD_IMAGE_ID};
    probe_check(esp_amp_rpmsg_send(&sample_link, &sample_endpoint, dst, &message, sizeof(message)) == 0);
}

static int receive_sample(void *data, uint16_t len, uint16_t src, void *arg)
{
    (void)arg;
    probe_check(len == sizeof(probe_message_t));
    probe_message_t message;
    memcpy(&message, data, sizeof(message));
    probe_check(esp_amp_rpmsg_release_rx_buffer(&sample_link, data) == ESP_OK);
    if (src == PROBE_CONTROL_EPT && message.type == PROBE_ECHO) {
        probe_check(esp_amp_rpmsg_send(&sample_link, &sample_endpoint, src, &message, sizeof(message)) == ESP_OK);
        atomic_store(&state->queued, message.round);
        return 0;
    }
    probe_check(src >= PROBE_SAMPLE_EPT && src <= PROBE_CALIBRATION_EPT);
    probe_check(message.round == state->round && message.image == RELOAD_IMAGE_ID);
    if (message.type == PROBE_DEFER_REPLY) {
        /* Simulate work accepted by the sampler with no reply before reload. */
        atomic_fetch_or(&state->request_pending, 1u << src);
        return 0;
    }
    probe_check(message.type == PROBE_PING);
    /* The peer has no endpoint at this address during reconnect. */
    send_sample(PROBE_CALIBRATION_EPT + 1, PROBE_PONG);
    send_sample(src, PROBE_PONG);
    return 0;
}

static void rpc_echo(esp_amp_rpc_cmd_t *cmd)
{
    probe_check(cmd->req_len == 1 && cmd->resp_len >= 1);
    if (state->withhold_service) {
        atomic_store(&state->request_pending, 1);
        for (;;) {
            /* The test stops this image while it is executing this request. */
        }
    }
    cmd->resp_data[0] = cmd->req_data[0];
    cmd->resp_len = 1;
    cmd->status = ESP_AMP_RPC_STATUS_OK;
}

static void serve_rpc(probe_state_t *shared)
{
    esp_amp_queue_pair_t pair = {0};
    const esp_amp_queue_pair_config_t config = {
        .reloadable = true,
        .main_to_sub_id = PROBE_ECHO_MAIN_TO_SUB_ID, .sub_to_main_id = PROBE_ECHO_SUB_TO_MAIN_ID,
        .intr_id = SW_INTR_ID_0,
    };
    esp_amp_rpmsg_dev_t dev = {0};
    probe_check(esp_amp_queue_pair_init(&pair, &config) == ESP_OK);
    probe_check(esp_amp_rpmsg_init(&dev, &pair) == ESP_OK);
    _Alignas(esp_amp_rpc_server_inst_t) esp_amp_rpc_server_stg_t storage = {0};
    esp_amp_rpc_service_t service;
    uint8_t req, resp;
    esp_amp_rpc_server_cfg_t cfg = {
        .rpmsg_dev = &dev, .server_id = PROBE_RPC_SERVER, .stg = &storage,
        .req_buf = &req, .req_buf_len = 1, .resp_buf = &resp, .resp_buf_len = 1,
        .srv_tbl_stg = (uint8_t *) &service, .srv_tbl_len = 1,
    };
    esp_amp_rpc_server_t server = esp_amp_rpc_server_init(&cfg);
    probe_check(server && esp_amp_rpc_server_add_service(server, PROBE_RPC_ECHO, rpc_echo) == ESP_AMP_RPC_OK);
    for (;;) {
        if (esp_amp_rpmsg_poll(&dev) == ESP_OK) {
            /* The bare-metal server has finished publishing the echo before poll returns. */
            atomic_fetch_add(&shared->queued, 1);
        }
    }
}

static void poll_echo_queue(esp_amp_queue_pair_t *pair)
{
    void *request;
    uint16_t len;
    esp_err_t ret = esp_amp_queue_recv_try(&pair->rx, &request, &len);
    if (ret == ESP_ERR_NOT_FOUND) {
        return;
    }
    probe_check(ret == ESP_OK && len == sizeof(uint32_t));
    uint32_t value = *(uint32_t *)request;
    probe_check(esp_amp_queue_free_try(&pair->rx, request) == ESP_OK);
    void *reply;
    probe_check(esp_amp_queue_alloc_try(&pair->tx, &reply, sizeof(value)) == ESP_OK);
    *(uint32_t *)reply = value;
    probe_check(esp_amp_queue_send_try(&pair->tx, reply, sizeof(value)) == ESP_OK);
}
#endif

static void send_record(esp_amp_queue_t *queue, uint32_t round)
{
    void *buffer;
    probe_check(esp_amp_queue_alloc_try(queue, &buffer, sizeof(boot_record_t)) == ESP_OK);
    boot_record_t *record = buffer;
    record->round = round;
    record->image = RELOAD_IMAGE_ID;
    record->data_initial = image_data;
    record->bss_initial = image_bss;
    record->data_address = (uintptr_t)&image_data;
    record->bss_address = (uintptr_t)&image_bss;
#if CONFIG_ESP_AMP_SUBCORE_TYPE_LP_CORE
    record->rtc_initial = rtc_data;
    record->rtc_address = (uintptr_t)&rtc_data;
#elif CONFIG_IDF_TARGET_ESP32P4
    __asm__ volatile("csrr %0, 0xbdf" : "=r"(record->pma_addr));
    __asm__ volatile("csrr %0, 0xbcf" : "=r"(record->pma_cfg));
#endif
    probe_check(esp_amp_queue_send_try(queue, buffer, sizeof(*record)) == ESP_OK);
}

int main(void)
{
    probe_check(esp_amp_init() == ESP_OK);
    probe_state_t *shared = esp_amp_sys_info_get(PROBE_SHARED_ID, NULL, SYS_INFO_CAP_HP);
    probe_check(shared);
#if CONFIG_ESP_AMP_SUBCORE_RELOAD
    state = shared;
    if (shared->component_only) {
        atomic_fetch_add(&shared->boots, 1);
        for (;;) {
            unsigned command = atomic_load(&shared->command);
            if (!command) {
                continue;
            }
            atomic_store(&shared->command, 0);
            switch (command) {
            case PROBE_SERVE_RPC:
                serve_rpc(shared);
                break;
            case PROBE_PRINT_IMAGE:
                printf("RELOAD IMAGE %u\n", RELOAD_IMAGE_ID);
                break;
            case PROBE_PANIC:
                abort();
            case PROBE_EVENT:
                esp_amp_event_notify_by_id(PROBE_EVENT_ID, RELOAD_IMAGE_ID);
                break;
            case PROBE_SW_INTR:
                esp_amp_sw_intr_trigger(SW_INTR_ID_0);
                break;
            }
        }
    }
#endif
    esp_amp_queue_t queue;
    probe_check(esp_amp_queue_sub_init(&queue, NULL, NULL, true, BOOT_QUEUE_ID) == ESP_OK);
#if CONFIG_ESP_AMP_SUBCORE_RELOAD
    static esp_amp_queue_pair_t echo;
    if (shared->use_echo_queue) {
        const esp_amp_queue_pair_config_t echo_config = {
            .reloadable = true,
            .main_to_sub_id = PROBE_ECHO_MAIN_TO_SUB_ID, .sub_to_main_id = PROBE_ECHO_SUB_TO_MAIN_ID,
            .intr_id = SW_INTR_ID_0,
        };
        /* Mixing two live pairs must not acknowledge either generation. */
        esp_amp_queue_pair_config_t mixed = echo_config;
        mixed.sub_to_main_id = SYS_INFO_RESERVED_ID_RPMSG_SUB_TO_MAIN;
        probe_check(esp_amp_queue_pair_init(&echo, &mixed) == ESP_ERR_INVALID_STATE);
        probe_check(esp_amp_queue_pair_init(&echo, &echo_config) == ESP_OK);
    }
    /* A stale doorbell alone must never open the host link. */
    esp_amp_sw_intr_trigger(SW_INTR_RESERVED_ID_RPMSG);
    atomic_store(&state->attach_pending, 1);
    while (atomic_load(&state->attach_pending)) {
    }
    static esp_amp_queue_pair_t queues;
    const esp_amp_queue_pair_config_t config = {
        .reloadable = !shared->one_shot_receiver,
        .main_to_sub_id = SYS_INFO_RESERVED_ID_RPMSG_MAIN_TO_SUB, .sub_to_main_id = SYS_INFO_RESERVED_ID_RPMSG_SUB_TO_MAIN,
        .intr_id = SW_INTR_RESERVED_ID_RPMSG, .notify = true,
    };
    probe_check(esp_amp_queue_pair_init(&queues, &config) == ESP_OK);
    probe_check(esp_amp_rpmsg_init(&sample_link, &queues) == ESP_OK);
    if (atomic_load(&state->command) == PROBE_ATTACH_ONLY) {
        atomic_store(&state->late_attach_done, 1);
        for (;;) {
            /* The maincore stops this image after checking the late acknowledgement. */
        }
    }
    probe_check(esp_amp_rpmsg_create_endpoint(&sample_link, PROBE_SUBCORE_EPT, receive_sample, NULL, &sample_endpoint));
    bool online = !shared->withhold_service;
    if (online) {
        send_sample(PROBE_CALIBRATION_EPT + 1, PROBE_READY);
        send_sample(PROBE_CALIBRATION_EPT + 1, PROBE_READY);
        send_sample(PROBE_CONTROL_EPT, PROBE_READY);
    }
#endif
    printf("RELOAD SERVICE round=%u image=%u\n", (unsigned)shared->round, RELOAD_IMAGE_ID);
    send_record(&queue, shared->round);
#if CONFIG_ESP_AMP_SUBCORE_TYPE_LP_CORE
#if !CONFIG_ESP_AMP_SUBCORE_BUILD_TYPE_PURE_RTC_RAM_APP && RELOAD_IMAGE_ID == 2
    probe_check(image_b_data[sizeof(image_b_data) - 1] == 0x5a);
    image_b_data[sizeof(image_b_data) - 1] = 0;
#endif
    rtc_data = 0;
#endif
    image_data = 0;
    image_bss = 1;
    for (;;) {
        atomic_fetch_add_explicit(&shared->heartbeat, 1, memory_order_relaxed);
#if CONFIG_ESP_AMP_SUBCORE_RELOAD
        /* The lifecycle task posts one command and waits for its result before posting another. */
        unsigned command = atomic_load(&shared->command);
        if (command) {
            atomic_store(&shared->command, 0);
        }
        if (command == PROBE_DROP_TRAFFIC || command == PROBE_HANG) {
            online = false;
            send_sample(PROBE_CONTROL_EPT, PROBE_OLD);
            send_record(&queue, 0);
            for (unsigned i = 0; i < 15; i++) {
                printf("RELOAD STALE packet=%u\n", i);
            }
            printf("RELOAD STALE half-line");
            if (command == PROBE_HANG) {
                __asm__ volatile("csrci mstatus, 8" ::: "memory");
                atomic_store(&shared->queued, 1);
                for (;;) {}
            }
            atomic_store(&shared->queued, 1);
        } else if (command == PROBE_ENABLE_RX_IRQ) {
            probe_check(esp_amp_rpmsg_intr_enable(&sample_link) == ESP_OK);
        } else if (command == PROBE_SIGNAL) {
            esp_amp_sw_intr_trigger(SW_INTR_ID_0);
            esp_amp_event_notify_by_id(PROBE_EVENT_ID, 1);
        } else if (command == PROBE_REBUILD_QUEUE) {
            void *pending;
            probe_check(esp_amp_rpmsg_alloc_tx_buffer(&sample_link, sizeof(probe_message_t), &pending) == ESP_OK);
            esp_amp_queue_pair_close(&queues);
            probe_check(esp_amp_rpmsg_delete_endpoint(&sample_link, PROBE_SUBCORE_EPT) == &sample_endpoint);
            /* An outstanding subcore borrow must also prevent the peer-release acknowledgement. */
            probe_check(esp_amp_rpmsg_deinit(&sample_link) == ESP_ERR_NOT_FINISHED);
            probe_check(esp_amp_queue_pair_deinit(&queues) == ESP_ERR_NOT_FINISHED);
            probe_check(esp_amp_rpmsg_release_tx_buffer(&sample_link, pending) == ESP_OK);
            probe_check(esp_amp_rpmsg_deinit(&sample_link) == ESP_OK);
            probe_check(esp_amp_queue_pair_deinit(&queues) == ESP_OK);
            probe_check(esp_amp_queue_pair_init(&queues, &config) == ESP_ERR_INVALID_STATE);
            atomic_store(&state->attach_pending, 1);
            while (atomic_load(&state->attach_pending)) {
                if (shared->use_echo_queue) {
                    poll_echo_queue(&echo);
                }
            }
            probe_check(esp_amp_queue_pair_init(&queues, &config) == ESP_OK);
            probe_check(esp_amp_rpmsg_init(&sample_link, &queues) == ESP_OK);
            probe_check(esp_amp_rpmsg_create_endpoint(&sample_link, PROBE_SUBCORE_EPT, receive_sample, NULL, &sample_endpoint));
        } else if (command == PROBE_PANIC) {
            send_sample(PROBE_CONTROL_EPT, PROBE_OLD);
            abort();
        } else if (command == PROBE_HOLD_PRINT) {
            printf("%s", HELD_PRINT);
        }
        if (shared->use_echo_queue) {
            poll_echo_queue(&echo);
        }
        if (online) {
            esp_amp_rpmsg_poll(&sample_link);
        }
#endif
    }
}
