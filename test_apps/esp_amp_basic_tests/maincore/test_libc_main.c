/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */
#include <stdbool.h>
#include <inttypes.h>
#include <stdio.h>

#include "esp_amp.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "unity.h"
#include "esp_timer.h"
#if CONFIG_IDF_TARGET_ESP32P4 && CONFIG_PM_ENABLE
#include "esp_pm.h"
#include "esp_chip_info.h"
#endif
#include "libc_test_common.h"
#if CONFIG_IDF_TARGET_ESP32P4
#include "rom/libc_stubs.h"
#include "esp_amp_platform.h"
#endif

extern const uint8_t subcore_test_libc_bin_start[] asm("_binary_subcore_test_libc_bin_start");
extern const uint8_t subcore_test_libc_bin_end[] asm("_binary_subcore_test_libc_bin_end");

static libc_test_state_t *prepare_libc(unsigned mode)
{
    TEST_ASSERT_EQUAL(ESP_OK, esp_amp_init());
    libc_test_state_t *state = esp_amp_sys_info_alloc(LIBC_SYS_INFO_ID, sizeof(*state), SYS_INFO_CAP_HP);
    TEST_ASSERT_NOT_NULL(state);
    state->mode = mode;
    atomic_init(&state->core_bits, 0);
    atomic_init(&state->flags, 0);
    atomic_init(&state->callback_order, 0);
    atomic_init(&state->global_destructors, 0);
    atomic_init(&state->fini_calls, 0);
    atomic_init(&state->exit_status, UINT32_MAX);
    atomic_init(&state->time.phase, 0);
    atomic_init(&state->time.ready, 0);
    atomic_init(&state->time.done, 0);
    atomic_init(&state->time.backwards, 0);

    return state;
}

static libc_test_state_t *start_libc(unsigned mode)
{
    libc_test_state_t *state = prepare_libc(mode);
    size_t image_size = (uintptr_t)subcore_test_libc_bin_end - (uintptr_t)subcore_test_libc_bin_start;
    TEST_ASSERT_EQUAL(ESP_OK, esp_amp_load_subcore_image_from_buffer(subcore_test_libc_bin_start, image_size));
    TEST_ASSERT_EQUAL(ESP_OK, esp_amp_start_subcore());
    return state;
}

TEST_CASE("libc functions on subcore", "[esp_amp]")
{
    libc_test_state_t *state = start_libc(LIBC_CORE);
    TEST_ASSERT_EQUAL(LIBC_READY, esp_amp_event_wait(LIBC_READY, true, true, 5000));
    esp_amp_sw_intr_trigger(SW_INTR_ID_0);
    vTaskDelay(pdMS_TO_TICKS(2000));
    TEST_ASSERT_EQUAL_UINT(LIBC_CORE_ALL, atomic_load(&state->core_bits));
    esp_amp_stop_subcore();
}

static void check_complete(unsigned mode)
{
    start_libc(mode);
    TEST_ASSERT_EQUAL(LIBC_COMPLETE, esp_amp_event_wait(LIBC_COMPLETE, true, true, 5000));
    esp_amp_stop_subcore();
}

TEST_CASE("heap bounds and allocation on subcore", "[esp_amp]")
{
    check_complete(LIBC_HEAP);
}

TEST_CASE("libc buffer formatting on subcore", "[esp_amp]")
{
    check_complete(LIBC_FORMAT);
}

#if CONFIG_IDF_TARGET_ESP32P4
/* Persistent storage keeps concurrent maincore ROM calls valid even after the
 * original table pointer is restored. No caller receives a stack-backed table.
 */
static struct syscall_stub_table rom_probe_table;
static struct syscall_stub_table *original_rom_table;
static atomic_uint subcore_rom_callbacks;
static atomic_uint main_rom_callbacks;

static struct _reent *IRAM_ATTR probe_rom_getreent(void)
{
    if (esp_amp_platform_get_core_id() != 0) {
        atomic_fetch_add(&subcore_rom_callbacks, 1);
        return NULL;
    }
    atomic_fetch_add(&main_rom_callbacks, 1);
    return (original_rom_table->__getreent)();
}

static void IRAM_ATTR probe_rom_abort(void)
{
    if (esp_amp_platform_get_core_id() != 0) {
        atomic_fetch_add(&subcore_rom_callbacks, 1);
        for (;;) {}
    }
    atomic_fetch_add(&main_rom_callbacks, 1);
    original_rom_table->_abort();
}

static int IRAM_ATTR probe_rom_read(struct _reent *r, int fd, void *buffer, int size)
{
    if (esp_amp_platform_get_core_id() != 0) {
        atomic_fetch_add(&subcore_rom_callbacks, 1);
        return -1;
    }
    atomic_fetch_add(&main_rom_callbacks, 1);
    return original_rom_table->_read_r(r, fd, buffer, size);
}
#endif

