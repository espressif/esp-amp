/*
 * SPDX-FileCopyrightText: 2025-2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file esp_amp_pm.h
 * @brief Subcore control of automatic maincore light sleep.
 */

#pragma once

#include "sdkconfig.h"

#ifdef __cplusplus
extern "C" {
#endif

#if CONFIG_ESP_AMP_SYSTEM_AUTO_LIGHT_SLEEP_SUPPORT_ENABLE && !IS_MAIN_CORE
/** @brief Keep the maincore awake while the subcore accesses shared HP resources. Calls may nest. */
void esp_amp_system_pm_subcore_skip_light_sleep_enter(void);

/** @brief Release one matching subcore light-sleep hold. */
void esp_amp_system_pm_subcore_skip_light_sleep_exit(void);

/** @brief Keep the maincore awake for subcore access when automatic light-sleep support is enabled. */
#define ESP_AMP_PM_SKIP_LIGHT_SLEEP_ENTER() do { esp_amp_system_pm_subcore_skip_light_sleep_enter(); } while (0)
/** @brief Release the matching light-sleep hold. */
#define ESP_AMP_PM_SKIP_LIGHT_SLEEP_EXIT() do { esp_amp_system_pm_subcore_skip_light_sleep_exit(); } while (0)
#else /* !CONFIG_ESP_AMP_SYSTEM_AUTO_LIGHT_SLEEP_SUPPORT_ENABLE || IS_MAIN_CORE */
/** @brief Keep the maincore awake for subcore access when automatic light-sleep support is enabled. */
#define ESP_AMP_PM_SKIP_LIGHT_SLEEP_ENTER() do { } while (0)
/** @brief Release the matching light-sleep hold. */
#define ESP_AMP_PM_SKIP_LIGHT_SLEEP_EXIT() do { } while (0)
#endif /* CONFIG_ESP_AMP_SYSTEM_AUTO_LIGHT_SLEEP_SUPPORT_ENABLE && !IS_MAIN_CORE */

#ifdef __cplusplus
}
#endif
