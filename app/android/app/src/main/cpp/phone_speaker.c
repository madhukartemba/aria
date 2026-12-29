// The sound output for the firmware's sync.c on Android, in the place of audio.c.
//
// sync.c renders what is to be heard at a given time, and trims the DAC clock to stay with the
// leader. A phone's DAC clock cannot be trimmed, so the sound is resampled by that little, together
// with the change to the rate the phone plays at. AAudio tells when a frame is heard.

#define PORT_ITSELF
#include "port.h"

#include <aaudio/AAudio.h>
#include <dlfcn.h>
#ifdef __ANDROID__
#include <jni.h>
#endif
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <time.h>
#include "audio.h"
#include "name.h"
#include "output_delay.h"
#include "sync.h"

static const char *TAG = "output";

#define BUFFER_MS      30         // of the output: against hiccups of the phone
#define MOST_EARLY_US  160000     // sound comes 200 ms ahead, less what the Wi-Fi takes
#define JUMP_US        5000       // an output time further off than this is not noise...
#define JUMP_COUNT     20         // ...if there are so many in a row
#define SETTLE         10         // output times that agree, before the first sound
#define CLOSE_AFTER_S  3          // without sound

// ---- what sync.c needs from the system ------------------------------------------------------

static atomic_bool s_on;
static char s_id[13];

int64_t esp_timer_get_time(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000000LL + t.tv_nsec / 1000;
}

int output_delay_ms(void) { return 0; }   // Android tells when the sound is heard

const char *name_id(void)
{
    return s_id;
}

SemaphoreHandle_t xSemaphoreCreateMutex(void)
{
    pthread_mutex_t *m = malloc(sizeof(*m));
    if (m) pthread_mutex_init(m, NULL);
    return m;
}

typedef struct { void (*fn)(void *); void *arg; } task_t;

static void *task_main(void *arg)
{
    task_t t = *(task_t *)arg;
    free(arg);
    t.fn(t.arg);
    return NULL;
}

BaseType_t port_task(void (*fn)(void *), void *arg)
{
    task_t *t = malloc(sizeof(*t));
    pthread_t id;
    if (!t) return 0;
    *t = (task_t){fn, arg};
    if (pthread_create(&id, NULL, task_main, t) != 0) {
        free(t);
        return 0;
    }
    pthread_detach(id);
    return pdPASS;
}

ssize_t port_recvfrom(int fd, void *buf, size_t len, int flags, struct sockaddr *from, socklen_t *fromlen)
{
    ssize_t n = recvfrom(fd, buf, len, flags, from, fromlen);
    return atomic_load(&s_on) ? n : -1;
}

// ---- resampling ---------------------------------------------------------------------------------
//
// A windowed sinc, its phases interpolated. The cut-off follows the lower of the two rates.

#define TAPS    64
#define PHASES  256
#define BLOCK   240      // frames asked of sync.c at a time
static float s_fir[PHASES + 1][TAPS];
static double s_fir_cut;

static double bessel_i0(double x)
{
    double sum = 1, term = 1;
    for (int k = 1; k < 30; k++) {
        term *= (x / 2 / k) * (x / 2 / k);
        sum += term;
    }
    return sum;
}

static void fir_design(double cut)
{
    if (cut == s_fir_cut) return;
    s_fir_cut = cut;
    const double beta = 8;
    for (int p = 0; p <= PHASES; p++) {
        double sum = 0, h[TAPS];
        for (int i = 0; i < TAPS; i++) {
            double t = i - (TAPS / 2 - 1) - (double)p / PHASES;     // from the wanted time
            double w = 2 * t / TAPS;
            double s = fabs(t) < 1e-9 ? cut : sin(M_PI * cut * t) / (M_PI * t);
            h[i] = fabs(w) >= 1 ? 0 : s * bessel_i0(beta * sqrt(1 - w * w)) / bessel_i0(beta);
            sum += h[i];
        }
        for (int i = 0; i < TAPS; i++) s_fir[p][i] = (float)(h[i] / sum);
    }
}

// ---- the output ------------------------------------------------------------------------------------

