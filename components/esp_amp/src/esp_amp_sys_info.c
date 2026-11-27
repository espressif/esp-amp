/*
 * SPDX-FileCopyrightText: 2024-2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "esp_attr.h"

#if IS_MAIN_CORE
#include "heap_memory_layout.h"
#endif

#include "esp_amp_sys_info_priv.h"
#include "esp_amp_env.h"
#include "esp_amp_log.h"
#include "esp_amp_mem_priv.h"

#define TAG "sys_info"

#define ESP_AMP_SYS_INFO_ID_MAX 0xffff

#if IS_MAIN_CORE
SOC_RESERVE_MEMORY_REGION(ESP_AMP_HP_SHARED_MEM_START, ESP_AMP_HP_SHARED_MEM_END, esp_amp_shared_mem);
#endif

typedef struct sys_info_header_t {
    uint16_t info_id;
    uint16_t size;                  /* original size in byte */
    struct sys_info_header_t *next; /* offset related to buffer */
} sys_info_header_t;

static sys_info_header_t *const s_esp_amp_sys_info_hp = (sys_info_header_t *)ESP_AMP_HP_SHARED_MEM_POOL_START;
#if CONFIG_ESP_AMP_SUBCORE_TYPE_LP_CORE
static sys_info_header_t *const s_esp_amp_sys_info_rtc = (sys_info_header_t *)ESP_AMP_RTC_SHARED_MEM_POOL_START;
#endif /* CONFIG_ESP_AMP_SUBCORE_TYPE_LP_CORE */

void *IRAM_ATTR esp_amp_sys_info_get(uint16_t info_id, uint16_t *size, esp_amp_sys_info_cap_t cap)
{
    void *buffer = NULL;
    sys_info_header_t *head = s_esp_amp_sys_info_hp;
    if (cap == SYS_INFO_CAP_RTC) {
#if CONFIG_ESP_AMP_SUBCORE_TYPE_LP_CORE
        head = s_esp_amp_sys_info_rtc;
#else
        goto exit;
#endif
    }
    sys_info_header_t *sys_info_entry = __atomic_load_n(&head->next, __ATOMIC_ACQUIRE);
    while (sys_info_entry != NULL) {
        if (sys_info_entry->info_id == info_id) {
            if (size != NULL) {
                *size = sys_info_entry->size;
            }

            buffer = (void *)((uint8_t *)(sys_info_entry) + sizeof(sys_info_header_t));
            ESP_AMP_LOGD(TAG, "get id: %x, size: 0x%x, addr: %p", sys_info_entry->info_id, sys_info_entry->size,
                         buffer);
            goto exit;
        }

        sys_info_entry = __atomic_load_n(&sys_info_entry->next, __ATOMIC_ACQUIRE);
    }

    ESP_AMP_LOGE(TAG, "INFO_ID(0x%x) not found", info_id);
exit:
    return buffer;
}

#if IS_MAIN_CORE
size_t esp_amp_sys_info_entry_size(uint16_t size)
{
    return sizeof(sys_info_header_t) + ((size + 3u) & ~3u);
}

static esp_err_t find_free_space(uint16_t id, esp_amp_sys_info_cap_t cap, sys_info_header_t **tail, size_t *bytes)
{
    sys_info_header_t *entry;
    uintptr_t end;
    switch (cap) {
    case SYS_INFO_CAP_HP:
        entry = s_esp_amp_sys_info_hp;
        end = ESP_AMP_HP_SHARED_MEM_END;
        break;
#if CONFIG_ESP_AMP_SUBCORE_TYPE_LP_CORE
    case SYS_INFO_CAP_RTC:
        entry = s_esp_amp_sys_info_rtc;
        end = ESP_AMP_RTC_SHARED_MEM_POOL_START + ESP_AMP_RTC_SHARED_MEM_POOL_SIZE;
        break;
#endif
    default:
        return ESP_ERR_INVALID_ARG;
    }

    while (entry->next) {
        entry = entry->next;
        if (entry->info_id == id) {
            return ESP_ERR_INVALID_STATE;
        }
    }
    *tail = entry;
    *bytes = end - ((uintptr_t)entry + esp_amp_sys_info_entry_size(entry->size));
    return ESP_OK;
}

esp_err_t esp_amp_sys_info_check_id(uint16_t id, esp_amp_sys_info_cap_t cap, size_t *bytes)
{
    sys_info_header_t *tail;
    return find_free_space(id, cap, &tail, bytes);
}

