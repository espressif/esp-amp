/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */

#include <string.h>
#include "esp_amp_rpc_packet.h"

int esp_amp_rpc_prepare_packet(esp_amp_rpmsg_dev_t *dev, const esp_amp_rpc_pkt_t *header, const void *body,
                               esp_amp_rpc_pkt_t **out_packet)
{
    uint32_t size = sizeof(*header) + header->msg_len;
    void *payload;
    int ret = esp_amp_rpmsg_alloc_tx_buffer(dev, size, &payload);
    if (ret != ESP_OK) {
        *out_packet = NULL;
        return ret;
    }

    esp_amp_rpc_pkt_t *packet = payload;
    *packet = *header;
    if (header->msg_len) {
        memcpy(packet->msg_data, body, header->msg_len);
    }
    *out_packet = packet;
    return ESP_OK;
}

int esp_amp_rpc_publish_packet(esp_amp_rpmsg_dev_t *dev, esp_amp_rpmsg_ept_t *ept, uint16_t dst,
                               esp_amp_rpc_pkt_t *packet, uint32_t size)
{
    int ret = esp_amp_rpmsg_send_nocopy(dev, ept, dst, packet, size);
    if (ret == ESP_AMP_ERR_LINK_DOWN) {
        /* The queue rejected publication. RPC still owns the TX buffer. */
        esp_amp_rpmsg_release_tx_buffer(dev, packet);
    }
    /* Reserve NOT_FOUND for allocation failure. A failed notification comes after publication. */
    return ret == ESP_ERR_NOT_FOUND ? ESP_FAIL : ret;
}

int esp_amp_rpc_send_packet(esp_amp_rpmsg_dev_t *dev, esp_amp_rpmsg_ept_t *ept, uint16_t dst,
                            const esp_amp_rpc_pkt_t *header, const void *body)
{
    esp_amp_rpc_pkt_t *packet;
    int ret = esp_amp_rpc_prepare_packet(dev, header, body, &packet);
    if (ret != ESP_OK) {
        return ret;
    }
    return esp_amp_rpc_publish_packet(dev, ept, dst, packet, sizeof(*header) + header->msg_len);
}
