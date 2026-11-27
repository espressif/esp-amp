/*
 * SPDX-FileCopyrightText: 2024-2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <string.h>
#include "sdkconfig.h"
#include "esp_attr.h"

#include "esp_amp_env.h"
#include "esp_amp_utils_priv.h"
#include "esp_amp_rpmsg.h"
#include "esp_amp_queue_pair_priv.h"

static void __esp_amp_rpmsg_extend_endpoint_list(esp_amp_rpmsg_ept_t **ept_head, esp_amp_rpmsg_ept_t *new_ept)
{
    if (*ept_head == NULL) {
        *ept_head = new_ept;
        new_ept->next_ept = NULL;
    } else {
        // add new endpoint to the head of the linked list
        new_ept->next_ept = *ept_head;
        *ept_head = new_ept;
    }
}

static esp_amp_rpmsg_ept_t *IRAM_ATTR __esp_amp_rpmsg_search_endpoint(esp_amp_rpmsg_dev_t *rpmsg_device,
                                                                      uint16_t ept_addr)
{
    // empty endpoint list
    if (rpmsg_device->ept_list == NULL) {
        return NULL;
    }

    // iterate over endpoint linked list to search for the given endpoint list
    for (esp_amp_rpmsg_ept_t *ept_ptr = rpmsg_device->ept_list; ept_ptr != NULL; ept_ptr = ept_ptr->next_ept) {
        if (ept_ptr->addr == ept_addr) {
            return ept_ptr;
        }
    }

    return NULL;
}

esp_amp_rpmsg_ept_t *esp_amp_rpmsg_search_endpoint(esp_amp_rpmsg_dev_t *rpmsg_device, uint16_t ept_addr)
{
    if (!rpmsg_device) {
        return NULL;
    }
    esp_amp_rpmsg_ept_t *ept_ptr;

    esp_amp_env_enter_critical();

    ept_ptr = __esp_amp_rpmsg_search_endpoint(rpmsg_device, ept_addr);

    esp_amp_env_exit_critical();

    return ept_ptr;
}

esp_amp_rpmsg_ept_t *esp_amp_rpmsg_create_endpoint(esp_amp_rpmsg_dev_t *rpmsg_device, uint16_t ept_addr,
                                                   esp_amp_ept_cb_t ept_rx_cb, void *ept_rx_cb_data,
                                                   esp_amp_rpmsg_ept_t *ept_ctx)
{
    if (!rpmsg_device || ept_ctx == NULL) {
        // invalid endpoint context
        return NULL;
    }

    esp_amp_env_enter_critical();

    if (__esp_amp_rpmsg_search_endpoint(rpmsg_device, ept_addr) != NULL) {
        // endpoint address already exist!
        esp_amp_env_exit_critical();
        return NULL;
    }

    ept_ctx->addr = ept_addr;
    ept_ctx->rx_cb = ept_rx_cb;
    ept_ctx->rx_cb_data = ept_rx_cb_data;
    __esp_amp_rpmsg_extend_endpoint_list(&(rpmsg_device->ept_list), ept_ctx);

    esp_amp_env_exit_critical();

    return ept_ctx;
}

esp_amp_rpmsg_ept_t *esp_amp_rpmsg_delete_endpoint(esp_amp_rpmsg_dev_t *rpmsg_device, uint16_t ept_addr)
{
    if (!rpmsg_device) {
        return NULL;
    }
    esp_amp_env_enter_critical();

    esp_amp_rpmsg_ept_t *cur_ept = rpmsg_device->ept_list;
    esp_amp_rpmsg_ept_t *prev_ept = NULL;

    while (cur_ept != NULL) {
        if (cur_ept->addr == ept_addr) {
            break;
        }
        prev_ept = cur_ept;
        cur_ept = cur_ept->next_ept;
    }

    if (cur_ept == NULL) {
        // endpoint address not exist!
        esp_amp_env_exit_critical();
        return NULL;
    }

    if (prev_ept == NULL) {
        // delete the head endpoint
        rpmsg_device->ept_list = cur_ept->next_ept;
    } else {
        prev_ept->next_ept = cur_ept->next_ept;
    }
    cur_ept->next_ept = NULL;

    esp_amp_env_exit_critical();

    return cur_ept;
}

esp_amp_rpmsg_ept_t *esp_amp_rpmsg_rebind_endpoint(esp_amp_rpmsg_dev_t *rpmsg_device, uint16_t ept_addr,
                                                   esp_amp_ept_cb_t ept_rx_cb, void *ept_rx_cb_data)
{
    if (!rpmsg_device) {
        return NULL;
    }
    esp_amp_env_enter_critical();

    esp_amp_rpmsg_ept_t *ept_ptr = __esp_amp_rpmsg_search_endpoint(rpmsg_device, ept_addr);
    if (ept_ptr == NULL) {
        // endpoint address not exist!
        esp_amp_env_exit_critical();
        return NULL;
    }

    ept_ptr->rx_cb = ept_rx_cb;
    ept_ptr->rx_cb_data = ept_rx_cb_data;

    esp_amp_env_exit_critical();

    return ept_ptr;
}

static int IRAM_ATTR __esp_amp_rpmsg_dispatcher(esp_amp_rpmsg_t *rpmsg, uint16_t rpmsg_size,
                                                esp_amp_rpmsg_dev_t *rpmsg_dev)
{
    uint16_t max_size = rpmsg_dev->pair->rx.max_item_size;
    if (rpmsg_size < sizeof(esp_amp_rpmsg_head_t) || rpmsg_size > max_size ||
            rpmsg->msg_head.data_len > rpmsg_size - sizeof(esp_amp_rpmsg_head_t)) {
        /* Drop malformed frames, return the RX borrow and keep draining the ring. */
        return esp_amp_rpmsg_release_rx_buffer(rpmsg_dev, rpmsg->msg_data);
    }
    esp_amp_rpmsg_ept_t *ept = __esp_amp_rpmsg_search_endpoint(rpmsg_dev, rpmsg->msg_head.dst_addr);
    if (!ept || !ept->rx_cb) {
        /* No callback took the RX borrow. Release it and keep draining the ring. */
        return esp_amp_rpmsg_release_rx_buffer(rpmsg_dev, rpmsg->msg_data);
    }
    ept->rx_cb((void *)(rpmsg->msg_data), rpmsg->msg_head.data_len, rpmsg->msg_head.src_addr, ept->rx_cb_data);
    return 0;
}

