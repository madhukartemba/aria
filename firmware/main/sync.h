#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

typedef struct {
    char leader[16];        // address, "" = none
    bool clock_ready;
    bool playing;
    int32_t error_us;       // how late we play against the leader's schedule, averaged
    int32_t peak_us;        // largest since the last report
    float ppm;              // DAC clock trim
    float skew_ppm;         // the leader's clock against ours
    uint32_t clock_error_us, rtt_min_us;
    uint32_t received, recovered, lost, late, resend_requests, resyncs;
    uint32_t buffered_ms;
} sync_stats_t;

esp_err_t sync_start(void);
void sync_get_stats(sync_stats_t *out);
// The leader makes this speaker the leader, since it plays something of its own (group.c). `packet`: a lead_t
void group_take(const void *packet, uint32_t old_leader);
void group_note_low_delay(bool on);   // what the leader has set (group_set_low_delay())
