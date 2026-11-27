/*
 * SPDX-FileCopyrightText: 2024-2026 Espressif Systems (Shanghai) CO LTD
*
* SPDX-License-Identifier: Apache-2.0
*/

/**
 * @file esp_amp_queue.h
 * @brief Nonblocking shared queues and queue-pair lifecycle.
 */

#pragma once

#include "stdint.h"
#include "stdbool.h"
#include "stddef.h"
#include "esp_err.h"

#include "esp_amp_sw_intr.h"
#include "esp_amp_sys_info.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Base value for ESP-AMP component-specific esp_err_t codes. */
#define ESP_AMP_ERR_BASE 0x20000

/**
 * @brief The managed queue is closed to this operation. A send returning this code did not publish the
 *     buffer.
 */
#define ESP_AMP_ERR_LINK_DOWN (ESP_AMP_ERR_BASE + 1)

#if CONFIG_ESP_AMP_SUBCORE_RELOAD
/** @brief Local queue availability during a reload. */
typedef enum {
    ESP_AMP_QUEUE_LINK_DOWN = 0, /**< TX and RX closed. */
    ESP_AMP_QUEUE_LINK_WAITING_FOR_PEER, /**< TX open. RX waits for the peer to attach to this generation. */
    ESP_AMP_QUEUE_LINK_UP, /**< TX and RX open. */
} esp_amp_queue_link_state_t;

/** @brief Local link shared by queues with the same lifetime. Zero-initialize as down. */
typedef struct {
    esp_amp_queue_link_state_t state; /**< Current local link state. */
} esp_amp_queue_link_t;
#endif

/** @brief Shared descriptor for one ring slot. */
typedef struct esp_amp_queue_desc_t {
    uint32_t addr; /**< Shared payload address. */
    uint16_t len; /**< Payload length in bytes. */
    uint16_t flags; /**< Ring ownership and wrap bits. */
} esp_amp_queue_desc_t;

/** @brief Local RX callback or peer notification function, called with the registered argument. */
typedef int (*esp_amp_queue_cb_t)(void*);

/** @brief Local handle for one ring direction. */
typedef struct esp_amp_queue_t {
    esp_amp_queue_desc_t* desc; /**< Shared descriptor array. */
    uint16_t size; /**< Number of slots. */
    uint16_t free_index; /**< Local reservation cursor. */
    uint16_t used_index; /**< Local completion cursor. */
    uint16_t max_item_size; /**< Capacity per slot in bytes. */
    bool master; /**< True for the sender. */
#if CONFIG_ESP_AMP_SUBCORE_RELOAD
    esp_amp_queue_link_t *link; /**< Optional local lifecycle gate. */
#endif
    esp_amp_queue_cb_t callback_fc; /**< Local RX interrupt callback. */
    esp_amp_queue_cb_t notify_fc; /**< Peer notification after publication. */
    void* priv_data; /**< Callback argument. */
    uint16_t free_flip_counter; /**< Wrap bit for the reservation cursor. */
    uint16_t used_flip_counter; /**< Wrap bit for the completion cursor. */
} esp_amp_queue_t;

/** @brief Nonblocking operations on the local ends of a queue pair. */
typedef struct esp_amp_queue_ops_t {
    int (*q_tx)(esp_amp_queue_t* queue, void* buffer, uint16_t size); /**< Publish a reserved TX slot. */
    int (*q_tx_alloc)(esp_amp_queue_t *queue, void** buffer, uint16_t size); /**< Reserve a TX slot. */
    int (*q_rx)(esp_amp_queue_t* queue, void** buffer, uint16_t* size); /**< Borrow a received slot. */
    int (*q_rx_free)(esp_amp_queue_t *queue, void* buffer); /**< Return a received slot. */
} esp_amp_queue_ops_t;

/** @brief Shared ring layout used by both cores. */
typedef struct esp_amp_queue_conf_t {
    uint16_t queue_size; /**< Number of shared slots. */
    uint16_t max_queue_item_size; /**< Payload capacity per slot in bytes. */
    uint8_t* queue_buffer; /**< Contiguous payload storage. */
    esp_amp_queue_desc_t* queue_desc; /**< Shared descriptor array. */
} esp_amp_queue_conf_t;

/**
 * @brief Directional IDs and notification settings agreed by both cores. Maincore selects the ring sizes.
 */
