/*
 * SPDX-FileCopyrightText: 2024-2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "esp_amp_log.h"
#include "esp_amp_platform.h"
#include "esp_amp_platform_sw_intr_priv.h"
#include "esp_amp_mem_priv.h"
#include "esp_amp_sw_intr_priv.h"
#include "esp_amp_env.h"
#include "esp_amp_pm.h"

#if !IS_ENV_BM
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#endif

static const DRAM_ATTR char TAG[] = "sw_intr";

static struct esp_amp_sw_intr_registration {
    esp_amp_sw_intr_id_t intr_id;
    esp_amp_sw_intr_handler_t handler;
    void *arg;
} sw_intr_handlers[ESP_AMP_SW_INTR_HANDLER_TABLE_LEN];
static esp_amp_sw_intr_st_t *s_sw_intr_st = (esp_amp_sw_intr_st_t *)ESP_AMP_SW_INTR_BIT_ADDR;

#if IS_MAIN_CORE && CONFIG_ESP_AMP_SUBCORE_RELOAD
uint32_t esp_amp_sw_intr_clear_pending(void)
{
    uint32_t pending = atomic_exchange(&s_sw_intr_st->main_core_sw_intr_st, 0);
    atomic_store(&s_sw_intr_st->sub_core_sw_intr_st, 0);
    esp_amp_platform_sw_intr_clear_pending();
    return pending;
}
#endif

esp_err_t esp_amp_sw_intr_add_handler(esp_amp_sw_intr_id_t intr_id, esp_amp_sw_intr_handler_t handler, void *arg,
                                      esp_amp_sw_intr_handle_t *out_handle)
{
    if (out_handle) {
        *out_handle = NULL;
    }
    if ((unsigned)intr_id > SW_INTR_ID_MAX || !handler) {
        return ESP_ERR_INVALID_ARG;
    }

    esp_amp_env_enter_critical();
    for (size_t i = 0; i < ESP_AMP_SW_INTR_HANDLER_TABLE_LEN; i++) {
        struct esp_amp_sw_intr_registration *slot = &sw_intr_handlers[i];
        if (!slot->handler) {
            slot->intr_id = intr_id;
            slot->arg = arg;
            slot->handler = handler;
            if (out_handle) {
                *out_handle = slot;
            }
            esp_amp_env_exit_critical();
            return ESP_OK;
        }
    }
    esp_amp_env_exit_critical();
    return ESP_ERR_NO_MEM;
}

void esp_amp_sw_intr_delete_handler(esp_amp_sw_intr_handle_t handle)
{
    uintptr_t addr = (uintptr_t)handle;
    uintptr_t base = (uintptr_t)sw_intr_handlers;
    uintptr_t end = (uintptr_t)(sw_intr_handlers + ESP_AMP_SW_INTR_HANDLER_TABLE_LEN);
    if (!handle || addr < base || addr >= end || (addr - base) % sizeof(*sw_intr_handlers) != 0) {
        return;
    }
    esp_amp_env_enter_critical();
    handle->handler = NULL;
    esp_amp_env_exit_critical();
}

void esp_amp_sw_intr_trigger_local(esp_amp_sw_intr_id_t id)
{
    assert((unsigned)id <= SW_INTR_ID_MAX);
    assert(s_sw_intr_st != NULL);

    ESP_AMP_PM_SKIP_LIGHT_SLEEP_ENTER();

#if IS_MAIN_CORE
    atomic_fetch_or(&s_sw_intr_st->main_core_sw_intr_st, BIT(id));
#else
    atomic_fetch_or(&s_sw_intr_st->sub_core_sw_intr_st, BIT(id));
#endif
    esp_amp_platform_sw_intr_trigger_local();

    ESP_AMP_PM_SKIP_LIGHT_SLEEP_EXIT();
}

void esp_amp_sw_intr_trigger(esp_amp_sw_intr_id_t intr_id)
{
    assert((int)intr_id <= (int)SW_INTR_ID_MAX);

    /* must be initialized */
    assert(s_sw_intr_st != NULL);

    ESP_AMP_PM_SKIP_LIGHT_SLEEP_ENTER();

