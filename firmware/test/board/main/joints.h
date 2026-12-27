// Finds solder bridges and open joints by driving each pin of the module and watching all others.
// Plain C: board_check.c runs it on a PC against made-up faults.
#pragma once

#include <stdbool.h>           // and before this file the pins.h of the board: this one's or test/board-modules'

typedef enum { MODE_LOW, MODE_HIGH, MODE_PULL_UP, MODE_PULL_DOWN, MODE_FLOAT } pin_mode_t;

typedef struct {
    void (*mode)(int gpio, pin_mode_t mode);   // LOW and HIGH: weakly, there may be a short
    int (*read)(int gpio);
    void (*wait_us)(int us);
} pin_ops_t;

typedef enum { FAULT_GROUND, FAULT_SUPPLY, FAULT_JOINED, FAULT_OPEN } fault_kind_t;

typedef struct {
    fault_kind_t kind;
    int a, b;                // places in PINS; b only for FAULT_JOINED
} fault_t;

#define SETTLE_US 3000       // the knob's 10 nF, charged through a pull-up of 10 kohm: 0.1 ms; the rest is margin

static int joints_check(const pin_ops_t *ops, fault_t *out, int max)
{
    int found = 0;
    bool dead[PIN_COUNT] = {false};
#define FAULT(k, x, y) do { if (found < max) out[found] = (fault_t){k, x, y}; found++; } while (0)

    for (int i = 0; i < PIN_COUNT; i++) ops->mode(PINS[i].gpio, MODE_PULL_UP);
    ops->wait_us(100000);                                 // 2.2 uF at the socket's switch

    for (int a = 0; a < PIN_COUNT; a++) {
        if (PINS[a].kind == PIN_LISTEN) continue;
        // A pin that follows this one up and down, twice, is joined to it. One held by something else does not move.
        bool follows[PIN_COUNT], low_ok = true, high_ok = true;
        for (int b = 0; b < PIN_COUNT; b++) follows[b] = b != a;
        for (int turn = 0; turn < 4; turn++) {
            const int level = turn & 1;
            ops->mode(PINS[a].gpio, level ? MODE_HIGH : MODE_LOW);
            ops->wait_us(SETTLE_US);
            const int own = ops->read(PINS[a].gpio);
            if (level && !own) high_ok = false;
            if (!level && own) low_ok = false;
            for (int b = 0; b < PIN_COUNT; b++) {
                if (follows[b] && ops->read(PINS[b].gpio) != level) follows[b] = false;
            }
        }
        ops->mode(PINS[a].gpio, MODE_PULL_UP);
        ops->wait_us(SETTLE_US);
        dead[a] = !high_ok || !low_ok;
        if (!high_ok) FAULT(FAULT_GROUND, a, 0);
        else if (!low_ok) FAULT(FAULT_SUPPLY, a, 0);
        else {
            for (int b = 0; b < PIN_COUNT; b++) {
                // Each pair once; the pins that are never driven have only this chance
                if (follows[b] && (b > a || PINS[b].kind == PIN_LISTEN)) FAULT(FAULT_JOINED, a, b);
            }
        }
    }

    // Open joints: the board's resistor must win against the chip's own, much weaker one, or empty a floating pin.
    for (int a = 0; a < PIN_COUNT; a++) {
        if (dead[a]) continue;
        if (PINS[a].kind == PIN_PULLED_UP) {
            ops->mode(PINS[a].gpio, MODE_PULL_DOWN);
            ops->wait_us(SETTLE_US);
            if (!ops->read(PINS[a].gpio)) FAULT(FAULT_OPEN, a, 0);
        } else if (PINS[a].kind == PIN_PULLED_DOWN) {
            ops->mode(PINS[a].gpio, MODE_HIGH);
            ops->wait_us(100);
            ops->mode(PINS[a].gpio, MODE_FLOAT);
            ops->wait_us(50);
            if (ops->read(PINS[a].gpio)) FAULT(FAULT_OPEN, a, 0);
        }
    }
    for (int i = 0; i < PIN_COUNT; i++) ops->mode(PINS[i].gpio, MODE_FLOAT);
#undef FAULT
    return found;
}
