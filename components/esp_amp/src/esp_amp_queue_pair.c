/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "esp_amp_queue_pair_priv.h"
#include "esp_amp_queue_priv.h"
#include "esp_amp_sw_intr_priv.h"
#include "esp_amp_utils_priv.h"
#include "esp_amp_platform.h"
#include "esp_amp_env.h"
#include "esp_amp_pm.h"
#if IS_MAIN_CORE && CONFIG_ESP_AMP_SUBCORE_RELOAD
#include "esp_amp_system_priv.h"
#endif

#define QUEUE_RELEASED (UINT32_C(1) << 31)

/* Stored after the main-to-sub payloads. Both firmware profiles use the same layout. */
struct queue_epoch {
    esp_amp_queue_conf_t *sub_to_main;
    uint32_t boot_id;
    uint32_t peer_state;
};

static struct queue_epoch *pair_epoch(const esp_amp_queue_conf_t *main_to_sub)
{
    return (void *)(main_to_sub->queue_buffer + (size_t)main_to_sub->queue_size * main_to_sub->max_queue_item_size);
}

#if IS_MAIN_CORE
static esp_err_t alloc_rings(esp_amp_sys_info_id_t main_id, esp_amp_sys_info_id_t sub_id, uint16_t len, uint16_t item_size,
                             esp_amp_queue_conf_t **main_to_sub, esp_amp_queue_conf_t **sub_to_main)
{
    esp_amp_queue_storage_request_t rings[] = {
        {.id = main_id, .main_tx = true, .trailer_size = sizeof(struct queue_epoch)},
        {.id = sub_id},
    };
    esp_err_t ret = esp_amp_queue_alloc_storage(rings, 2, len, item_size);
    if (ret == ESP_OK) {
        *main_to_sub = rings[0].config;
        *sub_to_main = rings[1].config;
        *pair_epoch(*main_to_sub) = (struct queue_epoch) {
            .sub_to_main = *sub_to_main
        };
    }
    return ret;
}
#else
static esp_err_t lookup_rings(esp_amp_sys_info_id_t main_id, esp_amp_sys_info_id_t sub_id,
                              esp_amp_queue_conf_t **main_to_sub, esp_amp_queue_conf_t **sub_to_main)
{
    if (main_id == sub_id || (unsigned)main_id > UINT16_MAX || (unsigned)sub_id > UINT16_MAX) {
        return ESP_ERR_INVALID_ARG;
    }
    uint16_t main_bytes, sub_bytes;
    esp_amp_queue_conf_t *tx = esp_amp_sys_info_get(main_id, &main_bytes, SYS_INFO_CAP_HP);
    esp_amp_queue_conf_t *rx = esp_amp_sys_info_get(sub_id, &sub_bytes, SYS_INFO_CAP_HP);
    if (!tx || !rx) {
        return ESP_ERR_NOT_FOUND;
    }
    if (main_bytes < sizeof(*tx) + sizeof(struct queue_epoch) || sub_bytes < sizeof(*rx) || main_bytes % _Alignof(struct queue_epoch)) {
        return ESP_ERR_INVALID_STATE;
    }
    struct queue_epoch *epoch = (void *)((uint8_t *)tx + main_bytes - sizeof(*epoch));
    if (epoch != pair_epoch(tx) || epoch->sub_to_main != rx) {
        return ESP_ERR_INVALID_STATE;
    }
    *main_to_sub = tx;
    *sub_to_main = rx;
    return ESP_OK;
}

static void acknowledge_peer(esp_amp_queue_conf_t *main_to_sub, esp_amp_sw_intr_id_t intr_id)
{
    struct queue_epoch *epoch = pair_epoch(main_to_sub);
    uint32_t generation = __atomic_load_n(&epoch->boot_id, __ATOMIC_ACQUIRE);
    if (generation) {
        __atomic_store_n(&epoch->peer_state, generation, __ATOMIC_RELEASE);
        esp_amp_sw_intr_trigger(intr_id);
    }
}
#endif

