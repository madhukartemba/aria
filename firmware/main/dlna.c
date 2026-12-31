// DLNA / UPnP AV MediaRenderer.
//
//   SSDP    UDP 239.255.255.250:1900: answer M-SEARCH, announce ourselves.
//   HTTP    port CONFIG_ARIA_DLNA_PORT: device + service descriptions, SOAP
//           control, GENA SUBSCRIBE/UNSUBSCRIBE.
//   Events  NOTIFY with LastChange to subscribers when state changes.
//
// The controller (phone app, Home Assistant, ...) hands us a URL; dlna_player
// fetches and decodes it.

#include "dlna.h"

#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "audio.h"
#include "dlna_player.h"
#include "dlna_xml.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "group.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "name.h"
#include "net.h"

static const char *TAG = "dlna";

#if CONFIG_IDF_TARGET_ESP32S31
#define MODEL_CHIP "ESP32-S31"
#else
#define MODEL_CHIP "ESP32-S3"
#endif

#define PORT            CONFIG_ARIA_DLNA_PORT
#define SSDP_ADDR       "239.255.255.250"
#define SSDP_PORT       1900
#define MAX_AGE         1800
#define ALIVE_EVERY_S   600
#define MAX_SUBS        10
#define MAX_BODY        (32 * 1024)
#define SERVER_STR      "ESP-IDF/6 UPnP/1.0 Aria/1.0"
#define DEVICE_TYPE     "urn:schemas-upnp-org:device:MediaRenderer:1"

enum { SVC_AVT, SVC_RC, SVC_CM, SVC_COUNT };

static const struct {
    const char *path;   // /dlna/<path>.xml, /dlna/<path>/ctl, /dlna/<path>/evt
    const char *type;
    const char *id;
    const char *scpd;
} SVCS[SVC_COUNT] = {
    {"avt", "urn:schemas-upnp-org:service:AVTransport:1", "urn:upnp-org:serviceId:AVTransport", AVT_SCPD},
    {"rc", "urn:schemas-upnp-org:service:RenderingControl:1", "urn:upnp-org:serviceId:RenderingControl", RC_SCPD},
    {"cm", "urn:schemas-upnp-org:service:ConnectionManager:1", "urn:upnp-org:serviceId:ConnectionManager", CM_SCPD},
};

static char s_udn[48];   // uuid:...
static SemaphoreHandle_t s_mutex;
static volatile bool s_renamed;   // set by dlna_name_changed, handled by ssdp_task
static volatile uint32_t s_dirty;   // bit per service: send an event

// Transport state (s_mutex)
static const char *s_tstate = "NO_MEDIA_PRESENT";
static const char *s_tstatus = "OK";
static char *s_uri, *s_meta, *s_next_uri, *s_next_meta;

typedef struct {
    bool used;
    bool initial;      // initial event not sent yet
    int svc;
    char sid[48];
    char cb[192];
    int64_t expires_us;
    uint32_t seq;
} sub_t;
EXT_RAM_BSS_ATTR static sub_t s_subs[MAX_SUBS];

// ---- string builder ----------------------------------------------------------

typedef struct {
    char *p;
    size_t len, cap;
} sb_t;

static void sb_add_n(sb_t *b, const char *s, size_t n)
{
    if (b->len + n + 1 > b->cap) {
        size_t cap = b->cap ? b->cap : 1024;
        while (cap < b->len + n + 1) cap *= 2;
        char *p = heap_caps_realloc(b->p, cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!p) return;
        b->p = p;
        b->cap = cap;
    }
    memcpy(b->p + b->len, s, n);
    b->len += n;
    b->p[b->len] = '\0';
}

static void sb_add(sb_t *b, const char *s)
{
    sb_add_n(b, s, strlen(s));
}

static void sb_addf(sb_t *b, const char *fmt, ...)
{
    char tmp[256];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    if (n > 0) sb_add_n(b, tmp, n < (int)sizeof(tmp) ? n : sizeof(tmp) - 1);
}

// XML-escape s into b
static void sb_esc(sb_t *b, const char *s)
{
    if (!s) return;
    for (const char *p = s; *p; p++) {
        switch (*p) {
        case '&': sb_add(b, "&amp;"); break;
        case '<': sb_add(b, "&lt;"); break;
        case '>': sb_add(b, "&gt;"); break;
        case '"': sb_add(b, "&quot;"); break;
        case '\'': sb_add(b, "&apos;"); break;
        default: sb_add_n(b, p, 1);
        }
    }
}

static void sb_free(sb_t *b)
{
    free(b->p);
    b->p = NULL;
    b->len = b->cap = 0;
}

// ---- small helpers -------------------------------------------------------------

static char *dup_or_null(const char *s)
{
    return s && *s ? strdup(s) : NULL;
}

static void set_str(char **dst, const char *src)
{
    free(*dst);
    *dst = dup_or_null(src);
}

static void fmt_time(char *out, size_t n, uint32_t ms)
{
    uint32_t s = ms / 1000;
    snprintf(out, n, "%" PRIu32 ":%02" PRIu32 ":%02" PRIu32, s / 3600, s / 60 % 60, s % 60);
}

// duration="H:MM:SS[.fff]" from DIDL-Lite <res>, in ms (0 if absent)
static uint32_t meta_duration_ms(const char *meta)
{
    const char *p = meta ? strstr(meta, "duration=\"") : NULL;
    if (!p) return 0;
    unsigned h = 0, m = 0;
    float s = 0;
    if (sscanf(p + 10, "%u:%u:%f", &h, &m, &s) != 3) return 0;
    return (uint32_t)((h * 3600 + m * 60) * 1000 + s * 1000);
}

static void mark_dirty(int svc)
{
    s_dirty |= 1u << svc;
}

// ---- XML in ----------------------------------------------------------------------

