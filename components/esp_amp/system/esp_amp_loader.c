/*
 * SPDX-FileCopyrightText: 2024-2026 Espressif Systems (Shanghai) CO LTD
*
* SPDX-License-Identifier: Apache-2.0
*/

#include "sdkconfig.h"
#include "soc/soc.h"
#include "esp_app_desc.h"
#include "hal/misc.h"
#include "esp_err.h"
#include "esp_assert.h"
#include "esp_partition.h"
#include "esp_image_format.h"
#include "esp_heap_caps_init.h"
#include "spi_flash_mmap.h"
#include "heap_memory_layout.h"

#if CONFIG_ESP_AMP_SUBCORE_TYPE_LP_CORE
#include "ulp_lp_core.h"
#include "ulp_lp_core_memory_shared.h"
#include "ulp_lp_core_lp_timer_shared.h"
#endif /* CONFIG_ESP_AMP_SUBCORE_TYPE_LP_CORE */

#include "esp_amp.h"
#include "esp_amp_log.h"
#include "esp_amp_system.h"
#include "esp_amp_mem_priv.h"
#include "esp_amp_system_priv.h"

#if CONFIG_ESP_AMP_SUBCORE_TYPE_LP_CORE
#if ESP_ROM_HAS_LP_ROM
extern uint32_t _rtc_ulp_memory_start;
static uint32_t *ulp_base_address = (uint32_t *) &_rtc_ulp_memory_start;
#else
static uint32_t *ulp_base_address = RTC_SLOW_MEM;
#endif

#define ULP_RESET_HANDLER_ADDR (intptr_t)(ulp_base_address + 0x80 / 4)
#endif

const static char *TAG = "esp-amp-loader";

#if !CONFIG_ESP_AMP_SUBCORE_BUILD_TYPE_PURE_RTC_RAM_APP && !CONFIG_ESP_AMP_SUBCORE_RELOAD
/* After the first write, a second load could overwrite the live image or SRAM returned to the maincore heap. */
static bool s_can_load_into_hp_sram = true;
#endif

#if CONFIG_IDF_TARGET_ESP32P4 && CONFIG_ESP_AMP_SUBCORE_TYPE_HP_CORE
/* CPU1 completes ROM startup early, then inherits this stack at application
 * entry until _start switches sp. Keep it out of the heap through that handoff,
 * including the first C call in _start. It sits immediately above CPU0's stack.
 */
#if defined(SOC_ROM_STACK_START_REV2) && !CONFIG_ESP32P4_SELECTS_REV_LESS_V3
#define ESP_AMP_CPU1_ROM_STACK_BOTTOM SOC_ROM_STACK_START_REV2
#else
#define ESP_AMP_CPU1_ROM_STACK_BOTTOM SOC_ROM_STACK_START
#endif
SOC_RESERVE_MEMORY_REGION(ESP_AMP_CPU1_ROM_STACK_BOTTOM,
                          ESP_AMP_CPU1_ROM_STACK_BOTTOM + SOC_ROM_STACK_SIZE, subcore_rom_stack);
#endif

#if !CONFIG_ESP_AMP_SUBCORE_BUILD_TYPE_PURE_RTC_RAM_APP
SOC_RESERVE_MEMORY_REGION((intptr_t)(SUBCORE_USE_HP_MEM_START), (intptr_t)(SUBCORE_USE_HP_MEM_END), subcore_use);
#endif

static void show_sub_app_info(const esp_app_desc_t *app_desc)
{
    ESP_AMP_LOGI(TAG, "Subcore App Info:");
    if (app_desc->project_name[0]) {
        ESP_AMP_LOGI(TAG, "Project name:     %.*s", (int)sizeof(app_desc->project_name), app_desc->project_name);
    }
    if (app_desc->version[0]) {
        ESP_AMP_LOGI(TAG, "App version:      %.*s", (int)sizeof(app_desc->version), app_desc->version);
    }
    ESP_AMP_LOGI(TAG, "Secure version:   %" PRIu32, app_desc->secure_version);
    if (app_desc->date[0]) {
        ESP_AMP_LOGI(TAG, "Compile time:     %.*s %.*s", (int)sizeof(app_desc->date), app_desc->date,
                     (int)sizeof(app_desc->time), app_desc->time);
    }
    ESP_AMP_LOGI(TAG, "ESP-IDF:          %.*s", (int)sizeof(app_desc->idf_ver), app_desc->idf_ver);
}

