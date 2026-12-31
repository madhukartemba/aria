// AirPlay 1 (RAOP) control channel: RTSP over TCP.
//
// A sender (iPhone, Mac, iTunes) finds us through mDNS (_raop._tcp), checks
// we are a "real" AirPort by sending an Apple-Challenge that we sign with the
// AirPort Express RSA key, then ANNOUNCEs the stream (SDP with the
// RSA-OAEP-wrapped AES key), SETUPs the UDP ports and RECORDs. FLUSH is
// pause/seek, TEARDOWN ends the session, SET_PARAMETER carries volume.
//
// Only one sender plays at a time; a new ANNOUNCE takes over from the old one.

#include "airplay.h"

#include <ctype.h>
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>
#include "airplay_rtp.h"
#include "audio.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "group.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "psram_task.h"
#include "lwip/sockets.h"
#include "mdns.h"
#include "name.h"
#include "psa/crypto.h"
#include "sdkconfig.h"

static const char *TAG = "airplay";

#define REQ_BUF_SIZE   8192
#define MAX_CONNS      4
#define MAX_HEADERS    32

extern const uint8_t key_der_start[] asm("_binary_airport_express_der_start");
extern const uint8_t key_der_end[] asm("_binary_airport_express_der_end");

typedef struct {
    int fd;
    uint32_t ip_n;              // peer, network byte order
    char ip[16];
    uint8_t local_ip[4];
    bool have_sdp;
    char name[64];              // the sender's own name
    rtp_params_t params;
    char dacp_id[24];           // the sender's remote-control service, if it offers one
    char active_remote[16];
} conn_t;

typedef struct {
    char *method;
    char *uri;
    char *names[MAX_HEADERS];
    char *values[MAX_HEADERS];
    int nhdr;
    char *body;
    int body_len;
} req_t;

static psa_key_id_t s_sign_key, s_oaep_key;
static uint8_t s_mac[6];
static SemaphoreHandle_t s_sess;    // guards s_owner and every rtp_* call
static conn_t *s_owner;
static char s_client_ip[16];
static char s_title[128], s_artist[128], s_album[128];   // of s_owner's track; guarded by s_sess
static volatile int s_conns;
static float s_volume_db = -15.0f;

const char *airplay_client(void)
{
    return s_client_ip;
}

// ---- base64 (Apple omits the '=' padding) --------------------------------

static const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static size_t b64_decode(const char *in, uint8_t *out, size_t max)
{
    uint32_t acc = 0;
    int bits = 0;
    size_t n = 0;
    for (; *in && !isspace((unsigned char)*in) && *in != '='; in++) {
        const char *p = strchr(B64, *in);
        if (!p) {
            break;
        }
        acc = acc << 6 | (uint32_t)(p - B64);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            if (n < max) out[n++] = (uint8_t)(acc >> bits);
        }
    }
    return n;
}

static void b64_encode_nopad(const uint8_t *in, size_t len, char *out)
{
    uint32_t acc = 0;
    int bits = 0;
    for (size_t i = 0; i < len; i++) {
        acc = acc << 8 | in[i];
        bits += 8;
        while (bits >= 6) {
            bits -= 6;
            *out++ = B64[(acc >> bits) & 63];
        }
    }
    if (bits) {
        *out++ = B64[(acc << (6 - bits)) & 63];
    }
    *out = '\0';
}

// ---- crypto -------------------------------------------------------------

static esp_err_t crypto_init(void)
{
    psa_status_t st = psa_crypto_init();
    if (st != PSA_SUCCESS) {
        ESP_LOGE(TAG, "psa_crypto_init: %d", (int)st);
        return ESP_FAIL;
    }
    size_t der_len = key_der_end - key_der_start;
    psa_key_attributes_t a = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&a, PSA_KEY_TYPE_RSA_KEY_PAIR);
    psa_set_key_usage_flags(&a, PSA_KEY_USAGE_SIGN_HASH);
    psa_set_key_algorithm(&a, PSA_ALG_RSA_PKCS1V15_SIGN_RAW);
    st = psa_import_key(&a, key_der_start, der_len, &s_sign_key);
    if (st == PSA_SUCCESS) {
        psa_set_key_usage_flags(&a, PSA_KEY_USAGE_DECRYPT);
        psa_set_key_algorithm(&a, PSA_ALG_RSA_OAEP(PSA_ALG_SHA_1));
        st = psa_import_key(&a, key_der_start, der_len, &s_oaep_key);
    }
    if (st != PSA_SUCCESS) {
        ESP_LOGE(TAG, "RSA key import failed: %d", (int)st);
        return ESP_FAIL;
    }
    return ESP_OK;
}

