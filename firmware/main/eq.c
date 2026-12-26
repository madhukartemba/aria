#include "eq.h"

#include <ctype.h>
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "eq_dsp.h"
#include "esp_cpu.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"

static const char *TAG = "eq";

#define SAVE_VERSION 1
#define RAMP_MS 20

typedef struct {
    uint32_t version;
    eq_config_t cfg;
} saved_t;

static SemaphoreHandle_t s_lock;     // settings; also held while designing filters
static eq_config_t s_cfg = {.auto_preamp = 1};
static uint32_t s_rate;
static volatile float s_preamp_db;
static esp_timer_handle_t s_save_timer;

// Next plan for the audio task.
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static eq_plan_t s_next;
static uint32_t s_version, s_jump_version;   // of s_next; the last one that came with another sample rate

// One for what plays, one for the line-in that is mixed in. Audio task only.
static struct {
    eq_state_t st;
    uint32_t seen, rate;
    bool jump;                       // nothing to hear: take effect at once
    volatile float load;             // share of one core, percent
} s_eq[2];
static volatile uint32_t s_clipped;

static const char *const TYPES[EQ_TYPES] = {"PK", "LS", "HS", "LP", "HP", "NO"};

// Caller holds s_lock.
static void redesign(bool jump)
{
    static eq_plan_t plan;
    eq_make_plan(&s_cfg, s_rate, &plan);
    s_preamp_db = plan.preamp_db;
    portENTER_CRITICAL(&s_mux);
    s_next = plan;
    s_version++;
    if (jump) s_jump_version = s_version;
    portEXIT_CRITICAL(&s_mux);
}

static void save(void *arg)
{
    saved_t s = {.version = SAVE_VERSION};
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s.cfg = s_cfg;
    xSemaphoreGive(s_lock);
    nvs_handle_t h;
    if (nvs_open("audio", NVS_READWRITE, &h) != ESP_OK) return;
    esp_err_t err = nvs_set_blob(h, "eq", &s, sizeof s);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    ESP_LOGI(TAG, "saved: %s", esp_err_to_name(err));
}

static bool valid(const eq_band_t *b)
{
    bool shelf = b->type == EQ_LOW_SHELF || b->type == EQ_HIGH_SHELF;
    return b->type < EQ_TYPES && b->freq >= 20 && b->freq <= 20000 && fabsf(b->gain) <= EQ_MAX_GAIN &&
           b->q >= EQ_MIN_Q && b->q <= (shelf ? EQ_MAX_SHELF_Q : EQ_MAX_Q);
}

void eq_init(uint32_t rate)
{
    s_lock = xSemaphoreCreateMutex();
    s_rate = rate;
    const esp_timer_create_args_t ta = {.callback = save, .name = "eq_save"};
    esp_timer_create(&ta, &s_save_timer);
    nvs_handle_t h;
    if (nvs_open("audio", NVS_READONLY, &h) == ESP_OK) {
        saved_t s;
        size_t n = sizeof s;
        if (nvs_get_blob(h, "eq", &s, &n) == ESP_OK && n == sizeof s && s.version == SAVE_VERSION &&
            s.cfg.bands <= EQ_MAX_BANDS && s.cfg.preamp <= 0) {
            bool ok = true;
            for (int i = 0; i < s.cfg.bands; i++) ok &= valid(&s.cfg.band[i]);
            if (ok) s_cfg = s.cfg;
        }
        nvs_close(h);
    }
    redesign(true);
    ESP_LOGI(TAG, "%s, %d bands", s_cfg.on ? "on" : "off", s_cfg.bands);
}

bool eq_enabled(void)
{
    return s_cfg.on;
}

// ---- text format ----------------------------------------------------------

// Next blank-separated word of *p (cut off in place), or NULL.
static char *word(char **p)
{
    char *s = *p + strspn(*p, " \t");
    if (!*s) return NULL;
    char *e = s + strcspn(s, " \t");
    *p = *e ? e + 1 : e;
    *e = '\0';
    return s;
}

static bool number(char **p, float *out)
{
    char *w = word(p), *end;
    if (!w) return false;
    *out = strtof(w, &end);
    return end != w && !*end && isfinite(*out);
}

