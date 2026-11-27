/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: CC0-1.0
 */
#pragma once
#include "esp_amp.h"

void demo_start_subcore(esp_amp_rpmsg_dev_t *rpmsg);
#if CONFIG_ESP_AMP_SUBCORE_RELOAD
/* Call after the last local RPC endpoint has been released. */
void demo_stop_subcore(esp_amp_rpmsg_dev_t *rpmsg);
#endif