int IRAM_ATTR esp_amp_rpmsg_poll(esp_amp_rpmsg_dev_t *rpmsg_dev)
{
    if (!rpmsg_dev || !rpmsg_dev->pair) {
        return -1;
    }
    esp_amp_rpmsg_t *rpmsg;
    uint16_t rpmsg_size;
    int ret = rpmsg_dev->queue_ops.q_rx(&rpmsg_dev->pair->rx, (void **)(&rpmsg), &rpmsg_size);
    if (ret != ESP_OK) {
        return ret == ESP_AMP_ERR_LINK_DOWN ? ret : -1;
    }

    return __esp_amp_rpmsg_dispatcher(rpmsg, rpmsg_size, rpmsg_dev);
}

static int IRAM_ATTR __esp_amp_rpmsg_rx_callback(void *data)
{
    esp_amp_rpmsg_dev_t *rpmsg_dev = (esp_amp_rpmsg_dev_t *)data;
    while (esp_amp_rpmsg_poll(rpmsg_dev) == 0) {
        // receive and process all avaialble vqueue item
    }
    return 0;
}

esp_err_t esp_amp_rpmsg_intr_enable(esp_amp_rpmsg_dev_t *dev)
{
    if (!dev) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!dev->pair) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = esp_amp_queue_pair_bind_rx(dev->pair, dev, __esp_amp_rpmsg_rx_callback);
    return err == ESP_ERR_NO_MEM ? ESP_ERR_NOT_FINISHED : err;
}

