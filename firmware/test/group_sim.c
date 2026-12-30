// One simulated Aria: the real audio.c, sync.c and group.c on a PC. group_test.py starts
// several, tells them what to do on stdin and compares what their DACs play when.
//   group_sim <number> <first UDP port> <clock error, ppm> <packets lost, %> <jitter, us> <output file>
// With 0 as the first port it uses the real network, together with real Arias, and with "-" as
// the file it is heard on this Mac (mac_out.c; mac_speaker.py uses both). ARIA_SIM_ADDRESS is then
// the one of the computer's addresses that is this speaker's.

#include "group_sim.h"
#undef bind
#undef sendto
#undef recvfrom
#include <errno.h>
#include <math.h>
#include <stdarg.h>
#include <time.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include "audio.h"
#include "direct.h"
#include "sync_proto.h"
#include "group.h"
#include "output_delay.h"
#include "sync.h"
#include "sync_core.h"
#ifdef SIM_MAC_OUT
#include "mac_out.h"
#endif

static int s_no, s_base;
static double s_ppm, s_loss, s_jitter, s_offset;
static FILE *s_out;
static double s_early;     // the DAC takes its samples this much before they are heard, us
static _Thread_local double s_isr_us;   // set while the "interrupt" runs: its exact time

static double pc_us(void)   // the same for all speakers
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1e6 + t.tv_nsec / 1e3;
}

static double own_us(double pc) { return s_offset + fmod(pc, 1e12) * (1 + s_ppm * 1e-6); }
int64_t esp_timer_get_time(void) { return (int64_t)own_us(s_isr_us ? s_isr_us : pc_us()); }
uint32_t esp_log_timestamp(void) { return (uint32_t)(esp_timer_get_time() / 1000); }
TickType_t xTaskGetTickCount(void) { return esp_log_timestamp(); }
uint32_t esp_random(void) { return arc4random(); }
static double rnd(void) { return (arc4random() + 0.5) / 4294967296.0; }

static void sleep_until(double pc)
{
    double left = pc - pc_us();
    if (left > 0) usleep((useconds_t)left);
}

