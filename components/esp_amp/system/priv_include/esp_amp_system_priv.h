/*
 * SPDX-FileCopyrightText: 2024-2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <stdint.h>
#include "sdkconfig.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#if IS_MAIN_CORE
/**
 * Initialize esp amp panic
 *
 * @retval 0 if successful
 * @retval -1 if failed
 */
int esp_amp_system_panic_init(void);

#if CONFIG_ESP_AMP_SUBCORE_TYPE_HP_CORE || CONFIG_ESP_AMP_SUBCORE_RELOAD
/* Zero until an image is loaded. HP boots at this address. LP boots at its fixed
 * reset vector and uses only the nonzero check to allow start after load. */
extern uint32_t esp_amp_loaded_image_entry;
#endif

#if CONFIG_ESP_AMP_SUBCORE_RELOAD
/* Check task context, System initialization, and that the subcore is held
 * with cleanup complete. The application serializes lifecycle calls. */
esp_err_t esp_amp_subcore_check_stopped(void);
#endif

#endif

#ifdef __cplusplus
}
#endif
