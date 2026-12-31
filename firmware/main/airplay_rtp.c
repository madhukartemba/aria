// AirPlay 1 (RAOP) audio transport: three UDP sockets (audio, control, timing),
// AES-128-CBC decryption, ALAC/L16 decoding, a small reorder buffer that asks
// the sender to resend missing packets, then in-order PCM into audio_write().

#include "airplay_rtp.h"

#include <inttypes.h>
#include <string.h>
#include "aes/esp_aes.h"
#include "alac_wrap.h"
#include "audio.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "sdkconfig.h"

static const char *TAG = "rtp";

#define SLOTS          256     // reorder buffer, ~2 s of 352-frame packets
#define MAX_FRAMES     1024    // largest packet we accept, in frames
#define GIVE_UP_AFTER  48      // packets newer than a hole before we stop waiting (~380 ms)
#define MAX_RESEND     64      // larger gaps are not worth asking for

typedef struct {
    uint16_t seq;
    uint16_t frames;
    bool ready;
    int16_t *pcm;              // frames * 2 samples
} slot_t;

static const audio_stream_cfg_t AIRPLAY_CFG = {
    .source = "airplay",
    .prebuffer_ms = CONFIG_ARIA_AIRPLAY_LATENCY_MS,
    .max_fill_ms = CONFIG_ARIA_BUFFER_CAPACITY_MS,
    .drift_correct = true,
};

static SemaphoreHandle_t s_lock;
static SemaphoreHandle_t s_done;
static volatile bool s_running, s_stop;
static rtp_params_t s_p;
static int s_audio_fd = -1, s_ctrl_fd = -1, s_timing_fd = -1;
static esp_aes_context s_aes;
static TaskHandle_t s_task;
static alac_wrap_t *s_alac;
static uint32_t s_frames_per_packet;

static slot_t *s_slots;
static int16_t *s_pcm_pool;
static int16_t *s_silence;

static uint32_t s_audio_id;
static bool s_have_next;
static uint16_t s_next_seq, s_high_seq;
static uint16_t s_resend_counter;
static bool s_flush_pending;
static uint32_t s_flush_rtptime;

static rtp_stats_t s_stats;

static inline uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] << 8 | p[1]); }
static inline uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static inline void wr16(uint8_t *p, uint16_t v) { p[0] = v >> 8; p[1] = v; }
static inline void wr32(uint8_t *p, uint32_t v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }

static void ntp_now(uint8_t *out8)
{
    int64_t us = esp_timer_get_time();
    uint32_t sec = (uint32_t)(us / 1000000) + 0x83AA7E80u;   // NTP epoch offset
    uint32_t frac = (uint32_t)(((uint64_t)(us % 1000000) << 32) / 1000000);
    wr32(out8, sec);
    wr32(out8 + 4, frac);
}

static void send_to_client(int fd, uint16_t port, const uint8_t *buf, size_t len)
{
    if (!port) {
        return;
    }
    struct sockaddr_in to = {
        .sin_family = AF_INET,
        .sin_port = htons(port),
        .sin_addr.s_addr = s_p.client_ip,
    };
    sendto(fd, buf, len, 0, (struct sockaddr *)&to, sizeof(to));
}

static void request_resend(uint16_t first, uint16_t count)
{
    uint8_t pkt[8] = {0x80, 0xD5};
    wr16(pkt + 2, s_resend_counter++);
    wr16(pkt + 4, first);
    wr16(pkt + 6, count);
    send_to_client(s_ctrl_fd, s_p.client_control_port, pkt, sizeof(pkt));
    s_stats.resend_requests++;
}

static void send_timing_request(void)
{
    uint8_t pkt[32] = {0x80, 0xD2, 0x00, 0x07};
    ntp_now(pkt + 24);
    send_to_client(s_timing_fd, s_p.client_timing_port, pkt, sizeof(pkt));
}

static void reset_reorder(void)
{
    s_have_next = false;
    for (int i = 0; i < SLOTS; i++) {
        s_slots[i].ready = false;
    }
}