TEST_CASE("unsupported syscalls on subcore", "[esp_amp]")
{
#if CONFIG_IDF_TARGET_ESP32P4
    prepare_libc(LIBC_SYSCALLS);
    original_rom_table = syscall_table_ptr;
    TEST_ASSERT_NOT_NULL(original_rom_table);
    rom_probe_table = *original_rom_table;
    rom_probe_table.__getreent = probe_rom_getreent;
    rom_probe_table._read_r = probe_rom_read;
    rom_probe_table._abort = probe_rom_abort;
    atomic_store(&subcore_rom_callbacks, 0);
    atomic_store(&main_rom_callbacks, 0);
    __atomic_store_n(&syscall_table_ptr, &rom_probe_table, __ATOMIC_SEQ_CST);
#if !CONFIG_LIBC_PICOLIBC
    /* Picolibc deliberately makes this legacy ROM slot abort. Only exercise
     * forwarding where the maincore actually provides a Newlib reent object.
     */
    struct _reent *forwarded = (syscall_table_ptr->__getreent)();
    bool forwarding_ok = forwarded != NULL && forwarded == (original_rom_table->__getreent)();
#endif
    size_t image_size = (uintptr_t)subcore_test_libc_bin_end - (uintptr_t)subcore_test_libc_bin_start;
    esp_err_t loaded = esp_amp_load_subcore_image_from_buffer(subcore_test_libc_bin_start, image_size);
    int started = -1;
    uint32_t events = 0;
    if (loaded == ESP_OK) {
        started = esp_amp_start_subcore();
        if (started == 0) {
            events = esp_amp_event_wait(LIBC_COMPLETE, true, true, 5000);
        }
    }
    __atomic_store_n(&syscall_table_ptr, original_rom_table, __ATOMIC_SEQ_CST);
    unsigned callbacks = atomic_load(&subcore_rom_callbacks);
    unsigned main_calls = atomic_load(&main_rom_callbacks);
    bool restored = syscall_table_ptr == original_rom_table;
    esp_amp_stop_subcore();
    printf("ROM table probe subcore=%u maincore=%u restored=%d\n", callbacks, main_calls, restored);
    TEST_ASSERT_TRUE(restored);
    TEST_ASSERT_EQUAL(ESP_OK, loaded);
    TEST_ASSERT_EQUAL(0, started);
    TEST_ASSERT_EQUAL(LIBC_COMPLETE, events);
    TEST_ASSERT_EQUAL_UINT(0, callbacks);
#if !CONFIG_LIBC_PICOLIBC
    TEST_ASSERT_TRUE(forwarding_ok);
    TEST_ASSERT_GREATER_THAN(0, main_calls);
#endif
#else
    check_complete(LIBC_SYSCALLS);
#endif
}

static void check_init_fini(unsigned mode)
{
    libc_test_state_t *state = start_libc(mode);
    TEST_ASSERT_EQUAL(LIBC_COMPLETE, esp_amp_event_wait(LIBC_COMPLETE, true, true, 5000));
    vTaskDelay(pdMS_TO_TICKS(200));
    bool lp = false;
#if CONFIG_ESP_AMP_SUBCORE_TYPE_LP_CORE
    lp = true;
#endif
    bool picolibc = false;
#if CONFIG_LIBC_PICOLIBC
    picolibc = true;
#endif
    bool terminal = mode == INIT_FINI_EXIT || (mode == INIT_FINI_RETURN && !lp);
    /* Picolibc dispatches registered callbacks through fini_array; Newlib's
     * exit() dispatches them separately from the fini-array walker.
     */
    bool callbacks = terminal || (mode == INIT_FINI_FINI && picolibc);
    bool fini = mode == INIT_FINI_FINI || (terminal && (!lp || picolibc));
    unsigned expected = INIT_FINI_CONSTRUCTOR | INIT_FINI_LOCAL_DESTRUCTOR;
    if (terminal) {
        expected |= INIT_FINI_TERMINAL_EXIT;
    }
    TEST_ASSERT_EQUAL_UINT(expected, atomic_load(&state->flags));
    TEST_ASSERT_EQUAL_UINT(callbacks ? 213 : 0, atomic_load(&state->callback_order));
    TEST_ASSERT_EQUAL_UINT(callbacks ? 1 : 0, atomic_load(&state->global_destructors));
    TEST_ASSERT_EQUAL_UINT(fini ? 1 : 0, atomic_load(&state->fini_calls));
    TEST_ASSERT_EQUAL_UINT(terminal ? (mode == INIT_FINI_EXIT ? 17 : 0) : UINT32_MAX, atomic_load(&state->exit_status));
}

TEST_CASE("subcore explicit finalization preserves C++ lifecycle", "[esp_amp]")
{
    check_init_fini(INIT_FINI_FINI);
}

TEST_CASE("subcore exit runs registered callbacks once", "[esp_amp]")
{
    check_init_fini(INIT_FINI_EXIT);
}

