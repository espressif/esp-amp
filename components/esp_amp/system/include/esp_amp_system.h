/*
 * SPDX-FileCopyrightText: 2024-2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file esp_amp_system.h
 * @brief Subcore image loading, execution and recovery.
 */

#pragma once

#if IS_MAIN_CORE
#include <stddef.h>
#include "stdbool.h"
#include "esp_err.h"
#include "esp_partition.h"
#endif

#ifdef __cplusplus
extern "C" {
#endif

#if IS_MAIN_CORE
/**
 * @brief Validate and load the image from a subcore firmware partition.
 *
 * In reload mode, stop the subcore first and serialize load and start on the same maincore task.
 * @return ESP_OK on success, or a partition, image or lifecycle error.
 */
esp_err_t esp_amp_load_subcore_image_from_partition(const esp_partition_t* sub_partition);

/**
 * @brief Validate and load a trusted image from memory.
 *
 * Keep the source readable, unchanged and outside the destination for the entire call. In reload mode,
 * stop first and use the lifecycle task.
 * @param sub_bin Image start.
 * @param size Number of readable bytes.
 * @retval ESP_OK Image loaded.
 * @retval ESP_ERR_INVALID_STATE Loading is disallowed, including a second one-shot write to HP SRAM.
 * @return Invalid image size or layout is rejected before writing.
 */
esp_err_t esp_amp_load_subcore_image_from_buffer(const void *sub_bin, size_t size);

/**
 * @brief Release the subcore to run its loaded image. Wait separately for application readiness.
 * @retval ESP_OK Core released.
 * @retval ESP_ERR_INVALID_STATE Wrong lifecycle state or calling context.
 * @retval ESP_ERR_TIMEOUT P4 bootstrap acknowledgement timed out. CPU1 remains in reset. Retry start.
 * @return LP driver errors propagate to the caller.
 */
esp_err_t esp_amp_start_subcore(void);

/**
 * @brief Stop the subcore and finish pending System queue cleanup.
 *
 * For reload, gate traffic first and serialize stop, load and start on one maincore task. Finish local
 * users and DMA before reusing storage.
 * @retval ESP_OK Stopped, including an already stopped core. Load an image before restarting a previously
 *     running subcore.
 * @retval ESP_ERR_NOT_SUPPORTED P4 one-shot build.
 * @retval ESP_ERR_INVALID_STATE Invalid context or System state.
 * @retval ESP_ERR_TIMEOUT Stop or System dispatch is incomplete. Retry before reusing memory.
 * @retval ESP_FAIL Hardware stop could not be confirmed.
 */
esp_err_t esp_amp_stop_subcore(void);

/**
 * @brief Register the maincore listener for subcore panics.
 * @return Zero on success, or -1 on failure.
 */
int esp_amp_system_panic_init(void);

/**
 * @brief Check whether a subcore panic was recorded.
 *
 * In reload mode the dump survives stop and is cleared before the next successful start.
 * @return True if a panic was recorded.
 */
bool esp_amp_subcore_panic(void);

/** @brief Print the recorded subcore panic using the default handler. */
void esp_amp_subcore_panic_handler_default(void);
#endif

/**
 * @brief Initialize the configured System services on this core.
 * @return Zero on success, or an initialization error.
 */
int esp_amp_system_init(void);

#ifdef __cplusplus
}
#endif