static int band_type(const char *w)
{
    static const struct { const char *name; uint8_t type; } T[] = {
        {"PK", EQ_PEAK}, {"PEQ", EQ_PEAK}, {"LS", EQ_LOW_SHELF}, {"LSC", EQ_LOW_SHELF}, {"LSQ", EQ_LOW_SHELF},
        {"HS", EQ_HIGH_SHELF}, {"HSC", EQ_HIGH_SHELF}, {"HSQ", EQ_HIGH_SHELF}, {"LP", EQ_LOW_PASS},
        {"LPQ", EQ_LOW_PASS}, {"HP", EQ_HIGH_PASS}, {"HPQ", EQ_HIGH_PASS}, {"NO", EQ_NOTCH},
    };
    for (size_t i = 0; i < sizeof T / sizeof T[0]; i++) {
        if (!strcasecmp(w, T[i].name)) return T[i].type;
    }
    return -1;
}

// "ON PK Fc 105 Hz Gain -3.5 dB Q 1.41". Returns an error text or NULL; *used is false
// for an empty slot ("ON None", as REW writes them).
static const char *parse_band(char *p, eq_band_t *b, bool *used)
{
    char *w = word(&p);
    if (!w || (strcasecmp(w, "ON") && strcasecmp(w, "OFF"))) return "expected ON or OFF";
    *b = (eq_band_t){.on = !strcasecmp(w, "ON")};
    w = word(&p);
    *used = w && strcasecmp(w, "None");
    if (!*used) return NULL;
    int type = band_type(w);
    if (type < 0) return "unknown filter type";
    b->type = type;
    bool has_f = false, has_g = false, has_q = false;
    while ((w = word(&p))) {
        if (!strcasecmp(w, "Fc")) {
            if (!(has_f = number(&p, &b->freq))) return "bad frequency";
            word(&p);   // Hz
        } else if (!strcasecmp(w, "Gain")) {
            if (!(has_g = number(&p, &b->gain))) return "bad gain";
            word(&p);   // dB
        } else if (!strcasecmp(w, "Q")) {
            if (!(has_q = number(&p, &b->q))) return "bad Q";
        } else {
            return "unsupported filter";   // e.g. slopes or bandwidths
        }
    }
    if (!has_f) return "no frequency";
    if (type <= EQ_HIGH_SHELF && !has_g) return "no gain";
    if (type > EQ_HIGH_SHELF) b->gain = 0;
    if (!has_q) {
        if (type == EQ_PEAK || type == EQ_NOTCH) return "no Q";
        b->q = 0.7071f;
    }
    return valid(b) ? NULL : "out of range (20-20000 Hz, +-15 dB, Q 0.1-20, shelves up to Q 2)";
}

static const char *parse(char *text, eq_config_t *c, int *line)
{
    *c = (eq_config_t){.on = 1, .auto_preamp = 1};
    bool any = false;
    char *save_ptr;
    *line = 0;
    if (!strncmp(text, "\xef\xbb\xbf", 3)) text += 3;   // byte order mark
    // One line at a time; \r\n counts as one.
    for (char *l = text; l; l = save_ptr) {
        char *nl = strchr(l, '\n');
        save_ptr = nl ? nl + 1 : NULL;
        if (nl) *nl = '\0';
        l[strcspn(l, "\r")] = '\0';
        ++*line;
        l += strspn(l, " \t");
        char *colon = strchr(l, ':');
        if (!colon) continue;
        char *v = colon + 1;
        size_t key = colon - l;
        if (key == 2 && !strncasecmp(l, "EQ", 2)) {
            char *w = word(&v);
            if (!w || (strcasecmp(w, "ON") && strcasecmp(w, "OFF"))) return "expected ON or OFF";
            c->on = !strcasecmp(w, "ON");
            any = true;
        } else if (key == 6 && !strncasecmp(l, "Preamp", 6)) {
            char *q = v + strspn(v, " \t");
            c->auto_preamp = !strncasecmp(q, "auto", 4);
            if (!c->auto_preamp && (!number(&v, &c->preamp) || c->preamp > 0 || c->preamp < -40)) {
                return "preamp must be auto or -40 to 0 dB";
            }
            any = true;
        } else if (key >= 6 && !strncasecmp(l, "Filter", 6) && strspn(l + 6, " \t0123456789") == key - 6) {
            eq_band_t b;
            bool used;
            const char *err = parse_band(v, &b, &used);
            if (err) return err;
            any = true;
            if (!used) continue;
            if (c->bands == EQ_MAX_BANDS) return "more than 10 filters";
            c->band[c->bands++] = b;
        }
    }
    *line = 0;
    return any ? NULL : "no equalizer settings found";
}

