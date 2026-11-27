/*
 * SPDX-FileCopyrightText: 2024-2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file esp_amp_sys_info.h
 * @brief Shared storage indexed by application ID.
 */

#pragma once

#include "stdint.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Shared storage IDs. Applications use IDs below SYS_INFO_RESERVED_ID. */
typedef enum {
    SYS_INFO_RESERVED_ID = 0xff00, /**< First ID reserved by ESP-AMP. */
    SYS_INFO_RESERVED_ID_EVENT_MAIN,
    SYS_INFO_RESERVED_ID_EVENT_SUB,
    SYS_INFO_RESERVED_ID_RPMSG_MAIN_TO_SUB,
    SYS_INFO_RESERVED_ID_SYSTEM,
    SYS_INFO_RESERVED_ID_PM,
    SYS_INFO_RESERVED_ID_RPMSG_SUB_TO_MAIN,
    SYS_INFO_ID_MAX = 0xffff, /**< Largest representable ID. */
} esp_amp_sys_info_id_t;

/** @brief Memory pool containing a shared entry. */
typedef enum {
    SYS_INFO_CAP_HP = 0, /**< Shared HP memory. */
    SYS_INFO_CAP_RTC = 1, /**< Shared RTC memory for LP subcores. */
} esp_amp_sys_info_cap_t;

/**
 * @brief Reserve shared storage on the maincore for its lifetime.
 * @param info_id Application ID below 0xff00.
 * @param size Requested bytes.
 * @param cap Shared memory pool.
 * @return The shared address, or NULL if the reservation fails.
 */
void *esp_amp_sys_info_alloc(uint16_t info_id, uint16_t size, esp_amp_sys_info_cap_t cap);

/**
 * @brief Look up shared storage from either core.
 * @param info_id Entry ID.
 * @param[out] size Recorded size in bytes on success, or NULL to omit.
 * @param cap Pool in which the entry was allocated.
 * @return The shared address, or NULL if absent.
 */
void *esp_amp_sys_info_get(uint16_t info_id, uint16_t *size, esp_amp_sys_info_cap_t cap);

/**
 * @brief Initialize the shared directory at startup. Reinitializing on maincore discards existing entries.
 * @return Zero on success.
 */
int esp_amp_sys_info_init(void);

/** @brief Print the shared directory for debugging. */
void esp_amp_sys_info_dump(void);

#ifdef __cplusplus
}
#endif
