/*
 * SPDX-FileCopyrightText: 2024-2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file esp_amp_rpc.h
 * @brief RPC clients, services and command completion.
 */

#pragma once

#include "sdkconfig.h"
#include "esp_err.h"
#include "stdint.h"

#include "esp_amp_rpmsg.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Operation succeeded. */
#define ESP_AMP_RPC_OK                   0
/** @brief Request or reply processing failed. */
#define ESP_AMP_RPC_FAIL                -1
/** @brief Invalid argument. */
#define ESP_AMP_RPC_ERR_INVALID_ARG     -2
/** @brief Request or reply exceeds the permitted size. */
#define ESP_AMP_RPC_ERR_INVALID_SIZE    -3
/** @brief Insufficient buffer or service table space. */
#define ESP_AMP_RPC_ERR_NO_MEM          -4
/** @brief Command ID already registered. */
#define ESP_AMP_RPC_ERR_EXIST           -5
/** @brief Requested command or service absent. */
#define ESP_AMP_RPC_ERR_NOT_FOUND       -6
/** @brief Operation timed out. */
#define ESP_AMP_RPC_ERR_TIMEOUT         -7
/** @brief Operation unavailable in the current state. */
#define ESP_AMP_RPC_ERR_INVALID_STATE   -8
/** @brief This client already has a pending command. */
#define ESP_AMP_RPC_ERR_BUSY            -9
/** @brief Managed queue closed before request publication. */
#define ESP_AMP_RPC_ERR_LINK_DOWN      -10

/** @brief Command completed successfully. */
#define ESP_AMP_RPC_STATUS_OK           0x0000
/** @brief Server reported busy. */
#define ESP_AMP_RPC_STATUS_SERVER_BUSY  0x0001
/** @brief Unknown command ID. */
#define ESP_AMP_RPC_STATUS_INVALID_CMD  0x0002
/** @brief Server reported command execution failure. */
#define ESP_AMP_RPC_STATUS_EXEC_FAILED  0x0003
/** @brief Waiting for a reply. */
#define ESP_AMP_RPC_STATUS_PENDING      0x0004

/** @brief Handle to an initialized RPC server. */
typedef void *esp_amp_rpc_server_t;

/** @brief Handle to an initialized RPC client. */
typedef void *esp_amp_rpc_client_t;

/** @brief Command passed to RPC clients and service handlers. */
typedef struct esp_amp_rpc_cmd_t esp_amp_rpc_cmd_t;

/**
 * @brief Reply callback receiving the client, completed command and caller context. Runs in the RPMsg
 *     receive context.
 */
typedef void (*esp_amp_rpc_app_cb_t)(esp_amp_rpc_client_t, esp_amp_rpc_cmd_t *, void *);

/**
 * @brief RPC request and reply storage. Keep a tracked command alive until completion or successful
 *     cancellation.
 */
struct esp_amp_rpc_cmd_t {
    uint16_t cmd_id; /**< Service command ID. */
    uint16_t status; /**< Completion status or ESP_AMP_RPC_STATUS_PENDING. */
    uint16_t req_len; /**< Request length in bytes. */
    uint16_t resp_len; /**< Client buffer capacity or server reply length, in bytes. */
    uint8_t *req_data; /**< Request payload. */
    uint8_t *resp_data; /**< Reply buffer, or NULL to skip copying the reply. */
    esp_amp_rpc_app_cb_t cb; /**< Optional completion callback. Set both cb and resp_data to NULL to submit without tracking a reply. */
    void *cb_arg; /**< Caller context passed to cb. */
};

/** @brief Application polling hook called with the configured context. */
typedef void (*esp_amp_rpc_app_poll_cb_t)(void *);

/** @brief RPC wire header followed by the request or reply bytes. */
typedef struct {
    uint16_t msg_id; /**< Request ID echoed in the reply. */
    uint16_t cmd_id; /**< Service command ID. */
    uint16_t status; /**< Command status. */
    uint16_t msg_len; /**< Payload length in bytes. */
    uint8_t msg_data[0]; /**< Inline payload. */
} esp_amp_rpc_pkt_t;