#if IS_MAIN_CORE
    atomic_fetch_or(&(s_sw_intr_st->sub_core_sw_intr_st), BIT(intr_id));
#else
    atomic_fetch_or(&(s_sw_intr_st->main_core_sw_intr_st), BIT(intr_id));
#endif
    esp_amp_platform_sw_intr_trigger();

    ESP_AMP_PM_SKIP_LIGHT_SLEEP_EXIT();
}

void esp_amp_sw_intr_handler_dump(void)
{
    ESP_AMP_LOGI("", "=== SW INTR TABLE[%d] ===", ESP_AMP_SW_INTR_HANDLER_TABLE_LEN);
    ESP_AMP_LOGI("", "ID\t\tHANDLER");
    for (int i = 0; i < ESP_AMP_SW_INTR_HANDLER_TABLE_LEN; i++) {
        if (sw_intr_handlers[i].handler) {
            ESP_AMP_LOGI("", "%d\t\t%p", sw_intr_handlers[i].intr_id, sw_intr_handlers[i].handler);
        }
    }
    ESP_AMP_LOGI("", "END\n");
}

int esp_amp_sw_intr_init(void)
{
    if (s_sw_intr_st == NULL) {
        return -1;
    }

#if IS_MAIN_CORE
    atomic_init(&s_sw_intr_st->main_core_sw_intr_st, 0);
    atomic_init(&s_sw_intr_st->sub_core_sw_intr_st, 0);
#endif

    int ret = esp_amp_platform_sw_intr_install();
    if (ret == 0) {
        esp_amp_platform_sw_intr_enable();
#if IS_ENV_BM
        esp_amp_platform_intr_enable(); /* enable global interrupt */
#endif
    }
    return ret;
}

void esp_amp_sw_intr_handler(void)
{
#if !IS_ENV_BM
    bool need_yield = false;
#endif
    int unprocessed = 0;

    ESP_AMP_PM_SKIP_LIGHT_SLEEP_ENTER();

#if IS_MAIN_CORE
    ESP_AMP_DRAM_LOGD(TAG, "Received software interrupt from subcore\n");
    while (!atomic_compare_exchange_weak(&s_sw_intr_st->main_core_sw_intr_st, &unprocessed, 0))
        ;
#else
    ESP_AMP_DRAM_LOGD(TAG, "Received software interrupt from maincore\n");
    while (!atomic_compare_exchange_weak(&s_sw_intr_st->sub_core_sw_intr_st, &unprocessed, 0))
        ;
#endif
    ESP_AMP_DRAM_LOGD(TAG, "sw_intr_st at %p, unprocessed=0x%x\n", s_sw_intr_st, (unsigned)unprocessed);

    while (unprocessed) {
        for (int i = 0; i < ESP_AMP_SW_INTR_HANDLER_TABLE_LEN; i++) {
            /* intr_id matches unprocessed bit */
            if (unprocessed & BIT(sw_intr_handlers[i].intr_id)) {
                if (sw_intr_handlers[i].handler) {
                    ESP_AMP_DRAM_LOGD(TAG, "executing handler(%p)", sw_intr_handlers[i].handler);
#if !IS_ENV_BM
                    need_yield |= sw_intr_handlers[i].handler(sw_intr_handlers[i].arg);
#else
                    sw_intr_handlers[i].handler(sw_intr_handlers[i].arg);
#endif
                }
            }
        }
        /* clear all interrupt bit */
        unprocessed = 0;
#if IS_MAIN_CORE
        while (!atomic_compare_exchange_weak(&s_sw_intr_st->main_core_sw_intr_st, &unprocessed, 0))
            ;
#else
        while (!atomic_compare_exchange_weak(&s_sw_intr_st->sub_core_sw_intr_st, &unprocessed, 0))
            ;
#endif
    }

    ESP_AMP_PM_SKIP_LIGHT_SLEEP_EXIT();

#if !IS_ENV_BM
    portYIELD_FROM_ISR(need_yield);
#endif
}
