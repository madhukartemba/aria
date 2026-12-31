// See bluetooth_test.py. First the made-up world: tasks in made-up time, flash, codecs, the rest of the speaker, the Bluetooth
// stack and the devices around it. Then what happens in it.
#include <math.h>
#include <pthread.h>
#include <stdarg.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>
#include "audio.h"
#include "bluetooth.h"
#include "bluetooth_sim.h"
#include "bt_codec.h"
#include "bt_radio.h"
#include "bt_send.h"
#include "esp_a2dp_api.h"
#include "esp_aac_dec.h"
#include "esp_avrc_api.h"
#include "esp_bt_device.h"
#include "esp_bt_main.h"
#include "esp_gap_bt_api.h"
#include "esp_sbc_dec.h"
#include "esp_sbc_enc.h"
#include "name.h"
#include "net.h"
#include "transport.h"

static bool s_verbose, s_wild;        // wild: tasks also take turns in the middle of things
static int s_failed;
static int64_t s_now = 1000;
#define FAIL_IF(cond, ...) do { if (cond) { s_failed++; printf("FAIL    %7.2f s  ", s_now / 1e6); printf(__VA_ARGS__); printf("\n"); } } while (0)
#define CHECK(cond, ...) do { const bool ok_ = (cond); s_failed += !ok_; printf("%s ", ok_ ? "ok     " : "FAIL   "); printf(__VA_ARGS__); printf("\n"); } while (0)

void sim_log(char level, const char *tag, const char *fmt, ...)
{
    if (!s_verbose) return;
    va_list ap;
    va_start(ap, fmt);
    printf("        %7.2f s  %c %s: ", s_now / 1e6, level, tag);
    vprintf(fmt, ap);
    printf("\n");
    va_end(ap);
}

static uint32_t rnd(uint32_t n)
{
    static uint32_t x = 2463534242u;
    x ^= x << 13, x ^= x >> 17, x ^= x << 5;
    return x % n;
}

// ---- tasks: one runs at a time, until it waits -------------------------------------------

struct sim_task {
    pthread_cond_t go;
    void (*fn)(void *);
    void *arg;
    bool (*ready)(void *);
    void *what;
    int64_t until;
    bool came;
    int notified;
};
static pthread_mutex_t s_big = PTHREAD_MUTEX_INITIALIZER;
static struct sim_task s_tasks[8], *s_cur = s_tasks;
static int s_task_n = 1;

int64_t esp_timer_get_time(void) { return s_now; }

// Waits until ready(what), or the time is over. Returns whether it was ready.
static bool wait_for(bool (*ready)(void *), void *what, int64_t until)
{
    struct sim_task *me = s_cur;
    me->ready = ready;
    me->what = what;
    me->until = until;
    for (;;) {
        struct sim_task *next = NULL;
        int64_t soon = INT64_MAX;
        const int first = s_wild ? (int)rnd(s_task_n) : (int)(me - s_tasks);
        for (int i = 0; i < s_task_n && !next; i++) {
            struct sim_task *t = &s_tasks[(first + i) % s_task_n];
            t->came = t->ready && t->ready(t->what);
            if (t->came || t->until <= s_now) next = t;
            else if (t->until < soon) soon = t->until;
        }
        if (next) {
            if (next != me) {
                s_cur = next;
                pthread_cond_signal(&next->go);
                while (s_cur != me) pthread_cond_wait(&me->go, &s_big);
            }
            return me->came;
        }
        if (soon == INT64_MAX) {
            printf("FAIL    everybody waits for each other\n");
            fflush(stdout);
            _exit(1);
        }
        s_now = soon;
    }
}

static int64_t after(TickType_t ticks)
{
    return ticks == portMAX_DELAY ? INT64_MAX : s_now + ticks * 1000LL;
}

static void *task_main(void *arg)
{
    struct sim_task *t = arg;
    pthread_mutex_lock(&s_big);
    while (s_cur != t) pthread_cond_wait(&t->go, &s_big);
    t->fn(t->arg);
    return NULL;
}

BaseType_t xTaskCreatePinnedToCore(void (*fn)(void *), const char *name, int stack, void *arg, int prio, TaskHandle_t *out, int core)
{
    struct sim_task *t = &s_tasks[s_task_n++];
    pthread_cond_init(&t->go, NULL);
    t->fn = fn;
    t->arg = arg;
    if (out) *out = t;
    pthread_t thread;
    pthread_create(&thread, NULL, task_main, t);
    return pdPASS;
}

static bool notified(void *t) { return ((struct sim_task *)t)->notified; }
void xTaskNotifyGive(TaskHandle_t t) { t->notified++; }
uint32_t ulTaskNotifyTake(BaseType_t clear, TickType_t wait)
{
    wait_for(notified, s_cur, after(wait));
    const int n = s_cur->notified;
    s_cur->notified = 0;
    return n;
}
void vTaskDelay(TickType_t ticks) { wait_for(NULL, NULL, after(ticks)); }
static void sleep_s(double s) { wait_for(NULL, NULL, s_now + (int64_t)(s * 1e6)); }

struct sim_queue { int cap, n, first; size_t size; uint8_t *data; };
QueueHandle_t xQueueCreate(int n, size_t size)
{
    QueueHandle_t q = calloc(1, sizeof(*q));
    q->cap = n;
    q->size = size;
    q->data = calloc(n, size + 1);
    return q;
}
void vQueueDelete(QueueHandle_t q) { free(q->data), free(q); }
SemaphoreHandle_t xSemaphoreCreateMutex(void)
{
    SemaphoreHandle_t s = xQueueCreate(1, 0);
    s->n = 1;
    return s;
}
static bool has_item(void *q) { return ((QueueHandle_t)q)->n > 0; }
static bool has_room(void *q) { return ((QueueHandle_t)q)->n < ((QueueHandle_t)q)->cap; }
int uxQueueSpacesAvailable(QueueHandle_t q) { return q->cap - q->n; }
BaseType_t xQueueSend(QueueHandle_t q, const void *item, TickType_t wait)
{
    if (!has_room(q) && (!wait || !wait_for(has_room, q, after(wait)))) return pdFALSE;
    if (item) memcpy(q->data + (q->first + q->n) % q->cap * q->size, item, q->size);
    q->n++;
    return pdTRUE;
}
BaseType_t xQueueReceive(QueueHandle_t q, void *item, TickType_t wait)
{
    if (s_wild && wait && rnd(4) == 0) wait_for(NULL, NULL, s_now + rnd(3) * 100);
    if (!has_item(q) && (!wait || !wait_for(has_item, q, after(wait)))) return pdFALSE;
    if (item) memcpy(item, q->data + q->first * q->size, q->size);
    q->first = (q->first + 1) % q->cap;
    q->n--;
    return pdTRUE;
}

// ---- flash: stays when the power goes ------------------------------------------------------

typedef struct { uint8_t addr[6]; } bond_t;
static struct flash {
    struct { char key[16]; size_t size; uint8_t data[1024]; } nvs[16];
    bond_t bonds[16];
    int bond_n, volume;
} *s_flash;

static int nvs_find(const char *key)
{
    for (int i = 0; i < 16; i++) {
        if (!strcmp(s_flash->nvs[i].key, key)) return i;
    }
    return -1;
}
esp_err_t nvs_open(const char *space, int mode, nvs_handle_t *h) { FAIL_IF(strcmp(space, "device"), "nvs %s", space); return *h = 0; }
void nvs_close(nvs_handle_t h) {}
esp_err_t nvs_commit(nvs_handle_t h) { return ESP_OK; }
esp_err_t nvs_erase_key(nvs_handle_t h, const char *key)
{
    const int i = nvs_find(key);
    if (i < 0) return ESP_ERR_NVS_NOT_FOUND;
    s_flash->nvs[i].key[0] = '\0';
    return ESP_OK;
}
esp_err_t nvs_get_blob(nvs_handle_t h, const char *key, void *out, size_t *size)
{
    const int i = nvs_find(key);
    if (i < 0) return ESP_ERR_NVS_NOT_FOUND;
    if (s_flash->nvs[i].size > *size) return ESP_ERR_INVALID_SIZE;
    *size = s_flash->nvs[i].size;
    memcpy(out, s_flash->nvs[i].data, *size);
    return ESP_OK;
}
esp_err_t nvs_set_blob(nvs_handle_t h, const char *key, const void *data, size_t size)
{
    FAIL_IF(strlen(key) > 15 || size > 1024, "nvs key %s, %zu bytes", key, size);
    int i = nvs_find(key);
    if (i < 0) i = nvs_find("");
    strcpy(s_flash->nvs[i].key, key);
    s_flash->nvs[i].size = size;
    memcpy(s_flash->nvs[i].data, data, size);
    return ESP_OK;
}
esp_err_t nvs_get_u8(nvs_handle_t h, const char *key, uint8_t *out) { size_t n = 1; return nvs_get_blob(h, key, out, &n); }
esp_err_t nvs_set_u8(nvs_handle_t h, const char *key, uint8_t v) { return nvs_set_blob(h, key, &v, 1); }

// ---- the rest of the speaker ---------------------------------------------------------------

static struct {
    uint32_t id, active, ours;        // sessions
    bool airplay;                     // plays music
    int64_t free_since;
    double hz_frames;                 // what Bluetooth has written, frames
    uint32_t rate;
    int peak, begun;
    bool volume_elsewhere, dac_silent, aloud;           // aloud: AirPlay's music came out of the speaker
    int next, prev, toggled;
    uint32_t dac_rate;
} A = {.dac_rate = 44100};

static void airplay(bool on)
{
    if (on) A.active = ++A.id;
    else if (A.active != A.ours) A.active = 0, A.free_since = s_now;
    A.airplay = on;
}