void sim_log(const char *level, const char *tag, const char *fmt, ...)
{
    char line[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    fprintf(stderr, "%.3f [%d] %s %s: %s\n", pc_us() / 1e6, s_no, level, tag, line);
}

// ---- FreeRTOS -------------------------------------------------------------------------------

struct sim_task { pthread_t th; pthread_mutex_t m; pthread_cond_t c; int notes; void (*fn)(void *); void *arg; };
static _Thread_local struct sim_task *s_me;

static bool wait_on(pthread_cond_t *c, pthread_mutex_t *m, TickType_t ticks)
{
    if (ticks == portMAX_DELAY) return pthread_cond_wait(c, m) == 0;
    struct timespec t;
    clock_gettime(CLOCK_REALTIME, &t);
    int64_t ns = t.tv_nsec + (int64_t)ticks * 1000000;
    t.tv_sec += ns / 1000000000;
    t.tv_nsec = ns % 1000000000;
    return pthread_cond_timedwait(c, m, &t) == 0;
}

static void *run_task(void *p)
{
    s_me = p;
    s_me->fn(s_me->arg);
    return NULL;
}

BaseType_t xTaskCreatePinnedToCore(void (*fn)(void *), const char *name, int stack, void *arg, int prio, TaskHandle_t *out, int core)
{
    struct sim_task *t = calloc(1, sizeof(*t));
    pthread_mutex_init(&t->m, NULL);
    pthread_cond_init(&t->c, NULL);
    t->fn = fn;
    t->arg = arg;
    if (out) *out = t;
    return pthread_create(&t->th, NULL, run_task, t) == 0;
}

void vTaskDelay(TickType_t ticks) { usleep(ticks * 1000); }

void xTaskNotifyGive(TaskHandle_t t)
{
    pthread_mutex_lock(&t->m);
    t->notes++;
    pthread_cond_signal(&t->c);
    pthread_mutex_unlock(&t->m);
}

uint32_t ulTaskNotifyTake(BaseType_t clear, TickType_t ticks)
{
    pthread_mutex_lock(&s_me->m);
    while (!s_me->notes && wait_on(&s_me->c, &s_me->m, ticks)) {}
    uint32_t n = s_me->notes;
    s_me->notes = 0;
    pthread_mutex_unlock(&s_me->m);
    return n;
}

SemaphoreHandle_t xSemaphoreCreateMutex(void)
{
    pthread_mutex_t *m = malloc(sizeof(*m));
    pthread_mutex_init(m, NULL);
    return m;
}

struct sim_queue { pthread_mutex_t m; pthread_cond_t c; int cap, n, first; size_t size; uint8_t *data; };

QueueHandle_t xQueueCreate(int n, size_t size)
{
    struct sim_queue *q = calloc(1, sizeof(*q));
    pthread_mutex_init(&q->m, NULL);
    pthread_cond_init(&q->c, NULL);
    q->cap = n;
    q->size = size;
    q->data = malloc(n * size);
    return q;
}

BaseType_t xQueueSend(QueueHandle_t q, const void *item, TickType_t wait)
{
    pthread_mutex_lock(&q->m);
    bool ok = q->n < q->cap;
    if (ok) {
        memcpy(q->data + (q->first + q->n++) % q->cap * q->size, item, q->size);
        pthread_cond_signal(&q->c);
    }
    pthread_mutex_unlock(&q->m);
    return ok;
}

BaseType_t xQueueReceive(QueueHandle_t q, void *item, TickType_t ticks)
{
    pthread_mutex_lock(&q->m);
    while (!q->n && ticks && wait_on(&q->c, &q->m, ticks)) {}
    bool ok = q->n > 0;
    if (ok) {
        memcpy(item, q->data + q->first * q->size, q->size);
        q->first = (q->first + 1) % q->cap;
        q->n--;
    }
    pthread_mutex_unlock(&q->m);
    return ok;
}

int uxQueueMessagesWaiting(QueueHandle_t q) { return q->n; }
bool xQueueIsQueueFullFromISR(QueueHandle_t q) { return q->n == q->cap; }
void xQueueReset(QueueHandle_t q)
{
    pthread_mutex_lock(&q->m);
    q->n = 0;
    pthread_mutex_unlock(&q->m);
}

// ---- timers, NVS (one string, lost when the process ends unless told otherwise) -----------------

struct sim_timer { void (*fn)(void *); void *arg; pthread_mutex_t m; int gen; };
typedef struct { struct sim_timer *t; int gen; uint64_t us; } shot_t;

static void *run_shot(void *p)
{
    shot_t s = *(shot_t *)p;
    free(p);
    usleep((useconds_t)s.us);
    if (s.gen == s.t->gen) s.t->fn(s.t->arg);
    return NULL;
}

esp_err_t esp_timer_create(const esp_timer_create_args_t *a, esp_timer_handle_t *out)
{
    *out = calloc(1, sizeof(**out));
    (*out)->fn = a->callback;
    (*out)->arg = a->arg;
    return ESP_OK;
}

esp_err_t esp_timer_start_once(esp_timer_handle_t t, uint64_t us)
{
    shot_t *s = malloc(sizeof(*s));
    *s = (shot_t){t, ++t->gen, us};
    pthread_t th;
    pthread_create(&th, NULL, run_shot, s);
    pthread_detach(th);
    return ESP_OK;
}

esp_err_t esp_timer_stop(esp_timer_handle_t t) { t->gen++; return ESP_OK; }

static char s_nvs[32 * GROUP_MAX + 1];
esp_err_t nvs_get_str(nvs_handle_t h, const char *key, char *out, size_t *len)
{
    if (!s_nvs[0]) return ESP_FAIL;
    strlcpy(out, s_nvs, *len);
    return ESP_OK;
}
esp_err_t nvs_set_str(nvs_handle_t h, const char *key, const char *value)
{
    strlcpy(s_nvs, value, sizeof(s_nvs));
    return ESP_OK;
}

// ---- I2S: six buffers, played one after the other --------------------------------------------------

struct sim_i2s { int dummy; };
volatile sim_i2s_regs_t I2S0;
enum { BUFS = 6, FRAMES = 240 };
static struct sim_i2s s_chan;
static int32_t s_dma[BUFS][FRAMES * 2];
static bool (*s_on_sent)(i2s_chan_handle_t, i2s_event_data_t *, void *);
static pthread_mutex_t s_i2s = PTHREAD_MUTEX_INITIALIZER;
static volatile bool s_running;
static volatile int s_starts;
static uint32_t s_i2s_rate;

static void set_clock(uint32_t rate)
{
    double div = 160e6 / (256.0 * rate);
    uint32_t a, b;
    sync_best_fraction(div - (int)div, &b, &a);
    bool yn1 = 2 * b > a;
    uint32_t z = yn1 ? a - b : b;
    typeof(I2S0.tx_clkm_div_conf) r = {.val = 0};
    r.tx_clkm_div_yn1 = yn1;
    r.tx_clkm_div_z = z;
    r.tx_clkm_div_y = a % z;
    r.tx_clkm_div_x = a / z - 1;
    I2S0.tx_clkm_div_conf.val = r.val;
    s_i2s_rate = rate;
}

static double real_rate(void)   // frames per second of the PC's clock
{
    typeof(I2S0.tx_clkm_div_conf) r = {.val = I2S0.tx_clkm_div_conf.val};
    double z = r.tx_clkm_div_z, a = (r.tx_clkm_div_x + 1) * z + r.tx_clkm_div_y;
    double div = (int)(160e6 / (256.0 * s_i2s_rate)) + (r.tx_clkm_div_yn1 ? a - z : z) / a;
    return 160e6 / (256 * div) * (1 + s_ppm * 1e-6);
}

// The test signal numbers the frames: low 16 bits left, high ones right, and the low byte
// again in the third byte. Writes "time frame count rate low-bits-ok" for every unbroken run.
static void record(const int32_t *pcm, double at, double rate)
{
    for (int i = 0; i < FRAMES;) {
        uint32_t n = (uint32_t)(pcm[2 * i] >> 16 & 0xffff) | (uint32_t)(pcm[2 * i + 1] >> 16) << 16;
        int k = 1;
        bool low = true;
        for (; i + k < FRAMES; k++) {
            uint32_t m = (uint32_t)(pcm[2 * (i + k)] >> 16 & 0xffff) | (uint32_t)(pcm[2 * (i + k) + 1] >> 16) << 16;
            if (m != n + k) break;
            low &= (pcm[2 * (i + k)] >> 8 & 0xff) == (int)(m & 0xff);
        }
        if (k >= 8 && n) fprintf(s_out, "%.2f %u %d %.4f %d\n", at + (i + 3) * 1e6 / rate, n, k, rate, low);
        i += k;
    }
}

// Instead, for sound that has been through a codec: when each buffer is heard, and all of it.
static FILE *s_wave;

static void record_wave(const int32_t *pcm, double at, double rate)
{
    struct { double at, rate; float pcm[FRAMES * 2]; } w = {at, rate, {0}};
    for (int i = 0; i < FRAMES * 2; i++) w.pcm[i] = pcm[i] / 2147483648.0f;
    fwrite(&w, sizeof(w), 1, s_wave);
}

// The ADC: a buffer for each one of the output, on the same clock
static volatile uint32_t s_adc;

static void *i2s_thread(void *arg)
{
    for (;;) {
        while (!s_running) usleep(500);
        int start = s_starts, k = 0;
        double t = pc_us() + s_early;
        while (s_running && start == s_starts) {
            pthread_mutex_lock(&s_i2s);
            double rate = real_rate();
#ifdef SIM_MAC_OUT
            if (!s_out) mac_out_play(s_dma[k], FRAMES, t, rate);
#endif
            if (s_wave) record_wave(s_dma[k], t, rate);
            else if (s_out) record(s_dma[k], t, rate);
            pthread_mutex_unlock(&s_i2s);
            t += FRAMES * 1e6 / rate;
            sleep_until(t - s_early);
            pthread_mutex_lock(&s_i2s);
            if (s_running && start == s_starts) {
                memset(s_dma[k], 0, sizeof(s_dma[k]));
                i2s_event_data_t ev = {.dma_buf = s_dma[k], .size = sizeof(s_dma[k])};
                s_isr_us = t + 15 * rnd();
                s_on_sent(&s_chan, &ev, NULL);
                s_isr_us = 0;
                s_adc++;
            }
            pthread_mutex_unlock(&s_i2s);
            k = (k + 1) % BUFS;
        }
    }
    return NULL;
}

esp_err_t i2s_new_channel(const i2s_chan_config_t *cfg, i2s_chan_handle_t *tx, i2s_chan_handle_t *rx)
{
    *tx = &s_chan;
    pthread_t th;
    pthread_create(&th, NULL, i2s_thread, NULL);
    return ESP_OK;
}
esp_err_t i2s_channel_init_std_mode(i2s_chan_handle_t h, const i2s_std_config_t *cfg)
{
    set_clock(cfg->clk_cfg.rate);
    return ESP_OK;
}
esp_err_t i2s_channel_reconfig_std_clock(i2s_chan_handle_t h, const i2s_std_clk_config_t *clk)
{
    set_clock(clk->rate);
    return ESP_OK;
}
esp_err_t i2s_channel_register_event_callback(i2s_chan_handle_t h, const i2s_event_callbacks_t *cbs, void *ctx)
{
    s_on_sent = cbs->on_sent;
    return ESP_OK;
}
esp_err_t i2s_channel_enable(i2s_chan_handle_t h) { s_starts++; s_running = true; return ESP_OK; }
esp_err_t i2s_channel_disable(i2s_chan_handle_t h)
{
    pthread_mutex_lock(&s_i2s);
    s_running = false;
    pthread_mutex_unlock(&s_i2s);
    return ESP_OK;
}

// ---- network -------------------------------------------------------------------------------------
// Port 7778 of speaker n is really s_base + 4 n, its other socket s_base + 4 n + 1. What is sent directly comes to + 2.

typedef struct flying { struct flying *next; double at; int fd; uint16_t port; size_t len; uint8_t data[1600]; } flying_t;
static flying_t *s_air;
static pthread_mutex_t s_air_m = PTHREAD_MUTEX_INITIALIZER;
static volatile bool s_cut;   // off the network
static volatile double s_frozen[256];   // until then nothing gets there, by the last byte of the address
static volatile double s_narrow[256];   // kbit/s that get there, 0 = all; what waits longer than 0.4 s is thrown away
static volatile double s_slow[256];     // us that everything takes longer to there
static volatile int s_audio_to[256];   // packets with audio, by the last byte of the address

int sim_bind(int fd, const struct sockaddr *a, socklen_t len)
{
    const char *own = getenv("ARIA_SIM_ADDRESS");
    if (!s_base) {
        struct sockaddr_in r = *(const struct sockaddr_in *)a;
        if (own) r.sin_addr.s_addr = inet_addr(own);
        return bind(fd, (struct sockaddr *)&r, len);
    }
    struct sockaddr_in r = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    r.sin_port = htons(s_base + 4 * s_no + (((struct sockaddr_in *)a)->sin_port ? 0 : 1));
    int size = 1 << 20;
    setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &size, sizeof(size));
    return bind(fd, (struct sockaddr *)&r, sizeof(r));
}

