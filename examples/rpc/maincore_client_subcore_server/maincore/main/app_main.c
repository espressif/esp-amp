/*
 * SPDX-FileCopyrightText: 2024-2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: CC0-1.0
 */

#include <stdio.h>
#include <string.h>
#include <stdarg.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"

#include "esp_err.h"
#include "esp_amp.h"

#include "demo_transport.h"
#include "rpc_service.h"

static esp_amp_rpmsg_dev_t rpmsg_dev;
static esp_amp_rpc_client_stg_t rpc_client_stg[3];
static TaskHandle_t supervisor;
static int batch_start;

static void cmd_add_cb(esp_amp_rpc_client_t client, esp_amp_rpc_cmd_t *cmd, void *arg)
{
    TaskHandle_t task = (TaskHandle_t)arg;
    BaseType_t need_yield = false;

    vTaskNotifyGiveFromISR(task, &need_yield);
    portYIELD_FROM_ISR(need_yield);
}

/* blocking demo with response */
static int rpc_cmd_add(esp_amp_rpc_client_t client, int a, int b, int *ret, uint32_t timeout_ms)
{
    /* construct request data */
    add_params_in_t in_params = {
        .a = a,
        .b = b,
    };

    add_params_out_t out_params;

    esp_amp_rpc_cmd_t cmd = {
        .cmd_id = RPC_CMD_ID_ADD,
        .req_len = sizeof(in_params),
        .resp_len = sizeof(out_params),
        .req_data = (uint8_t *) &in_params,
        .resp_data = (uint8_t *) &out_params,
        .cb = cmd_add_cb,
        .cb_arg = xTaskGetCurrentTaskHandle(),
    };

    int err = esp_amp_rpc_client_execute_cmd(client, &cmd);
    if (err == ESP_AMP_RPC_OK) {
        if (!ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(timeout_ms))) {
            if (esp_amp_rpc_client_abort_cmd(client, &cmd) == ESP_AMP_RPC_OK) {
                return ESP_AMP_RPC_ERR_TIMEOUT;
            }
            /* The reply won the race. Consume its notification before reusing the task inbox. */
            ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        }
        if (cmd.status == ESP_AMP_RPC_STATUS_OK) {
            *ret = out_params.ret;
        } else {
            printf("client: rpc cmd add failed, status: %x\n", cmd.status);
            err = ESP_AMP_RPC_FAIL;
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

static void client(void *args)
{
    int client_id = (int)args;

    /* init rpc client */
    esp_amp_rpc_client_cfg_t cfg = {
        .client_id = client_id,
        .server_id = RPC_DEMO_SERVER,
        .rpmsg_dev = &rpmsg_dev,
        .stg = &rpc_client_stg[client_id - 1],
    };
    esp_amp_rpc_client_t client = esp_amp_rpc_client_init(&cfg);
    if (client == NULL) {
        printf("init rpc client failed\n");
        abort();
    }

    for (int i = batch_start; i < batch_start + 5; i++) {
        int a = i + client_id * 10000;
        int b = client_id * 10000 + i + 1;
        int ret = 0;
        rpc_cmd_printf(client, "client(%d) print on server side %d times\n", client_id, (i + 1));
        int err = rpc_cmd_add(client, a, b, &ret, 1000);
        if (err != ESP_AMP_RPC_OK) {
            printf("client(%d): rpc cmd add exec failed\n", client_id);
        } else {
            printf("client(%d): rpc cmd add(%d, %d): expected=%d, actual=%d, %s\n", client_id, a, b, a + b, ret, (a + b == ret) ? "PASS" : "FAIL");
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }

    esp_amp_rpc_client_deinit(client);
    xTaskNotifyGive(supervisor);
    vTaskDelete(NULL);
}

static void run_batch(int first)
{
    batch_start = first;
    for (uintptr_t id = 1; id <= 3; id++) {
        if (xTaskCreate(client, "rpc_client", 3072, (void *)id, tskIDLE_PRIORITY + 1, NULL) != pdPASS) {
            abort();
        }
    }
    for (int i = 0; i < 3; i++) {
        if (!ulTaskNotifyTake(pdFALSE, pdMS_TO_TICKS(10000))) {
            ESP_ERROR_CHECK(ESP_ERR_TIMEOUT);
        }
    }
}

void app_main(void)
{
    /* Stage 1: Start AMP and the subcore transport before any client creates its endpoint. */
    supervisor = xTaskGetCurrentTaskHandle();
    ESP_ERROR_CHECK(esp_amp_init());
    demo_start_subcore(&rpmsg_dev);

    /* Stage 2: Run the first batch and wait for all clients to release their endpoints. */
    run_batch(0);

    /* Stage 3: Run the next batch. With reload, replace the transport between batches. */
#if CONFIG_ESP_AMP_SUBCORE_RELOAD
    demo_stop_subcore(&rpmsg_dev);
    demo_start_subcore(&rpmsg_dev);
#endif
    run_batch(5);
    puts("Both RPC batches complete");
}
