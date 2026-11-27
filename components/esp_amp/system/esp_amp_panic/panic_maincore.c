/*
 * SPDX-FileCopyrightText: 2024-2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "sdkconfig.h"
#include "stdint.h"
#include <stdatomic.h>
#include "string.h"
#include "stdio.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "heap_memory_layout.h"

#include "esp_amp_system.h"
#include "esp_amp_system_priv.h"
#include "esp_amp_mem_priv.h"
#include "esp_amp_sw_intr.h"
#include "esp_amp_panic.h"
#include "esp_amp_panic_priv.h"
#include "esp_amp_service.h"
#include "esp_amp_platform.h"

#define PANIC_DUMP_START_ADDR ESP_AMP_HP_SHARED_MEM_END
#define PANIC_DUMP_MAX_LEN   0x1000
#define PANIC_DUMP_END_ADDR (PANIC_DUMP_START_ADDR + PANIC_DUMP_MAX_LEN)

SOC_RESERVE_MEMORY_REGION((intptr_t)(PANIC_DUMP_START_ADDR), (intptr_t)(PANIC_DUMP_END_ADDR), subcore_panic);

static atomic_bool s_subcore_panicked;

static int mute_vprintf(const char *, va_list)
{
    return 0;
}

/**
 * @brief default panic handler for subcore
 */
void esp_amp_subcore_panic_handler(void)
__attribute__((weak, alias("esp_amp_subcore_panic_handler_default")));

void esp_amp_subcore_panic_handler_default(void)
{
#if CONFIG_ESP_CONSOLE_NONE
    return;
#endif
    /* mute maincore log */
    vprintf_like_t orig_vprintf = esp_log_set_vprintf(mute_vprintf);

    /* The supplicant runs in task context and uses the configured IDF console. */
    subcore_panic_print();
    fflush(stdout);

    /* re-enable maincore log */
    esp_log_set_vprintf(orig_vprintf);
}

static IRAM_ATTR int on_subcore_panic_interrupt(void* arg)
{
    atomic_store(&s_subcore_panicked, true);

    /* disable further interrupts */
    esp_amp_platform_sw_intr_disable();

    /* In reload mode the maincore lifecycle task owns the checked stop. */
#if !CONFIG_ESP_AMP_SUBCORE_RELOAD
    esp_amp_stop_subcore();
#endif

    /* notify subcore supplicant */
    TaskHandle_t supplicant = (TaskHandle_t)esp_amp_system_get_supplicant();
    if (supplicant == NULL) {
        return 0;
    }

    int need_yield = 0;
    xTaskNotifyFromISR(supplicant, 0, eNoAction, &need_yield);
    portYIELD_FROM_ISR(need_yield);
    return 0;
}

bool esp_amp_subcore_panic(void)
{
    return atomic_load(&s_subcore_panicked);
}

#if CONFIG_ESP_AMP_SUBCORE_RELOAD
void esp_amp_panic_record_pending(void)
{
    atomic_store(&s_subcore_panicked, true);
}

void esp_amp_panic_clear_record(void)
{
    memset(g_esp_amp_subcore_panic_dump, 0, sizeof(*g_esp_amp_subcore_panic_dump));
    atomic_store(&s_subcore_panicked, false);
}
#endif

int esp_amp_system_panic_init(void)
{
    return esp_amp_sw_intr_add_handler(SW_INTR_RESERVED_ID_PANIC, on_subcore_panic_interrupt, NULL, NULL) == ESP_OK ? 0 : -1;
}