/* The one-shot and reloadable TX queues both carry the interrupt ID as their notification argument. */
static int IRAM_ATTR notify_peer(void *arg)
{
    esp_amp_sw_intr_trigger((esp_amp_sw_intr_id_t)(uintptr_t)arg);
    return 0;
}

static int IRAM_ATTR dispatch_rx(void *arg)
{
    esp_amp_queue_t *rx = arg;
    return rx->callback_fc ? rx->callback_fc(rx->priv_data) : 0;
}

#if CONFIG_ESP_AMP_SUBCORE_RELOAD
static int IRAM_ATTR queue_pair_interrupt(void *arg)
{
    esp_amp_queue_pair_t *pair = arg;
    int yield = 0;
#if IS_MAIN_CORE
    if (pair->link.state == ESP_AMP_QUEUE_LINK_WAITING_FOR_PEER) {
        struct queue_epoch *epoch = pair_epoch(pair->main_to_sub);
        if (__atomic_load_n(&epoch->peer_state, __ATOMIC_ACQUIRE) == pair->generation) {
            pair->link.state = ESP_AMP_QUEUE_LINK_UP;
            if (pair->config.on_ready) {
                yield = pair->config.on_ready(pair->config.ready_arg);
            }
        }
    }
#endif
    if (pair->link.state == ESP_AMP_QUEUE_LINK_UP && pair->rx.callback_fc) {
        yield |= pair->rx.callback_fc(pair->rx.priv_data);
    }
    return yield;
}

static void init_local_queues(esp_amp_queue_pair_t *pair, esp_amp_queue_conf_t *tx, esp_amp_queue_conf_t *rx)
{
    esp_amp_queue_create(&pair->tx, tx, pair->config.notify ? notify_peer : NULL, (void *)(uintptr_t)pair->config.intr_id, true);
    esp_amp_queue_create(&pair->rx, rx, NULL, NULL, false);
    esp_amp_queue_bind_link(&pair->tx, &pair->link);
    esp_amp_queue_bind_link(&pair->rx, &pair->link);
    pair->initialized = true;
}

