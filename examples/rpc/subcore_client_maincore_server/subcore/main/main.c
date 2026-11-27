/*
 * SPDX-FileCopyrightText: 2024-2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: CC0-1.0
 */

#include <stdint.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "esp_amp.h"
#include "esp_amp_platform.h"

#include "event.h"
#include "rpc_service.h"

#define TAG "rpc_client"

static esp_amp_rpmsg_dev_t rpmsg_dev;
static esp_amp_rpc_client_stg_t rpc_client_stg;

static void cmd_add_cb(esp_amp_rpc_client_t client, esp_amp_rpc_cmd_t *cmd, void *arg)
{
    volatile bool *nack = (volatile bool *)arg;
    *nack = false;
}

/* blocking demo with response */
static int rpc_cmd_add(esp_amp_rpc_client_t client, int a, int b, int *ret, uint32_t timeout_ms)
{
    /* construct request & response data */
    add_params_in_t in_params = {
        .a = a,
        .b = b,
    };

    add_params_out_t out_params;

    /* blocking call*/
    volatile bool nack = true;

    esp_amp_rpc_cmd_t cmd = {
        .cmd_id = RPC_CMD_ID_ADD,
        .req_len = sizeof(in_params),
        .resp_len = sizeof(out_params),
        .req_data = (uint8_t *) &in_params,
        .resp_data = (uint8_t *) &out_params,
        .cb = cmd_add_cb,
        .cb_arg = (void *) &nack,
    };

    int err = esp_amp_rpc_client_execute_cmd(client, &cmd);
    if (err == ESP_AMP_RPC_OK) {
        uint32_t tic = esp_amp_platform_get_time_ms();
        /* poll response */
        while (nack) {
            esp_amp_rpc_client_poll(client);
            if (nack && esp_amp_platform_get_time_ms() - tic > timeout_ms &&
                    esp_amp_rpc_client_abort_cmd(client, &cmd) == ESP_AMP_RPC_OK) {
                err = ESP_AMP_RPC_ERR_TIMEOUT;
                break;
            }
        }

        if (err == ESP_AMP_RPC_OK) {
            if (cmd.status == ESP_AMP_RPC_STATUS_OK) {
                *ret = out_params.ret;
            } else {
                printf("SUB: client: rpc cmd add failed, status: %x\n", cmd.status);
                err = ESP_AMP_RPC_FAIL;
            }
        }
    }
    return err;
}

/* non-blocking demo without response */
static void rpc_cmd_printf(esp_amp_rpc_client_t client, const char *fmt, ...)
{
    uint8_t buf[100] = {0};

    va_list ap;
    va_start(ap, fmt);
    int len = vsnprintf((char *)buf, sizeof(buf), fmt, ap);
    va_end(ap);

    if (len < 0 || (size_t)len >= sizeof(buf)) {
        abort();
    }
    printf_params_in_t in_params = {.len = len};
    memcpy(in_params.buf, buf, len);

    esp_amp_rpc_cmd_t cmd = {
        .cmd_id = RPC_CMD_ID_PRINTF,
        .req_len = sizeof(in_params),
        .resp_len = 0,
        .req_data = (uint8_t *) &in_params,
        .resp_data = NULL,
        .cb = NULL, /* non-blocking */
    };

    /* non-blocking, return immediately */
    if (esp_amp_rpc_client_execute_cmd(client, &cmd) != ESP_AMP_RPC_OK) {
        abort();
    }
}

/* rpc client user-defined poll function */
static void rpc_client_poll(void *args)
{
    esp_amp_rpmsg_dev_t *rpmsg_dev = (esp_amp_rpmsg_dev_t *)args;
    static uint32_t cnt = 0;

    if (cnt++ % 1000 == 0) {
        printf("SUB: client: polling\r\n");
    }

    esp_amp_rpmsg_poll(rpmsg_dev);
    esp_amp_platform_delay_ms(1);
}

static void run_batch(esp_amp_rpc_client_t client, int first)
{
    for (int i = first; i < first + 5; i++) {
        int a = i;
        int b = i + 1;
        int ret = 0;
        rpc_cmd_printf(client, "client print on server %d times\n", i + 1);
        int err = rpc_cmd_add(client, a, b, &ret, 100);
        if (err == ESP_AMP_RPC_OK) {
            printf("SUB: client: rpc cmd add(%d, %d): expected=%d, actual=%d, %s\r\n", a, b, a + b, ret, (a + b == ret) ? "PASS" : "FAIL");
        } else {
            printf("SUB: client: rpc cmd add exec failed, err=%d\r\n", err);
        }
        if (err != ESP_AMP_RPC_OK || ret != a + b) {
            abort();
        }
    }
}

int main(void)
{
    printf("SUB: Hello!!\r\n");

    /* Stage 1: Initialize AMP and attach the local RPMsg device to the maincore queues. */
    if (esp_amp_init() != 0) {
        abort();
    }
    if (esp_amp_rpmsg_sub_init(&rpmsg_dev, true) != 0) {
        abort();
    }

    /* Stage 2: Create the RPC client on RPMsg before reporting that it can accept a batch. */
    esp_amp_rpc_client_cfg_t cfg = {
        .client_id = RPC_DEMO_CLIENT,
        .server_id = RPC_DEMO_SERVER,
        .rpmsg_dev = &rpmsg_dev,
        .stg = &rpc_client_stg,
        .poll_cb = rpc_client_poll, /* user-defined poll function */
        .poll_arg = &rpmsg_dev,
    };

    esp_amp_rpc_client_t client = esp_amp_rpc_client_init(&cfg);
    if (!client) {
        abort();
    }

    esp_amp_event_notify(EVENT_SUBCORE_READY);

    /* Stage 3: Wait for a batch and acknowledge completion after checking its replies. */
    for (;;) {
        uint32_t jobs = EVENT_FIRST_BATCH | EVENT_SECOND_BATCH;
        uint32_t job = esp_amp_event_wait(jobs, true, false, 1000) & jobs;
        if (job) {
            run_batch(client, job == EVENT_FIRST_BATCH ? 0 : 5);
            esp_amp_event_notify(EVENT_BATCH_DONE);
        }
    }
}