// Decrypt + decode one payload into slot; returns false on error.
static bool decode_into(slot_t *slot, uint8_t *payload, size_t len)
{
    static uint8_t clear[MAX_FRAMES * 4 + 64];
    if (len > sizeof(clear)) {
        return false;
    }
    if (s_p.encrypted) {
        uint8_t iv[16];
        memcpy(iv, s_p.aes_iv, 16);   // IV restarts for every packet
        size_t n = len & ~(size_t)15; // a trailing partial block is sent in the clear
        if (n) {
            esp_aes_crypt_cbc(&s_aes, ESP_AES_DECRYPT, n, iv, payload, clear);
        }
        memcpy(clear + n, payload + n, len - n);
    } else {
        memcpy(clear, payload, len);
    }

    if (s_p.codec == RTP_CODEC_ALAC) {
        uint32_t frames = alac_wrap_decode(s_alac, clear, len, slot->pcm, MAX_FRAMES);
        if (frames == 0) {
            return false;
        }
        slot->frames = frames;
    } else {
        size_t frames = len / 4;
        if (frames > MAX_FRAMES) frames = MAX_FRAMES;
        for (size_t i = 0; i < frames * 2; i++) {
            slot->pcm[i] = (int16_t)(clear[2 * i] << 8 | clear[2 * i + 1]);
        }
        slot->frames = frames;
    }
    return true;
}

static void emit(const int16_t *pcm, size_t frames)
{
    // The audio buffer is far larger than the latency target, so this only
    // blocks briefly if the sender bursts.
    audio_write(s_audio_id, pcm, frames * 4, pdMS_TO_TICKS(30));
}

// Push everything that is now in order; give up on holes that are too old.
static void drain(void)
{
    while (s_have_next) {
        slot_t *slot = &s_slots[s_next_seq % SLOTS];
        if (slot->ready && slot->seq == s_next_seq) {
            emit(slot->pcm, slot->frames);
            slot->ready = false;
            s_next_seq++;
            continue;
        }
        if ((int16_t)(s_high_seq - s_next_seq) >= GIVE_UP_AFTER) {
            emit(s_silence, s_frames_per_packet);
            s_stats.lost++;
            s_next_seq++;
            continue;
        }
        break;
    }
}

// Another source cut us off, but the sender is still playing: carry on once it is over.
static bool take_back(bool resent)
{
    if (resent || !audio_stream_may_resume(s_audio_id)) {
        return false;
    }
    ESP_LOGI(TAG, "speaker is free again, resuming");
    s_audio_id = audio_stream_begin(&AIRPLAY_CFG);
    reset_reorder();
    return true;
}

static void handle_audio(const uint8_t *rtp, size_t len, bool resent)
{
    if (len <= 12) {
        return;
    }
    uint16_t seq = rd16(rtp + 2);
    uint32_t ts = rd32(rtp + 4);

    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (!audio_stream_active(s_audio_id) && !take_back(resent)) {
        goto out;   // not recording yet, or another source has the speaker
    }
    if (s_flush_pending) {
        if ((int32_t)(ts - s_flush_rtptime) < 0) {
            goto out;   // audio from before the pause/seek
        }
        s_flush_pending = false;
    }

    s_stats.packets++;
    if (resent) {
        s_stats.resent_received++;
    }

    if (!s_have_next) {
        s_have_next = true;
        s_next_seq = seq;
        s_high_seq = seq - 1;
    }
    int16_t d = (int16_t)(seq - s_next_seq);
    if (d < 0) {
        goto out;   // already played or given up on
    }
    if (d >= SLOTS) {
        ESP_LOGW(TAG, "seq jumped %d packets, resyncing", d);
        reset_reorder();
        s_have_next = true;
        s_next_seq = seq;
        s_high_seq = seq - 1;
    }

    slot_t *slot = &s_slots[seq % SLOTS];
    if (slot->ready && slot->seq == seq) {
        goto out;   // duplicate
    }
    if (!decode_into(slot, (uint8_t *)rtp + 12, len - 12)) {
        s_stats.decode_errors++;
        goto out;
    }
    const float kbps = (len - 12) * 8 * 44.1f / s_frames_per_packet;
    s_stats.kbps += s_stats.kbps > 0 ? (kbps - s_stats.kbps) / 512 : kbps;
    slot->seq = seq;
    slot->ready = true;

    int16_t gap = (int16_t)(seq - s_high_seq);
    if (gap > 1 && gap - 1 <= MAX_RESEND) {
        request_resend(s_high_seq + 1, gap - 1);
    }
    if (gap > 0) {
        s_high_seq = seq;
    }
    drain();
out:
    xSemaphoreGive(s_lock);
}

