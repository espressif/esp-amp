/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <stdatomic.h>
#include <stdint.h>
#include <stdbool.h>

#define PROBE_ECHO_MAIN_TO_SUB_ID 0x524
#define PROBE_ECHO_SUB_TO_MAIN_ID 0x525
#define PROBE_RPC_CLIENT 7
#define PROBE_RPC_SERVER 8
#define PROBE_RPC_ECHO 1
#define BOOT_QUEUE_ID 0x521
#define BOOT_QUEUE_SLOTS 4
#define HELD_PRINT "RELOAD HELD\n"
#define PROBE_EVENT_ID 0x523
#define PROBE_SHARED_ID 0x39
#define PROBE_DATA_BASE 0x3600u
#define PROBE_RTC_DATA 0x39c6u
#define PROBE_CONTROL_EPT 1
#define PROBE_SUBCORE_EPT 2
#define PROBE_SAMPLE_EPT 3
#define PROBE_STATUS_EPT 4
#define PROBE_CALIBRATION_EPT 5

enum {
    PROBE_READY = 1,
    PROBE_PING,
    PROBE_PONG,
    PROBE_DEFER_REPLY,
    PROBE_OLD,
    PROBE_ECHO,
};

enum {
    PROBE_DROP_TRAFFIC = 1,
    PROBE_HANG,
    PROBE_PANIC,
    PROBE_ATTACH_ONLY,
    PROBE_HOLD_PRINT,
    PROBE_REBUILD_QUEUE,
    PROBE_SIGNAL,
    PROBE_PRINT_IMAGE,
    PROBE_EVENT,
    PROBE_SW_INTR,
    PROBE_SERVE_RPC,
    PROBE_ENABLE_RX_IRQ,
};

typedef struct {
    uint32_t type;
    uint32_t round;
    uint32_t image;
} probe_message_t;

typedef struct {
    uint32_t round;
    uint32_t image;
    uint32_t data_initial;
    uint32_t bss_initial;
    uintptr_t data_address;
    uintptr_t bss_address;
#if CONFIG_ESP_AMP_SUBCORE_TYPE_LP_CORE
    uint32_t rtc_initial;
    uintptr_t rtc_address;
#elif CONFIG_IDF_TARGET_ESP32P4
    uint32_t pma_addr;
    uint32_t pma_cfg;
#endif
} boot_record_t;

typedef struct {
    uint32_t round;
    uint32_t withhold_service;
    bool use_echo_queue;
    bool one_shot_receiver;
    bool component_only;
    atomic_uint boots;
    atomic_uint late_attach_done;
    atomic_uint attach_pending;
    atomic_uint heartbeat;
    atomic_uint command;
    atomic_uint queued;
    atomic_uint request_pending;
} probe_state_t;
