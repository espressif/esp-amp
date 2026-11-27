/*
 * SPDX-FileCopyrightText: 2024-2026 Espressif Systems (Shanghai) CO LTD
*
* SPDX-License-Identifier: Apache-2.0
*/

/**
 * @file esp_amp_platform.h
 * @brief Platform timing, interrupts and memory ordering.
 */

#pragma once

#include "stdint.h"
#include "esp_amp_arch.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Read the local hardware thread ID. */
static inline int esp_amp_platform_get_core_id(void)
{
    return esp_amp_arch_get_core_id();
}

/** @brief Busy-wait for the specified number of milliseconds. */
void esp_amp_platform_delay_ms(uint32_t time);

/** @brief Busy-wait for the specified number of microseconds. */
void esp_amp_platform_delay_us(uint32_t time);

/**
 * @brief Read the local clock in milliseconds. Timestamps can differ between cores.
 *
 * The LP clock stops during CPU sleep. The HP subcore system timer is independent of CPU frequency.
 */
int64_t esp_amp_platform_get_time_ms(void);

/** @brief Disable local interrupts. Use esp_amp_env_enter_critical() for nested critical sections. */
void esp_amp_platform_intr_disable(void);

/** @brief Enable local interrupts. Use esp_amp_env_exit_critical() to leave a critical section. */
void esp_amp_platform_intr_enable(void);

/** @brief Enable the local inter-core interrupt. */
void esp_amp_platform_sw_intr_enable(void);

/** @brief Mask the local inter-core interrupt. */
void esp_amp_platform_sw_intr_disable(void);

/**
 * @brief Install the local inter-core interrupt handler.
 * @return Zero on success, or a platform error.
 */
int esp_amp_platform_sw_intr_install(void);

/** @brief Raise the inter-core interrupt on the peer. */
void esp_amp_platform_sw_intr_trigger(void);

/** @brief Clear the local hardware interrupt raised by the peer. */
void esp_amp_platform_sw_intr_clear(void);

/** @brief Order memory accesses on this core. */
static inline void esp_amp_platform_memory_barrier(void)
{
    esp_amp_arch_memory_barrier();
}

#ifdef __cplusplus
}
#endif
