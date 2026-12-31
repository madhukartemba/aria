#include "update.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "audio.h"
#include "control.h"
#include "esp_app_desc.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_netif_ip_addr.h"
#include "esp_ota_ops.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "home.h"
#include "name.h"
#include "net.h"
#include "nvs.h"
#include "psa/crypto.h"
#include "sdkconfig.h"
#include "transport.h"
#include "update_core.h"
#include "update_key.h"

static const char *TAG = "update";

#define STARTS_MAX    3        // of a new firmware that does not get as far as below
#define PROVED_S      60       // on the network with the web server for this long: it stays
#define NO_NETWORK_S  600      // the new one does not get onto the network: back to the old one
#define FIRST_CHECK_S 180
#define CHECK_S       (6 * 3600)
#define CHECK_AGAIN_S 1800     // after an error
#define TURN_S        600      // between two looks whether it is this speaker's turn
#define SOUND_S       60       // silence for this long is no sound
#define BUF_SIZE      4096

typedef enum { ST_IDLE, ST_CHECKING, ST_LOADING, ST_RESTARTING } state_t;
static const char *const STATES[] = {"idle", "checking", "loading", "restarting"};
typedef enum { JOB_CHECK, JOB_AUTO, JOB_INSTALL } job_t;

static SemaphoreHandle_t s_mx;            // for what follows
static TaskHandle_t s_task;
static update_release_t *s_rel;           // the newest release; version "" = not known yet
static update_habits_t s_habits;
static state_t s_state;
static int s_progress;
static char s_error[80];
static const char *s_waits = "";          // for what an automatic update waits
static char s_failed[16];
static int s_fails;
static char s_seen[16];                   // the version found last, and when
static int64_t s_seen_at;

static volatile int s_shown = -1;
static volatile bool s_auto = true, s_trial, s_busy;
static bool s_quiet;
static int64_t s_epoch;                   // seconds since 1970 when this speaker started; 0 = not known
static int64_t s_sound_at, s_checked_at, s_next_check = FIRST_CHECK_S, s_next_turn, s_net_at;

static int64_t uptime(void) { return esp_timer_get_time() / 1000000; }
static const char *version(void) { return esp_app_get_description()->version; }
static bool newer(void) { return s_rel && s_rel->version[0] && update_newer(s_rel->version, version()); }

// ---- what is remembered -------------------------------------------------------------------

static nvs_handle_t s_nvs;                // "update", open all the time

static uint8_t get_u8(const char *key, uint8_t def)
{
    nvs_get_u8(s_nvs, key, &def);
    return def;
}

static void get_str(const char *key, char *out, size_t n)
{
    if (nvs_get_str(s_nvs, key, out, &n) != ESP_OK) out[0] = '\0';
}

static void set_failed(const char *v, int fails)
{
    strlcpy(s_failed, v, sizeof(s_failed));
    s_fails = fails;
    nvs_set_str(s_nvs, "failed", v);
    nvs_set_u8(s_nvs, "fails", (uint8_t)fails);
}

// ---- trying a new firmware ----------------------------------------------------------------

void update_try(const esp_partition_t *part, const char *v, bool quiet)
{
    nvs_set_u8(s_nvs, "slot", part->subtype);
    nvs_set_str(s_nvs, "trying", v);
    nvs_set_u8(s_nvs, "quiet", quiet);
    nvs_set_u8(s_nvs, "trial", 1);
    nvs_commit(s_nvs);
}

static void trial_failed(void)
{
    char v[16];
    get_str("trying", v, sizeof(v));
    if (v[0]) set_failed(v, strcmp(v, s_failed) ? 1 : s_fails + 1);
    nvs_set_u8(s_nvs, "trial", 0);
    nvs_commit(s_nvs);
    s_trial = false;
}

static void go_back(const char *why)
{
    const esp_partition_t *old = esp_ota_get_next_update_partition(NULL);
    ESP_LOGE(TAG, "%s: back to the firmware before", why);
    trial_failed();
    if (old && esp_ota_set_boot_partition(old) == ESP_OK) esp_restart();
    ESP_LOGE(TAG, "there is none");
}

static void trial_passed(void)
{
    s_trial = false;
    nvs_set_u8(s_nvs, "trial", 0);
    nvs_set_u8(s_nvs, "quiet", 0);
    char v[16];
    get_str("trying", v, sizeof(v));
    if (v[0]) set_failed("", 0);
    nvs_commit(s_nvs);
    ESP_LOGI(TAG, "%s works", version());
}

