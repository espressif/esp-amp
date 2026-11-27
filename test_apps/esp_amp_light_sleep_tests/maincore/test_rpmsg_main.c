/*
 * SPDX-FileCopyrightText: 2025-2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"

#include "esp_amp.h"
#include "esp_pm.h"
#include "esp_log.h"

#include "unity.h"
#include "unity_test_runner.h"

static int enter_light_sleep_cnt = 0;

static esp_err_t enter_light_sleep_cb(int64_t sleep_time_us, void *arg)
{
    enter_light_sleep_cnt++;
    ESP_EARLY_LOGW("", "Entering light sleep mode, expected sleep time: %lld", sleep_time_us);
    return ESP_OK;
}

static esp_err_t exit_light_sleep_cb(int64_t sleep_time_us, void *arg)
{
    ESP_EARLY_LOGW("", "Woken up from light sleep mode, actual sleep time: %lld", sleep_time_us);
    return ESP_OK;
}

extern const uint8_t subcore_rpmsg_bin_start[] asm("_binary_subcore_test_rpmsg_bin_start");
extern const uint8_t subcore_rpmsg_bin_end[] asm("_binary_subcore_test_rpmsg_bin_end");

#define MAGIC_TAG 0x12345678
#define FROM_MAIN 1
#define FROM_SUB 2

typedef struct {
    int magic;
    int from;
    int idx;
} simple_msg_t;

typedef struct {
    esp_amp_rpmsg_dev_t *rpmsg_dev;
    QueueHandle_t q_rx;
    SemaphoreHandle_t done;
} rx_ctx_t;

static int IRAM_ATTR ept_rx_isr(void *msg_data, uint16_t data_len, uint16_t src_addr, void *rx_cb_data)
{
    (void)data_len;
    (void)src_addr;

    rx_ctx_t *ctx = (rx_ctx_t *)rx_cb_data;
    BaseType_t hpw = pdFALSE;
    if (xQueueSendFromISR(ctx->q_rx, &msg_data, &hpw) != pdTRUE) {
        esp_amp_rpmsg_release_rx_buffer(ctx->rpmsg_dev, msg_data);
    }
    portYIELD_FROM_ISR(hpw);
    return 0;
}

static void rx_task(void *arg)
{
    rx_ctx_t *ctx = (rx_ctx_t *)arg;
    int expected_idx = 0;

    for (int i = 0; i < 4; i++) {
        void *ptr = NULL;
        TEST_ASSERT_EQUAL(pdTRUE, xQueueReceive(ctx->q_rx, &ptr, portMAX_DELAY));
        simple_msg_t *m = (simple_msg_t *)ptr;

        /* simple validation */
        TEST_ASSERT_EQUAL(sizeof(simple_msg_t), sizeof(*m));
        TEST_ASSERT_EQUAL(MAGIC_TAG, m->magic);
        TEST_ASSERT_EQUAL(FROM_SUB, m->from);
        TEST_ASSERT_EQUAL(expected_idx, m->idx);
        expected_idx++;

        printf("%d: maincore recieved message<magic=%x from=%d idx=%d> from subcore\n", i, m->magic, m->from, m->idx);
        TEST_ASSERT_EQUAL(0, esp_amp_rpmsg_release_rx_buffer(ctx->rpmsg_dev, m));
    }

    xSemaphoreGive(ctx->done);
    vTaskDelete(NULL);
}

TEST_CASE("RPMsg retries both IDs after RTC descriptors do not fit", "[esp_amp]")
{
    const esp_amp_sys_info_id_t main_to_sub = 0x680, sub_to_main = 0x681;
    esp_amp_rpmsg_dev_t dev = {0};
    esp_amp_queue_pair_t pair = {0};
    TEST_ESP_OK(esp_amp_init());

    /* Even an empty RTC pool cannot hold this many descriptors. Both payloads fit in HP RAM. */
    const uint16_t slots = CONFIG_ESP_AMP_RTC_SHARED_MEM_SIZE / sizeof(esp_amp_queue_desc_t) + 1;
    esp_amp_queue_pair_config_t config = {
        .main_to_sub_id = main_to_sub, .sub_to_main_id = sub_to_main, .intr_id = SW_INTR_RESERVED_ID_RPMSG,
        .queue_len = slots, .item_size = 16,
    };
    TEST_ASSERT_EQUAL_INT(ESP_ERR_NO_MEM, esp_amp_queue_pair_init(&pair, &config));
    TEST_ASSERT_NULL(esp_amp_sys_info_get(main_to_sub, NULL, SYS_INFO_CAP_HP));
    TEST_ASSERT_NULL(esp_amp_sys_info_get(sub_to_main, NULL, SYS_INFO_CAP_HP));
    TEST_ASSERT_NULL(esp_amp_sys_info_get(main_to_sub, NULL, SYS_INFO_CAP_RTC));

    config.queue_len = 2;
    TEST_ESP_OK(esp_amp_queue_pair_init(&pair, &config));
    TEST_ESP_OK(esp_amp_rpmsg_init(&dev, &pair));
    TEST_ASSERT_EQUAL_PTR(pair.tx.desc, esp_amp_sys_info_get(main_to_sub, NULL, SYS_INFO_CAP_RTC));
    TEST_ASSERT_NOT_NULL(esp_amp_sys_info_get(main_to_sub, NULL, SYS_INFO_CAP_HP));
    TEST_ASSERT_NOT_NULL(esp_amp_sys_info_get(sub_to_main, NULL, SYS_INFO_CAP_HP));
}

