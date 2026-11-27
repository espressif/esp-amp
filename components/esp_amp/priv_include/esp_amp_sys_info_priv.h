/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include "esp_amp_sys_info.h"
#include <stddef.h>
#include "esp_err.h"

/* Directory space consumed by one allocation, including alignment and metadata. */
size_t esp_amp_sys_info_entry_size(uint16_t size);

/* Under the maincore critical section, get the pool space available for an unused ID. */
esp_err_t esp_amp_sys_info_check_id(uint16_t id, esp_amp_sys_info_cap_t cap, size_t *bytes);