void update_boot(void)
{
    if (nvs_open("update", NVS_READWRITE, &s_nvs) != ESP_OK) return;
    get_str("failed", s_failed, sizeof(s_failed));
    s_fails = get_u8("fails", 0);
    s_auto = get_u8("auto", 1);
    s_quiet = get_u8("quiet", 0);
    const int starts = get_u8("trial", 0);
    if (starts) {
        if (esp_ota_get_running_partition()->subtype != get_u8("slot", 0)) {   // the bootloader did not take it
            trial_failed();
        } else if (starts > STARTS_MAX) {
            go_back("it keeps restarting");
        } else {
            s_trial = true;
            nvs_set_u8(s_nvs, "trial", (uint8_t)(starts + 1));
        }
    }
    if (!s_trial && s_quiet) nvs_set_u8(s_nvs, "quiet", 0);
    nvs_commit(s_nvs);
}

bool update_quiet_start(void) { return s_quiet; }

int update_shown(void) { return s_shown; }
void update_show(int percent) { s_shown = percent; }

// ---- HTTP ---------------------------------------------------------------------------------

static esp_err_t http_event(esp_http_client_event_t *e)
{
    if (e->event_id == HTTP_EVENT_ON_HEADER && !strcasecmp(e->header_key, "Date")) {
        const int64_t t = update_date(e->header_value);
        if (t && e->user_data) *(int64_t *)e->user_data = t - uptime();
    }
    return ESP_OK;
}

// Open and ready to read from the offset on, or NULL. epoch: from the server's clock, may be NULL
static esp_http_client_handle_t http_open(const char *url, uint32_t offset, int timeout_ms, int64_t *epoch, int *status)
{
    const esp_http_client_config_t cfg = {
        .url = url, .timeout_ms = timeout_ms, .buffer_size = 4096, .buffer_size_tx = 2048,   // GitHub forwards to long addresses
        .crt_bundle_attach = esp_crt_bundle_attach, .event_handler = http_event, .user_data = epoch,
        .user_agent = "Aria/1.0", .disable_auto_redirect = true,
    };
    *status = 0;
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) return NULL;
    for (int hop = 0; hop < 5; hop++) {
        if (offset) {
            char range[32];
            snprintf(range, sizeof(range), "bytes=%lu-", (unsigned long)offset);
            esp_http_client_set_header(c, "Range", range);
        }
        if (esp_http_client_open(c, 0) != ESP_OK) break;
        esp_http_client_fetch_headers(c);
        *status = esp_http_client_get_status_code(c);
        if (*status == (offset ? 206 : 200)) return c;
        if (*status < 301 || *status > 308) break;
        esp_http_client_set_redirection(c);
        esp_http_client_close(c);
    }
    esp_http_client_cleanup(c);
    return NULL;
}

// A short text; its length or -1
static int http_text(const char *url, int timeout_ms, char *out, size_t n, int64_t *epoch)
{
    int status, len = 0;
    esp_http_client_handle_t c = http_open(url, 0, timeout_ms, epoch, &status);
    if (!c) return -1;
    while (len < (int)n - 1) {
        int r = esp_http_client_read(c, out + len, n - 1 - len);
        if (r < 0) len = -1;
        if (r <= 0) break;
        len += r;
    }
    esp_http_client_cleanup(c);
    if (len >= 0) out[len] = '\0';
    return len;
}

static void set_state(state_t s, const char *error)
{
    xSemaphoreTake(s_mx, portMAX_DELAY);
    s_state = s;
    s_progress = 0;
    strlcpy(s_error, error, sizeof(s_error));
    xSemaphoreGive(s_mx);
    if (error[0]) ESP_LOGW(TAG, "%s", error);
}

// ---- looking for a release ----------------------------------------------------------------

