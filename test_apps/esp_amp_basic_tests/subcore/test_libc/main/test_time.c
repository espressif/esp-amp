/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "esp_amp.h"
#include "libc_test_common.h"

void test_time(libc_time_state_t *state)
{
    atomic_store(&state->ready, 1);
    for (;;) {
        unsigned phase = atomic_load(&state->phase);
        if (phase == 1 && atomic_load(&state->done) == 0) {
            state->before = esp_amp_platform_get_time_ms();
            for (unsigned i = 0; i < 10; i++) {
                esp_amp_platform_delay_us(2000);
            }
            for (unsigned i = 0; i < 10; i++) {
                esp_amp_platform_delay_ms(2);
            }
            state->after = esp_amp_platform_get_time_ms();
            atomic_store(&state->done, 1);
        } else if (phase == 2) {
            int64_t previous = esp_amp_platform_get_time_ms();
            atomic_store(&state->ready, 2);
            while (atomic_load(&state->phase) == 2) {
                int64_t now = esp_amp_platform_get_time_ms();
                if (now < previous) {
                    atomic_fetch_add(&state->backwards, 1);
                }
                previous = now;
            }
            atomic_store(&state->done, 2);
        } else if (phase == 3 || phase == 4) {
            atomic_store(&state->ready, phase);
            if (phase == 3) {
                esp_amp_platform_delay_us(1000000);
            } else {
                esp_amp_platform_delay_ms(1000);
            }
            atomic_store(&state->done, phase);
            while (atomic_load(&state->phase) == phase) {}
        }
    }
}
