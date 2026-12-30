#pragma once
// Stands in for ESP-IDF and FreeRTOS, as far as the firmware's sync.c uses them.

#include <android/log.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>

#define CONFIG_ARIA_SYNC 1
#ifndef CONFIG_ARIA_SYNC_PORT
#define CONFIG_ARIA_SYNC_PORT 7778
#endif

typedef int esp_err_t;
enum { ESP_OK = 0, ESP_FAIL = -1, ESP_ERR_NO_MEM = 0x101 };
#define ESP_LOGE ESP_LOGW
#define ESP_LOGW(tag, ...) __android_log_print(ANDROID_LOG_WARN, "PhoneSpeaker", __VA_ARGS__)
#define ESP_LOGI(tag, ...) ((void)(tag), __android_log_print(ANDROID_LOG_INFO, "PhoneSpeaker", __VA_ARGS__))

#define MALLOC_CAP_SPIRAM 0
#define MALLOC_CAP_INTERNAL 0
#define MALLOC_CAP_8BIT 0
#define heap_caps_malloc(n, caps) malloc(n)
#define heap_caps_calloc(n, size, caps) calloc(n, size)
#define heap_caps_free free

int64_t esp_timer_get_time(void);   // CLOCK_MONOTONIC, as the times of the sound output

typedef uint32_t TickType_t;
typedef int BaseType_t;
typedef pthread_mutex_t *SemaphoreHandle_t;
#define pdPASS 1
#define portMAX_DELAY 0xffffffffu
SemaphoreHandle_t xSemaphoreCreateMutex(void);
#define xSemaphoreTake(m, ticks) pthread_mutex_lock(m)
#define xSemaphoreGive(m) pthread_mutex_unlock(m)
BaseType_t port_task(void (*fn)(void *), void *arg);
#define xTaskCreatePinnedToCoreWithCaps(fn, name, stack, arg, prio, out, core, caps) port_task(fn, arg)

#define inet_ntoa_r(a, out, n) inet_ntop(AF_INET, &(a), out, n)
// Hears nothing while this phone is not a speaker.
ssize_t port_recvfrom(int fd, void *buf, size_t len, int flags, struct sockaddr *from, socklen_t *fromlen);
#ifndef PORT_ITSELF
#define recvfrom port_recvfrom
#endif