typedef struct {
    esp_amp_sys_info_id_t main_to_sub_id; /**< SysInfo ID for maincore TX. */
    esp_amp_sys_info_id_t sub_to_main_id; /**< Distinct SysInfo ID for subcore TX. */
    esp_amp_sw_intr_id_t intr_id; /**< Software interrupt shared by both directions. */
    bool notify; /**< Notify the peer after publication. */
#if IS_MAIN_CORE
    uint16_t queue_len; /**< Requested number of slots per ring. */
    uint16_t item_size; /**< Requested bytes per slot, including transport headers. */
#endif
#if CONFIG_ESP_AMP_SUBCORE_RELOAD
    bool reloadable; /**< Track peer attachment and allow ring rebuild. */
#if IS_MAIN_CORE
    esp_amp_sw_intr_handler_t on_ready; /**< Optional maincore ISR callback when the peer attaches to this generation. */
    void *ready_arg; /**< Argument passed to on_ready. */
#endif
#endif
} esp_amp_queue_pair_config_t;

/**
 * @brief Caller-owned TX and RX handles. Zero-initialize once per pair and keep the address stable across
 *     reloads.
 */
typedef struct {
    esp_amp_queue_t tx; /**< Local sending queue. */
    esp_amp_queue_t rx; /**< Local receiving queue. */
    esp_amp_sw_intr_handle_t intr_handle; /**< Local interrupt registration. */
#if CONFIG_ESP_AMP_SUBCORE_RELOAD
    esp_amp_queue_link_t link; /**< Local gate for both rings. */
    esp_amp_queue_conf_t *main_to_sub; /**< Shared maincore TX ring. */
    esp_amp_queue_conf_t *sub_to_main; /**< Shared subcore TX ring. */
    esp_amp_queue_pair_config_t config; /**< Configuration retained for reuse. */
    uint32_t generation; /**< Current ring generation. */
    bool initialized; /**< Local handles are attached. */
#endif
} esp_amp_queue_pair_t;

/**
 * @brief Reserve both rings on maincore or attach to both on subcore, outside interrupt context.
 *
 * For reload, stop the old peer or obtain its release before rebuilding. Maincore TX opens immediately.
 * RX opens on peer attachment.
 * @retval ESP_OK Both rings initialized.
 * @retval ESP_ERR_INVALID_ARG Invalid configuration or incompatible stored layout.
 * @retval ESP_ERR_INVALID_SIZE Unsupported ring size.
 * @retval ESP_ERR_INVALID_STATE Pair or ID in use, or peer state prevents initialization.
 * @retval ESP_ERR_NOT_FOUND Subcore cannot find a ring.
 * @retval ESP_ERR_NO_MEM Insufficient storage or interrupt slots. A failed reservation claims neither ID.
 */
esp_err_t esp_amp_queue_pair_init(esp_amp_queue_pair_t *pair, const esp_amp_queue_pair_config_t *config);

/**
 * @brief Bind one local owner to the RX ring outside interrupt context.
 *
 * The callback receives owner as its argument. Pass NULL as rx_callback to poll. Enabling interrupts
 * schedules packets already queued on an open ring.
 * @return ESP_OK on success, or an argument, state or interrupt allocation error.
 */
esp_err_t esp_amp_queue_pair_bind_rx(esp_amp_queue_pair_t *pair, void *owner, esp_amp_queue_cb_t rx_callback);

/**
 * @brief Detach the current RX owner and its callback outside interrupt context.
 * @return ESP_OK on success, or an error if the owner or pair is invalid.
 */
esp_err_t esp_amp_queue_pair_unbind_rx(esp_amp_queue_pair_t *pair, void *owner);

/**
 * @brief Return an unpublished TX buffer obtained from esp_amp_queue_alloc_try().
 *
 * Finish all writes before returning the buffer once. Works while the queue is open or after closing a
 * managed link.
 * @retval ESP_OK Buffer returned.
 * @retval ESP_ERR_INVALID_ARG Invalid queue, RX queue, or buffer not currently borrowed.
 * @retval ESP_ERR_INVALID_STATE No outstanding TX borrow to return.
 */
esp_err_t esp_amp_queue_release_tx_buffer(esp_amp_queue_t *queue, void *buffer);

#if CONFIG_ESP_AMP_SUBCORE_RELOAD
/**
 * @brief Close a reloadable pair to new local allocations, sends and receives.
 *
 * Passing NULL or a non-reloadable pair is a no-op. Previously borrowed buffers can still be returned.
 */
void esp_amp_queue_pair_close(esp_amp_queue_pair_t *pair);

/**
 * @brief Detach a closed reloadable pair and remove its local interrupt registration.
 *
 * Stop local users and detach the RX owner first. Maincore retains the rings for reuse.
 * @retval ESP_OK Detached.
 * @retval ESP_ERR_NOT_FINISHED Return outstanding buffers, then retry.
 * @retval ESP_ERR_INVALID_STATE Pair is still in use, in the wrong state, or called from an ISR.
 * @retval ESP_ERR_INVALID_ARG NULL pair.
 */
