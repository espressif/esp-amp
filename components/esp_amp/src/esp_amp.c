/*
 * SPDX-FileCopyrightText: 2024-2026 Espressif Systems (Shanghai) CO LTD
*
* SPDX-License-Identifier: Apache-2.0
*/

#include "esp_amp.h"
#include "esp_amp_system.h"

int esp_amp_init(void)
{
    if (esp_amp_sw_intr_init() != 0 || esp_amp_sys_info_init() != 0 || esp_amp_system_init() != 0) {
        return -1;
    }
    return esp_amp_event_init();
}