static void append_utf8(sb_t *b, unsigned long cp)
{
    char u[4];
    int n;
    if (cp < 0x80) { u[0] = cp; n = 1; }
    else if (cp < 0x800) { u[0] = 0xC0 | cp >> 6; u[1] = 0x80 | (cp & 0x3F); n = 2; }
    else if (cp < 0x10000) { u[0] = 0xE0 | cp >> 12; u[1] = 0x80 | (cp >> 6 & 0x3F); u[2] = 0x80 | (cp & 0x3F); n = 3; }
    else { u[0] = 0xF0 | cp >> 18; u[1] = 0x80 | (cp >> 12 & 0x3F); u[2] = 0x80 | (cp >> 6 & 0x3F); u[3] = 0x80 | (cp & 0x3F); n = 4; }
    sb_add_n(b, u, n);
}

static void unescape_into(sb_t *b, const char *s, size_t n)
{
    static const struct { const char *e; char c; } ENT[] = {
        {"&lt;", '<'}, {"&gt;", '>'}, {"&amp;", '&'}, {"&quot;", '"'}, {"&apos;", '\''},
    };
    const char *end = s + n;
    while (s < end) {
        if (*s == '&') {
            bool done = false;
            for (size_t i = 0; i < sizeof(ENT) / sizeof(ENT[0]); i++) {
                size_t l = strlen(ENT[i].e);
                if ((size_t)(end - s) >= l && strncmp(s, ENT[i].e, l) == 0) {
                    sb_add_n(b, &ENT[i].c, 1);
                    s += l;
                    done = true;
                    break;
                }
            }
            if (!done && s + 2 < end && s[1] == '#') {
                char *stop;
                unsigned long cp = s[2] == 'x' || s[2] == 'X' ? strtoul(s + 3, &stop, 16)
                                                              : strtoul(s + 2, &stop, 10);
                if (stop < end && *stop == ';') {
                    append_utf8(b, cp);
                    s = stop + 1;
                    done = true;
                }
            }
            if (done) continue;
        }
        sb_add_n(b, s, 1);
        s++;
    }
}

// Text of the first <name> element in body, unescaped; NULL if missing.
// Caller frees.
static char *soap_arg(const char *body, const char *name)
{
    size_t nl = strlen(name);
    const char *p = body;
    while ((p = strstr(p, name)) != NULL) {
        bool open = p > body && (p[-1] == '<' || p[-1] == ':') &&
                    (p[nl] == '>' || p[nl] == ' ' || p[nl] == '/' || p[nl] == '\t');
        if (open && p[-1] == ':') {
            const char *q = p - 1;
            while (q > body && q[-1] != '<' && q[-1] != '/' && q[-1] != ' ') q--;
            open = q > body && q[-1] == '<';
        }
        if (!open) {
            p += nl;
            continue;
        }
        const char *gt = strchr(p, '>');
        if (!gt) return NULL;
        sb_t b = {0};
        sb_add(&b, "");
        if (gt[-1] == '/') return b.p;   // <name/>
        const char *start = gt + 1;
        const char *stop;
        if (strncmp(start, "<![CDATA[", 9) == 0) {
            start += 9;
            stop = strstr(start, "]]>");
            if (stop) sb_add_n(&b, start, stop - start);
            return b.p;
        }
        stop = strstr(start, "</");
        if (!stop) {
            sb_free(&b);
            return NULL;
        }
        unescape_into(&b, start, stop - start);
        return b.p;
    }
    return NULL;
}

// ---- state for events and queries --------------------------------------------------

static const char *transport_actions(void)
{
    bool seek = dlna_player_can_seek();
    if (!strcmp(s_tstate, "PLAYING") || !strcmp(s_tstate, "TRANSITIONING")) {
        return s_next_uri ? (seek ? "Pause,Stop,Seek,Next" : "Pause,Stop,Next")
                          : (seek ? "Pause,Stop,Seek" : "Pause,Stop");
    }
    if (!strcmp(s_tstate, "PAUSED_PLAYBACK")) {
        return s_next_uri ? (seek ? "Play,Stop,Seek,Next" : "Play,Stop,Next")
                          : (seek ? "Play,Stop,Seek" : "Play,Stop");
    }
    if (!strcmp(s_tstate, "STOPPED")) {
        return "Play";
    }
    return "";
}

static uint32_t track_duration_ms(void)
{
    uint32_t d = meta_duration_ms(s_meta);
    return d ? d : dlna_player_duration_ms();
}

static void ev_var(sb_t *b, const char *name, const char *val)
{
    sb_addf(b, "<%s val=\"", name);
    sb_esc(b, val ? val : "");
    sb_add(b, "\"/>");
}

// Body of a NOTIFY for svc (caller holds s_mutex)
static void build_event(sb_t *out, int svc)
{
    sb_add(out, "<?xml version=\"1.0\" encoding=\"utf-8\"?>"
                "<e:propertyset xmlns:e=\"urn:schemas-upnp-org:event-1-0\">");
    if (svc == SVC_CM) {
        sb_add(out, "<e:property><SourceProtocolInfo></SourceProtocolInfo></e:property>"
                    "<e:property><SinkProtocolInfo>");
        sb_esc(out, SINK_PROTOCOLS);
        sb_add(out, "</SinkProtocolInfo></e:property>"
                    "<e:property><CurrentConnectionIDs>0</CurrentConnectionIDs></e:property>"
                    "</e:propertyset>");
        return;
    }

    sb_t ev = {0};
    char tmp[24];
    if (svc == SVC_AVT) {
        sb_add(&ev, "<Event xmlns=\"urn:schemas-upnp-org:metadata-1-0/AVT/\"><InstanceID val=\"0\">");
        ev_var(&ev, "TransportState", s_tstate);
        ev_var(&ev, "TransportStatus", s_tstatus);
        ev_var(&ev, "PlaybackStorageMedium", s_uri ? "NETWORK" : "NONE");
        ev_var(&ev, "CurrentPlayMode", "NORMAL");
        ev_var(&ev, "TransportPlaySpeed", "1");
        ev_var(&ev, "NumberOfTracks", s_uri ? "1" : "0");
        ev_var(&ev, "CurrentTrack", s_uri ? "1" : "0");
        fmt_time(tmp, sizeof(tmp), track_duration_ms());
        ev_var(&ev, "CurrentTrackDuration", tmp);
        ev_var(&ev, "CurrentMediaDuration", tmp);
        ev_var(&ev, "AVTransportURI", s_uri);
        ev_var(&ev, "AVTransportURIMetaData", s_meta);
        ev_var(&ev, "CurrentTrackURI", s_uri);
        ev_var(&ev, "CurrentTrackMetaData", s_meta);
        ev_var(&ev, "NextAVTransportURI", s_next_uri);
        ev_var(&ev, "NextAVTransportURIMetaData", s_next_meta);
        ev_var(&ev, "CurrentTransportActions", transport_actions());
        sb_add(&ev, "</InstanceID></Event>");
    } else {
        sb_add(&ev, "<Event xmlns=\"urn:schemas-upnp-org:metadata-1-0/RCS/\"><InstanceID val=\"0\">");
        sb_addf(&ev, "<Volume channel=\"Master\" val=\"%d\"/>", group_get_volume());
        sb_addf(&ev, "<Mute channel=\"Master\" val=\"%d\"/>", audio_get_mute() ? 1 : 0);
        ev_var(&ev, "PresetNameList", "FactoryDefaults");
        sb_add(&ev, "</InstanceID></Event>");
    }
    sb_add(out, "<e:property><LastChange>");
    sb_esc(out, ev.p);
    sb_add(out, "</LastChange></e:property></e:propertyset>");
    sb_free(&ev);
}