// Apple-Response = RSA-sign(challenge | our IPv4 | our MAC, zero-padded to 32 bytes)
static bool apple_response(conn_t *c, const char *challenge, char *out, size_t out_size)
{
    uint8_t msg[32] = {0};
    size_t n = b64_decode(challenge, msg, 16);
    if (n != 16) {
        return false;
    }
    memcpy(msg + n, c->local_ip, 4);
    n += 4;
    memcpy(msg + n, s_mac, 6);
    n += 6;

    uint8_t sig[256];
    size_t sig_len = 0;
    psa_status_t st = psa_sign_hash(s_sign_key, PSA_ALG_RSA_PKCS1V15_SIGN_RAW, msg, 32,
                                    sig, sizeof(sig), &sig_len);
    if (st != PSA_SUCCESS || out_size < (sig_len * 4 / 3 + 4)) {
        ESP_LOGE(TAG, "challenge signing failed: %d", (int)st);
        return false;
    }
    b64_encode_nopad(sig, sig_len, out);
    return true;
}

static bool unwrap_aes_key(const char *b64, uint8_t key[16])
{
    uint8_t enc[256];
    size_t enc_len = b64_decode(b64, enc, sizeof(enc));
    size_t key_len = 0;
    uint8_t out[256];
    psa_status_t st = psa_asymmetric_decrypt(s_oaep_key, PSA_ALG_RSA_OAEP(PSA_ALG_SHA_1),
                                             enc, enc_len, NULL, 0, out, sizeof(out), &key_len);
    if (st != PSA_SUCCESS || key_len != 16) {
        ESP_LOGE(TAG, "AES key unwrap failed: %d (len %u)", (int)st, (unsigned)key_len);
        return false;
    }
    memcpy(key, out, 16);
    return true;
}

// ---- RTSP helpers ---------------------------------------------------------

static const char *hdr(const req_t *r, const char *name)
{
    for (int i = 0; i < r->nhdr; i++) {
        if (strcasecmp(r->names[i], name) == 0) {
            return r->values[i];
        }
    }
    return NULL;
}

// Value of "key=" inside a header such as "Transport" or "RTP-Info".
static bool hdr_param(const char *h, const char *key, uint32_t *out)
{
    if (!h) {
        return false;
    }
    size_t kl = strlen(key);
    for (const char *p = h; (p = strstr(p, key)) != NULL; p += kl) {
        if ((p == h || p[-1] == ';' || p[-1] == ' ') && p[kl] == '=') {
            *out = strtoul(p + kl + 1, NULL, 10);
            return true;
        }
    }
    return false;
}

static void send_response(conn_t *c, const req_t *r, const char *status, const char *extra,
                          const char *body)
{
    char resp[1024];
    const char *cseq = hdr(r, "CSeq");
    int n = snprintf(resp, sizeof(resp),
                     "RTSP/1.0 %s\r\nCSeq: %s\r\nServer: AirTunes/105.1\r\n"
                     "Audio-Jack-Status: connected; type=analog\r\n%s",
                     status, cseq ? cseq : "0", extra ? extra : "");
    if (body) {
        n += snprintf(resp + n, sizeof(resp) - n, "Content-Type: text/parameters\r\n"
                      "Content-Length: %u\r\n\r\n%s", (unsigned)strlen(body), body);
    } else {
        n += snprintf(resp + n, sizeof(resp) - n, "\r\n");
    }
    send(c->fd, resp, n, 0);
}

// ---- sessions -----------------------------------------------------------

static void clear_track(void)
{
    s_title[0] = s_artist[0] = s_album[0] = '\0';
}