uint32_t audio_stream_begin(const audio_stream_cfg_t *cfg)
{
    FAIL_IF(strcmp(cfg->source, "bluetooth") || cfg->format != AUDIO_FMT_S16 || !cfg->sample_rate, "odd session");
    A.airplay = false;                // cut off
    A.rate = cfg->sample_rate;
    A.begun++;
    return A.active = A.ours = ++A.id;
}
bool audio_stream_active(uint32_t id) { return id && id == A.active; }
bool audio_stream_may_resume(uint32_t id) { return !A.active && s_now - A.free_since > 1000000; }
void audio_stream_end(uint32_t id) { if (id == A.active) A.active = 0, A.free_since = s_now; }
void audio_stream_stop(uint32_t id) { audio_stream_end(id); }
size_t audio_write(uint32_t id, const void *data, size_t len, TickType_t timeout)
{
    FAIL_IF(timeout, "audio_write waits");
    if (id != A.active) return len;
    const int16_t *pcm = data;
    A.hz_frames += len / 4.0;
    for (size_t i = 0; i < len / 2; i++) A.peak = abs(pcm[i]) > A.peak ? abs(pcm[i]) : A.peak;
    return len;
}
void audio_get_stats(audio_stats_t *st)
{
    *st = (audio_stats_t) {.state = A.active ? AUDIO_PLAYING : AUDIO_IDLE, .source = !A.active ? "" : A.active == A.ours ? "bluetooth" : "airplay",
                           .volume = s_flash->volume, .quiet_ms = A.active ? 0 : 60000};
}
void audio_set_volume(int volume, bool persist) { FAIL_IF(!persist || volume < 0 || volume > 100, "volume %d", volume); s_flash->volume = volume; }
int audio_get_volume(void) { return s_flash->volume; }
void audio_silence_dac(bool silent)
{
    FAIL_IF(!silent && A.volume_elsewhere, "the room gets it at full volume");
    A.dac_silent = silent;
}
void audio_volume_elsewhere(bool on) { A.volume_elsewhere = on; }

void transport_get(transport_t *t) { *t = (transport_t) {.source = A.active ? "airplay" : "", .playing = A.airplay}; }
esp_err_t transport_command(transport_cmd_t cmd, uint32_t seek_ms, char *err, size_t err_size)
{
    vTaskDelay(30);                   // over the network
    if (cmd == TRANSPORT_NEXT) A.next++;
    else if (cmd == TRANSPORT_PREV) A.prev++;
    else A.toggled++, airplay(!A.airplay);
    return ESP_OK;
}
static bool s_wifi = true, s_shared;
bool net_is_connected(void) { return s_wifi; }
void net_share_antenna(bool on) { s_shared = on; }
static char s_name[NAME_MAX_LEN + 1] = "Kitchen";
void name_get(char *out, size_t n) { snprintf(out, n, "%s", s_name); }

// The task of audio.c: 240 frames whenever they are due, music or silence
static void playback(void *arg)
{
    static int32_t pcm[480];
    double at = s_now, phase = 0;
    for (;;) {
        for (int i = 0; i < 240; i++, phase += 2 * M_PI * 440 / A.dac_rate) pcm[2 * i] = pcm[2 * i + 1] = A.airplay ? (int32_t)(1e9 * sin(phase)) : 0;
        phase = fmod(phase, 2 * M_PI);
        bt_send_write(pcm, 240, A.dac_rate);
        if (A.airplay && !A.dac_silent) A.aloud = true;
        at += 240e6 / A.dac_rate;
        wait_for(NULL, NULL, (int64_t)at);
    }
}

// ---- codecs: frames of the right size that say how loud they are and how many there were ----------

typedef struct { bool aac; int ch, rate, frames, bytes; } coder_t;
static int s_coders;

static esp_audio_err_t coder_new(void **out, coder_t c)
{
    *(coder_t **)out = malloc(sizeof(c));
    **(coder_t **)out = c;
    s_coders++;
    return ESP_AUDIO_ERR_OK;
}
static void coder_free(void *c) { s_coders--; free(c); }

static int sbc_bytes(const esp_sbc_enc_config_t *c)
{
    const int s = c->sub_bands_num, b = c->block_length, p = c->bitpool;
    return c->ch_mode == ESP_SBC_CH_MODE_MONO ? 4 + s / 2 + (b * p + 7) / 8 : c->ch_mode == ESP_SBC_CH_MODE_DUAL ? 4 + s + (2 * b * p + 7) / 8
         : 4 + s + ((c->ch_mode == ESP_SBC_CH_MODE_JOINT_STEREO ? s : 0) + b * p + 7) / 8;
}
esp_audio_err_t esp_sbc_enc_open(void *cfg, uint32_t n, void **out)
{
    const esp_sbc_enc_config_t *c = cfg;
    FAIL_IF(n != sizeof(*c) || c->bitpool < 2 || c->bitpool > 53 || c->sample_rate != 44100, "SBC encoder, bitpool %d", c->bitpool);
    return coder_new(out, (coder_t) {.ch = c->ch_mode == ESP_SBC_CH_MODE_MONO ? 1 : 2, .rate = c->sample_rate,
                                     .frames = c->block_length * c->sub_bands_num, .bytes = sbc_bytes(c)});
}
static esp_audio_err_t frame_size(void *enc, int *in, int *out)
{
    const coder_t *c = enc;
    *in = c->frames * c->ch * 2;
    *out = c->bytes;
    return ESP_AUDIO_ERR_OK;
}
esp_audio_err_t esp_sbc_enc_get_frame_size(void *enc, int *in, int *out) { return frame_size(enc, in, out); }

static void put_frame(uint8_t *to, bool aac, int bytes, int frames, int peak)
{
    memset(to, 0x55, bytes);
    to[0] = aac ? 0xaa : 0x9c;
    to[1] = bytes >> 8, to[2] = bytes;
    to[3] = frames / 8;               // 1024 becomes 128
    to[4] = peak >> 8, to[5] = peak;
}
static esp_audio_err_t encode(void *enc, esp_audio_enc_in_frame_t *in, esp_audio_enc_out_frame_t *out)
{
    const coder_t *c = enc;
    int peak = 0;
    FAIL_IF((int)in->len != c->frames * c->ch * 2, "encoder gets %d bytes", (int)in->len);
    for (uint32_t i = 0; i < in->len / 2; i++) peak = abs(((int16_t *)in->buffer)[i]) > peak ? abs(((int16_t *)in->buffer)[i]) : peak;
    const int bytes = c->bytes;
    if ((int)out->len < bytes) return ESP_AUDIO_ERR_BUFF_NOT_ENOUGH;
    put_frame(out->buffer, c->aac, bytes, c->frames, peak);
    out->encoded_bytes = bytes;
    return ESP_AUDIO_ERR_OK;
}
esp_audio_err_t esp_sbc_enc_process(void *e, esp_audio_enc_in_frame_t *in, esp_audio_enc_out_frame_t *out) { return encode(e, in, out); }
void esp_sbc_enc_close(void *e) { FAIL_IF(((coder_t *)e)->aac, "closed as the other codec"); coder_free(e); }

esp_audio_err_t esp_aac_dec_open(void *cfg, uint32_t n, void **out)
{
    const esp_aac_dec_cfg_t *c = cfg;
    FAIL_IF(!c->no_adts_header || c->bits_per_sample != 16, "AAC decoder");
    return coder_new(out, (coder_t) {.aac = true, .ch = c->channel, .rate = c->sample_rate});
}
esp_audio_err_t esp_sbc_dec_open(void *cfg, uint32_t n, void **out) { return coder_new(out, (coder_t) {.ch = ((esp_sbc_dec_cfg_t *)cfg)->ch_num}); }
static esp_audio_err_t decode(void *dec, esp_audio_dec_in_raw_t *in, esp_audio_dec_out_frame_t *out)
{
    const coder_t *c = dec;
    const uint8_t *b = in->buffer;
    const int bytes = in->len < 6 ? 0 : b[1] << 8 | b[2], frames = in->len < 6 ? 0 : b[3] * 8;
    in->consumed = 0;
    if (in->len < 6 || b[0] != (c->aac ? 0xaa : 0x9c) || bytes > (int)in->len) return ESP_AUDIO_ERR_FAIL;
    out->needed_size = frames * c->ch * 2;
    if (out->needed_size > out->len) return ESP_AUDIO_ERR_BUFF_NOT_ENOUGH;
    for (int i = 0; i < frames * c->ch; i++) ((int16_t *)out->buffer)[i] = (i & 32 ? 1 : -1) * (b[4] << 8 | b[5]);
    out->decoded_size = out->needed_size;
    in->consumed = bytes;
    return ESP_AUDIO_ERR_OK;
}
esp_audio_err_t esp_aac_dec_decode(void *d, esp_audio_dec_in_raw_t *in, esp_audio_dec_out_frame_t *out, esp_audio_dec_info_t *info) { return decode(d, in, out); }
esp_audio_err_t esp_sbc_dec_decode(void *d, esp_audio_dec_in_raw_t *in, esp_audio_dec_out_frame_t *out, esp_audio_dec_info_t *info) { return decode(d, in, out); }
esp_audio_err_t esp_aac_dec_close(void *d) { FAIL_IF(!((coder_t *)d)->aac, "closed as the other codec"); coder_free(d); return 0; }
esp_audio_err_t esp_sbc_dec_close(void *d) { FAIL_IF(((coder_t *)d)->aac, "closed as the other codec"); coder_free(d); return 0; }

// ---- devices and the stack ---------------------------------------------------------------------

typedef struct {
    uint8_t addr[6];
    const char *name;
    bool headphones, on, aac, sbc_mono, deaf, eir, has_volume;   // deaf: does not answer the command to start
    int mtu;
} device_t;

static device_t s_phone = {{1, 1, 1, 1, 1, 1}, "Phone", .on = true, .aac = true}, s_phone2 = {{2, 2, 2, 2, 2, 2}, "Other phone", .on = true},
    s_buds = {{3, 3, 3, 3, 3, 3}, "Buds", .headphones = true, .has_volume = true, .on = true, .aac = true, .mtu = 1005},
    s_box = {{4, 4, 4, 4, 4, 4}, "Musikbox für den Garten mit einem sehr langen Namen, der so nicht passt", .headphones = true, .on = true, .mtu = 672, .eir = true},
    s_keyboard = {{5, 5, 5, 5, 5, 5}, "Keyboard", .on = true};
static device_t *const s_devices[] = {&s_phone, &s_phone2, &s_buds, &s_box, &s_keyboard};
#define DEVICES 5

static struct {
    int controller, host, epoch;      // epoch: what was scheduled before the stack went down does not happen
    bool fail_enable;
    esp_bt_gap_cb_t gap;
    esp_a2d_cb_t a2d;
    esp_avrc_ct_cb_t ct;
    esp_avrc_tg_cb_t tg;
    esp_a2d_sink_audio_data_cb_t data;
    bool sink, source, ct_up, tg_up;
    int seps;
    bool connectable, visible, searching;
    device_t *dev, *calling;          // the one connected, or being called
    bool streaming, cmd_pending;
    int conn;
    char name[64];
    esp_a2d_mcc_t mcc;
    // What headphones get
    esp_a2d_audio_buff_t *tx[32];
    int tx_n;
    int64_t stall_until;
    double got;                       // frames
    int got_peak, broken, loud_after; // broken: timestamps that do not go on
    uint32_t stamp;
    bool stamp_valid;
    int calls;                        // how often Aria called somebody
    int key, volume_told, their_volume, asked_again;
} B;
static int s_packets;                 // not freed yet

