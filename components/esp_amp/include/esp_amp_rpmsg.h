/*
 * SPDX-FileCopyrightText: 2024-2026 Espressif Systems (Shanghai) CO LTD
*
* SPDX-License-Identifier: Apache-2.0
*/

/**
 * @file esp_amp_rpmsg.h
 * @brief RPMsg devices, endpoints and payload ownership.
 */

#pragma once

#include "sdkconfig.h"
#include "stdint.h"
#include "stdbool.h"
#include "esp_amp_queue.h"
#include "esp_amp_sw_intr.h"
#include "esp_amp_sys_info.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Default wire flags for an RPMsg payload. */
#define ESP_AMP_RPMSG_DATA_DEFAULT      (uint16_t)(0x0)

/** @brief Reserved system print endpoint address. */
#define ESP_AMP_RPMSG_RESERVED_EPT_SYS_PRT      (uint16_t)(UINT16_MAX)

/** @brief Header preceding each RPMsg payload in the ring. */
typedef struct esp_amp_rpmsg_head_t {
    uint16_t src_addr; /**< Sending endpoint address. */
    uint16_t dst_addr; /**< Destination endpoint address. */
    uint16_t data_len; /**< Payload length in bytes. */
    uint16_t data_flags; /**< Payload flags. */
} esp_amp_rpmsg_head_t;

/** @brief RPMsg header and inline payload. */
typedef struct esp_amp_rpmsg_t {
    esp_amp_rpmsg_head_t msg_head; /**< Wire header. */
    uint8_t msg_data[1]; /**< Start of the inline payload. */
} esp_amp_rpmsg_t;

/**
 * @brief Receives a borrowed payload in the poller or RX ISR. Return it once with
 *     esp_amp_rpmsg_release_rx_buffer() after its last read.
 */
typedef int (*esp_amp_ept_cb_t)(void* msg_data, uint16_t data_len, uint16_t src_addr, void* rx_cb_data);

/** @brief Caller-owned storage for one local RPMsg address. */
typedef struct esp_amp_rpmsg_ept_t {
    esp_amp_ept_cb_t rx_cb; /**< Receive callback, or NULL to discard incoming packets. */
    void* rx_cb_data; /**< Caller context for rx_cb. */
    struct esp_amp_rpmsg_ept_t* next_ept; /**< Next registered endpoint. */
    uint16_t addr; /**< Local endpoint address. */
} esp_amp_rpmsg_ept_t;

/** @brief Local RPMsg device bound to a queue pair. */
typedef struct esp_amp_rpmsg_dev_t {
    esp_amp_queue_pair_t *pair; /**< Bound local queue pair. */
    esp_amp_rpmsg_ept_t* ept_list; /**< Local endpoint list. */
    esp_amp_queue_ops_t queue_ops; /**< Operations used to access the rings. */
} esp_amp_rpmsg_dev_t;

/**
 * @brief Bind a zero-initialized device to an initialized queue pair in polling mode.
 *
 * Serialize lifecycle calls. Call esp_amp_rpmsg_intr_enable() for interrupt-driven RX.
 * @return ESP_OK on success, or an error for invalid arguments, queue state or payload capacity.
 */
esp_err_t esp_amp_rpmsg_init(esp_amp_rpmsg_dev_t *dev, esp_amp_queue_pair_t *pair);

/**
 * @brief Detach a local device while preserving both rings and their pending packets.
 *
 * Stop local senders and pollers, return buffers and delete endpoints first.
 * @retval ESP_OK Detached.
 * @retval ESP_ERR_NOT_FINISHED Return outstanding buffers and retry.
 * @retval ESP_ERR_INVALID_STATE Device still has endpoints or cannot detach.
 * @retval ESP_ERR_INVALID_ARG NULL device.
 */
esp_err_t esp_amp_rpmsg_deinit(esp_amp_rpmsg_dev_t *dev);

/**
 * @brief Register a local destination before its first incoming packet.
 *
 * Call outside interrupt context. Serialize endpoint changes with any separate polling task.
 * @param rpmsg_device Local device.
 * @param ept_addr Unique local address.
 * @param ept_rx_cb Callback invoked by the poller or RX ISR, or NULL to discard incoming packets.
 * @param ept_rx_cb_data Callback context.
 * @param ept_ctx Caller-owned endpoint storage, valid until deletion.
 * @return ept_ctx on success, or NULL if storage is NULL or the address is in use.
 */
esp_amp_rpmsg_ept_t* esp_amp_rpmsg_create_endpoint(esp_amp_rpmsg_dev_t* rpmsg_device, uint16_t ept_addr, esp_amp_ept_cb_t ept_rx_cb, void* ept_rx_cb_data, esp_amp_rpmsg_ept_t* ept_ctx);

/**
 * @brief Remove a local endpoint outside interrupt context.
 *
 * Serialize deletion with polling. Wait for active callbacks before reusing endpoint storage or callback
 * context.
 * @return The removed endpoint, or NULL if the address was absent.
 */
esp_amp_rpmsg_ept_t* esp_amp_rpmsg_delete_endpoint(esp_amp_rpmsg_dev_t* rpmsg_device, uint16_t ept_addr);

/**
 * @brief Replace a local endpoint callback and its context outside interrupt context.
 *
 * Serialize with polling before releasing the old callback context.
 * @return The updated endpoint, or NULL if the address was absent.
 */
esp_amp_rpmsg_ept_t* esp_amp_rpmsg_rebind_endpoint(esp_amp_rpmsg_dev_t* rpmsg_device, uint16_t ept_addr, esp_amp_ept_cb_t ept_rx_cb, void* ept_rx_cb_data);

