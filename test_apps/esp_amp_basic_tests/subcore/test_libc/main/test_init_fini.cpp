/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */
#include <assert.h>
#include <stdlib.h>

#include "esp_amp.h"
#include "libc_test_common.h"

static libc_test_state_t *state;
static volatile unsigned constructor_calls;

static void record_callback(unsigned digit)
{
    atomic_store(&state->callback_order, atomic_load(&state->callback_order) * 10 + digit);
}

class InitFiniGlobalObject {
public:
    InitFiniGlobalObject() : magic(0x51a7c0de)
    {
        constructor_calls = constructor_calls + 1;
    }
    ~InitFiniGlobalObject()
    {
        assert(magic == 0x51a7c0de);
        atomic_fetch_add(&state->global_destructors, 1);
        record_callback(3);
    }

private:
    unsigned magic;
};

static InitFiniGlobalObject global_object;

class LocalObject {
public:
    ~LocalObject()
    {
        atomic_fetch_or(&state->flags, INIT_FINI_LOCAL_DESTRUCTOR);
    }
};

static void first_callback()
{
    record_callback(1);
}
static void second_callback()
{
    record_callback(2);
}

/* Separate the fini-array walker from C++'s registered destructor callbacks. */
static void __attribute__((destructor(101))) fini_callback()
{
    atomic_fetch_add(&state->fini_calls, 1);
}

extern "C" void __libc_fini_array(void);

static void __attribute__((noreturn)) wait_forever()
{
    for (;;) {
        esp_amp_platform_delay_ms(1000);
    }
}

/* Test-only terminal hook: exit(), atexit and the actual libc finalizer run
 * normally. Report their results before the low-level terminal operation.
 */
extern "C" void __attribute__((noreturn)) _exit(int status)
{
    atomic_store(&state->exit_status, (unsigned)status);
    atomic_fetch_or(&state->flags, INIT_FINI_TERMINAL_EXIT);
    esp_amp_event_notify(LIBC_COMPLETE);
    wait_forever();
}

extern "C" int test_init_fini(libc_test_state_t *test_state)
{
    state = test_state;
    assert(state != NULL);
    assert(constructor_calls == 1);
    atomic_fetch_or(&state->flags, INIT_FINI_CONSTRUCTOR);
    {
        LocalObject local;
    }
    assert(atexit(first_callback) == 0);
    assert(atexit(second_callback) == 0);

    if (state->mode == INIT_FINI_FINI) {
        __libc_fini_array();
        esp_amp_event_notify(LIBC_COMPLETE);
        wait_forever();
    }
    if (state->mode == INIT_FINI_EXIT) {
        exit(17);
    }
    assert(state->mode == INIT_FINI_RETURN);
#if CONFIG_ESP_AMP_SUBCORE_TYPE_LP_CORE
    /* LP startup halts after main returns without calling exit(). */
    esp_amp_event_notify(LIBC_COMPLETE);
#endif
    return 0;
}
