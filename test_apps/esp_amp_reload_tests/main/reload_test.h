/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include "esp_partition.h"
#include "probe.h"

extern const uint8_t reload_image_a[] asm("_binary_reload_a_bin_start");

size_t reload_image_a_size(void);

#if CONFIG_ESP_AMP_SUBCORE_RELOAD
probe_state_t *setup_reload(void);
void reset_boot_queue(void);
probe_state_t *setup_component_probe(void);
void start_component_probe(unsigned image);
void setup_system_print_capture(void);
void expect_service_print(unsigned round, unsigned image);
void check_system_prints(unsigned count);
void release_held_print(void);
void check_held_print_done(void);
void watch_subcore_panics(void);
unsigned subcore_panic_count(void);
void load_test_image(unsigned image, const esp_partition_t *image_b);
void check_running_subcore(const esp_partition_t *image_b);
#endif

const esp_partition_t *test_image_partition(void);
