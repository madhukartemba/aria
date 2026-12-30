#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

typedef enum {
    RTP_CODEC_ALAC,
    RTP_CODEC_L16,    // big-endian 16-bit PCM
} rtp_codec_t;

typedef struct {
    rtp_codec_t codec;
    uint32_t fmtp[11];        // ALAC parameters from the SDP
    bool encrypted;
    uint8_t aes_key[16];
    uint8_t aes_iv[16];
    uint32_t client_ip;       // network byte order
    uint16_t client_control_port;
    uint16_t client_timing_port;
} rtp_params_t;

typedef struct {
    uint32_t packets;
    uint32_t resend_requests;
    uint32_t resent_received;
    uint32_t lost;
    uint32_t decode_errors;
    float kbps;               // of the coded sound, on average over the last seconds
} rtp_stats_t;

// Opens the three UDP sockets and returns their local ports.
esp_err_t rtp_start(const rtp_params_t *p, uint16_t *audio_port, uint16_t *control_port, uint16_t *timing_port);
void rtp_record(void);                       // RECORD: open the audio session
void rtp_flush(bool have_rtptime, uint32_t rtptime);   // pause/seek: drop queued audio
void rtp_stop(void);
bool rtp_running(void);
void rtp_get_stats(rtp_stats_t *out);
