#include "home.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>
#include "audio.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_netif_ip_addr.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "group.h"
#include "home_core.h"
#include "lwip/ip4_addr.h"
#include "lwip/sockets.h"
#include "lwip/tcpip.h"
#include "lwip/udp.h"
#include "mdns.h"
#include "name.h"
#include "net.h"
#include "sync.h"

static const char *TAG = "home";

// The others are found with mDNS after joining the network and then hardly ever: its packets go to everything on the
// Wi-Fi, which music for a group does not like. From then on they know each other from their hellos.
#define LOOK_US 600000000LL
#define LOOK_ASKED_US 60000000LL     // while somebody has the page open
static const int LOOKS_S[] = {1, 6, 20, 60};
#define FORGET_US 900000000LL        // not seen for this long: no longer in the list
#define TTL_S 120
#define ANNOUNCE 3                   // times, a second apart

static SemaphoreHandle_t s_mx;       // for s_home
static home_t *s_home;
static int s_sock = -1;
static int64_t s_asked;              // for the list, last

// ---- the shared name --------------------------------------------------------------------

// The library answers to an added name but does not announce it, so computers would keep the address of a
// speaker that is gone for two minutes. An announcement counts only from port 5353, which is the library's.
static void announce_cb(void *arg)
{
    const uint32_t ip = (uint32_t)(uintptr_t)arg;
    static const char NAME[] = CONFIG_ARIA_HOSTNAME;
    uint8_t p[12 + sizeof(NAME) + 1 + 7 + 14 + 18];
    size_t n = 0;
    memcpy(p, (const uint8_t[12]){0, 0, 0x84, 0, 0, 0, 0, 2}, 12);   // an answer with two records
    n = 12;
    p[n++] = sizeof(NAME) - 1;
    memcpy(p + n, NAME, sizeof(NAME) - 1);
    n += sizeof(NAME) - 1;
    memcpy(p + n, "\5local", 7);   // with the 0 at the end
    n += 7;
    // A, in place of what is known (0x80), and NSEC: there is no other kind of address
    memcpy(p + n, (const uint8_t[]){0, 1, 0x80, 1, 0, 0, 0, TTL_S, 0, 4}, 10);
    memcpy(p + n + 10, &ip, 4);
    n += 14;
    memcpy(p + n, (const uint8_t[]){0xc0, 12, 0, 47, 0x80, 1, 0, 0, 0, TTL_S, 0, 5, 0xc0, 12, 0, 1, 0x40}, 17);
    n += 17;

    struct udp_pcb *pcb = udp_pcbs;
    while (pcb && pcb->local_port != 5353) pcb = pcb->next;
    struct netif *nif = NULL;
    NETIF_FOREACH(nif) {
        if (netif_ip4_addr(nif)->addr == ip) break;
    }
    if (!pcb || !nif) return;
    struct pbuf *b = pbuf_alloc(PBUF_TRANSPORT, n, PBUF_RAM);
    if (!b) return;
    pbuf_take(b, p, n);
    const ip_addr_t to = IPADDR4_INIT_BYTES(224, 0, 0, 251);
    udp_sendto_if(pcb, b, &to, 5353, nif);
    pbuf_free(b);
}

// 0: no longer answer. The name then stays without an address: the library may still have an answer with it in
// its queue, so removing it is not safe.
static bool answer_with(uint32_t ip)
{
    static bool added;
    mdns_ip_addr_t a = {.addr = {.type = ESP_IPADDR_TYPE_V4, .u_addr.ip4.addr = ip}};
    esp_err_t err = ESP_OK;
    if (added) {
        err = mdns_delegate_hostname_set_address(CONFIG_ARIA_HOSTNAME, ip ? &a : NULL);
    } else if (ip) {
        err = mdns_delegate_hostname_add(CONFIG_ARIA_HOSTNAME, &a);
        added = err == ESP_OK;
    }
    if (err != ESP_OK) ESP_LOGW(TAG, "shared name: %s", esp_err_to_name(err));
    else ESP_LOGI(TAG, "%s to %s.local", ip ? "answering" : "leaving it to another speaker to answer", CONFIG_ARIA_HOSTNAME);
    return err == ESP_OK;
}

bool home_is_shared_host(const char *host)
{
    const size_t n = strlen(CONFIG_ARIA_HOSTNAME);
    return !strncasecmp(host, CONFIG_ARIA_HOSTNAME, n) && !strncasecmp(host + n, ".local", 6) &&
           (host[n + 6] == '\0' || host[n + 6] == ':' || host[n + 6] == '.');
}

