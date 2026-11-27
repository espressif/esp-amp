/*
 * SPDX-FileCopyrightText: 2024-2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "sdkconfig.h"
#include "esp_amp_system.h"

#if CONFIG_ESP_AMP_SUBCORE_TYPE_LP_CORE
#include "ulp_lp_core.h"
#endif

#if CONFIG_ESP_AMP_SUBCORE_TYPE_HP_CORE
#include "rom/ets_sys.h"
#include "rom/cache.h"
#include "hal/cache_ll.h"
#include "hal/cpu_utility_ll.h"
#include "soc/hp_sys_clkrst_reg.h"
#include "soc/lp_system_reg.h"
#include "esp_private/startup_internal.h"
#include "esp_attr.h"
#include "esp_cpu.h"
#include "esp_rom_sys.h"
#if CONFIG_ESP_AMP_SUBCORE_RELOAD
#include "esp_timer.h"
#include "esp_amp_log.h"
#endif

#if CONFIG_IDF_TARGET_ESP32P4
extern const uint8_t esp_amp_cpu1_bootstrap_start[], esp_amp_cpu1_bootstrap_end[];

/* Set bit 31 so CPU1 ROM skips shared stack-guard/RNG initialization.
 * ROM clears the marker and jumps to our bootstrap, preserving CPU0's state.
 */
#define ESP_AMP_CPU1_ROM_EARLY_DISPATCH BIT(31)
#define CPU1_BOOTSTRAP_TIMEOUT_US 50000U

/* .noinit keeps this cache-line-aligned buffer out of BSS zeroing.
 * CPU0 fills it through the uncached alias; CPU1 executes its SRAM address.
 */
static uint8_t cpu1_bootstrap[CONFIG_CACHE_L1_CACHE_LINE_SIZE] __NOINIT_ATTR
__attribute__((aligned(CONFIG_CACHE_L1_CACHE_LINE_SIZE)));
static bool s_cpu1_bootstrap_acked;

/* IDF 5.3's register header cannot be included from assembly. */
_Static_assert(LP_SYSTEM_REG_BOOT_ADDR_HP_CORE1_REG == DR_REG_LP_SYS_BASE + 0x164,
               "CPU1 bootstrap register offset changed");

static void cpu1_release_to_bootstrap(void)
{
    __asm__ volatile("fence iorw, iorw" ::: "memory");
    ets_set_appcpu_boot_addr((uintptr_t)cpu1_bootstrap | ESP_AMP_CPU1_ROM_EARLY_DISPATCH);
    __asm__ volatile("fence iorw, iorw" ::: "memory");
    cpu_utility_ll_unstall_cpu(1);
    REG_SET_BIT(HP_SYS_CLKRST_SOC_CLK_CTRL0_REG, HP_SYS_CLKRST_REG_CORE1_CPU_CLK_EN);
    REG_CLR_BIT(HP_SYS_CLKRST_HP_RST_EN0_REG, HP_SYS_CLKRST_REG_RST_EN_CORE1_GLOBAL);
}

static bool cpu1_stall_if_bootstrap_acked(void)
{
    if (REG_READ(LP_SYSTEM_REG_BOOT_ADDR_HP_CORE1_REG) != 0) {
        return false;
    }
    cpu_utility_ll_stall_cpu(1);
    s_cpu1_bootstrap_acked = true;
    return true;
}

static void cpu1_assert_reset_and_gate_clock(void)
{
    cpu_utility_ll_stall_cpu(1);
    REG_SET_BIT(HP_SYS_CLKRST_HP_RST_EN0_REG, HP_SYS_CLKRST_REG_RST_EN_CORE1_GLOBAL);
    REG_CLR_BIT(HP_SYS_CLKRST_SOC_CLK_CTRL0_REG, HP_SYS_CLKRST_REG_CORE1_CPU_CLK_EN);
    s_cpu1_bootstrap_acked = false;
}

static bool cpu1_is_stalled_in_bootstrap(void)
{
    return s_cpu1_bootstrap_acked &&
           REG_GET_BIT(HP_SYS_CLKRST_SOC_CLK_CTRL0_REG, HP_SYS_CLKRST_REG_CORE1_CPU_CLK_EN) &&
           !REG_GET_BIT(HP_SYS_CLKRST_HP_RST_EN0_REG, HP_SYS_CLKRST_REG_RST_EN_CORE1_GLOBAL);
}