#if IS_MAIN_CORE
static esp_err_t init_reloadable_pair(esp_amp_queue_pair_t *pair, const esp_amp_queue_pair_config_t *config)
{
    bool released = false;
    if (pair->generation) {
        struct queue_epoch *old = pair_epoch(pair->main_to_sub);
        released = __atomic_load_n(&old->peer_state, __ATOMIC_ACQUIRE) == (pair->generation | QUEUE_RELEASED);
    }
    if (!released && esp_amp_subcore_check_stopped() != ESP_OK) {
        return ESP_ERR_INVALID_STATE;
    }
    if (pair->main_to_sub && (pair->config.main_to_sub_id != config->main_to_sub_id ||
                              pair->config.sub_to_main_id != config->sub_to_main_id ||
                              pair->main_to_sub->queue_size != get_power_len(config->queue_len) ||
                              pair->main_to_sub->max_queue_item_size != get_aligned_size(config->item_size))) {
        return ESP_ERR_INVALID_ARG;
    }
    /* A pending interrupt sees a closed link until the generation is published. */
    if (esp_amp_sw_intr_add_handler(config->intr_id, queue_pair_interrupt, pair, &pair->intr_handle) != ESP_OK) {
        return ESP_ERR_NO_MEM;
    }
    if (!pair->main_to_sub) {
        esp_err_t ret = alloc_rings(config->main_to_sub_id, config->sub_to_main_id, config->queue_len,
                                    config->item_size, &pair->main_to_sub, &pair->sub_to_main);
        if (ret != ESP_OK) {
            esp_amp_sw_intr_delete_handler(pair->intr_handle);
            pair->intr_handle = NULL;
            return ret;
        }
    } else {
        esp_amp_queue_reset_buffer(pair->main_to_sub);
        esp_amp_queue_reset_buffer(pair->sub_to_main);
    }
    pair->config = *config;
    esp_amp_env_enter_critical();
    init_local_queues(pair, pair->main_to_sub, pair->sub_to_main);
    pair->generation++;
    if (pair->generation == QUEUE_RELEASED) {
        pair->generation = 1;
    }
    struct queue_epoch *epoch = pair_epoch(pair->main_to_sub);
    if (!released) {
        __atomic_store_n(&epoch->peer_state, 0, __ATOMIC_RELAXED);
    }
    __atomic_store_n(&epoch->boot_id, pair->generation, __ATOMIC_RELEASE);
    pair->link.state = ESP_AMP_QUEUE_LINK_WAITING_FOR_PEER;
    esp_amp_env_exit_critical();
    return ESP_OK;
}
#else
static esp_err_t init_reloadable_pair(esp_amp_queue_pair_t *pair, const esp_amp_queue_pair_config_t *config)
{
    esp_amp_queue_conf_t *main_to_sub, *sub_to_main;
    esp_err_t ret = lookup_rings(config->main_to_sub_id, config->sub_to_main_id, &main_to_sub, &sub_to_main);
    if (ret != ESP_OK) {
        return ret;
    }
    struct queue_epoch *epoch = pair_epoch(main_to_sub);
    uint32_t generation = __atomic_load_n(&epoch->boot_id, __ATOMIC_ACQUIRE);
    if (!generation || (__atomic_load_n(&epoch->peer_state, __ATOMIC_ACQUIRE) & ~QUEUE_RELEASED) == generation) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_amp_env_enter_critical();
    if (esp_amp_sw_intr_add_handler(config->intr_id, queue_pair_interrupt, pair, &pair->intr_handle) != ESP_OK) {
        esp_amp_env_exit_critical();
        return ESP_ERR_NO_MEM;
    }
    pair->config = *config;
    pair->main_to_sub = main_to_sub;
    pair->sub_to_main = sub_to_main;
    pair->generation = generation;
    init_local_queues(pair, sub_to_main, main_to_sub);
    pair->link.state = ESP_AMP_QUEUE_LINK_UP;
    __atomic_store_n(&epoch->peer_state, generation, __ATOMIC_RELEASE);
    esp_amp_sw_intr_trigger(config->intr_id);
    esp_amp_env_exit_critical();
    return ESP_OK;
}
#endif

#endif /* CONFIG_ESP_AMP_SUBCORE_RELOAD */

esp_err_t esp_amp_queue_pair_init(esp_amp_queue_pair_t *pair, const esp_amp_queue_pair_config_t *config)
{
    if (!pair || !config || (unsigned)config->intr_id > SW_INTR_ID_MAX) {
        return ESP_ERR_INVALID_ARG;
    }
    if (esp_amp_env_in_isr()) {
        return ESP_ERR_INVALID_STATE;
    }
#if CONFIG_ESP_AMP_SUBCORE_RELOAD
    if (pair->initialized) {
        return ESP_ERR_INVALID_STATE;
    }
    if (config->reloadable) {
        return init_reloadable_pair(pair, config);
    }
#endif
    if (pair->tx.desc) {
        return ESP_ERR_INVALID_STATE;
    }

    esp_amp_queue_conf_t *tx, *rx;
    ESP_AMP_PM_SKIP_LIGHT_SLEEP_ENTER();
#if IS_MAIN_CORE
    esp_err_t ret = alloc_rings(config->main_to_sub_id, config->sub_to_main_id, config->queue_len, config->item_size, &tx, &rx);
#else
    esp_err_t ret = lookup_rings(config->main_to_sub_id, config->sub_to_main_id, &rx, &tx);
#endif
    if (ret == ESP_OK) {
        esp_amp_queue_create(&pair->tx, tx, config->notify ? notify_peer : NULL, (void *)(uintptr_t)config->intr_id, true);
        esp_amp_queue_create(&pair->rx, rx, NULL, NULL, false);
#if CONFIG_ESP_AMP_SUBCORE_RELOAD
        pair->initialized = true;
#endif
#if !IS_MAIN_CORE
        acknowledge_peer(rx, config->intr_id);
#endif
    }
    ESP_AMP_PM_SKIP_LIGHT_SLEEP_EXIT();
    return ret;
}