typedef struct { int64_t at; void (*fn)(device_t *, int); device_t *dev; int n, epoch; } event_t;
static event_t s_events[256];
static int s_event_n;
static struct sim_task *s_stack_task;

static void in_ms(double ms, void (*fn)(device_t *, int), device_t *dev, int n)
{
    if (s_event_n == 256) printf("FAIL    too many events\n"), _exit(1);
    int i = s_event_n++;
    const int64_t at = s_now + (int64_t)(ms * 1000);
    for (; i && s_events[i - 1].at > at; i--) s_events[i] = s_events[i - 1];
    s_events[i] = (event_t) {at, fn, dev, n, B.epoch};
    s_stack_task->notified++;
}

static void stack_task(void *arg)
{
    for (;;) {
        s_stack_task->notified = 0;
        if (!s_event_n || s_events[0].at > s_now) {
            wait_for(notified, s_stack_task, s_event_n ? s_events[0].at : INT64_MAX);
            continue;
        }
        const event_t e = s_events[0];
        memmove(s_events, s_events + 1, --s_event_n * sizeof(s_events[0]));
        if (e.epoch == B.epoch) e.fn(e.dev, e.n);
    }
}

#define UP(what) do { if (B.host != ESP_BLUEDROID_STATUS_ENABLED) { FAIL_IF(true, "%s without the stack", what); return ESP_ERR_INVALID_STATE; } } while (0)

static int bond(const uint8_t *addr)
{
    for (int i = 0; i < s_flash->bond_n; i++) {
        if (!memcmp(s_flash->bonds[i].addr, addr, 6)) return i;
    }
    return -1;
}

static void media_ack(device_t *d, int n)      // n: command, + 100 if it failed
{
    B.cmd_pending = false;
    if (n == ESP_A2D_MEDIA_CTRL_START || n == ESP_A2D_MEDIA_CTRL_SUSPEND) {
        B.streaming = n == ESP_A2D_MEDIA_CTRL_START;
        B.stamp_valid = false;
        esp_a2d_cb_param_t p = {.audio_stat.state = B.streaming ? ESP_A2D_AUDIO_STATE_STARTED : ESP_A2D_AUDIO_STATE_SUSPEND};
        if (rnd(2)) B.a2d(ESP_A2D_AUDIO_STATE_EVT, &p);
    }
    esp_a2d_cb_param_t p = {.media_ctrl_stat = {.cmd = n % 100, .status = n < 100 ? ESP_A2D_MEDIA_CTRL_ACK_SUCCESS : ESP_A2D_MEDIA_CTRL_ACK_FAILURE}};
    B.a2d(ESP_A2D_MEDIA_CTRL_ACK_EVT, &p);
}
static void media_busy(device_t *d, int n)
{
    esp_a2d_cb_param_t p = {.media_ctrl_stat = {.cmd = n, .status = ESP_A2D_MEDIA_CTRL_ACK_BUSY}};
    B.a2d(ESP_A2D_MEDIA_CTRL_ACK_EVT, &p);
}
esp_err_t esp_a2d_media_ctrl(esp_a2d_media_ctrl_t cmd)
{
    UP("media control");
    if (B.cmd_pending) {
        in_ms(1, media_busy, NULL, cmd);
        return ESP_OK;
    }
    B.cmd_pending = true;
    const bool ok = B.dev && !B.calling;
    if (ok && B.dev->deaf && cmd == ESP_A2D_MEDIA_CTRL_START) B.cmd_pending = false;   // lost on the way
    else in_ms(cmd == ESP_A2D_MEDIA_CTRL_CHECK_SRC_RDY ? 1 : 60, media_ack, B.dev, cmd + (ok ? 0 : 100));
    return ESP_OK;
}

// Packets for the headphones, one after the other
static void air(device_t *d, int n)
{
    if (!B.tx_n) return;
    if (s_now < B.stall_until) {
        in_ms((B.stall_until - s_now) / 1e3, air, d, 0);
        return;
    }
    esp_a2d_audio_buff_t *p = B.tx[0];
    memmove(B.tx, B.tx + 1, --B.tx_n * sizeof(B.tx[0]));
    int at = 0, frames = 0, count = 0;
    while (at < p->data_len) {
        const uint8_t *f = p->data + at;
        const int bytes = f[1] << 8 | f[2], peak = f[4] << 8 | f[5];
        FAIL_IF(f[0] != (B.mcc.type == ESP_A2D_MCT_M24 ? 0xaa : 0x9c) || !bytes, "headphones get rubbish");
        if (!bytes) break;
        if (peak > B.got_peak) B.got_peak = peak;
        at += bytes;
        frames += f[3] * 8;
        count++;
    }
    FAIL_IF(at != p->data_len || count != p->number_frame, "a packet with %d frames says %d", count, p->number_frame);
    if (B.stamp_valid && p->timestamp != B.stamp) B.broken++;
    B.stamp = p->timestamp + frames;
    B.stamp_valid = true;
    B.got += frames;
    in_ms(p->data_len * 8 / 1200.0, air, d, 0);
    esp_a2d_audio_buff_free(p);
}
esp_a2d_audio_buff_t *esp_a2d_audio_buff_alloc(uint16_t size)
{
    if (B.host != ESP_BLUEDROID_STATUS_ENABLED) return NULL;
    esp_a2d_audio_buff_t *p = calloc(1, sizeof(*p) + size);
    p->buff_size = size;
    p->data = (uint8_t *)(p + 1);
    s_packets++;
    return p;
}
void esp_a2d_audio_buff_free(esp_a2d_audio_buff_t *p) { s_packets--; free(p); }
esp_err_t esp_a2d_source_audio_data_send(esp_a2d_conn_hdl_t conn, esp_a2d_audio_buff_t *p)
{
    if (B.host != ESP_BLUEDROID_STATUS_ENABLED || !B.source || !B.streaming) return ESP_ERR_INVALID_STATE;
    if (!B.dev || conn != B.conn) return ESP_FAIL;
    FAIL_IF(p->data_len + (B.mcc.type == ESP_A2D_MCT_M24 ? 15 : 1) > B.dev->mtu, "a packet of %d bytes, %d are possible", p->data_len, B.dev->mtu);
    if (B.tx_n > 27) return ESP_FAIL;
    B.tx[B.tx_n++] = p;
    if (B.tx_n == 1) in_ms(3, air, B.dev, 0);
    return ESP_OK;
}

static void remote_state(device_t *d, int on)
{
    esp_avrc_ct_cb_param_t c = {.conn_stat.connected = on};
    esp_avrc_tg_cb_param_t t = {.conn_stat.connected = on};
    if (B.ct_up) B.ct(ESP_AVRC_CT_CONNECTION_STATE_EVT, &c);
    if (B.tg_up) B.tg(ESP_AVRC_TG_CONNECTION_STATE_EVT, &t);
}

static void a2dp_state(device_t *d, esp_a2d_connection_state_t state)
{
    esp_a2d_cb_param_t p = {.conn_stat = {.state = state, .conn_hdl = B.conn, .audio_mtu = d->mtu}};
    memcpy(p.conn_stat.remote_bda, d->addr, 6);
    B.a2d(ESP_A2D_CONNECTION_STATE_EVT, &p);
}

static void ringing(device_t *d, int n) { a2dp_state(d, ESP_A2D_CONNECTION_STATE_CONNECTING); }

static void closed(device_t *d, int n)
{
    if (B.dev != d) return;
    B.dev = NULL;
    B.streaming = B.cmd_pending = false;
    while (B.tx_n) esp_a2d_audio_buff_free(B.tx[--B.tx_n]);
    const bool first = rnd(2);
    if (first) remote_state(d, 0);
    a2dp_state(d, ESP_A2D_CONNECTION_STATE_DISCONNECTED);
    if (!first) remote_state(d, 0);
}

static void agree_on(device_t *d)
{
    memset(&B.mcc, 0, sizeof(B.mcc));
    if (d->aac && B.sink) {
        B.mcc.type = ESP_A2D_MCT_M24;
        B.mcc.cie.m24_info = (esp_a2d_cie_m24_t) {.obj_type = ESP_A2D_M24_CIE_OBJ_TYPE_2_AAC_LC, .samp_freq1 = ESP_A2D_M24_CIE_SF1_44K,
                                                  .ch = ESP_A2D_M24_CIE_CH_2, .vbr = 1, .br1 = 256000 >> 16, .br2 = 256000 >> 8 & 255, .br3 = 0};
    } else {
        B.mcc.type = ESP_A2D_MCT_SBC;
        B.mcc.cie.sbc_info = (esp_a2d_cie_sbc_t) {.samp_freq = ESP_A2D_SBC_CIE_SF_44K, .block_len = ESP_A2D_SBC_CIE_BLOCK_LEN_16,
            .ch_mode = d->sbc_mono ? ESP_A2D_SBC_CIE_CH_MODE_MONO : ESP_A2D_SBC_CIE_CH_MODE_JOINT_STEREO,
            .num_subbands = ESP_A2D_SBC_CIE_NUM_SUBBANDS_8, .alloc_mthd = ESP_A2D_SBC_CIE_ALLOC_MTHD_LOUDNESS, .min_bitpool = 2, .max_bitpool = d->sbc_mono ? 31 : 53};
    }
    esp_a2d_cb_param_t p = {.audio_cfg.mcc = B.mcc};
    B.a2d(ESP_A2D_AUDIO_CFG_EVT, &p);
}

static void opened(device_t *d, int n)
{
    B.calling = NULL;
    if (!d->on || B.dev) {
        a2dp_state(d, ESP_A2D_CONNECTION_STATE_DISCONNECTED);
        return;
    }
    if (bond(d->addr) < 0) {
        memcpy(s_flash->bonds[s_flash->bond_n++].addr, d->addr, 6);
        esp_bt_gap_cb_param_t p = {.auth_cmpl.stat = ESP_BT_STATUS_SUCCESS};
        memcpy(p.auth_cmpl.bda, d->addr, 6);
        B.gap(ESP_BT_GAP_AUTH_CMPL_EVT, &p);
    }
    B.dev = d;
    B.conn++;
    B.got = B.got_peak = B.broken = 0;
    const bool first = rnd(2), before = rnd(2);
    if (first) remote_state(d, 1);
    if (before) agree_on(d);
    a2dp_state(d, ESP_A2D_CONNECTION_STATE_CONNECTED);
    if (!before && B.dev == d) agree_on(d);
    if (!first && B.dev == d) remote_state(d, 1);
}

