/*
 * SPDX-FileCopyrightText: 2024-2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: CC0-1.0
 */

#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"

#include "esp_err.h"
#include "esp_amp.h"

#include "event.h"
#include "demo_transport.h"
#include "rpc_service.h"

static esp_amp_rpmsg_dev_t rpmsg_dev;
static esp_amp_rpc_server_stg_t rpc_server_stg;
static uint8_t req_buf[128];
static uint8_t resp_buf[128];
static uint8_t srv_tbl_stg[sizeof(esp_amp_rpc_service_t) * RPC_SRV_NUM];

static esp_amp_rpc_server_t open_server(void)
{
    esp_amp_rpc_server_cfg_t cfg = {
        .rpmsg_dev = &rpmsg_dev,
        .server_id = RPC_DEMO_SERVER,
        .stg = &rpc_server_stg,
        .req_buf_len = sizeof(req_buf),
        .resp_buf_len = sizeof(resp_buf),
        .req_buf = req_buf,
        .resp_buf = resp_buf,
        .srv_tbl_len = 2,
        .srv_tbl_stg = srv_tbl_stg,
    };
    esp_amp_rpc_server_t server = esp_amp_rpc_server_init(&cfg);
    if (!server) {
        abort();
    }

    /* Register both handlers before the subcore is allowed to send its first request. */
    if (esp_amp_rpc_server_add_service(server, RPC_CMD_ID_ADD, rpc_cmd_handler_add) != 0) {
        abort();
    }
    if (esp_amp_rpc_server_add_service(server, RPC_CMD_ID_PRINTF, rpc_cmd_handler_printf) != 0) {
        abort();
    }

    printf("rpc server init successfully\n");
    return server;
}

static void serve_batch(esp_amp_rpc_server_t server, uint32_t job)
{
    esp_amp_event_notify(job);
    while (!(esp_amp_event_wait(EVENT_BATCH_DONE, true, true, 0) & EVENT_BATCH_DONE)) {
        ESP_ERROR_CHECK(esp_amp_rpc_server_run(server, 10));
    }
}

void app_main(void)
{
    /* Stage 1: Start AMP and RPMsg, then register the RPC server on that transport. */
    ESP_ERROR_CHECK(esp_amp_init());
    demo_start_subcore(&rpmsg_dev);
    esp_amp_rpc_server_t server = open_server();

    /* Stage 2: Release the subcore client to run its first batch now that the server can accept requests. */
    serve_batch(server, EVENT_FIRST_BATCH);

    /* Stage 3: Serve the next batch. Release the old server before rebuilding its transport on reload. */
#if CONFIG_ESP_AMP_SUBCORE_RELOAD
    esp_amp_rpc_server_deinit(server);
    demo_stop_subcore(&rpmsg_dev);
    demo_start_subcore(&rpmsg_dev);
    server = open_server();
#endif
    serve_batch(server, EVENT_SECOND_BATCH);
    esp_amp_rpc_server_deinit(server);
    puts("Both RPC batches complete");
}