static volatile bool s_takes_coded;     // most tests put numbers into the samples, which only the original keeps

ssize_t sim_sendto(int fd, const void *buf, size_t len, int flags, const struct sockaddr *to, socklen_t tolen)
{
    const struct sockaddr_in *a = (const struct sockaddr_in *)to;
    if (len > 3 && ((const uint8_t *)buf)[3] == P_AUDIO) s_audio_to[ntohl(a->sin_addr.s_addr) & 0xff]++;
    if (s_cut || rnd() * 100 < s_loss) return len;
    if (!s_base) return sendto(fd, buf, len, flags, to, tolen);
    flying_t *f = malloc(sizeof(*f));
    f->at = pc_us() + 700 - s_jitter * log(rnd()) + (rnd() < 0.02 ? 15000 * rnd() : 0);
    const int host = ntohl(a->sin_addr.s_addr) & 0xff;
    static double thaw[256], queued[256];   // then one after the other
    if (thaw[host] != s_frozen[host]) queued[host] = thaw[host] = s_frozen[host];
    f->at += s_slow[host];
    if (f->at < queued[host]) f->at = queued[host] += 30;
    static double busy[256];                // for the bytes of all before it
    if (s_narrow[host]) {
        const double from = busy[host] > pc_us() ? busy[host] : pc_us();
        if (from > pc_us() + 400000) {
            free(f);
            return len;
        }
        busy[host] = from + (len + 60) * 8000.0 / s_narrow[host];
        if (f->at < busy[host]) f->at = busy[host];
    }
    f->fd = fd;
    f->port = s_base + 4 * (ntohl(a->sin_addr.s_addr) & 0xff) + (ntohs(a->sin_port) == CONFIG_ARIA_SYNC_PORT ? 0 : 1);
    f->len = len;
    memcpy(f->data, buf, len);
    if (f->data[3] == P_REPORT && !s_takes_coded) ((report_t *)f->data)->coded = 0;
    pthread_mutex_lock(&s_air_m);
    flying_t **p = &s_air;
    while (*p && (*p)->at < f->at) p = &(*p)->next;
    f->next = *p;
    *p = f;
    pthread_mutex_unlock(&s_air_m);
    return len;
}

