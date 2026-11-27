/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdio.h>
#include "unity.h"
#include <stdlib.h>
#include <string.h>
#include "esp_amp.h"
#include "esp_amp_panic.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "probe.h"
#include "clients.h"
#include "esp_memory_utils.h"
#include "reload_test.h"

#if CONFIG_ESP_AMP_SUBCORE_RELOAD
#if CONFIG_ESP_AMP_SUBCORE_TYPE_LP_CORE
#include "soc/pmu_struct.h"
#endif
#if CONFIG_IDF_TARGET_ESP32P4
#include "esp_attr.h"
#include "esp_chip_info.h"
#include "hal/cache_ll.h"
#include "soc/hp_sys_clkrst_reg.h"

static bool s_withhold_bootstrap_ack;
static uint32_t s_no_ack[CONFIG_CACHE_L1_CACHE_LINE_SIZE / sizeof(uint32_t)] __NOINIT_ATTR
__attribute__((aligned(CONFIG_CACHE_L1_CACHE_LINE_SIZE)));

void __real_ets_set_appcpu_boot_addr(uint32_t address);
void __wrap_ets_set_appcpu_boot_addr(uint32_t address)
{
    if (s_withhold_bootstrap_ack && (address & BIT(31))) {
        /* Use a private SRAM loop for this one ROM dispatch. CPU1 cannot
         * acknowledge it or enter the app. Leave the real bootstrap intact. */
        *(volatile uint32_t *)CACHE_LL_L2MEM_NON_CACHE_ADDR(s_no_ack) = 0x0000006f; /* j . */
        __asm__ volatile("fence iorw, iorw" ::: "memory");
        address = (uintptr_t)s_no_ack | BIT(31);
        s_withhold_bootstrap_ack = false;
    }
    __real_ets_set_appcpu_boot_addr(address);
}
#endif

static esp_amp_queue_t s_rx;
typedef enum {
    DIRTY_QUEUES,
    PLANNED_STOP,
    STOP_TIMEOUT,
    SERVICE_TIMEOUT,
    PANIC_PENDING,
    PANIC_REPORTED,
    HUNG_SUBCORE,
    INTERRUPT_RX,
    BOOTSTRAP_TIMEOUT,
} reload_action_t;

typedef struct {
    unsigned image;
    reload_action_t action;
} reload_step_t;

#if CONFIG_HEAP_USE_HOOKS
static atomic_uint s_alloc_calls;
static atomic_uint s_alloc_bytes;
static atomic_bool s_measure_alloc;

void esp_heap_trace_alloc_hook(void *ptr, size_t size, uint32_t caps)
{
    (void)ptr;
    (void)caps;
    if (atomic_load_explicit(&s_measure_alloc, memory_order_relaxed)) {
        atomic_fetch_add_explicit(&s_alloc_calls, 1, memory_order_relaxed);
        atomic_fetch_add_explicit(&s_alloc_bytes, size, memory_order_relaxed);
    }
}

static void measure_allocations(bool enable)
{
    atomic_store_explicit(&s_measure_alloc, enable, memory_order_relaxed);
}
#else
static void measure_allocations(bool enable)
{
    (void)enable;
}
#endif

static esp_err_t measured_stop(void)
{
    measure_allocations(true);
    clients_close();
    esp_err_t err = esp_amp_stop_subcore();
    measure_allocations(false);
    return err;
}