#if CONFIG_ESP_AMP_SUBCORE_RELOAD
static bool cpu1_run_bootstrap_and_stall(void)
{
    /* Unlike CORE99, runtime can change CPU frequency while we wait. */
    int64_t deadline = esp_timer_get_time() + CPU1_BOOTSTRAP_TIMEOUT_US;
    cpu1_release_to_bootstrap();
    while (esp_timer_get_time() < deadline) {
        if (cpu1_stall_if_bootstrap_acked()) {
            return true;
        }
    }
    cpu1_assert_reset_and_gate_clock();
    ESP_AMP_LOGE("esp-amp", "CPU1 bootstrap ACK timed out");
    return false;
}
#endif

ESP_SYSTEM_INIT_FN(esp_amp_prepare_cpu1, CORE, BIT(0), 99)
{
    size_t size = esp_amp_cpu1_bootstrap_end - esp_amp_cpu1_bootstrap_start;
    if (size > sizeof(cpu1_bootstrap)) {
        return ESP_ERR_INVALID_SIZE;
    }

    /* CPU0's startup clock is fixed here; PM starts in SECONDARY init.
     * esp_timer is not initialized until CORE priority 101.
     */
    const uint32_t cpu_ticks_per_us = esp_rom_get_cpu_ticks_per_us();
    if (cpu_ticks_per_us == 0 || cpu_ticks_per_us > UINT32_MAX / CPU1_BOOTSTRAP_TIMEOUT_US) {
        return ESP_ERR_INVALID_STATE;
    }
    const uint32_t timeout_cycles = cpu_ticks_per_us * CPU1_BOOTSTRAP_TIMEOUT_US;

    /* The marked ROM entry bypasses shared guard/RNG initialization. Publish
     * this private cache line through its uncached alias before release.
     */
    volatile uint8_t *core1_bootstrap = (volatile uint8_t *)CACHE_LL_L2MEM_NON_CACHE_ADDR(cpu1_bootstrap);
    for (size_t i = 0; i < size; i++) {
        core1_bootstrap[i] = esp_amp_cpu1_bootstrap_start[i];
    }
    const uint32_t start_cycles = esp_cpu_get_cycle_count();
    cpu1_release_to_bootstrap();

    /* The bootstrap clears the register after disabling interrupts and restoring
     * CPU-local PMA. Unsigned subtraction also handles a cycle-counter wrap.
     */
    while ((uint32_t)(esp_cpu_get_cycle_count() - start_cycles) < timeout_cycles) {
        if (cpu1_stall_if_bootstrap_acked()) {
            return ESP_OK;
        }
    }

    cpu1_assert_reset_and_gate_clock();
    return ESP_ERR_TIMEOUT;
}
#endif

#endif

#if CONFIG_ESP_AMP_SUBCORE_TYPE_HP_CORE || CONFIG_ESP_AMP_SUBCORE_RELOAD
#include "esp_amp_system_priv.h"

uint32_t esp_amp_loaded_image_entry;
#endif

#if CONFIG_ESP_AMP_SUBCORE_RELOAD
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_amp_panic_priv.h"
#include "esp_amp_platform.h"
#include "esp_amp_service.h"
#include "esp_amp_sw_intr_priv.h"

#if CONFIG_ESP_AMP_SUBCORE_TYPE_LP_CORE
#include "hal/lp_core_ll.h"
#include "soc/pmu_struct.h"
#endif

#if !CONFIG_FREERTOS_UNICORE
#error "Subcore reload requires a single-core FreeRTOS maincore"
#endif

/* Lifecycle state is owned by one maincore task. */
static enum {
    SUBCORE_STOPPED,
    SUBCORE_RUNNING,                    /* On stop, keep trying until the hardware hold is confirmed. */
    SUBCORE_SYSTEM_QUEUE_RESET_PENDING, /* Hardware is held. Retry only the System queue reset. */
} s_subcore_state;

static bool is_lifecycle_call_allowed(void)
{
    return !xPortInIsrContext() && esp_amp_system_service_is_ready() &&
           xTaskGetCurrentTaskHandle() != esp_amp_system_get_supplicant();
}