static pthread_mutex_t s_mx = PTHREAD_MUTEX_INITIALIZER;    // the session; held while rendering
static pthread_cond_t s_wake = PTHREAD_COND_INITIALIZER;
static struct {
    uint32_t rate;
    bool (*render)(int32_t *out, size_t frames, int64_t heard_us);
} s_cfg;
static atomic_uint s_session;     // 0 = none
static atomic_bool s_broken;      // the stream has to be opened again
static atomic_int s_device;       // 0 = where Android plays music
static _Atomic double s_ppm;
static atomic_int s_shift_us, s_latency_us, s_xruns;

// Of the callback; set back when a stream is opened or a session begins.
static struct {
    float in[(TAPS + BLOCK) * 2];
    int have;                     // frames in `in`
    double pos;                   // the next output frame, in frames of `in`
    double at, us_per_frame;      // when the next output frame is heard; the DAC's real speed
    int good, off, unknown;
    int64_t shift;
} O;

static void output_reset(void)
{
    memset(O.in, 0, sizeof(O.in));
    O.have = TAPS;
    O.pos = TAPS / 2;
}

// Follows the times the output tells, which are some 0.1 ms off each time.
static bool output_time(AAudioStream *stream, int n, int rate)
{
    int64_t frame, ns, next = AAudioStream_getFramesWritten(stream);
    double nominal = 1e6 / rate;
    if (AAudioStream_getTimestamp(stream, CLOCK_MONOTONIC, &frame, &ns) != AAUDIO_OK) {
        // Some outputs never tell: then what is waiting in the buffer has to do.
        if (O.good == 0 && ++O.unknown > 200) {
            O.at = esp_timer_get_time() + (next - AAudioStream_getFramesRead(stream) + n) * nominal;
            O.good = SETTLE;
        }
        return O.good >= SETTLE;
    }
    double at = ns / 1e3 + (next - frame) * nominal, err = at - O.at;
    if (O.good == 0 || fabs(err) > JUMP_US) {
        if (O.good < SETTLE || ++O.off > JUMP_COUNT) {
            O.at = at;
            O.us_per_frame = nominal;
            O.good = 1;
            O.off = 0;
        }
    } else {
        double gain = O.good < SETTLE ? 0.3 : 0.02;
        O.at += gain * err;
        if (O.good >= SETTLE) {
            double u = O.us_per_frame + 1e-4 * err / n, most = nominal * 3e-4;
            O.us_per_frame = fmin(fmax(u, nominal - most), nominal + most);
        }
        O.good++;
        O.off = 0;
    }
    if (O.good > 1 << 30) O.good = SETTLE;
    return O.good >= SETTLE;
}

static aaudio_data_callback_result_t on_data(AAudioStream *stream, void *user, void *data, int32_t n)
{
    float *out = data;
    int rate = AAudioStream_getSampleRate(stream);
    memset(out, 0, n * 2 * sizeof(float));
    bool ready = output_time(stream, n, rate);

    pthread_mutex_lock(&s_mx);
    if (ready && atomic_load(&s_session) && s_cfg.render) {
        // Bluetooth is so late that the sound for that time is not here yet. Better late than silent.
        int64_t early = (int64_t)O.at - esp_timer_get_time(), left = early - O.shift;
        if (left > MOST_EARLY_US + 30000 || (O.shift && left < MOST_EARLY_US - 60000)) {
            O.shift = early > MOST_EARLY_US ? early - MOST_EARLY_US : 0;
        }
        atomic_store(&s_latency_us, (int)early);
        atomic_store(&s_shift_us, (int)O.shift);
        for (int i = 0; i < n; i++) {
            double in_rate = s_cfg.rate * (1 + atomic_load(&s_ppm) * 1e-6);
            int k = (int)O.pos;
            if (k + TAPS / 2 >= O.have) {
                int drop = k - TAPS / 2 + 1;
                memmove(O.in, O.in + 2 * drop, (O.have - drop) * 2 * sizeof(float));
                O.have -= drop;
                O.pos -= drop;
                k -= drop;
                int32_t pcm[BLOCK * 2];
                double heard = O.at + i * O.us_per_frame + (O.have - O.pos) * 1e6 / in_rate - O.shift;
                if (!s_cfg.render(pcm, BLOCK, llround(heard))) memset(pcm, 0, sizeof(pcm));
                for (int j = 0; j < BLOCK * 2; j++) O.in[2 * O.have + j] = pcm[j] / 2147483648.0f;
                O.have += BLOCK;
            }
            double x = (O.pos - k) * PHASES;
            int p = (int)x;
            float f = (float)(x - p), l = 0, r = 0;
            const float *h0 = s_fir[p], *h1 = s_fir[p + 1], *in = O.in + 2 * (k - TAPS / 2 + 1);
            for (int t = 0; t < TAPS; t++) {
                float h = h0[t] + f * (h1[t] - h0[t]);
                l += h * in[2 * t];
                r += h * in[2 * t + 1];
            }
            out[2 * i] = l;
            out[2 * i + 1] = r;
            O.pos += in_rate * O.us_per_frame * 1e-6;
        }
    }
    pthread_mutex_unlock(&s_mx);
    O.at += n * O.us_per_frame;
    return AAUDIO_CALLBACK_RESULT_CONTINUE;
}