// ---- player events ---------------------------------------------------------------

static void on_player(dlna_player_event_t ev, const char *url)
{
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    switch (ev) {
    case DLNA_PLAYER_PLAYING:
        s_tstate = "PLAYING";
        s_tstatus = "OK";
        break;
    case DLNA_PLAYER_TRACK_CHANGED:
        if (s_next_uri && url && strcmp(s_next_uri, url) == 0) {
            free(s_uri);
            free(s_meta);
            s_uri = s_next_uri;
            s_meta = s_next_meta;
            s_next_uri = s_next_meta = NULL;
        }
        s_tstate = "PLAYING";
        break;
    case DLNA_PLAYER_ENDED:
    case DLNA_PLAYER_PREEMPTED:
        s_tstate = s_uri ? "STOPPED" : "NO_MEDIA_PRESENT";
        break;
    case DLNA_PLAYER_FAILED:
        s_tstate = s_uri ? "STOPPED" : "NO_MEDIA_PRESENT";
        s_tstatus = "ERROR_OCCURRED";
        break;
    }
    ESP_LOGI(TAG, "transport %s", s_tstate);
    mark_dirty(SVC_AVT);
    xSemaphoreGive(s_mutex);
}

// ---- SOAP --------------------------------------------------------------------------

typedef struct {
    int code;            // 0 = OK, else UPnP error
    const char *desc;
    sb_t out;            // response arguments
} soap_t;

static void out_arg(soap_t *r, const char *name, const char *val)
{
    sb_addf(&r->out, "<%s>", name);
    sb_esc(&r->out, val ? val : "");
    sb_addf(&r->out, "</%s>", name);
}

static void out_int(soap_t *r, const char *name, long v)
{
    sb_addf(&r->out, "<%s>%ld</%s>", name, v, name);
}

static void fail(soap_t *r, int code, const char *desc)
{
    r->code = code;
    r->desc = desc;
}

static void start_current(void)
{
    s_tstate = "TRANSITIONING";
    s_tstatus = "OK";
    dlna_player_set_next(s_next_uri);
    dlna_player_start(s_uri);
}

