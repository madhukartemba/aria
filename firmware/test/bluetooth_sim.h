#pragma once
// Stands in for ESP-IDF, FreeRTOS and the rest of the firmware, as far as bluetooth.c, bt_send.c and bt_codec.c use them, so
// that they run on a PC unchanged (bluetooth_test.c, started by bluetooth_test.py). Time is made up: it jumps to the next
// moment at which something happens. The Bluetooth interfaces themselves come from ESP-IDF's own headers.
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CONFIG_ARIA_BLUETOOTH 1
#define CONFIG_BT_A2DP_USE_EXTERNAL_CODEC 1
#define CONFIG_BT_A2DP_CODEC_AAC_ENABLED 1
#define CONFIG_BT_CLASSIC_ENABLED 1
#ifndef CONFIG_ARIA_RADIO
#define CONFIG_ARIA_RADIO 0             // 1: hardware/s3-modules, else the S31
#endif

typedef int esp_err_t;
enum { ESP_OK = 0, ESP_FAIL = -1, ESP_ERR_NO_MEM = 0x101, ESP_ERR_INVALID_ARG = 0x102, ESP_ERR_INVALID_STATE = 0x103,
       ESP_ERR_INVALID_SIZE = 0x104, ESP_ERR_NVS_NOT_FOUND = 0x1102 };
#define esp_err_to_name(e) ((e) ? "error" : "ok")
#define ESP_RETURN_ON_ERROR(x, tag, ...) do { const esp_err_t e_ = (x); if (e_ != ESP_OK) return e_; } while (0)
void sim_log(char level, const char *tag, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
#define ESP_LOGE(tag, ...) sim_log('E', tag, __VA_ARGS__)
#define ESP_LOGW(tag, ...) sim_log('W', tag, __VA_ARGS__)
#define ESP_LOGI(tag, ...) sim_log('I', tag, __VA_ARGS__)
#define MALLOC_CAP_SPIRAM 0
#define heap_caps_malloc(n, caps) malloc(n)
#define EXT_RAM_BSS_ATTR
#define heap_caps_aligned_alloc(a, n, caps) aligned_alloc(a, ((n) + (a) - 1) / (a) * (a))
#define heap_caps_free free
int64_t esp_timer_get_time(void);

typedef uint32_t TickType_t;
typedef int BaseType_t;
typedef struct sim_task *TaskHandle_t;
typedef struct sim_queue *QueueHandle_t, *SemaphoreHandle_t;
#define pdTRUE 1
#define pdFALSE 0
#define pdPASS 1
#define portMAX_DELAY 0xffffffffu
#define pdMS_TO_TICKS(ms) ((TickType_t)(ms))
QueueHandle_t xQueueCreate(int n, size_t size);
void vQueueDelete(QueueHandle_t q);
BaseType_t xQueueSend(QueueHandle_t q, const void *item, TickType_t wait);
BaseType_t xQueueReceive(QueueHandle_t q, void *item, TickType_t wait);
int uxQueueSpacesAvailable(QueueHandle_t q);
SemaphoreHandle_t xSemaphoreCreateMutex(void);
#define xSemaphoreCreateBinary() xQueueCreate(1, 0)
#define xSemaphoreTake(s, wait) xQueueReceive(s, NULL, wait)
#define xSemaphoreGive(s) xQueueSend(s, NULL, 0)
#define vSemaphoreDelete vQueueDelete
BaseType_t xTaskCreatePinnedToCore(void (*fn)(void *), const char *name, int stack, void *arg, int prio, TaskHandle_t *out, int core);
#define xTaskCreatePinnedToCoreWithCaps(fn, name, stack, arg, prio, out, core, caps) xTaskCreatePinnedToCore(fn, name, stack, arg, prio, out, core)
void xTaskNotifyGive(TaskHandle_t t);
uint32_t ulTaskNotifyTake(BaseType_t clear, TickType_t wait);
void vTaskDelay(TickType_t ticks);

typedef int nvs_handle_t;
enum { NVS_READONLY, NVS_READWRITE };
esp_err_t nvs_open(const char *space, int mode, nvs_handle_t *h);
void nvs_close(nvs_handle_t h);
esp_err_t nvs_commit(nvs_handle_t h);
esp_err_t nvs_erase_key(nvs_handle_t h, const char *key);
esp_err_t nvs_get_blob(nvs_handle_t h, const char *key, void *out, size_t *size);
esp_err_t nvs_set_blob(nvs_handle_t h, const char *key, const void *data, size_t size);
esp_err_t nvs_get_u8(nvs_handle_t h, const char *key, uint8_t *out);
esp_err_t nvs_set_u8(nvs_handle_t h, const char *key, uint8_t v);

// The controller (esp_bt.h)
typedef struct { int unused; } esp_bt_controller_config_t;
#define BT_CONTROLLER_INIT_CONFIG_DEFAULT() {0}
typedef enum { ESP_BT_MODE_IDLE, ESP_BT_MODE_BLE, ESP_BT_MODE_CLASSIC_BT } esp_bt_mode_t;
typedef enum { ESP_BT_CONTROLLER_STATUS_IDLE, ESP_BT_CONTROLLER_STATUS_INITED, ESP_BT_CONTROLLER_STATUS_ENABLED } esp_bt_controller_status_t;
esp_err_t esp_bt_controller_mem_release(esp_bt_mode_t mode);
esp_err_t esp_bt_controller_init(esp_bt_controller_config_t *cfg);
esp_err_t esp_bt_controller_deinit(void);
esp_err_t esp_bt_controller_enable(esp_bt_mode_t mode);
esp_err_t esp_bt_controller_disable(void);
esp_bt_controller_status_t esp_bt_controller_get_status(void);
