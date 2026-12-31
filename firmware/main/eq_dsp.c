// Parametric equalizer: filter design and processing.
//
// Design: textbook (bilinear) filters are squeezed towards half the sample rate, so a
// 12 kHz band at 44.1 kHz comes out too narrow. Here the poles come from the analog
// filter by impulse invariance and the zeros are solved to match the analog magnitude
// (after M. Vicanek, "Matched Second Order Digital Filters", 2016). Several variants
// plus the bilinear one are compared with the analog curve and the closest is used.
//
// Processing: direct form I in 32-bit fixed point with 64-bit sums. The bits lost when
// the sum is cut to 32 bits are fed back (second-order noise shaping), which cancels
// the noise that low-frequency filters otherwise build up. The FPU's 24-bit floats
// would be worse than a 24-bit source there.

#include "eq_dsp.h"

#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#ifdef ESP_PLATFORM
#include "esp_attr.h"
#else
#define IRAM_ATTR
#endif

#define PI 3.14159265358979323846

// ---- design ---------------------------------------------------------------

// Analog prototype, coefficients of s^0 s^1 s^2 with s normalised to the band frequency.
typedef struct { double n[3], d[3]; } proto_t;

static proto_t prototype(int type, double gain, double q)
{
    double A = pow(10, gain / 40), r = sqrt(A) / q;
    switch (type) {
    case EQ_LOW_SHELF:  return (proto_t){{A * A, A * r, A}, {1, r, A}};
    case EQ_HIGH_SHELF: return (proto_t){{A, A * r, A * A}, {A, r, 1}};
    case EQ_LOW_PASS:   return (proto_t){{1, 0, 0}, {1, 1 / q, 1}};
    case EQ_HIGH_PASS:  return (proto_t){{0, 0, 1}, {1, 1 / q, 1}};
    case EQ_NOTCH:      return (proto_t){{1, 0, 1}, {1, 1 / q, 1}};
    default:            return (proto_t){{1, A / q, 1}, {1, 1 / (A * q), 1}};
    }
}

static double proto_mag2(const proto_t *p, double x)   // x = freq / band freq
{
    double x2 = x * x;
    double nr = p->n[0] - p->n[2] * x2, dr = p->d[0] - p->d[2] * x2;
    return (nr * nr + p->n[1] * p->n[1] * x2) / (dr * dr + p->d[1] * p->d[1] * x2);
}

// |c0 + c1 z^-1 + c2 z^-2|^2, exact at low frequencies too; p = sin^2(w/2)
static double poly_mag2(double c0, double c1, double c2, double p)
{
    double s = c0 + c1 + c2, d = c0 - c1 + c2;
    return s * s * (1 - p) + d * d * p - 16 * c0 * c2 * p * (1 - p);
}

static double coef_mag2(const eq_coef_t *c, double p)
{
    return poly_mag2(c->b0, c->b1, c->b2, p) / poly_mag2(1, c->a1, c->a2, p);
}

static double half_sin2(double w)
{
    double s = sin(w / 2);
    return s * s;
}

static bool stable(double a1, double a2)
{
    return fabs(a2) < 1 && fabs(a1) < 1 + a2;
}

// How fast the slowest root dies away, per radian: of c0 + c1 s + c2 s^2 ...
static double analog_decay(const double *c)
{
    double q = c[1] * c[1] - 4 * c[0] * c[2];
    return q > 0 ? 2 * c[0] / (c[1] + sqrt(q)) : c[1] / (2 * c[2]);
}

// ... and per sample, of z^2 + a1 z + a2.
static double decay(double a1, double a2)
{
    double q = a1 * a1 / 4 - a2;
    return -log(q > 0 ? fabs(a1) / 2 + sqrt(q) : sqrt(a2));
}

static eq_coef_t bilinear(const proto_t *p, double w0)
{
    double k = 1 / tan(w0 / 2), k2 = k * k;
    const double *n = p->n, *d = p->d;
    double a0 = d[0] + d[1] * k + d[2] * k2;
    return (eq_coef_t){
        (n[0] + n[1] * k + n[2] * k2) / a0, 2 * (n[0] - n[2] * k2) / a0, (n[0] - n[1] * k + n[2] * k2) / a0,
        2 * (d[0] - d[2] * k2) / a0, (d[0] - d[1] * k + d[2] * k2) / a0};
}