static bool signature_ok(const char *text, const update_release_t *r)
{
    psa_key_attributes_t a = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&a, PSA_KEY_TYPE_ECC_PUBLIC_KEY(PSA_ECC_FAMILY_SECP_R1));
    psa_set_key_bits(&a, 256);
    psa_set_key_usage_flags(&a, PSA_KEY_USAGE_VERIFY_MESSAGE);
    psa_set_key_algorithm(&a, PSA_ALG_ECDSA(PSA_ALG_SHA_256));
    psa_key_id_t key;
    if (psa_crypto_init() != PSA_SUCCESS || psa_import_key(&a, UPDATE_KEY, sizeof(UPDATE_KEY), &key) != PSA_SUCCESS) return false;
    const psa_status_t st = psa_verify_message(key, PSA_ALG_ECDSA(PSA_ALG_SHA_256), (const uint8_t *)text, r->signed_len,
                                               r->sig, sizeof(r->sig));
    psa_destroy_key(key);
    return st == PSA_SUCCESS;
}

static void save_seen(void *arg)
{
    nvs_set_str(s_nvs, "seen", s_seen);
    nvs_set_i64(s_nvs, "seen_at", s_seen_at);
    nvs_commit(s_nvs);
}

static bool look(void)
{
    bool first = false;
    char *text = malloc(UPDATE_TEXT_MAX);
    update_release_t *r = malloc(sizeof(*r));
    const char *error = "no memory";
    if (text && r) {
        int64_t epoch = 0;
        if (http_text(CONFIG_ARIA_UPDATE_URL, 10000, text, UPDATE_TEXT_MAX, &epoch) < 0) error = "the update server does not answer";
        else if (!update_read(text, CONFIG_ARIA_BOARD, r)) error = "there is no release for this board";
        else if (!signature_ok(text, r)) error = "the release is not signed by Aria";
        else error = "";
        if (epoch) s_epoch = epoch;
    }
    if (!error[0]) {
        xSemaphoreTake(s_mx, portMAX_DELAY);
        *s_rel = *r;
        if (s_epoch && newer() && strcmp(s_seen, r->version)) {
            strcpy(s_seen, r->version);
            s_seen_at = s_epoch + uptime();
            first = true;
        }
        xSemaphoreGive(s_mx);
        if (first) control_run(save_seen, NULL);
        s_checked_at = uptime();
        ESP_LOGI(TAG, "newest is %s, this is %s", r->version, version());
    }
    free(text);
    free(r);
    s_next_check = uptime() + (error[0] ? CHECK_AGAIN_S : CHECK_S + esp_random() % 1800);
    set_state(ST_IDLE, error);
    return !error[0];
}

// ---- the other speakers -------------------------------------------------------------------

static void field(const char *json, const char *key, char *out, size_t n)
{
    char k[24];
    snprintf(k, sizeof(k), "\"%s\":", key);
    const char *p = strstr(json, k);
    size_t len = 0;
    if (p) {
        p += strlen(k);
        if (*p == '"') p++;
        len = strcspn(p, "\",}");
        if (len >= n) len = n - 1;
        memcpy(out, p, len);
    }
    out[len] = '\0';
}

static bool yes(const char *json, const char *key)
{
    char v[8];
    field(json, key, v, sizeof(v));
    return !strcmp(v, "true");
}

static update_turn_t ask_others(const char *v, int64_t known_s)
{
    uint32_t ip[HOME_MAX];
    const int n = home_addresses(ip, HOME_MAX);
    int have = 0;
    update_turn_t turn = UPDATE_WAIT_TURN;
    update_other_t *o = calloc(HOME_MAX, sizeof(*o));
    char *json = malloc(UPDATE_JSON_SIZE);
    if (o && json) {
        for (int i = 0; i < n; i++) {
            char url[48], state[16];
            snprintf(url, sizeof(url), "http://" IPSTR "/api/update", IP2STR(&(esp_ip4_addr_t){.addr = ip[i]}));
            if (http_text(url, 3000, json, UPDATE_JSON_SIZE, NULL) < 0) continue;   // gone, or cannot do this
            update_other_t *p = &o[have++];
            field(json, "id", p->id, sizeof(p->id));
            field(json, "version", p->version, sizeof(p->version));
            field(json, "failed", p->failed, sizeof(p->failed));
            field(json, "state", state, sizeof(state));
            p->on = yes(json, "auto");
            p->busy = yes(json, "busy");
            p->trial = yes(json, "trial");
            p->running = !strcmp(state, "loading") || !strcmp(state, "restarting");
        }
        turn = update_turn(name_id(), v, known_s, o, have);
    }
    free(o);
    free(json);
    return turn;
}

