#include "sdkconfig.h"

#if CONFIG_ARIA_BLUETOOTH

#include "bt_codec.h"

#include <string.h>
#include "esp_aac_dec.h"
#include "esp_aac_enc.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_sbc_dec.h"
#include "esp_sbc_enc.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

static const char *TAG = "bt codec";

#define RATE        44100             // what we send
#define QUEUE       40                // packets of 15 to 23 ms; the stack itself keeps 25
#define PCM_BYTES   8192              // 1024 frames of AAC take half of it
#define PACKED      2048
#define AAC_BPS     256000            // as phones do; less if the packets are too small for it
#define AAC_MAX_BPS 320000            // to receive
#define AAC_MIN_BPS 114000            // the encoder's limit
#define OVERHEAD    20                // of AAC in a packet
#define SBC_FRAMES  15                // four bits for the number
#define BEHIND_US   150000            // later than this: go on from now instead of sending a burst

enum { AGREED, PACKET, SEND, PAUSE, CLOSE };

typedef struct {
    uint8_t what;
    uint16_t mtu;
    esp_a2d_conn_hdl_t conn;
    union {
        esp_a2d_mcc_t mcc;
        esp_a2d_audio_buff_t *packet;
    };
} job_t;

static bt_codec_cb_t s_cb;
static QueueHandle_t s_jobs;
static SemaphoreHandle_t s_closed;
static volatile bool s_open;
static volatile int s_type = -1, s_kbps;
static volatile uint32_t s_lost;

// Only the task's:
static esp_a2d_mcc_t s_mcc;
static uint32_t s_rate;
static bool s_mono;
static void *s_dec, *s_enc;           // one of the two libraries', see s_mcc.type
static uint8_t *s_pcm, *s_packed;
static bool s_sending;
static esp_a2d_conn_hdl_t s_conn;
static int s_mtu, s_room, s_bps, s_frames;   // a packet, its part for sound; of AAC; one frame's length
static int64_t s_from, s_sent;        // a time, and how many frames since then
static uint32_t s_stamp;

static bool aac(void)
{
    return s_mcc.type == ESP_A2D_MCT_M24;
}

static void drop_coders(void)
{
    if (s_dec) aac() ? esp_aac_dec_close(s_dec) : esp_sbc_dec_close(s_dec);
    if (s_enc) aac() ? esp_aac_enc_close(s_enc) : esp_sbc_enc_close(s_enc);
    s_dec = s_enc = NULL;
    s_sending = false;
}

static void start_sending(esp_a2d_conn_hdl_t conn, int mtu);

static void agree(const esp_a2d_mcc_t *mcc)
{
    const bool sending = s_sending;
    drop_coders();
    s_mcc = *mcc;
    if (aac()) {
        const esp_a2d_cie_m24_t *a = &mcc->cie.m24_info;
        s_rate = a->samp_freq2 & ESP_A2D_M24_CIE_SF2_48K ? 48000 : 44100;
        s_mono = !(a->ch & ESP_A2D_M24_CIE_CH_2);
        s_bps = a->br1 << 16 | a->br2 << 8 | a->br3;
        s_kbps = s_bps / 1000;
    } else {
        const esp_a2d_cie_sbc_t *b = &mcc->cie.sbc_info;
        s_rate = b->samp_freq & ESP_A2D_SBC_CIE_SF_48K ? 48000 : b->samp_freq & ESP_A2D_SBC_CIE_SF_44K ? 44100
               : b->samp_freq & ESP_A2D_SBC_CIE_SF_32K ? 32000 : 16000;
        s_mono = b->ch_mode & ESP_A2D_SBC_CIE_CH_MODE_MONO;
        s_kbps = 0;
    }
    s_type = mcc->type;
    ESP_LOGI(TAG, "%s, %lu Hz%s", bt_codec_name(), (unsigned long)s_rate, s_mono ? ", mono" : "");
    if (sending) start_sending(s_conn, s_mtu);   // changed on the way
}

// ---- receiving --------------------------------------------------------------------

static bool open_decoder(void)
{
    esp_audio_err_t err;
    if (aac()) {
        esp_aac_dec_cfg_t cfg = {.sample_rate = s_rate, .channel = s_mono ? 1 : 2, .bits_per_sample = 16, .no_adts_header = true};
        err = esp_aac_dec_open(&cfg, sizeof(cfg), &s_dec);
    } else {
        esp_sbc_dec_cfg_t cfg = {.sbc_mode = ESP_SBC_MODE_STD, .ch_num = s_mono ? 1 : 2, .enable_plc = false};
        err = esp_sbc_dec_open(&cfg, sizeof(cfg), &s_dec);
    }
    if (err != ESP_AUDIO_ERR_OK) {
        ESP_LOGE(TAG, "decoder: %d", err);
        s_dec = NULL;
    }
    return s_dec;
}

