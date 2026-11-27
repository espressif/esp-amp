/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */
#include "sdkconfig.h"
#include <stdint.h>
#include "unity.h"
#if CONFIG_IDF_TARGET_ESP32P4
#include "soc/hp_sys_clkrst_reg.h"
#include "soc/hp_system_reg.h"
#include "soc/lp_system_reg.h"
#endif

#if CONFIG_IDF_TARGET_ESP32P4
static uint32_t constructor_cpu1_clock;
static uint32_t constructor_cpu1_reset;
static uint32_t constructor_cpu1_entry;
static uint32_t constructor_cpu1_stalled;

static void __attribute__((constructor)) capture_cpu1_startup(void)
{
    constructor_cpu1_clock = REG_GET_BIT(HP_SYS_CLKRST_SOC_CLK_CTRL0_REG, HP_SYS_CLKRST_REG_CORE1_CPU_CLK_EN);
    constructor_cpu1_reset = REG_GET_BIT(HP_SYS_CLKRST_HP_RST_EN0_REG, HP_SYS_CLKRST_REG_RST_EN_CORE1_GLOBAL);
    constructor_cpu1_entry = REG_READ(LP_SYSTEM_REG_BOOT_ADDR_HP_CORE1_REG);
    constructor_cpu1_stalled = REG_GET_BIT(HP_SYSTEM_CPU_CORESTALLED_ST_REG, HP_SYSTEM_REG_CORE1_CORESTALLED_ST);
}

TEST_CASE("P4 subcore is prepared before user constructors", "[esp_amp]")
{
    TEST_ASSERT_NOT_EQUAL(0, constructor_cpu1_clock);
    TEST_ASSERT_EQUAL_UINT(0, constructor_cpu1_reset);
    TEST_ASSERT_EQUAL_UINT(0, constructor_cpu1_entry);
    TEST_ASSERT_NOT_EQUAL(0, constructor_cpu1_stalled);
}
#endif
