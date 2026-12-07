#pragma once
// 28 bands from what is played (port of Spectrum.cs): 1024-point FFT about 30 times a second, bands from
// 40 Hz to 16 kHz on a log scale, levels 0..255 on a 60 dB scale, rising at once and falling slowly.
#include <stdint.h>

#define SPEC_BANDS 28

void spectrum_init(void);
void spectrum_feed(const float *mono, int n);   // audio task
void spectrum_decay(void);                      // silence: let the bars fall
void spectrum_get(uint8_t out[SPEC_BANDS]);
uint8_t spectrum_seq(void);
