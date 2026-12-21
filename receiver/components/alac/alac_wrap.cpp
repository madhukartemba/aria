#include "alac_wrap.h"

#include <new>
#include "ALACBitUtilities.h"
#include "ALACDecoder.h"

struct alac_wrap {
    ALACDecoder dec;
    uint32_t channels;
};

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v;
}

extern "C" alac_wrap_t *alac_wrap_new(const uint32_t f[11])
{
    // ALACSpecificConfig, big-endian, 24 bytes
    uint8_t cookie[24];
    put32(cookie + 0, f[0]);              // frameLength
    cookie[4] = (uint8_t)f[1];            // compatibleVersion
    cookie[5] = (uint8_t)f[2];            // bitDepth
    cookie[6] = (uint8_t)f[3];            // pb
    cookie[7] = (uint8_t)f[4];            // mb
    cookie[8] = (uint8_t)f[5];            // kb
    cookie[9] = (uint8_t)f[6];            // numChannels
    cookie[10] = (uint8_t)(f[7] >> 8);    // maxRun
    cookie[11] = (uint8_t)f[7];
    put32(cookie + 12, f[8]);             // maxFrameBytes
    put32(cookie + 16, f[9]);             // avgBitRate
    put32(cookie + 20, f[10]);            // sampleRate

    alac_wrap_t *d = new (std::nothrow) alac_wrap;
    if (!d) {
        return nullptr;
    }
    if (d->dec.Init(cookie, sizeof(cookie)) != 0) {
        delete d;
        return nullptr;
    }
    d->channels = f[6];
    return d;
}

extern "C" void alac_wrap_free(alac_wrap_t *d)
{
    delete d;
}

extern "C" uint32_t alac_wrap_decode(alac_wrap_t *d, uint8_t *in, uint32_t in_len, int16_t *out, uint32_t max_frames)
{
    BitBuffer bits;
    BitBufferInit(&bits, in, in_len);
    uint32_t frames = 0;
    uint32_t n = d->dec.mConfig.frameLength;
    if (n > max_frames) {
        n = max_frames;
    }
    if (d->dec.Decode(&bits, (uint8_t *)out, n, d->channels, &frames) != 0) {
        return 0;
    }
    return frames;
}