esp_err_t esp_amp_queue_pair_deinit(esp_amp_queue_pair_t *pair);

/**
 * @brief Bind a raw queue to a local link before starting its users.
 *
 * Pass NULL to detach. Keep the link alive until every bound queue has stopped using it.
 */
void esp_amp_queue_bind_link(esp_amp_queue_t *queue, esp_amp_queue_link_t *link);

/**
 * @brief Open or close all local queues bound to this link.
 *
 * Closing rejects new allocations, sends and receives. Release outstanding buffers before ring reset.
 */
void esp_amp_queue_link_set_up(esp_amp_queue_link_t *link, bool up);
#endif

/**
 * @brief Publish a buffer obtained from esp_amp_queue_alloc_try() without waiting.
 *
 * Publication ends the borrow, even if peer notification subsequently fails.
 * @retval ESP_OK Published and notification succeeded if enabled.
 * @retval ESP_AMP_ERR_LINK_DOWN Closed before publication. The sender still owns the buffer.
 * @retval ESP_ERR_NO_MEM Payload exceeds the item size.
 * @retval ESP_ERR_NOT_SUPPORTED Called on an RX queue.
 * @retval ESP_ERR_NOT_ALLOWED No reserved slot available for publication.
 * @retval ESP_ERR_INVALID_ARG Buffer does not belong to this TX queue.
 */
int esp_amp_queue_send_try(esp_amp_queue_t *queue, void* buffer, uint16_t size);

/**
 * @brief Borrow the next RX buffer without waiting. Return it once after the last read.
 * @param queue Local RX queue.
 * @param[out] buffer Borrowed payload address.
 * @param[out] size Payload length in bytes.
 * @retval ESP_OK Received one buffer.
 * @retval ESP_ERR_NOT_FOUND Queue empty.
 * @retval ESP_ERR_NOT_SUPPORTED Called on a TX queue.
 * @retval ESP_AMP_ERR_LINK_DOWN RX closed or awaiting peer attachment. Outputs are NULL and zero.
 */
int esp_amp_queue_recv_try(esp_amp_queue_t *queue, void** buffer, uint16_t* size);

/**
 * @brief Borrow a writable TX buffer without waiting.
 * @param queue Local TX queue.
 * @param[out] buffer Borrowed buffer address.
 * @param size Requested bytes.
 * @retval ESP_OK Buffer reserved.
 * @retval ESP_ERR_NOT_FOUND No free slot.
 * @retval ESP_ERR_NO_MEM Request exceeds the item size.
 * @retval ESP_ERR_NOT_SUPPORTED Called on an RX queue.
 * @retval ESP_AMP_ERR_LINK_DOWN TX closed. The output is NULL.
 */
int esp_amp_queue_alloc_try(esp_amp_queue_t *queue, void** buffer, uint16_t size);

/**
 * @brief Return a borrowed RX buffer after its last read, including after link closure.
 * @retval ESP_OK Buffer returned.
 * @retval ESP_ERR_NOT_SUPPORTED Called on a TX queue.
 * @retval ESP_ERR_NOT_ALLOWED No outstanding RX slot to return.
 * @retval ESP_ERR_INVALID_ARG Buffer does not belong to this RX queue.
 */
int esp_amp_queue_free_try(esp_amp_queue_t *queue, void* buffer);

#if CONFIG_ESP_AMP_SUBCORE_RELOAD && IS_MAIN_CORE
/**
 * @brief Reset a standalone ring and its local cursors using its original configuration.
 *
 * Stop or detach the peer first. Close a managed link, or serialize local access to an unmanaged queue.
 * @retval ESP_OK Reset completed.
 * @retval ESP_ERR_NOT_FINISHED Local buffers are still borrowed. Return them and retry.
 * @retval ESP_ERR_INVALID_STATE Managed link still open.
 * @retval ESP_ERR_INVALID_ARG Queue and configuration do not match.
 */
esp_err_t esp_amp_queue_reset(esp_amp_queue_t *queue, const esp_amp_queue_conf_t *config);
#endif

/**
 * @brief Initialize caller-supplied ring storage before either core attaches.
 * @param queue_conf Receives the shared layout.
 * @param queue_len Number of slots, a power of two.
 * @param queue_item_size Bytes per slot.
 * @param queue_desc Array of queue_len descriptors.
 * @param queue_buffer Storage for queue_len times queue_item_size bytes.
 * @return ESP_OK.
 */