static void claim(conn_t *c)
{
    if (s_owner != c) {
        clear_track();
    }
    if (s_owner && s_owner != c) {
        ESP_LOGI(TAG, "%s takes over from %s", c->ip, s_owner->ip);
        rtp_stop();
        shutdown(s_owner->fd, SHUT_RDWR);   // its task notices and exits
    }
    s_owner = c;
    strlcpy(s_client_ip, c->ip, sizeof(s_client_ip));
}

static void release(conn_t *c)
{
    xSemaphoreTake(s_sess, portMAX_DELAY);
    if (s_owner == c) {
        rtp_stop();
        s_owner = NULL;
        s_client_ip[0] = '\0';
        clear_track();
    }
    xSemaphoreGive(s_sess);
}

// ---- track info -------------------------------------------------------------

// Copy text of a given length; if it does not fit, cut between UTF-8 characters.
static void copy_text(char *out, size_t n, const uint8_t *in, size_t len)
{
    if (len > n - 1) {
        len = n - 1;
        while (len && (in[len] & 0xC0) == 0x80) len--;
    }
    memcpy(out, in, len);
    out[len] = '\0';
}

// macOS (tested with AirPlay/960 and /1005) sends empty fields when the whole system's
// sound goes to us, and its DACP service refuses now-playing queries (400).
//
// The session name line of an SDP body, "i=<name of the sending device>".
static void sdp_name(const char *body, int len, char *out, size_t n)
{
    out[0] = '\0';
    for (int i = 0; body && i + 2 < len; i++) {
        if ((i == 0 || body[i - 1] == '\n') && body[i] == 'i' && body[i + 1] == '=') {
            int e = i + 2;
            while (e < len && body[e] != '\r' && body[e] != '\n') e++;
            copy_text(out, n, (const uint8_t *)body + i + 2, e - i - 2);
            return;
        }
    }
}

// DMAP: items of a 4-character code, a 32-bit big-endian length and the value; the track
// is one "mlit" item holding the others. Caller holds s_sess.
static void parse_track(const uint8_t *p, size_t len)
{
    clear_track();
    while (len >= 8) {
        size_t n = (size_t)p[4] << 24 | p[5] << 16 | p[6] << 8 | p[7];
        const uint8_t *v = p + 8;
        if (!memcmp(p, "mlit", 4)) {
            n = 0;   // step inside
        } else if (n > len - 8) {
            break;
        } else if (!memcmp(p, "minm", 4)) {
            copy_text(s_title, sizeof(s_title), v, n);
        } else if (!memcmp(p, "asar", 4)) {
            copy_text(s_artist, sizeof(s_artist), v, n);
        } else if (!memcmp(p, "asal", 4)) {
            copy_text(s_album, sizeof(s_album), v, n);
        }
        p = v + n;
        len -= 8 + n;
    }
}

void airplay_client_name(char *out, size_t n)
{
    out[0] = '\0';
    if (!s_sess) {
        return;
    }
    xSemaphoreTake(s_sess, portMAX_DELAY);
    if (s_owner) {
        strlcpy(out, s_owner->name, n);
    }
    xSemaphoreGive(s_sess);
}

void airplay_track(char *title, char *artist, char *album, size_t n)
{
    title[0] = artist[0] = album[0] = '\0';
    if (!s_sess) {
        return;
    }
    xSemaphoreTake(s_sess, portMAX_DELAY);
    strlcpy(title, s_title, n);
    strlcpy(artist, s_artist, n);
    strlcpy(album, s_album, n);
    xSemaphoreGive(s_sess);
}

// ---- DACP: the sender's remote-control service ------------------------------
//
// The sender sends "DACP-ID: <hex>" and "Active-Remote: <token>" and advertises
// _dacp._tcp as "iTunes_Ctrl_<DACP-ID>". Requests carry the token. (macOS answers volume
// requests with 200 OK and ignores them, so volume is not sent back.)

static SemaphoreHandle_t s_dacp;    // one lookup or request at a time; guards these:
static char s_dacp_id[24];
static uint16_t s_dacp_port;        // of s_dacp_id, 0 = unknown

typedef struct {
    char ip[16], id[24], token[16];
} remote_t;