/**
 * @brief Find a local endpoint by address outside interrupt context.
 * @return The registered endpoint, or NULL if absent.
 */
esp_amp_rpmsg_ept_t* esp_amp_rpmsg_search_endpoint(esp_amp_rpmsg_dev_t* rpmsg_device, uint16_t ept_addr);

/**
 * @brief Dispatch one queued packet in the calling context.
 * @retval 0 Consumed one packet. Poll again to drain the ring.
 * @retval -1 No packet available.
 * @retval ESP_AMP_ERR_LINK_DOWN RX closed or awaiting peer attachment.
 */
int esp_amp_rpmsg_poll(esp_amp_rpmsg_dev_t* rpmsg_dev);

/**
 * @brief Borrow a writable payload for esp_amp_rpmsg_send_nocopy(). May be called from an ISR.
 * @param dev Local device.
 * @param nbytes Requested payload bytes.
 * @param[out] payload Writable address on success, NULL on failure.
 * @retval ESP_OK Payload reserved.
 * @retval ESP_ERR_NOT_FOUND TX ring full.
 * @retval ESP_AMP_ERR_LINK_DOWN Managed TX link closed.
 * @retval ESP_ERR_INVALID_SIZE Payload exceeds the limit.
 * @retval ESP_ERR_INVALID_STATE Device detached.
 * @retval ESP_ERR_INVALID_ARG NULL device or output pointer.
 */
esp_err_t esp_amp_rpmsg_alloc_tx_buffer(esp_amp_rpmsg_dev_t *dev, uint32_t nbytes, void **payload);

/**
 * @brief Publish a payload borrowed with esp_amp_rpmsg_alloc_tx_buffer(). May be called from an ISR.
 *
 * Use at most the reserved length. After publication the sender must stop using the buffer.
 * @retval ESP_OK Published and notification succeeded if enabled.
 * @retval ESP_AMP_ERR_LINK_DOWN Unpublished. Return the borrow with esp_amp_rpmsg_release_tx_buffer().
 * @return Other errors include an oversized payload or a notification failure after publication.
 */
int esp_amp_rpmsg_send_nocopy(esp_amp_rpmsg_dev_t* rpmsg_dev, esp_amp_rpmsg_ept_t* ept, uint16_t dst_addr, void* data, uint16_t data_len);

/**
 * @brief Return an unpublished payload obtained from esp_amp_rpmsg_alloc_tx_buffer(). May be called from an ISR.
 *
 * Finish all writes before calling. Works while the link is open or after closing a managed link. Success
 * ends the borrow.
 * @retval ESP_OK Buffer returned.
 * @retval ESP_ERR_INVALID_ARG NULL device or payload, or payload is not currently borrowed.
 * @retval ESP_ERR_INVALID_STATE Device detached or no TX borrow is outstanding.
 */
esp_err_t esp_amp_rpmsg_release_tx_buffer(esp_amp_rpmsg_dev_t *dev, void *payload);

/**
 * @brief Copy and send a caller-owned payload. May be called from an ISR.
 *
 * The caller retains its source buffer. A failed notification may follow successful publication.
 * @retval ESP_OK Published and notification succeeded if enabled.
 * @retval ESP_AMP_ERR_LINK_DOWN Closed before publication.
 * @retval ESP_FAIL Invalid payload or no TX buffer available.
 * @return Other errors from queue publication or peer notification.
 */
int esp_amp_rpmsg_send(esp_amp_rpmsg_dev_t* rpmsg_dev, esp_amp_rpmsg_ept_t* ept, uint16_t dst_addr, void* data, uint16_t data_len);

/** @brief Get the maximum payload size in bytes for an initialized device. May be called from an ISR. */
uint16_t esp_amp_rpmsg_get_max_size(esp_amp_rpmsg_dev_t* rpmsg_dev);

/**
 * @brief Return a payload received by an endpoint after its last read.
 *
 * May be called from an ISR or after link closure. Return it before device deinit.
 * @return ESP_OK on success, or an error if the device or buffer is invalid.
 */
esp_err_t esp_amp_rpmsg_release_rx_buffer(esp_amp_rpmsg_dev_t *dev, void *payload);

/**
 * @brief Create a one-shot maincore device on the reserved ring IDs.
 *
 * Set notify to signal the peer after sending. Poll locally or enable RX interrupts after registering
 * destinations.
 * @return Zero on success, or -1 on failure.
 */
int esp_amp_rpmsg_main_init(esp_amp_rpmsg_dev_t *dev, uint16_t queue_len, uint16_t item_size, bool notify);

/**
 * @brief Attach a one-shot subcore device to the reserved ring IDs.
 *
 * Set notify to signal the peer after sending. Poll locally or enable RX interrupts after registering
 * destinations.
 * @return Zero on success, or -1 on failure.
 */
int esp_amp_rpmsg_sub_init(esp_amp_rpmsg_dev_t *dev, bool notify);

/**
 * @brief Enable interrupt-driven RX and schedule packets already queued for the device.
 * @retval ESP_OK Enabled.
 * @retval ESP_ERR_NOT_FINISHED Interrupt table full. Free a slot and retry.
 * @retval ESP_ERR_INVALID_ARG NULL device.
 * @retval ESP_ERR_INVALID_STATE Device uninitialized or RX binding unavailable in this context.
 */
esp_err_t esp_amp_rpmsg_intr_enable(esp_amp_rpmsg_dev_t* rpmsg_dev);

#ifdef __cplusplus
}
#endif