static const struct {
    uintptr_t start;
    uintptr_t end;
} image_regions[] = {
#if CONFIG_ESP_AMP_SUBCORE_TYPE_LP_CORE
    {RTC_MEM_START, ESP_AMP_RTC_SHARED_MEM_POOL_START},
#endif
#if !CONFIG_ESP_AMP_SUBCORE_BUILD_TYPE_PURE_RTC_RAM_APP
    {SUBCORE_USE_HP_MEM_START, SUBCORE_USE_HP_MEM_END},
#endif
};

static bool segment_fits_load_region(uintptr_t addr, size_t size)
{
    for (size_t i = 0; i < sizeof(image_regions) / sizeof(image_regions[0]); i++) {
        if (addr >= image_regions[i].start && addr < image_regions[i].end &&
                size <= image_regions[i].end - addr) {
            return true;
        }
    }
    return false;
}

typedef struct {
    uint32_t entry;
#if !CONFIG_ESP_AMP_SUBCORE_BUILD_TYPE_PURE_RTC_RAM_APP && !CONFIG_ESP_AMP_SUBCORE_RELOAD
    uintptr_t hp_used_end;
#endif
} image_layout_t;

static bool source_contains(const uint8_t *ptr, size_t size, uintptr_t limit)
{
    uintptr_t start = (uintptr_t)ptr;
    return start <= limit && size <= limit - start;
}

typedef enum {
    VALIDATE_IMAGE,
    COPY_IMAGE_SEGMENTS,
} image_pass_t;

static esp_err_t walk_image(const uint8_t *bin, uintptr_t limit, image_pass_t pass, image_layout_t *layout)
{
    esp_image_header_t header;
    if (!source_contains(bin, sizeof(header), limit)) {
        return ESP_ERR_INVALID_SIZE;
    }
    memcpy(&header, bin, sizeof(header));
    if (header.magic != ESP_IMAGE_HEADER_MAGIC || !header.segment_count ||
            header.segment_count > ESP_IMAGE_MAX_SEGMENTS || (header.entry_addr & 1)) {
        return ESP_ERR_INVALID_ARG;
    }
#if CONFIG_ESP_AMP_SUBCORE_TYPE_LP_CORE
    if (header.entry_addr != (uintptr_t)ULP_RESET_HANDLER_ADDR) {
        return ESP_ERR_INVALID_ARG;
    }
#endif
    bin += sizeof(header);
    bool entry_in_load_segment = false;
    for (unsigned i = 0; i < header.segment_count; i++) {
        esp_image_segment_header_t segment;
        if (!source_contains(bin, sizeof(segment), limit)) {
            return ESP_ERR_INVALID_SIZE;
        }
        memcpy(&segment, bin, sizeof(segment));
        bin += sizeof(segment);
        uintptr_t addr = segment.load_addr;
        size_t len = segment.data_len;
        if (!source_contains(bin, len, limit)) {
            return ESP_ERR_INVALID_SIZE;
        }
        if (segment_fits_load_region(addr, len)) {
            entry_in_load_segment |= header.entry_addr >= addr && header.entry_addr - addr < len;
#if !CONFIG_ESP_AMP_SUBCORE_BUILD_TYPE_PURE_RTC_RAM_APP && !CONFIG_ESP_AMP_SUBCORE_RELOAD
            if (addr >= SUBCORE_USE_HP_MEM_START && addr < SUBCORE_USE_HP_MEM_END && addr + len > layout->hp_used_end) {
                layout->hp_used_end = addr + len;
            }
#endif
            if (pass == COPY_IMAGE_SEGMENTS) {
                memcpy((void *)addr, bin, len);
            }
        } else if (addr >= SOC_DROM_LOW && addr < SOC_DROM_HIGH &&
                   len <= SOC_DROM_HIGH - addr && len >= sizeof(esp_app_desc_t)) {
            uint32_t magic;
            memcpy(&magic, bin, sizeof(magic));
            if (magic != ESP_APP_DESC_MAGIC_WORD) {
                return ESP_ERR_INVALID_ARG;
            }
            if (pass == COPY_IMAGE_SEGMENTS) {
                esp_app_desc_t desc;
                memcpy(&desc, bin, sizeof(desc));
                show_sub_app_info(&desc);
            }
        } else {
            return ESP_ERR_INVALID_ARG;
        }
        bin += len;
    }
    layout->entry = header.entry_addr;
    return entry_in_load_segment ? ESP_OK : ESP_ERR_INVALID_ARG;
}