static void *air_thread(void *arg)
{
    for (;;) {
        pthread_mutex_lock(&s_air_m);
        flying_t *f = s_air;
        if (f && f->at <= pc_us()) s_air = f->next;
        else f = NULL;
        pthread_mutex_unlock(&s_air_m);
        if (!f) {
            usleep(100);
            continue;
        }
        struct sockaddr_in r = {.sin_family = AF_INET, .sin_port = htons(f->port), .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
        sendto(f->fd, f->data, f->len, 0, (struct sockaddr *)&r, sizeof(r));
        free(f);
    }
    return NULL;
}

ssize_t sim_recvfrom(int fd, void *buf, size_t len, int flags, struct sockaddr *from, socklen_t *fromlen)
{
    ssize_t n = recvfrom(fd, buf, len, flags, from, fromlen);
    if (n > 0 && s_base) {
        struct sockaddr_in *a = (struct sockaddr_in *)from;
        int port = ntohs(a->sin_port) - s_base;
        a->sin_addr.s_addr = htonl(0x0a4d0000 | port / 4);
        a->sin_port = htons(port % 4 ? 50000 : CONFIG_ARIA_SYNC_PORT);
        if (s_cut) return -1;
    }
    return n;
}

bool net_is_connected(void) { return true; }
bool net_is_neighbour(uint32_t ip)
{
    uint32_t a = ntohl(ip);
    if (!s_base) {
        const char *own = getenv("ARIA_SIM_ADDRESS");
        return a >> 24 != 127 && !(own && inet_addr(own) == ip);
    }
    return a >> 8 == 0x0a4d00 && (a & 0xff) != (uint32_t)s_no;
}

const char *name_id(void)
{
    static char id[13];
    snprintf(id, sizeof(id), "0000000000%02d", s_no);
    return id;
}

// mDNS knows speakers 1 to 9, at the addresses with their number.
esp_err_t mdns_query_ptr(const char *type, const char *proto, uint32_t ms, size_t max, mdns_result_t **out)
{
    *out = NULL;
    if (!s_base) return ESP_FAIL;   // the real network: only the addresses it is told
    static mdns_result_t r[9];
    static mdns_ip_addr_t a[9];
    static mdns_txt_item_t t[9];
    static char id[9][13];
    for (int i = 0; i < 9; i++) {
        snprintf(id[i], sizeof(id[i]), "0000000000%02d", i + 1);
        t[i] = (mdns_txt_item_t){"id", id[i]};
        a[i].addr.u_addr.ip4.addr = htonl(0x0a4d0000 | (i + 1));
        r[i] = (mdns_result_t){.next = i < 8 ? &r[i + 1] : NULL, .txt = &t[i], .txt_count = 1, .addr = &a[i]};
    }
    usleep(ms * 1000);
    *out = r;
    return ESP_OK;
}

#if CONFIG_ARIA_LOW_DELAY
static volatile double s_air_loss = 5;   // of the direct packets, %
static int s_ear = -1;
static void (*volatile s_heard[2])(const uint8_t *, int);

static void *ear_thread(void *arg)
{
    uint8_t buf[1600];
    for (;;) {
        ssize_t n = recv(s_ear, buf, sizeof(buf), 0);
        for (int i = 0; i < 2 && n > 0 && !s_cut && s_heard[i]; i++) s_heard[i](buf, (int)n);
    }
    return NULL;
}

esp_err_t direct_listen(void (*fn)(const uint8_t *, int))
{
    struct sockaddr_in r = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK), .sin_port = htons(s_base + 4 * s_no + 2)};
    static pthread_mutex_t mx = PTHREAD_MUTEX_INITIALIZER;
    pthread_mutex_lock(&mx);
    int i = 0;
    while (i < 2 && s_heard[i] && s_heard[i] != fn) i++;
    if (i < 2) s_heard[i] = fn;
    pthread_mutex_unlock(&mx);
    if (i) return ESP_OK;
    s_ear = socket(AF_INET, SOCK_DGRAM, 0);
    if (bind(s_ear, (struct sockaddr *)&r, sizeof(r))) return ESP_FAIL;
    pthread_t th;
    pthread_create(&th, NULL, ear_thread, NULL);
    return ESP_OK;
}

