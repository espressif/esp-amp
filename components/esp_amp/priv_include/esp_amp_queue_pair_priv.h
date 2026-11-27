/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include "esp_amp_queue.h"

/* Read under the local AMP critical section. Both cursor differences count unpublished or unreturned buffers. */
static inline bool esp_amp_queue_pair_has_borrows(const esp_amp_queue_pair_t *pair)
{
    return pair->tx.free_index != pair->tx.used_index || pair->rx.free_index != pair->rx.used_index;
}