esp_err_t esp_amp_rpmsg_init(esp_amp_rpmsg_dev_t *dev, esp_amp_queue_pair_t *pair)
{
    if (!dev || !pair) {
        return ESP_ERR_INVALID_ARG;
    }
    if (dev->pair || !pair->tx.desc) {
        return ESP_ERR_INVALID_STATE;
    }
    if (pair->tx.max_item_size < sizeof(esp_amp_rpmsg_head_t)) {
        return ESP_ERR_INVALID_SIZE;
    }
    esp_err_t ret = esp_amp_queue_pair_bind_rx(pair, dev, NULL);
    if (ret != ESP_OK) {
        return ret;
    }
    dev->pair = pair;
    dev->queue_ops.q_tx = esp_amp_queue_send_try;
    dev->queue_ops.q_tx_alloc = esp_amp_queue_alloc_try;
    dev->queue_ops.q_rx = esp_amp_queue_recv_try;
    dev->queue_ops.q_rx_free = esp_amp_queue_free_try;
    return ESP_OK;
}

esp_err_t esp_amp_rpmsg_deinit(esp_amp_rpmsg_dev_t *dev)
{
    if (!dev) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_amp_queue_pair_t *pair = dev->pair;
    if (!pair) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t ret = ESP_ERR_INVALID_STATE;
    esp_amp_env_enter_critical();
    if (esp_amp_queue_pair_has_borrows(pair)) {
        ret = ESP_ERR_NOT_FINISHED;
    } else if (!dev->ept_list) {
        ret = esp_amp_queue_pair_unbind_rx(pair, dev);
        if (ret == ESP_OK) {
            *dev = (esp_amp_rpmsg_dev_t) {
                0
            };
        }
    }
    esp_amp_env_exit_critical();
    return ret;
}

/* The default pair is private to the legacy one-shot entry point on each core. */
#if IS_MAIN_CORE
int esp_amp_rpmsg_main_init(esp_amp_rpmsg_dev_t *dev, uint16_t queue_len, uint16_t item_size, bool notify)
#else
int esp_amp_rpmsg_sub_init(esp_amp_rpmsg_dev_t *dev, bool notify)
#endif
{
    static esp_amp_queue_pair_t pair;
    const esp_amp_queue_pair_config_t config = {
        .main_to_sub_id = SYS_INFO_RESERVED_ID_RPMSG_MAIN_TO_SUB,
        .sub_to_main_id = SYS_INFO_RESERVED_ID_RPMSG_SUB_TO_MAIN,
        .intr_id = SW_INTR_RESERVED_ID_RPMSG,
        .notify = notify,
#if IS_MAIN_CORE
        .queue_len = queue_len, .item_size = item_size,
#endif
    };
    if (!dev) {
        return -1;
    }
#if IS_MAIN_CORE
    if (get_aligned_size(item_size) < sizeof(esp_amp_rpmsg_head_t)) {
        return -1;
    }
#endif
    if (esp_amp_queue_pair_init(&pair, &config) != ESP_OK) {
        return -1;
    }
    /* Legacy callers provide uninitialized device storage. Interrupt RX is enabled separately. */
    *dev = (esp_amp_rpmsg_dev_t) {
        0
    };
    return esp_amp_rpmsg_init(dev, &pair) == ESP_OK ? 0 : -1;
}

esp_err_t esp_amp_rpmsg_alloc_tx_buffer(esp_amp_rpmsg_dev_t *dev, uint32_t nbytes, void **payload)
{
    if (!payload) {
        return ESP_ERR_INVALID_ARG;
    }
    *payload = NULL;
    if (!dev) {
        return ESP_ERR_INVALID_ARG;
    }
    if (nbytes > UINT16_MAX - offsetof(esp_amp_rpmsg_t, msg_data)) {
        return ESP_ERR_INVALID_SIZE;
    }
    void *buffer;
    esp_amp_env_enter_critical();
    if (!dev->pair) {
        esp_amp_env_exit_critical();
        return ESP_ERR_INVALID_STATE;
    }
    int ret = dev->queue_ops.q_tx_alloc(&dev->pair->tx, &buffer, nbytes + offsetof(esp_amp_rpmsg_t, msg_data));
    esp_amp_env_exit_critical();
    if (ret != ESP_OK) {
        return ret == ESP_ERR_NO_MEM ? ESP_ERR_INVALID_SIZE : ret;
    }
    esp_amp_rpmsg_t *msg = buffer;
    msg->msg_head.data_flags = ESP_AMP_RPMSG_DATA_DEFAULT;
    msg->msg_head.data_len = nbytes;
    *payload = msg->msg_data;
    return ESP_OK;
}

