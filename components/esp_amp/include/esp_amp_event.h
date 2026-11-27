/*
 * SPDX-FileCopyrightText: 2024-2026 Espressif Systems (Shanghai) CO LTD
*
* SPDX-License-Identifier: Apache-2.0
*/

/**
 * @file esp_amp_event.h
 * @brief Shared event bits and local FreeRTOS bindings.
 */

#pragma once

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Set the bits in bit_mask for the shared event identified by sysinfo_id and notify the peer.
 * @return Bits present before the update.
 */
uint32_t esp_amp_event_notify_by_id(uint16_t sysinfo_id, uint32_t bit_mask);

#if IS_MAIN_CORE
/** @brief Set bits in the default event for the peer. See esp_amp_event_notify_by_id(). */
#define esp_amp_event_notify(bit_mask) \
    esp_amp_event_notify_by_id(SYS_INFO_RESERVED_ID_EVENT_MAIN, bit_mask)
#else
/** @brief Set bits in the default event for the peer. See esp_amp_event_notify_by_id(). */
#define esp_amp_event_notify(bit_mask) \
    esp_amp_event_notify_by_id(SYS_INFO_RESERVED_ID_EVENT_SUB, bit_mask)
#endif /* IS_MAIN_CORE */

/**
 * @brief Wait for selected event bits from the peer.
 * @param sysinfo_id Event storage ID.
 * @param bit_mask Bits of interest.
 * @param clear_on_exit Clear matching bits on a successful wait.
 * @param wait_for_all True to require every selected bit, false for any bit.
 * @param timeout Maximum wait in milliseconds. On FreeRTOS, UINT32_MAX waits indefinitely.
 * @return Observed bits before clearing. Check the mask to determine whether the wait succeeded.
 */
uint32_t esp_amp_event_wait_by_id(uint16_t sysinfo_id, uint32_t bit_mask, bool clear_on_exit, bool wait_for_all, uint32_t timeout);

#if IS_MAIN_CORE
/** @brief Wait for bits in the default incoming event. See esp_amp_event_wait_by_id(). */
#define esp_amp_event_wait(bit_mask, clear_on_exit, wait_for_all, timeout) \
    esp_amp_event_wait_by_id(SYS_INFO_RESERVED_ID_EVENT_SUB, bit_mask, clear_on_exit, wait_for_all, timeout)
#else
/** @brief Wait for bits in the default incoming event. See esp_amp_event_wait_by_id(). */
#define esp_amp_event_wait(bit_mask, clear_on_exit, wait_for_all, timeout) \
    esp_amp_event_wait_by_id(SYS_INFO_RESERVED_ID_EVENT_MAIN, bit_mask, clear_on_exit, wait_for_all, timeout)
#endif /* IS_MAIN_CORE */

#if IS_ENV_BM
/** @brief Check the specified event bits on bare metal with a zero timeout. */
#define esp_amp_event_poll_by_id(sysinfo_id, bit_mask, clear_on_exit, wait_for_all) \
    esp_amp_event_wait_by_id(sysinfo_id, bit_mask, clear_on_exit, wait_for_all, 0)

/** @brief Check the default incoming event on bare metal with a zero timeout. */
#define esp_amp_event_poll(bit_mask, clear_on_exit, wait_for_all) \
    esp_amp_event_wait_by_id(SYS_INFO_RESERVED_ID_EVENT_MAIN, bit_mask, clear_on_exit, wait_for_all, 0)
#endif /* IS_ENV_BM */

/**
 * @brief Clear selected event bits on the receiving core.
 * @return Bits present before clearing.
 */
uint32_t esp_amp_event_clear_by_id(uint16_t sysinfo_id, uint32_t bit_mask);

#if !IS_ENV_BM
/**
 * @brief Bind a shared event ID to a local FreeRTOS EventGroup, replacing any prior binding.
 *
 * Keep the old group alive until its waiters and queued timer-task deliveries finish.
 * @return Zero on success, or -1 if binding fails.
 */
int esp_amp_event_bind_handle(uint16_t sysinfo_id, void *event_handle);
#endif

#if !IS_ENV_BM
/**
 * @brief Remove the local FreeRTOS binding for an event ID.
 *
 * Previously queued timer-task deliveries and waiters still need the old group.
 */
void esp_amp_event_unbind_handle(uint16_t sysinfo_id);
#endif

#if IS_MAIN_CORE
/**
 * @brief Allocate shared event bits on the maincore before starting the subcore.
 * @return Zero on success, or -1 if allocation fails.
 */
int esp_amp_event_create(uint16_t sysinfo_id);
#endif /* IS_MAIN_CORE */

#if !IS_ENV_BM
/** @brief Print local FreeRTOS EventGroup bindings. */
void esp_amp_event_table_dump(void);
#endif /* IS_ENV_BM */

/**
 * @brief Initialize the default event bits for this core.
 * @return Zero on success, or -1 on failure.
 */
int esp_amp_event_init(void);

#ifdef __cplusplus
}
#endif