static bool current_remote(remote_t *r)
{
    xSemaphoreTake(s_sess, portMAX_DELAY);
    bool have = s_owner && s_owner->dacp_id[0] && s_owner->active_remote[0];
    if (have) {
        strlcpy(r->ip, s_owner->ip, sizeof(r->ip));
        strlcpy(r->id, s_owner->dacp_id, sizeof(r->id));
        strlcpy(r->token, s_owner->active_remote, sizeof(r->token));
    }
    xSemaphoreGive(s_sess);
    return have;
}

// Takes 3 s. (Asking for the one SRV record would be quicker but often gets no answer.)
// Caller holds s_dacp.
static void dacp_lookup(const remote_t *r)
{
    static const char PREFIX[] = "iTunes_Ctrl_";
    mdns_result_t *res = NULL;
    s_dacp_port = 0;
    strlcpy(s_dacp_id, r->id, sizeof(s_dacp_id));
    if (mdns_query_ptr("_dacp", "_tcp", 3000, 16, &res) == ESP_OK) {
        for (mdns_result_t *m = res; m; m = m->next) {
            if (m->instance_name && !strncasecmp(m->instance_name, PREFIX, sizeof(PREFIX) - 1) &&
                strtoull(m->instance_name + sizeof(PREFIX) - 1, NULL, 16) == strtoull(r->id, NULL, 16)) {
                s_dacp_port = m->port;
            }
        }
    }
    mdns_query_results_free(res);
    ESP_LOGI(TAG, "remote control of %s: port %u", r->ip, s_dacp_port);
}

// Look the port up when a session starts, so the first button press is quick.
static void dacp_lookup_task(void *arg)
{
    remote_t r;
    xSemaphoreTake(s_dacp, portMAX_DELAY);
    if (current_remote(&r) && (strcmp(r.id, s_dacp_id) != 0 || !s_dacp_port)) {
        dacp_lookup(&r);
    }
    xSemaphoreGive(s_dacp);
    psram_task_end();
}

// Returns the HTTP status, 0 if there was no answer.
static int dacp_get(const remote_t *r, uint16_t port, const char *cmd)
{
    int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (fd < 0) return 0;
    struct timeval tv = {.tv_sec = 2};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(port)};
    inet_pton(AF_INET, r->ip, &a.sin_addr);
    int status = 0;
    if (connect(fd, (struct sockaddr *)&a, sizeof(a)) == 0) {
        char buf[256];
        int n = snprintf(buf, sizeof(buf), "GET /ctrl-int/1/%s HTTP/1.1\r\nHost: %s:%u\r\n"
                         "Active-Remote: %s\r\nConnection: close\r\n\r\n", cmd, r->ip, port, r->token);
        if (send(fd, buf, n, 0) == n && (n = recv(fd, buf, sizeof(buf) - 1, 0)) > 0) {
            buf[n] = '\0';
            sscanf(buf, "HTTP/%*s %d", &status);
        }
    }
    close(fd);
    return status;
}

bool airplay_has_remote(void)
{
    remote_t r;
    return s_sess && current_remote(&r);
}

esp_err_t airplay_remote(const char *cmd, char *err, size_t err_size)
{
    remote_t r;
    if (!current_remote(&r)) {
        strlcpy(err, "The AirPlay sender offers no remote control", err_size);
        return ESP_ERR_NOT_SUPPORTED;
    }
    xSemaphoreTake(s_dacp, portMAX_DELAY);
    int status = 0;
    bool looked_up = strcmp(r.id, s_dacp_id) != 0 || !s_dacp_port;
    if (looked_up) dacp_lookup(&r);
    if (s_dacp_port) status = dacp_get(&r, s_dacp_port, cmd);
    if (!status && !looked_up) {   // the port may have changed
        dacp_lookup(&r);
        if (s_dacp_port) status = dacp_get(&r, s_dacp_port, cmd);
    }
    uint16_t port = s_dacp_port;
    xSemaphoreGive(s_dacp);
    ESP_LOGI(TAG, "%s -> %d", cmd, status);
    if (status >= 200 && status < 300) {
        return ESP_OK;
    }
    if (!port) strlcpy(err, "Could not find the AirPlay sender's remote control", err_size);
    else if (!status) strlcpy(err, "The AirPlay sender did not answer", err_size);
    else snprintf(err, err_size, "The AirPlay sender refused (%d)", status);
    return ESP_FAIL;
}