static void avt_action(const char *action, const char *body, soap_t *r)
{
    char tmp[24];
    if (!strcmp(action, "SetAVTransportURI")) {
        char *uri = soap_arg(body, "CurrentURI");
        char *meta = soap_arg(body, "CurrentURIMetaData");
        if (!uri) {
            fail(r, 402, "Invalid Args");
        } else {
            ESP_LOGI(TAG, "SetAVTransportURI %.160s", uri);
            bool playing = !strcmp(s_tstate, "PLAYING") || !strcmp(s_tstate, "TRANSITIONING");
            set_str(&s_uri, uri);
            set_str(&s_meta, meta);
            set_str(&s_next_uri, NULL);
            set_str(&s_next_meta, NULL);
            if (!s_uri) {
                dlna_player_stop();
                s_tstate = "NO_MEDIA_PRESENT";
            } else if (playing) {
                start_current();
            } else {
                dlna_player_stop();
                s_tstate = "STOPPED";
            }
            mark_dirty(SVC_AVT);
        }
        free(uri);
        free(meta);
    } else if (!strcmp(action, "SetNextAVTransportURI")) {
        char *uri = soap_arg(body, "NextURI");
        char *meta = soap_arg(body, "NextURIMetaData");
        set_str(&s_next_uri, uri);
        set_str(&s_next_meta, meta);
        dlna_player_set_next(s_next_uri);
        mark_dirty(SVC_AVT);
        free(uri);
        free(meta);
    } else if (!strcmp(action, "Play")) {
        if (!s_uri) {
            fail(r, 701, "Transition not available");
        } else if (!strcmp(s_tstate, "PAUSED_PLAYBACK")) {
            dlna_player_pause(false);
            s_tstate = "PLAYING";
        } else if (strcmp(s_tstate, "PLAYING") && strcmp(s_tstate, "TRANSITIONING")) {
            start_current();
        }
        mark_dirty(SVC_AVT);
    } else if (!strcmp(action, "Pause")) {
        if (!strcmp(s_tstate, "PLAYING")) {
            dlna_player_pause(true);
            s_tstate = "PAUSED_PLAYBACK";
            mark_dirty(SVC_AVT);
        } else if (strcmp(s_tstate, "PAUSED_PLAYBACK")) {
            fail(r, 701, "Transition not available");
        }
    } else if (!strcmp(action, "Stop")) {
        dlna_player_stop();
        s_tstate = s_uri ? "STOPPED" : "NO_MEDIA_PRESENT";
        mark_dirty(SVC_AVT);
    } else if (!strcmp(action, "Next")) {
        if (s_next_uri) {
            free(s_uri);
            free(s_meta);
            s_uri = s_next_uri;
            s_meta = s_next_meta;
            s_next_uri = s_next_meta = NULL;
            start_current();
            mark_dirty(SVC_AVT);
        }
    } else if (!strcmp(action, "Previous")) {
        // Single-track transport: restart the current track if it is playing.
        if (s_uri && (!strcmp(s_tstate, "PLAYING") || !strcmp(s_tstate, "PAUSED_PLAYBACK"))) {
            start_current();
            mark_dirty(SVC_AVT);
        }
    } else if (!strcmp(action, "Seek")) {
        char *unit = soap_arg(body, "Unit");
        char *target = soap_arg(body, "Target");
        unsigned h = 0, m = 0;
        float sec = 0;
        bool active = !strcmp(s_tstate, "PLAYING") || !strcmp(s_tstate, "PAUSED_PLAYBACK") ||
                      !strcmp(s_tstate, "TRANSITIONING");
        if (!unit || !target || (strcmp(unit, "REL_TIME") && strcmp(unit, "ABS_TIME"))) {
            fail(r, 710, "Seek mode not supported");
        } else if (sscanf(target, "%u:%u:%f", &h, &m, &sec) != 3) {
            fail(r, 711, "Illegal seek target");
        } else if (!s_uri || !active) {
            fail(r, 701, "Transition not available");
        } else if (!dlna_player_can_seek() || !track_duration_ms()) {
            fail(r, 710, "Seek mode not supported");
        } else {
            uint32_t ms = (uint32_t)((h * 3600 + m * 60) * 1000 + sec * 1000);
            uint32_t dur = track_duration_ms();
            if (ms >= dur) {
                fail(r, 711, "Illegal seek target");
            } else {
                ESP_LOGI(TAG, "seek to %s", target);
                s_tstate = "TRANSITIONING";
                dlna_player_set_next(s_next_uri);
                dlna_player_start_at(s_uri, ms, dur);
                mark_dirty(SVC_AVT);
            }
        }
        free(unit);
        free(target);
    } else if (!strcmp(action, "GetTransportInfo")) {
        out_arg(r, "CurrentTransportState", s_tstate);
        out_arg(r, "CurrentTransportStatus", s_tstatus);
        out_arg(r, "CurrentSpeed", "1");
    } else if (!strcmp(action, "GetMediaInfo")) {
        out_int(r, "NrTracks", s_uri ? 1 : 0);
        fmt_time(tmp, sizeof(tmp), track_duration_ms());
        out_arg(r, "MediaDuration", tmp);
        out_arg(r, "CurrentURI", s_uri);
        out_arg(r, "CurrentURIMetaData", s_meta);
        out_arg(r, "NextURI", s_next_uri);
        out_arg(r, "NextURIMetaData", s_next_meta);
        out_arg(r, "PlayMedium", s_uri ? "NETWORK" : "NONE");
        out_arg(r, "RecordMedium", "NOT_IMPLEMENTED");
        out_arg(r, "WriteStatus", "NOT_IMPLEMENTED");
    } else if (!strcmp(action, "GetPositionInfo")) {
        bool active = !strcmp(s_tstate, "PLAYING") || !strcmp(s_tstate, "PAUSED_PLAYBACK") ||
                      !strcmp(s_tstate, "TRANSITIONING");
        out_int(r, "Track", s_uri ? 1 : 0);
        fmt_time(tmp, sizeof(tmp), track_duration_ms());
        out_arg(r, "TrackDuration", tmp);
        out_arg(r, "TrackMetaData", s_meta);
        out_arg(r, "TrackURI", s_uri);
        fmt_time(tmp, sizeof(tmp), active ? dlna_player_position_ms() : 0);
        out_arg(r, "RelTime", tmp);
        out_arg(r, "AbsTime", tmp);
        out_int(r, "RelCount", 2147483647);
        out_int(r, "AbsCount", 2147483647);
    } else if (!strcmp(action, "GetDeviceCapabilities")) {
        out_arg(r, "PlayMedia", "NETWORK");
        out_arg(r, "RecMedia", "NOT_IMPLEMENTED");
        out_arg(r, "RecQualityModes", "NOT_IMPLEMENTED");
    } else if (!strcmp(action, "GetTransportSettings")) {
        out_arg(r, "PlayMode", "NORMAL");
        out_arg(r, "RecQualityMode", "NOT_IMPLEMENTED");
    } else if (!strcmp(action, "GetCurrentTransportActions")) {
        out_arg(r, "Actions", transport_actions());
    } else {
        fail(r, 401, "Invalid Action");
    }
}

static void rc_action(const char *action, const char *body, soap_t *r)
{
    if (!strcmp(action, "GetVolume")) {
        out_int(r, "CurrentVolume", group_get_volume());
    } else if (!strcmp(action, "SetVolume")) {
        char *v = soap_arg(body, "DesiredVolume");
        if (!v) {
            fail(r, 402, "Invalid Args");
        } else {
            int vol = atoi(v);
            group_set_volume(vol);
            mark_dirty(SVC_RC);
        }
        free(v);
    } else if (!strcmp(action, "GetMute")) {
        out_int(r, "CurrentMute", audio_get_mute() ? 1 : 0);
    } else if (!strcmp(action, "SetMute")) {
        char *v = soap_arg(body, "DesiredMute");
        if (!v) {
            fail(r, 402, "Invalid Args");
        } else {
            group_set_mute(!strcmp(v, "1") || !strcasecmp(v, "true") || !strcasecmp(v, "yes"));
            mark_dirty(SVC_RC);
        }
        free(v);
    } else if (!strcmp(action, "ListPresets")) {
        out_arg(r, "CurrentPresetNameList", "FactoryDefaults");
    } else if (!strcmp(action, "SelectPreset")) {
        group_set_mute(false);
        mark_dirty(SVC_RC);
    } else {
        fail(r, 401, "Invalid Action");
    }
}

static void cm_action(const char *action, const char *body, soap_t *r)
{
    if (!strcmp(action, "GetProtocolInfo")) {
        out_arg(r, "Source", "");
        out_arg(r, "Sink", SINK_PROTOCOLS);
    } else if (!strcmp(action, "GetCurrentConnectionIDs")) {
        out_arg(r, "ConnectionIDs", "0");
    } else if (!strcmp(action, "GetCurrentConnectionInfo")) {
        out_int(r, "RcsID", 0);
        out_int(r, "AVTransportID", 0);
        out_arg(r, "ProtocolInfo", "");
        out_arg(r, "PeerConnectionManager", "");
        out_int(r, "PeerConnectionID", -1);
        out_arg(r, "Direction", "Input");
        out_arg(r, "Status", "OK");
    } else {
        fail(r, 401, "Invalid Action");
    }
}

