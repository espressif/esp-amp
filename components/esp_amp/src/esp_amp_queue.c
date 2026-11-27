/*
 * SPDX-FileCopyrightText: 2024-2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "esp_attr.h"

#include "esp_amp_queue_priv.h"
#include "esp_amp_sys_info_priv.h"
#include "esp_amp_sw_intr.h"
#include "esp_amp_platform.h"
#include "esp_amp_env.h"
#include "esp_amp_log.h"
#include "esp_amp_utils_priv.h"
#include "esp_amp_pm.h"

#if CONFIG_ESP_AMP_SUBCORE_RELOAD
void esp_amp_queue_bind_link(esp_amp_queue_t *queue, esp_amp_queue_link_t *link)
{
    if (!queue) {
        return;
    }
    queue->link = link;
}

void esp_amp_queue_link_set_up(esp_amp_queue_link_t *link, bool up)
{
    if (!link) {
        return;
    }
    esp_amp_env_enter_critical();
    link->state = up ? ESP_AMP_QUEUE_LINK_UP : ESP_AMP_QUEUE_LINK_DOWN;
    esp_amp_env_exit_critical();
}
#endif

/* Close and descriptor updates use the same local lock. Unmanaged rings are caller-serialized. */
static inline void queue_lock(esp_amp_queue_t *queue)
{
#if CONFIG_ESP_AMP_SUBCORE_RELOAD
    if (queue->link) {
        esp_amp_env_enter_critical();
    }
#endif
}

static inline bool queue_io_blocked(const esp_amp_queue_t *queue)
{
#if CONFIG_ESP_AMP_SUBCORE_RELOAD
    if (!queue->link) {
        return false;
    }
    const esp_amp_queue_link_state_t state = queue->link->state;
    return state == ESP_AMP_QUEUE_LINK_DOWN || (state == ESP_AMP_QUEUE_LINK_WAITING_FOR_PEER && !queue->master);
#else
    return false;
#endif
}

static inline void queue_unlock(esp_amp_queue_t *queue)
{
#if CONFIG_ESP_AMP_SUBCORE_RELOAD
    if (queue->link) {
        esp_amp_env_exit_critical();
    }
#endif
}

/* The descriptors between used_index and free_index belong to local borrowers.
 * Move the requested buffer to the cursor being retired. In-order returns take one comparison. */
static bool IRAM_ATTR move_borrowed_buffer(esp_amp_queue_t *queue, void *buffer, uint16_t target)
{
    const uint16_t mask = queue->size - 1;
    esp_amp_queue_desc_t *slot = &queue->desc[target & mask];
    if (slot->addr == (uintptr_t)buffer) {
        return true;
    }
    for (uint16_t i = queue->used_index; i != queue->free_index; ++i) {
        esp_amp_queue_desc_t *other = &queue->desc[i & mask];
        if (other->addr == (uintptr_t)buffer) {
            other->addr = slot->addr;
            slot->addr = (uintptr_t)buffer;
            return true;
        }
    }
    return false;
}

esp_err_t IRAM_ATTR esp_amp_queue_release_tx_buffer(esp_amp_queue_t *queue, void *buffer)
{
    if (!queue || !buffer || !queue->master || !queue->desc || !queue->size) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t ret = ESP_ERR_INVALID_STATE;
    queue_lock(queue);
    if (queue->free_index != queue->used_index) {
        uint16_t last = queue->free_index - 1;
        if (move_borrowed_buffer(queue, buffer, last)) {
            if ((queue->free_index & (queue->size - 1)) == 0) {
                queue->free_flip_counter ^= 1;
            }
            queue->free_index = last;
            ret = ESP_OK;
        } else {
            ret = ESP_ERR_INVALID_ARG;
        }
    }
    queue_unlock(queue);
    if (ret == ESP_OK) {
        /* NOTE: pm lock release for `alloc/release` pair */
        ESP_AMP_PM_SKIP_LIGHT_SLEEP_EXIT();
    }
    return ret;
}