// AirPlay volume: 0 dB (max) .. -30 dB, -144 = mute. Map onto our 0..100 scale.
static void apply_volume(float db)
{
    s_volume_db = db;
    int v = 0;
    if (db > -30.0f) {
        v = (int)((db + 30.0f) / 30.0f * 100.0f + 0.5f);
    }
    group_set_volume(v);
    ESP_LOGI(TAG, "volume %.2f dB -> %d", db, v);
}

// ---- request handlers ---------------------------------------------------

static bool parse_sdp(conn_t *c, const char *body, int len)
{
    char *sdp = malloc(len + 1);
    if (!sdp) {
        return false;
    }
    memcpy(sdp, body, len);
    sdp[len] = '\0';

    rtp_params_t *p = &c->params;
    memset(p, 0, sizeof(*p));
    bool codec_ok = false, have_iv = false, ok = true;
    p->fmtp[0] = 352;

    char *save;
    for (char *line = strtok_r(sdp, "\r\n", &save); line; line = strtok_r(NULL, "\r\n", &save)) {
        if (strncmp(line, "a=rtpmap:", 9) == 0) {
            if (strstr(line, "AppleLossless")) {
                p->codec = RTP_CODEC_ALAC;
                codec_ok = true;
            } else if (strstr(line, "L16/44100/2")) {
                p->codec = RTP_CODEC_L16;
                codec_ok = true;
            } else {
                ESP_LOGW(TAG, "unsupported codec: %s", line);
            }
        } else if (strncmp(line, "a=fmtp:", 7) == 0) {
            const char *s = strchr(line, ' ');
            for (int i = 0; s && i < 11; i++) {
                p->fmtp[i] = strtoul(s, (char **)&s, 10);
            }
        } else if (strncmp(line, "a=rsaaeskey:", 12) == 0) {
            p->encrypted = unwrap_aes_key(line + 12, p->aes_key);
            ok = ok && p->encrypted;
        } else if (strncmp(line, "a=aesiv:", 8) == 0) {
            have_iv = b64_decode(line + 8, p->aes_iv, 16) == 16;
        } else if (strncmp(line, "a=fpaeskey:", 11) == 0) {
            ESP_LOGW(TAG, "FairPlay-encrypted stream is not supported");
            ok = false;
        }
    }
    free(sdp);

    if (p->encrypted && !have_iv) ok = false;
    if (p->codec == RTP_CODEC_ALAC &&
        (p->fmtp[2] != 16 || p->fmtp[6] != 2 || p->fmtp[10] != CONFIG_ARIA_SAMPLE_RATE)) {
        ESP_LOGW(TAG, "unsupported ALAC format: %" PRIu32 " bit, %" PRIu32 " ch, %" PRIu32 " Hz",
                 p->fmtp[2], p->fmtp[6], p->fmtp[10]);
        ok = false;
    }
    return ok && codec_ok;
}