TEST_CASE("RPMsg delivers a pre-queued packet on RX bind via local SWI under auto light sleep", "[esp_amp]")
{
    esp_amp_rpmsg_dev_t dev = {0};
    esp_amp_rpmsg_ept_t ept0 = {0};

    enter_light_sleep_cnt = 0;
    TEST_ESP_OK(esp_amp_init());
    TEST_ASSERT_EQUAL_INT(0, esp_amp_rpmsg_main_init(&dev, 4, 32, false));

    /* Match the heap layout of the other light-sleep cases without starting the subcore (no peer kick). */
    size_t image_size = (uintptr_t)subcore_rpmsg_bin_end - (uintptr_t)subcore_rpmsg_bin_start;
    TEST_ESP_OK(esp_amp_load_subcore_image_from_buffer(subcore_rpmsg_bin_start, image_size));

    esp_pm_sleep_cbs_register_config_t pm_callbacks = {
        .enter_cb = enter_light_sleep_cb,
        .exit_cb = exit_light_sleep_cb,
        .enter_cb_prior = 5,
        .exit_cb_prior = 5,
    };
    ESP_ERROR_CHECK(esp_pm_light_sleep_register_cbs(&pm_callbacks));
    esp_pm_config_t pm_config = {
        .max_freq_mhz = CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ,
#if CONFIG_IDF_TARGET_ESP32C5
        .min_freq_mhz = 48,
#else
        .min_freq_mhz = CONFIG_XTAL_FREQ,
#endif
        .light_sleep_enable = true,
    };
    ESP_ERROR_CHECK(esp_pm_configure(&pm_config));

    /* Enqueue one inbound packet directly without a peer interrupt before binding local RX. */
    esp_amp_queue_conf_t *sub_to_main_conf = esp_amp_sys_info_get(SYS_INFO_RESERVED_ID_RPMSG_SUB_TO_MAIN, NULL, SYS_INFO_CAP_HP);
    TEST_ASSERT_NOT_NULL(sub_to_main_conf);
    esp_amp_queue_t peer_tx = {0};
    TEST_ESP_OK(esp_amp_queue_create(&peer_tx, sub_to_main_conf, NULL, NULL, true));
    void *buf = NULL;
    const uint16_t pkt_size = sizeof(esp_amp_rpmsg_head_t) + sizeof(simple_msg_t);
    TEST_ESP_OK(esp_amp_queue_alloc_try(&peer_tx, &buf, pkt_size));
    esp_amp_rpmsg_t *rpmsg = buf;
    rpmsg->msg_head = (esp_amp_rpmsg_head_t) {
        .src_addr = 0, .dst_addr = 0, .data_len = sizeof(simple_msg_t),
    };
    simple_msg_t payload = {.magic = MAGIC_TAG, .from = FROM_SUB, .idx = 77};
    memcpy(rpmsg->msg_data, &payload, sizeof(payload));
    TEST_ESP_OK(esp_amp_queue_send_try(&peer_tx, buf, pkt_size));

    QueueHandle_t q_rx = xQueueCreate(2, sizeof(void *));
    TEST_ASSERT_NOT_NULL(q_rx);
    rx_ctx_t rx_ctx = {.rpmsg_dev = &dev, .q_rx = q_rx, .done = NULL};
    TEST_ASSERT_EQUAL_PTR(&ept0, esp_amp_rpmsg_create_endpoint(&dev, 0, ept_rx_isr, &rx_ctx, &ept0));

    /* Engage auto light sleep before binding RX, then verify local SWI delivers the queued frame. */
    vTaskDelay(pdMS_TO_TICKS(100));
    int sleeps_before = enter_light_sleep_cnt;
    TEST_ASSERT_GREATER_THAN(0, sleeps_before);

    TEST_ESP_OK(esp_amp_rpmsg_intr_enable(&dev));

    void *ptr = NULL;
    TEST_ASSERT_EQUAL(pdTRUE, xQueueReceive(q_rx, &ptr, pdMS_TO_TICKS(1000)));
    simple_msg_t *m = (simple_msg_t *)ptr;
    TEST_ASSERT_EQUAL(MAGIC_TAG, m->magic);
    TEST_ASSERT_EQUAL(FROM_SUB, m->from);
    TEST_ASSERT_EQUAL(77, m->idx);
    TEST_ESP_OK(esp_amp_rpmsg_release_rx_buffer(&dev, m));

    /* Confirm PM skip-light-sleep refcount returned to zero so light sleep engages again. */
    vTaskDelay(pdMS_TO_TICKS(100));
    TEST_ASSERT_GREATER_THAN(sleeps_before, enter_light_sleep_cnt);

    TEST_ASSERT_EQUAL_PTR(&ept0, esp_amp_rpmsg_delete_endpoint(&dev, 0));
    TEST_ESP_OK(esp_amp_rpmsg_deinit(&dev));
    vQueueDelete(q_rx);
    ESP_ERROR_CHECK(esp_pm_light_sleep_unregister_cbs(&pm_callbacks));
}