static int udp_open(uint16_t *port)
{
    int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_ANY)};
    if (fd < 0 || bind(fd, (struct sockaddr *)&a, sizeof(a)) != 0) {
        if (fd >= 0) close(fd);
        return -1;
    }
    int rcvbuf = 64 * 1024;
    setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof(rcvbuf));
    socklen_t alen = sizeof(a);
    getsockname(fd, (struct sockaddr *)&a, &alen);
    *port = ntohs(a.sin_port);
    return fd;
}

static void rtp_task(void *arg)
{
    static uint8_t buf[MAX_FRAMES * 4 + 64];
    int64_t next_timing = 0;

    while (!s_stop) {
        int64_t now = esp_timer_get_time();
        if (now >= next_timing) {
            send_timing_request();
            next_timing = now + 3000000;
        }

        fd_set rf;
        FD_ZERO(&rf);
        FD_SET(s_audio_fd, &rf);
        FD_SET(s_ctrl_fd, &rf);
        FD_SET(s_timing_fd, &rf);
        int maxfd = s_audio_fd;
        if (s_ctrl_fd > maxfd) maxfd = s_ctrl_fd;
        if (s_timing_fd > maxfd) maxfd = s_timing_fd;
        struct timeval tv = {.tv_sec = 0, .tv_usec = 100000};
        if (select(maxfd + 1, &rf, NULL, NULL, &tv) <= 0) {
            continue;
        }

        // Drain each socket completely: packets arrive in bursts.
        if (FD_ISSET(s_audio_fd, &rf)) {
            int n;
            while ((n = recv(s_audio_fd, buf, sizeof(buf), MSG_DONTWAIT)) > 0) {
                if (n > 12 && (buf[1] & 0x7F) == 0x60) {
                    handle_audio(buf, n, false);
                }
            }
        }
        if (FD_ISSET(s_ctrl_fd, &rf)) {
            int n;
            while ((n = recv(s_ctrl_fd, buf, sizeof(buf), MSG_DONTWAIT)) > 0) {
                if (n > 16 && (buf[1] & 0x7F) == 0x56) {
                    handle_audio(buf + 4, n - 4, true);   // resent packet, wrapped
                }
                // 0x54 sync packets are ignored for now: we hold a fixed latency.
            }
        }
        if (FD_ISSET(s_timing_fd, &rf)) {
            struct sockaddr_in from;
            socklen_t flen = sizeof(from);
            int n = recvfrom(s_timing_fd, buf, sizeof(buf), 0, (struct sockaddr *)&from, &flen);
            if (n >= 32 && (buf[1] & 0x7F) == 0x52) {
                uint8_t reply[32] = {0x80, 0xD3, 0x00, 0x07};
                memcpy(reply + 8, buf + 24, 8);   // origin = their transmit time
                ntp_now(reply + 16);
                ntp_now(reply + 24);
                sendto(s_timing_fd, reply, sizeof(reply), 0, (struct sockaddr *)&from, flen);
            }
        }
    }

    close(s_audio_fd);
    close(s_ctrl_fd);
    close(s_timing_fd);
    s_audio_fd = s_ctrl_fd = s_timing_fd = -1;
    xSemaphoreGive(s_done);
    vTaskSuspend(NULL);   // rtp_stop() deletes it
}

static void free_buffers(void)
{
    if (s_alac) {
        alac_wrap_free(s_alac);
        s_alac = NULL;
    }
    heap_caps_free(s_slots);
    heap_caps_free(s_pcm_pool);
    heap_caps_free(s_silence);
    s_slots = NULL;
    s_pcm_pool = s_silence = NULL;
    esp_aes_free(&s_aes);
}

