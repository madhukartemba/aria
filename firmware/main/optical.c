#include "optical.h"

#include <stdlib.h>
#include "driver/gpio.h"
#include "driver/i2s_std.h"
#include "esp_cache.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_rom_gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "i2s_private.h"   // the driver's: see big_buffers()
#include "nvs.h"
#include "sdkconfig.h"
#include "soc/gpio_sig_map.h"
#if CONFIG_IDF_TARGET_ESP32S31
#define OPTICAL_PORT I2S_NUM_0               // the DAC is on the other one
#define OPTICAL_SIGNAL I2S0_O_SD_PAD_OUT_IDX
#else
#include "soc/i2s_struct.h"
#define OPTICAL_PORT I2S_NUM_1
#define OPTICAL_SIGNAL I2S1O_SD_OUT_IDX
#endif
#include "spdif.h"

#if CONFIG_ARIA_OPTICAL

static const char *TAG = "optical";

// Eight buffers of 240 frames are ten blocks of S/PDIF's 192: they can be played round and round.
#define BUFFERS     8
#define BUFFER_SIZE (OPTICAL_FRAMES * 16)
#define LEAD        4           // buffers between the one being played and the one being written: 10 ms at 96 kHz

static SemaphoreHandle_t s_mx;  // everything but the counter
static i2s_chan_handle_t s_tx;  // NULL = off
static uint32_t s_rate;
static spdif_t *s_enc;
static uint32_t *s_bufs[BUFFERS];   // the driver's, in PSRAM
static uint32_t s_silent;           // a bit for each: silence is in it
static volatile uint32_t s_played;   // buffers since the start
static uint32_t s_next;              // to be written
static volatile bool s_on;
static uint32_t s_gaps;             // blocks played twice or left out while music played
static bool s_flowing;

static bool IRAM_ATTR on_sent(i2s_chan_handle_t h, i2s_event_data_t *ev, void *ctx)
{
    s_played = s_played + 1;
    return false;
}

static void encode(uint32_t index, const int32_t *pcm)   // pcm NULL: silence
{
    uint32_t *out = s_bufs[index % BUFFERS];
    const uint32_t bit = 1u << index % BUFFERS;
    if (pcm) {
        int i = 0;
        while (i < 2 * OPTICAL_FRAMES && !pcm[i]) i++;
        if (i == 2 * OPTICAL_FRAMES) pcm = NULL;      // headphones play instead, for example
    }
    if (!pcm && (s_silent & bit)) return;             // the same silence is there already
    s_silent = pcm ? s_silent & ~bit : s_silent | bit;
    s_enc->frame = index * OPTICAL_FRAMES % 192;
    for (int i = 0; i < OPTICAL_FRAMES; i++) {
        spdif_frame(s_enc, pcm ? pcm[2 * i] : 0, pcm ? pcm[2 * i + 1] : 0, out + 4 * i);
        // The DMA reads the PSRAM, not the cache. In pieces, since interrupts wait meanwhile
        if (i % 16 == 15) esp_cache_msync(out + 4 * (i - 15), 256, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    }
}

// The driver takes its buffers from internal RAM only, and 30 KB are never free there with Bluetooth on. So it gets tiny ones, and these
// are exchanged for ones in PSRAM, which the DMA can read as well. From then on they are the driver's: it frees them with the channel.
static esp_err_t big_buffers(void)
{
    i2s_dma_t *dma = &s_tx->dma;
    const gdma_transfer_config_t from_psram = {.max_data_burst_size = 32, .access_ext_mem = true};
    esp_err_t err = gdma_config_transfer(dma->dma_chan, &from_psram);
    for (int i = 0; i < BUFFERS && err == ESP_OK; i++) {
        uint8_t *big = heap_caps_aligned_alloc(64, BUFFER_SIZE, MALLOC_CAP_SPIRAM);
        if (!big) return ESP_ERR_NO_MEM;
        free(dma->bufs[i]);
        dma->bufs[i] = big;
        dma->desc[i]->buf = big;
        dma->desc[i]->size = dma->desc[i]->length = BUFFER_SIZE;
#if SOC_CACHE_INTERNAL_MEM_VIA_L1CACHE
        esp_cache_msync(dma->desc[i], sizeof(*dma->desc[i]), ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_UNALIGNED);
#endif
        s_bufs[i] = (uint32_t *)big;
    }
    dma->buf_size = BUFFER_SIZE;
    return err;
}

// Callers hold s_mx.
static void stop(void)
{
    if (!s_tx) return;
    i2s_channel_disable(s_tx);
    i2s_del_channel(s_tx);
    s_tx = NULL;
    gpio_reset_pin(CONFIG_ARIA_OPTICAL_GPIO);
#if CONFIG_ARIA_OPTICAL_GPIO2 >= 0
    gpio_reset_pin(CONFIG_ARIA_OPTICAL_GPIO2);
#endif
}

static esp_err_t start(void)
{
    i2s_chan_config_t chan = I2S_CHANNEL_DEFAULT_CONFIG(OPTICAL_PORT, I2S_ROLE_MASTER);
    chan.dma_desc_num = BUFFERS;
    chan.dma_frame_num = 8;     // until big_buffers()
    esp_err_t err = i2s_new_channel(&chan, &s_tx, NULL);
    if (err != ESP_OK) {
        s_tx = NULL;
        return err;
    }
    i2s_std_config_t cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(2 * s_rate),
        .slot_cfg = I2S_STD_MSB_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {.mclk = I2S_GPIO_UNUSED, .bclk = I2S_GPIO_UNUSED, .ws = I2S_GPIO_UNUSED,
                     .dout = CONFIG_ARIA_OPTICAL_GPIO, .din = I2S_GPIO_UNUSED},
    };
    cfg.clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_128;   // 256 x the sample rate, as for the DAC
#if CONFIG_IDF_TARGET_ESP32S31
    cfg.clk_cfg.clk_src = I2S_CLK_SRC_APLL;              // and from the same PLL
#endif
    const i2s_event_callbacks_t cbs = {.on_sent = on_sent};
    if ((err = i2s_channel_init_std_mode(s_tx, &cfg)) == ESP_OK) err = i2s_channel_register_event_callback(s_tx, &cbs, NULL);
    if (err == ESP_OK) err = big_buffers();
    spdif_init(s_enc, s_rate);
    s_silent = 0;
    for (uint32_t i = 0; i < BUFFERS && err == ESP_OK; i++) encode(i, NULL);
    gpio_set_drive_capability(CONFIG_ARIA_OPTICAL_GPIO, GPIO_DRIVE_CAP_3);
#if CONFIG_ARIA_OPTICAL_GPIO2 >= 0
    gpio_set_direction(CONFIG_ARIA_OPTICAL_GPIO2, GPIO_MODE_OUTPUT);
    gpio_set_drive_capability(CONFIG_ARIA_OPTICAL_GPIO2, GPIO_DRIVE_CAP_3);
    esp_rom_gpio_connect_out_signal(CONFIG_ARIA_OPTICAL_GPIO2, OPTICAL_SIGNAL, false, false);
#endif
    s_played = s_next = 0;
    s_flowing = false;
    if (err == ESP_OK) err = i2s_channel_enable(s_tx);
#if !CONFIG_IDF_TARGET_ESP32S31
    I2S1.tx_clkm_div_conf.val = I2S0.tx_clkm_div_conf.val;   // the DAC's clock may be trimmed just now
#endif
    if (err != ESP_OK) {
        i2s_del_channel(s_tx);
        s_tx = NULL;
    }
    return err;
}