TEST_CASE("LP subcore delivers a pre-queued RPMsg packet on RX bind via local SWI and releases PM hold", "[esp_amp]")
{
    const esp_amp_sys_info_id_t lp_bind_mode_id = 0x684;
    esp_amp_rpmsg_dev_t dev = {0};
    esp_amp_rpmsg_ept_t ept0 = {0};

    enter_light_sleep_cnt = 0;
    TEST_ESP_OK(esp_amp_init());
    uint32_t *mode = esp_amp_sys_info_alloc(lp_bind_mode_id, sizeof(uint32_t), SYS_INFO_CAP_HP);
    TEST_ASSERT_NOT_NULL(mode);
    *mode = 1;

    /* Disable TX notification so LP receives the pre-queued frame solely through RX bind + local SWI. */
    TEST_ASSERT_EQUAL_INT(0, esp_amp_rpmsg_main_init(&dev, 4, 32, false));

    QueueHandle_t q_rx = xQueueCreate(2, sizeof(void *));
    TEST_ASSERT_NOT_NULL(q_rx);
    rx_ctx_t rx_ctx = {.rpmsg_dev = &dev, .q_rx = q_rx, .done = NULL};
    TEST_ASSERT_EQUAL_PTR(&ept0, esp_amp_rpmsg_create_endpoint(&dev, 0, ept_rx_isr, &rx_ctx, &ept0));
    TEST_ESP_OK(esp_amp_rpmsg_intr_enable(&dev));

    /* Pre-queue one request before starting the LP subcore. */
    simple_msg_t req = {.magic = MAGIC_TAG, .from = FROM_MAIN, .idx = 99};
    TEST_ESP_OK(esp_amp_rpmsg_send(&dev, &ept0, 0, &req, sizeof(req)));

    size_t image_size = (uintptr_t)subcore_rpmsg_bin_end - (uintptr_t)subcore_rpmsg_bin_start;
    TEST_ESP_OK(esp_amp_load_subcore_image_from_buffer(subcore_rpmsg_bin_start, image_size));
    TEST_ESP_OK(esp_amp_start_subcore());

    /* Wait for LP subcore init before enabling automatic light sleep. */
    vTaskDelay(pdMS_TO_TICKS(200));

    esp_pm_sleep_cbs_register_config_t pm_callbacks = {
        .enter_cb = enter_light_sleep_cb,
        .exit_cb = exit_light_sleep_cb,
        .enter_cb_prior = 5,
        .exit_cb_prior = 5,
    };
    ESP_ERROR_CHECK(esp_pm_light_sleep_register_cbs(&pm_callbacks));
    esp_pm_config_t pm_config = {
        .max_freq_mhz = CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ,
#if CONFIG_IDF_TARGET_ESP32C5
        .min_freq_mhz = 48,
#else
        .min_freq_mhz = CONFIG_XTAL_FREQ,
#endif
        .light_sleep_enable = true,
    };
    ESP_ERROR_CHECK(esp_pm_configure(&pm_config));

    /* Wait while maincore enters light sleep; LP binds RX after its 800 ms delay and echoes via local SWI. */
    void *ptr = NULL;
    TEST_ASSERT_EQUAL(pdTRUE, xQueueReceive(q_rx, &ptr, pdMS_TO_TICKS(3000)));
    simple_msg_t *reply = (simple_msg_t *)ptr;
    TEST_ASSERT_EQUAL(MAGIC_TAG, reply->magic);
    TEST_ASSERT_EQUAL(FROM_SUB, reply->from);
    TEST_ASSERT_EQUAL(100, reply->idx);
    TEST_ESP_OK(esp_amp_rpmsg_release_rx_buffer(&dev, reply));

    /* Confirm maincore entered light sleep before the echo and can enter light sleep again after LP finishes. */
    int sleeps_after_rx = enter_light_sleep_cnt;
    TEST_ASSERT_GREATER_THAN(0, sleeps_after_rx);
    vTaskDelay(pdMS_TO_TICKS(300));
    TEST_ASSERT_GREATER_THAN(sleeps_after_rx, enter_light_sleep_cnt);

    TEST_ASSERT_EQUAL_PTR(&ept0, esp_amp_rpmsg_delete_endpoint(&dev, 0));
    TEST_ESP_OK(esp_amp_rpmsg_deinit(&dev));
    vQueueDelete(q_rx);
    ESP_ERROR_CHECK(esp_pm_light_sleep_unregister_cbs(&pm_callbacks));
    vTaskDelay(pdMS_TO_TICKS(200));
}