// Zeros from the squared magnitude B0 (1-p) + B1 p + B2 4p(1-p).
static bool zeros(double B0, double B1, double B2, eq_coef_t *c)
{
    if (!(B0 >= 0) || !(B1 >= 0)) return false;
    double r0 = sqrt(B0), r1 = sqrt(B1), W = (r0 + r1) / 2, D = W * W + B2;
    if (D < 0) return false;
    c->b0 = (W + sqrt(D)) / 2;
    if (!(c->b0 > 0)) return false;
    c->b1 = (r0 - r1) / 2;
    c->b2 = -B2 / (4 * c->b0);
    return true;
}

#define GRID_WIDE 40   // across the audible range
#define GRID_NEAR 9    // around the band, which may be narrower than the steps above
#define GRID (GRID_WIDE + GRID_NEAR)
typedef struct {
    int type;
    proto_t pr;
    double w0, p0;                  // band frequency, rad/sample; sin^2(w0/2)
    double min_damp;                // least 1 - r^2 of the zeros: never much sharper than analog
    double pole_decay, zero_decay;  // least decay(): never ringing much longer than analog
    double p[GRID], want[GRID];     // where the result is compared with the analog curve
} design_t;

// Worst relative error of |H|^2 (0.01 = 0.04 dB); gives up once it exceeds `limit`.
static double error(const design_t *d, const eq_coef_t *c, double limit)
{
    double worst = 0;
    for (int i = 0; i < GRID; i++) {
        double e = fabs(coef_mag2(c, d->p[i]) - d->want[i]) / (d->want[i] + 1e-3);
        if (!(e <= worst)) worst = e;   // also catches NaN
        if (!(worst < limit)) break;
    }
    return worst;
}

// Poles of the analog filter (frequency wp, damping z), sampled.
static bool poles(double wp, double z, eq_coef_t *c)
{
    if (wp > 0.999 * PI) return false;
    double r = exp(-z * wp);
    c->a1 = z <= 1 ? -2 * r * cos(sqrt(1 - z * z) * wp) : -2 * r * cosh(sqrt(z * z - 1) * wp);
    c->a2 = r * r;
    return stable(c->a1, c->a2);
}

// Zeros must be inside the unit circle, as cuts swap them with the poles, and not so
// close to it that they make a spike between the points compared.
static bool good_zeros(const design_t *d, const eq_coef_t *c)
{
    return stable(c->b1 / c->b0, c->b2 / c->b0) && 1 - c->b2 / c->b0 >= d->min_damp &&
           decay(c->b1 / c->b0, c->b2 / c->b0) >= d->zero_decay;
}

// A filter with the given poles whose magnitude is right at DC, at half the sample rate
// and at `at` x the band frequency (as far as its type allows).
static bool match(const design_t *d, double wp, double z, double at, eq_coef_t *c)
{
    if (at * d->w0 > 0.97 * PI || !poles(wp, z, c) || decay(c->a1, c->a2) < d->pole_decay) return false;
    double s = 1 + c->a1 + c->a2, n = 1 - c->a1 + c->a2, p = half_sin2(at * d->w0);
    if (d->type == EQ_NOTCH) {   // zeros exactly at the band frequency
        c->b0 = c->b2 = s / (4 * d->p0);
        c->b1 = -2 * (1 - 2 * d->p0) * c->b0;
        return true;
    }
    double R = poly_mag2(1, c->a1, c->a2, p) * proto_mag2(&d->pr, at);
    if (d->type == EQ_HIGH_PASS) {   // both zeros exactly at DC
        c->b0 = c->b2 = sqrt(R) / (4 * p);
        c->b1 = -2 * c->b0;
        return true;
    }
    double B0 = s * s * proto_mag2(&d->pr, 0), B1 = n * n * proto_mag2(&d->pr, PI / d->w0);
    return zeros(B0, B1, (R - B0 * (1 - p) - B1 * p) / (4 * p * (1 - p)), c) && good_zeros(d, c);
}

