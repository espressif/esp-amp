/*
 * SPDX-FileCopyrightText: 2024-2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "sdkconfig.h"
#include "esp_err.h"

#define SYSTEM_SERVICE_ID_PRINT 0x0001

#ifdef __cplusplus
extern "C" {
#endif

int esp_amp_system_service_init(void);

#if !IS_MAIN_CORE
/**
 * @brief Create a system service request
 * @note can only be called in subcore
 *
 * @param buf pointer to the buffer to store request data
 * @param max_len The maximum length of the buffer
 */
int esp_amp_system_service_create_request(void **buf, uint16_t *max_len);

/**
 * @brief Send request to maincore
 * @note can only be called in subcore
 *
 * @param id service id
 * @param param buffer pointer to the request data
 * @param param_len The length of the request data
 */
int esp_amp_system_service_send_request(uint16_t id, void* param, uint16_t param_len);

#else

/**
 * @brief Get task handle of esp amp subcore supplicant
 *
 * @note can only be called in maincore
 */
void *esp_amp_system_get_supplicant(void);

#if CONFIG_ESP_AMP_SUBCORE_RELOAD
/* Disable new receives before stopping the subcore. Active callbacks may finish,
 * and a recorded panic can still be reported. Does not wait. */
void esp_amp_system_service_disable_rx(void);

/* With the subcore held, AMP SWI masked and receive disabled, wait for active
 * callbacks and discard queued packets. On timeout leave the queue intact. */
esp_err_t esp_amp_system_service_reset_queue(void);

/* Enable receive before the first start or after a successful queue reset
 * and clearing the old panic record. The subcore stays held and AMP SWI masked. */
void esp_amp_system_service_enable_rx(void);
#endif

#endif

/**
 * @brief Check if the system service is ready
 *
 * @retval true if the system service is ready
 * @retval false if not
 */
bool esp_amp_system_service_is_ready(void);

#ifdef __cplusplus
}
#endif