int IRAM_ATTR esp_amp_queue_send_try(esp_amp_queue_t *queue, void *data, uint16_t size)
{
    esp_err_t ret = ESP_OK;
    bool published = false;

    queue_lock(queue);
    if (queue_io_blocked(queue)) {
        ret = ESP_AMP_ERR_LINK_DOWN;
        goto exit;
    }
    if (!queue->master) {
        // can only be called on `master-core`
        ret = ESP_ERR_NOT_SUPPORTED;
        goto exit;
    }

    if (queue->used_index == queue->free_index) {
        // send before alloc!
        ret = ESP_ERR_NOT_ALLOWED;
        goto exit;
    }
    if (queue->max_item_size < size) {
        // exceeds max size
        ret = ESP_ERR_NO_MEM;
        goto exit;
    }

    uint16_t q_idx = queue->used_index & (queue->size - 1);
    uint16_t flags = queue->desc[q_idx].flags;
    esp_amp_platform_memory_barrier();
    if (!ESP_AMP_QUEUE_FLAG_IS_USED(queue->used_flip_counter, flags)) {
        // no free buffer slot to use, send fail, this should not happen
        ret = ESP_ERR_NOT_ALLOWED;
        goto exit;
    }

    if (!move_borrowed_buffer(queue, data, queue->used_index)) {
        ret = ESP_ERR_INVALID_ARG;
        goto exit;
    }
    queue->desc[q_idx].addr = (uint32_t)(data);
    queue->desc[q_idx].len = size;
    esp_amp_platform_memory_barrier();
    // make sure the buffer address and size are set before making the slot available to use
    queue->used_index += 1;
    queue->desc[q_idx].flags ^= ESP_AMP_QUEUE_AVAILABLE_MASK(1);
    /*
        Since we confirm that ESP_AMP_QUEUE_FLAG_IS_USED is true, so at this moment, AVAILABLE flag should be different from the flip_counter.
        To set the AVAILABLE flag the same as the flip_counter, we just XOR the corresponding bit with 1, which will make it equal to the flip_counter.
    */
    if (q_idx == queue->size - 1) {
        // update the filp_counter if necessary
        queue->used_flip_counter = !queue->used_flip_counter;
    }
    published = true;

exit:
    queue_unlock(queue);
    if (published) {
        if (queue->notify_fc != NULL) {
            ret = queue->notify_fc(queue->priv_data);
            /* LINK_DOWN means the caller still owns the buffer. Publication already transferred it. */
            if (ret == ESP_AMP_ERR_LINK_DOWN) {
                ret = ESP_FAIL;
            }
        }
        /* NOTE: pm lock release for `alloc/send` pair */
        ESP_AMP_PM_SKIP_LIGHT_SLEEP_EXIT();
    }
    return ret;
}

int IRAM_ATTR esp_amp_queue_recv_try(esp_amp_queue_t *queue, void **buffer, uint16_t *size)
{
    esp_err_t ret = ESP_OK;
    *buffer = NULL;
    *size = 0;

    queue_lock(queue);
    if (queue_io_blocked(queue)) {
        ret = ESP_AMP_ERR_LINK_DOWN;
        goto exit;
    }
    if (queue->master) {
        // can only be called on `remote-core`
        ret = ESP_ERR_NOT_SUPPORTED;
        goto exit;
    }

    uint16_t q_idx = queue->free_index & (queue->size - 1);
    /* vring is on RTC RAM, so no need to protect it from light sleep */
    uint16_t flags = queue->desc[q_idx].flags;
    esp_amp_platform_memory_barrier();

    if (!ESP_AMP_QUEUE_FLAG_IS_AVAILABLE(queue->free_flip_counter, flags)) {
        // no available buffer slot to receive, receive fail
        ret = ESP_ERR_NOT_FOUND;
        goto exit;
    }

    /* NOTE: pm lock acquire for `recv/free` pair */
    ESP_AMP_PM_SKIP_LIGHT_SLEEP_ENTER();

    *buffer = (void *)(queue->desc[q_idx].addr);
    *size = queue->desc[q_idx].len;
    // make sure the buffer address and size are read and saved before returning
    queue->free_index += 1;

    if (q_idx == queue->size - 1) {
        // update the filp_counter if necessary
        queue->free_flip_counter = !queue->free_flip_counter;
    }

exit:
    queue_unlock(queue);
    return ret;
}