// A device calls Aria. Returns whether it gets an answer.
static bool calls(device_t *d)
{
    if (!B.connectable || B.dev || B.calling || B.host != ESP_BLUEDROID_STATUS_ENABLED) return false;
    B.calling = d;
    in_ms(1, ringing, d, 0);
    in_ms(400, opened, d, 0);
    sleep_s(1);
    return true;
}
static void goes(device_t *d)         // switched off, or out of reach
{
    d->on = false;
    if (B.dev == d) in_ms(1, closed, d, 0);
    sleep_s(0.1);
}

static void busy(device_t *d, int n) { a2dp_state(d, ESP_A2D_CONNECTION_STATE_DISCONNECTED); }

static esp_err_t call(const uint8_t *addr, bool source)
{
    UP("connect");
    FAIL_IF(!source || !B.source, "calls in the wrong role");
    FAIL_IF(B.searching, "calls while searching");
    B.calls++;
    for (int i = 0; i < DEVICES; i++) {
        if (memcmp(s_devices[i]->addr, addr, 6)) continue;
        if (B.dev || B.calling) {     // somebody else was faster
            in_ms(20, busy, s_devices[i], 0);
            return ESP_OK;
        }
        B.calling = s_devices[i];
        in_ms(1, ringing, s_devices[i], 0);
        in_ms(s_devices[i]->on ? 1200 : 5120, opened, s_devices[i], 0);
        return ESP_OK;
    }
    FAIL_IF(true, "calls nobody");
    return ESP_FAIL;
}
static esp_err_t hang_up(const uint8_t *addr)
{
    // The real stack does not go down in the middle of one of its own callbacks; here it may, and says no like the real one
    if (s_cur == s_stack_task && B.host != ESP_BLUEDROID_STATUS_ENABLED) return ESP_ERR_INVALID_STATE;
    UP("disconnect");
    if (B.dev && !memcmp(B.dev->addr, addr, 6)) in_ms(100, closed, B.dev, 0);
    return ESP_OK;
}
esp_err_t esp_a2d_source_connect(esp_bd_addr_t a) { return call(a, true); }
esp_err_t esp_a2d_source_disconnect(esp_bd_addr_t a) { return hang_up(a); }
esp_err_t esp_a2d_sink_disconnect(esp_bd_addr_t a) { return hang_up(a); }

static void profile_event(device_t *d, int n)
{
    esp_a2d_cb_param_t a = {.a2d_prof_stat.init_state = ESP_A2D_DEINIT_SUCCESS};
    esp_avrc_ct_cb_param_t c = {.avrc_ct_init_stat.state = ESP_AVRC_DEINIT_SUCCESS};
    esp_avrc_tg_cb_param_t t = {.avrc_tg_init_stat.state = ESP_AVRC_DEINIT_SUCCESS};
    if (n == 0) B.a2d(ESP_A2D_PROF_STATE_EVT, &a);
    if (n == 1) B.ct(ESP_AVRC_CT_PROF_STATE_EVT, &c);
    if (n == 2) B.tg(ESP_AVRC_TG_PROF_STATE_EVT, &t);
}
esp_err_t esp_a2d_register_callback(esp_a2d_cb_t f) { UP("a2dp"); B.a2d = f; return ESP_OK; }
esp_err_t esp_a2d_sink_register_audio_data_callback(esp_a2d_sink_audio_data_cb_t f) { UP("sink"); B.data = f; return ESP_OK; }
esp_err_t esp_a2d_sink_init(void) { UP("sink"); FAIL_IF(B.source || !B.ct_up || !B.tg_up, "order of profiles"); B.sink = true; B.seps = 0; return ESP_OK; }
esp_err_t esp_a2d_source_init(void) { UP("source"); FAIL_IF(B.sink || !B.ct_up || !B.tg_up, "order of profiles"); B.source = true; B.seps = 0; return ESP_OK; }
static esp_err_t a2d_down(bool *which)
{
    UP("a2dp");
    if (!*which) return ESP_ERR_INVALID_STATE;
    FAIL_IF(B.dev, "goes down with a connection, which crashes the real stack");
    if (B.dev) closed(B.dev, 0);
    *which = false;
    in_ms(80, profile_event, NULL, 0);
    return ESP_OK;
}
esp_err_t esp_a2d_sink_deinit(void) { return a2d_down(&B.sink); }
esp_err_t esp_a2d_source_deinit(void) { return a2d_down(&B.source); }
static esp_err_t sep(uint8_t id, const esp_a2d_mcc_t *mcc)
{
    FAIL_IF(id != B.seps || mcc->type != (id || B.source ? ESP_A2D_MCT_SBC : ESP_A2D_MCT_M24), "endpoint %d", id);
    const uint8_t *cie = (const uint8_t *)&mcc->cie;
    if (id == 0 && B.sink) FAIL_IF(cie[0] & 0x1f, "AAC object types %02x", cie[0]);   // on the air: 0x80 and 0x40 in the first byte
    B.seps++;
    return ESP_OK;
}
esp_err_t esp_a2d_sink_register_stream_endpoint(uint8_t id, const esp_a2d_mcc_t *m) { UP("endpoint"); FAIL_IF(!B.sink, "endpoint first"); return sep(id, m); }
esp_err_t esp_a2d_source_register_stream_endpoint(uint8_t id, const esp_a2d_mcc_t *m) { UP("endpoint"); FAIL_IF(!B.source, "endpoint first"); return sep(id, m); }
esp_err_t esp_a2d_sink_set_delay_value(uint16_t v) { UP("delay"); return ESP_OK; }

esp_err_t esp_avrc_ct_register_callback(esp_avrc_ct_cb_t f) { UP("ct"); B.ct = f; return ESP_OK; }
esp_err_t esp_avrc_tg_register_callback(esp_avrc_tg_cb_t f) { UP("tg"); B.tg = f; return ESP_OK; }
esp_err_t esp_avrc_ct_init(void) { UP("ct"); B.ct_up = true; return ESP_OK; }
esp_err_t esp_avrc_tg_init(void) { UP("tg"); B.tg_up = true; return ESP_OK; }
esp_err_t esp_avrc_ct_deinit(void) { UP("ct"); if (!B.ct_up) return ESP_FAIL; B.ct_up = false; in_ms(5, profile_event, NULL, 1); return ESP_OK; }
esp_err_t esp_avrc_tg_deinit(void) { UP("tg"); if (!B.tg_up) return ESP_FAIL; B.tg_up = false; in_ms(5, profile_event, NULL, 2); return ESP_OK; }
bool esp_avrc_psth_bit_mask_operation(esp_avrc_bit_mask_op_t op, esp_avrc_psth_bit_mask_t *m, esp_avrc_pt_cmd_t c) { return true; }
bool esp_avrc_rn_evt_bit_mask_operation(esp_avrc_bit_mask_op_t op, esp_avrc_rn_evt_cap_mask_t *m, esp_avrc_rn_event_ids_t e)
{
    if (op == ESP_AVRC_BIT_MASK_OP_SET) m->bits |= 1 << e;
    return op != ESP_AVRC_BIT_MASK_OP_TEST || m->bits & 1 << e;
}
esp_err_t esp_avrc_tg_set_psth_cmd_filter(esp_avrc_psth_filter_t f, const esp_avrc_psth_bit_mask_t *m) { UP("filter"); return ESP_OK; }
esp_err_t esp_avrc_tg_set_rn_evt_cap(const esp_avrc_rn_evt_cap_mask_t *m) { UP("capability"); return ESP_OK; }
esp_err_t esp_avrc_tg_send_rn_rsp(esp_avrc_rn_event_ids_t e, esp_avrc_rn_rsp_t r, esp_avrc_rn_param_t *p) { UP("volume"); B.volume_told = p->volume; return ESP_OK; }

// The phone's answers
static bool s_phone_playing;
static void answers(device_t *d, int n)
{
    if (!B.dev || !B.ct_up) return;
    if (n == 0) {
        esp_avrc_ct_cb_param_t p = {.get_rn_caps_rsp.evt_set.bits = 1 << ESP_AVRC_RN_TRACK_CHANGE | 1 << ESP_AVRC_RN_PLAY_STATUS_CHANGE};
        if (B.dev->headphones) p.get_rn_caps_rsp.evt_set.bits = B.dev->has_volume ? 1 << ESP_AVRC_RN_VOLUME_CHANGE : 0;
        B.ct(ESP_AVRC_CT_GET_RN_CAPABILITIES_RSP_EVT, &p);
    } else if (n == 1) {
        static const struct { int id; const char *text; int len; } meta[] = {{ESP_AVRC_MD_ATTR_TITLE, "So What", 7}, {ESP_AVRC_MD_ATTR_ARTIST, "Miles Davis", 11}, {ESP_AVRC_MD_ATTR_ALBUM, NULL, 0}};
        for (int i = 0; i < 3; i++) {
            esp_avrc_ct_cb_param_t p = {.meta_rsp = {.attr_id = meta[i].id, .attr_text = (uint8_t *)meta[i].text, .attr_length = meta[i].len}};
            B.ct(ESP_AVRC_CT_METADATA_RSP_EVT, &p);
        }
    } else {
        esp_avrc_ct_cb_param_t p = {.play_status_rsp = {.song_length = 545000, .song_position = 60000, .play_status = s_phone_playing ? ESP_AVRC_PLAYBACK_PLAYING : ESP_AVRC_PLAYBACK_PAUSED}};
        B.ct(ESP_AVRC_CT_PLAY_STATUS_RSP_EVT, &p);
    }
}
static void phone_says(bool playing)
{
    s_phone_playing = playing;
    esp_avrc_ct_cb_param_t p = {.change_ntf = {.event_id = ESP_AVRC_RN_PLAY_STATUS_CHANGE, .event_parameter.playback = playing ? ESP_AVRC_PLAYBACK_PLAYING : ESP_AVRC_PLAYBACK_PAUSED}};
    B.ct(ESP_AVRC_CT_CHANGE_NOTIFY_EVT, &p);
}
esp_err_t esp_avrc_ct_send_get_rn_capabilities_cmd(uint8_t l) { UP("ct"); in_ms(30, answers, NULL, 0); return ESP_OK; }
static void their_volume(device_t *d, int volume)
{
    B.their_volume = volume;
    esp_avrc_ct_cb_param_t p = {.change_ntf = {.event_id = ESP_AVRC_RN_VOLUME_CHANGE, .event_parameter.volume = volume}};
    if (B.dev == d && B.ct_up) B.ct(ESP_AVRC_CT_CHANGE_NOTIFY_EVT, &p);
}
static void volume_taken(device_t *d, int volume)
{
    if (B.dev != d || !B.ct_up) return;
    const int before = B.their_volume;
    esp_avrc_ct_cb_param_t p = {.set_volume_rsp.volume = volume & ~7};
    B.ct(ESP_AVRC_CT_SET_ABSOLUTE_VOLUME_RSP_EVT, &p);
    their_volume(d, before);          // some tell an old one and their rounded one
    their_volume(d, volume & ~7);
    B.their_volume = volume;
}
esp_err_t esp_avrc_ct_send_set_absolute_volume_cmd(uint8_t l, uint8_t volume)
{
    UP("ct");
    if (!B.dev) return ESP_FAIL;
    FAIL_IF(!B.dev->headphones || !B.dev->has_volume || volume > 127, "sets a volume that is not there");
    in_ms(40, volume_taken, B.dev, volume);
    return ESP_OK;
}
esp_err_t esp_avrc_ct_send_metadata_cmd(uint8_t l, uint8_t m) { UP("ct"); in_ms(30, answers, NULL, 1); return ESP_OK; }
esp_err_t esp_avrc_ct_send_get_play_status_cmd(uint8_t l) { UP("ct"); in_ms(30, answers, NULL, 2); return ESP_OK; }
esp_err_t esp_avrc_ct_send_register_notification_cmd(uint8_t l, uint8_t e, uint32_t p) { UP("ct"); return ESP_OK; }
esp_err_t esp_avrc_ct_send_passthrough_cmd(uint8_t l, uint8_t k, uint8_t s) { UP("ct"); if (s == ESP_AVRC_PT_CMD_STATE_PRESSED) B.key = k; return ESP_OK; }

