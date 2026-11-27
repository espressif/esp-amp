/*
 * SPDX-FileCopyrightText: 2024-2026 Espressif Systems (Shanghai) CO LTD
*
* SPDX-License-Identifier: Apache-2.0
*/

/**
 * @file esp_amp_env.h
 * @brief Execution context, critical sections and local RTOS queues.
 */

#pragma once

#include "stdint.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Enter a nestable local critical section. Pair each call with esp_amp_env_exit_critical(). */
void esp_amp_env_enter_critical(void);

/** @brief Leave one nesting level of the local critical section. */
void esp_amp_env_exit_critical(void);

/**
 * @brief Test whether the caller is in an interrupt handler.
 * @return Nonzero in interrupt context, zero otherwise.
 */
int esp_amp_env_in_isr(void);

/**
 * @brief Create a local FreeRTOS queue of fixed-size items.
 * @param[out] queue Receives the queue handle.
 * @param queue_len Number of items.
 * @param item_size Bytes per item.
 * @return Zero on success, or -1 on allocation failure.
 */
int esp_amp_env_queue_create(void **queue, uint32_t queue_len, uint32_t item_size);

/**
 * @brief Copy one item into a local FreeRTOS queue.
 * @param queue Queue handle.
 * @param data Item to copy.
 * @param timeout_ms Maximum wait in milliseconds. ISR calls never wait.
 * @return Zero on success, or -1 if the item could not be queued.
 */
int esp_amp_env_queue_send(void *queue, void *data, uint32_t timeout_ms);

/**
 * @brief Copy one item out of a local FreeRTOS queue.
 * @param queue Queue handle.
 * @param[out] data Destination for one item.
 * @param timeout_ms Maximum wait in milliseconds. ISR calls never wait.
 * @return Zero on success, or -1 if no item was received.
 */
int esp_amp_env_queue_recv(void *queue, void *data, uint32_t timeout_ms);

/** @brief Delete a local FreeRTOS queue. */
void esp_amp_env_queue_delete(void *queue);

#ifdef __cplusplus
}
#endif
