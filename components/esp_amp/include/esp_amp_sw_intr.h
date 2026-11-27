/*
 * SPDX-FileCopyrightText: 2024-2026 Espressif Systems (Shanghai) CO LTD
*
* SPDX-License-Identifier: Apache-2.0
*/

/**
 * @file esp_amp_sw_intr.h
 * @brief Local interrupt listeners and peer notification.
 */

#pragma once

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Software interrupt IDs. IDs 0 through 15 are available to applications. */
typedef enum {
    SW_INTR_ID_0 = 0,
    SW_INTR_ID_1,
    SW_INTR_ID_2,
    SW_INTR_ID_3,
    SW_INTR_ID_4,
    SW_INTR_ID_5,
    SW_INTR_ID_6,
    SW_INTR_ID_7,
    SW_INTR_ID_8,
    SW_INTR_ID_9,
    SW_INTR_ID_10,
    SW_INTR_ID_11,
    SW_INTR_ID_12,
    SW_INTR_ID_13,
    SW_INTR_ID_14,
    SW_INTR_ID_15,
    SW_INTR_RESERVED_ID_16,
    SW_INTR_RESERVED_ID_17,
    SW_INTR_RESERVED_ID_18,
    SW_INTR_RESERVED_ID_19,
    SW_INTR_RESERVED_ID_20,
    SW_INTR_RESERVED_ID_21,
    SW_INTR_RESERVED_ID_22,
    SW_INTR_RESERVED_ID_23,
    SW_INTR_RESERVED_ID_24,
    SW_INTR_RESERVED_ID_25,
    SW_INTR_RESERVED_ID_26,
    SW_INTR_RESERVED_ID_SYS_SVC,
    SW_INTR_RESERVED_ID_PANIC,
    SW_INTR_RESERVED_ID_RPMSG,
    SW_INTR_RESERVED_ID_EVENT,
    SW_INTR_ID_MAX = 31,
} esp_amp_sw_intr_id_t;

/**
 * @brief Interrupt callback receiving the registered argument. Return nonzero to request a FreeRTOS task
 *     switch.
 */
typedef int (* esp_amp_sw_intr_handler_t)(void *arg);

/** @brief Handle for one local interrupt registration, valid until removal. */
typedef struct esp_amp_sw_intr_registration *esp_amp_sw_intr_handle_t;

/**
 * @brief Register one local interrupt callback. Each call creates a separate registration.
 * @param intr_id Interrupt to listen for.
 * @param handler Function to call in interrupt context.
 * @param arg Callback context. Keep it valid until the registration ends.
 * @param[out] out_handle Receives the handle on success or NULL on failure. Pass NULL for a permanent
 *     listener.
 * @retval ESP_OK Registered.
 * @retval ESP_ERR_INVALID_ARG Invalid ID or NULL handler.
 * @retval ESP_ERR_NO_MEM Listener table full.
 */
esp_err_t esp_amp_sw_intr_add_handler(esp_amp_sw_intr_id_t intr_id, esp_amp_sw_intr_handler_t handler, void *arg,
                                      esp_amp_sw_intr_handle_t *out_handle);

/**
 * @brief Remove one registration outside interrupt context on the registering core.
 *
 * Passing NULL is a no-op. On return the handle expires and no callback from this registration is running or
 * can start.
 */
void esp_amp_sw_intr_delete_handler(esp_amp_sw_intr_handle_t handle);

/** @brief Signal the given software interrupt on the peer core. */
void esp_amp_sw_intr_trigger(esp_amp_sw_intr_id_t intr_id);

/** @brief Print the local interrupt registrations. */
void esp_amp_sw_intr_handler_dump(void);

/**
 * @brief Install and enable software interrupts on this core.
 * @return Zero on success, or an installation error.
 */
int esp_amp_sw_intr_init(void);

#ifdef __cplusplus
}
#endif