static void search_result(device_t *d, int n)
{
    if (!B.searching) return;
    uint32_t cod = d->headphones ? 0x240404 : d == &s_keyboard ? 0x002540 : 0x5a020c;
    esp_bt_gap_dev_prop_t prop[2] = {{.type = ESP_BT_GAP_DEV_PROP_COD, .len = 4, .val = &cod},
                                     {.type = d->eir ? ESP_BT_GAP_DEV_PROP_EIR : ESP_BT_GAP_DEV_PROP_BDNAME, .len = strlen(d->name), .val = (void *)d->name}};
    esp_bt_gap_cb_param_t p = {.disc_res = {.num_prop = 2, .prop = prop}};
    memcpy(p.disc_res.bda, d->addr, 6);
    B.gap(ESP_BT_GAP_DISC_RES_EVT, &p);
}
static void search_state(device_t *d, int on)
{
    if (B.searching == on && !on) return;
    B.searching = on;
    esp_bt_gap_cb_param_t p = {.disc_st_chg.state = on ? ESP_BT_GAP_DISCOVERY_STARTED : ESP_BT_GAP_DISCOVERY_STOPPED};
    B.gap(ESP_BT_GAP_DISC_STATE_CHANGED_EVT, &p);
}
uint8_t *esp_bt_gap_resolve_eir_data(uint8_t *eir, esp_bt_eir_type_t type, uint8_t *len)
{
    if (type != ESP_BT_EIR_TYPE_SHORT_LOCAL_NAME) return NULL;
    *len = strlen((char *)eir);
    return eir;
}
esp_err_t esp_bt_gap_start_discovery(esp_bt_inq_mode_t m, uint8_t len, uint8_t n)
{
    UP("search");
    in_ms(5, search_state, NULL, 1);
    for (int i = 0; i < DEVICES; i++) {
        if (s_devices[i]->on && B.dev != s_devices[i]) in_ms(500 + rnd(8000), search_result, s_devices[i], 0);
    }
    in_ms(len * 1280, search_state, NULL, 0);
    return ESP_OK;
}
esp_err_t esp_bt_gap_cancel_discovery(void) { UP("search"); in_ms(20, search_state, NULL, 0); return ESP_OK; }
esp_err_t esp_bt_gap_register_callback(esp_bt_gap_cb_t f) { UP("gap"); B.gap = f; return ESP_OK; }
esp_err_t esp_bt_gap_set_scan_mode(esp_bt_connection_mode_t c, esp_bt_discovery_mode_t d) { UP("scan mode"); B.connectable = c == ESP_BT_CONNECTABLE; B.visible = d == ESP_BT_GENERAL_DISCOVERABLE; return ESP_OK; }
esp_err_t esp_bt_gap_set_cod(esp_bt_cod_t c, esp_bt_cod_mode_t m) { UP("cod"); return ESP_OK; }
esp_err_t esp_bt_gap_set_pin(esp_bt_pin_type_t t, uint8_t n, esp_bt_pin_code_t c) { UP("pin"); return ESP_OK; }
esp_err_t esp_bt_gap_pin_reply(esp_bd_addr_t a, bool ok, uint8_t n, esp_bt_pin_code_t c) { UP("pin"); return ESP_OK; }
esp_err_t esp_bt_gap_set_security_param(esp_bt_sp_param_t t, void *v, uint8_t n) { UP("security"); return ESP_OK; }
esp_err_t esp_bt_gap_set_device_name(const char *n) { UP("name"); snprintf(B.name, sizeof(B.name), "%s", n); return ESP_OK; }
static void remote_name(device_t *d, int n)
{
    if (B.dev != d) return;
    esp_bt_gap_cb_param_t p = {.read_rmt_name.stat = ESP_BT_STATUS_SUCCESS};
    memcpy(p.read_rmt_name.bda, d->addr, 6);
    snprintf((char *)p.read_rmt_name.rmt_name, sizeof(p.read_rmt_name.rmt_name), "%s", d->name);
    B.gap(ESP_BT_GAP_READ_REMOTE_NAME_EVT, &p);
}
esp_err_t esp_bt_gap_read_remote_name(esp_bd_addr_t a) { UP("name"); if (B.dev) in_ms(200, remote_name, B.dev, 0); return ESP_OK; }
esp_err_t esp_bt_gap_remove_bond_device(esp_bd_addr_t a)
{
    UP("bond");
    const int i = bond(a);
    if (i >= 0) memmove(&s_flash->bonds[i], &s_flash->bonds[i + 1], (--s_flash->bond_n - i) * sizeof(bond_t));
    return ESP_OK;
}
esp_err_t esp_bt_gap_get_bond_device_list(int *n, esp_bd_addr_t *list)
{
    UP("bonds");
    if (*n > s_flash->bond_n) *n = s_flash->bond_n;
    memcpy(list, s_flash->bonds, *n * 6);
    return ESP_OK;
}

esp_err_t esp_bluedroid_init_with_cfg(esp_bluedroid_config_t *c) { FAIL_IF(B.host || B.controller != 2, "host too early"); B.host = ESP_BLUEDROID_STATUS_INITIALIZED; return ESP_OK; }
esp_err_t esp_bluedroid_enable(void) { FAIL_IF(B.host != ESP_BLUEDROID_STATUS_INITIALIZED, "host"); vTaskDelay(200); B.host = ESP_BLUEDROID_STATUS_ENABLED; return ESP_OK; }
esp_err_t esp_bluedroid_disable(void)
{
    UP("disable");
    FAIL_IF(B.sink || B.source || B.ct_up || B.tg_up, "goes down before its profiles");
    vTaskDelay(100);
    while (B.tx_n) esp_a2d_audio_buff_free(B.tx[--B.tx_n]);
    B.host = ESP_BLUEDROID_STATUS_INITIALIZED;
    B.epoch++;
    B.dev = B.calling = NULL;
    B.connectable = B.visible = B.searching = B.streaming = B.cmd_pending = false;
    return ESP_OK;
}
esp_err_t esp_bluedroid_deinit(void) { FAIL_IF(B.host != ESP_BLUEDROID_STATUS_INITIALIZED, "host"); B.host = 0; return ESP_OK; }
esp_bluedroid_status_t esp_bluedroid_get_status(void) { return B.host; }
esp_err_t esp_bt_controller_mem_release(esp_bt_mode_t m) { return ESP_OK; }
esp_err_t esp_bt_controller_init(esp_bt_controller_config_t *c) { FAIL_IF(!s_shared, "Wi-Fi does not share the antenna yet"); FAIL_IF(B.controller, "controller"); B.controller = 1; return ESP_OK; }
esp_err_t esp_bt_controller_deinit(void) { FAIL_IF(B.controller != 1 || B.host, "controller"); B.controller = 0; return ESP_OK; }
esp_err_t esp_bt_controller_enable(esp_bt_mode_t m) { if (B.fail_enable) return ESP_FAIL; FAIL_IF(B.controller != 1, "controller"); B.controller = 2; return ESP_OK; }
esp_err_t esp_bt_controller_disable(void) { FAIL_IF(B.controller != 2 || B.host, "controller"); B.controller = 1; return ESP_OK; }
esp_bt_controller_status_t esp_bt_controller_get_status(void) { return B.controller; }

#if CONFIG_ARIA_RADIO                  // an ESP32 as the radio, in the place of bt_radio.c
static struct { bool missing, lost; int revived, prepare_ms, prepared; } R = {.prepare_ms = 800};

bool bt_radio_there(void) { return !R.missing; }
void bt_radio_prepare(void) { FAIL_IF(B.controller || R.prepared++, "prepared while in use, or twice"); vTaskDelay(R.prepare_ms); }
esp_err_t bt_radio_up(void) { FAIL_IF(B.controller, "radio is up already"); vTaskDelay(700); if (B.fail_enable) return ESP_FAIL; B.controller = 2; return ESP_OK; }
void bt_radio_down(void) { FAIL_IF(B.host, "radio taken away under the stack"); B.controller = 0; R.lost = false; }
bool bt_radio_lost(void) { return R.lost; }
void bt_radio_revive(void) { FAIL_IF(!R.lost || B.host != ESP_BLUEDROID_STATUS_ENABLED, "revived without need"); vTaskDelay(700); R.lost = false; R.revived++; }
void bt_radio_avoid_wifi(void) { FAIL_IF(B.host != ESP_BLUEDROID_STATUS_ENABLED, "Wi-Fi channel without the stack"); }
const char *bt_radio_note(void) { return ""; }

// It starts again by itself: whoever was connected is gone, and nobody tells the stack
static void radio_crashes(void)
{
    if (B.host != ESP_BLUEDROID_STATUS_ENABLED || R.lost) return;
    R.lost = true;
    B.epoch++;
    B.dev = B.calling = NULL;
    B.streaming = B.searching = B.cmd_pending = false;
    bluetooth_wake();
}
#endif