static void unpack(const esp_a2d_audio_buff_t *packet)
{
    if (s_type < 0 || (!s_dec && !open_decoder())) return;
    esp_audio_dec_in_raw_t in = {.buffer = packet->data, .len = packet->data_len};
    size_t samples = 0;
    while (in.len) {
        esp_audio_dec_out_frame_t out = {.buffer = s_pcm + samples * 2, .len = PCM_BYTES - samples * 2};
        esp_audio_dec_info_t info = {0};
        in.consumed = 0;
        const esp_audio_err_t err = aac() ? esp_aac_dec_decode(s_dec, &in, &out, &info) : esp_sbc_dec_decode(s_dec, &in, &out, &info);
        if (err == ESP_AUDIO_ERR_BUFF_NOT_ENOUGH && samples) {
            s_cb.heard((const int16_t *)s_pcm, samples, s_rate, s_mono);
            samples = 0;
            continue;
        }
        if (err != ESP_AUDIO_ERR_OK || !in.consumed || in.consumed > in.len) {
            s_lost++;                 // the rest of the packet cannot be made sense of
            break;
        }
        samples += out.decoded_size / 2;
        in.buffer += in.consumed;
        in.len -= in.consumed;
    }
    if (samples) s_cb.heard((const int16_t *)s_pcm, samples, s_rate, s_mono);
}

// ---- sending ----------------------------------------------------------------------

static bool open_encoder(void)
{
    esp_audio_err_t err;
    int in = 0, out = 0;
    if (aac()) {
        // On average three quarters of a packet, because hard passages take more than their share
        const int fits = (int64_t)s_room * 3 / 4 * 8 * RATE / 1024;
        if (s_bps <= 0 || s_bps > AAC_BPS) s_bps = AAC_BPS;
        if (s_bps > fits) s_bps = fits;
        if (s_bps < AAC_MIN_BPS) s_bps = AAC_MIN_BPS;
        if (s_mono && s_bps > 160000) s_bps = 160000;
        esp_aac_enc_config_t cfg = {.sample_rate = RATE, .channel = s_mono ? 1 : 2, .bits_per_sample = 16, .bitrate = s_bps};
        err = esp_aac_enc_open(&cfg, sizeof(cfg), &s_enc);
        if (err == ESP_AUDIO_ERR_OK) err = esp_aac_enc_get_frame_size(s_enc, &in, &out);
        s_kbps = s_bps / 1000;
    } else {
        const esp_a2d_cie_sbc_t *b = &s_mcc.cie.sbc_info;
        esp_sbc_enc_config_t cfg = {
            .sbc_mode = ESP_SBC_MODE_STD, .sample_rate = RATE, .bits_per_sample = 16, .bitpool = b->max_bitpool,
            .allocation_method = b->alloc_mthd & ESP_A2D_SBC_CIE_ALLOC_MTHD_SNR ? ESP_SBC_ALLOC_SNR : ESP_SBC_ALLOC_LOUDNESS,
            .ch_mode = s_mono ? ESP_SBC_CH_MODE_MONO : b->ch_mode & ESP_A2D_SBC_CIE_CH_MODE_JOINT_STEREO ? ESP_SBC_CH_MODE_JOINT_STEREO
                     : b->ch_mode & ESP_A2D_SBC_CIE_CH_MODE_STEREO ? ESP_SBC_CH_MODE_STEREO : ESP_SBC_CH_MODE_DUAL,
            .block_length = b->block_len & ESP_A2D_SBC_CIE_BLOCK_LEN_16 ? 16 : b->block_len & ESP_A2D_SBC_CIE_BLOCK_LEN_12 ? 12
                          : b->block_len & ESP_A2D_SBC_CIE_BLOCK_LEN_8 ? 8 : 4,
            .sub_bands_num = b->num_subbands & ESP_A2D_SBC_CIE_NUM_SUBBANDS_8 ? 8 : 4,
        };
        err = esp_sbc_enc_open(&cfg, sizeof(cfg), &s_enc);
        if (err == ESP_AUDIO_ERR_OK) err = esp_sbc_enc_get_frame_size(s_enc, &in, &out);
    }
    s_frames = in / 2 / (s_mono ? 1 : 2);
    if (err == ESP_AUDIO_ERR_OK && s_frames > 0 && s_frames * 4 <= PCM_BYTES && out <= PACKED) return true;
    ESP_LOGE(TAG, "encoder: %d, frames of %d, up to %d bytes", err, s_frames, out);
    if (s_enc) aac() ? esp_aac_enc_close(s_enc) : esp_sbc_enc_close(s_enc);
    s_enc = NULL;
    return false;
}

