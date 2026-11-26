/*
 * SPDX-FileCopyrightText: 2024-2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "sdkconfig.h"
#include "esp_amp_system.h"

#if CONFIG_ESP_AMP_SUBCORE_TYPE_HP_CORE
#include "rom/ets_sys.h"
#include "hal/cache_ll.h"
#include "hal/cpu_utility_ll.h"
#include "soc/hp_sys_clkrst_reg.h"
#include "soc/lp_system_reg.h"
#include "esp_private/startup_internal.h"
#include "esp_attr.h"
#include "esp_cpu.h"
#include "esp_rom_sys.h"

#if CONFIG_IDF_TARGET_ESP32P4
extern const uint8_t esp_amp_cpu1_bootstrap_start[], esp_amp_cpu1_bootstrap_end[];

/* Set bit 31 so CPU1 ROM skips shared stack-guard/RNG initialization.
 * ROM clears the marker and jumps to our bootstrap, preserving CPU0's state.
 */
#define ESP_AMP_CPU1_ROM_EARLY_DISPATCH BIT(31)

/* .noinit keeps this cache-line-aligned buffer out of BSS zeroing.
 * CPU0 fills it through the uncached alias; CPU1 executes its SRAM address.
 */
static uint8_t cpu1_bootstrap[CONFIG_CACHE_L1_CACHE_LINE_SIZE] __NOINIT_ATTR
__attribute__((aligned(CONFIG_CACHE_L1_CACHE_LINE_SIZE)));
static bool cpu1_prepared;

/* IDF 5.3's register header cannot be included from assembly. */
_Static_assert(LP_SYSTEM_REG_BOOT_ADDR_HP_CORE1_REG == DR_REG_LP_SYS_BASE + 0x164,
               "CPU1 bootstrap register offset changed");

ESP_SYSTEM_INIT_FN(esp_amp_prepare_cpu1, CORE, BIT(0), 99)
{
    size_t size = esp_amp_cpu1_bootstrap_end - esp_amp_cpu1_bootstrap_start;
    if (size > sizeof(cpu1_bootstrap)) {
        return ESP_ERR_INVALID_SIZE;
    }

    /* CPU0's startup clock is fixed here; PM starts in SECONDARY init.
     * esp_timer is not initialized until CORE priority 101.
     */
    const uint32_t timeout_us = 50000;
    const uint32_t cpu_ticks_per_us = esp_rom_get_cpu_ticks_per_us();
    if (cpu_ticks_per_us == 0 || cpu_ticks_per_us > UINT32_MAX / timeout_us) {
        return ESP_ERR_INVALID_STATE;
    }
    const uint32_t timeout_cycles = cpu_ticks_per_us * timeout_us;

    /* The marked ROM entry bypasses shared guard/RNG initialization. Publish
     * this private cache line through its uncached alias before release.
     */
    volatile uint8_t *core1_bootstrap = (volatile uint8_t *)CACHE_LL_L2MEM_NON_CACHE_ADDR(cpu1_bootstrap);
    for (size_t i = 0; i < size; i++) {
        core1_bootstrap[i] = esp_amp_cpu1_bootstrap_start[i];
    }
    __asm__ volatile("fence iorw, iorw" ::: "memory");
    const uint32_t start_cycles = esp_cpu_get_cycle_count();
    REG_WRITE(LP_SYSTEM_REG_BOOT_ADDR_HP_CORE1_REG,
              (uintptr_t)cpu1_bootstrap | ESP_AMP_CPU1_ROM_EARLY_DISPATCH);
    cpu_utility_ll_unstall_cpu(1);
    REG_SET_BIT(HP_SYS_CLKRST_SOC_CLK_CTRL0_REG, HP_SYS_CLKRST_REG_CORE1_CPU_CLK_EN);
    REG_CLR_BIT(HP_SYS_CLKRST_HP_RST_EN0_REG, HP_SYS_CLKRST_REG_RST_EN_CORE1_GLOBAL);

    /* The bootstrap clears the register after disabling interrupts and restoring
     * CPU-local PMA. Unsigned subtraction also handles a cycle-counter wrap.
     */
    while ((uint32_t)(esp_cpu_get_cycle_count() - start_cycles) < timeout_cycles) {
        if (REG_READ(LP_SYSTEM_REG_BOOT_ADDR_HP_CORE1_REG) == 0) {
            cpu_utility_ll_stall_cpu(1);
            cpu1_prepared = true;
            return ESP_OK;
        }
    }

    cpu_utility_ll_stall_cpu(1);
    REG_SET_BIT(HP_SYS_CLKRST_HP_RST_EN0_REG, HP_SYS_CLKRST_REG_RST_EN_CORE1_GLOBAL);
    REG_CLR_BIT(HP_SYS_CLKRST_SOC_CLK_CTRL0_REG, HP_SYS_CLKRST_REG_CORE1_CPU_CLK_EN);
    return ESP_ERR_TIMEOUT;
}
#endif

uint32_t hp_subcore_boot_addr;

int esp_amp_start_subcore(void)
{
    if (hp_subcore_boot_addr == 0) {
        return -1;
    }
#if CONFIG_IDF_TARGET_ESP32P4
    /* Re-entering ROM after system initialization would undo the early handoff. */
    if (!cpu1_prepared ||
            !REG_GET_BIT(HP_SYS_CLKRST_SOC_CLK_CTRL0_REG, HP_SYS_CLKRST_REG_CORE1_CPU_CLK_EN) ||
            REG_GET_BIT(HP_SYS_CLKRST_HP_RST_EN0_REG, HP_SYS_CLKRST_REG_RST_EN_CORE1_GLOBAL)) {
        return -1;
    }
#endif
    cache_ll_writeback_all(CACHE_LL_LEVEL_INT_MEM, CACHE_TYPE_DATA, CACHE_LL_ID_ALL);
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

    ets_set_appcpu_boot_addr((uint32_t)hp_subcore_boot_addr);
    cpu_utility_ll_unstall_cpu(1);
    return 0;
}

void esp_amp_stop_subcore(void)
{
    return;
}

#endif /* CONFIG_ESP_AMP_SUBCORE_TYPE_HP_CORE */

#if CONFIG_ESP_AMP_SUBCORE_TYPE_LP_CORE

#include "ulp_lp_core.h"

int esp_amp_start_subcore(void)
{
    ulp_lp_core_cfg_t cfg = {
        .wakeup_source = ULP_LP_CORE_WAKEUP_SOURCE_HP_CPU,
    };

    /* Run LP core */
    esp_err_t ret = ulp_lp_core_run(&cfg);
    if (ret != ESP_OK) {
        return -1;
    }
    return 0;
}

void esp_amp_stop_subcore(void)
{
    ulp_lp_core_stop();
}

#endif /* CONFIG_ESP_AMP_SUBCORE_TYPE_LP_CORE */