// A phone sends sound for some seconds, one packet after the other
static void phone_state(bool on)
{
    B.streaming = on;
    esp_a2d_cb_param_t p = {.audio_stat.state = on ? ESP_A2D_AUDIO_STATE_STARTED : ESP_A2D_AUDIO_STATE_SUSPEND};
    B.a2d(ESP_A2D_AUDIO_STATE_EVT, &p);
}
static void phone_sends(double seconds, int peak, int rate)
{
    const bool aac = B.mcc.type == ESP_A2D_MCT_M24;
    const int64_t end = s_now + (int64_t)(seconds * 1e6);
    double at = s_now;
    while (s_now < end && B.dev && B.sink) {
        const int count = aac ? 1 : 6, bytes = aac ? 700 : 119, frames = aac ? 1024 : 128;
        esp_a2d_audio_buff_t *p = esp_a2d_audio_buff_alloc(count * bytes);
        p->data_len = count * bytes;
        p->number_frame = count;
        for (int i = 0; i < count; i++) put_frame(p->data + i * bytes, aac, bytes, frames, peak);
        B.data(B.conn, p);
        at += count * frames * 1e6 / rate;
        wait_for(NULL, NULL, (int64_t)at);
    }
}

// ---- looking at Aria from outside ----------------------------------------------------------

static const char *field(const char *name)
{
    static char json[700], value[80];
    const int n = bluetooth_json(json, sizeof(json));
    FAIL_IF(n > 450 || json[n - 1] != ',', "/status: %d bytes", n);
    char key[40];
    snprintf(key, sizeof(key), "\"%s\":", name);
    const char *p = strstr(json, key);
    if (!p) return "?";
    p += strlen(key);
    const bool text = *p == '"';
    p += text;
    snprintf(value, sizeof(value), "%.*s", (int)strcspn(p, text ? "\"" : ",}"), p);
    return value;
}
static bool is(const char *name, const char *value) { return !strcmp(field(name), value); }
static bool reaches(const char *state, double seconds)
{
    for (const int64_t end = s_now + (int64_t)(seconds * 1e6); s_now < end; sleep_s(0.05)) {
        if (is("state", state)) return sleep_s(0.1), true;
    }
    return false;
}
static const char *who(void) { static char name[64]; bluetooth_device(name, sizeof(name)); return name; }
static int volume(void) { return s_flash->volume; }

// Everything given back after turning Bluetooth off
static void all_clean(void)
{
    bluetooth_set_enabled(false);
    CHECK(reaches("off", 10) && !B.controller && !B.host && !s_packets && !s_coders && !s_shared && !A.dac_silent,
          "off: everything given back (%d packets, %d coders), the speaker sounds", s_packets, s_coders);
}