static void check_boot_record(unsigned round, unsigned image, boot_record_t *previous)
{
    int64_t deadline = esp_timer_get_time() + 2000000;
    void *buffer = NULL;
    uint16_t len;
    while (esp_amp_queue_recv_try(&s_rx, &buffer, &len) != 0) {
        TEST_ASSERT(esp_timer_get_time() < deadline);
        vTaskDelay(1);
    }
    TEST_ASSERT(len == sizeof(boot_record_t));
    const boot_record_t *record = buffer;
    TEST_ASSERT(record->round == round && record->image == image);
    TEST_ASSERT(record->data_initial == PROBE_DATA_BASE + image && record->bss_initial == 0);
#if CONFIG_ESP_AMP_SUBCORE_TYPE_LP_CORE
    TEST_ASSERT(record->rtc_initial == PROBE_RTC_DATA);
    TEST_ASSERT(esp_ptr_in_rtc_dram_fast((void *)record->rtc_address));
#if CONFIG_ESP_AMP_SUBCORE_BUILD_TYPE_PURE_RTC_RAM_APP
    TEST_ASSERT(esp_ptr_in_rtc_dram_fast((void *)record->data_address));
    TEST_ASSERT(esp_ptr_in_rtc_dram_fast((void *)record->bss_address));
#else
    TEST_ASSERT(esp_ptr_in_dram((void *)record->data_address));
    TEST_ASSERT(esp_ptr_in_dram((void *)record->bss_address));
#endif
#elif CONFIG_IDF_TARGET_ESP32P4
    TEST_ASSERT(record->pma_addr == 0x11ffffff && record->pma_cfg == 0xc000001d);
#endif
    *previous = *record;
    TEST_ESP_OK(esp_amp_queue_free_try(&s_rx, buffer));
}

probe_state_t *setup_reload(void)
{
    TEST_ESP_OK(esp_amp_init());
    TEST_ESP_OK(esp_amp_stop_subcore());
    watch_subcore_panics();
    setup_system_print_capture();
    probe_state_t *shared = esp_amp_sys_info_alloc(PROBE_SHARED_ID, sizeof(*shared), SYS_INFO_CAP_HP);
    TEST_ASSERT(shared);
    shared->use_echo_queue = false;
    shared->one_shot_receiver = false;
    shared->component_only = false;
    atomic_init(&shared->heartbeat, 0);
    atomic_init(&shared->command, 0);
    atomic_init(&shared->queued, 0);
    atomic_init(&shared->attach_pending, 0);

    TEST_ESP_OK(esp_amp_queue_main_init(&s_rx, BOOT_QUEUE_SLOTS, sizeof(boot_record_t),
                                        NULL, NULL, false, BOOT_QUEUE_ID));
    atomic_init(&shared->late_attach_done, 0);
    atomic_init(&shared->request_pending, 0);
    clients_setup();
    return shared;
}

static int count_interrupt(void *arg)
{
    atomic_fetch_add((atomic_uint *)arg, 1);
    return 0;
}

TEST_CASE("RPMsg stays online while local event and interrupt listeners change", "[integration]")
{
    probe_state_t *state = setup_reload();
    state->round = 1;
    state->withhold_service = 0;
    TEST_ESP_OK(esp_amp_event_create(PROBE_EVENT_ID));
    void *storage = esp_amp_sys_info_get(PROBE_EVENT_ID, NULL, SYS_INFO_CAP_HP);
    TEST_ASSERT_NOT_NULL(storage);
    static StaticEventGroup_t first_group, next_group;
    EventGroupHandle_t first = xEventGroupCreateStatic(&first_group);
    EventGroupHandle_t next = xEventGroupCreateStatic(&next_group);
    TEST_ESP_OK(esp_amp_event_bind_handle(PROBE_EVENT_ID, first));
    static atomic_uint first_count, next_count;
    esp_amp_sw_intr_handle_t first_handle, next_handle;
    TEST_ESP_OK(esp_amp_sw_intr_add_handler(SW_INTR_ID_0, count_interrupt, &first_count, &first_handle));
    TEST_ESP_OK(esp_amp_sw_intr_add_handler(SW_INTR_ID_0, count_interrupt, &next_count, &next_handle));
    clients_open(false);
    load_test_image(1, test_image_partition());
    TEST_ESP_OK(esp_amp_start_subcore());
    clients_attach(state);
    atomic_store(&state->command, PROBE_SIGNAL);
    TEST_ASSERT_EQUAL_UINT(1, esp_amp_event_wait_by_id(PROBE_EVENT_ID, 1, true, true, 2000));
    TEST_ASSERT_EQUAL_UINT(1, atomic_load(&first_count));
    TEST_ASSERT_EQUAL_UINT(1, atomic_load(&next_count));

    esp_amp_sw_intr_delete_handler(first_handle);
    esp_amp_event_unbind_handle(PROBE_EVENT_ID);
    TEST_ESP_OK(esp_amp_event_bind_handle(PROBE_EVENT_ID, next));
    atomic_store(&state->command, PROBE_SIGNAL);
    TEST_ASSERT_EQUAL_UINT(1, esp_amp_event_wait_by_id(PROBE_EVENT_ID, 1, true, true, 2000));
    TEST_ASSERT_EQUAL_UINT(0, xEventGroupGetBits(first));
    TEST_ASSERT_EQUAL_UINT(1, atomic_load(&first_count));
    TEST_ASSERT_EQUAL_UINT(2, atomic_load(&next_count));
    TEST_ASSERT_EQUAL_PTR(storage, esp_amp_sys_info_get(PROBE_EVENT_ID, NULL, SYS_INFO_CAP_HP));
    TEST_ASSERT_TRUE(clients_request(1, 1, 2000));
    clients_close();
    TEST_ESP_OK(esp_amp_stop_subcore());
    clients_detach();
    esp_amp_event_unbind_handle(PROBE_EVENT_ID);
    esp_amp_sw_intr_delete_handler(next_handle);
}

