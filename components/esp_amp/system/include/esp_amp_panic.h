/*
 * SPDX-FileCopyrightText: 2025-2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file esp_amp_panic.h
 * @brief Saved subcore panic information.
 */

#include "inttypes.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Capacity of the saved abort message in bytes. */
#define ESP_AMP_PANIC_ABORT_DETAILS_LENGTH 248
/** @brief Capacity of the register dump in 32-bit words. */
#define ESP_AMP_PANIC_REGISTER_DUMP_LENGTH 64
/** @brief Capacity of the stack dump in bytes. */
#define ESP_AMP_PANIC_STACK_DUMP_LENGTH 1024

/** @brief Shared snapshot of the subcore abort reason, registers and stack. */
typedef struct {
    uint32_t is_abort; /**< Nonzero for an explicit abort. */
    uint32_t stack_dump_length; /**< Captured stack bytes. */
    char abort_details[ESP_AMP_PANIC_ABORT_DETAILS_LENGTH]; /**< Saved abort message. */
    uint32_t register_dump[ESP_AMP_PANIC_REGISTER_DUMP_LENGTH]; /**< Saved register words. */
    uint32_t stack_dump[ESP_AMP_PANIC_STACK_DUMP_LENGTH / sizeof(uint32_t)]; /**< Captured stack data. */
} esp_amp_subcore_panic_dump_t;

/** @brief Shared panic record for the current subcore image. */
extern esp_amp_subcore_panic_dump_t *g_esp_amp_subcore_panic_dump;

/** @brief Print the saved subcore registers, stack and abort details. */
void subcore_panic_print(void);

#ifdef __cplusplus
}
#endif