// Vicanek's peak: gain and zero slope at the peak, unity at DC.
static bool match_peak(const design_t *d, double wp, double z, eq_coef_t *c)
{
    if (!poles(wp, z, c)) return false;
    double s = 1 + c->a1 + c->a2, n = 1 - c->a1 + c->a2, p = d->p0;
    double A0 = s * s, A1 = n * n, A2 = -4 * c->a2, g2 = proto_mag2(&d->pr, 1);
    double R1 = poly_mag2(1, c->a1, c->a2, p) * g2, R2 = (A1 - A0 + 4 * (1 - 2 * p) * A2) * g2;
    double B2 = (R1 - R2 * p - A0) / (4 * p * p);
    return zeros(A0, R2 + A0 - 4 * (1 - 2 * p) * B2, B2, c) && good_zeros(d, c);
}

#define GOOD_ENOUGH 0.005   // 0.02 dB

// Half as fast as the analog filter, or gone within 7 samples. Without this the search can
// end up with a pole next to 1 and a zero that almost hides it: right in the audible range,
// but a trace of DC then takes minutes to fade. Asking for more would cost accuracy.
static double least_decay(const double *c, double w0)
{
    return fmin(0.5 * analog_decay(c) * w0, 0.15);
}

bool eq_design(const eq_band_t *b, double rate, eq_coef_t *out)
{
    bool has_gain = b->type <= EQ_HIGH_SHELF;
    if (!b->on || b->freq >= 0.49 * rate || (has_gain && fabsf(b->gain) < 0.005f)) {
        return false;
    }
    bool cut = has_gain && b->gain < 0;   // a cut is the exact inverse of the boost
    static design_t d;   // ~1 KB, too much for some callers' stacks; eq.c designs one at a time
    d = (design_t){.type = b->type, .pr = prototype(b->type, fabs(b->gain), b->q), .w0 = 2 * PI * b->freq / rate};
    d.p0 = half_sin2(d.w0);
    d.pole_decay = least_decay(d.pr.d, d.w0);
    if (has_gain) {
        double wn = d.w0 * sqrt(d.pr.n[0] / d.pr.n[2]), zn = d.pr.n[1] / (2 * sqrt(d.pr.n[0] * d.pr.n[2]));
        d.zero_decay = least_decay(d.pr.n, d.w0);
        d.min_damp = 0.6 * (1 - exp(-2 * zn * wn));
    }
    double top = fmin(20000, 0.49 * rate), step = pow(top / 20, 1.0 / (GRID_WIDE - 1)), f = 20;
    for (int i = 0; i < GRID; i++, f *= step) {
        static const double near[GRID_NEAR] = {0, -0.15, 0.15, -0.35, 0.35, -0.7, 0.7, -1.4, 1.4};
        double fi = i < GRID_WIDE ? f : b->freq * exp(near[i - GRID_WIDE] / fmax(b->q, 1));
        if (fi > top) fi = b->freq;   // beyond hearing
        d.p[i] = half_sin2(2 * PI * fi / rate);
        d.want[i] = proto_mag2(&d.pr, fi / b->freq);
    }

    eq_coef_t best = bilinear(&d.pr, d.w0), c;
    double best_err = error(&d, &best, 1e30), e;
    double wp = d.w0 * sqrt(d.pr.d[0] / d.pr.d[2]), z = d.pr.d[1] / (2 * sqrt(d.pr.d[0] * d.pr.d[2]));
    if (d.type == EQ_PEAK && match_peak(&d, wp, z, &c) && (e = error(&d, &c, best_err)) < best_err) {
        best = c;
        best_err = e;
    }
    // High bands, whose analog curve reaches past half the sample rate, need more: search
    // around the analog poles for the closest curve.
    static const double starts[] = {0.5, 1, 1.41};
    double x[3] = {fmin(wp, 0.9 * PI), z, 1}, xe = 1e30;
    for (size_t i = 0; i < sizeof starts / sizeof starts[0] && best_err > GOOD_ENOUGH; i++) {
        if (match(&d, x[0], z, starts[i], &c) && (e = error(&d, &c, xe)) < xe) {
            xe = e;
            x[2] = starts[i];
            if (e < best_err) {
                best = c;
                best_err = e;
            }
        }
    }
    for (double k = 1.35; k > 1.01 && best_err > GOOD_ENOUGH; ) {
        bool better = false;
        for (int i = 0; i < 6; i++) {
            double y[3] = {x[0], x[1], x[2]};
            y[i / 2] *= i & 1 ? k : 1 / k;
            if (y[1] < 0.6 * z) continue;   // poles not much sharper than analog either
            if (match(&d, y[0], y[1], y[2], &c) && (e = error(&d, &c, xe)) < xe) {
                xe = e;
                memcpy(x, y, sizeof x);
                better = true;
                if (e < best_err) {
                    best = c;
                    best_err = e;
                }
            }
        }
        if (!better) k = sqrt(k);
    }
    if (cut) {
        best = (eq_coef_t){1 / best.b0, best.a1 / best.b0, best.a2 / best.b0,
                           best.b1 / best.b0, best.b2 / best.b0};
    }
    *out = best;
    return stable(best.a1, best.a2);
}

