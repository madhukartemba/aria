// See mac_out.h. Always the built-in output, never the default one: that may be an Aria over
// AirPlay, which would then play itself.

#include "mac_out.h"
#include <AudioToolbox/AudioToolbox.h>
#include <CoreAudio/CoreAudio.h>
#include <mach/mach_time.h>
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

enum { BLOCKS = 256, BLOCK = 240 };
typedef struct { double at, end, rate; int frames; float pcm[BLOCK * 2]; } block_t;
static block_t s_block[BLOCKS];
static atomic_uint s_written;
static double (*s_now)(void);
static double s_latency_us, s_rate, s_host_us;   // s_host_us: length of a host clock tick
static atomic_uint s_buffers, s_short;

static bool get(AudioObjectID o, AudioObjectPropertySelector sel, AudioObjectPropertyScope scope, void *out, UInt32 size)
{
    AudioObjectPropertyAddress a = {sel, scope, kAudioObjectPropertyElementMain};
    return AudioObjectGetPropertyData(o, &a, 0, NULL, &size, out) == noErr;
}

static AudioObjectID built_in(void)
{
    AudioObjectID all[64];
    AudioObjectPropertyAddress a = {kAudioHardwarePropertyDevices, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
    UInt32 size = sizeof(all);
    if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &a, 0, NULL, &size, all) != noErr) return 0;
    for (UInt32 i = 0; i < size / sizeof(all[0]); i++) {
        UInt32 transport = 0, streams = 0;
        AudioObjectPropertyAddress s = {kAudioDevicePropertyStreams, kAudioObjectPropertyScopeOutput, kAudioObjectPropertyElementMain};
        get(all[i], kAudioDevicePropertyTransportType, kAudioObjectPropertyScopeGlobal, &transport, sizeof(transport));
        if (transport == kAudioDeviceTransportTypeBuiltIn && AudioObjectGetPropertyDataSize(all[i], &s, 0, NULL, &streams) == noErr && streams)
            return all[i];
    }
    return 0;
}

// Frame `i` of block `n`, which may lie in the block before or after it.
static const float *frame(unsigned n, int i)
{
    static const float none[2];
    const block_t *b = &s_block[n % BLOCKS];
    if (i >= 0 && i < b->frames) return &b->pcm[2 * i];
    const block_t *o = &s_block[(n + (i < 0 ? -1 : 1)) % BLOCKS];
    if (i < 0) return fabs(o->end - b->at) < 1 ? &o->pcm[2 * (o->frames + i)] : none;
    return n + 1 != atomic_load(&s_written) && fabs(b->end - o->at) < 1 ? &o->pcm[2 * (i - b->frames)] : none;
}

static OSStatus render(void *ctx, AudioUnitRenderActionFlags *flags, const AudioTimeStamp *ts, UInt32 bus, UInt32 n, AudioBufferList *io)
{
    static double start;          // when the first frame of this buffer is heard, smoothed
    static UInt32 last_n;
    static unsigned at;           // block being played
    float *out = io->mBuffers[0].mData;
    double heard = s_now() + ((double)ts->mHostTime - (double)mach_absolute_time()) * s_host_us + s_latency_us;
    double next = start + last_n * 1e6 / s_rate;
    start = fabs(heard - next) < 3000 ? next + (heard - next) * 0.02 : heard;
    last_n = n;

    unsigned end = atomic_load(&s_written);
    if (end - at > BLOCKS / 2) at = end > BLOCKS / 2 ? end - BLOCKS / 2 : 0;
    bool missing = false;
    for (UInt32 i = 0; i < n; i++) {
        double t = start + i * 1e6 / s_rate;
        while (at != end && s_block[at % BLOCKS].end <= t) at++;
        const block_t *b = &s_block[at % BLOCKS];
        if (at == end || t < b->at) {
            out[2 * i] = out[2 * i + 1] = 0;
            missing |= at == end && end && t - s_block[(end - 1) % BLOCKS].end < 5000;
            continue;
        }
        double pos = (t - b->at) * b->rate / 1e6;   // between two frames: a cubic through four
        int k = (int)pos;
        float x = (float)(pos - k);
        const float *p0 = frame(at, k - 1), *p1 = frame(at, k), *p2 = frame(at, k + 1), *p3 = frame(at, k + 2);
        for (int c = 0; c < 2; c++) {
            float m1 = (p2[c] - p0[c]) / 2, m2 = (p3[c] - p1[c]) / 2, d = p1[c] - p2[c];
            out[2 * i + c] = ((2 * d + m1 + m2) * x - 3 * d - 2 * m1 - m2) * x * x + m1 * x + p1[c];
        }
    }
    atomic_fetch_add(&s_buffers, 1);
    if (missing) atomic_fetch_add(&s_short, 1);
    return noErr;
}

