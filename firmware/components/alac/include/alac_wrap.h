#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct alac_wrap alac_wrap_t;

// fmtp: the 11 numbers from SDP "a=fmtp:96 352 0 16 40 10 14 2 255 0 0 44100"
alac_wrap_t *alac_wrap_new(const uint32_t fmtp[11]);
void alac_wrap_free(alac_wrap_t *d);
// Decodes one ALAC frame into interleaved native-endian s16 samples.
// Returns the number of frames written (0 on error).
uint32_t alac_wrap_decode(alac_wrap_t *d, uint8_t *in, uint32_t in_len, int16_t *out, uint32_t max_frames);

#ifdef __cplusplus
}
#endif