// ---- who is there -----------------------------------------------------------------------

static void look(void)
{
    mdns_result_t *all = NULL;
    if (mdns_query_ptr("_aria", "_tcp", 2000, HOME_MAX + 1, &all) != ESP_OK) return;
    const int64_t now = esp_timer_get_time();
    xSemaphoreTake(s_mx, portMAX_DELAY);
    for (mdns_result_t *r = all; r; r = r->next) {
        const char *id = NULL;
        for (size_t i = 0; i < r->txt_count; i++) {
            if (!strcmp(r->txt[i].key, "id")) id = r->txt[i].value;
        }
        uint32_t ip = 0;
        for (mdns_ip_addr_t *a = r->addr; a && !ip; a = a->next) {
            if (a->addr.type == ESP_IPADDR_TYPE_V4) ip = a->addr.u_addr.ip4.addr;
        }
        if (id && net_is_neighbour(ip)) home_found(s_home, id, r->instance_name ? r->instance_name : "Aria", ip, now);
    }
    xSemaphoreGive(s_mx);
    mdns_query_results_free(all);
}

static void send_hello(uint32_t ip, const hello_t *m)
{
    const struct sockaddr_in to = {.sin_family = AF_INET, .sin_port = htons(HOME_PORT), .sin_addr.s_addr = ip};
    sendto(s_sock, m, sizeof(*m), MSG_DONTWAIT, (const struct sockaddr *)&to, sizeof(to));
}

// Hellos, questions and the calls for the shared name are few, but with a speaker behind a repeater even these cost
// music. So there are hardly any while a group plays (HELLO_PLAYS).
static bool plays_in_group(void)
{
#if CONFIG_ARIA_SYNC
    sync_stats_t s;
    sync_get_stats(&s);
    if (s.playing) return true;
    audio_stats_t a;
    audio_get_stats(&a);
    return group_count() && a.source[0];
#else
    return false;
#endif
}

// Before a restart: another one takes the name at once.
static void bye(void)
{
    if (s_sock < 0 || !net_is_connected() || xSemaphoreTake(s_mx, pdMS_TO_TICKS(50)) != pdTRUE) return;
    hello_t m;
    home_hello(s_home, &m);
    m.flags = (m.flags & ~HELLO_HOLDS) | HELLO_BYE;
    for (int i = 0; i < s_home->n; i++) send_hello(s_home->peer[i].ip, &m);
    xSemaphoreGive(s_mx);
    vTaskDelay(pdMS_TO_TICKS(40));
}

static size_t entry(char *out, size_t n, const home_peer_t *p)
{
    char esc[2 * NAME_MAX_LEN + 1], ip[16];
    size_t o = 0;
    for (const char *c = p->name; *c && o + 3 < sizeof(esc); c++) {
        if (*c == '"' || *c == '\\') esc[o++] = '\\';
        esc[o++] = (unsigned char)*c < 0x20 ? ' ' : *c;
    }
    esc[o] = '\0';
    esp_ip4addr_ntoa(&(esp_ip4_addr_t){.addr = p->ip}, ip, sizeof(ip));
    return snprintf(out, n, "{\"id\":\"%s\",\"name\":\"%s\",\"address\":\"%s\"}", p->id, esc, ip);
}

void home_json(char *out, size_t n)
{
    xSemaphoreTake(s_mx, portMAX_DELAY);
    s_asked = esp_timer_get_time();
    name_get(s_home->me.name, sizeof(s_home->me.name));
    size_t o = snprintf(out, n, "[");
    o += entry(out + o, n - o, &s_home->me);
    for (int i = 0; i < s_home->n && o + 180 < n; i++) {
        out[o++] = ',';
        o += entry(out + o, n - o, &s_home->peer[i]);
    }
    xSemaphoreGive(s_mx);
    snprintf(out + o, n - o, "]");
}

int home_addresses(uint32_t *ip, int max)
{
    xSemaphoreTake(s_mx, portMAX_DELAY);
    int n = 0;
    for (int i = 0; i < s_home->n && n < max; i++) {
        if (s_home->peer[i].ip) ip[n++] = s_home->peer[i].ip;
    }
    xSemaphoreGive(s_mx);
    return n;
}

// ---- task -------------------------------------------------------------------------------

static uint32_t my_ip(void)
{
    ip4_addr_t ip;
    return net_is_connected() && ip4addr_aton(net_ip(), &ip) ? ip.addr : 0;
}

