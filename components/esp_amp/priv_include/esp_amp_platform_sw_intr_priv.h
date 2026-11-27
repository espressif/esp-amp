/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include "sdkconfig.h"

#ifdef __cplusplus
extern "C" {
#endif

void esp_amp_platform_sw_intr_trigger_local(void);

#if IS_MAIN_CORE && CONFIG_ESP_AMP_SUBCORE_RELOAD
/* Clear the hardware pending bits for both AMP SWI directions while the subcore
 * is held and the maincore AMP SWI is masked. */
void esp_amp_platform_sw_intr_clear_pending(void);
#endif

#ifdef __cplusplus
}
#endif