void reset_boot_queue(void)
{
    const esp_amp_queue_conf_t *config = esp_amp_sys_info_get(BOOT_QUEUE_ID, NULL, SYS_INFO_CAP_HP);
    TEST_ESP_OK(esp_amp_queue_reset(&s_rx, config));
}

static void run_reload(const reload_step_t *steps, unsigned count)
{
    const esp_partition_t *image_b = test_image_partition();
    probe_state_t *shared = setup_reload();
    unsigned expected_panics = 0;
    boot_record_t previous = {0};
    esp_amp_queue_conf_t *queue = esp_amp_sys_info_get(BOOT_QUEUE_ID, NULL, SYS_INFO_CAP_HP);
    const esp_amp_queue_conf_t *system_queue = esp_amp_sys_info_get(SYS_INFO_RESERVED_ID_SYSTEM, NULL, SYS_INFO_CAP_HP);
    const esp_amp_queue_conf_t *sample_tx = NULL, *sample_rx = NULL;
    TEST_ASSERT(queue && system_queue);
    const UBaseType_t task_count = uxTaskGetNumberOfTasks();
    uint8_t *guard = heap_caps_malloc(256, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    TEST_ASSERT(guard);
    memset(guard, 0xa5, 256);
    size_t warm_heap = 0;
    unsigned last_healthy_image = 0;
    bool rollback = false;

#if CONFIG_IDF_TARGET_ESP32P4
    /* The P4 ROM uses different shared guard and RNG locations before ECO3. */
    esp_chip_info_t chip;
    esp_chip_info(&chip);
    uintptr_t rom_guard_addr = chip.revision >= 300 ? 0x4ffbff9c : 0x4ff3ff9c;
    uintptr_t rng_ctrl = chip.revision >= 300 ? 0x50126000 : 0x500e51d8;
    uint32_t rom_guard = *(volatile uint32_t *)rom_guard_addr;
#endif
    for (unsigned i = 0; i < count; i++) {
#if CONFIG_HEAP_USE_HOOKS
        atomic_store(&s_alloc_calls, 0);
        atomic_store(&s_alloc_bytes, 0);
#endif
        unsigned round = i + 1;
        reload_action_t action = steps[i].action;
        unsigned image = rollback ? last_healthy_image : steps[i].image;
        if (rollback) {
            TEST_ASSERT(image == 1);
            printf("RELOAD ROLLBACK round=%u image=%u\n", round, image);
        }

        expect_service_print(round, image);
        shared->round = round;
        shared->withhold_service = action == SERVICE_TIMEOUT;
        atomic_store(&shared->command, 0);
        atomic_store(&shared->queued, 0);
        reset_boot_queue();
        atomic_store(&shared->request_pending, 0);
        measure_allocations(true);
        clients_open(action == INTERRUPT_RX);
        if (round == 1) {
            sample_tx = esp_amp_sys_info_get(SYS_INFO_RESERVED_ID_RPMSG_MAIN_TO_SUB, NULL, SYS_INFO_CAP_HP);
            sample_rx = esp_amp_sys_info_get(SYS_INFO_RESERVED_ID_RPMSG_SUB_TO_MAIN, NULL, SYS_INFO_CAP_HP);
            TEST_ASSERT_NOT_NULL(sample_tx);
            TEST_ASSERT_NOT_NULL(sample_rx);
        }
        measure_allocations(false);
        if (round > 1) {
            TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_ARG, esp_amp_load_subcore_image_from_buffer((const void *)previous.data_address, sizeof(unsigned)));
#if CONFIG_ESP_AMP_SUBCORE_TYPE_LP_CORE
            TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_ARG, esp_amp_load_subcore_image_from_buffer((const void *)previous.rtc_address, sizeof(unsigned)));
#endif
        }
        TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_STATE, esp_amp_start_subcore());
        measure_allocations(true);
        load_test_image(image, image_b);
        measure_allocations(false);
        esp_partition_t unreadable = *image_b;
        unreadable.flash_chip = NULL;
        TEST_ASSERT_EQUAL_INT(ESP_ERR_NOT_SUPPORTED, esp_amp_load_subcore_image_from_partition(&unreadable));
        TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_SIZE, esp_amp_load_subcore_image_from_buffer(reload_image_a, 1));
