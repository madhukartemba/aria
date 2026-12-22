// SPDX-License-Identifier: GPL-3.0-or-later
//
// The messages follow Shairport Sync's remote/remote.c and ap2_event_receiver.c:
//   Copyright (c) Mike Brady 2017--2026, MIT License (see README.md).

#include "event_channel.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_log.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "rtsp_crypto.h"

static const char *TAG = "event_channel";

// ---- binary plist writer ----------------------------------------------------
//
// Objects are written before what refers to them; each call returns the object's index.

typedef struct {
    uint8_t *out;
    size_t cap, pos;
    uint16_t offset[48];
    uint8_t count;
    bool ok;
} bw_t;

static void bw_bytes(bw_t *w, const void *p, size_t n)
{
    if (!w->ok || w->pos + n > w->cap) {
        w->ok = false;
        return;
    }
    memcpy(w->out + w->pos, p, n);
    w->pos += n;
}

static void bw_be(bw_t *w, uint64_t v, int n)
{
    uint8_t b[8];
    for (int i = 0; i < n; i++) b[i] = (uint8_t)(v >> (8 * (n - 1 - i)));
    bw_bytes(w, b, n);
}

static uint8_t bw_object(bw_t *w)
{
    if (w->count == sizeof(w->offset) / sizeof(w->offset[0])) {
        w->ok = false;
        return 0;
    }
    w->offset[w->count] = (uint16_t)w->pos;
    return w->count++;
}

static uint8_t bw_sized(bw_t *w, uint8_t type, size_t n)
{
    uint8_t id = bw_object(w);
    bw_be(w, type | (n < 15 ? n : 15), 1);
    if (n >= 15) {
        bw_be(w, 0x11, 1);
        bw_be(w, n, 2);
    }
    return id;
}

static uint8_t bw_data(bw_t *w, const void *p, size_t n)
{
    uint8_t id = bw_sized(w, 0x40, n);
    bw_bytes(w, p, n);
    return id;
}

static uint8_t bw_string(bw_t *w, const char *s)   // ASCII
{
    uint8_t id = bw_sized(w, 0x50, strlen(s));
    bw_bytes(w, s, strlen(s));
    return id;
}

static uint8_t bw_int(bw_t *w, uint32_t v)
{
    uint8_t id = bw_object(w);
    bw_be(w, 0x12, 1);
    bw_be(w, v, 4);
    return id;
}

static uint8_t bw_true(bw_t *w)
{
    uint8_t id = bw_object(w);
    bw_be(w, 0x09, 1);
    return id;
}

static uint8_t bw_real(bw_t *w, double v)
{
    uint8_t id = bw_object(w);
    uint64_t bits;
    memcpy(&bits, &v, sizeof(bits));
    bw_be(w, 0x23, 1);
    bw_be(w, bits, 8);
    return id;
}

static uint8_t bw_array(bw_t *w, const uint8_t *items, size_t n)
{
    uint8_t id = bw_sized(w, 0xA0, n);
    bw_bytes(w, items, n);
    return id;
}

// kv: key, value, key, value, ...
static uint8_t bw_dict(bw_t *w, const uint8_t *kv, size_t pairs)
{
    uint8_t id = bw_sized(w, 0xD0, pairs);
    for (size_t i = 0; i < pairs; i++) bw_bytes(w, &kv[2 * i], 1);
    for (size_t i = 0; i < pairs; i++) bw_bytes(w, &kv[2 * i + 1], 1);
    return id;
}

static void bw_begin(bw_t *w, uint8_t *out, size_t cap)
{
    *w = (bw_t){.out = out, .cap = cap, .ok = true};
    bw_bytes(w, "bplist00", 8);
}

static size_t bw_end(bw_t *w, uint8_t top)
{
    size_t table = w->pos;
    for (int i = 0; i < w->count; i++) bw_be(w, w->offset[i], 2);
    bw_be(w, 0, 6);
    bw_be(w, 2, 1);   // bytes per offset
    bw_be(w, 1, 1);   // bytes per reference
    bw_be(w, w->count, 8);
    bw_be(w, top, 8);
    bw_be(w, table, 8);
    return w->ok ? w->pos : 0;
}

