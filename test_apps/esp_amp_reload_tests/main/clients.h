/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include "esp_amp.h"
#include "esp_partition.h"
#include "probe.h"

void clients_setup(void);
void clients_check_late_attach(probe_state_t *state, const esp_partition_t *image_b);
void clients_expect_peer_busy(void);
void clients_queue_echo(probe_state_t *state, unsigned tag);
void clients_check_fresh_queue(probe_state_t *state);
void clients_check_local_rebuild(probe_state_t *state);
void clients_open(bool interrupt_rx);
void clients_attach(probe_state_t *state);
bool clients_request(unsigned round, unsigned image, unsigned timeout_ms);
void clients_defer(probe_state_t *state, unsigned round, unsigned image);
void clients_wake(void);
void clients_close(void);
void clients_check_held_tx(void);
void clients_expect_down(void);
void clients_check_rings(const esp_amp_queue_conf_t *tx, const esp_amp_queue_conf_t *rx);
void clients_queue_old_request(unsigned round, unsigned image);
void clients_detach(void);