esp_err_t direct_prepare(void) { return ESP_OK; }

bool direct_send(const uint8_t *data, int len)
{
    static int fd = -1;
    if (fd < 0) fd = socket(AF_INET, SOCK_DGRAM, 0);
    double at = pc_us() + 400 - s_jitter * log(rnd()) + (rnd() < 0.02 ? 15000 * rnd() : 0);   // waits for a free channel: once for all
    for (int i = 1; i <= 9; i++) {
        if (i == s_no || s_cut || rnd() * 100 < s_air_loss) continue;
        flying_t *f = malloc(sizeof(*f));
        *f = (flying_t){.at = at, .fd = fd, .port = s_base + 4 * i + 2, .len = len};
        memcpy(f->data, data, len);
        pthread_mutex_lock(&s_air_m);
        flying_t **p = &s_air;
        while (*p && (*p)->at < f->at) p = &(*p)->next;
        f->next = *p;
        *p = f;
        pthread_mutex_unlock(&s_air_m);
    }
    return true;
}
#endif

static volatile int s_delay_ms;
int output_delay_ms(void) { return s_delay_ms; }
static double s_sleep_end;
void sleep_set_s(int seconds) { s_sleep_end = seconds ? pc_us() + seconds * 1e6 : 0; }
int sleep_left_s(void) { return s_sleep_end > pc_us() ? (int)((s_sleep_end - pc_us()) / 1e6 + 1) : 0; }