static bool playing(void)
{
    audio_stats_t st;
    transport_t tr;
    audio_get_stats(&st);
    transport_get(&tr);
    if (transport_only_line(&st, &tr)) return true;
    return !st.paused && (st.state == AUDIO_BUFFERING || (st.state == AUDIO_PLAYING && st.quiet_ms < 1500));
}

static bool busy(void) { return s_sound_at && uptime() - s_sound_at < SOUND_S; }

// ---- installing ---------------------------------------------------------------------------

// What touches the flash memory: control_run() has the web server's task do it
typedef struct {
    const esp_partition_t *part;
    const update_release_t *r;
    bool by_itself;
    esp_ota_handle_t ota;
    const void *data;
    size_t n;
    esp_err_t err;
} flash_t;

static void flash_begin(void *arg)
{
    flash_t *f = arg;
    f->err = esp_ota_begin(f->part, OTA_WITH_SEQUENTIAL_WRITES, &f->ota);
}

static void flash_write(void *arg)
{
    flash_t *f = arg;
    f->err = esp_ota_write(f->ota, f->data, f->n);
}

static void flash_end(void *arg)
{
    flash_t *f = arg;
    f->err = esp_ota_end(f->ota);
}

static void flash_boot(void *arg)
{
    flash_t *f = arg;
    update_try(f->part, f->r->version, f->by_itself);
    f->err = esp_ota_set_boot_partition(f->part);
    if (f->err == ESP_OK) return;
    nvs_set_u8(s_nvs, "trial", 0);
    nvs_commit(s_nvs);
}

static esp_err_t flash_do(void (*what)(void *), flash_t *f)
{
    const esp_err_t err = control_run(what, f);
    return err == ESP_OK ? f->err : err;
}

static void pause_music(void *arg)
{
    char err[64];
    transport_command(TRANSPORT_PLAYPAUSE, 0, err, sizeof(err));
}

static void restart(void *arg) { esp_restart(); }

static const char *load(const esp_partition_t *part, const update_release_t *r, bool by_itself)
{
    char url[160];
    snprintf(url, sizeof(url), CONFIG_ARIA_UPDATE_IMAGE, r->version, CONFIG_ARIA_BOARD);
    if (r->size > part->size) return "too big";
    flash_t f = {.part = part};
    if (flash_do(flash_begin, &f) != ESP_OK) return "the image cannot be written";

    const char *error = NULL;
    uint32_t have = 0;
    char *buf = malloc(BUF_SIZE);
    psa_hash_operation_t hash = PSA_HASH_OPERATION_INIT;
    if (!buf || psa_crypto_init() != PSA_SUCCESS || psa_hash_setup(&hash, PSA_ALG_SHA_256) != PSA_SUCCESS) error = "no memory";
    for (int tries = 0; !error && have < r->size;) {
        int status;
        esp_http_client_handle_t c = http_open(url, have, 15000, NULL, &status);
        const uint32_t before = have;
        while (c && !error && have < r->size) {
            const uint32_t left = r->size - have;
            int n = esp_http_client_read(c, buf, left < BUF_SIZE ? left : BUF_SIZE);
            if (n <= 0) break;
            f.data = buf;
            f.n = n;
            if (psa_hash_update(&hash, (uint8_t *)buf, n) != PSA_SUCCESS || flash_do(flash_write, &f) != ESP_OK) error = "the image cannot be written";
            if (by_itself && playing()) error = "music has started, so it waits";
            have += n;
            s_progress = (int)(have * 100ULL / r->size);
            if (!by_itself) s_shown = s_progress;
        }
        if (c) esp_http_client_cleanup(c);
        if (have > before) tries = 0;
        if (!error && have < r->size) {   // goes on where it was cut off
            if (++tries >= 4) error = "the download does not get through";
            else vTaskDelay(pdMS_TO_TICKS(3000 * tries));
        }
    }
    uint8_t sum[32];
    size_t len;
    if (!error && (psa_hash_finish(&hash, sum, sizeof(sum), &len) != PSA_SUCCESS || memcmp(sum, r->sha256, 32))) {
        error = "the download is damaged";
    }
    psa_hash_abort(&hash);
    free(buf);
    if (error) {
        esp_ota_abort(f.ota);
        return error;
    }
    return flash_do(flash_end, &f) == ESP_OK ? NULL : "the download is damaged";
}