static esp_err_t apply(void)
{
    xSemaphoreTake(s_mx, portMAX_DELAY);
    stop();
    esp_err_t err = ESP_OK;
    if (s_on) {
        if (!s_enc) s_enc = heap_caps_malloc(sizeof(*s_enc), MALLOC_CAP_INTERNAL);
        err = s_enc ? start() : ESP_ERR_NO_MEM;
        ESP_LOGI(TAG, "on, %lu Hz: %s", (unsigned long)s_rate, esp_err_to_name(err));
    }
    xSemaphoreGive(s_mx);
    return err;
}

void optical_set_rate(uint32_t rate)
{
    s_rate = rate;
    if (s_on) apply();
}

void optical_release_clock(void)
{
    xSemaphoreTake(s_mx, portMAX_DELAY);
    stop();
    xSemaphoreGive(s_mx);
}

#if !CONFIG_IDF_TARGET_ESP32S31
void optical_trim(uint32_t clkm_div)
{
    xSemaphoreTake(s_mx, portMAX_DELAY);
    if (s_tx) I2S1.tx_clkm_div_conf.val = clkm_div;
    xSemaphoreGive(s_mx);
}
#endif

void optical_write(const int32_t *pcm)
{
    if (!s_on || xSemaphoreTake(s_mx, 0) != pdTRUE) return;
    uint32_t played = s_played;
    if (s_tx) {
        int32_t ahead = (int32_t)(s_next - played);   // 0 = being played now
        if (ahead < 1) {                              // the first one after silence, or held up
            if (s_flowing) s_gaps++;
            s_next = played + LEAD;
            ahead = LEAD;
        }
        s_flowing = pcm != NULL;
        if (ahead < BUFFERS) {
            encode(s_next, pcm);
            s_next++;
        } else if (pcm) {
            s_gaps++;
        }
    }
    xSemaphoreGive(s_mx);
}

void optical_silence(void)
{
    if (!s_on) return;
    // What has been written still has to be played, and the one being played cannot be changed.
    for (int i = 0; i < BUFFERS; i++) {
        optical_write(NULL);
        vTaskDelay(pdMS_TO_TICKS(OPTICAL_FRAMES * 1000 / s_rate + 1));
    }
}

uint32_t optical_gaps(void)
{
    return s_gaps;
}

bool optical_enabled(void)
{
    return s_on;
}

esp_err_t optical_set_enabled(bool on)
{
    s_on = on;
    esp_err_t err = apply();
    if (err != ESP_OK) {
        s_on = false;
        return err;
    }
    nvs_handle_t h;
    if ((err = nvs_open("device", NVS_READWRITE, &h)) == ESP_OK) {
        err = nvs_set_u8(h, "optical", on);
        if (err == ESP_OK) err = nvs_commit(h);
        nvs_close(h);
    }
    return err;
}

void optical_init(uint32_t rate)
{
    uint8_t on = 0;
    nvs_handle_t h;
    if (nvs_open("device", NVS_READONLY, &h) == ESP_OK) {
        nvs_get_u8(h, "optical", &on);
        nvs_close(h);
    }
    s_mx = xSemaphoreCreateMutex();
    s_rate = rate;
    s_on = on;
    if (on) apply();
}

#endif
