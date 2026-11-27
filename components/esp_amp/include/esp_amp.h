/*
 * SPDX-FileCopyrightText: 2024-2026 Espressif Systems (Shanghai) CO LTD
*
* SPDX-License-Identifier: Apache-2.0
*/

/**
 * @file esp_amp.h
 * @brief ESP-AMP initialization and public interfaces.
 */

#pragma once

#include "esp_amp_sw_intr.h"
#include "esp_amp_sys_info.h"
#include "esp_amp_event.h"
#include "esp_amp_queue.h"
#include "esp_amp_rpmsg.h"
#include "esp_amp_rpc.h"

#include "esp_amp_env.h"
#include "esp_amp_platform.h"

#if IS_MAIN_CORE
#include "esp_amp_system.h"
#endif

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Initialize ESP-AMP on the calling core before using its services.
 * @return Zero on success, or -1 on failure.
 */
int esp_amp_init(void);

#ifdef __cplusplus
}
#endif