static bool subcore_is_held(void)
{
#if CONFIG_ESP_AMP_SUBCORE_TYPE_LP_CORE
    return PMU.lp_ext.pwr1.wakeup_en == 0 && PMU.lp_ext.pwr0.waiti_rdy;
#else
    if (s_cpu1_bootstrap_acked) {
        return cpu1_is_stalled_in_bootstrap();
    }
    return REG_GET_BIT(HP_SYS_CLKRST_HP_RST_EN0_REG, HP_SYS_CLKRST_REG_RST_EN_CORE1_GLOBAL) &&
           !REG_GET_BIT(HP_SYS_CLKRST_SOC_CLK_CTRL0_REG, HP_SYS_CLKRST_REG_CORE1_CPU_CLK_EN);
#endif
}

esp_err_t esp_amp_subcore_check_stopped(void)
{
    if (!is_lifecycle_call_allowed() || s_subcore_state != SUBCORE_STOPPED || !subcore_is_held()) {
        return ESP_ERR_INVALID_STATE;
    }
    return ESP_OK;
}

static esp_err_t subcore_hold(void)
{
#if CONFIG_ESP_AMP_SUBCORE_TYPE_LP_CORE
    PMU.lp_ext.int_ena.sw_trigger = 0;
    lp_core_ll_stall_at_sleep_request(true);
    lp_core_ll_rst_at_sleep_enable(true);
    PMU.lp_ext.pwr0.force_stall = 1;
    ulp_lp_core_stop();

    /* The sleep request can complete after ulp_lp_core_stop() returns. Keep
     * LP stalled while waiting for its idle indication and disabled wakes. */
    if (subcore_is_held()) {
        return ESP_OK;
    }
    TickType_t start = xTaskGetTickCount();
    do {
        vTaskDelay(1);
        if (subcore_is_held()) {
            return ESP_OK;
        }
    } while (xTaskGetTickCount() - start < pdMS_TO_TICKS(100));
    return ESP_ERR_TIMEOUT;
#else
    cpu_utility_ll_stall_cpu(1);
    cache_ll_writeback_all(CACHE_LL_LEVEL_INT_MEM, CACHE_TYPE_DATA, CACHE_LL_ID_ALL);
    ets_set_appcpu_boot_addr(0);
    cpu1_assert_reset_and_gate_clock();
    if (!subcore_is_held()) {
        return ESP_FAIL;
    }
    return ESP_OK;
#endif
}

esp_err_t esp_amp_stop_subcore(void)
{
    if (!is_lifecycle_call_allowed()) {
        return ESP_ERR_INVALID_STATE;
    }
    if (s_subcore_state == SUBCORE_STOPPED) {
        if (subcore_is_held()) {
            return ESP_OK;
        }
#if !CONFIG_ESP_AMP_SUBCORE_TYPE_LP_CORE
        return ESP_ERR_INVALID_STATE;
#endif
        s_subcore_state = SUBCORE_RUNNING;
    }

    if (s_subcore_state != SUBCORE_SYSTEM_QUEUE_RESET_PENDING) {
        esp_amp_system_service_disable_rx();
        esp_amp_platform_sw_intr_disable();
        esp_amp_loaded_image_entry = 0;
        esp_err_t ret = subcore_hold();
        if (ret != ESP_OK) {
            return ret;
        }
        /* A panic can be published after masking the interrupt but before the hardware hold. */
        if (esp_amp_sw_intr_clear_pending() & BIT(SW_INTR_RESERVED_ID_PANIC)) {
            esp_amp_panic_record_pending();
        }
        s_subcore_state = SUBCORE_SYSTEM_QUEUE_RESET_PENDING;
    }

    esp_err_t ret = esp_amp_system_service_reset_queue();
    if (ret == ESP_OK) {
        s_subcore_state = SUBCORE_STOPPED;
    }
    return ret;
}

static esp_err_t subcore_prepare_start(void)
{
    if (esp_amp_subcore_check_stopped() != ESP_OK || esp_amp_loaded_image_entry == 0) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_amp_platform_sw_intr_disable();
#if CONFIG_ESP_AMP_SUBCORE_TYPE_HP_CORE
    if (!cpu1_is_stalled_in_bootstrap() && !cpu1_run_bootstrap_and_stall()) {
        return ESP_ERR_TIMEOUT;
    }
#endif
    s_subcore_state = SUBCORE_RUNNING;
    esp_amp_panic_clear_record();
    esp_amp_system_service_enable_rx();
    return ESP_OK;
}
#endif