int esp_amp_queue_init_buffer(esp_amp_queue_conf_t* queue_conf, uint16_t queue_len, uint16_t queue_item_size, esp_amp_queue_desc_t* queue_desc, void* queue_buffer);

/**
 * @brief Attach a local queue handle to initialized ring storage.
 * @param queue Caller-owned handle.
 * @param queue_conf Shared ring layout.
 * @param cb_func Optional TX notification or RX interrupt callback.
 * @param priv_data Callback argument.
 * @param is_master True for TX, false for RX.
 * @return ESP_OK.
 */
int esp_amp_queue_create(esp_amp_queue_t* queue, esp_amp_queue_conf_t* queue_conf, esp_amp_queue_cb_t cb_func, void* priv_data, bool is_master);

#if IS_MAIN_CORE
/**
 * @brief Allocate a shared ring by ID and attach the maincore handle.
 * @param queue Caller-owned handle.
 * @param queue_len Requested number of slots.
 * @param queue_item_size Maximum bytes per slot.
 * @param cb_func Optional TX notification or RX interrupt callback.
 * @param priv_data Callback argument.
 * @param is_master True for TX, false for RX.
 * @param sysinfo_id Shared storage ID.
 * @return ESP_OK on success, ESP_ERR_INVALID_ARG for invalid geometry, or ESP_ERR_NO_MEM if reservation
 *     fails.
 */
int esp_amp_queue_main_init(esp_amp_queue_t* queue, uint16_t queue_len, uint16_t queue_item_size, esp_amp_queue_cb_t cb_func, void* priv_data, bool is_master, esp_amp_sys_info_id_t sysinfo_id);
#endif

/**
 * @brief Attach the subcore handle to a ring allocated by the maincore.
 * @param queue Caller-owned handle.
 * @param cb_func Optional TX notification or RX interrupt callback.
 * @param priv_data Callback argument.
 * @param is_master True for TX, false for RX. Choose the opposite role to maincore.
 * @param sysinfo_id Shared storage ID.
 * @return ESP_OK on success, or ESP_ERR_NOT_FOUND if the ring is absent.
 */
int esp_amp_queue_sub_init(esp_amp_queue_t* queue, esp_amp_queue_cb_t cb_func, void* priv_data, bool is_master, esp_amp_sys_info_id_t sysinfo_id);

/**
 * @brief Register the RX queue callback on a local software interrupt.
 * @param queue Local RX queue with a callback.
 * @param sw_intr_id Interrupt signaled by the sender.
 * @param[out] out_handle Receives the registration. Pass NULL for a permanent listener.
 * @retval ESP_OK Registered.
 * @retval ESP_ERR_INVALID_ARG Invalid queue, callback or ID.
 * @retval ESP_ERR_NOT_SUPPORTED Called on a TX queue.
 * @retval ESP_ERR_NOT_FINISHED Interrupt table full. Free a slot and retry.
 */
esp_err_t esp_amp_queue_intr_enable(esp_amp_queue_t *queue, esp_amp_sw_intr_id_t sw_intr_id, esp_amp_sw_intr_handle_t *out_handle);

/** @brief Encode the descriptor availability bit for a wrap counter. */
#define ESP_AMP_QUEUE_AVAILABLE_MASK(bit)                       (uint16_t)((uint16_t)(bit) << 7)
/** @brief Encode the descriptor used bit for a wrap counter. */
#define ESP_AMP_QUEUE_USED_MASK(bit)                            (uint16_t)((uint16_t)(bit) << 15)
/** @brief Test whether a slot is free for the sender in this ring cycle. */
#define ESP_AMP_QUEUE_FLAG_IS_USED(flipCounter, flag)           (((ESP_AMP_QUEUE_AVAILABLE_MASK(1) & (flag)) != ESP_AMP_QUEUE_AVAILABLE_MASK((flipCounter))) && ((ESP_AMP_QUEUE_USED_MASK(1) & (flag)) != ESP_AMP_QUEUE_USED_MASK((flipCounter))))
/** @brief Test whether a slot contains a message for the receiver in this ring cycle. */
#define ESP_AMP_QUEUE_FLAG_IS_AVAILABLE(flipCounter, flag)      (((ESP_AMP_QUEUE_AVAILABLE_MASK(1) & (flag)) == ESP_AMP_QUEUE_AVAILABLE_MASK((flipCounter))) && ((ESP_AMP_QUEUE_USED_MASK(1) & (flag)) != ESP_AMP_QUEUE_USED_MASK((flipCounter))))

#ifdef __cplusplus
}
#endif
