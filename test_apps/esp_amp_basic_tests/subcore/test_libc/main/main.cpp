/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */

#include "esp_amp.h"
#include "libc_test_common.h"

extern "C" int main(void)
{
    /* The maincore publishes the mode before loading/starting this image. Reading
     * sys-info needs no subcore initialization and does not use the allocator.
     */
    libc_test_state_t *state = (libc_test_state_t *)esp_amp_sys_info_get(LIBC_SYS_INFO_ID, NULL, SYS_INFO_CAP_HP);
    assert(state != NULL);
    if (state->mode == LIBC_HEAP) {
        /* Move and restore the break before AMP or any test can allocate. */
        test_heap();
    }
    assert(esp_amp_init() == 0);
    switch (state->mode) {
    case LIBC_CORE:
        test_core(state);
        break;
    case LIBC_HEAP:
        test_allocations();
        break;
    case LIBC_FORMAT:
        test_buffer_format();
        break;
    case LIBC_SYSCALLS:
        test_syscalls();
        break;
    case LIBC_TIME:
        test_time(&state->time);
        break;
    case INIT_FINI_FINI:
    case INIT_FINI_EXIT:
    case INIT_FINI_RETURN:
        return test_init_fini(state);
    default:
        assert(false);
    }
    esp_amp_event_notify(LIBC_COMPLETE);
    for (;;) {
        esp_amp_platform_delay_ms(1000);
    }
}
