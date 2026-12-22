#include "tcp_stream.h"

#include <string.h>
#include "audio.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "sdkconfig.h"

static const char *TAG = "stream";

static char s_client[24];
static uint32_t s_session;

static const audio_stream_cfg_t TCP_CFG = {
    .source = "tcp",
    .prebuffer_ms = CONFIG_ARIA_PREBUFFER_MS,
    .max_fill_ms = CONFIG_ARIA_BUFFER_MS,
    .drift_correct = false,
};

const char *tcp_stream_client(void)
{
    return s_client;
}

static bool fd_readable(int fd)
{
    fd_set rf;
    FD_ZERO(&rf);
    FD_SET(fd, &rf);
    struct timeval tv = {0};
    return select(fd + 1, &rf, NULL, NULL, &tv) > 0;
}

static void end_client(int *cfd, uint64_t total)
{
    // Keep the buffer frame-aligned if the sender stopped mid-frame.
    static const uint8_t zeros[4] = {0};
    size_t pad = (4 - (total % 4)) % 4;
    if (pad) {
        audio_write(s_session, zeros, pad, portMAX_DELAY);
    }
    audio_stream_end(s_session);
    close(*cfd);
    *cfd = -1;
    ESP_LOGI(TAG, "client %s done, %llu bytes", s_client, (unsigned long long)total);
    s_client[0] = '\0';
}

static void stream_task(void *arg)
{
    static uint8_t buf[4096];

    int lfd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    int one = 1;
    setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in addr = {
        .sin_family = AF_INET,
        .sin_port = htons(CONFIG_ARIA_STREAM_PORT),
        .sin_addr.s_addr = htonl(INADDR_ANY),
    };
    if (bind(lfd, (struct sockaddr *)&addr, sizeof(addr)) != 0 || listen(lfd, 2) != 0) {
        ESP_LOGE(TAG, "cannot listen on port %d", CONFIG_ARIA_STREAM_PORT);
        vTaskDelete(NULL);
        return;
    }
    ESP_LOGI(TAG, "listening on TCP %d", CONFIG_ARIA_STREAM_PORT);

    int cfd = -1;
    uint64_t total = 0;

    for (;;) {
        fd_set rf;
        FD_ZERO(&rf);
        FD_SET(lfd, &rf);
        int maxfd = lfd;
        if (cfd >= 0) {
            FD_SET(cfd, &rf);
            if (cfd > maxfd) maxfd = cfd;
        }
        if (select(maxfd + 1, &rf, NULL, NULL, NULL) <= 0) {
            continue;
        }

        if (FD_ISSET(lfd, &rf)) {
            struct sockaddr_in peer;
            socklen_t plen = sizeof(peer);
            int nfd = accept(lfd, (struct sockaddr *)&peer, &plen);
            if (nfd >= 0) {
                if (cfd >= 0) {
                    ESP_LOGI(TAG, "new client replaces %s", s_client);
                    close(cfd);
                }
                cfd = nfd;
                total = 0;
                int ka = 1;
                setsockopt(cfd, SOL_SOCKET, SO_KEEPALIVE, &ka, sizeof(ka));
                snprintf(s_client, sizeof(s_client), "%s:%u",
                         inet_ntoa(peer.sin_addr), ntohs(peer.sin_port));
                ESP_LOGI(TAG, "client %s connected", s_client);
                s_session = audio_stream_begin(&TCP_CFG);
            }
            continue;
        }

        if (cfd >= 0 && FD_ISSET(cfd, &rf)) {
            int n = recv(cfd, buf, sizeof(buf), 0);
            if (n <= 0) {
                end_client(&cfd, total);
                continue;
            }
            if (!audio_stream_active(s_session)) {
                ESP_LOGI(TAG, "another source took over; closing %s", s_client);
                close(cfd);
                cfd = -1;
                s_client[0] = '\0';
                continue;
            }
            total += n;
            size_t off = 0;
            while (off < (size_t)n) {
                off += audio_write(s_session, buf + off, n - off, pdMS_TO_TICKS(50));
                // Buffer full: while we wait, let a new sender take over.
                if (off < (size_t)n && fd_readable(lfd)) {
                    break;
                }
            }
        }
    }
}

esp_err_t tcp_stream_start(void)
{
    BaseType_t ok = xTaskCreatePinnedToCoreWithCaps(stream_task, "tcp_stream", 6144, NULL, 12, NULL, 0,
                                                    MALLOC_CAP_SPIRAM);   // it never writes flash
    return ok == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}