static void install(bool by_itself)
{
    xSemaphoreTake(s_mx, portMAX_DELAY);
    update_release_t *r = newer() ? malloc(sizeof(*r)) : NULL;
    if (r) *r = *s_rel;
    xSemaphoreGive(s_mx);
    if (!r) return;
    set_state(ST_LOADING, "");
    if (!by_itself) s_shown = 0;
    const esp_partition_t *part = esp_ota_get_next_update_partition(NULL);
    transport_t tr;
    transport_get(&tr);
    if (tr.playing) control_run(pause_music, NULL);   // writing the flash memory makes it stutter
    ESP_LOGI(TAG, "installing %s", r->version);
    const char *error = load(part, r, by_itself);
    if (!error) {
        flash_t f = {.part = part, .r = r, .by_itself = by_itself};
        if (flash_do(flash_boot, &f) != ESP_OK) error = "the download is damaged";
    }
    free(r);
    if (error) {
        s_shown = -1;
        set_state(ST_IDLE, error);
        return;
    }
    set_state(ST_RESTARTING, "");
    vTaskDelay(pdMS_TO_TICKS(1500));   // the pages see it
    control_run(restart, NULL);
}

// ---- when ---------------------------------------------------------------------------------

static int hour_now(void) { return s_epoch ? (int)((s_epoch + uptime()) / 3600 % 24) : -1; }
static int64_t known_s(void) { return s_epoch && s_seen_at ? s_epoch + uptime() - s_seen_at : 0; }

static void do_job(job_t job)
{
    static const char *const WAITS[] = {"", "plays", "turn", "failed"};
    if (job == JOB_CHECK) {
        look();
    } else if (job == JOB_INSTALL) {
        install(false);
    } else {
        const update_turn_t turn = ask_others(s_rel->version, known_s());
        s_waits = WAITS[turn];
        // The release may have been withdrawn since
        if (turn == UPDATE_GO && look() && newer() && !busy()) install(true);
    }
    ESP_LOGI(TAG, "%u bytes of stack left", (unsigned)uxTaskGetStackHighWaterMark(NULL));
    s_busy = false;
}

// Always there, with its stack in PSRAM: a new one needed 8 KB of internal RAM in one piece, which are not there with Bluetooth on, and
// such a speaker never found an update (2026-12-31). So nothing in it may read or write the flash memory itself, NVS included.
static void job_task(void *arg)
{
    uint32_t job;
    while (true) {
        if (xTaskNotifyWait(0, UINT32_MAX, &job, portMAX_DELAY) == pdTRUE) do_job((job_t)job);
    }
}

static bool start_job(job_t job)
{
    static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
    portENTER_CRITICAL(&mux);
    const bool mine = !s_busy;
    s_busy = true;
    portEXIT_CRITICAL(&mux);
    if (!mine) return false;
    s_state = job == JOB_INSTALL ? ST_LOADING : job == JOB_CHECK ? ST_CHECKING : ST_IDLE;
    xTaskNotify(s_task, job, eSetValueWithOverwrite);
    return true;
}

static void learn(void)
{
    static int hour = -1;
    static bool played;
    const int now = hour_now();
    if (now < 0) return;
    if (hour >= 0 && now != hour) {
        update_habits_t was = s_habits;
        update_habit(&s_habits, hour, played);
        if (memcmp(&was, &s_habits, sizeof(was))) {
            nvs_set_blob(s_nvs, "habits", &s_habits, sizeof(s_habits));
            nvs_commit(s_nvs);
        }
        played = false;
    }
    hour = now;
    played |= busy();
}

static void tick(void *arg)   // every 5 s
{
    const int64_t now = uptime();
    if (playing()) s_sound_at = now;
    if (!net_is_connected()) s_net_at = 0;
    else if (!s_net_at) s_net_at = now;

    if (s_trial) {
        if (s_net_at && now - s_net_at >= PROVED_S) trial_passed();
        else if (!s_net_at && now >= NO_NETWORK_S) go_back("no network");
    }
    learn();
    if (s_busy || !s_net_at || busy()) return;
    if (now >= s_next_check) {
        start_job(JOB_CHECK);
        return;
    }
    if (now < s_next_turn || !xSemaphoreTake(s_mx, 0)) return;
    update_here_t u = {.on = s_auto, .newer = newer(), .idle_s = now - s_sound_at, .known_s = known_s(), .hour = hour_now(), .trial = s_trial};
    u.fails = u.newer && !strcmp(s_rel->version, s_failed) ? s_fails : 0;
    const bool good = update_good_moment(&u, &s_habits);
    xSemaphoreGive(s_mx);
    if (good) {
        s_next_turn = now + TURN_S;
        start_job(JOB_AUTO);
    }
}

