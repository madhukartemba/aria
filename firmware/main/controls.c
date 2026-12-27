#include "controls.h"

#include "audio.h"
#include "bluetooth.h"
#include "display.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

static const char *TAG = "controls";

#define PAIR        (-1)
#define VOLUME_STEP 5          // per swipe

static void act(int cmd)
{
#if CONFIG_ARIA_BLUETOOTH
    if (cmd == PAIR) {
        bluetooth_pair(true);
        display_wake();
        return;
    }
#endif
    transport_t t;
    char err[64];
    transport_get(&t);
    if (!t.source[0]) {
        display_wake();
        return;
    }
    display_show_action(cmd == TRANSPORT_NEXT ? DISPLAY_NEXT : cmd == TRANSPORT_PREV ? DISPLAY_PREVIOUS : t.playing ? DISPLAY_PAUSE : DISPLAY_PLAY);
    if (transport_command(cmd, 0, err, sizeof(err)) != ESP_OK) {
        ESP_LOGW(TAG, "%s", err);
        display_show_action(DISPLAY_UNAVAILABLE);
    }
}

static void controls_task(void *arg)
{
    for (int cmd;;) {
        if (xQueueReceive((QueueHandle_t)arg, &cmd, portMAX_DELAY)) act(cmd);
    }
}

static void later(int cmd)
{
    // Made at the first use: a board without anything to touch does not need it
    static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
    static QueueHandle_t queue;
    if (!queue) {
        QueueHandle_t q = xQueueCreate(4, sizeof(int));
        if (!q) return;
        taskENTER_CRITICAL(&lock);
        const bool first = !queue;
        if (first) queue = q;
        taskEXIT_CRITICAL(&lock);
        if (!first) vQueueDelete(q);
        // Its stack is in internal RAM, since pairing saves its setting in flash
        else if (xTaskCreatePinnedToCore(controls_task, "controls", 4096, q, 4, NULL, 0) != pdPASS) ESP_LOGE(TAG, "no memory");
    }
    xQueueSend(queue, &cmd, 0);
}

void controls_act(transport_cmd_t cmd)
{
    later(cmd);
}

void controls_pair(void)
{
    later(PAIR);
}

void controls_volume(int by)
{
    const int v = audio_get_volume() + by;
    if (by > 0 && audio_get_mute()) audio_set_mute(false);
    audio_set_volume(v < 0 ? 0 : v > 100 ? 100 : v, true);
    display_show_volume();     // also when it is at its end already
}

void controls_gesture(gesture_t g, float mm)
{
    static float rest;         // part of a volume step left over from the last slide
    switch (g) {
    case GESTURE_TAP:   controls_act(TRANSPORT_PLAYPAUSE); break;
    case GESTURE_LEFT:  controls_act(TRANSPORT_PREV); break;
    case GESTURE_RIGHT: controls_act(TRANSPORT_NEXT); break;
    case GESTURE_UP:    controls_volume(VOLUME_STEP); break;
    case GESTURE_DOWN:  controls_volume(-VOLUME_STEP); break;
    case GESTURE_HOLD:
        rest = 0;
        display_show_volume();
        break;
    case GESTURE_SLIDE: {
        rest += mm;
        const int by = (int)rest;
        rest -= by;
        if (by) controls_volume(by);
        break;
    }
    default: break;
    }
}