/** @brief Server handler that reads the request and sets the response and status. */
typedef void (*esp_amp_rpc_cmd_handler_t)(esp_amp_rpc_cmd_t *cmd);

/** @brief Association between a command ID and its server handler. */
typedef struct {
    uint16_t cmd_id; /**< Registered command ID. */
    esp_amp_rpc_cmd_handler_t handler; /**< Service function for this command. */
} esp_amp_rpc_service_t;

/** @brief Server instance layout used to size caller-owned storage. */
typedef struct {
    /** @privatesection */
    uint16_t server_id;
    uint8_t running;
    uint8_t srv_tbl_len;
    uint16_t req_buf_len;
    uint16_t resp_buf_len;
    uint8_t *req_buf;
    uint8_t *resp_buf;
    esp_amp_rpmsg_dev_t *rpmsg_dev;
    esp_amp_rpmsg_ept_t rpmsg_ept;
    void *queue;
    esp_amp_rpc_service_t *srv;
} esp_amp_rpc_server_inst_t;

/** @brief Client instance layout used to size caller-owned storage. */
typedef struct {
    /** @privatesection */
    uint16_t server_id;
    uint16_t client_id;
    uint16_t pending_id;
    uint8_t running;
    esp_amp_rpmsg_dev_t *rpmsg_dev;
    esp_amp_rpmsg_ept_t rpmsg_ept;
    esp_amp_rpc_cmd_t *pending_cmd;
    esp_amp_rpc_app_poll_cb_t poll_cb;
    void *poll_arg;
} esp_amp_rpc_client_inst_t;

/** @brief Storage for one RPC client, valid until deinit. */
typedef uint8_t esp_amp_rpc_client_stg_t[sizeof(esp_amp_rpc_client_inst_t)];

/** @brief Storage for one RPC server, valid until deinit. */
typedef uint8_t esp_amp_rpc_server_stg_t[sizeof(esp_amp_rpc_server_inst_t)];

/** @brief Local endpoint, remote server and caller-owned client storage. */
typedef struct {
    uint16_t client_id; /**< Local endpoint address. */
    uint16_t server_id; /**< Remote server endpoint address. */
    esp_amp_rpmsg_dev_t *rpmsg_dev; /**< Initialized local RPMsg device. */
    esp_amp_rpc_client_stg_t *stg; /**< Caller-owned client storage. */
    esp_amp_rpc_app_poll_cb_t poll_cb; /**< Optional function used to poll the transport. */
    void *poll_arg; /**< Argument passed to poll_cb. */
} esp_amp_rpc_client_cfg_t;

/** @brief Server endpoint, request queue and caller-owned buffers and service table. */
typedef struct {
    uint16_t server_id; /**< Local endpoint address. */
    uint8_t queue_len; /**< FreeRTOS request queue depth. Zero selects four entries. */
    uint8_t srv_tbl_len; /**< Maximum number of services. */
    esp_amp_rpmsg_dev_t *rpmsg_dev; /**< Initialized local RPMsg device. */
    esp_amp_rpc_server_stg_t *stg; /**< Caller-owned server storage. */
    uint16_t req_buf_len; /**< Request buffer capacity in bytes. */
    uint16_t resp_buf_len; /**< Reply buffer capacity in bytes. */
    uint8_t *req_buf; /**< Caller-owned request buffer. */
    uint8_t *resp_buf; /**< Caller-owned reply buffer. */
    uint8_t *srv_tbl_stg; /**< Storage for srv_tbl_len entries of type esp_amp_rpc_service_t. */
} esp_amp_rpc_server_cfg_t;

/**
 * @brief Create the client endpoint using caller-owned storage.
 * @return The client handle, or NULL if setup fails.
 */
esp_amp_rpc_client_t esp_amp_rpc_client_init(esp_amp_rpc_client_cfg_t *cfg);

/**
 * @brief Remove the client endpoint and clear its local state.
 *
 * Stop senders and finish receive callbacks before releasing client storage.
 */
