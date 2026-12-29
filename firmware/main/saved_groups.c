#include "saved_groups.h"

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "name.h"
#include "nvs.h"

static const char *TAG = "saved_groups";

static const char EMPTY[] = "rev 0\n";
static char *s_text;             // SAVED_GROUPS_SIZE
static SemaphoreHandle_t s_mx;

// The number of the list, -1 if it is none
static long long check(const char *t)
{
    if (strlen(t) >= SAVED_GROUPS_SIZE || strncmp(t, "rev ", 4) || t[4] < '0' || t[4] > '9') return -1;
    char *p;
    const long long rev = strtoll(t + 4, &p, 10);
    if (p - t > 14 || *p++ != '\n') return -1;
    while (*p) {
        const size_t name = strcspn(p, "\t\n");
        if (!name || name > NAME_MAX_LEN || p[name] != '\t') return -1;
        for (size_t i = 0; i < name; i++) {
            if ((unsigned char)p[i] < 0x20 || p[i] == 0x7f) return -1;
        }
        p += name;
        do {
            p++;
            if (strspn(p, "0123456789ABCDEF") != 12) return -1;
            p += 12;
        } while (*p == ' ');
        if (*p++ != '\n') return -1;
    }
    return rev;
}

esp_err_t saved_groups_init(void)
{
    s_mx = xSemaphoreCreateMutex();
    s_text = heap_caps_malloc(SAVED_GROUPS_SIZE, MALLOC_CAP_SPIRAM);
    if (!s_mx || !s_text) return ESP_ERR_NO_MEM;
    nvs_handle_t h;
    size_t n = SAVED_GROUPS_SIZE;
    bool ok = false;
    if (nvs_open("group", NVS_READONLY, &h) == ESP_OK) {
        ok = nvs_get_str(h, "saved", s_text, &n) == ESP_OK && check(s_text) >= 0;
        nvs_close(h);
    }
    if (!ok) strcpy(s_text, EMPTY);
    return ESP_OK;
}

void saved_groups_get(char *out, size_t n)
{
    xSemaphoreTake(s_mx, portMAX_DELAY);
    strlcpy(out, s_text, n);
    xSemaphoreGive(s_mx);
}

esp_err_t saved_groups_set(const char *text)
{
    const long long rev = check(text);
    if (rev < 0) return ESP_ERR_INVALID_ARG;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    const long long mine = check(s_text);
    const int order = strcmp(text, s_text);
    esp_err_t err = ESP_OK;
    if (rev < mine || (rev == mine && order < 0)) {
        err = ESP_ERR_INVALID_VERSION;
    } else if (order) {
        nvs_handle_t h;
        err = nvs_open("group", NVS_READWRITE, &h);
        if (err == ESP_OK) {
            err = nvs_set_str(h, "saved", text);
            if (err == ESP_OK) err = nvs_commit(h);
            nvs_close(h);
        }
        if (err == ESP_OK) strcpy(s_text, text);
        else ESP_LOGE(TAG, "not saved: %s", esp_err_to_name(err));
    }
    xSemaphoreGive(s_mx);
    return err;
}
