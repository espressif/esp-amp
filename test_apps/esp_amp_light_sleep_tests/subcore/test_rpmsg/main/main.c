/*
 * SPDX-FileCopyrightText: 2025-2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include <stdint.h>

#include "esp_amp.h"
#include "esp_amp_pm.h"

#define MAGIC_TAG 0x12345678
#define FROM_MAIN 1
#define FROM_SUB 2
#define LP_BIND_MODE_SYS_INFO_ID 0x684

typedef struct {
    int magic;
    int from;
    int idx;
} simple_msg_t;

static esp_amp_rpmsg_dev_t rpmsg_dev;
static esp_amp_rpmsg_ept_t ept0;
static volatile bool lp_bind_done;

static void fail_op(const char *op, int err)
{
    printf("LP RPMsg test failed: %s (err=%d)\n", op, err);
    abort();
}

static void check_ok(const char *op, int ret)
{
    if (ret != ESP_OK) {
        fail_op(op, ret);
    }
}

static int ept0_cb(void *msg_data, uint16_t data_len, uint16_t src_addr, void *rx_cb_data)
{
    (void)data_len;
    (void)src_addr;
    (void)rx_cb_data;
    check_ok("esp_amp_rpmsg_release_rx_buffer", esp_amp_rpmsg_release_rx_buffer(&rpmsg_dev, msg_data));
    return 0;
}

static int lp_bind_rx_cb(void *msg_data, uint16_t data_len, uint16_t src_addr, void *rx_cb_data)
{
    (void)rx_cb_data;
    if (data_len != sizeof(simple_msg_t)) {
        fail_op("lp_bind_rx_cb data_len", data_len);
    }
    simple_msg_t *m = (simple_msg_t *)msg_data;
    if (m->magic != MAGIC_TAG || m->from != FROM_MAIN || m->idx != 99) {
        fail_op("lp_bind_rx_cb payload", m->idx);
    }
    check_ok("esp_amp_rpmsg_release_rx_buffer", esp_amp_rpmsg_release_rx_buffer(&rpmsg_dev, msg_data));

    void *tx_buf = NULL;
    check_ok("esp_amp_rpmsg_alloc_tx_buffer", esp_amp_rpmsg_alloc_tx_buffer(&rpmsg_dev, sizeof(simple_msg_t), &tx_buf));
    simple_msg_t *reply = (simple_msg_t *)tx_buf;
    reply->magic = MAGIC_TAG;
    reply->from = FROM_SUB;
    reply->idx = 100;
    check_ok("esp_amp_rpmsg_send_nocopy", esp_amp_rpmsg_send_nocopy(&rpmsg_dev, &ept0, src_addr, reply, sizeof(simple_msg_t)));
    lp_bind_done = true;
    return 0;
}

int main(void)
{
    printf("HELLO!!\n");

    /* init esp amp component */
    check_ok("esp_amp_init", esp_amp_init());

    /* init RPMsg transport */
    check_ok("esp_amp_rpmsg_sub_init", esp_amp_rpmsg_sub_init(&rpmsg_dev, true));

    if (esp_amp_sys_info_get(LP_BIND_MODE_SYS_INFO_ID, NULL, SYS_INFO_CAP_HP) != NULL) {
        /* Let maincore enable and enter automatic light sleep before LP binds RX and triggers its local SWI. */
        esp_amp_platform_delay_ms(800);
        if (esp_amp_rpmsg_create_endpoint(&rpmsg_dev, 0, lp_bind_rx_cb, NULL, &ept0) != &ept0) {
            fail_op("esp_amp_rpmsg_create_endpoint", ESP_FAIL);
        }
        check_ok("esp_amp_rpmsg_intr_enable", esp_amp_rpmsg_intr_enable(&rpmsg_dev));
        for (int i = 0; i < 100 && !lp_bind_done; i++) {
            esp_amp_platform_delay_ms(1);
        }
        if (!lp_bind_done) {
            fail_op("lp_bind_rx_cb delivery", ESP_ERR_TIMEOUT);
        }
        return 0;
    }

    /* create endpoint 0 with simple RX validator */
    if (esp_amp_rpmsg_create_endpoint(&rpmsg_dev, 0, ept0_cb, NULL, &ept0) != &ept0) {
        fail_op("esp_amp_rpmsg_create_endpoint", ESP_FAIL);
    }

    /* give maincore some time to goes to sleep */
    esp_amp_platform_delay_ms(1000);

    /* send 4 messages to main */
    for (int i = 0; i < 4; i++) {
        /* poll for incoming messages, this should not wakeup maincore */
        for (int j = 0; j < 100; j++) {
            (void)esp_amp_rpmsg_poll(&rpmsg_dev);
        }

        /* send */
        void *buffer;
        if (esp_amp_rpmsg_alloc_tx_buffer(&rpmsg_dev, sizeof(simple_msg_t), &buffer) != ESP_OK) {
            continue;
        }
        simple_msg_t *m = buffer;
        m->magic = MAGIC_TAG;
        m->from = FROM_SUB;
        m->idx = i;

        check_ok("esp_amp_rpmsg_send_nocopy", esp_amp_rpmsg_send_nocopy(&rpmsg_dev, &ept0, 0, m, sizeof(simple_msg_t)));

        esp_amp_platform_delay_ms(500);
    }

    printf("Bye!!\r\n");
    return 0;
}