// ---- the rest of the firmware -------------------------------------------------------------------------

extern const uint8_t no_chime_start[] __asm("_binary_chime_raw_start");
extern const uint8_t no_chime_end[] __asm("_binary_chime_raw_end");
const uint8_t no_chime_start[4] = {0}, no_chime_end[4] = {0};
void leds_set_playing(bool on) {}
void eq_init(uint32_t rate) {}
void eq_set_rate(uint32_t rate) {}
int eq_process(int which, int32_t *buf, int frames) { return 0; }
void eq_idle(int which) {}
void eq_count_clipped(uint32_t n) {}

// A source: "pull" writes as fast as the buffer takes it (DLNA, TCP), "push" by its own clock (AirPlay, USB).
static struct { uint32_t rate, id; int bits; bool push; double ppm; double frames; uint32_t first; } s_src;
static volatile int s_src_gen;
static volatile bool s_hold;   // the source sends nothing

static void *source_thread(void *arg)
{
    int gen = s_src_gen;
    typeof(s_src) c = s_src;
    static _Thread_local int32_t pcm[352 * 2];
    double start = pc_us();
    for (double done = 0; done < c.frames && gen == s_src_gen; done += 352) {
        for (double from = pc_us(); s_hold && gen == s_src_gen;) {
            usleep(1000);
            start += pc_us() - from;
            from = pc_us();
        }
        for (int i = 0; i < 352; i++) {
            uint32_t n = c.first + (uint32_t)done + i;
            uint32_t low = c.bits > 16 ? (n & 0xff) << 8 : 0;
            pcm[2 * i] = (int32_t)(n << 16 | low);
            pcm[2 * i + 1] = (int32_t)((n >> 16) << 16 | low);
        }
        if (c.push) {   // in small bursts
            sleep_until(start + floor(done / 352 / 3) * 3 * 352 * 1e6 / (c.rate * (1 + c.ppm * 1e-6)));
        }
        for (size_t off = 0; off < sizeof(pcm) && gen == s_src_gen;) {
            off += audio_write(c.id, (uint8_t *)pcm + off, sizeof(pcm) - off, 50);
        }
    }
    if (gen == s_src_gen) audio_stream_end(c.id);
    return NULL;
}

// Line-in: what linein.c does in a group. Two sines, 1000 and 330 Hz of our clock.
static void *line_thread(void *arg)
{
    int gen = s_src_gen;
    uint32_t seen = s_adc;
    const uint32_t rate = s_src.rate;
    static int32_t pcm[FRAMES * 2];
    for (uint64_t n = 0; gen == s_src_gen;) {
        while (seen == s_adc) usleep(200);
        seen++;
        for (int i = 0; i < FRAMES; i++, n++) {
            pcm[2 * i] = (int32_t)(0.5 * 2147483648.0 * sin(2 * M_PI * fmod(n * 1000.0 / rate, 1)));
            pcm[2 * i + 1] = (int32_t)(0.5 * 2147483648.0 * sin(2 * M_PI * fmod(n * 330.0 / rate, 1)));
        }
        audio_stats_t st;
        audio_get_stats(&st);
        if (st.buffered_ms <= st.target_ms + 30) audio_write(s_src.id, pcm, sizeof(pcm), 0);
    }
    return NULL;
}

// What usb_audio.c does with a computer that ignores the feedback: the same sines, by a clock of its own.
static void *usb_thread(void *arg)
{
    int gen = s_src_gen;
    typeof(s_src) c = s_src;
    static int32_t pcm[48 * 2];
    double start = pc_us();
    for (uint64_t n = 0; gen == s_src_gen;) {
        for (int i = 0; i < 48; i++, n++) {
            pcm[2 * i] = (int32_t)(0.5 * 2147483648.0 * sin(2 * M_PI * fmod(n * 1000.0 / c.rate, 1)));
            pcm[2 * i + 1] = (int32_t)(0.5 * 2147483648.0 * sin(2 * M_PI * fmod(n * 330.0 / c.rate, 1)));
        }
        sleep_until(start + n * 1e6 / (c.rate * (1 + c.ppm * 1e-6)));
        audio_write(c.id, pcm, sizeof(pcm), 0);
    }
    return NULL;
}