int esp_amp_rpmsg_send(esp_amp_rpmsg_dev_t *rpmsg_dev, esp_amp_rpmsg_ept_t *ept, uint16_t dst_addr, void *data,
                       uint16_t data_len)
{
    if (!rpmsg_dev || !ept || !data || !data_len) {
        return ESP_FAIL;
    }
    void *payload;
    int ret = esp_amp_rpmsg_alloc_tx_buffer(rpmsg_dev, data_len, &payload);
    if (ret != ESP_OK) {
        return ret == ESP_AMP_ERR_LINK_DOWN ? ret : ESP_FAIL;
    }
    memcpy(payload, data, data_len);
    ret = esp_amp_rpmsg_send_nocopy(rpmsg_dev, ept, dst_addr, payload, data_len);
    if (ret == ESP_AMP_ERR_LINK_DOWN) {
        esp_amp_rpmsg_release_tx_buffer(rpmsg_dev, payload);
    }
    return ret;
}

int esp_amp_rpmsg_send_nocopy(esp_amp_rpmsg_dev_t *rpmsg_dev, esp_amp_rpmsg_ept_t *ept, uint16_t dst_addr, void *data,
                              uint16_t data_len)
{
    if (!rpmsg_dev || !ept || !data) {
        return ESP_FAIL;
    }
    esp_amp_env_enter_critical();
    if (!rpmsg_dev->pair) {
        esp_amp_env_exit_critical();
        return ESP_ERR_INVALID_STATE;
    }
    esp_amp_rpmsg_t *rpmsg = (esp_amp_rpmsg_t *)((uint8_t *)(data) - offsetof(esp_amp_rpmsg_t, msg_data));
    if (data_len > rpmsg->msg_head.data_len) {
        esp_amp_env_exit_critical();
        return ESP_FAIL;
    }
    rpmsg->msg_head.data_len = data_len;
    rpmsg->msg_head.dst_addr = dst_addr;
    rpmsg->msg_head.src_addr = ept->addr;

    int ret = rpmsg_dev->queue_ops.q_tx(&rpmsg_dev->pair->tx, rpmsg, rpmsg_dev->pair->tx.max_item_size);
    esp_amp_env_exit_critical();

    return ret;
}

esp_err_t esp_amp_rpmsg_release_tx_buffer(esp_amp_rpmsg_dev_t *dev, void *payload)
{
    if (!dev || !payload) {
        return ESP_ERR_INVALID_ARG;
    }
    void *msg = (uint8_t *)payload - offsetof(esp_amp_rpmsg_t, msg_data);
    esp_amp_env_enter_critical();
    esp_err_t ret = dev->pair ? esp_amp_queue_release_tx_buffer(&dev->pair->tx, msg) : ESP_ERR_INVALID_STATE;
    esp_amp_env_exit_critical();
    return ret;
}

esp_err_t esp_amp_rpmsg_release_rx_buffer(esp_amp_rpmsg_dev_t *dev, void *payload)
{
    if (!dev || !payload) {
        return ESP_ERR_INVALID_ARG;
    }
    void *msg = (uint8_t *)payload - offsetof(esp_amp_rpmsg_t, msg_data);
    esp_amp_env_enter_critical();
    esp_err_t ret = dev->pair ? dev->queue_ops.q_rx_free(&dev->pair->rx, msg) : ESP_ERR_INVALID_STATE;
    esp_amp_env_exit_critical();
    return ret;
}

uint16_t IRAM_ATTR esp_amp_rpmsg_get_max_size(esp_amp_rpmsg_dev_t *rpmsg_dev)
{
    if (!rpmsg_dev || !rpmsg_dev->pair) {
        return 0;
    }
    return (uint16_t)(rpmsg_dev->pair->tx.max_item_size - offsetof(esp_amp_rpmsg_t, msg_data));
}
