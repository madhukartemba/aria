// Sleep timer. The last half minute fades out, apart from the volume setting, so nothing has to
// be put back. Then the source is paused, as with the button. One that cannot be paused (raw
// TCP, another speaker's group, an AirPlay sender without remote control) is muted until it ends.

#include "sleep.h"

#include <string.h>
#include "audio.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "group.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "transport.h"

static const char *TAG = "sleep";

#define FADE_US  30000000LL
#define PAUSE_MS 5000        // for the source to stop after it was asked to
#define GAP_MS   10000       // the longest silence between two songs

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static int64_t s_end;        // esp_timer time; 0 = off
static TaskHandle_t s_task;

static int64_t end_time(void)
{
    portENTER_CRITICAL(&s_mux);
    int64_t t = s_end;
    portEXIT_CRITICAL(&s_mux);
    return t;
}

static bool sounding(void)
{
    audio_stats_t st;
    audio_get_stats(&st);
    return st.state == AUDIO_PLAYING && !st.paused && st.quiet_ms < 1500;
}

static void pause_music(void)
{
    // Between two songs nothing sounds, and the next one would play on. The fade keeps it silent meanwhile.
    for (int ms = 0; ms < GAP_MS && !sounding() && !end_time(); ms += 100) {
        audio_stats_t st;
        audio_get_stats(&st);
        if (st.state == AUDIO_IDLE || st.paused) return;
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    if (end_time()) return;
    transport_t t;
    transport_get(&t);
    char err[96];
    if (t.playing && transport_command(TRANSPORT_PLAYPAUSE, 0, err, sizeof(err)) != ESP_OK) {
        ESP_LOGW(TAG, "could not pause: %s", err);
    }
    for (int ms = 0; ms < PAUSE_MS && sounding() && !end_time(); ms += 100) vTaskDelay(pdMS_TO_TICKS(100));
    if (!sounding() || end_time() || audio_get_mute()) return;
    ESP_LOGI(TAG, "muted until this ends");
    group_set_mute(true);
    vTaskDelay(pdMS_TO_TICKS(300));   // until the others know: they would hear the end of the fade
    audio_set_fade(1);
    // Until it ends, or somebody unmutes or sets the timer again.
    audio_stats_t st;
    do {
        vTaskDelay(pdMS_TO_TICKS(500));
        audio_get_stats(&st);
    } while (st.source[0] && audio_get_mute() && !end_time());
    group_set_mute(false);
}

static void sleep_task(void *arg)
{
    for (;;) {
        int64_t end = end_time();
        if (!end) {
            audio_set_fade(1);
            ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
            continue;
        }
        int64_t left = end - esp_timer_get_time();
        if (left > 0) {
            float f = left < FADE_US ? (float)left / FADE_US : 1;
            audio_set_fade(f * f);
            ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(left < FADE_US ? 50 : 1000));
            continue;
        }
        portENTER_CRITICAL(&s_mux);
        bool now = s_end == end;   // else it was set again just now
        if (now) s_end = 0;
        portEXIT_CRITICAL(&s_mux);
        if (!now) continue;
        ESP_LOGI(TAG, "time to sleep");
        audio_set_fade(0);
        pause_music();
    }
}

void sleep_set(int minutes)
{
    sleep_set_s(minutes < 0 ? 0 : minutes > SLEEP_MAX_MIN ? SLEEP_MAX_MIN * 60 : minutes * 60);
}

void sleep_set_s(int seconds)
{
    static bool made;            // the web server's task and those of a group call this
    portENTER_CRITICAL(&s_mux);
    s_end = seconds ? esp_timer_get_time() + seconds * 1000000LL : 0;
    const bool make = seconds && !made;
    if (make) made = true;
    portEXIT_CRITICAL(&s_mux);
    // The task never writes flash.
    if (make && xTaskCreatePinnedToCoreWithCaps(sleep_task, "sleep", 6144, NULL, 4, &s_task, 0, MALLOC_CAP_SPIRAM) != pdPASS) {
        s_task = NULL;
        portENTER_CRITICAL(&s_mux);
        s_end = 0;
        made = false;
        portEXIT_CRITICAL(&s_mux);
        return;
    }
    if (s_task) xTaskNotifyGive(s_task);
}

int sleep_left_s(void)
{
    int64_t end = end_time(), left = end ? end - esp_timer_get_time() : 0;
    return left > 0 ? (int)((left + 999999) / 1000000) : 0;
}