static void start_sending(esp_a2d_conn_hdl_t conn, int mtu)
{
    if (s_type < 0 || s_rate != RATE) {
        ESP_LOGE(TAG, "nothing agreed on");
        return;
    }
    s_conn = conn;
    s_mtu = mtu;
    s_room = mtu - (aac() ? OVERHEAD : 1);
    if (!s_enc && !open_encoder()) return;
    s_from = esp_timer_get_time();
    s_sent = 0;
    s_sending = true;
}

// One frame, to s_packed + at. Returns its length.
static int pack_frame(int at)
{
    int16_t *pcm = (int16_t *)s_pcm;
    s_cb.need(pcm, s_frames);
    s_sent += s_frames;
    if (s_mono) {
        for (int i = 0; i < s_frames; i++) pcm[i] = (pcm[2 * i] + pcm[2 * i + 1]) / 2;
    }
    esp_audio_enc_in_frame_t in = {.buffer = s_pcm, .len = s_frames * (s_mono ? 2 : 4)};
    esp_audio_enc_out_frame_t out = {.buffer = s_packed + at, .len = PACKED - at};
    const esp_audio_err_t err = aac() ? esp_aac_enc_process(s_enc, &in, &out) : esp_sbc_enc_process(s_enc, &in, &out);
    return err == ESP_AUDIO_ERR_OK ? (int)out.encoded_bytes : 0;
}

static void send_packet(void)
{
    int bytes = 0, frames = 0, last;
    const uint32_t stamp = s_stamp;
    do {                              // of SBC as many frames as a packet takes
        last = pack_frame(bytes);
        s_stamp += s_frames;
        bytes += last;
        frames++;
    } while (!aac() && last && frames < SBC_FRAMES && bytes + last <= s_room && bytes + last <= PACKED - last);
    if (!aac()) s_kbps = (int64_t)last * 8 * RATE / s_frames / 1000;
    if (!last) {
        s_lost++;
        return;
    }
    if (bytes > s_room) {             // AAC only: a frame cannot be split, so the next ones have to be smaller
        s_lost++;
        if (s_bps > AAC_MIN_BPS) {
            s_bps = s_bps * 9 / 10 > AAC_MIN_BPS ? s_bps * 9 / 10 : AAC_MIN_BPS;
            esp_aac_enc_set_bitrate(s_enc, s_bps);
            s_kbps = s_bps / 1000;
        }
        return;
    }
    esp_a2d_audio_buff_t *packet = esp_a2d_audio_buff_alloc(bytes);
    if (!packet) {
        s_lost++;
        return;
    }
    memcpy(packet->data, s_packed, bytes);
    packet->data_len = bytes;
    packet->number_frame = frames;
    packet->timestamp = stamp;
    if (esp_a2d_source_audio_data_send(s_conn, packet) != ESP_OK) {   // the stack's queue is full: the air is
        esp_a2d_audio_buff_free(packet);
        s_lost++;
    }
}

static int64_t next_at(void)
{
    return s_from + s_sent * 1000000 / RATE;
}

// ---- the task ---------------------------------------------------------------------

static void codec_task(void *arg)
{
    for (;;) {
        TickType_t wait = portMAX_DELAY;
        if (s_sending) {
            const int64_t now = esp_timer_get_time(), late = now - next_at();
            if (late > BEHIND_US) {
                s_from = now;
                s_sent = 0;
            }
            if (late >= 0) send_packet();
            const int64_t left = next_at() - esp_timer_get_time();
            wait = left <= 0 ? 0 : pdMS_TO_TICKS(left / 1000) + 1;
        }
        job_t job;
        if (!xQueueReceive(s_jobs, &job, wait)) continue;
        switch (job.what) {
        case AGREED:
            agree(&job.mcc);
            break;
        case PACKET:
            if (s_open) unpack(job.packet);
            esp_a2d_audio_buff_free(job.packet);
            break;
        case SEND:
            start_sending(job.conn, job.mtu);
            break;
        case PAUSE:
            s_sending = false;
            break;
        case CLOSE:
            drop_coders();
            s_type = -1;
            s_kbps = 0;
            xSemaphoreGive(s_closed);
            break;
        }
    }
}

// ---- for the others ---------------------------------------------------------------

