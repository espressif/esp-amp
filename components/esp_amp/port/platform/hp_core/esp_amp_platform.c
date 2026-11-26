/*
 * SPDX-FileCopyrightText: 2024-2026 Espressif Systems (Shanghai) CO LTD
*
* SPDX-License-Identifier: Apache-2.0
*/

#include "esp_rom_sys.h"
#include "esp_amp_arch.h"
#include "esp_amp_platform.h"

#if !IS_MAIN_CORE
#include "hal/systimer_ll.h"

/* Maincore initializes counter 0 for esp_timer. Read its latched value without
 * changing the clock, counter, stall configuration or alarms. P4 uses XTAL
 * divided by 2.5 (16 ticks/us), independently of the CPU frequency.
 */
static uint64_t hp_time_ticks(void)
{
    systimer_ll_counter_snapshot(&SYSTIMER, 0);
    while (!systimer_ll_is_counter_value_valid(&SYSTIMER, 0)) {}

    /* Match the HAL read protocol: another core/ISR can refresh the latch. */
    uint32_t low, high;
    uint32_t next_low = systimer_ll_get_counter_value_low(&SYSTIMER, 0);
    do {
        low = next_low;
        high = systimer_ll_get_counter_value_high(&SYSTIMER, 0);
        next_low = systimer_ll_get_counter_value_low(&SYSTIMER, 0);
    } while (next_low != low);
    return ((uint64_t)high << 32) | low;
}

static void hp_delay_us(uint64_t time)
{
    uint64_t start = hp_time_ticks();
    while (hp_time_ticks() - start < time * 16) {}
}
#endif

void esp_amp_platform_delay_us(uint32_t time)
{
#if IS_MAIN_CORE
    esp_rom_delay_us(time);
#else
    hp_delay_us(time);
#endif
}

void esp_amp_platform_delay_ms(uint32_t time)
{
#if IS_MAIN_CORE
    esp_rom_delay_us(time * 1000);
#else
    hp_delay_us((uint64_t)time * 1000);
#endif
}

int64_t esp_amp_platform_get_time_ms(void)
{
#if IS_MAIN_CORE
    extern int64_t esp_system_get_time(void);
    return esp_system_get_time() / 1000;
#else
    return hp_time_ticks() / 16000;
#endif
}

void esp_amp_platform_intr_enable(void)
{
    esp_amp_arch_intr_enable();
}

void esp_amp_platform_intr_disable(void)
{
    esp_amp_arch_intr_disable();
}
