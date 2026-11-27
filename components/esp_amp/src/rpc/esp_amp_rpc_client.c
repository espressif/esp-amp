/*
 * SPDX-FileCopyrightText: 2024-2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <string.h>
#include "esp_attr.h"
#include "esp_amp_rpc_packet.h"
#include "esp_amp_env.h"

static int IRAM_ATTR client_cb(void* data, uint16_t data_len, uint16_t src_addr, void* priv_data)
{
    esp_amp_rpc_client_inst_t *client = priv_data;
    const esp_amp_rpc_pkt_t *reply = data;
    esp_amp_rpc_app_cb_t callback = NULL;
    void *callback_arg = NULL;

    esp_amp_env_enter_critical();
    esp_amp_rpc_cmd_t *pending = client->pending_cmd;
    if (pending && data_len >= sizeof(*reply) && reply->msg_len <= data_len - sizeof(*reply) &&
            src_addr == client->server_id && reply->msg_id == client->pending_id && reply->cmd_id == pending->cmd_id) {
        client->pending_cmd = NULL;
        callback = pending->cb;
        callback_arg = pending->cb_arg;
        if (pending->resp_data && reply->msg_len) {
            size_t len = reply->msg_len < pending->resp_len ? reply->msg_len : pending->resp_len;
            memcpy(pending->resp_data, reply->msg_data, len);
        }
        pending->status = reply->status;
    }
    esp_amp_env_exit_critical();
    esp_amp_rpmsg_release_rx_buffer(client->rpmsg_dev, data);
    if (callback) {
        callback(client, pending, callback_arg);
    }
    return ESP_AMP_RPC_OK;
}

esp_amp_rpc_client_t esp_amp_rpc_client_init(esp_amp_rpc_client_cfg_t *cfg)
{
    if (cfg == NULL || cfg->stg == NULL || cfg->rpmsg_dev == NULL) {
        return NULL;
    }

    esp_amp_rpc_client_inst_t *client_inst = (esp_amp_rpc_client_inst_t *)cfg->stg;
    esp_amp_env_enter_critical();
    esp_amp_rpmsg_ept_t *rpmsg_ept = esp_amp_rpmsg_create_endpoint(cfg->rpmsg_dev, cfg->client_id, client_cb, client_inst, &client_inst->rpmsg_ept);
    if (rpmsg_ept == NULL) {
        esp_amp_env_exit_critical();
        return NULL;
    }

    client_inst->rpmsg_dev = cfg->rpmsg_dev;
    client_inst->server_id = cfg->server_id;
    client_inst->client_id = cfg->client_id;
    client_inst->poll_arg = cfg->poll_arg;
    client_inst->poll_cb = cfg->poll_cb;
    client_inst->pending_cmd = NULL;
    client_inst->pending_id = 0;
    client_inst->running = true;
    esp_amp_env_exit_critical();
    return client_inst;
}

void esp_amp_rpc_client_deinit(esp_amp_rpc_client_t client)
{
    esp_amp_rpc_client_inst_t *client_inst = (esp_amp_rpc_client_inst_t *)client;
    if (client_inst == NULL || client_inst->running == false) {
        return;
    }

    esp_amp_env_enter_critical();
    esp_amp_rpmsg_delete_endpoint(client_inst->rpmsg_dev, client_inst->client_id);
    memset(client_inst, 0, sizeof(esp_amp_rpc_client_inst_t));
    esp_amp_env_exit_critical();
}

int esp_amp_rpc_client_execute_cmd(esp_amp_rpc_client_t client, esp_amp_rpc_cmd_t *cmd)
{
    if (!client || !cmd) {
        return ESP_AMP_RPC_ERR_INVALID_ARG;
    }
    esp_amp_rpc_client_inst_t *inst = client;

    esp_amp_env_enter_critical();
    if (!inst->running) {
        esp_amp_env_exit_critical();
        return ESP_AMP_RPC_ERR_INVALID_STATE;
    }
    if (inst->pending_cmd) {
        esp_amp_env_exit_critical();
        return ESP_AMP_RPC_ERR_BUSY;
    }
    size_t len = sizeof(esp_amp_rpc_pkt_t) + cmd->req_len;
    if (len > esp_amp_rpmsg_get_max_size(inst->rpmsg_dev)) {
        esp_amp_env_exit_critical();
        return ESP_AMP_RPC_ERR_INVALID_SIZE;
    }
    if (cmd->req_len && !cmd->req_data) {
        esp_amp_env_exit_critical();
        return ESP_AMP_RPC_ERR_INVALID_ARG;
    }
    esp_amp_rpmsg_dev_t *dev = inst->rpmsg_dev;
    const esp_amp_rpc_pkt_t header = {
        .msg_id = 0,
        .cmd_id = cmd->cmd_id,
        .status = ESP_AMP_RPC_STATUS_PENDING,
        .msg_len = cmd->req_len,
    };
    esp_amp_env_exit_critical();

    /* Allocate and copy the request payload with interrupts enabled. */
    esp_amp_rpc_pkt_t *packet;
    int ret = esp_amp_rpc_prepare_packet(dev, &header, cmd->req_data, &packet);
    if (ret == ESP_ERR_NOT_FOUND) {
        return ESP_AMP_RPC_ERR_NO_MEM;
    }
    if (ret == ESP_AMP_ERR_LINK_DOWN) {
        return ESP_AMP_RPC_ERR_LINK_DOWN;
    }
    if (ret != ESP_OK) {
        return ESP_AMP_RPC_FAIL;
    }

    /* Serialize ID assignment, publication and pending registration with abort and RX ISR. */
    esp_amp_env_enter_critical();
    if (!inst->running || inst->pending_cmd) {
        int err = !inst->running ? ESP_AMP_RPC_ERR_INVALID_STATE : ESP_AMP_RPC_ERR_BUSY;
        esp_amp_rpmsg_release_tx_buffer(dev, packet);
        esp_amp_env_exit_critical();
        return err;
    }
    uint16_t msg_id = (uint16_t)(inst->pending_id + 1);
    packet->msg_id = msg_id;
    ret = esp_amp_rpc_publish_packet(dev, &inst->rpmsg_ept, inst->server_id, packet, len);
    if (ret == ESP_AMP_ERR_LINK_DOWN) {
        esp_amp_env_exit_critical();
        return ESP_AMP_RPC_ERR_LINK_DOWN;
    }
    /* A notification can fail after publication. Consume the ID before returning that error. */
    inst->pending_id = msg_id;
    if (ret != ESP_OK) {
        esp_amp_env_exit_critical();
        return ESP_AMP_RPC_FAIL;
    }
    if (cmd->cb || cmd->resp_data) {
        cmd->status = ESP_AMP_RPC_STATUS_PENDING;
        inst->pending_cmd = cmd;
    }
    esp_amp_env_exit_critical();
    return ESP_AMP_RPC_OK;
}

int esp_amp_rpc_client_abort_cmd(esp_amp_rpc_client_t client, esp_amp_rpc_cmd_t *cmd)
{
    esp_amp_rpc_client_inst_t *client_inst = (esp_amp_rpc_client_inst_t *)client;
    if (client_inst == NULL || cmd == NULL) {
        return ESP_AMP_RPC_ERR_INVALID_ARG;
    }

    esp_amp_env_enter_critical();
    if (client_inst->pending_cmd != cmd) {
        esp_amp_env_exit_critical();
        return ESP_AMP_RPC_ERR_NOT_FOUND;
    }
    client_inst->pending_cmd = NULL;
    esp_amp_env_exit_critical();
    return ESP_AMP_RPC_OK;
}

void esp_amp_rpc_client_poll(esp_amp_rpc_client_t client)
{
    esp_amp_rpc_client_inst_t *client_inst = (esp_amp_rpc_client_inst_t *)client;
    if (client_inst && client_inst->running && client_inst->poll_cb) {
        client_inst->poll_cb(client_inst->poll_arg);
    }
}