esp_err_t bt_codec_open(const bt_codec_cb_t *cb)
{
    s_cb = *cb;
    if (!s_jobs) {
        s_jobs = xQueueCreate(QUEUE + 8, sizeof(job_t));
        s_closed = xSemaphoreCreateBinary();
        s_pcm = heap_caps_malloc(PCM_BYTES, MALLOC_CAP_SPIRAM);
        s_packed = heap_caps_malloc(PACKED, MALLOC_CAP_SPIRAM);
        // Above DLNA's decoder, which has seconds of buffer. AAC needs a deep stack.
        if (!s_jobs || !s_closed || !s_pcm || !s_packed ||
            xTaskCreatePinnedToCoreWithCaps(codec_task, "bt_codec", 16384, NULL, 7, NULL, 0, MALLOC_CAP_SPIRAM) != pdPASS) {
            if (s_jobs) vQueueDelete(s_jobs);
            if (s_closed) vSemaphoreDelete(s_closed);
            heap_caps_free(s_pcm);
            heap_caps_free(s_packed);
            s_jobs = NULL;
            return ESP_ERR_NO_MEM;
        }
    }
    s_lost = 0;
    s_open = true;
    return ESP_OK;
}

esp_err_t bt_codec_offer(bool send)
{
    // The stack takes the first one that both sides know
    esp_a2d_mcc_t aac_ = {.type = ESP_A2D_MCT_M24}, sbc = {.type = ESP_A2D_MCT_SBC};
    const uint32_t bps = send ? AAC_BPS : AAC_MAX_BPS;
    aac_.cie.m24_info = (esp_a2d_cie_m24_t) {
        .obj_type = (send ? 0 : ESP_A2D_M24_CIE_OBJ_TYPE_4_AAC_LC) | ESP_A2D_M24_CIE_OBJ_TYPE_2_AAC_LC,   // the latter everybody knows
        .samp_freq1 = ESP_A2D_M24_CIE_SF1_44K, .samp_freq2 = send ? 0 : ESP_A2D_M24_CIE_SF2_48K,
        .ch = ESP_A2D_M24_CIE_CH_2 | (send ? 0 : ESP_A2D_M24_CIE_CH_1), .vbr = ESP_A2D_M24_CIE_VBR_SUPPORT,
        .br1 = bps >> 16, .br2 = bps >> 8 & 255, .br3 = bps & 255,
    };
    sbc.cie.sbc_info = (esp_a2d_cie_sbc_t) {.samp_freq = send ? ESP_A2D_SBC_CIE_SF_44K : 15, .ch_mode = 15, .block_len = 15,
                                            .num_subbands = 3, .alloc_mthd = 3, .min_bitpool = 2, .max_bitpool = 53};
    esp_err_t (*const offer)(uint8_t, const esp_a2d_mcc_t *) = send ? esp_a2d_source_register_stream_endpoint : esp_a2d_sink_register_stream_endpoint;
    const esp_err_t err = offer(0, &aac_);
    return err == ESP_OK ? offer(1, &sbc) : err;
}

void bt_codec_close(void)
{
    if (!s_jobs || !s_open) return;
    s_open = false;
    const job_t job = {.what = CLOSE};
    xSemaphoreTake(s_closed, 0);
    xQueueSend(s_jobs, &job, portMAX_DELAY);
    xSemaphoreTake(s_closed, portMAX_DELAY);
}

static void post(const job_t *job)
{
    if (s_open && xQueueSend(s_jobs, job, 0) != pdTRUE) ESP_LOGE(TAG, "queue full");
}

void bt_codec_agreed(const esp_a2d_mcc_t *mcc)
{
    const job_t job = {.what = AGREED, .mcc = *mcc};
    if (mcc->type == ESP_A2D_MCT_M24 || mcc->type == ESP_A2D_MCT_SBC) post(&job);
}

void bt_codec_received(esp_a2d_conn_hdl_t conn, esp_a2d_audio_buff_t *packet)
{
    const job_t job = {.what = PACKET, .packet = packet};
    // Some places stay free for the other jobs, which must not get lost
    if (s_open && uxQueueSpacesAvailable(s_jobs) > 8 && xQueueSend(s_jobs, &job, 0) == pdTRUE) return;
    esp_a2d_audio_buff_free(packet);
    s_lost++;
}

void bt_codec_send(esp_a2d_conn_hdl_t conn, uint16_t mtu)
{
    const job_t job = {.what = SEND, .conn = conn, .mtu = mtu};
    post(&job);
}

void bt_codec_pause(void)
{
    const job_t job = {.what = PAUSE};
    post(&job);
}

const char *bt_codec_name(void)
{
    return s_type == ESP_A2D_MCT_M24 ? "AAC" : s_type == ESP_A2D_MCT_SBC ? "SBC" : "";
}

int bt_codec_kbps(void)
{
    return s_kbps;
}

uint32_t bt_codec_lost(void)
{
    return s_lost;
}

#endif