int IRAM_ATTR esp_amp_queue_alloc_try(esp_amp_queue_t *queue, void **buffer, uint16_t size)
{
    /* NOTE: pm lock acquire for `alloc/send` pair */
    ESP_AMP_PM_SKIP_LIGHT_SLEEP_ENTER();

    esp_err_t ret = ESP_OK;
    *buffer = NULL;

    queue_lock(queue);
    if (queue_io_blocked(queue)) {
        ret = ESP_AMP_ERR_LINK_DOWN;
        goto exit;
    }
    if (!queue->master) {
        // can only be called on `master-core`
        ret = ESP_ERR_NOT_SUPPORTED;
        goto exit;
    }

    if (queue->max_item_size < size) {
        // exceeds max size
        ret = ESP_ERR_NO_MEM;
        goto exit;
    }

    uint16_t q_idx = queue->free_index & (queue->size - 1);
    uint16_t flags = queue->desc[q_idx].flags;
    esp_amp_platform_memory_barrier();
    if (!ESP_AMP_QUEUE_FLAG_IS_USED(queue->free_flip_counter, flags)) {
        // no available buffer slot to alloc, alloc fail
        ret = ESP_ERR_NOT_FOUND;
        goto exit;
    }

    *buffer = (void *)(queue->desc[q_idx].addr);
    queue->free_index += 1;

    if (q_idx == queue->size - 1) {
        // update the filp_counter if necessary
        queue->free_flip_counter = !queue->free_flip_counter;
    }

exit:
    queue_unlock(queue);
    if (ret != ESP_OK) {
        ESP_AMP_PM_SKIP_LIGHT_SLEEP_EXIT();
    }
    return ret;
}

int IRAM_ATTR esp_amp_queue_free_try(esp_amp_queue_t *queue, void *buffer)
{
    esp_err_t ret = ESP_OK;

    queue_lock(queue); /* Old RX buffers can still be returned after close. */
    if (queue->master) {
        // can only be called on `remote-core`
        ret = ESP_ERR_NOT_SUPPORTED;
        goto exit;
    }

    if (queue->used_index == queue->free_index) {
        // free before receive!
        ret = ESP_ERR_NOT_ALLOWED;
        goto exit;
    }

    uint16_t q_idx = queue->used_index & (queue->size - 1);
    uint16_t flags = queue->desc[q_idx].flags;
    esp_amp_platform_memory_barrier();
    if (!ESP_AMP_QUEUE_FLAG_IS_AVAILABLE(queue->used_flip_counter, flags)) {
        // no available buffer slot to place freed buffer, free fail, this should not happen
        ret = ESP_ERR_NOT_ALLOWED;
        goto exit;
    }

    if (!move_borrowed_buffer(queue, buffer, queue->used_index)) {
        ret = ESP_ERR_INVALID_ARG;
        goto exit;
    }
    queue->desc[q_idx].addr = (uint32_t)(buffer);
    queue->desc[q_idx].len = queue->max_item_size;
    esp_amp_platform_memory_barrier();
    // make sure the buffer address and size are set before making the slot available to use
    queue->used_index += 1;
    queue->desc[q_idx].flags ^= ESP_AMP_QUEUE_USED_MASK(1);
    /*
        Since we confirm that ESP_AMP_QUEUE_FLAG_IS_AVAILABLE is true, so at this moment, USED flag should be different from the flip_counter.
        To set the USED flag the same as the flip_counter, we just XOR the corresponding bit with 1, which will make it equal to the flip_counter.
    */
    if (q_idx == queue->size - 1) {
        // update the filp_counter if necessary
        queue->used_flip_counter = !queue->used_flip_counter;
    }

exit:
    queue_unlock(queue);
    if (ret == ESP_OK) {
        /* NOTE: pm lock release for `recv/free` pair */
        ESP_AMP_PM_SKIP_LIGHT_SLEEP_EXIT();
    }
    return ret;
}