#if CONFIG_ESP_AMP_SUBCORE_TYPE_HP_CORE
esp_err_t esp_amp_start_subcore(void)
{
#if CONFIG_ESP_AMP_SUBCORE_RELOAD
    esp_err_t ret = subcore_prepare_start();
    if (ret != ESP_OK) {
        return ret;
    }
#else
    if (esp_amp_loaded_image_entry == 0) {
        return ESP_ERR_INVALID_STATE;
    }
#if CONFIG_IDF_TARGET_ESP32P4
    if (!cpu1_is_stalled_in_bootstrap()) {
        return ESP_ERR_INVALID_STATE;
    }
#endif
#endif
    cache_ll_writeback_all(CACHE_LL_LEVEL_INT_MEM, CACHE_TYPE_DATA, CACHE_LL_ID_ALL);
#if CONFIG_ESP_AMP_SUBCORE_RELOAD
    Cache_Invalidate_All(CACHE_MAP_L1_ICACHE_1);
    esp_amp_platform_sw_intr_enable();
#endif
#if CONFIG_IDF_TARGET_ESP32P4 && defined(HP_SYS_CLKRST_REG_CORE1_WAITI_ICG_EN)
    /* IDF unicore startup excludes CPU1 from automatic clock gating. Include
     * it again so CPU0 entering WFI cannot gate clocks while CPU1 is running.
     */
    REG_SET_BIT(HP_SYS_CLKRST_CPU_WAITI_CTRL0_REG, HP_SYS_CLKRST_REG_CORE1_WAITI_ICG_EN);
#endif
#if SOC_KEY_MANAGER_SUPPORTED
    // The following operation makes the Key Manager to use eFuse key for ECDSA and XTS-AES operation by default
    // This is to keep the default behavior same as the other chips
    // If the Key Manager configuration is already locked then following operation does not have any effect
    key_mgr_hal_set_key_usage(ESP_KEY_MGR_ECDSA_KEY, ESP_KEY_MGR_USE_EFUSE_KEY);
    key_mgr_hal_set_key_usage(ESP_KEY_MGR_XTS_AES_128_KEY, ESP_KEY_MGR_USE_EFUSE_KEY);
#endif

    ets_set_appcpu_boot_addr(esp_amp_loaded_image_entry);
#if CONFIG_IDF_TARGET_ESP32P4
    s_cpu1_bootstrap_acked = false;
#endif
    cpu_utility_ll_unstall_cpu(1);
    return ESP_OK;
}

#if !CONFIG_ESP_AMP_SUBCORE_RELOAD
esp_err_t esp_amp_stop_subcore(void)
{
    return ESP_ERR_NOT_SUPPORTED;
}
#endif

#endif /* CONFIG_ESP_AMP_SUBCORE_TYPE_HP_CORE */

#if CONFIG_ESP_AMP_SUBCORE_TYPE_LP_CORE

esp_err_t esp_amp_start_subcore(void)
{
#if CONFIG_ESP_AMP_SUBCORE_RELOAD
    esp_err_t err = subcore_prepare_start();
    if (err != ESP_OK) {
        return err;
    }
    esp_amp_platform_sw_intr_enable();
    PMU.lp_ext.pwr0.force_stall = 0;
#endif
    ulp_lp_core_cfg_t cfg = {
        .wakeup_source = ULP_LP_CORE_WAKEUP_SOURCE_HP_CPU,
    };

    /* Run LP core */
    esp_err_t ret = ulp_lp_core_run(&cfg);
#if CONFIG_ESP_AMP_SUBCORE_RELOAD
    if (ret != ESP_OK) {
        esp_amp_stop_subcore();
    }
#endif
    return ret;
}

#if !CONFIG_ESP_AMP_SUBCORE_RELOAD
esp_err_t esp_amp_stop_subcore(void)
{
    ulp_lp_core_stop();
    return ESP_OK;
}
#endif

#endif /* CONFIG_ESP_AMP_SUBCORE_TYPE_LP_CORE */