void esp_amp_rpc_client_deinit(esp_amp_rpc_client_t client);

/**
 * @brief Submit one command. A callback or response buffer keeps the command pending until reply or local
 *     cancellation.
 *
 * Serialize concurrent tasks sharing one client handle in the application.
 * @retval ESP_AMP_RPC_OK Submitted locally. Remote execution may still be pending.
 * @retval ESP_AMP_RPC_ERR_BUSY A command is already pending.
 * @retval ESP_AMP_RPC_ERR_LINK_DOWN Link closed before publication.
 * @retval ESP_AMP_RPC_ERR_INVALID_STATE Client stopped.
 * @retval ESP_AMP_RPC_ERR_INVALID_ARG Missing client, command or request data.
 * @retval ESP_AMP_RPC_ERR_INVALID_SIZE Request exceeds the payload limit.
 * @retval ESP_AMP_RPC_ERR_NO_MEM TX ring full.
 * @retval ESP_AMP_RPC_FAIL Submission failed. After a notification failure the peer may still execute the
 *     request.
 */
int esp_amp_rpc_client_execute_cmd(esp_amp_rpc_client_t client, esp_amp_rpc_cmd_t *cmd);

/**
 * @brief Cancel the local wait for this command. Remote execution may continue.
 * @retval ESP_AMP_RPC_OK Canceled. Its callback will not run.
 * @retval ESP_AMP_RPC_ERR_NOT_FOUND No longer pending. A reply callback may already be running.
 * @retval ESP_AMP_RPC_ERR_INVALID_ARG NULL client or command.
 */
int esp_amp_rpc_client_abort_cmd(esp_amp_rpc_client_t client, esp_amp_rpc_cmd_t *cmd);

/** @brief Invoke the configured application poll callback, if present. */
void esp_amp_rpc_client_poll(esp_amp_rpc_client_t client);

/**
 * @brief Create the server endpoint using the supplied buffers and service table.
 * @return The server handle, or NULL if setup fails.
 */
esp_amp_rpc_server_t esp_amp_rpc_server_init(esp_amp_rpc_server_cfg_t *cfg);

/**
 * @brief Remove the server endpoint and release queued requests.
 *
 * Finish esp_amp_rpc_server_run() and serialize task-context RPMsg polling with teardown. RX interrupts
 * may stay enabled.
 */
void esp_amp_rpc_server_deinit(esp_amp_rpc_server_t server);

/**
 * @brief Register a handler for one command ID.
 * @retval ESP_AMP_RPC_OK Registered.
 * @retval ESP_AMP_RPC_ERR_NO_MEM Service table full.
 * @retval ESP_AMP_RPC_ERR_EXIST ID already registered.
 * @retval ESP_AMP_RPC_ERR_INVALID_ARG Invalid server or NULL handler.
 */
int esp_amp_rpc_server_add_service(esp_amp_rpc_server_t server, uint16_t cmd_id, esp_amp_rpc_cmd_handler_t handler);

/**
 * @brief Remove the handler for a command ID.
 * @retval ESP_AMP_RPC_OK Removed.
 * @retval ESP_AMP_RPC_ERR_NOT_FOUND ID absent.
 * @retval ESP_AMP_RPC_ERR_INVALID_ARG Invalid server.
 */
int esp_amp_rpc_server_del_service(esp_amp_rpc_server_t server, uint16_t cmd_id);

#if !IS_ENV_BM
/**
 * @brief Wait up to timeout_ms milliseconds and process at most one queued request on FreeRTOS.
 * @retval ESP_AMP_RPC_OK Returned normally, including a wait that expired without a request.
 * @retval ESP_AMP_RPC_ERR_INVALID_ARG NULL server.
 * @retval ESP_AMP_RPC_ERR_INVALID_STATE Server stopped.
 */
int esp_amp_rpc_server_run(esp_amp_rpc_server_t server, uint32_t timeout_ms);
#endif

#ifdef __cplusplus
}
#endif