TEST_CASE("rpmsg poll and recieve from subcore behaves correctly during maincore light sleep", "[esp_amp]")
{
    /* init esp amp component */
    TEST_ASSERT_EQUAL_INT(0, esp_amp_init());

    /* init RPMsg transport */
    esp_amp_rpmsg_dev_t *rpmsg_dev = (esp_amp_rpmsg_dev_t *)malloc(sizeof(esp_amp_rpmsg_dev_t));
    TEST_ASSERT_NOT_NULL(rpmsg_dev);
    TEST_ASSERT_EQUAL(0, esp_amp_rpmsg_main_init(rpmsg_dev, 16, 64, false));

    /* endpoint 0 + RX queue/semaphore */
    QueueHandle_t q_rx = xQueueCreate(8, sizeof(void *));
    TEST_ASSERT_NOT_NULL(q_rx);
    SemaphoreHandle_t done = xSemaphoreCreateBinary();
    TEST_ASSERT_NOT_NULL(done);

    esp_amp_rpmsg_ept_t *ept0 = (esp_amp_rpmsg_ept_t *)malloc(sizeof(esp_amp_rpmsg_ept_t));
    TEST_ASSERT_NOT_NULL(ept0);

    rx_ctx_t rx_ctx = {.rpmsg_dev = rpmsg_dev, .q_rx = q_rx, .done = done};
    TEST_ASSERT_EQUAL_HEX32(ept0, esp_amp_rpmsg_create_endpoint(rpmsg_dev, 0, ept_rx_isr, (void *)&rx_ctx, ept0));
    TEST_ASSERT_EQUAL_INT(0, esp_amp_rpmsg_intr_enable(rpmsg_dev));

    /* start RX task */
    TEST_ASSERT_NOT_EQUAL(pdFAIL, xTaskCreate(rx_task, "rpmsg_rx", 2048, (void *)&rx_ctx, tskIDLE_PRIORITY + 1, NULL));

    /* load and start subcore firmware */
    size_t image_size = (uintptr_t)subcore_rpmsg_bin_end - (uintptr_t)subcore_rpmsg_bin_start;
    TEST_ASSERT_EQUAL(ESP_OK, esp_amp_load_subcore_image_from_buffer(subcore_rpmsg_bin_start, image_size));
    TEST_ASSERT_EQUAL(ESP_OK, esp_amp_start_subcore());

    /* wait for subcore ready */
    vTaskDelay(pdMS_TO_TICKS(200));

    /* configure pm */
    esp_pm_sleep_cbs_register_config_t pm_callbacks = {.enter_cb = enter_light_sleep_cb,
                                                       .exit_cb = exit_light_sleep_cb,
                                                       .enter_cb_prior = 5,
                                                       .exit_cb_prior = 5,
                                                       .enter_cb_user_arg = 0,
                                                       .exit_cb_user_arg = 0
                                                      };
    ESP_ERROR_CHECK(esp_pm_light_sleep_register_cbs(&pm_callbacks));
    esp_pm_config_t pm_config = {.max_freq_mhz = CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ,
#if CONFIG_IDF_TARGET_ESP32C5
                                 .min_freq_mhz = 48,
#else
                                 .min_freq_mhz = CONFIG_XTAL_FREQ,
#endif
                                 .light_sleep_enable = true
                                };
    ESP_ERROR_CHECK(esp_pm_configure(&pm_config));

    /* wait for RX task to validate 4 inbound messages */
    TEST_ASSERT_EQUAL(pdTRUE, xSemaphoreTake(done, pdMS_TO_TICKS(5000)));
    TEST_ASSERT_EQUAL(1 * 4, enter_light_sleep_cnt);

    /* cleanup */
    vQueueDelete(q_rx);
    vSemaphoreDelete(done);
    free(ept0);
    free(rpmsg_dev);

    /*
     * wait until we handle all routed print requests from subcore
     * or we might confuse pytest-embedded
     */
    vTaskDelay(pdMS_TO_TICKS(1000));
}