#if CONFIG_IDF_TARGET_ESP32P4
        uint32_t rng_enabled = REG_READ(rng_ctrl) & BIT(0);
        if (action == BOOTSTRAP_TIMEOUT) {
            s_withhold_bootstrap_ack = true;
            int64_t before = esp_timer_get_time();
            TEST_ASSERT_EQUAL_INT(ESP_ERR_TIMEOUT, esp_amp_start_subcore());
            TEST_ASSERT_FALSE_MESSAGE(s_withhold_bootstrap_ack, "bootstrap fault was never injected");
            TEST_ASSERT(esp_timer_get_time() - before >= 50000);
            TEST_ASSERT(REG_GET_BIT(HP_SYS_CLKRST_HP_RST_EN0_REG, HP_SYS_CLKRST_REG_RST_EN_CORE1_GLOBAL));
            TEST_ASSERT(!REG_GET_BIT(HP_SYS_CLKRST_SOC_CLK_CTRL0_REG, HP_SYS_CLKRST_REG_CORE1_CPU_CLK_EN));
            clients_expect_down();
            TEST_ESP_OK(esp_amp_stop_subcore());
            puts("RELOAD BOOTSTRAP TIMEOUT");
        }
#endif
        printf("RELOAD START round=%u image=%u\n", round, image);
        measure_allocations(true);
        TEST_ESP_OK(esp_amp_start_subcore());
        measure_allocations(false);
#if CONFIG_IDF_TARGET_ESP32P4
        TEST_ASSERT(*(volatile uint32_t *)rom_guard_addr == rom_guard);
        TEST_ASSERT(*(volatile uint32_t *)CACHE_LL_L2MEM_NON_CACHE_ADDR(rom_guard_addr) == rom_guard);
        TEST_ASSERT((REG_READ(rng_ctrl) & BIT(0)) == rng_enabled);
