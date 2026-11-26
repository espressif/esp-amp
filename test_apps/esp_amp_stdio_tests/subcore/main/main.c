/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

#include "esp_amp.h"
#include "esp_log.h"
#include "test_protocol.h"

int main(void)
{
    ESP_EARLY_LOGW("stdio_test", "STDIO_EARLY");
    assert(printf("STDIO_UNREADY\n") == 14);
    assert(esp_amp_init() == 0);
    assert(printf("STDIO_READY\n") == 12);
    assert(puts("STDIO_PUTS_READY") >= 0);

    stdio_test_state_t *state = esp_amp_sys_info_get(TEST_SYS_INFO_ID, NULL, SYS_INFO_CAP_HP);
    assert(state != NULL);
    unsigned flags = 0;
#if CONFIG_ESP_CONSOLE_NONE
    flags |= TEST_FLAG_NONE;
#endif
#if CONFIG_ESP_AMP_ROUTE_SUBCORE_PRINT
    flags |= TEST_FLAG_ROUTED;
#endif
    atomic_store(&state->flags, flags);
    atomic_store(&state->result, TEST_COMPLETE);
    unsigned mode = atomic_load(&state->mode);
    if (mode == 1) {
        abort();
    } else if (mode == 2) {
        assert(0);
    }

    esp_amp_event_notify(EVENT_TEST_DONE);
    while (1) {
        esp_amp_platform_delay_ms(1000);
    }
}