double eq_target_db(const eq_band_t *b, double freq)
{
    proto_t p = prototype(b->type, b->gain, b->q);
    return 10 * log10(proto_mag2(&p, freq / b->freq));
}

double eq_coef_db(const eq_coef_t *c, double rate, double freq)
{
    return 10 * log10(coef_mag2(c, half_sin2(2 * PI * freq / rate)));
}

static eq_fix_t to_fixed(const eq_coef_t *c)
{
    double v[5] = {c->b0, c->b1, c->b2, -c->a1, -c->a2}, sum = 0, max = 0;
    for (int i = 0; i < 5; i++) {
        sum += fabs(v[i]);
        max = fmax(max, fabs(v[i]));
    }
    // As many bits as fit, such that five full-scale products cannot overflow 64 bits,
    // here and in neutral(), whose b0 b1 b2 are 1 a1 a2.
    sum = fmax(sum, 1 + 2 * (fabs(v[3]) + fabs(v[4])));
    int shift = 30;
    while (shift > 16 && (ldexp(sum, shift) >= 4.2e9 || ldexp(max, shift) >= 2147483000.0)) shift--;
    eq_fix_t f = {.shift = shift, .active = 1};
    for (int i = 0; i < 5; i++) f.c[i] = (int32_t)llround(ldexp(v[i], shift));
    return f;
}

void eq_make_plan(const eq_config_t *cfg, uint32_t rate, eq_plan_t *plan)
{
    eq_coef_t c[EQ_MAX_BANDS];
    int n = 0;
    double at[EQ_MAX_BANDS];
    memset(plan, 0, sizeof *plan);
    plan->preamp = 1 << 30;
    if (!cfg->on) return;
    for (int i = 0; i < cfg->bands && i < EQ_MAX_BANDS; i++) {
        if (eq_design(&cfg->band[i], rate, &c[n])) {
            plan->band[i] = to_fixed(&c[n]);
            at[n++] = cfg->band[i].freq;
        }
    }
    double db = cfg->preamp;
    if (cfg->auto_preamp) {   // highest point of the combined curve
        enum { POINTS = 160 };
        double max = 1, f = 10, step = pow(0.49 * rate / 10, 1.0 / (POINTS - 1));
        for (int i = 0; i < POINTS + n; i++, f *= step) {
            double m = 1, p = half_sin2(2 * PI * (i < POINTS ? f : at[i - POINTS]) / rate);
            for (int k = 0; k < n; k++) m *= coef_mag2(&c[k], p);
            if (m > max) max = m;
        }
        db = max > 1.0001 ? -10 * log10(max) - 0.05 : 0;
    }
    if (db > 0) db = 0;
    plan->preamp_db = (float)db;
    plan->preamp = (int32_t)llround(ldexp(pow(10, db / 20), 30));
}

// ---- processing -----------------------------------------------------------

// The same filter with its zeros on its poles: passes the signal through unchanged.
static eq_fix_t neutral(eq_fix_t f)
{
    f.c[0] = 1 << f.shift;
    f.c[1] = -f.c[3];
    f.c[2] = -f.c[4];
    return f;
}

static void rescale(eq_fix_t *f, int shift)
{
    for (int i = 0; i < 5; i++) f->c[i] >>= f->shift - shift;
    f->shift = shift;
}

static void clear_errors(eq_state_t *s, int band)
{
    for (int ch = 0; ch < 2; ch++) s->h[band][ch].e1 = s->h[band][ch].e2 = 0;
}

void eq_reset(eq_state_t *s, const eq_plan_t *plan)
{
    eq_plan_t p = *plan;   // may be s->plan
    memset(s, 0, sizeof *s);
    s->plan = p;
    memcpy(s->cur, p.band, sizeof s->cur);
    s->pre_cur = p.preamp;
}