#endif
        check_running_subcore(image_b);
        clients_attach(shared);
        check_boot_record(round, image, &previous);
        bool ready = clients_request(round, image, action == SERVICE_TIMEOUT ? 100 : 2000);
        TEST_ASSERT(ready == (action != SERVICE_TIMEOUT));
        rollback = !ready;
        if (ready) {
            last_healthy_image = image;
        } else {
            puts("RELOAD READY TIMEOUT");
        }
        unsigned running = atomic_load(&shared->heartbeat);
        vTaskDelay(2);
        TEST_ASSERT(atomic_load(&shared->heartbeat) != running);
        if (action == PLANNED_STOP || action == PANIC_REPORTED) {
            clients_defer(shared, round, image);
        }
        bool panic_round = action == PANIC_PENDING || action == PANIC_REPORTED;
        if (action == PLANNED_STOP) {
            clients_wake();
            TEST_ESP_OK(measured_stop());
        } else if (action == STOP_TIMEOUT) {
            atomic_store(&shared->command, PROBE_HOLD_PRINT);
            TEST_ASSERT(ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(2000)) == 1);
            TEST_ASSERT(measured_stop() == ESP_ERR_TIMEOUT);
            TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_STATE, esp_amp_load_subcore_image_from_buffer(reload_image_a, reload_image_a_size()));
            TEST_ASSERT_EQUAL_INT(ESP_ERR_INVALID_STATE, esp_amp_start_subcore());
            uint32_t stopped = atomic_load(&shared->heartbeat);
            vTaskDelay(2);
            TEST_ASSERT(atomic_load(&shared->heartbeat) == stopped);
            release_held_print();
            TEST_ESP_OK(measured_stop());
            check_held_print_done();
            puts("RELOAD TIMEOUT RETRY PASS");
        } else if (panic_round) {
            unsigned expected = ++expected_panics;
            UBaseType_t priority = uxTaskPriorityGet(NULL);
            if (action == PANIC_PENDING) {
                vTaskPrioritySet(NULL, tskIDLE_PRIORITY + 2);
            }
            atomic_store(&shared->command, PROBE_PANIC);
            if (action == PANIC_PENDING) {
                /* Stop while the panic report is still pending in System. */
                int64_t deadline = esp_timer_get_time() + 2000000;
                while (!esp_amp_subcore_panic()) {
                    TEST_ASSERT(esp_timer_get_time() < deadline);
                }
                TEST_ASSERT(subcore_panic_count() == expected - 1);
                TEST_ESP_OK(measured_stop());
                vTaskPrioritySet(NULL, priority);
                TEST_ASSERT(ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(2000)) == 1);
            } else {
                /* The System callback wakes the monitor, which wakes both clients. */
                TEST_ASSERT(ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(2000)) == 1);
                TEST_ASSERT(esp_amp_subcore_panic());
                clients_wake();
                TEST_ESP_OK(measured_stop());
            }
            TEST_ASSERT(esp_amp_subcore_panic() && g_esp_amp_subcore_panic_dump->is_abort);
            TEST_ASSERT(subcore_panic_count() == expected);
            printf("RELOAD DUMP round=%u\n", round);
        } else {
            /* Keep the lower-priority supplicant from draining old packets
             * while the subcore fills the ring and borrows the last slot. */
            UBaseType_t priority = uxTaskPriorityGet(NULL);
            vTaskPrioritySet(NULL, tskIDLE_PRIORITY + 2);
            if (action == INTERRUPT_RX) {
                clients_close(); /* Mask interrupt dispatch before queuing stale traffic. */
            }
            atomic_store(&shared->command, action == HUNG_SUBCORE ? PROBE_HANG : PROBE_DROP_TRAFFIC);
            int64_t deadline = esp_timer_get_time() + 500000;
            while (!atomic_load(&shared->queued)) {
                TEST_ASSERT(esp_timer_get_time() < deadline);
            }
            /* The subcore stopped polling. Leave an old request in the other
             * ring. The next boot must not receive it. */
            clients_queue_old_request(round, image);
            TEST_ESP_OK(measured_stop());
            vTaskPrioritySet(NULL, priority);
        }

#if CONFIG_ESP_AMP_SUBCORE_TYPE_LP_CORE
        TEST_ASSERT(!PMU.hp_ext.int_raw.sw && !PMU.lp_ext.int_raw.sw_trigger);
#endif
        uint32_t frozen = atomic_load(&shared->heartbeat);
        vTaskDelay(2);
        TEST_ASSERT(atomic_load(&shared->heartbeat) == frozen);
        TEST_ASSERT(esp_amp_subcore_panic() == panic_round);
        TEST_ESP_OK(measured_stop());
        for (unsigned j = 0; j < 256; j++) {
            TEST_ASSERT(guard[j] == 0xa5);
        }
        TEST_ASSERT_EQUAL_UINT_MESSAGE(task_count, uxTaskGetNumberOfTasks(), "maincore task count changed across reload");
        TEST_ASSERT_EQUAL_PTR_MESSAGE(queue, esp_amp_sys_info_get(BOOT_QUEUE_ID, NULL, SYS_INFO_CAP_HP), "boot queue storage moved");
        TEST_ASSERT_EQUAL_PTR_MESSAGE(system_queue, esp_amp_sys_info_get(SYS_INFO_RESERVED_ID_SYSTEM, NULL, SYS_INFO_CAP_HP), "System queue storage moved");
        TEST_ASSERT_EQUAL_PTR(sample_tx, esp_amp_sys_info_get(SYS_INFO_RESERVED_ID_RPMSG_MAIN_TO_SUB, NULL, SYS_INFO_CAP_HP));
        TEST_ASSERT_EQUAL_PTR(sample_rx, esp_amp_sys_info_get(SYS_INFO_RESERVED_ID_RPMSG_SUB_TO_MAIN, NULL, SYS_INFO_CAP_HP));
        check_system_prints(round);
        clients_check_rings(sample_tx, sample_rx);
        TEST_ASSERT(heap_caps_check_integrity_all(true));
        size_t heap = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        clients_detach();
        if (round == 2) {
            warm_heap = heap;
        } else if (round > 2) {
            TEST_ASSERT_EQUAL_UINT_MESSAGE(warm_heap, heap, "free maincore heap changed after warm-up");
        }
        printf("RELOAD STOP round=%u image=%u counter=%lu heap=%u\n",
               round, image, (unsigned long)frozen, (unsigned)heap);