static void handle(conn_t *c, req_t *r)
{
    char extra[512] = "";
    const char *m = r->method;

    const char *dacp = hdr(r, "DACP-ID"), *remote = hdr(r, "Active-Remote");
    if (dacp && remote && (strcmp(dacp, c->dacp_id) || strcmp(remote, c->active_remote))) {
        xSemaphoreTake(s_sess, portMAX_DELAY);
        strlcpy(c->dacp_id, dacp, sizeof(c->dacp_id));
        strlcpy(c->active_remote, remote, sizeof(c->active_remote));
        xSemaphoreGive(s_sess);
    }

    const char *challenge = hdr(r, "Apple-Challenge");
    if (challenge) {
        char sig[400];
        if (apple_response(c, challenge, sig, sizeof(sig))) {
            snprintf(extra, sizeof(extra), "Apple-Response: %s\r\n", sig);
        }
    }

    if (strcmp(m, "OPTIONS") == 0) {
        strlcat(extra, "Public: ANNOUNCE, SETUP, RECORD, PAUSE, FLUSH, TEARDOWN, OPTIONS, "
                       "GET_PARAMETER, SET_PARAMETER\r\n", sizeof(extra));
        send_response(c, r, "200 OK", extra, NULL);

    } else if (strcmp(m, "ANNOUNCE") == 0) {
        char name[sizeof(c->name)];
        sdp_name(r->body, r->body_len, name, sizeof(name));
        xSemaphoreTake(s_sess, portMAX_DELAY);
        strlcpy(c->name, name, sizeof(c->name));
        xSemaphoreGive(s_sess);
        c->have_sdp = r->body && parse_sdp(c, r->body, r->body_len);
        if (!c->have_sdp) {
            send_response(c, r, "415 Unsupported Media Type", extra, NULL);
            return;
        }
        xSemaphoreTake(s_sess, portMAX_DELAY);
        claim(c);
        xSemaphoreGive(s_sess);
        ESP_LOGI(TAG, "ANNOUNCE from %s: %s, %s", c->ip,
                 c->params.codec == RTP_CODEC_ALAC ? "ALAC" : "L16",
                 c->params.encrypted ? "encrypted" : "clear");
        ESP_LOGI(TAG, "sender: %s", hdr(r, "User-Agent") ? hdr(r, "User-Agent") : "?");
        send_response(c, r, "200 OK", extra, NULL);

    } else if (strcmp(m, "SETUP") == 0) {
        const char *t = hdr(r, "Transport");
        uint32_t cport = 0, tport = 0;
        hdr_param(t, "control_port", &cport);
        hdr_param(t, "timing_port", &tport);
        if (!c->have_sdp) {
            send_response(c, r, "455 Method Not Valid In This State", extra, NULL);
            return;
        }
        c->params.client_ip = c->ip_n;
        c->params.client_control_port = cport;
        c->params.client_timing_port = tport;

        uint16_t ap = 0, cp = 0, tp = 0;
        xSemaphoreTake(s_sess, portMAX_DELAY);
        claim(c);
        esp_err_t err = rtp_start(&c->params, &ap, &cp, &tp);
        xSemaphoreGive(s_sess);
        if (err != ESP_OK) {
            send_response(c, r, "500 Internal Server Error", extra, NULL);
            return;
        }
        char tr[200];
        snprintf(tr, sizeof(tr), "Transport: RTP/AVP/UDP;unicast;mode=record;server_port=%u;"
                 "control_port=%u;timing_port=%u\r\nSession: 1\r\n", ap, cp, tp);
        strlcat(extra, tr, sizeof(extra));
        send_response(c, r, "200 OK", extra, NULL);

    } else if (strcmp(m, "RECORD") == 0) {
        xSemaphoreTake(s_sess, portMAX_DELAY);
        if (s_owner == c) {
            rtp_record();
        }
        xSemaphoreGive(s_sess);
        xTaskCreatePinnedToCoreWithCaps(dacp_lookup_task, "airplay_dacp", 4096, NULL, 4, NULL, tskNO_AFFINITY, MALLOC_CAP_SPIRAM);
        send_response(c, r, "200 OK", extra, NULL);

    } else if (strcmp(m, "FLUSH") == 0) {
        uint32_t rtptime = 0;
        bool have = hdr_param(hdr(r, "RTP-Info"), "rtptime", &rtptime);
        xSemaphoreTake(s_sess, portMAX_DELAY);
        if (s_owner == c) {
            rtp_flush(have, rtptime);
        }
        xSemaphoreGive(s_sess);
        send_response(c, r, "200 OK", extra, NULL);

    } else if (strcmp(m, "TEARDOWN") == 0) {
        release(c);
        send_response(c, r, "200 OK", extra, NULL);

    } else if (strcmp(m, "SET_PARAMETER") == 0) {
        const char *ct = hdr(r, "Content-Type");
        if (r->body && ct && strstr(ct, "text/parameters")) {
            char tmp[128];
            int n = r->body_len < (int)sizeof(tmp) - 1 ? r->body_len : (int)sizeof(tmp) - 1;
            memcpy(tmp, r->body, n);
            tmp[n] = '\0';
            const char *v = strstr(tmp, "volume:");
            if (v && s_owner == c) {
                apply_volume(strtof(v + 7, NULL));
            }
        } else if (r->body && ct && strstr(ct, "application/x-dmap-tagged")) {
            xSemaphoreTake(s_sess, portMAX_DELAY);
            if (s_owner == c) {
                parse_track((const uint8_t *)r->body, r->body_len);
                ESP_LOGI(TAG, "track: \"%s\" / \"%s\" / \"%s\"", s_title, s_artist, s_album);
            }
            xSemaphoreGive(s_sess);
        }
        send_response(c, r, "200 OK", extra, NULL);

    } else if (strcmp(m, "GET_PARAMETER") == 0) {
        char body[48];
        snprintf(body, sizeof(body), "volume: %.6f\r\n", s_volume_db);
        send_response(c, r, "200 OK", extra, body);

    } else if (strcmp(m, "POST") == 0 && strcmp(r->uri, "/feedback") == 0) {
        send_response(c, r, "200 OK", extra, NULL);

    } else {
        ESP_LOGD(TAG, "unhandled %s %s", m, r->uri);
        send_response(c, r, "501 Not Implemented", extra, NULL);
    }
}