static void reset_descriptors(const esp_amp_queue_conf_t *queue_conf)
{
    uint8_t *buffer = queue_conf->queue_buffer;
    for (uint16_t desc_idx = 0; desc_idx < queue_conf->queue_size; desc_idx++) {
        queue_conf->queue_desc[desc_idx].addr = (uint32_t)buffer;
        queue_conf->queue_desc[desc_idx].flags = 0;
        queue_conf->queue_desc[desc_idx].len = queue_conf->max_queue_item_size;
        buffer += queue_conf->max_queue_item_size;
    }
}

#if IS_MAIN_CORE
void esp_amp_queue_reset_buffer(const esp_amp_queue_conf_t *queue_conf)
{
    ESP_AMP_PM_SKIP_LIGHT_SLEEP_ENTER();
    reset_descriptors(queue_conf);
    ESP_AMP_PM_SKIP_LIGHT_SLEEP_EXIT();
}

#if CONFIG_ESP_AMP_SUBCORE_RELOAD
esp_err_t esp_amp_queue_reset(esp_amp_queue_t *queue, const esp_amp_queue_conf_t *config)
{
    if (!queue || !config || queue->desc != config->queue_desc || queue->size != config->queue_size ||
            queue->max_item_size != config->max_queue_item_size) {
        return ESP_ERR_INVALID_ARG;
    }
    queue_lock(queue);
    esp_err_t ret = ESP_OK;
    if (queue->link && queue->link->state != ESP_AMP_QUEUE_LINK_DOWN) {
        ret = ESP_ERR_INVALID_STATE;
    } else if (queue->free_index != queue->used_index) {
        ret = ESP_ERR_NOT_FINISHED;
    }
    queue_unlock(queue);
    if (ret == ESP_OK) {
        /* The owner serializes lifecycle calls. The closed queue admits no new borrowers. */
        esp_amp_queue_reset_buffer(config);
        queue->free_index = queue->used_index = 0;
        queue->free_flip_counter = queue->used_flip_counter = 1;
    }
    return ret;
}
#endif
#endif

int esp_amp_queue_init_buffer(esp_amp_queue_conf_t *queue_conf, uint16_t queue_len, uint16_t queue_item_size,
                              esp_amp_queue_desc_t *queue_desc, void *queue_buffer)
{
    /* NOTE: pm lock for sys_info allocated `queue_conf` */
    ESP_AMP_PM_SKIP_LIGHT_SLEEP_ENTER();

    queue_conf->queue_size = queue_len;
    queue_conf->max_queue_item_size = queue_item_size;
    queue_conf->queue_desc = queue_desc;
    queue_conf->queue_buffer = queue_buffer;
    reset_descriptors(queue_conf);

    /* NOTE: pm lock for sys_info allocated `queue_conf` */
    ESP_AMP_PM_SKIP_LIGHT_SLEEP_EXIT();
    return ESP_OK;
}

