#include "captive.h"

#include <string.h>
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"

static const char *TAG = "captive";
static volatile bool s_run;
static TaskHandle_t s_task;

static void dns_task(void *arg)
{
    int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    struct sockaddr_in addr = {.sin_family = AF_INET, .sin_port = htons(53),
                               .sin_addr.s_addr = htonl(INADDR_ANY)};
    if (sock < 0 || bind(sock, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        ESP_LOGE(TAG, "cannot bind port 53");
        if (sock >= 0) close(sock);
        s_task = NULL;
        vTaskDelete(NULL);
        return;
    }
    struct timeval tv = {.tv_sec = 1};
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    static uint8_t buf[512];

    while (s_run) {
        struct sockaddr_in from;
        socklen_t fl = sizeof(from);
        int n = recvfrom(sock, buf, sizeof(buf) - 16, 0, (struct sockaddr *)&from, &fl);
        if (n < 12 || (buf[2] & 0x80)) continue;            // too short, or a response
        if (buf[4] != 0 || buf[5] != 1) continue;           // exactly one question
        int q = 12;
        while (q < n && buf[q]) q += buf[q] + 1;            // skip the name's labels
        if (q + 5 > n) continue;
        int qend = q + 5;                                   // 0 byte, type, class
        uint16_t qtype = buf[q + 1] << 8 | buf[q + 2];

        buf[2] = 0x84 | (buf[2] & 0x01);   // response, authoritative, keep RD
        buf[3] = 0x80;                     // RA, no error
        buf[6] = 0; buf[7] = qtype == 1;   // one answer for A, none otherwise
        buf[8] = buf[9] = buf[10] = buf[11] = 0;
        int len = qend;
        if (qtype == 1) {
            static const uint8_t ans[] = {0xC0, 0x0C, 0, 1, 0, 1, 0, 0, 0, 60, 0, 4,
                                          192, 168, 4, 1};
            memcpy(buf + qend, ans, sizeof(ans));
            len += sizeof(ans);
        }
        sendto(sock, buf, len, 0, (struct sockaddr *)&from, fl);
    }
    close(sock);
    s_task = NULL;
    vTaskDelete(NULL);
}

void captive_dns_start(void)
{
    if (s_task) {
        s_run = true;
        return;
    }
    s_run = true;
    xTaskCreate(dns_task, "dns", 3072, NULL, 3, &s_task);
}

void captive_dns_stop(void)
{
    s_run = false;   // the task notices within a second and exits
}
