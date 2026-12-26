// PC test of the buffer for low-delay sound (main/live_core.c): a sender with a wrong clock and a Wi-Fi that
// holds packets up, loses some and hangs now and then.
//
//   cc -O2 -Wall -Wextra -fsanitize=address,undefined -I../main live_test.c ../main/live_core.c -lm -o /tmp/live_test && /tmp/live_test

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "live_core.h"

static int s_failed;
#define CHECK(ok, ...) do { if (!(ok)) { s_failed++; printf("  FAILED: " __VA_ARGS__); printf("\n"); } } while (0)

typedef struct {
    const char *name;
    double drift_ppm;     // how much faster the sender's clock is
    int chunk;            // frames the sender gets at once
    double jitter_ms;     // mean of the hold-ups
    double hang_every_s, hang_ms;
    double loss;
} net_t;

static double uniform(void) { return (rand() + 0.5) / (RAND_MAX + 1.0); }

static double sound(double frame) { return 12000 * sin(frame * 2 * M_PI * 220 / LIVE_RATE); }

typedef struct { double delay_ms, worst_ms, gaps_min, lost, step, ppm, margin_ms; } result_t;

static result_t run(const net_t *net, double seconds, uint32_t first)
{
    static int16_t ring[2 * LIVE_RING];
    static uint8_t have[LIVE_RING];
    static live_core_t l;
    static struct { double at; uint32_t frame; } q[4096];
    int head = 0, tail = 0;
    srand(1);
    live_core_init(&l, ring, have);
    const double send_rate = LIVE_RATE * (1 + net->drift_ppm * 1e-6);
    double now = 0, last_arrival = 0, next_hang = net->hang_every_s, sum = 0, worst = 0;
    uint32_t sent = 0, gaps_before = 0;
    int n = 0;
    double step = 0;
    int32_t before = 0;
    while (now < seconds) {
        // Everything that has been recorded up to now goes out, in packets of a block.
        while ((sent / net->chunk + 1) * (double)net->chunk <= now * send_rate) {
            for (int i = 0; i < net->chunk; i += LIVE_BLOCK, sent += LIVE_BLOCK) {
                double t = (sent / net->chunk + 1) * (double)net->chunk / send_rate;
                if (t >= next_hang && net->hang_every_s) {
                    last_arrival = t + net->hang_ms / 1000;
                    next_hang += net->hang_every_s;
                }
                t += 0.002 - log(uniform()) * net->jitter_ms / 1000;
                if (t < last_arrival) t = last_arrival;     // Wi-Fi keeps the order
                last_arrival = t;
                if (uniform() < net->loss) continue;
                q[head % 4096].at = t;
                q[head++ % 4096].frame = sent;
            }
        }
        while (tail < head && q[tail % 4096].at <= now) {
            int16_t pcm[2 * LIVE_BLOCK];
            for (int i = 0; i < LIVE_BLOCK; i++) pcm[2 * i] = pcm[2 * i + 1] = (int16_t)sound(q[tail % 4096].frame + i);
            live_core_put(&l, first + q[tail++ % 4096].frame, pcm, LIVE_BLOCK);
        }
        int32_t out[2 * LIVE_BLOCK];
        uint32_t read = l.read;
        if (live_core_get(&l, out)) {
            for (int i = 0; i < LIVE_BLOCK; i++) {
                CHECK(out[2 * i] == out[2 * i + 1], "the channels differ");
                double d = fabs((out[2 * i] - (double)before) / 65536);
                if (d > step) step = d;
                before = out[2 * i];
            }
            if (now > seconds / 2) {           // the output buffer starts 5 ms later
                double delay = now - (read - first) / send_rate + 0.005;
                sum += delay;
                if (delay > worst) worst = delay;
                n++;
            } else {
                gaps_before = l.gaps;
            }
        } else {
            before = 0;
        }
        now += LIVE_BLOCK / (LIVE_RATE * (1 + l.ppm * 1e-6));
    }
    return (result_t){n ? sum / n * 1000 : 0, worst * 1000, (l.gaps - gaps_before) / (seconds / 120), l.lost / (seconds * LIVE_RATE), step, l.ppm, l.margin * 1000.0 / LIVE_RATE};
}

int main(void)
{
    static const net_t nets[] = {
        {"quiet Wi-Fi",            0,   240, 0.5, 0,  0,   0},
        {"sender 100 ppm fast",    100, 240, 0.5, 0,  0,   0},
        {"sender 100 ppm slow",   -100, 240, 0.5, 0,  0,   0},
        {"phone records 10 ms",    30,  480, 1,   0,  0,   0},
        {"phone records 20 ms",    30,  960, 1,   0,  0,   0},
        {"usual jitter",           30,  480, 2,   0,  0,   0},
        {"hangs 30 ms every 20 s", 30,  480, 1.5, 20, 30,  0},
        {"hangs 60 ms every 10 s", 30,  480, 1.5, 10, 60,  0},
        {"hangs 150 ms a minute",  30,  480, 1.5, 60, 150, 0},
        {"loses 1 %",              30,  480, 1,   0,  0,   0.01},
    };
    printf("%-24s %8s %8s %9s %7s %7s %7s\n", "", "delay", "worst", "gaps/min", "lost", "ppm", "margin");
    for (size_t i = 0; i < sizeof(nets) / sizeof(nets[0]); i++) {
        result_t r = run(&nets[i], 600, i % 2 ? 0xffffff00u : 1000);
        printf("%-24s %5.1f ms %5.1f ms %9.2f %6.2f%% %7.0f %4.1f ms\n", nets[i].name, r.delay_ms, r.worst_ms, r.gaps_min, 100 * r.lost, r.ppm, r.margin_ms);
        const double own = nets[i].chunk * 1000.0 / LIVE_RATE + 2 + 5;   // recording, way, output
        CHECK(r.step < 12000 * 0.06, "it clicks: a step of %.0f", r.step);
        CHECK(fabs(r.lost - nets[i].loss) < 0.005, "lost %.3f", r.lost);
        if (!nets[i].hang_every_s) {
            CHECK(r.delay_ms > own && r.delay_ms < own + 12 + 8 * nets[i].jitter_ms, "delay");
        }
        CHECK(r.gaps_min < 1.6, "too many gaps");
    }
    puts(s_failed ? "FAILED" : "all ok");
    return s_failed != 0;
}