esp_err_t rtp_start(const rtp_params_t *p, uint16_t *audio_port, uint16_t *control_port, uint16_t *timing_port)
{
    if (!s_lock) {
        s_lock = xSemaphoreCreateMutex();
        s_done = xSemaphoreCreateBinary();
    }
    rtp_stop();

    s_p = *p;
    memset(&s_stats, 0, sizeof(s_stats));
    s_frames_per_packet = p->codec == RTP_CODEC_ALAC ? p->fmtp[0] : 352;
    if (s_frames_per_packet == 0 || s_frames_per_packet > MAX_FRAMES) {
        ESP_LOGE(TAG, "unsupported frames per packet %" PRIu32, s_frames_per_packet);
        return ESP_ERR_NOT_SUPPORTED;
    }

    if (p->codec == RTP_CODEC_ALAC) {
        s_alac = alac_wrap_new(p->fmtp);
        if (!s_alac) {
            ESP_LOGE(TAG, "ALAC init failed");
            return ESP_FAIL;
        }
    }
    esp_aes_init(&s_aes);
    if (p->encrypted) {
        esp_aes_setkey(&s_aes, p->aes_key, 128);
    }

    s_slots = heap_caps_calloc(SLOTS, sizeof(slot_t), MALLOC_CAP_SPIRAM);
    s_pcm_pool = heap_caps_malloc((size_t)SLOTS * MAX_FRAMES * 4, MALLOC_CAP_SPIRAM);
    s_silence = heap_caps_calloc(MAX_FRAMES, 4, MALLOC_CAP_SPIRAM);
    if (!s_slots || !s_pcm_pool || !s_silence) {
        free_buffers();
        return ESP_ERR_NO_MEM;
    }
    for (int i = 0; i < SLOTS; i++) {
        s_slots[i].pcm = s_pcm_pool + (size_t)i * MAX_FRAMES * 2;
    }
    reset_reorder();
    s_flush_pending = false;
    s_audio_id = 0;

    s_audio_fd = udp_open(audio_port);
    s_ctrl_fd = udp_open(control_port);
    s_timing_fd = udp_open(timing_port);
    if (s_audio_fd < 0 || s_ctrl_fd < 0 || s_timing_fd < 0) {
        if (s_audio_fd >= 0) close(s_audio_fd);
        if (s_ctrl_fd >= 0) close(s_ctrl_fd);
        if (s_timing_fd >= 0) close(s_timing_fd);
        free_buffers();
        return ESP_FAIL;
    }

    s_stop = false;
    // Its stack was in internal RAM once: with Bluetooth on there were not always 6 KB in one piece, and without the task nobody
    // took the packets, until Wi-Fi had no buffers left and rtp_stop() waited for ever (2026-12-31).
    if (xTaskCreatePinnedToCoreWithCaps(rtp_task, "airplay_rtp", 6144, NULL, 14, &s_task, 0, MALLOC_CAP_SPIRAM) != pdPASS) {
        ESP_LOGE(TAG, "no memory");
        close(s_audio_fd);
        close(s_ctrl_fd);
        close(s_timing_fd);
        free_buffers();
        return ESP_ERR_NO_MEM;
    }
    s_running = true;
    ESP_LOGI(TAG, "listening: audio %u control %u timing %u (%s, %s)", *audio_port, *control_port,
             *timing_port, p->codec == RTP_CODEC_ALAC ? "ALAC" : "L16",
             p->encrypted ? "encrypted" : "clear");
    return ESP_OK;
}

void rtp_record(void)
{
    if (!s_running) {
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (!audio_stream_active(s_audio_id)) {
        s_audio_id = audio_stream_begin(&AIRPLAY_CFG);
        reset_reorder();
    }
    xSemaphoreGive(s_lock);
}

void rtp_flush(bool have_rtptime, uint32_t rtptime)
{
    if (!s_running) {
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    reset_reorder();
    s_flush_pending = have_rtptime;
    s_flush_rtptime = rtptime;
    audio_stream_flush(s_audio_id);
    xSemaphoreGive(s_lock);
}

void rtp_stop(void)
{
    if (!s_running) {
        return;
    }
    s_stop = true;
    xSemaphoreTake(s_done, portMAX_DELAY);   // task has closed its sockets
    vTaskDeleteWithCaps(s_task);
    s_task = NULL;
    s_running = false;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    audio_stream_stop(s_audio_id);
    s_audio_id = 0;
    ESP_LOGI(TAG, "stopped: %" PRIu32 " packets, %" PRIu32 " resend requests, %" PRIu32
             " resent, %" PRIu32 " lost", s_stats.packets, s_stats.resend_requests,
             s_stats.resent_received, s_stats.lost);
    free_buffers();
    xSemaphoreGive(s_lock);
}

bool rtp_running(void)
{
    return s_running;
}

void rtp_get_stats(rtp_stats_t *out)
{
    *out = s_stats;
}