// ---- transport --------------------------------------------------------------
//
// The event task is the only reader of the connection (lwIP sockets do not allow two)
// and passes the status of each answer on; senders wait for it for a limited time.

static SemaphoreHandle_t s_lock;     // one message at a time; guards s_sock and s_keys
static QueueHandle_t s_status;       // length 1
static volatile int s_sock = -1;
static hap_session_t s_keys;         // the event connection's keys and counters
static rtsp_conn_t s_conn = {.hap_session = &s_keys, .encrypted_mode = true};
static char s_group[40];

void event_channel_init(void)
{
    if (!s_lock) {
        s_lock = xSemaphoreCreateMutex();
        s_status = xQueueCreate(1, sizeof(int));
    }
}

void event_channel_prepare(const rtsp_conn_t *conn)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_sock = -1;
    if (conn->hap_session && conn->hap_session->events) {
        s_keys = *conn->hap_session->events;
    }
    strlcpy(s_group, conn->group_uuid, sizeof(s_group));
    xSemaphoreGive(s_lock);
}

void event_channel_connected(int sock)
{
    s_sock = sock;
}

void event_channel_closed(void)
{
    s_sock = -1;
    int none = 0;
    xQueueOverwrite(s_status, &none);
}

bool event_channel_receive(int sock)
{
    char *buf = malloc(RTSP_ENCRYPTED_BLOCK_MAX + 1);
    int n = buf ? rtsp_crypto_read_block(sock, &s_conn, (uint8_t *)buf, RTSP_ENCRYPTED_BLOCK_MAX) : -1;
    int status;
    if (n > 0) {
        buf[n] = '\0';
        if (sscanf(buf, "RTSP/%*s %d", &status) == 1) {
            xQueueOverwrite(s_status, &status);
        }
    }
    free(buf);
    return n >= 0;
}

bool event_channel_open(void)
{
    return s_sock >= 0;
}

typedef size_t (*build_fn)(uint8_t *out, size_t cap, const char *group, const void *arg);

// POST /command with a plist; returns the status of the answer, 0 = none.
static int send_built(build_fn build, const void *arg)
{
    enum { HEAD = 160, CAP = 1400 };
    int status = 0;
    if (!event_channel_open() || xSemaphoreTake(s_lock, pdMS_TO_TICKS(2500)) != pdTRUE) {
        return 0;
    }
    uint8_t *msg = malloc(HEAD + CAP);
    size_t len = msg ? build(msg + HEAD, CAP, s_group, arg) : 0;
    if (len) {
        char head[HEAD];
        int n = snprintf(head, sizeof(head), "POST /command RTSP/1.0\r\nContent-Length: %u\r\n"
                         "Content-Type: application/x-apple-binary-plist\r\n\r\n", (unsigned)len);
        memcpy(msg + HEAD - n, head, n);
        xQueueReset(s_status);
        if (rtsp_crypto_write_frame(s_sock, &s_conn, msg + HEAD - n, n + len) == 0) {
            xQueueReceive(s_status, &status, pdMS_TO_TICKS(2000));
        }
    }
    free(msg);
    xSemaphoreGive(s_lock);
    return status;
}

// ---- messages ---------------------------------------------------------------

static uint8_t uid(bw_t *w, uint8_t key, uint32_t n)
{
    return bw_dict(w, (uint8_t[]){key, bw_int(w, n)}, 1);
}