static esp_err_t ctl_post(httpd_req_t *req)
{
    int svc = (int)(intptr_t)req->user_ctx;
    char hdr[160] = "";
    httpd_req_get_hdr_value_str(req, "SOAPACTION", hdr, sizeof(hdr));
    char *hash = strrchr(hdr, '#');
    char action[48] = "";
    if (hash) {
        strlcpy(action, hash + 1, sizeof(action));
        char *q = strchr(action, '"');
        if (q) *q = '\0';
    }

    if (req->content_len > MAX_BODY) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "too large");
    }
    char *body = heap_caps_malloc(req->content_len + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!body) {
        return httpd_resp_send_500(req);
    }
    size_t got = 0;
    while (got < req->content_len) {
        int n = httpd_req_recv(req, body + got, req->content_len - got);
        if (n == HTTPD_SOCK_ERR_TIMEOUT) continue;
        if (n <= 0) {
            free(body);
            return ESP_FAIL;
        }
        got += n;
    }
    body[got] = '\0';

    soap_t r = {0};
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    if (svc == SVC_AVT) avt_action(action, body, &r);
    else if (svc == SVC_RC) rc_action(action, body, &r);
    else cm_action(action, body, &r);
    xSemaphoreGive(s_mutex);
    free(body);

    if (strcmp(action, "GetPositionInfo") && strcmp(action, "GetTransportInfo") &&
        strcmp(action, "GetVolume") && strcmp(action, "GetMute")) {
        ESP_LOGI(TAG, "%s %s%s", SVCS[svc].path, action, r.code ? " -> error" : "");
    }

    sb_t resp = {0};
    sb_add(&resp, "<?xml version=\"1.0\" encoding=\"utf-8\"?>"
                  "<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" "
                  "s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\"><s:Body>");
    if (r.code) {
        sb_addf(&resp, "<s:Fault><faultcode>s:Client</faultcode><faultstring>UPnPError</faultstring>"
                       "<detail><UPnPError xmlns=\"urn:schemas-upnp-org:control-1-0\">"
                       "<errorCode>%d</errorCode><errorDescription>%s</errorDescription>"
                       "</UPnPError></detail></s:Fault>", r.code, r.desc);
        httpd_resp_set_status(req, HTTPD_500);
    } else {
        sb_addf(&resp, "<u:%sResponse xmlns:u=\"%s\">", action, SVCS[svc].type);
        if (r.out.p) sb_add(&resp, r.out.p);
        sb_addf(&resp, "</u:%sResponse>", action);
    }
    sb_add(&resp, "</s:Body></s:Envelope>");
    httpd_resp_set_type(req, "text/xml; charset=\"utf-8\"");
    httpd_resp_set_hdr(req, "EXT", "");
    httpd_resp_set_hdr(req, "Server", SERVER_STR);
    esp_err_t err = httpd_resp_send(req, resp.p, resp.len);
    sb_free(&resp);
    sb_free(&r.out);
    return err;
}

// ---- descriptions --------------------------------------------------------------------

static esp_err_t desc_get(httpd_req_t *req)
{
    sb_t b = {0};
    sb_add(&b, "<?xml version=\"1.0\" encoding=\"utf-8\"?>"
               "<root xmlns=\"urn:schemas-upnp-org:device-1-0\" xmlns:dlna=\"urn:schemas-dlna-org:device-1-0\">"
               "<specVersion><major>1</major><minor>0</minor></specVersion><device>"
               "<deviceType>" DEVICE_TYPE "</deviceType><friendlyName>");
    char name[NAME_MAX_LEN + 1];
    name_get(name, sizeof(name));
    sb_esc(&b, name);
    sb_add(&b, "</friendlyName><manufacturer>DIY</manufacturer>"
               "<modelDescription>" MODEL_CHIP " Wi-Fi speaker</modelDescription>"
               "<modelName>Aria</modelName><modelNumber>1.0</modelNumber>");
    sb_addf(&b, "<UDN>%s</UDN>", s_udn);
    sb_add(&b, "<dlna:X_DLNADOC>DMR-1.50</dlna:X_DLNADOC>");
    sb_addf(&b, "<presentationURL>http://%s/</presentationURL><serviceList>", net_ip());
    for (int i = 0; i < SVC_COUNT; i++) {
        sb_addf(&b, "<service><serviceType>%s</serviceType><serviceId>%s</serviceId>", SVCS[i].type, SVCS[i].id);
        sb_addf(&b, "<SCPDURL>/dlna/%s.xml</SCPDURL><controlURL>/dlna/%s/ctl</controlURL>"
                    "<eventSubURL>/dlna/%s/evt</eventSubURL></service>",
                SVCS[i].path, SVCS[i].path, SVCS[i].path);
    }
    sb_add(&b, "</serviceList></device></root>");
    httpd_resp_set_type(req, "text/xml; charset=\"utf-8\"");
    esp_err_t err = httpd_resp_send(req, b.p, b.len);
    sb_free(&b);
    return err;
}

static esp_err_t scpd_get(httpd_req_t *req)
{
    int svc = (int)(intptr_t)req->user_ctx;
    httpd_resp_set_type(req, "text/xml; charset=\"utf-8\"");
    return httpd_resp_send(req, SVCS[svc].scpd, HTTPD_RESP_USE_STRLEN);
}

// ---- GENA -------------------------------------------------------------------------------

static esp_err_t send_status(httpd_req_t *req, const char *status)
{
    httpd_resp_set_status(req, status);
    return httpd_resp_send(req, NULL, 0);
}

static int parse_timeout(httpd_req_t *req)
{
    char t[32] = "";
    httpd_req_get_hdr_value_str(req, "TIMEOUT", t, sizeof(t));
    int secs = 1800;
    if (!strncasecmp(t, "Second-", 7) && strcasecmp(t + 7, "infinite")) {
        secs = atoi(t + 7);
    }
    if (secs < 60) secs = 60;
    if (secs > 3600) secs = 3600;
    return secs;
}