void *esp_amp_sys_info_alloc(uint16_t info_id, uint16_t size, esp_amp_sys_info_cap_t cap)
{
    sys_info_header_t *tail;
    size_t available;
    esp_amp_env_enter_critical();
    esp_err_t ret = find_free_space(info_id, cap, &tail, &available);
    if (ret == ESP_OK && esp_amp_sys_info_entry_size(size) > available) {
        ret = ESP_ERR_NO_MEM;
    }
    if (ret != ESP_OK) {
        esp_amp_env_exit_critical();
        ESP_AMP_LOGE(TAG, "Cannot allocate ID 0x%x (pool %d, size %u): %s", info_id, cap, size, esp_err_to_name(ret));
        return NULL;
    }
    sys_info_header_t *entry = (void *)((uintptr_t)tail + esp_amp_sys_info_entry_size(tail->size));
    *entry = (sys_info_header_t) {
        .info_id = info_id, .size = size
    };
    __atomic_store_n(&tail->next, entry, __ATOMIC_RELEASE);
    esp_amp_env_exit_critical();
    return entry + 1;
}

#endif /* IS_MAIN_CORE */

int esp_amp_sys_info_init(void)
{
#if IS_MAIN_CORE
    s_esp_amp_sys_info_hp->info_id = ESP_AMP_SYS_INFO_ID_MAX;
    s_esp_amp_sys_info_hp->size = 0;
    s_esp_amp_sys_info_hp->next = NULL;
#if CONFIG_ESP_AMP_SUBCORE_TYPE_LP_CORE
    s_esp_amp_sys_info_rtc->info_id = ESP_AMP_SYS_INFO_ID_MAX;
    s_esp_amp_sys_info_rtc->size = 0;
    s_esp_amp_sys_info_rtc->next = NULL;
#endif /* CONFIG_ESP_AMP_SUBCORE_TYPE_LP_CORE */
#endif /* IS_MAIN_CORE */
    ESP_AMP_LOGI(TAG, "ESP-AMP shared memory (HP RAM): addr=%p, len=%x", s_esp_amp_sys_info_hp,
                 ESP_AMP_HP_SHARED_MEM_POOL_SIZE);
#if CONFIG_ESP_AMP_SUBCORE_TYPE_LP_CORE
    ESP_AMP_LOGI(TAG, "ESP-AMP shared memory (RTC RAM): addr=%p, len=%x", s_esp_amp_sys_info_rtc,
                 ESP_AMP_RTC_SHARED_MEM_POOL_SIZE);
#endif /* CONFIG_ESP_AMP_SUBCORE_TYPE_LP_CORE */
    return 0;
}

void esp_amp_sys_info_dump(void)
{
    ESP_AMP_LOGI("", "====== SYS INFO(%p) ======", s_esp_amp_sys_info_hp);
    ESP_AMP_LOGI("", "ID\t\tSIZE\tADDR");
    sys_info_header_t *sys_info_entry = __atomic_load_n(&s_esp_amp_sys_info_hp->next, __ATOMIC_ACQUIRE);
    while (sys_info_entry != NULL) {
        ESP_AMP_LOGI("", "0x%08x\t0x%u\t%p", sys_info_entry->info_id, sys_info_entry->size,
                     (void *)((uint8_t *)(s_esp_amp_sys_info_hp) + sizeof(sys_info_header_t)));
        sys_info_entry = __atomic_load_n(&sys_info_entry->next, __ATOMIC_ACQUIRE);
    }
#if CONFIG_ESP_AMP_SUBCORE_TYPE_LP_CORE
    ESP_AMP_LOGI("", "====== SYS INFO(%p) ======", s_esp_amp_sys_info_rtc);
    ESP_AMP_LOGI("", "ID\t\tSIZE\tADDR");
    sys_info_entry = __atomic_load_n(&s_esp_amp_sys_info_rtc->next, __ATOMIC_ACQUIRE);
    while (sys_info_entry != NULL) {
        ESP_AMP_LOGI("", "0x%08x\t0x%u\t%p", sys_info_entry->info_id, sys_info_entry->size,
                     (void *)((uint8_t *)(s_esp_amp_sys_info_rtc) + sizeof(sys_info_header_t)));
        sys_info_entry = __atomic_load_n(&sys_info_entry->next, __ATOMIC_ACQUIRE);
    }
#endif
    ESP_AMP_LOGI("", "END\n");
}