int esp_amp_queue_create(esp_amp_queue_t *queue, esp_amp_queue_conf_t *queue_conf, esp_amp_queue_cb_t cb_func,
                         void *priv_data, bool is_master)
{
    /* NOTE: pm lock for sys_info allocated `queue_conf` */
    ESP_AMP_PM_SKIP_LIGHT_SLEEP_ENTER();

#if CONFIG_ESP_AMP_SUBCORE_RELOAD
    queue->link = NULL;
#endif
    queue->size = queue_conf->queue_size;
    queue->desc = queue_conf->queue_desc;
    queue->free_flip_counter = 1;
    queue->used_flip_counter = 1;
    queue->free_index = 0;
    queue->used_index = 0;
    queue->max_item_size = queue_conf->max_queue_item_size;
    if (is_master) {
        /* master can only send message */
        queue->notify_fc = cb_func;
        queue->callback_fc = NULL;
    } else {
        /* remote can only receive message */
        queue->notify_fc = NULL;
        queue->callback_fc = cb_func;
    }

    queue->priv_data = priv_data;
    queue->master = is_master;

    /* NOTE: pm lock for sys_info allocated `queue_conf` */
    ESP_AMP_PM_SKIP_LIGHT_SLEEP_EXIT();
    return ESP_OK;
}

#if IS_MAIN_CORE
static bool queue_descriptors_in_rtc(bool main_tx)
{
#if CONFIG_ESP_AMP_SYSTEM_AUTO_LIGHT_SLEEP_SUPPORT_ENABLE
    return main_tx;
#else
    return false;
#endif
}

/* Account for one ring entry in the pool budget before claiming any IDs. */
static esp_err_t check_ring_space(uint16_t id, esp_amp_sys_info_cap_t cap, uint16_t size, size_t *needed)
{
    size_t available;
    esp_err_t ret = esp_amp_sys_info_check_id(id, cap, &available);
    *needed += esp_amp_sys_info_entry_size(size);
    if (ret == ESP_OK && *needed > available) {
        ret = ESP_ERR_NO_MEM;
    }
    return ret;
}

esp_err_t esp_amp_queue_alloc_storage(esp_amp_queue_storage_request_t *rings, size_t count, uint16_t len, uint16_t item_size)
{
    uint16_t slots = get_power_len(len);
    uint16_t bytes = get_aligned_size(item_size);
    if (!slots || !bytes || !count || count > 2) {
        return ESP_ERR_INVALID_SIZE;
    }
    if (count == 2 && rings[0].id == rings[1].id) {
        return ESP_ERR_INVALID_ARG;
    }
    size_t descriptors = sizeof(esp_amp_queue_desc_t) * slots;
    size_t payload = (size_t)slots * bytes;
    uint16_t hp_size[2];
    esp_amp_queue_desc_t *rtc_desc[2] = {};
    for (size_t i = 0; i < count; ++i) {
        if ((unsigned)rings[i].id > UINT16_MAX) {
            return ESP_ERR_INVALID_ARG;
        }
        size_t hp = sizeof(esp_amp_queue_conf_t) + payload + rings[i].trailer_size;
        if (!queue_descriptors_in_rtc(rings[i].main_tx)) {
            hp += descriptors;
        }
        if (hp > UINT16_MAX || descriptors > UINT16_MAX) {
            return ESP_ERR_INVALID_SIZE;
        }
        hp_size[i] = hp;
    }

    /* All maincore SysInfo writers share this lock. Once both budgets fit, each single allocation is guaranteed to succeed. */
    size_t hp_needed = 0, rtc_needed = 0;
    esp_amp_env_enter_critical();
    for (size_t i = 0; i < count; ++i) {
        esp_amp_sys_info_cap_t cap = SYS_INFO_CAP_HP;
        uint16_t size = hp_size[i];
        esp_err_t ret = check_ring_space(rings[i].id, cap, size, &hp_needed);
        if (ret == ESP_OK && queue_descriptors_in_rtc(rings[i].main_tx)) {
            cap = SYS_INFO_CAP_RTC;
            size = descriptors;
            ret = check_ring_space(rings[i].id, cap, size, &rtc_needed);
        }
        if (ret != ESP_OK) {
            esp_amp_env_exit_critical();
            ESP_AMP_LOGE("queue", "Cannot reserve ID 0x%x (%s pool, size %u): %s", (unsigned)rings[i].id,
                         cap == SYS_INFO_CAP_HP ? "HP" : "RTC", size, esp_err_to_name(ret));
            return ret;
        }
    }
    for (size_t i = 0; i < count; ++i) {
        rings[i].config = esp_amp_sys_info_alloc(rings[i].id, hp_size[i], SYS_INFO_CAP_HP);
        if (queue_descriptors_in_rtc(rings[i].main_tx)) {
            rtc_desc[i] = esp_amp_sys_info_alloc(rings[i].id, descriptors, SYS_INFO_CAP_RTC);
        }
    }
    esp_amp_env_exit_critical();

    for (size_t i = 0; i < count; ++i) {
        esp_amp_queue_conf_t *cfg = rings[i].config;
        uint8_t *data = (void *)(cfg + 1);
        esp_amp_queue_desc_t *desc = rtc_desc[i];
        if (!desc) {
            desc = (void *)data;
            data += descriptors;
        }
        esp_amp_queue_init_buffer(cfg, slots, bytes, desc, data);
    }
    return ESP_OK;
}