esp_err_t esp_amp_queue_pair_bind_rx(esp_amp_queue_pair_t *pair, void *owner, esp_amp_queue_cb_t rx_callback)
{
    if (!pair || !owner) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!pair->rx.desc || esp_amp_env_in_isr() || (pair->rx.priv_data && pair->rx.priv_data != owner)) {
        return ESP_ERR_INVALID_STATE;
    }
    ESP_AMP_PM_SKIP_LIGHT_SLEEP_ENTER();
    esp_err_t ret = ESP_OK;
    esp_amp_env_enter_critical();
#if CONFIG_ESP_AMP_SUBCORE_RELOAD
    if (pair->rx.link) {
        if (!pair->initialized) {
            ret = ESP_ERR_INVALID_STATE;
            goto exit;
        }
        if (rx_callback && pair->link.state == ESP_AMP_QUEUE_LINK_UP) {
            esp_amp_sw_intr_trigger_local(pair->config.intr_id);
        }
    } else
#endif
    {
        esp_amp_sw_intr_id_t id = (esp_amp_sw_intr_id_t)(uintptr_t)pair->tx.priv_data;
        if (rx_callback && !pair->rx.callback_fc) {
            if (esp_amp_sw_intr_add_handler(id, dispatch_rx, &pair->rx, &pair->intr_handle) != ESP_OK) {
                ret = ESP_ERR_NO_MEM;
                goto exit;
            }
            /* A peer kick may have been consumed while this receiver was unbound. */
            uint16_t slot = pair->rx.free_index & (pair->rx.size - 1);
            uint16_t flags = pair->rx.desc[slot].flags;
            esp_amp_platform_memory_barrier();
            if (ESP_AMP_QUEUE_FLAG_IS_AVAILABLE(pair->rx.free_flip_counter, flags)) {
                esp_amp_sw_intr_trigger_local(id);
            }
        } else if (!rx_callback && pair->rx.callback_fc) {
            esp_amp_sw_intr_delete_handler(pair->intr_handle);
            pair->intr_handle = NULL;
        }
    }
    pair->rx.priv_data = owner;
    pair->rx.callback_fc = rx_callback;
exit:
    esp_amp_env_exit_critical();
    ESP_AMP_PM_SKIP_LIGHT_SLEEP_EXIT();
    return ret;
}

esp_err_t esp_amp_queue_pair_unbind_rx(esp_amp_queue_pair_t *pair, void *owner)
{
    if (!pair || !owner) {
        return ESP_ERR_INVALID_ARG;
    }
    if (pair->rx.priv_data != owner) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t ret = esp_amp_queue_pair_bind_rx(pair, owner, NULL);
    if (ret == ESP_OK) {
        pair->rx.priv_data = NULL;
    }
    return ret;
}

#if CONFIG_ESP_AMP_SUBCORE_RELOAD

void esp_amp_queue_pair_close(esp_amp_queue_pair_t *pair)
{
    if (!pair || !pair->rx.link) {
        return;
    }
    esp_amp_queue_link_set_up(&pair->link, false);
}

esp_err_t esp_amp_queue_pair_deinit(esp_amp_queue_pair_t *pair)
{
    if (!pair) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!pair->initialized || !pair->rx.link || pair->link.state != ESP_AMP_QUEUE_LINK_DOWN || esp_amp_env_in_isr()) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_amp_env_enter_critical();
    bool borrowed = esp_amp_queue_pair_has_borrows(pair);
    esp_amp_env_exit_critical();
    if (borrowed) {
        return ESP_ERR_NOT_FINISHED;
    }
    if (pair->rx.priv_data) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_amp_sw_intr_delete_handler(pair->intr_handle);
    pair->intr_handle = NULL;
    pair->initialized = false;
#if !IS_MAIN_CORE
    struct queue_epoch *epoch = pair_epoch(pair->main_to_sub);
    __atomic_store_n(&epoch->peer_state, pair->generation | QUEUE_RELEASED, __ATOMIC_RELEASE);
#endif
    return ESP_OK;
}
#endif