void mac_out_play(const int32_t *pcm, int frames, double at_us, double rate)
{
    unsigned n = atomic_load(&s_written);
    block_t *b = &s_block[n % BLOCKS];
    for (int i = 0; i < frames * 2; i++) b->pcm[i] = pcm[i] / 2147483648.0f;
    b->at = at_us;
    b->end = at_us + frames * 1e6 / rate;
    b->rate = rate;
    b->frames = frames;
    atomic_store(&s_written, n + 1);
}

void mac_out_stats(uint32_t *buffers, uint32_t *short_of)
{
    *buffers = atomic_load(&s_buffers);
    *short_of = atomic_load(&s_short);
}

double mac_out_start(double (*now_us)(void))
{
    s_now = now_us;
    mach_timebase_info_data_t tb;
    mach_timebase_info(&tb);
    s_host_us = (double)tb.numer / tb.denom / 1000;

    AudioObjectID dev = built_in(), stream = 0;
    UInt32 device_latency = 0, stream_latency = 0, safety = 0, buffer = 512;
    if (!dev || !get(dev, kAudioDevicePropertyNominalSampleRate, kAudioObjectPropertyScopeGlobal, &s_rate, sizeof(s_rate))) return -1;
    get(dev, kAudioDevicePropertyLatency, kAudioObjectPropertyScopeOutput, &device_latency, sizeof(UInt32));
    get(dev, kAudioDevicePropertySafetyOffset, kAudioObjectPropertyScopeOutput, &safety, sizeof(UInt32));
    get(dev, kAudioDevicePropertyBufferFrameSize, kAudioObjectPropertyScopeOutput, &buffer, sizeof(UInt32));
    if (get(dev, kAudioDevicePropertyStreams, kAudioObjectPropertyScopeOutput, &stream, sizeof(stream)))
        get(stream, kAudioStreamPropertyLatency, kAudioObjectPropertyScopeGlobal, &stream_latency, sizeof(UInt32));
    s_latency_us = (device_latency + stream_latency) * 1e6 / s_rate - SIM_TRIM_US;

    AudioComponentDescription d = {kAudioUnitType_Output, kAudioUnitSubType_HALOutput, kAudioUnitManufacturer_Apple, 0, 0};
    AudioUnit u;
    AudioStreamBasicDescription f = {s_rate, kAudioFormatLinearPCM, kAudioFormatFlagsNativeFloatPacked, 8, 1, 8, 2, 32, 0};
    AURenderCallbackStruct cb = {render, NULL};
    if (AudioComponentInstanceNew(AudioComponentFindNext(NULL, &d), &u) ||
        AudioUnitSetProperty(u, kAudioOutputUnitProperty_CurrentDevice, kAudioUnitScope_Global, 0, &dev, sizeof(dev)) ||
        AudioUnitSetProperty(u, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, 0, &f, sizeof(f)) ||
        AudioUnitSetProperty(u, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, 0, &cb, sizeof(cb)) ||
        AudioUnitInitialize(u) || AudioOutputUnitStart(u)) return -1;
    double early = s_latency_us + (safety + 2 * buffer) * 1e6 / s_rate + 8000;
    fprintf(stderr, "speakers: %.0f Hz, buffer %u, latency %u + %u, safety %u frames; %.1f ms early\n",
            s_rate, buffer, device_latency, stream_latency, safety, early / 1000);
    return fmax(early, 0);
}