// Bands ramp between their coefficient sets (any mix of two stable biquads is stable).
// Turning a band on or off only moves its zeros, so the poles never jump.
void eq_ramp_to(eq_state_t *s, const eq_plan_t *plan, int frames)
{
    for (int i = 0; i < EQ_MAX_BANDS; i++) {
        eq_fix_t from = s->cur[i], to = plan->band[i];
        if (!from.active && !to.active) continue;
        if (!from.active) from = neutral(to);
        if (!to.active) to = neutral(from);
        int shift = from.shift < to.shift ? from.shift : to.shift;
        rescale(&from, shift);
        rescale(&to, shift);
        if (s->cur[i].shift != shift) clear_errors(s, i);
        s->from[i] = s->cur[i] = from;
        s->to[i] = to;
    }
    s->pre_from = s->pre_cur;
    s->plan = *plan;
    s->ramp_pos = 0;
    s->ramp_len = frames;
}

static int32_t lerp(int32_t a, int32_t b, int pos, int len)
{
    return (int32_t)(a + ((int64_t)b - a) * pos / len);
}

static void ramp_step(eq_state_t *s, int frames)
{
    s->ramp_pos += frames;
    if (s->ramp_pos >= s->ramp_len) {
        for (int i = 0; i < EQ_MAX_BANDS; i++) {
            if (!s->plan.band[i].active) {   // neutral now; eq_run drops it once it has settled
                if (s->cur[i].active) s->cur[i] = s->to[i];
                continue;
            }
            if (s->cur[i].shift != s->plan.band[i].shift) clear_errors(s, i);
            s->cur[i] = s->plan.band[i];
        }
        s->pre_cur = s->plan.preamp;
        s->ramp_len = 0;
        return;
    }
    for (int i = 0; i < EQ_MAX_BANDS; i++) {
        if (!s->cur[i].active) continue;
        for (int k = 0; k < 5; k++) {
            s->cur[i].c[k] = lerp(s->from[i].c[k], s->to[i].c[k], s->ramp_pos, s->ramp_len);
        }
    }
    s->pre_cur = lerp(s->pre_from, s->plan.preamp, s->ramp_pos, s->ramp_len);
}

// What the inner loop works with
typedef struct {
    int32_t c[5], x1, x2, y1, y2;
    uint32_t e1, e2;                       // errors, < 2^27
    int32_t shift;
} eq_loop_t;

#define LOW 3
#define HI(a, b) ((int32_t)(((int64_t)(a) * (b)) >> 32))
#define LO(a, b) (((uint32_t)(a) * (uint32_t)(b)) >> LOW)

// The hot spot, up to 20 x 96000 samples a second, for chips with neither 64-bit sums nor a carry: the upper and the lower halves of
// the products are added apart. The lower ones without their last three bits, so that they fit into 32 bits together: what that
// leaves out is less than 2^-10 of the last bit. The ESP32-S3 has its own version in eq_biquad.S: change them together.
static void IRAM_ATTR loop_c(eq_loop_t *b, int32_t *x, int n)
{
    const int down = b->shift - LOW, up = 32 - b->shift;
    const uint32_t mask = (1u << b->shift) - 1, rest = (1u << down) - 1, half = 1u << (b->shift - 1);
    for (; n; n--, x += 2) {
        const int32_t in = *x;
        // 2^29 more here and 1 less in hi, the same: 2 e1 - e2 may be negative. Up to 2^28 + 6 x 2^29, which fits.
        const uint32_t lo = 2 * b->e1 - b->e2 + (1u << (32 - LOW)) + LO(b->c[0], in) + LO(b->c[1], b->x1) + LO(b->c[2], b->x2) +
                            LO(b->c[3], b->y1) + LO(b->c[4], b->y2);
        const int32_t hi = (int32_t)((uint32_t)HI(b->c[0], in) + HI(b->c[1], b->x1) + HI(b->c[2], b->x2) + HI(b->c[3], b->y1) +
                                     HI(b->c[4], b->y2) - 1 + (lo >> (32 - LOW)));
        int32_t out = (int32_t)(((uint32_t)hi << up) + (lo << LOW >> b->shift));
        if (__builtin_expect((uint32_t)hi + half > mask, 0)) out = hi < 0 ? INT32_MIN : INT32_MAX;
        b->e2 = b->e1;
        b->e1 = lo & rest;
        b->x2 = b->x1;
        b->x1 = in;
        b->y2 = b->y1;
        b->y1 = out;
        *x = out;
    }
}

