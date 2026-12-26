#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_a2dp_api.h"
#include "esp_err.h"

// Packs and unpacks what goes through the air by Bluetooth, for both directions: AAC where the other side knows it, else SBC,
// which every device knows. A task of its own does it, since the stack's callbacks must not take long.
typedef struct {
    // Received sound, 16 bits, interleaved if stereo
    void (*heard)(const int16_t *pcm, size_t samples, uint32_t rate, bool mono);
    // Sound to send, stereo, 44.1 kHz. Must always give all of it.
    void (*need)(int16_t *pcm, size_t frames);
} bt_codec_cb_t;

esp_err_t bt_codec_open(const bt_codec_cb_t *cb);
esp_err_t bt_codec_offer(bool send);  // tells the stack what we know; after the profile's init, before any connection
void bt_codec_close(void);            // waits until nothing of the stack is used any more: before that goes down

// From the stack's callbacks; none of them waits.
void bt_codec_agreed(const esp_a2d_mcc_t *mcc);
void bt_codec_received(esp_a2d_conn_hdl_t conn, esp_a2d_audio_buff_t *packet);
void bt_codec_send(esp_a2d_conn_hdl_t conn, uint16_t mtu);   // starts sending, at the pace of the sound
void bt_codec_pause(void);

const char *bt_codec_name(void);      // "AAC", "SBC" or ""
int bt_codec_kbps(void);
uint32_t bt_codec_lost(void);         // packets that could not be sent or decoded
