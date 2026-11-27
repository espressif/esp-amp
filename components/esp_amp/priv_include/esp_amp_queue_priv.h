/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include "esp_amp_queue.h"

#if IS_MAIN_CORE
void esp_amp_queue_reset_buffer(const esp_amp_queue_conf_t *config);
/* Reserve ring storage under each ID, including optional bytes after the payload area. */
typedef struct {
    esp_amp_sys_info_id_t id;
    bool main_tx;
    uint16_t trailer_size;
    esp_amp_queue_conf_t *config;
} esp_amp_queue_storage_request_t;

esp_err_t esp_amp_queue_alloc_storage(esp_amp_queue_storage_request_t *rings, size_t count, uint16_t len, uint16_t item_size);
#endif