#ifdef __XTENSA__
void eq_biquad_s3(eq_loop_t *b, int32_t *x, int pairs);
#endif

static void IRAM_ATTR biquad(eq_state_t *s, int band, int ch, int32_t *x, int n)
{
    const eq_fix_t *f = &s->cur[band];
    eq_loop_t b = {.x1 = s->h[band][ch].x1, .x2 = s->h[band][ch].x2, .y1 = s->h[band][ch].y1, .y2 = s->h[band][ch].y2,
                   .e1 = s->h[band][ch].e1, .e2 = s->h[band][ch].e2, .shift = f->shift};
    memcpy(b.c, f->c, sizeof(b.c));
    x += ch;
#ifdef __XTENSA__
    if (n > 1) eq_biquad_s3(&b, x, n / 2);
    x += 2 * (n & ~1);
    n &= 1;
#endif
    loop_c(&b, x, n);
    s->h[band][ch].x1 = b.x1;
    s->h[band][ch].x2 = b.x2;
    s->h[band][ch].y1 = b.y1;
    s->h[band][ch].y2 = b.y2;
    s->h[band][ch].e1 = b.e1;
    s->h[band][ch].e2 = b.e2;
}

// A band that is off tracks the signal, so it starts from the right history.
static void track(eq_state_t *s, int band, const int32_t *pcm, int frames, int shift)
{
    for (int ch = 0; ch < 2; ch++) {
        s->h[band][ch].x1 = s->h[band][ch].y1 = pcm[2 * (frames - 1) + ch] >> shift;
        s->h[band][ch].x2 = s->h[band][ch].y2 = pcm[2 * (frames - 2) + ch] >> shift;
        s->h[band][ch].e1 = s->h[band][ch].e2 = 0;
    }
}

// A neutral band still rings from before; it can go once its output equals its input.
// Two samples describe the whole state of a second-order filter.
static bool settled(const eq_state_t *s, int band)
{
    enum { TINY = 32 };   // -132 dBFS
    for (int ch = 0; ch < 2; ch++) {
        if (llabs((int64_t)s->h[band][ch].x1 - s->h[band][ch].y1) > TINY ||
            llabs((int64_t)s->h[band][ch].x2 - s->h[band][ch].y2) > TINY) return false;
    }
    return true;
}

#define RAMP_STEP 16   // frames between coefficient updates while ramping

int IRAM_ATTR eq_run(eq_state_t *s, int32_t *pcm, int frames)
{
    bool idle = s->ramp_len == 0 && s->pre_cur == 1 << 30;
    for (int i = 0; idle && i < EQ_MAX_BANDS; i++) idle = !s->cur[i].active;
    if (idle) {
        for (int i = 0; i < EQ_MAX_BANDS; i++) track(s, i, pcm, frames, EQ_HEADROOM_BITS);
        return 0;
    }
    while (frames > 0) {
        int n = frames;
        int32_t pre = s->pre_cur;
        if (s->ramp_len) {
            if (n >= 2 * RAMP_STEP) n = RAMP_STEP;   // never leaves a single frame over
            ramp_step(s, n);
        }
        int32_t dp = (s->pre_cur - pre) / n;
        for (int i = 0; i < n; i++, pre += dp) {
            const int sh = 30 + EQ_HEADROOM_BITS;
            pcm[2 * i] = (int32_t)(((int64_t)pcm[2 * i] * pre + (1LL << (sh - 1))) >> sh);
            pcm[2 * i + 1] = (int32_t)(((int64_t)pcm[2 * i + 1] * pre + (1LL << (sh - 1))) >> sh);
        }
        for (int i = 0; i < EQ_MAX_BANDS; i++) {
            if (s->cur[i].active) {
                biquad(s, i, 0, pcm, n);
                biquad(s, i, 1, pcm, n);
                if (!s->plan.band[i].active && !s->ramp_len && settled(s, i)) s->cur[i].active = 0;
            } else {
                track(s, i, pcm, n, 0);
            }
        }
        pcm += 2 * n;
        frames -= n;
    }
    return EQ_HEADROOM_BITS;
}