#if CONFIG_HEAP_USE_HOOKS
        printf("RELOAD ALLOC round=%u calls=%u bytes=%u\n", round,
               atomic_load(&s_alloc_calls), atomic_load(&s_alloc_bytes));
#endif
    }
    TEST_ASSERT(subcore_panic_count() == expected_panics);
    free(guard);
}

TEST_CASE("the supervisor wakes both waiting RPMsg clients on a planned stop", "[rpmsg]")
{
    const reload_step_t steps[] = {{1, PLANNED_STOP}};
    run_reload(steps, sizeof(steps) / sizeof(steps[0]));
}

TEST_CASE("stop can be retried after System releases a held print buffer", "[system]")
{
    const reload_step_t steps[] = {{1, STOP_TIMEOUT}, {2, DIRTY_QUEUES}};
    run_reload(steps, sizeof(steps) / sizeof(steps[0]));
}

TEST_CASE("the application rolls back when the subcore attaches but its service never responds", "[loader]")
{
    const reload_step_t steps[] = {{1, DIRTY_QUEUES}, {2, SERVICE_TIMEOUT}, {2, DIRTY_QUEUES}};
    run_reload(steps, sizeof(steps) / sizeof(steps[0]));
}

TEST_CASE("a pending System panic report reaches the application after stop", "[panic]")
{
    const reload_step_t steps[] = {{1, PANIC_PENDING}, {2, DIRTY_QUEUES}};
    run_reload(steps, sizeof(steps) / sizeof(steps[0]));
}

TEST_CASE("both waiting RPMsg clients reconnect after the supervisor reports a subcore panic", "[panic]")
{
    const reload_step_t steps[] = {{2, PANIC_REPORTED}, {1, DIRTY_QUEUES}};
    run_reload(steps, sizeof(steps) / sizeof(steps[0]));
}

TEST_CASE("interrupt-driven RPMsg receives only fresh traffic after a hung subcore restarts", "[rpmsg]")
{
    const reload_step_t steps[] = {{2, HUNG_SUBCORE}, {1, INTERRUPT_RX}};
    run_reload(steps, sizeof(steps) / sizeof(steps[0]));
}

#if CONFIG_IDF_TARGET_ESP32P4
TEST_CASE("P4 holds CPU1 in reset after a bootstrap timeout until the next start", "[bootstrap]")
{
    /* The first dispatch uses the parked CPU. The second dispatch runs the restart bootstrap. */
    const reload_step_t steps[] = {{1, DIRTY_QUEUES}, {1, BOOTSTRAP_TIMEOUT}};
    run_reload(steps, sizeof(steps) / sizeof(steps[0]));
}
#endif

TEST_CASE("repeated subcore reloads keep maincore resource usage stable", "[integration]")
{
    const reload_step_t steps[] = {
        {1, DIRTY_QUEUES}, {1, STOP_TIMEOUT}, {2, SERVICE_TIMEOUT}, {2, PANIC_PENDING},
        {2, PANIC_REPORTED}, {2, HUNG_SUBCORE}, {1, INTERRUPT_RX},
    };
    run_reload(steps, sizeof(steps) / sizeof(steps[0]));
}
#endif
