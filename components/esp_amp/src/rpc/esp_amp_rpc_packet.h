/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include "esp_amp_rpc.h"

int esp_amp_rpc_prepare_packet(esp_amp_rpmsg_dev_t *dev, const esp_amp_rpc_pkt_t *header, const void *body,
                               esp_amp_rpc_pkt_t **out_packet);
int esp_amp_rpc_publish_packet(esp_amp_rpmsg_dev_t *dev, esp_amp_rpmsg_ept_t *ept, uint16_t dst,
                               esp_amp_rpc_pkt_t *packet, uint32_t size);
int esp_amp_rpc_send_packet(esp_amp_rpmsg_dev_t *dev, esp_amp_rpmsg_ept_t *ept, uint16_t dst,
                            const esp_amp_rpc_pkt_t *header, const void *body);