// The group the command is for: an NSKeyedArchiver archive of an array of one string.
static size_t build_destination(uint8_t *out, size_t cap, const char *group)
{
    bw_t w;
    bw_begin(&w, out, cap);
    uint8_t cf = bw_string(&w, "CF$UID"), cls = bw_string(&w, "$class");
    uint8_t mutable_array = bw_string(&w, "NSMutableArray");
    uint8_t objects[4];
    objects[0] = bw_string(&w, "$null");
    uint8_t list = bw_array(&w, (uint8_t[]){uid(&w, cf, 2)}, 1);
    objects[1] = bw_dict(&w, (uint8_t[]){bw_string(&w, "NS.objects"), list, cls, uid(&w, cf, 3)}, 2);
    objects[2] = bw_string(&w, group);
    uint8_t classes = bw_array(&w, (uint8_t[]){mutable_array, bw_string(&w, "NSArray"), bw_string(&w, "NSObject")}, 3);
    objects[3] = bw_dict(&w, (uint8_t[]){bw_string(&w, "$classname"), mutable_array, bw_string(&w, "$classes"), classes}, 2);
    uint8_t top = bw_dict(&w, (uint8_t[]){bw_string(&w, "root"), uid(&w, cf, 1)}, 1);
    uint8_t objs = bw_array(&w, objects, 4);
    uint8_t root = bw_dict(&w, (uint8_t[]){bw_string(&w, "$version"), bw_int(&w, 100000),
                                           bw_string(&w, "$archiver"), bw_string(&w, "NSKeyedArchiver"),
                                           bw_string(&w, "$top"), top, bw_string(&w, "$objects"), objs}, 4);
    return bw_end(&w, root);
}

static size_t build_media_command(uint8_t *out, size_t cap, const char *group, const void *arg)
{
    uint8_t dest[640];
    size_t dest_len = build_destination(dest, sizeof(dest), group);
    char number[12], id[37];
    snprintf(number, sizeof(number), "%d", *(const int *)arg);
    uint32_t r[4];
    esp_fill_random(r, sizeof(r));
    snprintf(id, sizeof(id), "%08lX-%04lX-4%03lX-%04lX-%08lX%04lX", (unsigned long)r[0], (unsigned long)(r[1] >> 16),
             (unsigned long)(r[1] & 0xfff), (unsigned long)(0x8000 | (r[2] >> 18)), (unsigned long)r[3],
             (unsigned long)(r[2] & 0xffff));
    bw_t w;
    bw_begin(&w, out, cap);
    uint8_t params = bw_dict(&w, (uint8_t[]){
        bw_string(&w, "kMRMediaRemoteOptionSendOptionsNumber"), bw_int(&w, 0),
        bw_string(&w, "kMRMediaRemoteOptionCommandID"), bw_string(&w, id),
        bw_string(&w, "kMRMediaRemoteOptionIsRedirectingCommand"), bw_true(&w),
        bw_string(&w, "kMRMediaRemoteOptionDestinationDeviceUIDs"), bw_data(&w, dest, dest_len)}, 4);
    uint8_t root = bw_dict(&w, (uint8_t[]){
        bw_string(&w, "modernMediaRemoteCommand"), bw_string(&w, number),
        bw_string(&w, "type"), bw_string(&w, "sendMediaRemoteCommand"),
        bw_string(&w, "params"), params}, 3);
    return dest_len ? bw_end(&w, root) : 0;
}

int event_channel_media_command(int command)
{
    int status = send_built(build_media_command, &command);
    ESP_LOGI(TAG, "media command %d -> %d", command, status);
    return status;
}

static size_t build_volume(uint8_t *out, size_t cap, const char *group, const void *arg)
{
    (void)group;
    bw_t w;
    bw_begin(&w, out, cap);
    uint8_t key = bw_string(&w, "volume"), v = bw_real(&w, *(const double *)arg);
    uint8_t params = bw_dict(&w, (uint8_t[]){key, v}, 1);
    uint8_t root = bw_dict(&w, (uint8_t[]){
        bw_string(&w, "value"), bw_string(&w, "dvlc"), key, v,
        bw_string(&w, "type"), bw_string(&w, "sendMediaRemoteCommand"), bw_string(&w, "params"), params}, 4);
    return bw_end(&w, root);
}

int event_channel_volume(double volume)
{
    int status = send_built(build_volume, &volume);
    ESP_LOGI(TAG, "volume %.2f -> %d", volume, status);
    return status;
}
