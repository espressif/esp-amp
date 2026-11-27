/*
 * SPDX-FileCopyrightText: 2024-2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#if IS_MAIN_CORE
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#endif

#include "esp_amp_sys_info.h"
#include "esp_amp_queue.h"
#include "esp_amp_sw_intr.h"

#include "esp_amp_env.h"
#include "esp_amp_system.h"
#include "esp_amp_service.h"

static bool s_system_service_ready = false;

#define SERVICE_QUEUE_LEN 16
#define SERVICE_QUEUE_ITEM_SIZE 128
#define SERVICE_DAEMON_STACK_SIZE 2048
#define SERVICE_DAEMON_PRIORITY 1

typedef struct {
    uint16_t srv_id;
    uint16_t param_len;
    uint8_t param[0];
} srv_pkt_hdr_t;

static esp_amp_queue_t service_queue;

#if IS_MAIN_CORE
static StaticTask_t daemon_task_stg;
static StackType_t daemon_task_stack[SERVICE_DAEMON_STACK_SIZE];
static TaskHandle_t supplicant_daemon = NULL;

#if CONFIG_ESP_AMP_SUBCORE_RELOAD
static bool s_rx_paused;             /* Prevents the next packet borrow. */
static bool s_dispatch_active;       /* Covers packet handling and the panic callback until they return. */
static bool s_panic_handler_started; /* Set before calling the handler, once per subcore boot. */

void esp_amp_system_service_disable_rx(void)
{
    esp_amp_env_enter_critical();
    s_rx_paused = true;
    esp_amp_env_exit_critical();
}

void esp_amp_system_service_enable_rx(void)
{
    esp_amp_env_enter_critical();
    s_panic_handler_started = false;
    s_rx_paused = false;
    esp_amp_env_exit_critical();
}
#endif

void esp_amp_subcore_panic_handler(void);
#if CONFIG_ESP_AMP_ROUTE_SUBCORE_PRINT
void esp_amp_system_service_print(void *param, uint16_t param_len);
#endif

/* Return true after consuming a packet so the supplicant keeps draining the queue. */
static bool dispatch_next_system_request(void)
{
    void *packet = NULL;
    uint16_t packet_len;
    esp_amp_env_enter_critical();
    bool subcore_panicked = esp_amp_subcore_panic();
#if CONFIG_ESP_AMP_SUBCORE_RELOAD
    if (subcore_panicked) {
        if (s_panic_handler_started) {
            esp_amp_env_exit_critical();
            return false;
        }
        s_panic_handler_started = true;
    } else if (s_rx_paused) {
        esp_amp_env_exit_critical();
        return false;
    }
#endif
    if (!subcore_panicked && esp_amp_queue_recv_try(&service_queue, &packet, &packet_len) != ESP_OK) {
        esp_amp_env_exit_critical();
        return false;
    }
#if CONFIG_ESP_AMP_SUBCORE_RELOAD
    s_dispatch_active = true;
#endif
    esp_amp_env_exit_critical();

    if (subcore_panicked) {
        esp_amp_subcore_panic_handler();
#if !CONFIG_ESP_AMP_SUBCORE_RELOAD
        vTaskDelay(portMAX_DELAY);
#endif
    }
#if CONFIG_ESP_AMP_ROUTE_SUBCORE_PRINT
    else {
        srv_pkt_hdr_t *request = packet;
        if (request->srv_id == SYSTEM_SERVICE_ID_PRINT) {
            esp_amp_system_service_print(request->param, request->param_len);
        }
    }
#endif

    esp_amp_env_enter_critical();
    if (packet) {
        esp_amp_queue_free_try(&service_queue, packet);
    }
#if CONFIG_ESP_AMP_SUBCORE_RELOAD
    s_dispatch_active = false;
#endif
    esp_amp_env_exit_critical();
    return !subcore_panicked;
}

static void supplicant_task(void *args)
{
    (void)args;
    for (;;) {
        xTaskNotifyWait(0, 0, NULL, portMAX_DELAY);
        while (dispatch_next_system_request()) {
        }
    }
}

void *esp_amp_system_get_supplicant(void)
{
    return (void *)supplicant_daemon;
}

#else /* IS_MAIN_CORE */