esp_err_t update_start(void)
{
    s_mx = xSemaphoreCreateMutex();
    s_rel = calloc(1, sizeof(*s_rel));
    if (!s_nvs || !s_mx || !s_rel ||
        xTaskCreatePinnedToCoreWithCaps(job_task, "update", 8192, NULL, 3, &s_task, tskNO_AFFINITY, MALLOC_CAP_SPIRAM) != pdPASS) return ESP_ERR_NO_MEM;
    size_t n = sizeof(s_habits);
    if (nvs_get_blob(s_nvs, "habits", &s_habits, &n) != ESP_OK || n != sizeof(s_habits)) memset(&s_habits, 0, sizeof(s_habits));
    get_str("seen", s_seen, sizeof(s_seen));
    nvs_get_i64(s_nvs, "seen_at", &s_seen_at);
    s_next_check += esp_random() % 120;
    ESP_LOGI(TAG, "firmware %s%s", version(), s_trial ? ", for the first time" : "");
    esp_timer_handle_t t;
    const esp_timer_create_args_t args = {.callback = tick, .name = "update"};
    esp_err_t err = esp_timer_create(&args, &t);
    return err == ESP_OK ? esp_timer_start_periodic(t, 5000000) : err;
}

// ---- the pages ----------------------------------------------------------------------------

void update_set_auto(bool on)
{
    s_auto = on;
    s_next_turn = 0;
    nvs_set_u8(s_nvs, "auto", on);
    nvs_commit(s_nvs);
}

void update_check(void) { start_job(JOB_CHECK); }

esp_err_t update_install(void)
{
    if (!newer()) return ESP_ERR_NOT_FOUND;
    return start_job(JOB_INSTALL) ? ESP_OK : ESP_ERR_INVALID_STATE;
}

void update_short_json(char *out, size_t n)
{
    if (!s_mx) {
        strlcpy(out, "{}", n);
        return;
    }
    xSemaphoreTake(s_mx, portMAX_DELAY);
    snprintf(out, n, "{\"newer\":\"%s\",\"state\":\"%s\",\"progress\":%d}", newer() ? s_rel->version : "", STATES[s_state], s_progress);
    xSemaphoreGive(s_mx);
}

void update_json(char *out, size_t n)
{
    if (!s_mx) {
        strlcpy(out, "{}", n);
        return;
    }
    xSemaphoreTake(s_mx, portMAX_DELAY);
    const int hour = hour_now();
    int at = -1;   // the next hour at which it is usually quiet
    for (int i = 0; hour >= 0 && s_habits.days >= UPDATE_HABIT_DAYS && i < 24 && at < 0; i++) {
        if (update_quiet_hour(&s_habits, (hour + i) % 24)) at = (hour + i) % 24;
    }
    size_t o = snprintf(out, n, "{\"id\":\"%s\",\"version\":\"%s\",\"newest\":\"%s\",\"newer\":%s,\"auto\":%s,\"state\":\"%s\",\"progress\":%d,"
                        "\"error\":\"%s\",\"busy\":%s,\"trial\":%s,\"failed\":\"%s\",\"waits\":\"%s\",\"quiet_hour_utc\":%d,\"checked_s\":%lld,\"changes\":[",
                        name_id(), version(), s_rel->version, newer() ? "true" : "false", s_auto ? "true" : "false", STATES[s_state], s_progress,
                        s_error, busy() ? "true" : "false", s_trial ? "true" : "false", s_failed, newer() ? s_waits : "", at,
                        s_checked_at ? uptime() - s_checked_at : -1LL);
    bool open = false;
    for (const char *c = newer() ? s_rel->changes : ""; *c && o + 8 < n; c++) {
        if (!open) o += snprintf(out + o, n - o, "%s\"", out[o - 1] == '"' ? "," : ""), open = true;
        if (*c == '\n') out[o++] = '"', open = false;
        else {
            if (*c == '"' || *c == '\\') out[o++] = '\\';
            out[o++] = (unsigned char)*c < 0x20 ? ' ' : *c;
        }
    }
    snprintf(out + o, n - o, "%s]}", open ? "\"" : "");
    xSemaphoreGive(s_mx);
}