static esp_err_t subscribe(httpd_req_t *req)
{
    int svc = (int)(intptr_t)req->user_ctx;
    char sid[48] = "", cb[200] = "";
    httpd_req_get_hdr_value_str(req, "SID", sid, sizeof(sid));
    httpd_req_get_hdr_value_str(req, "CALLBACK", cb, sizeof(cb));
    int secs = parse_timeout(req);
    int64_t expires = esp_timer_get_time() + (int64_t)secs * 1000000;

    xSemaphoreTake(s_mutex, portMAX_DELAY);
    sub_t *s = NULL;
    if (sid[0]) {   // renewal
        if (cb[0]) {
            xSemaphoreGive(s_mutex);
            return send_status(req, "400 Bad Request");
        }
        for (int i = 0; i < MAX_SUBS; i++) {
            if (s_subs[i].used && !strcmp(s_subs[i].sid, sid)) s = &s_subs[i];
        }
        if (!s) {
            xSemaphoreGive(s_mutex);
            return send_status(req, "412 Precondition Failed");
        }
        s->expires_us = expires;
    } else {
        // CALLBACK: <http://host:port/path>[<...>]; we use the first URL.
        char *lt = strchr(cb, '<'), *gt = lt ? strchr(lt, '>') : NULL;
        if (!lt || !gt || strncmp(lt + 1, "http://", 7)) {
            xSemaphoreGive(s_mutex);
            return send_status(req, "412 Precondition Failed");
        }
        *gt = '\0';
        // Reuse the oldest slot if full
        int slot = -1;
        for (int i = 0; i < MAX_SUBS && slot < 0; i++) {
            if (!s_subs[i].used) slot = i;
        }
        if (slot < 0) {
            slot = 0;
            for (int i = 1; i < MAX_SUBS; i++) {
                if (s_subs[i].expires_us < s_subs[slot].expires_us) slot = i;
            }
        }
        s = &s_subs[slot];
        memset(s, 0, sizeof(*s));
        s->used = true;
        s->initial = true;
        s->svc = svc;
        strlcpy(s->cb, lt + 1, sizeof(s->cb));
        uint32_t r1 = esp_random(), r2 = esp_random();
        snprintf(s->sid, sizeof(s->sid), "uuid:%08" PRIx32 "-%04" PRIx32 "-%04" PRIx32 "-%04" PRIx32 "-%08" PRIx32 "%04" PRIx32,
                 r1, r2 >> 16, (r2 & 0x0FFF) | 0x4000, (esp_random() & 0x3FFF) | 0x8000, esp_random(),
                 esp_random() & 0xFFFF);
        s->expires_us = expires;
        ESP_LOGI(TAG, "subscribe %s -> %s", SVCS[svc].path, s->cb);
    }
    char timeout[24];
    snprintf(timeout, sizeof(timeout), "Second-%d", secs);
    strlcpy(sid, s->sid, sizeof(sid));
    xSemaphoreGive(s_mutex);

    httpd_resp_set_hdr(req, "SID", sid);
    httpd_resp_set_hdr(req, "TIMEOUT", timeout);
    httpd_resp_set_hdr(req, "Server", SERVER_STR);
    return httpd_resp_send(req, NULL, 0);
}

static esp_err_t unsubscribe(httpd_req_t *req)
{
    char sid[48] = "";
    httpd_req_get_hdr_value_str(req, "SID", sid, sizeof(sid));
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    bool found = false;
    for (int i = 0; i < MAX_SUBS; i++) {
        if (s_subs[i].used && !strcmp(s_subs[i].sid, sid)) {
            s_subs[i].used = false;
            found = true;
        }
    }
    xSemaphoreGive(s_mutex);
    return send_status(req, found ? "200 OK" : "412 Precondition Failed");
}

static bool notify(const char *url, const char *sid, uint32_t seq, const char *body, size_t len)
{
    esp_http_client_config_t cfg = {
        .url = url,
        .method = HTTP_METHOD_NOTIFY,
        .timeout_ms = 2000,
        .disable_auto_redirect = true,
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) return false;
    char seqs[12];
    snprintf(seqs, sizeof(seqs), "%" PRIu32, seq);
    esp_http_client_set_header(c, "Content-Type", "text/xml; charset=\"utf-8\"");
    esp_http_client_set_header(c, "NT", "upnp:event");
    esp_http_client_set_header(c, "NTS", "upnp:propchange");
    esp_http_client_set_header(c, "SID", sid);
    esp_http_client_set_header(c, "SEQ", seqs);
    esp_http_client_set_post_field(c, body, len);
    esp_err_t err = esp_http_client_perform(c);
    int status = esp_http_client_get_status_code(c);
    esp_http_client_cleanup(c);
    return err == ESP_OK && status == 200;
}

// Sends initial and change events; notices volume/mute changes from elsewhere.
static void event_task(void *arg)
{
    int last_vol = -1;
    int last_mute = -1;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(200));
        int vol = group_get_volume(), mute = audio_get_mute();
        if (vol != last_vol || mute != last_mute) {
            last_vol = vol;
            last_mute = mute;
            mark_dirty(SVC_RC);
        }

        uint32_t dirty = __atomic_exchange_n(&s_dirty, 0, __ATOMIC_SEQ_CST);
        for (int svc = 0; svc < SVC_COUNT; svc++) {
            sub_t targets[MAX_SUBS];
            int nt = 0;
            sb_t body = {0};
            int64_t now = esp_timer_get_time();

            xSemaphoreTake(s_mutex, portMAX_DELAY);
            for (int i = 0; i < MAX_SUBS; i++) {
                sub_t *s = &s_subs[i];
                if (!s->used || s->svc != svc) continue;
                if (now > s->expires_us) {
                    s->used = false;
                    ESP_LOGI(TAG, "subscription %s expired", s->sid);
                    continue;
                }
                if (s->initial || (dirty & (1u << svc))) {
                    targets[nt++] = *s;
                    s->initial = false;
                    s->seq++;
                }
            }
            if (nt) build_event(&body, svc);
            xSemaphoreGive(s_mutex);

            for (int i = 0; i < nt && body.p; i++) {
                if (!notify(targets[i].cb, targets[i].sid, targets[i].seq, body.p, body.len)) {
                    ESP_LOGW(TAG, "NOTIFY to %s failed", targets[i].cb);
                }
            }
            sb_free(&body);
        }
    }
}