// ---- connection ---------------------------------------------------------

static char *find_crlfcrlf(char *buf, int len)
{
    for (int i = 0; i + 3 < len; i++) {
        if (buf[i] == '\r' && buf[i + 1] == '\n' && buf[i + 2] == '\r' && buf[i + 3] == '\n') {
            return buf + i;
        }
    }
    return NULL;
}

static bool parse_head(char *buf, char *end, req_t *r)
{
    memset(r, 0, sizeof(*r));
    *end = '\0';
    char *save;
    char *line = strtok_r(buf, "\r\n", &save);
    if (!line) {
        return false;
    }
    char *save2;
    r->method = strtok_r(line, " ", &save2);
    r->uri = strtok_r(NULL, " ", &save2);
    if (!r->method || !r->uri) {
        return false;
    }
    while ((line = strtok_r(NULL, "\r\n", &save)) != NULL && r->nhdr < MAX_HEADERS) {
        char *colon = strchr(line, ':');
        if (!colon) {
            continue;
        }
        *colon = '\0';
        char *v = colon + 1;
        while (*v == ' ') v++;
        r->names[r->nhdr] = line;
        r->values[r->nhdr] = v;
        r->nhdr++;
    }
    return true;
}

static void conn_task(void *arg)
{
    conn_t *c = arg;
    char *buf = malloc(REQ_BUF_SIZE);
    int have = 0;

    while (buf) {
        char *end;
        while ((end = find_crlfcrlf(buf, have)) == NULL) {
            if (have >= REQ_BUF_SIZE) {
                goto done;   // header too big
            }
            int n = recv(c->fd, buf + have, REQ_BUF_SIZE - have, 0);
            if (n <= 0) {
                goto done;
            }
            have += n;
        }
        int head_len = end + 4 - buf;

        req_t r;
        if (!parse_head(buf, end, &r)) {
            goto done;
        }
        const char *cl_s = hdr(&r, "Content-Length");
        int cl = cl_s ? atoi(cl_s) : 0;

        if (head_len + cl <= REQ_BUF_SIZE) {
            while (have < head_len + cl) {
                int n = recv(c->fd, buf + have, head_len + cl - have, 0);
                if (n <= 0) {
                    goto done;
                }
                have += n;
            }
            r.body = cl ? buf + head_len : NULL;
            r.body_len = cl;
        } else {
            // Too big (e.g. cover art): read and throw away.
            int left = cl - (have - head_len);
            have = head_len;
            char sink[256];
            while (left > 0) {
                int n = recv(c->fd, sink, left < (int)sizeof(sink) ? left : (int)sizeof(sink), 0);
                if (n <= 0) {
                    goto done;
                }
                left -= n;
            }
            cl = 0;
        }

        ESP_LOGD(TAG, "%s %s", r.method, r.uri);
        handle(c, &r);

        int used = head_len + cl;
        memmove(buf, buf + used, have - used);
        have -= used;
    }

done:
    release(c);
    ESP_LOGI(TAG, "%s disconnected", c->ip);
    close(c->fd);
    free(buf);
    free(c);
    s_conns--;
    psram_task_end();
}