static esp_err_t check_image_load_allowed(void)
{
#if CONFIG_ESP_AMP_SUBCORE_RELOAD
    return esp_amp_subcore_check_stopped();
#elif !CONFIG_ESP_AMP_SUBCORE_BUILD_TYPE_PURE_RTC_RAM_APP
    return s_can_load_into_hp_sram ? ESP_OK : ESP_ERR_INVALID_STATE;
#else
    return ESP_OK;
#endif
}

static esp_err_t load_image(const void *bin, size_t size)
{
    uintptr_t start = (uintptr_t)bin;
    if (!bin || size > UINTPTR_MAX - start) {
        return ESP_ERR_INVALID_ARG;
    }
    uintptr_t limit = start + size;
    image_layout_t layout = {0};
#if !CONFIG_ESP_AMP_SUBCORE_BUILD_TYPE_PURE_RTC_RAM_APP && !CONFIG_ESP_AMP_SUBCORE_RELOAD
    layout.hp_used_end = SUBCORE_USE_HP_MEM_START;
#endif
    /* Reject a source inside a destination before reading its header. */
    for (size_t i = 0; i < sizeof(image_regions) / sizeof(image_regions[0]); i++) {
        if (start < image_regions[i].end && limit > image_regions[i].start) {
            return ESP_ERR_INVALID_ARG;
        }
    }
    esp_err_t ret = walk_image(bin, limit, VALIDATE_IMAGE, &layout);
    if (ret != ESP_OK) {
        return ret;
    }
#if CONFIG_ESP_AMP_SUBCORE_RELOAD
    esp_amp_loaded_image_entry = 0;
#elif CONFIG_ESP_AMP_SUBCORE_TYPE_LP_CORE
    esp_amp_stop_subcore();
#endif
#if !CONFIG_ESP_AMP_SUBCORE_BUILD_TYPE_PURE_RTC_RAM_APP && !CONFIG_ESP_AMP_SUBCORE_RELOAD
    s_can_load_into_hp_sram = false;
#endif
    for (size_t i = 0; i < sizeof(image_regions) / sizeof(image_regions[0]); i++) {
        hal_memset((void *)image_regions[i].start, 0, image_regions[i].end - image_regions[i].start);
    }
    ret = walk_image(bin, limit, COPY_IMAGE_SEGMENTS, &layout);
    if (ret == ESP_OK) {
#if CONFIG_ESP_AMP_SUBCORE_RELOAD || CONFIG_ESP_AMP_SUBCORE_TYPE_HP_CORE
        esp_amp_loaded_image_entry = layout.entry;
#endif
#if !CONFIG_ESP_AMP_SUBCORE_BUILD_TYPE_PURE_RTC_RAM_APP && !CONFIG_ESP_AMP_SUBCORE_RELOAD
        if (layout.hp_used_end < SUBCORE_USE_HP_MEM_END &&
                heap_caps_add_region(layout.hp_used_end, SUBCORE_USE_HP_MEM_END) == ESP_OK) {
            ESP_AMP_LOGI(TAG, "Give unused reserved dram region (%p - %p) back to maincore heap",
                         (void *)layout.hp_used_end, (void *)SUBCORE_USE_HP_MEM_END);
        }
#endif
    }
    return ret;
}

esp_err_t esp_amp_load_subcore_image_from_buffer(const void *sub_bin, size_t size)
{
    esp_err_t err = check_image_load_allowed();
    return err == ESP_OK ? load_image(sub_bin, size) : err;
}

esp_err_t esp_amp_load_subcore_image_from_partition(const esp_partition_t *sub_partition)
{
    esp_partition_mmap_handle_t handle;
    const void *sub_partition_ptr;

    if (sub_partition == NULL) {
        ESP_AMP_LOGE(TAG, "subcore partition not found");
        return ESP_ERR_NOT_FOUND;
    }

    esp_err_t ret = check_image_load_allowed();
    if (ret != ESP_OK) {
        return ret;
    }

    ret = esp_partition_mmap(sub_partition, 0, sub_partition->size, SPI_FLASH_MMAP_DATA, &sub_partition_ptr, &handle);
    if (ret != ESP_OK) {
        return ret;
    }
    ret = load_image(sub_partition_ptr, sub_partition->size);
    esp_partition_munmap(handle);
    return ret;
}