// ---- SSDP ---------------------------------------------------------------------------------

static const char *ssdp_target(int i)
{
    switch (i) {
    case 0: return "upnp:rootdevice";
    case 1: return s_udn;
    case 2: return DEVICE_TYPE;
    default: return SVCS[i - 3].type;
    }
}
#define SSDP_TARGETS (3 + SVC_COUNT)

static void usn_for(int i, char *out, size_t n)
{
    if (i == 1) snprintf(out, n, "%s", s_udn);
    else snprintf(out, n, "%s::%s", s_udn, ssdp_target(i));
}

static void ssdp_send_notify(int sock, bool alive)
{
    struct sockaddr_in to = {.sin_family = AF_INET, .sin_port = htons(SSDP_PORT)};
    inet_aton(SSDP_ADDR, &to.sin_addr);
    char msg[512], usn[160];
    for (int i = 0; i < SSDP_TARGETS; i++) {
        usn_for(i, usn, sizeof(usn));
        int n;
        if (alive) {
            n = snprintf(msg, sizeof(msg),
                         "NOTIFY * HTTP/1.1\r\nHOST: " SSDP_ADDR ":1900\r\nCACHE-CONTROL: max-age=%d\r\n"
                         "LOCATION: http://%s:%d/dlna/desc.xml\r\nNT: %s\r\nNTS: ssdp:alive\r\n"
                         "SERVER: " SERVER_STR "\r\nUSN: %s\r\n\r\n",
                         MAX_AGE, net_ip(), PORT, ssdp_target(i), usn);
        } else {
            n = snprintf(msg, sizeof(msg),
                         "NOTIFY * HTTP/1.1\r\nHOST: " SSDP_ADDR ":1900\r\nNT: %s\r\nNTS: ssdp:byebye\r\n"
                         "USN: %s\r\n\r\n", ssdp_target(i), usn);
        }
        sendto(sock, msg, n, 0, (struct sockaddr *)&to, sizeof(to));
    }
}

static void ssdp_reply(int sock, const struct sockaddr_in *to, int i)
{
    char msg[512], usn[160];
    usn_for(i, usn, sizeof(usn));
    int n = snprintf(msg, sizeof(msg),
                     "HTTP/1.1 200 OK\r\nCACHE-CONTROL: max-age=%d\r\nEXT:\r\n"
                     "LOCATION: http://%s:%d/dlna/desc.xml\r\nSERVER: " SERVER_STR "\r\n"
                     "ST: %s\r\nUSN: %s\r\nContent-Length: 0\r\n\r\n",
                     MAX_AGE, net_ip(), PORT, ssdp_target(i), usn);
    sendto(sock, msg, n, 0, (const struct sockaddr *)to, sizeof(*to));
}

// Value of header name (case-insensitive) in an SSDP message
static bool ssdp_header(const char *msg, const char *name, char *out, size_t n)
{
    size_t nl = strlen(name);
    for (const char *line = msg; line && *line; line = strstr(line, "\n")) {
        if (*line == '\n') line++;
        if (!strncasecmp(line, name, nl) && line[nl] == ':') {
            const char *v = line + nl + 1;
            while (*v == ' ') v++;
            size_t l = strcspn(v, "\r\n");
            if (l >= n) l = n - 1;
            memcpy(out, v, l);
            out[l] = '\0';
            return true;
        }
    }
    return false;
}