int esp_amp_queue_main_init(esp_amp_queue_t *queue, uint16_t queue_len, uint16_t queue_item_size,
                            esp_amp_queue_cb_t cb_func, void *priv_data, bool is_master,
                            esp_amp_sys_info_id_t sysinfo_id)
{
    esp_amp_queue_storage_request_t ring = {.id = sysinfo_id, .main_tx = is_master};
    esp_err_t ret = esp_amp_queue_alloc_storage(&ring, 1, queue_len, queue_item_size);
    if (ret != ESP_OK) {
        /* Preserve the standalone initializer's existing allocation error contract. */
        return ret == ESP_ERR_INVALID_SIZE ? ESP_ERR_INVALID_ARG : ESP_ERR_NO_MEM;
    }
    return esp_amp_queue_create(queue, ring.config, cb_func, priv_data, is_master);
}
#else  /* !IS_MAIN_CORE */
int esp_amp_queue_sub_init(esp_amp_queue_t *queue, esp_amp_queue_cb_t cb_func, void *priv_data, bool is_master,
                           esp_amp_sys_info_id_t sysinfo_id)
{
    uint16_t queue_shm_size;
    uint8_t *vq_buffer = esp_amp_sys_info_get(sysinfo_id, &queue_shm_size, SYS_INFO_CAP_HP);

    if (vq_buffer == NULL) {
        return ESP_ERR_NOT_FOUND;
    }

    esp_amp_queue_conf_t *vq_config = (esp_amp_queue_conf_t *)(vq_buffer);

    esp_amp_queue_create(queue, vq_config, cb_func, priv_data, is_master);

    return ESP_OK;
}
#endif /* IS_MAIN_CORE */

esp_err_t esp_amp_queue_intr_enable(esp_amp_queue_t *queue, esp_amp_sw_intr_id_t sw_intr_id, esp_amp_sw_intr_handle_t *out_handle)
{
    /* NOTE: pm lock for `esp_amp_rpmsg_intr_enable` */
    ESP_AMP_PM_SKIP_LIGHT_SLEEP_ENTER();

    esp_err_t ret = ESP_OK;

    if (out_handle) {
        *out_handle = NULL;
    }
    if (!queue) {
        ret = ESP_ERR_INVALID_ARG;
        goto exit;
    }
    if (queue->master) {
        /* should only be called on `remote-core` */
        ret = ESP_ERR_NOT_SUPPORTED;
        goto exit;
    }

    ret = esp_amp_sw_intr_add_handler(sw_intr_id, queue->callback_fc, queue->priv_data, out_handle);
    if (ret == ESP_ERR_NO_MEM) {
        ret = ESP_ERR_NOT_FINISHED;
    }

exit:
    /* NOTE: pm lock for `esp_amp_rpmsg_intr_enable` */
    ESP_AMP_PM_SKIP_LIGHT_SLEEP_EXIT();
    return ret;
}
