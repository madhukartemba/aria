#pragma once
// Stands in for ESP-IDF and FreeRTOS, as far as audio.c, sync.c and group.c use them, so that
// they run on a PC unchanged (group_sim.c, started by group_test.py).

#include <arpa/inet.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>

// ---- configuration ------------------------------------------------------------------------
#define CONFIG_ARIA_SYNC 1
#ifndef SIM_MAC_OUT
#define CONFIG_ARIA_LOW_DELAY 1
#endif
#define CONFIG_ARIA_SYNC_PORT 7778
#ifndef CONFIG_ARIA_GROUP_MAX
#define CONFIG_ARIA_GROUP_MAX 4
#endif
#define CONFIG_ARIA_SAMPLE_RATE 44100
#define CONFIG_ARIA_BUFFER_CAPACITY_MS 4000
#define CONFIG_ARIA_BOOT_CHIME 0
#define CONFIG_ARIA_I2S_BCK_GPIO 4
#define CONFIG_ARIA_I2S_WS_GPIO 5
#define CONFIG_ARIA_I2S_DOUT_GPIO 6
#define CONFIG_ARIA_DAC_MUTE_GPIO 48
#define CALM_US 5000000   // group.c: a minute is too long for a test

// ---- errors, log, memory --------------------------------------------------------------------
typedef int esp_err_t;
enum { ESP_OK = 0, ESP_FAIL = -1, ESP_ERR_NO_MEM = 0x101, ESP_ERR_INVALID_ARG = 0x102, ESP_ERR_NOT_SUPPORTED = 0x106 };
#define esp_err_to_name(e) ((e) ? "error" : "ok")
void sim_log(const char *level, const char *tag, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
#define ESP_LOGE(tag, ...) sim_log("E", tag, __VA_ARGS__)
#define ESP_LOGW(tag, ...) sim_log("W", tag, __VA_ARGS__)
#define ESP_LOGI(tag, ...) sim_log("I", tag, __VA_ARGS__)
#define ESP_RETURN_ON_ERROR(x, tag, ...) do { esp_err_t e_ = (x); if (e_) return e_; } while (0)
#define ESP_RETURN_ON_FALSE(x, err, tag, ...) do { if (!(x)) return err; } while (0)
uint32_t esp_log_timestamp(void);
#define MALLOC_CAP_SPIRAM 0
#define MALLOC_CAP_INTERNAL 0
#define MALLOC_CAP_8BIT 0
#define heap_caps_malloc(n, caps) malloc(n)
#define heap_caps_calloc(n, size, caps) calloc(n, size)
#define heap_caps_free free
#define IRAM_ATTR
uint32_t esp_random(void);

// ---- FreeRTOS -------------------------------------------------------------------------------
typedef uint32_t TickType_t;
typedef int BaseType_t;
typedef struct sim_task *TaskHandle_t;
typedef struct sim_queue *QueueHandle_t;
typedef pthread_mutex_t *SemaphoreHandle_t;
#define pdTRUE 1
#define pdFALSE 0
#define pdPASS 1
#define portMAX_DELAY 0xffffffffu
#define pdMS_TO_TICKS(ms) (ms)
SemaphoreHandle_t xSemaphoreCreateMutex(void);
#define xSemaphoreTake(m, ticks) pthread_mutex_lock(m)
#define xSemaphoreGive(m) pthread_mutex_unlock(m)
QueueHandle_t xQueueCreate(int n, size_t size);
#define xQueueCreateWithCaps(n, size, caps) xQueueCreate(n, size)
BaseType_t xQueueSend(QueueHandle_t q, const void *item, TickType_t wait);
BaseType_t xQueueReceive(QueueHandle_t q, void *item, TickType_t wait);
int uxQueueMessagesWaiting(QueueHandle_t q);
void xQueueReset(QueueHandle_t q);
bool xQueueIsQueueFullFromISR(QueueHandle_t q);
#define xQueueSendFromISR(q, item, woken) xQueueSend(q, item, 0)
#define xQueueReceiveFromISR(q, item, woken) xQueueReceive(q, item, 0)
BaseType_t xTaskCreatePinnedToCore(void (*fn)(void *), const char *name, int stack, void *arg, int prio, TaskHandle_t *out, int core);
#define xTaskCreatePinnedToCoreWithCaps(fn, name, stack, arg, prio, out, core, caps) \
    xTaskCreatePinnedToCore(fn, name, stack, arg, prio, out, core)
#define vTaskDeleteWithCaps(t) pthread_exit(NULL)
#define EXT_RAM_BSS_ATTR
void vTaskDelay(TickType_t ticks);
TickType_t xTaskGetTickCount(void);
void xTaskNotifyGive(TaskHandle_t t);
uint32_t ulTaskNotifyTake(BaseType_t clear, TickType_t wait);

// ---- timers, NVS ------------------------------------------------------------------------------
int64_t esp_timer_get_time(void);   // this speaker's own clock
typedef struct sim_timer *esp_timer_handle_t;
typedef struct { void (*callback)(void *); void *arg; const char *name; } esp_timer_create_args_t;
esp_err_t esp_timer_create(const esp_timer_create_args_t *a, esp_timer_handle_t *out);
esp_err_t esp_timer_start_once(esp_timer_handle_t t, uint64_t us);
esp_err_t esp_timer_stop(esp_timer_handle_t t);
typedef int nvs_handle_t;
enum { NVS_READONLY, NVS_READWRITE };
#define nvs_open(space, mode, h) (*(h) = 0, strcmp(space, "group") ? ESP_FAIL : ESP_OK)
#define nvs_get_i32(h, k, v) ESP_FAIL
#define nvs_set_i32(h, k, v) ESP_FAIL
#define nvs_get_u8(h, k, v) ((void)(v), ESP_FAIL)
#define nvs_set_u8(h, k, v) ESP_OK
esp_err_t nvs_get_str(nvs_handle_t h, const char *key, char *out, size_t *len);
esp_err_t nvs_set_str(nvs_handle_t h, const char *key, const char *value);
#define nvs_commit(h) ESP_OK
#define nvs_close(h) ((void)(h))

// ---- GPIO, I2S ----------------------------------------------------------------------------------
#define GPIO_MODE_OUTPUT 0
#define gpio_reset_pin(p) ((void)(p))
#define gpio_set_direction(p, m) ((void)(p))
#define gpio_set_level(p, v) ((void)(p))
typedef struct sim_i2s *i2s_chan_handle_t;
typedef struct { void *dma_buf; size_t size; } i2s_event_data_t;
typedef struct { bool (*on_sent)(i2s_chan_handle_t, i2s_event_data_t *, void *); } i2s_event_callbacks_t;
typedef struct { int dma_desc_num, dma_frame_num; bool auto_clear_before_cb; } i2s_chan_config_t;
typedef struct { uint32_t rate; } i2s_std_clk_config_t;
typedef struct { int mclk, bclk, ws, dout, din; } i2s_std_gpio_config_t;
typedef struct { i2s_std_clk_config_t clk_cfg; int slot_cfg; i2s_std_gpio_config_t gpio_cfg; } i2s_std_config_t;
#define I2S_NUM_0 0
#define I2S_ROLE_MASTER 0
#define I2S_GPIO_UNUSED -1
#define I2S_DATA_BIT_WIDTH_32BIT 32
#define I2S_SLOT_MODE_STEREO 2
#define I2S_CHANNEL_DEFAULT_CONFIG(n, r) {0}
#define I2S_STD_CLK_DEFAULT_CONFIG(r) {.rate = (r)}
#define I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(w, m) 0
esp_err_t i2s_new_channel(const i2s_chan_config_t *cfg, i2s_chan_handle_t *tx, i2s_chan_handle_t *rx);
esp_err_t i2s_channel_init_std_mode(i2s_chan_handle_t h, const i2s_std_config_t *cfg);
esp_err_t i2s_channel_reconfig_std_clock(i2s_chan_handle_t h, const i2s_std_clk_config_t *clk);
#define i2s_channel_reconfig_std_gpio(h, g) ((void)(g), ESP_OK)
esp_err_t i2s_channel_register_event_callback(i2s_chan_handle_t h, const i2s_event_callbacks_t *cbs, void *ctx);
esp_err_t i2s_channel_enable(i2s_chan_handle_t h);
esp_err_t i2s_channel_disable(i2s_chan_handle_t h);
typedef struct {
    union {
        struct { uint32_t tx_clkm_div_z : 9, tx_clkm_div_y : 9, tx_clkm_div_x : 9, tx_clkm_div_yn1 : 1; };
        uint32_t val;
    } tx_clkm_div_conf;
} sim_i2s_regs_t;
extern volatile sim_i2s_regs_t I2S0;

// ---- network ---------------------------------------------------------------------------------------
// Speaker n is 10.77.0.n; really everything is on 127.0.0.1. Packets are delayed and lost.
int sim_bind(int fd, const struct sockaddr *a, socklen_t len);
ssize_t sim_sendto(int fd, const void *buf, size_t len, int flags, const struct sockaddr *to, socklen_t tolen);
ssize_t sim_recvfrom(int fd, void *buf, size_t len, int flags, struct sockaddr *from, socklen_t *fromlen);
#define bind sim_bind
#define sendto sim_sendto
#define recvfrom sim_recvfrom
#define inet_ntoa_r(a, out, n) inet_ntop(AF_INET, &(a), out, n)
bool net_is_connected(void);
bool net_is_neighbour(uint32_t ip);
enum { ESP_IPADDR_TYPE_V4 = 0 };
typedef struct { const char *key, *value; } mdns_txt_item_t;
typedef struct mdns_ip_addr_s {
    struct { int type; union { struct { uint32_t addr; } ip4; } u_addr; } addr;
    struct mdns_ip_addr_s *next;
} mdns_ip_addr_t;
typedef struct mdns_result_s {
    struct mdns_result_s *next;
    mdns_txt_item_t *txt;
    size_t txt_count;
    mdns_ip_addr_t *addr;
} mdns_result_t;
esp_err_t mdns_query_ptr(const char *type, const char *proto, uint32_t ms, size_t max, mdns_result_t **out);
#define mdns_query_results_free(r) ((void)(r))
const char *name_id(void);