// What AirPlay and USB do after something else has cut them off.
static void *back_thread(void *arg)
{
    while (!audio_stream_may_resume(s_src.id)) usleep(20000);
    const audio_stream_cfg_t cfg = {.source = "back", .prebuffer_ms = 300, .max_fill_ms = 600,
        .sample_rate = s_src.rate, .format = AUDIO_FMT_S32, .bits = s_src.bits};
    s_src_gen++;
    s_src.id = audio_stream_begin(&cfg);
    return source_thread(NULL);
}

int main(int argc, char **argv)
{
    if (argc != 7) return 1;
    s_no = atoi(argv[1]);
    s_base = atoi(argv[2]);
    s_ppm = atof(argv[3]);
    s_loss = atof(argv[4]);
    s_jitter = atof(argv[5]);
    if (strcmp(argv[6], "-")) s_out = fopen(argv[6], "w");
#ifdef SIM_MAC_OUT
    else if ((s_early = mac_out_start(pc_us)) < 0) return 4;
#endif
    s_offset = 1e6 + 1e9 * rnd() - pc_us();   // every speaker started at another time
    pthread_t th;
    pthread_create(&th, NULL, air_thread, NULL);
    audio_init();
    audio_set_volume(100, false);
    if (sync_start() != ESP_OK) return 2;

    char line[512], what[16];
    while (fgets(line, sizeof(line), stdin)) {
        char *rest = strchr(line, ' ');
        sscanf(line, "%15s", what);
        rest = rest ? rest + 1 : "";
        if (!strcmp(what, "nvs")) {   // before "lead": what an earlier run saved
            snprintf(s_nvs, sizeof(s_nvs), "%s", rest);
        } else if (!strcmp(what, "lead")) {
            if (group_start() != ESP_OK) return 3;
        } else if (!strcmp(what, "group")) {
            char err[96] = "";
            esp_err_t e = group_set(rest, err, sizeof(err));
            printf("%s\n", e ? err : "ok");
        } else if (!strcmp(what, "json")) {
            char json[GROUP_JSON_SIZE];
            group_json(json, sizeof(json));
            printf("%s\n", json);
        } else if (!strcmp(what, "unread")) {   // every UDP socket: its port, and the bytes that wait in it
            for (int fd = 3; fd < 64; fd++) {
                int type = 0, n = 0;
                struct sockaddr_in a = {0};
                socklen_t tl = sizeof(type), al = sizeof(a);
                if (getsockopt(fd, SOL_SOCKET, SO_TYPE, &type, &tl) || type != SOCK_DGRAM) continue;
                getsockname(fd, (struct sockaddr *)&a, &al);
                ioctl(fd, FIONREAD, &n);
                printf("%d:%d ", ntohs(a.sin_port), n);
            }
            printf("\n");
        } else if (!strcmp(what, "stats")) {
            audio_stats_t a;
            sync_stats_t s;
            audio_get_stats(&a);
            sync_get_stats(&s);
            printf("{\"state\":\"%s\",\"source\":\"%s\",\"buffered_ms\":%u,\"target_ms\":%u,\"underruns\":%u,\"drops\":%u,"
                   "\"rate\":%u,\"bits\":%d,\"leader\":\"%s\",\"error_us\":%d,\"received\":%u,\"recovered\":%u,\"lost\":%u,\"late\":%u,\"resyncs\":%u,"
                   "\"volume\":%d,\"muted\":%d,\"sleep\":%d,\"heard_ms\":%.1f}\n",
                   audio_state_name(a.state), a.source, a.buffered_ms, a.target_ms, a.underruns,
                   a.drift_drops + a.drift_repeats, (unsigned)a.sample_rate, a.bits, s.leader, s.error_us, s.received, s.recovered, s.lost, s.late, s.resyncs, a.volume, a.muted, sleep_left_s(), group_delay_ms());
        } else if (!strcmp(what, "sent")) {   // speaker: how many packets with audio it was sent
            printf("%d\n", s_audio_to[atoi(rest) & 0xff]);
        } else if (!strcmp(what, "freeze")) {   // speaker, ms: the Wi-Fi to it stands still
            int to = 0, ms = 0;
            sscanf(rest, "%d %d", &to, &ms);
            s_frozen[to & 0xff] = pc_us() + ms * 1e3;
        } else if (!strcmp(what, "slow")) {   // speaker, ms: everything takes so much longer to there
            int to = 0, ms = 0;
            sscanf(rest, "%d %d", &to, &ms);
            s_slow[to & 0xff] = ms * 1e3;
        } else if (!strcmp(what, "coded")) {
            s_takes_coded = atoi(rest);
        } else if (!strcmp(what, "narrow")) {   // speaker, kbit/s: no more gets there
            int to = 0, kbps = 0;
            sscanf(rest, "%d %d", &to, &kbps);
            s_narrow[to & 0xff] = kbps;
        } else if (!strcmp(what, "saved")) {
            for (char *c = s_nvs; *c; c++) putchar(*c == '\n' ? '|' : *c);
            putchar('\n');
        } else if (!strcmp(what, "play")) {   // rate bits push|pull ppm level_ms seconds first_frame
            char mode[8];
            double secs;
            int level;
            s_src_gen++;
            sscanf(rest, "%u %d %7s %lf %d %lf %u", &s_src.rate, &s_src.bits, mode, &s_src.ppm, &level, &secs, &s_src.first);
            s_src.push = !strcmp(mode, "push");
            s_src.frames = secs * s_src.rate;
            const audio_stream_cfg_t cfg = {
                .source = mode[2] == 's' ? "push" : "pull", .prebuffer_ms = level, .max_fill_ms = s_src.push ? 4000 : 2 * level,
                .drift_correct = s_src.push, .sample_rate = s_src.rate, .format = AUDIO_FMT_S32, .bits = s_src.bits,
            };
            s_src.id = audio_stream_begin(&cfg);
            pthread_create(&th, NULL, source_thread, NULL);
        } else if (!strcmp(what, "back")) {
            pthread_create(&th, NULL, back_thread, NULL);
        } else if (!strcmp(what, "line")) {   // rate
            s_src_gen++;
            s_src.rate = atoi(rest);
            const audio_stream_cfg_t cfg = {.source = "linein", .prebuffer_ms = 20, .max_fill_ms = 500,
                .sample_rate = s_src.rate, .format = AUDIO_FMT_S32, .bits = 24, .direct = true};
            s_src.id = audio_stream_begin(&cfg);
            pthread_create(&th, NULL, line_thread, NULL);
        } else if (!strcmp(what, "usb")) {   // rate ppm
            s_src_gen++;
            sscanf(rest, "%u %lf", &s_src.rate, &s_src.ppm);
            const audio_stream_cfg_t cfg = {.source = "usb", .prebuffer_ms = 50, .max_fill_ms = 250, .drift_correct = true,
                .sample_rate = s_src.rate, .format = AUDIO_FMT_S32, .bits = 24, .low = true};
            s_src.id = audio_stream_begin(&cfg);
            pthread_create(&th, NULL, usb_thread, NULL);
        } else if (!strcmp(what, "wave")) {
            char name[300];
            snprintf(name, sizeof(name), "%s.wave", argv[6]);
            s_wave = fopen(name, "wb");
#if CONFIG_ARIA_LOW_DELAY
        } else if (!strcmp(what, "air")) {
            s_air_loss = atof(rest);
#endif
        } else if (!strcmp(what, "low")) {
            group_set_low_delay(atoi(rest));
        } else if (!strcmp(what, "pause")) {
            audio_stream_pause(s_src.id, atoi(rest));
        } else if (!strcmp(what, "flush")) {
            audio_stream_flush(s_src.id);
        } else if (!strcmp(what, "hold")) {
            s_hold = atoi(rest);
        } else if (!strcmp(what, "stop")) {
            s_src_gen++;
            audio_stream_stop(s_src.id);
        } else if (!strcmp(what, "tone")) {
            audio_play_tone(440, 100);
        } else if (!strcmp(what, "cut")) {
            s_cut = atoi(rest);
        } else if (!strcmp(what, "delay")) {
            s_delay_ms = atoi(rest);
        } else if (!strcmp(what, "all")) {     // the group's volume
            group_set_volume(atoi(rest));
        } else if (!strcmp(what, "allmute")) {
            group_set_mute(atoi(rest));
        } else if (!strcmp(what, "limit")) {
            audio_set_volume_limit(atoi(rest));
        } else if (!strcmp(what, "channel")) {
            audio_set_channel(atoi(rest));
        } else if (!strcmp(what, "sleep")) {
            sleep_set_s(atoi(rest));
        } else if (!strcmp(what, "fade")) {
            audio_set_fade(atof(rest));
        } else if (!strcmp(what, "volume")) {
            audio_set_volume(atoi(rest), false);
        } else if (!strcmp(what, "mute")) {
            audio_set_mute(atoi(rest));
#ifdef SIM_MAC_OUT
        } else if (!strcmp(what, "speakers")) {
            uint32_t n, missing;
            mac_out_stats(&n, &missing);
            printf("{\"buffers\":%u,\"short\":%u}\n", n, missing);
#endif
        }
        fflush(stdout);
    }
    if (s_wave) fclose(s_wave);
    if (s_out) fclose(s_out);
    _exit(0);
}