esp_err_t eq_set_text(const char *text, char *err, size_t err_size)
{
    char *copy = strdup(text);
    if (!copy) {
        strlcpy(err, "no memory", err_size);
        return ESP_ERR_NO_MEM;
    }
    eq_config_t c;
    int line;
    const char *e = parse(copy, &c, &line);
    free(copy);
    if (e) {
        if (line) snprintf(err, err_size, "line %d: %s", line, e);
        else strlcpy(err, e, err_size);
        return ESP_ERR_INVALID_ARG;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_cfg = c;
    s_clipped = 0;
    redesign(false);
    xSemaphoreGive(s_lock);
    esp_timer_stop(s_save_timer);
    esp_timer_start_once(s_save_timer, 2000 * 1000);
    return ESP_OK;
}

void eq_json(char *out, size_t size)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    eq_config_t c = s_cfg;
    float preamp = s_preamp_db;
    xSemaphoreGive(s_lock);
    size_t o = snprintf(out, size, "{\"on\":%s,\"auto\":%s,\"preamp\":%.2f,\"active_preamp\":%.2f,"
                        "\"clipped\":%" PRIu32 ",\"load\":%.1f,\"bands\":[",
                        c.on ? "true" : "false", c.auto_preamp ? "true" : "false", c.preamp, preamp,
                        s_clipped, (s_eq[0].load + s_eq[1].load));
    for (int i = 0; i < c.bands && o < size; i++) {
        const eq_band_t *b = &c.band[i];
        o += snprintf(out + o, size - o, "%s{\"type\":\"%s\",\"on\":%s,\"f\":%.7g,\"g\":%.4g,\"q\":%.5g}",
                      i ? "," : "", TYPES[b->type], b->on ? "true" : "false", b->freq, b->gain, b->q);
    }
    if (o < size) snprintf(out + o, size - o, "]}");
}

// ---- audio core -----------------------------------------------------------

void eq_set_rate(uint32_t rate)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (rate != s_rate) {
        int64_t t = esp_timer_get_time();
        s_rate = rate;
        redesign(true);
        ESP_LOGI(TAG, "filters for %" PRIu32 " Hz in %lld us", rate, esp_timer_get_time() - t);
    }
    xSemaphoreGive(s_lock);
}

int eq_process(int which, int32_t *pcm, int frames)
{
    static eq_plan_t plan;
    typeof(&s_eq[0]) e = &s_eq[which];
    uint32_t t0 = esp_cpu_get_cycle_count();
    portENTER_CRITICAL(&s_mux);
    uint32_t version = s_version;
    bool changed = e->seen != version, jump = e->jump || (int32_t)(s_jump_version - e->seen) > 0;
    if (changed) plan = s_next;
    portEXIT_CRITICAL(&s_mux);
    if (changed) {
        e->seen = version;
        e->rate = s_rate;
        if (jump) eq_reset(&e->st, &plan);
        else eq_ramp_to(&e->st, &plan, e->rate * RAMP_MS / 1000);
    }
    e->jump = false;

    int shift = eq_run(&e->st, pcm, frames);
    uint32_t cycles = esp_cpu_get_cycle_count() - t0;
    float load = 100.0f * cycles * e->rate / (frames * 1e6f * esp_rom_get_cpu_ticks_per_us());
    e->load += (load - e->load) * 0.02f;
    return shift;
}

void eq_idle(int which)
{
    s_eq[which].jump = true;
    eq_reset(&s_eq[which].st, &s_eq[which].st.plan);
    s_eq[which].load = 0;
}

void eq_count_clipped(uint32_t samples)
{
    s_clipped += samples;
}
