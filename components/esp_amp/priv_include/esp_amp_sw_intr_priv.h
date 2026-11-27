/*
 * SPDX-FileCopyrightText: 2024-2026 Espressif Systems (Shanghai) CO LTD
*
* SPDX-License-Identifier: Apache-2.0
*/

#pragma once

#ifdef __cplusplus
#include <atomic>
using std::atomic_int;
#else
#include <stdatomic.h>
#endif

#include "riscv/rv_utils.h"
#include "esp_amp_sw_intr.h"

#ifdef __cplusplus
extern "C" {
#endif

#define ESP_AMP_SW_INTR_HANDLER_TABLE_LEN CONFIG_ESP_AMP_SW_INTR_HANDLER_TABLE_LEN

typedef struct {
    atomic_int main_core_sw_intr_st;
    atomic_int sub_core_sw_intr_st;
} esp_amp_sw_intr_st_t;

#if IS_MAIN_CORE && CONFIG_ESP_AMP_SUBCORE_RELOAD
/* With the subcore held and the maincore AMP SWI masked, discard old notifications
 * in shared memory and hardware. Return the pending maincore interrupt bits. */
uint32_t esp_amp_sw_intr_clear_pending(void);
#endif

void esp_amp_sw_intr_trigger_local(esp_amp_sw_intr_id_t id);

#ifdef __cplusplus
}
#endif