static void on_error(AAudioStream *stream, void *user, aaudio_result_t error)
{
    ESP_LOGI(TAG, "output: %s", AAudio_convertResultToText(error));
    atomic_store(&s_broken, true);
    pthread_cond_signal(&s_wake);
}

static AAudioStream *output_open(void)
{
    AAudioStreamBuilder *b;
    AAudioStream *s = NULL;
    if (AAudio_createStreamBuilder(&b) != AAUDIO_OK) return NULL;
    AAudioStreamBuilder_setDeviceId(b, atomic_load(&s_device));
    AAudioStreamBuilder_setFormat(b, AAUDIO_FORMAT_PCM_FLOAT);
    AAudioStreamBuilder_setChannelCount(b, 2);
    AAudioStreamBuilder_setPerformanceMode(b, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
    AAudioStreamBuilder_setDataCallback(b, on_data, NULL);
    AAudioStreamBuilder_setErrorCallback(b, on_error, NULL);
    // Not to be captured (Android 10): PhoneSoundService would send it back to the speakers.
    void (*capture)(AAudioStreamBuilder *, int32_t) = dlsym(RTLD_DEFAULT, "AAudioStreamBuilder_setAllowedCapturePolicy");
    if (capture) capture(b, 3);   // AAUDIO_ALLOW_CAPTURE_BY_NONE
    aaudio_result_t r = AAudioStreamBuilder_openStream(b, &s);
    AAudioStreamBuilder_delete(b);
    if (r != AAUDIO_OK) {
        ESP_LOGW(TAG, "cannot open the output: %s", AAudio_convertResultToText(r));
        return NULL;
    }
    int rate = AAudioStream_getSampleRate(s), burst = AAudioStream_getFramesPerBurst(s);
    int want = rate * BUFFER_MS / 1000;
    AAudioStream_setBufferSizeInFrames(s, want < 2 * burst ? 2 * burst : want);
    pthread_mutex_lock(&s_mx);
    memset(&O, 0, sizeof(O));
    O.us_per_frame = 1e6 / rate;
    output_reset();
    fir_design(0.95 * fmin(1, (double)rate / (s_cfg.rate ? s_cfg.rate : rate)));
    pthread_mutex_unlock(&s_mx);
    ESP_LOGI(TAG, "output: %d Hz, burst %d, buffer %d, device %d", rate, burst,
             AAudioStream_getBufferSizeInFrames(s), AAudioStream_getDeviceId(s));
    if (AAudioStream_requestStart(s) != AAUDIO_OK) {
        AAudioStream_close(s);
        return NULL;
    }
    return s;
}

// Opens and closes the output: neither may be done in its callbacks.
static void output_task(void *arg)
{
    AAudioStream *stream = NULL;
    int quiet = 0;
    for (;;) {
        bool want = atomic_load(&s_on) && atomic_load(&s_session);
        quiet = want ? 0 : quiet + 1;
        if (stream && (atomic_exchange(&s_broken, false) || quiet > CLOSE_AFTER_S || !atomic_load(&s_on))) {
            AAudioStream_requestStop(stream);
            AAudioStream_close(stream);
            stream = NULL;
        }
        if (want && !stream) {
            atomic_store(&s_broken, false);
            stream = output_open();
        }
        if (stream) atomic_store(&s_xruns, AAudioStream_getXRunCount(stream));
        struct timespec until;
        clock_gettime(CLOCK_REALTIME, &until);
        until.tv_sec++;
        pthread_mutex_lock(&s_mx);
        bool on = atomic_load(&s_on);
        if (want == (on && atomic_load(&s_session))) {      // else there is news already
            if (on || stream) pthread_cond_timedwait(&s_wake, &s_mx, &until);
            else pthread_cond_wait(&s_wake, &s_mx);
        }
        pthread_mutex_unlock(&s_mx);
    }
}

// ---- audio.h, as far as sync.c uses it ------------------------------------------------------------

uint32_t audio_stream_begin(const audio_stream_cfg_t *cfg)
{
    static uint32_t last;
    pthread_mutex_lock(&s_mx);
    // The filter fits one rate. Another one needs a new stream, as at the start.
    if (s_cfg.rate != cfg->sample_rate) atomic_store(&s_broken, true);
    s_cfg.rate = cfg->sample_rate;
    s_cfg.render = cfg->render;
    atomic_store(&s_ppm, 0);
    output_reset();
    atomic_store(&s_session, ++last ? last : ++last);
    pthread_cond_signal(&s_wake);
    pthread_mutex_unlock(&s_mx);
    return last;
}

bool audio_stream_active(uint32_t id)
{
    return id && atomic_load(&s_on) && atomic_load(&s_session) == id;
}

bool audio_stream_may_resume(uint32_t id)
{
    return atomic_load(&s_on);
}

void audio_stream_stop(uint32_t id)
{
    pthread_mutex_lock(&s_mx);
    if (atomic_load(&s_session) == id) atomic_store(&s_session, 0);
    pthread_mutex_unlock(&s_mx);
}

void audio_trim_rate(uint32_t id, double ppm)
{
    atomic_store(&s_ppm, ppm);
}

// The phone has its own volume, which is not the group's
int audio_get_volume(void) { return -1; }
void audio_set_volume(int volume, bool persist) {}
int audio_get_volume_limit(void) { return 100; }
bool audio_get_mute(void) { return false; }
void audio_set_mute(bool mute) {}

void group_take(const void *packet, uint32_t old_leader) {}   // a phone never leads

void audio_get_stats(audio_stats_t *out)
{
    memset(out, 0, sizeof(*out));
    out->source = "";
}

#ifdef __ANDROID__     // else it is phone_speaker_test.py
// ---- for PhoneSpeakerService.kt ------------------------------------------------------------------

#define NATIVE(type, name) JNIEXPORT type JNICALL Java_org_ariaspeaker_aria_PhoneSpeakerService_##name

NATIVE(jboolean, nativeStart)(JNIEnv *env, jobject self, jstring id, jint device)
{
    static bool running;
    const char *text = (*env)->GetStringUTFChars(env, id, NULL);
    snprintf(s_id, sizeof(s_id), "%s", text);
    (*env)->ReleaseStringUTFChars(env, id, text);
    atomic_store(&s_device, device);
    if (!running) running = sync_start() == ESP_OK && port_task(output_task, NULL) == pdPASS;
    atomic_store(&s_on, running);
    return running;
}

NATIVE(void, nativeStop)(JNIEnv *env, jobject self)
{
    pthread_mutex_lock(&s_mx);
    atomic_store(&s_on, false);
    atomic_store(&s_session, 0);
    pthread_cond_signal(&s_wake);
    pthread_mutex_unlock(&s_mx);
}

NATIVE(void, nativeDevice)(JNIEnv *env, jobject self, jint device)
{
    if (atomic_exchange(&s_device, device) == device) return;
    pthread_mutex_lock(&s_mx);
    atomic_store(&s_broken, true);
    pthread_cond_signal(&s_wake);
    pthread_mutex_unlock(&s_mx);
}

NATIVE(jstring, nativeStats)(JNIEnv *env, jobject self)
{
    sync_stats_t st;
    sync_get_stats(&st);
    char text[400];
    snprintf(text, sizeof(text),
             "{\"leader\":\"%s\",\"playing\":%s,\"error_us\":%d,\"peak_us\":%d,\"ppm\":%.1f,\"received\":%u,"
             "\"recovered\":%u,\"lost\":%u,\"late\":%u,\"resyncs\":%u,\"buffered_ms\":%u,\"latency_us\":%d,"
             "\"behind_us\":%d,\"xruns\":%d}",
             st.leader, st.playing ? "true" : "false", (int)st.error_us, (int)st.peak_us, st.ppm, st.received,
             st.recovered, st.lost, st.late, st.resyncs, st.buffered_ms, atomic_load(&s_latency_us),
             atomic_load(&s_shift_us), atomic_load(&s_xruns));
    return (*env)->NewStringUTF(env, text);
}
#endif