TEST_CASE("subcore main return preserves core-specific termination", "[esp_amp]")
{
    check_init_fini(INIT_FINI_RETURN);
}

static bool wait_time_phase(atomic_uint *value, unsigned expected)
{
    int64_t deadline = esp_timer_get_time() + 5000000;
    while (atomic_load(value) != expected && esp_timer_get_time() < deadline) {
        vTaskDelay(1);
    }
    return atomic_load(value) == expected;
}

TEST_CASE("subcore delays agree with elapsed time", "[esp_amp]")
{
    libc_test_state_t *state = start_libc(LIBC_TIME);
    TEST_ASSERT_TRUE(wait_time_phase(&state->time.ready, 1));
    int64_t start = esp_timer_get_time();
    atomic_store(&state->time.phase, 1);
    TEST_ASSERT_TRUE(wait_time_phase(&state->time.done, 1));
    int64_t elapsed = esp_timer_get_time() - start;
    esp_amp_stop_subcore();
    TEST_ASSERT_TRUE(state->time.after >= state->time.before);
    uint64_t subcore_ms = state->time.after - state->time.before;
    /* Both delay APIs contribute 20 ms; maincore scheduling adds observation lag. */
    printf("TIMING fixed subcore_ms=%" PRIu64 " maincore_us=%" PRIi64 "\n", subcore_ms, elapsed);
    TEST_ASSERT_TRUE(subcore_ms >= 30 && subcore_ms <= 50);
    TEST_ASSERT_TRUE(elapsed >= 35000);
}

#if CONFIG_IDF_TARGET_ESP32P4 && CONFIG_PM_ENABLE
static esp_err_t set_test_frequency(int mhz)
{
    esp_pm_config_t config = {.max_freq_mhz = mhz, .min_freq_mhz = mhz, .light_sleep_enable = false};
    esp_err_t result = esp_pm_configure(&config);
    vTaskDelay(pdMS_TO_TICKS(100));
    return result;
}

TEST_CASE("subcore timing survives CPU frequency changes", "[esp_amp]")
{
    esp_pm_config_t original;
    TEST_ASSERT_EQUAL(ESP_OK, esp_pm_get_configuration(&original));
    esp_chip_info_t chip;
    esp_chip_info(&chip);
    int low_mhz = chip.revision >= 300 ? 100 : 90;
    libc_test_state_t *state = start_libc(LIBC_TIME);
    bool ready = wait_time_phase(&state->time.ready, 1);
    esp_err_t frequency_result = set_test_frequency(low_mhz);
    atomic_store(&state->time.phase, 2);
    ready = ready && wait_time_phase(&state->time.ready, 2);
    for (unsigned i = 0; i < 4 && ready && frequency_result == ESP_OK; i++) {
        frequency_result = set_test_frequency((i % 2) ? low_mhz : low_mhz * 2);
    }
    atomic_store(&state->time.phase, 0);
    bool sampling_done = ready && wait_time_phase(&state->time.done, 2);
    unsigned backwards = atomic_load(&state->time.backwards);

    int64_t elapsed[2] = {0};
    bool delays_done = sampling_done;
    esp_err_t delay_frequency_result = ESP_OK;
    for (unsigned i = 0; i < 2 && delays_done && delay_frequency_result == ESP_OK; i++) {
        delay_frequency_result = set_test_frequency(low_mhz);
        atomic_store(&state->time.phase, 3 + i);
        bool started = wait_time_phase(&state->time.ready, 3 + i);
        int64_t start = esp_timer_get_time();
        vTaskDelay(pdMS_TO_TICKS(100));
        esp_err_t high_result = set_test_frequency(low_mhz * 2);
        if (delay_frequency_result == ESP_OK) {
            delay_frequency_result = high_result;
        }
        delays_done = started && wait_time_phase(&state->time.done, 3 + i);
        elapsed[i] = esp_timer_get_time() - start;
    }
    /* Restore the maincore's policy before any result assertion can abort. */
    esp_err_t restore_result = esp_pm_configure(&original);
    esp_amp_stop_subcore();
    TEST_ASSERT_EQUAL(ESP_OK, restore_result);
    TEST_ASSERT_EQUAL(ESP_OK, frequency_result);
    TEST_ASSERT_EQUAL(ESP_OK, delay_frequency_result);
    TEST_ASSERT_TRUE(ready && sampling_done && delays_done);
    TEST_ASSERT_EQUAL_UINT(0, backwards);
    /* Up to one RTOS tick can elapse before the maincore observes subcore readiness. */
    printf("TIMING DFS backwards=%u delay_us=%" PRIi64 " delay_ms=%" PRIi64 "\n", backwards, elapsed[0], elapsed[1]);
    TEST_ASSERT_TRUE(elapsed[0] >= 970000 && elapsed[0] <= 1030000);
    TEST_ASSERT_TRUE(elapsed[1] >= 970000 && elapsed[1] <= 1030000);
}
#endif