int esp_amp_system_service_create_request(void **buf, uint16_t *max_len)
{
    *buf = NULL;
    *max_len = 0;
    void *__buf;

    esp_amp_env_enter_critical();
    int ret = esp_amp_queue_alloc_try(&service_queue, &__buf, SERVICE_QUEUE_ITEM_SIZE);
    esp_amp_env_exit_critical();
    if (ret != 0) {
        return -1;
    }

    srv_pkt_hdr_t *pkt = (srv_pkt_hdr_t *)__buf;
    pkt->srv_id = 0xffff;
    pkt->param_len = 0;
    *buf = pkt->param;
    *max_len = SERVICE_QUEUE_ITEM_SIZE - sizeof(srv_pkt_hdr_t);
    return 0;
}

int esp_amp_system_service_send_request(uint16_t id, void* param, uint16_t param_len)
{
    srv_pkt_hdr_t *pkt = (srv_pkt_hdr_t *)((uint8_t *)param - offsetof(srv_pkt_hdr_t, param));
    pkt->srv_id = id;
    pkt->param_len = param_len;

    esp_amp_env_enter_critical();
    int ret = esp_amp_queue_send_try(&service_queue, (void *)pkt, SERVICE_QUEUE_ITEM_SIZE);
    esp_amp_env_exit_critical();
    if (ret != 0) {
        return -1;
    }
    return 0;
}
#endif /* IS_MAIN_CORE */

#if IS_MAIN_CORE
static IRAM_ATTR int recv_cb(void *args)
{
    (void)args;
    BaseType_t xHigherPriorityTaskWoken = pdFALSE;

    if (supplicant_daemon != NULL) {
        xTaskNotifyFromISR(supplicant_daemon, 0, eNoAction, &xHigherPriorityTaskWoken);
        portYIELD_FROM_ISR(xHigherPriorityTaskWoken);
    }
    return 0;
}

#if CONFIG_ESP_AMP_SUBCORE_RELOAD
esp_err_t esp_amp_system_service_reset_queue(void)
{
    if (esp_amp_subcore_panic()) {
        /* Stop can close normal dispatch before the panic wake runs. */
        xTaskNotify(supplicant_daemon, 0, eNoAction);
    }
    TickType_t start = xTaskGetTickCount();
    for (;;) {
        esp_amp_env_enter_critical();
        bool busy = s_dispatch_active || (esp_amp_subcore_panic() && !s_panic_handler_started);
        esp_amp_env_exit_critical();
        if (!busy) {
            break;
        }
        if (xTaskGetTickCount() - start >= pdMS_TO_TICKS(500)) {
            return ESP_ERR_TIMEOUT;
        }
        vTaskDelay(1);
    }

    uint16_t size;
    esp_amp_queue_conf_t *conf = esp_amp_sys_info_get(SYS_INFO_RESERVED_ID_SYSTEM, &size, SYS_INFO_CAP_HP);
    if (!conf || size < sizeof(*conf) || conf->queue_size != SERVICE_QUEUE_LEN ||
            conf->max_queue_item_size != SERVICE_QUEUE_ITEM_SIZE) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t ret = esp_amp_queue_reset(&service_queue, conf);
    if (ret != ESP_OK) {
        return ret;
    }
    xTaskNotifyStateClear(supplicant_daemon);
    return ESP_OK;
}
#endif
#else
static int notify_cb(void* args)
{
    esp_amp_sw_intr_trigger(SW_INTR_RESERVED_ID_SYS_SVC);
    return 0;
}
#endif

int esp_amp_system_service_init(void)
{
#if IS_MAIN_CORE
    if (esp_amp_queue_main_init(&service_queue, SERVICE_QUEUE_LEN, SERVICE_QUEUE_ITEM_SIZE,
                                recv_cb, NULL, false, SYS_INFO_RESERVED_ID_SYSTEM) != 0 ||
            esp_amp_queue_intr_enable(&service_queue, SW_INTR_RESERVED_ID_SYS_SVC, NULL) != 0) {
        return -1;
    }

    supplicant_daemon = xTaskCreateStatic(supplicant_task, "amp_supp",
                                          SERVICE_DAEMON_STACK_SIZE,
                                          NULL, SERVICE_DAEMON_PRIORITY,
                                          daemon_task_stack, &daemon_task_stg);
    if (!supplicant_daemon) {
        return -1;
    }
#else
    if (esp_amp_queue_sub_init(&service_queue, notify_cb, NULL, true, SYS_INFO_RESERVED_ID_SYSTEM) != 0) {
        return -1;
    }
#endif

    s_system_service_ready = true;
    return 0;
}

bool esp_amp_system_service_is_ready(void)
{
    return s_system_service_ready;
}