static void ssdp_task(void *arg)
{
    int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    int one = 1;
    setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in addr = {.sin_family = AF_INET, .sin_port = htons(SSDP_PORT),
                               .sin_addr.s_addr = htonl(INADDR_ANY)};
    if (bind(sock, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        ESP_LOGE(TAG, "SSDP bind failed: %d", errno);
        vTaskDelete(NULL);
        return;
    }
    uint8_t ttl = 2;
    setsockopt(sock, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof(ttl));
    struct timeval tv = {.tv_sec = 1};
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    char ip[16] = "";
    int64_t next_alive = 0;
    int burst = 0;
    EXT_RAM_BSS_ATTR static char buf[1024];

    for (;;) {
        int64_t now = esp_timer_get_time();
        if (strcmp(ip, net_ip()) != 0) {   // (re)connected: join the group on the new address
            strlcpy(ip, net_ip(), sizeof(ip));
            if (ip[0]) {
                struct ip_mreq mreq = {0};
                inet_aton(SSDP_ADDR, &mreq.imr_multiaddr);
                inet_aton(ip, &mreq.imr_interface);
                setsockopt(sock, IPPROTO_IP, IP_DROP_MEMBERSHIP, &mreq, sizeof(mreq));
                if (setsockopt(sock, IPPROTO_IP, IP_ADD_MEMBERSHIP, &mreq, sizeof(mreq)) < 0) {
                    ESP_LOGW(TAG, "multicast join failed: %d", errno);
                }
                ssdp_send_notify(sock, false);   // clear stale cache entries
                burst = 3;
                next_alive = now;
                ESP_LOGI(TAG, "SSDP on %s, description http://%s:%d/dlna/desc.xml", ip, ip, PORT);
            }
        }
        if (s_renamed && ip[0]) {
            // Controllers cache the description per USN: say goodbye, then hello again
            // so they fetch it afresh and pick up the new friendlyName.
            s_renamed = false;
            ssdp_send_notify(sock, false);
            burst = 3;
            next_alive = now;
        }
        if (ip[0] && now >= next_alive) {
            ssdp_send_notify(sock, true);
            if (burst > 0) {
                burst--;
                next_alive = now + 2000000;
            } else {
                next_alive = now + (int64_t)ALIVE_EVERY_S * 1000000;
            }
        }

        struct sockaddr_in from;
        socklen_t fl = sizeof(from);
        int n = recvfrom(sock, buf, sizeof(buf) - 1, 0, (struct sockaddr *)&from, &fl);
        if (n <= 0 || !ip[0]) continue;
        buf[n] = '\0';
        if (strncmp(buf, "M-SEARCH", 8) != 0) continue;
        char st[128] = "", man[32] = "";
        ssdp_header(buf, "MAN", man, sizeof(man));
        if (!ssdp_header(buf, "ST", st, sizeof(st)) || !strstr(man, "ssdp:discover")) continue;
        for (int i = 0; i < SSDP_TARGETS; i++) {
            if (!strcmp(st, "ssdp:all") || !strcasecmp(st, ssdp_target(i))) {
                ssdp_reply(sock, &from, i);
            }
        }
    }
}

// ---- start --------------------------------------------------------------------------------

esp_err_t dlna_start(void)
{
    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    snprintf(s_udn, sizeof(s_udn), "uuid:5c1c2f6a-9d3e-4b8a-a7e1-%02x%02x%02x%02x%02x%02x",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    s_mutex = xSemaphoreCreateMutex();
    if (!s_mutex) return ESP_ERR_NO_MEM;

    esp_err_t err = dlna_player_init(on_player);
    if (err != ESP_OK) return err;

    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.server_port = PORT;
    cfg.ctrl_port = 32769;   // the control page's server has 32768
    cfg.max_uri_handlers = 16;
    cfg.max_open_sockets = 6;
    cfg.lru_purge_enable = true;
    cfg.stack_size = 8192;
    cfg.task_caps = MALLOC_CAP_SPIRAM;
    cfg.recv_wait_timeout = 10;
    httpd_handle_t server;
    err = httpd_start(&server, &cfg);
    if (err != ESP_OK) return err;

    httpd_uri_t desc = {.uri = "/dlna/desc.xml", .method = HTTP_GET, .handler = desc_get};
    httpd_register_uri_handler(server, &desc);
    static char uris[SVC_COUNT][4][24];
    for (int i = 0; i < SVC_COUNT; i++) {
        snprintf(uris[i][0], sizeof(uris[i][0]), "/dlna/%s.xml", SVCS[i].path);
        snprintf(uris[i][1], sizeof(uris[i][1]), "/dlna/%s/ctl", SVCS[i].path);
        snprintf(uris[i][2], sizeof(uris[i][2]), "/dlna/%s/evt", SVCS[i].path);
        void *ctx = (void *)(intptr_t)i;
        httpd_uri_t u[] = {
            {.uri = uris[i][0], .method = HTTP_GET, .handler = scpd_get, .user_ctx = ctx},
            {.uri = uris[i][1], .method = HTTP_POST, .handler = ctl_post, .user_ctx = ctx},
            {.uri = uris[i][2], .method = HTTP_SUBSCRIBE, .handler = subscribe, .user_ctx = ctx},
            {.uri = uris[i][2], .method = HTTP_UNSUBSCRIBE, .handler = unsubscribe, .user_ctx = ctx},
        };
        for (size_t k = 0; k < sizeof(u) / sizeof(u[0]); k++) {
            httpd_register_uri_handler(server, &u[k]);
        }
    }

    // Stacks in PSRAM, here and in the player: these tasks never write flash (which
    // makes PSRAM unavailable), and internal RAM is scarce.
    if (xTaskCreatePinnedToCoreWithCaps(ssdp_task, "ssdp", 4096, NULL, 4, NULL, 0, MALLOC_CAP_SPIRAM) != pdPASS ||
        xTaskCreatePinnedToCoreWithCaps(event_task, "dlna_evt", 6144, NULL, 4, NULL, 0, MALLOC_CAP_SPIRAM) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    char name[NAME_MAX_LEN + 1];
    name_get(name, sizeof(name));
    ESP_LOGI(TAG, "DLNA renderer \"%s\" %s", name, s_udn);
    return ESP_OK;
}

static void meta_field(const char *meta, const char *tag, char *out, size_t n)
{
    out[0] = '\0';
    char *v = meta ? soap_arg(meta, tag) : NULL;
    if (v) {
        strlcpy(out, v, n);
        free(v);
    }
}

void dlna_track(char *title, char *artist, char *album, size_t n)
{
    if (!s_mutex) {
        title[0] = artist[0] = album[0] = '\0';
        return;
    }
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    meta_field(s_meta, "title", title, n);
    meta_field(s_meta, "artist", artist, n);
    if (!artist[0]) meta_field(s_meta, "creator", artist, n);
    meta_field(s_meta, "album", album, n);
    xSemaphoreGive(s_mutex);
}

void dlna_name_changed(void)
{
    s_renamed = true;
}

const char *dlna_state(void)
{
    return s_tstate;
}

bool dlna_transport(dlna_transport_t *out)
{
    *out = (dlna_transport_t){0};
    if (!s_mutex) {
        return false;
    }
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    bool loaded = s_uri != NULL;
    out->playing = !strcmp(s_tstate, "PLAYING") || !strcmp(s_tstate, "TRANSITIONING");
    out->active = out->playing || !strcmp(s_tstate, "PAUSED_PLAYBACK");
    out->next = s_next_uri != NULL;
    out->dur_ms = loaded ? track_duration_ms() : 0;
    out->pos_ms = out->active ? dlna_player_position_ms() : 0;
    out->seek = out->active && out->dur_ms && dlna_player_can_seek();
    xSemaphoreGive(s_mutex);
    return loaded;
}

esp_err_t dlna_control(const char *action, uint32_t seek_ms, char *err, size_t err_size)
{
    char body[96];
    snprintf(body, sizeof(body), "<Unit>REL_TIME</Unit><Target>%u:%02u:%02u.%03u</Target>",
             (unsigned)(seek_ms / 3600000), (unsigned)(seek_ms / 60000 % 60),
             (unsigned)(seek_ms / 1000 % 60), (unsigned)(seek_ms % 1000));
    soap_t r = {0};
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    avt_action(action, body, &r);
    xSemaphoreGive(s_mutex);
    sb_free(&r.out);
    ESP_LOGI(TAG, "%s from the web app%s", action, r.code ? " -> error" : "");
    if (r.code) {
        strlcpy(err, r.desc, err_size);
        return ESP_FAIL;
    }
    return ESP_OK;
}
