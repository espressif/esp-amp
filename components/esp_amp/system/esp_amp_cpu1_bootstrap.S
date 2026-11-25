/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */

#include "soc/soc.h"

/* CPU0 writes CPU1's entry here; CPU1 clears it to signal readiness.
 * IDF 5.3's header is not assembly-safe, so C verifies this offset.
 */
#define ESP_AMP_CPU1_BOOT_REG (DR_REG_LP_SYS_BASE + 0x164)
/* PMAADDR15 selects the memory range; PMACFG15 sets cacheability and R/W/X. */
#define ESP_AMP_CPU1_PMAADDR15 0xbdf
#define ESP_AMP_CPU1_PMACFG15  0xbcf

/* Copied to private SRAM before use. No calls, stack, TLS or references to
 * maincore ELF instructions; all branches stay within the copied blob.
 */
    .section .rodata.esp_amp_cpu1_bootstrap, "a", @progbits
    .balign 4
    .global esp_amp_cpu1_bootstrap_start
    .global esp_amp_cpu1_bootstrap_end
    .option push
    .option norelax
    .option norvc
esp_amp_cpu1_bootstrap_start:
    csrci   mstatus, 8
    /* Early ROM dispatch skips CPU_ATTR_Cacheable. Match its unlocked,
     * cacheable R/W/X NAPOT mapping of 0x40000000-0x4fffffff on CPU1.
     * Both inspected P4 ROM families use PMA entry 15 with these values.
     */
    li      t1, 0x11ffffff
    csrw    ESP_AMP_CPU1_PMAADDR15, t1
    li      t1, 0xc000001d
    csrw    ESP_AMP_CPU1_PMACFG15, t1
    li      t0, ESP_AMP_CPU1_BOOT_REG
    fence   iorw, iorw
    sw      zero, 0(t0)
1:
    lw      t1, 0(t0)
    beqz    t1, 1b
    fence   iorw, iorw
    fence.i
    jr      t1
esp_amp_cpu1_bootstrap_end:
    .option pop