// Power on; a scenario runs, then the power goes. Flash stays.
static struct flash *new_flash(void)
{
    struct flash *f = mmap(NULL, sizeof(*f), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    f->volume = 70;
    return f;
}
static int power(void (*scenario)(void))
{
    fflush(stdout);
    const pid_t child = fork();
    if (!child) {
        pthread_mutex_lock(&s_big);
        pthread_cond_init(&s_tasks[0].go, NULL);
        xTaskCreatePinnedToCore(stack_task, "", 0, NULL, 0, &s_stack_task, 0);
        xTaskCreatePinnedToCore(playback, "", 0, NULL, 0, NULL, 0);
        FAIL_IF(bluetooth_start() != ESP_OK, "does not start");
        scenario();
        fflush(stdout);
        _exit(s_failed > 100 ? 100 : s_failed);
    }
    int status;
    waitpid(child, &status, 0);
    if (!WIFEXITED(status)) printf("FAIL    it crashed\n");
    return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
}

// ---- what happens ----------------------------------------------------------------------------

static void turn_on(void)
{
    bluetooth_set_enabled(true);
    CHECK(reaches("waiting", 5), "on");
    sleep_s(0.5);
}
static void pair_phone(void)
{
    turn_on();
    calls(&s_phone);
    CHECK(is("state", "connected") && !strcmp(who(), "Phone"), "a phone pairs and is connected: \"%s\"", who());
}

static void receive_first(void)
{
    sleep_s(3);
    CHECK(is("state", "off") && is("enabled", "false") && !B.controller, "off as long as nobody turns it on");
    turn_on();
    CHECK(B.visible && B.connectable && atoi(field("pairing_s")) > 170 && !strcmp(B.name, "Kitchen"), "nothing paired yet: visible by itself, as \"%s\"", B.name);
    calls(&s_phone);
    CHECK(is("state", "connected") && is("pairing_s", "0") && is("paired", "1") && !B.visible && !B.connectable, "one phone: pairing closes, nobody else gets an answer");
    phone_says(true);
    phone_state(true);
    phone_sends(10, 9000, 44100);
    CHECK(is("state", "playing") && is("codec", "AAC") && fabs(A.hz_frames - 441000) < 15000 && A.peak == 9000 && A.rate == 44100,
          "plays: %.0f frames in 10 s, %s", A.hz_frames, field("codec"));
    char title[128], artist[128], album[128];
    bluetooth_track(title, artist, album, sizeof(title));
    uint32_t pos, dur;
    const bool remote = bluetooth_has_remote(&pos, &dur);
    CHECK(!strcmp(title, "So What") && !strcmp(artist, "Miles Davis") && !album[0] && remote && dur == 545000 && pos > 60000 && pos < 70000,
          "\"%s\" by %s, at %u of %u s", title, artist, pos / 1000, dur / 1000);
    bluetooth_key(BLUETOOTH_NEXT);
    CHECK(B.key == ESP_AVRC_PT_CMD_FORWARD, "the next song");

    esp_avrc_tg_cb_param_t reg = {.reg_ntf.event_id = ESP_AVRC_RN_VOLUME_CHANGE}, vol = {.set_abs_vol.volume = 64};
    B.tg(ESP_AVRC_TG_REGISTER_NOTIFICATION_EVT, &reg);
    B.tg(ESP_AVRC_TG_SET_ABSOLUTE_VOLUME_CMD_EVT, &vol);
    CHECK(volume() == 50, "the phone's volume keys: %d", volume());
    audio_set_volume(30, true);
    sleep_s(0.5);
    CHECK(B.volume_told == 38, "the phone hears of a volume changed here: %d of 127", B.volume_told);

    phone_state(false);
    const int begun = A.begun;
    phone_sends(0.2, 9000, 44100);    // what was still on its way
    CHECK(is("state", "connected") && A.begun == begun, "the phone stops: free again");
    s_phone.aac = false;
    phone_state(true);
    agree_on(&s_phone);
    B.mcc.cie.sbc_info.samp_freq = ESP_A2D_SBC_CIE_SF_48K;
    esp_a2d_cb_param_t p = {.audio_cfg.mcc = B.mcc};
    B.a2d(ESP_A2D_AUDIO_CFG_EVT, &p);
    A.hz_frames = 0;
    phone_sends(5, 5000, 48000);
    CHECK(is("codec", "SBC") && A.rate == 48000 && fabs(A.hz_frames - 240000) < 10000, "goes on with SBC at 48 kHz: %.0f frames in 5 s", A.hz_frames);
    B.mcc.cie.sbc_info.ch_mode = ESP_A2D_SBC_CIE_CH_MODE_MONO;
    p.audio_cfg.mcc = B.mcc;
    B.a2d(ESP_A2D_AUDIO_CFG_EVT, &p);
    A.hz_frames = 0;
    phone_sends(5, 5000, 48000);
    CHECK(fabs(A.hz_frames - 240000) < 10000, "mono comes out on both sides");
    for (int i = 0; i < 50; i++) {
        esp_a2d_audio_buff_t *bad = esp_a2d_audio_buff_alloc(1 + rnd(900));
        bad->data_len = bad->buff_size;
        for (int k = 0; k < bad->data_len; k++) bad->data[k] = rnd(256);
        B.data(B.conn, bad);
        sleep_s(0.01);
    }
    CHECK(atoi(field("lost")) >= 45, "50 packets of rubbish: %s counted, nothing else", field("lost"));
    for (int i = 0; i < 100; i++) {   // all at once: more than fit into the queue
        esp_a2d_audio_buff_t *q = esp_a2d_audio_buff_alloc(119);
        q->data_len = 119;
        put_frame(q->data, false, 119, 128, 5000);
        B.data(B.conn, q);
    }
    sleep_s(1);
    CHECK(!s_packets, "a flood: none leaks");
    phone_sends(6, 0, 48000);
    CHECK(is("state", "connected"), "only silence for 5 s: lets go of the speaker");
    phone_sends(1, 3000, 48000);
    CHECK(is("state", "playing"), "sound again: plays at once");
    goes(&s_phone);
    CHECK(is("state", "waiting") && !A.active && B.connectable && !B.visible, "the phone leaves: ready for it, invisible for others");
    all_clean();
}

static void receive_stranger(void)
{
    pair_phone();
    goes(&s_phone);
    sleep_s(1);
    calls(&s_phone2);
    sleep_s(1);
    CHECK(!B.dev && bond(s_phone2.addr) < 0 && s_flash->bond_n == 1 && !who()[0], "a stranger who knows the address is thrown out");
    s_phone.on = true;
    calls(&s_phone);
    CHECK(is("state", "connected"), "the paired phone gets in without anybody doing anything");
    bluetooth_pair(true);
    sleep_s(1);
    CHECK(!B.dev && B.visible, "pairing another one: the first has to make room");
    calls(&s_phone2);
    CHECK(is("paired", "2") && !strcmp(who(), "Other phone"), "a second phone is paired");
    goes(&s_phone2);
    bluetooth_pair(true);
    sleep_s(181);
    CHECK(!B.visible && B.connectable && is("pairing_s", "0"), "pairing closes by itself after three minutes");
    strcpy(s_name, "Bedroom");
    bluetooth_name_changed();
    sleep_s(1);
    CHECK(!strcmp(B.name, "Bedroom"), "a new name of the speaker is seen by Bluetooth");
    bluetooth_forget();
    sleep_s(1);
    CHECK(!s_flash->bond_n && is("paired", "0") && !B.connectable, "forgotten: nobody gets in any more");
    all_clean();
}

static void receive_polite(void)
{
    pair_phone();
    airplay(true);
    phone_state(true);
    phone_sends(1, 8000, 44100);
    phone_sends(2, 0, 44100);
    CHECK(A.airplay, "the sound of a message does not interrupt music");
    phone_sends(3.5, 8000, 44100);
    CHECK(!A.airplay && is("state", "playing"), "3 s of sound do");
    airplay(true);
    phone_sends(5, 8000, 44100);
    CHECK(A.airplay && is("state", "connected"), "newer music wins, and is not interrupted by what went on before");
    airplay(false);
    phone_sends(2, 8000, 44100);
    CHECK(is("state", "playing"), "when that has ended, the phone is heard again");
    airplay(true);
    phone_sends(3, 0, 44100);
    phone_says(true);
    phone_sends(1, 8000, 44100);
    CHECK(!A.airplay, "a phone that says it plays music does not have to wait 3 s");
    all_clean();
}

static void receive_restart(void)
{
    CHECK(reaches("waiting", 5) && B.connectable && !B.visible && is("paired", "1"), "after a power cut: on, ready for the known phone, invisible");
    s_phone.on = true;
    calls(&s_phone);
    CHECK(is("state", "connected"), "it is connected");
}

static void wifi_first(void)
{
    s_wifi = false;
    bluetooth_set_enabled(true);
    sleep_s(20);
    CHECK(is("state", "starting") && !B.controller, "waits for the Wi-Fi");
    CHECK(reaches("waiting", 30), "but not for ever");
}

static void send_first(void)
{
    // One tap from off, as the apps do it: look for headphones
    bluetooth_search();
    CHECK(reaches("searching", 5) && is("enabled", "true") && is("sends", "true"), "from off, one tap: searches");
    CHECK(reaches("waiting", 15), "the search ends");
    bluetooth_sink_t sinks[20];
    int n = bluetooth_sinks(sinks, 20);
    CHECK(n == 2, "finds both headphones, but no phone and no keyboard: %d", n);
    for (int i = 0; i < n; i++) {
        const size_t len = strlen(sinks[i].name);
        if (sinks[i].addr[0] == 4) CHECK(len && len < sizeof(sinks[i].name) && (sinks[i].name[len - 1] & 0xc0) != 0xc0 && !strncmp(sinks[i].name, s_box.name, len), "a long name is cut: \"%s\"", sinks[i].name);
    }
    A.dac_rate = 48000;
    airplay(true);
    sleep_s(1);
    A.aloud = false;
    CHECK(volume() == 70, "volume in the room: %d", volume());
    bluetooth_connect(s_buds.addr);
    CHECK(reaches("connecting", 2) && reaches("connected", 5), "connects");
    CHECK(reaches("playing", 3) && !strcmp(who(), "Buds"), "and plays to \"%s\"", who());
    CHECK(volume() == 40 && A.dac_silent, "not aloud in the ears (%d), and quiet in the room", volume());
    sleep_s(3);
    const double before = B.got;
    B.got_peak = 0;
    sleep_s(60);
    CHECK(fabs(B.got - before - 60 * 44100) < 3000 && B.got_peak > 10000, "a minute of music arrives: %.1f s", (B.got - before) / 44100);
    CHECK(is("codec", "SBC") && atoi(field("kbps")) > 300 && is("lost", "0") && is("gaps", "0"), "over 300 kbit/s, no packet lost, no gap");
    CHECK(atoi(field("delay_ms")) > 60 && atoi(field("delay_ms")) < 250, "delay %s ms", field("delay_ms"));
    esp_a2d_cb_param_t late = {.a2d_report_delay_value_stat.delay_value = 2000};
    B.a2d(ESP_A2D_REPORT_SNK_DELAY_VALUE_EVT, &late);
    CHECK(atoi(field("delay_ms")) > 260, "headphones that say they need 200 ms: %s", field("delay_ms"));

    B.stall_until = s_now + 300000;
    const int broken = B.broken;
    sleep_s(5);
    CHECK(B.broken == broken, "0.3 s without radio: nothing lost");
    B.stall_until = s_now + 2000000;
    sleep_s(5);
    CHECK(is("state", "playing") && B.tx_n < 5, "2 s without radio: goes on");

    audio_set_volume(55, true);
    airplay(false);
    sleep_s(9);
    CHECK(is("state", "playing"), "a break between songs: stays ready");
    sleep_s(4);
    CHECK(is("state", "connected") && !B.streaming, "10 s of silence: the headphones can save power");
    airplay(true);
    CHECK(reaches("playing", 2), "music again: plays");
    sleep_s(1);
    all_clean();
    CHECK(volume() == 70, "the room has its volume back: %d", volume());
    airplay(true);
    bluetooth_set_enabled(true);
    CHECK(reaches("playing", 10) && volume() == 55, "on again: connects by itself, headphones at their own volume: %d", volume());
}

static void send_power_cut(void)
{
    CHECK(volume() == 70, "the power went while headphones played: the room's volume is not lost (%d)", volume());
    CHECK(reaches("connected", 10) && !strcmp(who(), "Buds") && volume() == 55, "they are connected again by themselves");
}

static void send_buttons(void)
{
    bluetooth_connect(s_buds.addr);
    airplay(true);
    CHECK(reaches("playing", 10), "from off, one tap on known headphones: music");
    static const uint8_t keys[] = {ESP_AVRC_PT_CMD_FORWARD, ESP_AVRC_PT_CMD_BACKWARD, ESP_AVRC_PT_CMD_VOL_UP, ESP_AVRC_PT_CMD_PLAY, ESP_AVRC_PT_CMD_PAUSE};
    for (int i = 0; i < 5; i++) {
        for (int state = 0; state < 2; state++) {
            esp_avrc_tg_cb_param_t p = {.psth_cmd = {.key_code = keys[i], .key_state = state}};
            B.tg(ESP_AVRC_TG_PASSTHROUGH_CMD_EVT, &p);
        }
        sleep_s(0.5);
    }
    CHECK(A.next == 1 && A.prev == 1 && volume() == 43 && A.toggled == 1 && !A.airplay, "buttons: next %d, previous %d, louder %d, play does nothing while it plays, pause", A.next, A.prev, volume());
    calls(&s_phone2);
    CHECK(!strcmp(who(), "Buds"), "nobody else gets in");
}

static void send_volume(void)
{
    bluetooth_connect(s_buds.addr);
    airplay(true);
    CHECK(reaches("playing", 10), "plays");
    sleep_s(3);
    const int start = volume();
    CHECK(A.volume_elsewhere && A.dac_silent && B.their_volume == (start * 127 + 50) / 100, "headphones with a volume of their own have the speaker's: %d of 127 for %d %%", B.their_volume, start);
    audio_set_volume(63, true);
    sleep_s(3);
    CHECK(volume() == 63 && B.their_volume == 80, "the speaker's slider moves theirs (%d of 127) and stays where it is: %d", B.their_volume, volume());
    their_volume(&s_buds, 32);
    sleep_s(1);
    CHECK(volume() == 25 && A.volume_elsewhere, "their buttons move the slider: %d", volume());
    bluetooth_set_plays_here(true);
    sleep_s(1);
    CHECK(!A.volume_elsewhere && !A.dac_silent, "\"play here as well\": the room does not get it at full volume");
    bluetooth_set_plays_here(false);
    sleep_s(2);
    CHECK(A.volume_elsewhere && volume() == 25 && B.their_volume == 32, "and back: %d", volume());
    bluetooth_connect(s_box.addr);
    CHECK(reaches("connecting", 5) && reaches("playing", 10), "to one without a volume");
    sleep_s(1);
    CHECK(!A.volume_elsewhere && A.dac_silent, "that gets the sound as loud as it should be");
}

static void send_lost(void)
{
    bluetooth_connect(s_buds.addr);
    airplay(true);
    reaches("playing", 10);
    sleep_s(2);
    A.aloud = false;
    goes(&s_buds);
    sleep_s(3);
    CHECK(!A.airplay && !A.aloud && !A.dac_silent && volume() == 70, "headphones switched off: the music pauses instead of going on aloud, volume %d again", volume());
    const int called = B.calls;
    sleep_s(600);
    CHECK(B.calls == called, "silence: does not call them all the time");
    s_buds.on = true;
    calls(&s_buds);
    CHECK(is("state", "connected") && A.dac_silent && volume() == 40, "switched on again: connected without anybody doing anything");
    airplay(true);
    CHECK(reaches("playing", 3), "and plays");
    goes(&s_buds);
    sleep_s(3);
    airplay(true);                    // somebody wants to listen in the room now
    sleep_s(1);
    CHECK(!A.dac_silent && volume() == 70, "without them music plays in the room");
    const int at = B.calls;
    sleep_s(300);
    CHECK(B.calls - at >= 3 && B.calls - at <= 6, "and they are called about once a minute: %d in 5", B.calls - at);
    bluetooth_connect(s_buds.addr);
    CHECK(reaches("no answer", 20) && !A.dac_silent && A.airplay, "chosen while switched off: says so, the music goes on in the room");
    all_clean();
}

static void send_back(void)
{
    s_flash->bond_n = 1;
    memcpy(s_flash->bonds[0].addr, s_phone.addr, 6);
    bluetooth_connect(s_buds.addr);
    airplay(true);
    reaches("playing", 10);
    CHECK(is("paired", "1"), "headphones do not count as phones: %s", field("paired"));
    bluetooth_disconnect();
    CHECK(reaches("waiting", 5) && is("sends", "false") && A.airplay && !A.dac_silent && volume() == 70, "\"This speaker\": the music comes from it at once");
    sleep_s(1);
    CHECK(B.connectable && !B.visible, "and phones can connect again");
    calls(&s_phone);
    CHECK(!strcmp(who(), "Phone"), "as this one");
    bluetooth_connect(s_box.addr);
    CHECK(reaches("playing", 10) && !strncmp(who(), "Musikbox", 8), "from a connected phone straight to a Bluetooth speaker");
    sleep_s(20);
    CHECK(is("codec", "SBC") && abs(atoi(field("kbps")) - 328) < 5 && B.got > 15 * 44100 && is("lost", "0") && !B.broken, "that knows only SBC: %s kbit/s", field("kbps"));
    bluetooth_connect(s_buds.addr);
    CHECK(reaches("connecting", 5) && reaches("playing", 10) && !strcmp(who(), "Buds"), "from one to the other");
    bluetooth_sink_t sinks[20];
    const int n = bluetooth_sinks(sinks, 20);
    CHECK(n == 2 && sinks[0].connected && sinks[0].addr[0] == 3 && !sinks[1].connected && sinks[1].saved, "both remembered, the last one first");
    bluetooth_set_plays_here(true);
    sleep_s(1);
    CHECK(!A.dac_silent && volume() == 70, "\"play here as well\": aloud, at the room's volume (%d)", volume());
    bluetooth_set_plays_here(false);
    sleep_s(1);
    CHECK(A.dac_silent && volume() == 40, "and back (%d)", volume());
    bluetooth_pair(true);
    CHECK(reaches("waiting", 5) && B.visible, "\"pair a phone\" while headphones play: turns round and is visible");
    bluetooth_forget();
    sleep_s(1);
    CHECK(!s_flash->bond_n && !bluetooth_sinks(sinks, 20), "forget: nothing is left");
    all_clean();
}

static void send_difficult(void)
{
    s_box.mtu = 300;                  // small packets
    s_box.sbc_mono = true;
    airplay(true);
    bluetooth_connect(s_box.addr);
    CHECK(reaches("playing", 10), "a mono speaker with small packets");
    sleep_s(20);
    CHECK(fabs(B.got - 20 * 44100) < 44100 && B.got_peak > 10000 && !B.broken, "arrives");
    s_buds.mtu = 500;                 // a phone's MTU can be small
    bluetooth_connect(s_buds.addr);
    reaches("connecting", 5);
    CHECK(reaches("playing", 10), "packets of 500 bytes");
    sleep_s(60);
    CHECK(atoi(field("kbps")) > 300 && is("lost", "0") && B.got > 57 * 44100, "%s kbit/s, %.0f %% arrive", field("kbps"), B.got / 60 / 441);
    s_buds.mtu = 1005;
    s_buds.deaf = true;
    airplay(false);
    sleep_s(12);
    airplay(true);
    sleep_s(3);
    CHECK(is("state", "connected"), "headphones that do not answer the command to start");
    s_buds.deaf = false;
    CHECK(reaches("playing", 12), "are asked again");
    phone_state(false);               // they pause the stream themselves
    CHECK(reaches("connected", 2) && reaches("playing", 5), "headphones that stop the stream: it is started again");
    all_clean();
}

static void broken_start(void)
{
    B.fail_enable = true;
    bluetooth_set_enabled(true);
    CHECK(reaches("failed", 5) && !B.controller && !s_shared, "a start that fails: says so and cleans up");
    B.fail_enable = false;
    turn_on();
}

#if CONFIG_ARIA_RADIO
static void radio_crash(void)
{
    bluetooth_connect(s_buds.addr);
    airplay(true);
    reaches("playing", 10);
    sleep_s(5);
    A.aloud = false;
    radio_crashes();
    CHECK(reaches("starting", 2), "the radio crashes while headphones play: Bluetooth starts again");
    CHECK(reaches("connected", 10) && !strcmp(who(), "Buds") && R.revived == 1, "and connects to them again by itself");
    CHECK(!A.airplay && !A.aloud && A.dac_silent && volume() == 40, "meanwhile the music pauses instead of going on aloud");
    airplay(true);
    CHECK(reaches("playing", 5), "and plays on");
    bluetooth_pair(true);
    reaches("waiting", 10);
    calls(&s_phone);
    phone_says(true);
    phone_state(true);
    phone_sends(3, 9000, 44100);
    CHECK(is("state", "playing"), "a phone plays");
    radio_crashes();
    CHECK(reaches("starting", 2) && reaches("waiting", 10) && !A.active && B.connectable, "crashes again: the speaker is free, the phone can come back");
    calls(&s_phone);
    CHECK(is("state", "connected"), "and does");
    radio_crashes();
    all_clean();
}

static void radio_missing(void)
{
    sleep_s(60);
    char json[700] = "?", name[64], title[128], artist[128], album[128];
    CHECK(!bluetooth_there() && !bluetooth_json(json, sizeof(json)) && !json[0], "a board without the ESP32: no word about Bluetooth");
    CHECK(bluetooth_set_enabled(true) != ESP_OK && bluetooth_search() != ESP_OK && bluetooth_pair(true) != ESP_OK, "turning it on is refused");
    bluetooth_device(name, sizeof(name));
    bluetooth_track(title, artist, album, sizeof(title));
    bluetooth_name_changed();
    bluetooth_forget();
    airplay(true);
    sleep_s(5);
    CHECK(!name[0] && !title[0] && !A.dac_silent && !bluetooth_pairing(), "everything else goes on");
}

static void radio_update(void)
{
    sleep_s(5);
    CHECK(is("state", "off") && R.prepared == 1, "after the start the radio gets its program");
    bluetooth_set_enabled(true);
    sleep_s(1);
    CHECK(is("state", "starting") && is("enabled", "true"), "turned on meanwhile: says that it starts");
    CHECK(reaches("waiting", 40), "and is on when that is done");
    all_clean();
}
#endif

// Somebody presses everything in any order while devices come and go
#define CHAOS (CONFIG_ARIA_RADIO ? 19 : 18)
static void chaos(void)
{
    s_wild = true;
    for (int i = s_flash->volume; i; i--) rnd(2);
    s_flash->volume = 70;
    for (int i = 0; i < 400 && !s_failed; i++) {
        device_t *d = s_devices[rnd(DEVICES)];
        switch (rnd(CHAOS)) {
        case 0: bluetooth_set_enabled(rnd(4)); break;
        case 1: bluetooth_search(); break;
        case 2: case 3: bluetooth_connect(rnd(2) ? s_buds.addr : s_box.addr); break;
        case 4: bluetooth_disconnect(); break;
        case 5: bluetooth_pair(rnd(2)); break;
        case 6: if (!rnd(4)) bluetooth_forget(); break;
        case 7: bluetooth_set_sends(rnd(2)); break;
        case 8: bluetooth_set_plays_here(rnd(2)); break;
        case 9: airplay(rnd(3)); break;
        case 10: goes(d); break;
        case 11: case 12: d->on = true; if (rnd(2)) calls(d); break;
        case 13: B.stall_until = s_now + rnd(1500000); break;
        case 14: if (B.dev && B.sink) phone_state(true), phone_sends(rnd(6), rnd(3) * 4000, 44100); break;
        case 15: A.dac_rate = rnd(2) ? 48000 : 96000; break;
        case 16: d->deaf = rnd(2); break;
        case 17: if (B.dev && B.ct_up && B.tg_up) { esp_avrc_tg_cb_param_t p = {.psth_cmd.key_code = ESP_AVRC_PT_CMD_VOL_UP + rnd(12)}; B.tg(ESP_AVRC_TG_PASSTHROUGH_CMD_EVT, &p); } break;
#if CONFIG_ARIA_RADIO
        case 18: radio_crashes(); break;
#endif
        }
        if (rnd(3)) sleep_s(rnd(1000) / (rnd(4) ? 1000.0 : 50.0));
        char json[700];
        bluetooth_json(json, sizeof(json));
        FAIL_IF(s_flash->volume < 0 || s_flash->volume > 100, "volume");
    }
    s_wild = false;
    // And after all that it still works
    for (int i = 0; i < DEVICES; i++) s_devices[i]->on = true, s_devices[i]->deaf = false;
    B.stall_until = 0;
    bluetooth_set_plays_here(false);
    bluetooth_connect(s_buds.addr);
    for (int i = 0; i < 40 && !(is("state", "playing") && !strcmp(who(), "Buds")); i++) sleep_s(1), airplay(true);
    sleep_s(0.5);
    FAIL_IF(!is("state", "playing") || strcmp(who(), "Buds") || !A.dac_silent, "in the end headphones do not work: %s, \"%s\", speaker %s, here %d, volume %d", field("state"), who(), A.dac_silent ? "silent" : "aloud", bluetooth_plays_here(), volume());
    bluetooth_pair(true);
    FAIL_IF(!reaches("waiting", 10), "in the end pairing does not work: %s", field("state"));
    calls(&s_phone);
    FAIL_IF(strcmp(who(), "Phone"), "in the end a phone does not get in");
    bluetooth_set_enabled(false);
    FAIL_IF(!reaches("off", 10) || s_packets || s_coders || A.dac_silent, "in the end %d packets and %d coders are left, %s", s_packets, s_coders, field("state"));
}

typedef struct { const char *name; void (*first)(void), (*then)(void); } scenario_t;
static const scenario_t s_all[] = {
    {"receive: the first phone", receive_first}, {"receive: strangers and pairing", receive_stranger}, {"receive: interrupting", receive_polite},
    {"receive: power cut", pair_phone, receive_restart}, {"receive: Wi-Fi first", wifi_first}, {"send: the first headphones", send_first, send_power_cut},
    {"send: buttons", send_buttons}, {"send: one volume", send_volume}, {"send: headphones get lost", send_lost}, {"send: there and back", send_back}, {"send: difficult devices", send_difficult},
    {"broken start", broken_start},
#if CONFIG_ARIA_RADIO
    {"radio: crashes", radio_crash}, {"radio: missing", radio_missing}, {"radio: a new program", radio_update},
#endif
};

int main(int argc, char **argv)
{
    const char *only = "";
    int failed = 0, wild = 100, round_ = -1;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-v")) s_verbose = true;
        else if (atoi(argv[i])) round_ = atoi(argv[i]);
        else only = argv[i];
    }
    for (size_t i = 0; i < sizeof(s_all) / sizeof(s_all[0]); i++) {
        if (!strstr(s_all[i].name, only)) continue;
        printf("%s\n", s_all[i].name);
        s_flash = new_flash();
#if CONFIG_ARIA_RADIO
        R.missing = strstr(s_all[i].name, "missing");
        R.prepare_ms = strstr(s_all[i].name, "new program") ? 30000 : 800;
#endif
        failed += power(s_all[i].first);
        if (s_all[i].then) failed += power(s_all[i].then);
    }
    if (strstr("chaos", only)) {
#if CONFIG_ARIA_RADIO
        R.missing = false;            // each round also starts while the radio gets a new program
#endif
        // In four processes at once, each round with numbers of its own
        int bad = 0;
        fflush(stdout);
        for (int k = 0; k < 4; k++) {
            if (fork()) continue;
            int n = 0;
            for (int i = k; i < wild; i += 4) {
                if (round_ >= 0 && i != round_) continue;
                s_flash = new_flash();
                s_flash->volume = i + 1;
                if (power(chaos)) printf("        (round %d)\n", i), n++;
            }
            fflush(stdout);
            _exit(n);
        }
        for (int k = 0, status; k < 4; k++) {
            wait(&status);
            bad += WIFEXITED(status) ? WEXITSTATUS(status) : 1;
        }
        printf("%s everything pressed in any order while devices come and go: %d of %d rounds went well\n", bad ? "FAIL   " : "ok     ", wild - bad, wild);
        failed += bad;
    }
    printf(failed ? "%d FAILED\n" : "all passed\n", failed);
    return failed != 0;
}