static void receive(void)
{
    uint8_t buf[sizeof(hello_t) + 1];
    struct sockaddr_in from;
    socklen_t len = sizeof(from);
    const int n = recvfrom(s_sock, buf, sizeof(buf), 0, (struct sockaddr *)&from, &len);
    if (n <= 0 || !net_is_neighbour(from.sin_addr.s_addr)) return;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    if (home_heard(s_home, buf, n, from.sin_addr.s_addr, esp_timer_get_time())) {
        hello_t m;
        home_hello(s_home, &m);
        send_hello(from.sin_addr.s_addr, &m);
    }
    xSemaphoreGive(s_mx);
}

static void home_task(void *arg)
{
    int64_t next_step = 0, next_look = 0, looked = 0;
    int looks = 0, announce = 0;
    for (;;) {
        receive();   // waits for half a second at most
        int64_t now = esp_timer_get_time();
        const uint32_t ip = my_ip();
        if (!ip) {
            s_home->me.ip = 0;
            continue;
        }
        if (now < next_step) continue;
        next_step = now + 900000;
        const bool plays = plays_in_group();

        xSemaphoreTake(s_mx, portMAX_DELAY);
        if (s_home->me.ip != ip) {   // joined, or the router gave us another address
            s_home->me.ip = ip;
            home_joined(s_home, now);
            looks = 0;
            home_news(s_home, now);
            next_look = now + LOOKS_S[0] * 1000000LL;
            if (s_home->me.flags & HELLO_HOLDS && answer_with(ip)) announce = ANNOUNCE;
        }
        name_get(s_home->me.name, sizeof(s_home->me.name));
        home_plays(s_home, plays, now);
        if (!plays || !s_home->me.rssi) s_home->me.rssi = net_rssi();
#if CONFIG_ARIA_SYNC
        s_home->me.flags = (s_home->me.flags & ~HELLO_BUSY) | (group_count() ? HELLO_BUSY : 0);
#endif
        home_forget(s_home, now, FORGET_US);
        for (uint32_t to; (to = home_ask(s_home, now));) {
            hello_t m;
            home_hello(s_home, &m);
            m.flags |= HELLO_ASK;
            send_hello(to, &m);
        }
        const home_step_t step = home_step(s_home, now);
        if (step == HOME_TAKE && !answer_with(ip)) s_home->me.flags &= ~HELLO_HOLDS;
        else if (step == HOME_TAKE || step == HOME_REPEAT) announce = ANNOUNCE;
        if (step == HOME_LEAVE) {
            answer_with(0);
            announce = 0;
        }
        if (step == HOME_TAKE || step == HOME_LEAVE) home_news(s_home, now);
        for (uint32_t to; (to = home_tell(s_home, now));) {
            hello_t m;
            home_hello(s_home, &m);
            send_hello(to, &m);
        }
        const bool asked = s_asked && now - s_asked < 15000000;
        xSemaphoreGive(s_mx);

        if (announce) {
            announce--;
            tcpip_callback(announce_cb, (void *)(uintptr_t)ip);
        }
        if (now >= next_look || (asked && now - looked >= LOOK_ASKED_US)) {
            look();
            looked = now;
            const int n = sizeof(LOOKS_S) / sizeof(LOOKS_S[0]);
            if (looks < n) looks++;
            next_look = now + (looks < n ? (LOOKS_S[looks] - LOOKS_S[looks - 1]) * 1000000LL : LOOK_US);
        }
    }
}

esp_err_t home_start(void)
{
    s_mx = xSemaphoreCreateMutex();
    s_home = heap_caps_calloc(1, sizeof(*s_home), MALLOC_CAP_SPIRAM);
    if (!s_mx || !s_home) return ESP_ERR_NO_MEM;
    strlcpy(s_home->me.id, name_id(), sizeof(s_home->me.id));
    s_sock = socket(AF_INET, SOCK_DGRAM, 0);
    const struct sockaddr_in any = {.sin_family = AF_INET, .sin_port = htons(HOME_PORT), .sin_addr.s_addr = htonl(INADDR_ANY)};
    const struct timeval wait = {.tv_usec = 500000};
    if (s_sock < 0 || setsockopt(s_sock, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof(wait)) ||
        bind(s_sock, (const struct sockaddr *)&any, sizeof(any))) {
        return ESP_FAIL;
    }
    esp_register_shutdown_handler(bye);
    return xTaskCreatePinnedToCoreWithCaps(home_task, "home", 4096, NULL, 2, NULL, 0, MALLOC_CAP_SPIRAM) == pdPASS
               ? ESP_OK : ESP_ERR_NO_MEM;
}