static void listen_task(void *arg)
{
    int lfd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    int one = 1;
    setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in addr = {
        .sin_family = AF_INET,
        .sin_port = htons(CONFIG_ARIA_AIRPLAY_PORT),
        .sin_addr.s_addr = htonl(INADDR_ANY),
    };
    if (bind(lfd, (struct sockaddr *)&addr, sizeof(addr)) != 0 || listen(lfd, 4) != 0) {
        ESP_LOGE(TAG, "cannot listen on %d", CONFIG_ARIA_AIRPLAY_PORT);
        psram_task_end();
        return;
    }

    for (;;) {
        struct sockaddr_in peer;
        socklen_t plen = sizeof(peer);
        int fd = accept(lfd, (struct sockaddr *)&peer, &plen);
        if (fd < 0) {
            continue;
        }
        conn_t *c = calloc(1, sizeof(conn_t));
        if (!c || s_conns >= MAX_CONNS) {
            ESP_LOGW(TAG, "too many connections");
            free(c);
            close(fd);
            continue;
        }
        c->fd = fd;
        c->ip_n = peer.sin_addr.s_addr;
        inet_ntoa_r(peer.sin_addr, c->ip, sizeof(c->ip));
        struct sockaddr_in local;
        socklen_t llen = sizeof(local);
        getsockname(fd, (struct sockaddr *)&local, &llen);
        memcpy(c->local_ip, &local.sin_addr.s_addr, 4);
        setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &one, sizeof(one));
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));

        s_conns++;
        ESP_LOGI(TAG, "%s connected", c->ip);
        if (xTaskCreatePinnedToCoreWithCaps(conn_task, "airplay_rtsp", 8192, c, 10, NULL, tskNO_AFFINITY, MALLOC_CAP_SPIRAM) != pdPASS) {
            s_conns--;
            close(fd);
            free(c);
        }
    }
}

// RAOP instance names are "<MAC>@<speaker name>".
static void instance_name(char *out, size_t n)
{
    char name[NAME_MAX_LEN + 1];
    name_get(name, sizeof(name));
    snprintf(out, n, "%02X%02X%02X%02X%02X%02X@%s", s_mac[0], s_mac[1], s_mac[2], s_mac[3],
             s_mac[4], s_mac[5], name);
}

void airplay_name_changed(void)
{
    char instance[96];
    instance_name(instance, sizeof(instance));
    esp_err_t err = mdns_service_instance_name_set("_raop", "_tcp", instance);
    ESP_LOGI(TAG, "renamed to \"%s\": %s", instance, esp_err_to_name(err));
}

static void advertise(void)
{
    char instance[96];
    instance_name(instance, sizeof(instance));
    mdns_txt_item_t txt[] = {
        {"txtvers", "1"}, {"ch", "2"},       {"cn", "0,1"},  {"et", "0,1"},
        {"ek", "1"},      {"sv", "false"},   {"da", "true"}, {"sr", "44100"},
        {"ss", "16"},     {"pw", "false"},   {"vn", "3"},    {"tp", "UDP"},
        {"vs", "105.1"},  {"sf", "0x4"},     {"am", "Aria"},
        {"md", "0,1,2"},   // send track info; cover art and progress are ignored
    };
    esp_err_t err = mdns_service_add(instance, "_raop", "_tcp", CONFIG_ARIA_AIRPLAY_PORT, txt,
                                     sizeof(txt) / sizeof(txt[0]));
    ESP_LOGI(TAG, "advertising \"%s\" on port %d: %s", instance,
             CONFIG_ARIA_AIRPLAY_PORT, esp_err_to_name(err));
}

esp_err_t airplay_start(void)
{
    esp_read_mac(s_mac, ESP_MAC_WIFI_STA);
    s_sess = xSemaphoreCreateMutex();
    s_dacp = xSemaphoreCreateMutex();
    if (crypto_init() != ESP_OK) {
        return ESP_FAIL;
    }
    if (xTaskCreatePinnedToCoreWithCaps(listen_task, "airplay", 4096, NULL, 9, NULL, tskNO_AFFINITY, MALLOC_CAP_SPIRAM) != pdPASS) return ESP_ERR_NO_MEM;
    advertise();
    return ESP_OK;
}
