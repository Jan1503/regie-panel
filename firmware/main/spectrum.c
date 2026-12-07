#include <math.h>
#include <string.h>
#include "spectrum.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"

#define N    1024
#define RATE 48000
#define HOP  (RATE / 30)

static float *s_ring, *s_win, *s_re, *s_im;
static int s_pos, s_since;
static int s_lo[SPEC_BANDS], s_hi[SPEC_BANDS];
static float s_level[SPEC_BANDS];
static uint8_t s_out[SPEC_BANDS];
static volatile uint8_t s_seq;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static float s_cos[N / 2], s_sin[N / 2];

void spectrum_init(void)
{
    s_ring = heap_caps_calloc(N, sizeof(float), MALLOC_CAP_INTERNAL);
    s_win = heap_caps_calloc(N, sizeof(float), MALLOC_CAP_INTERNAL);
    s_re = heap_caps_calloc(N, sizeof(float), MALLOC_CAP_INTERNAL);
    s_im = heap_caps_calloc(N, sizeof(float), MALLOC_CAP_INTERNAL);
    for (int i = 0; i < N; i++) s_win[i] = 0.5f - 0.5f * cosf(2 * (float)M_PI * i / (N - 1));
    for (int i = 0; i < N / 2; i++) {
        s_cos[i] = cosf(-2 * (float)M_PI * i / N);
        s_sin[i] = sinf(-2 * (float)M_PI * i / N);
    }
    const double lo = 40, hi = 16000;
    for (int b = 0; b < SPEC_BANDS; b++) {
        double f0 = lo * pow(hi / lo, b / (double)SPEC_BANDS);
        double f1 = lo * pow(hi / lo, (b + 1) / (double)SPEC_BANDS);
        int k0 = (int)floor(f0 * N / RATE);
        if (k0 < 1) k0 = 1;
        int k1 = (int)ceil(f1 * N / RATE) - 1;
        if (k1 < k0) k1 = k0;
        if (k1 > N / 2 - 1) k1 = N / 2 - 1;
        s_lo[b] = k0;
        s_hi[b] = k1;
    }
}

static void fft(float *re, float *im)
{
    for (int i = 1, j = 0; i < N; i++) {
        int bit = N >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) {
            float t = re[i]; re[i] = re[j]; re[j] = t;
            t = im[i]; im[i] = im[j]; im[j] = t;
        }
    }
    for (int len = 2; len <= N; len <<= 1) {
        int step = N / len;
        for (int i = 0; i < N; i += len)
            for (int k = 0; k < len / 2; k++) {
                float cr = s_cos[k * step], ci = s_sin[k * step];
                float *a_re = &re[i + k], *a_im = &im[i + k];
                float *b_re = &re[i + k + len / 2], *b_im = &im[i + k + len / 2];
                float vr = *b_re * cr - *b_im * ci, vi = *b_re * ci + *b_im * cr;
                *b_re = *a_re - vr;
                *b_im = *a_im - vi;
                *a_re += vr;
                *a_im += vi;
            }
    }
}

static void compute(void)
{
    for (int i = 0; i < N; i++) {
        s_re[i] = s_ring[(s_pos + i) % N] * s_win[i];
        s_im[i] = 0;
    }
    fft(s_re, s_im);
    portENTER_CRITICAL(&s_mux);
    for (int b = 0; b < SPEC_BANDS; b++) {
        float peak = 0;
        for (int k = s_lo[b]; k <= s_hi[b]; k++) {
            float p = s_re[k] * s_re[k] + s_im[k] * s_im[k];
            if (p > peak) peak = p;
        }
        float db = 10 * log10f(peak / (N * N / 16.0f) + 1e-12f);
        db += 3.0f * b / SPEC_BANDS * 2;    // higher bands carry less energy in music
        float v = (db + 60.0f) / 60.0f * 255.0f;
        v = v < 0 ? 0 : v > 255 ? 255 : v;
        s_level[b] = v > s_level[b] ? v : s_level[b] * 0.85f + v * 0.15f;
        s_out[b] = (uint8_t)s_level[b];
    }
    s_seq++;
    portEXIT_CRITICAL(&s_mux);
}

void spectrum_feed(const float *mono, int n)
{
    if (!s_ring) return;
    for (int i = 0; i < n; i++) {
        s_ring[s_pos] = mono[i];
        s_pos = (s_pos + 1) % N;
        if (++s_since < HOP) continue;
        s_since = 0;
        compute();
    }
}

void spectrum_decay(void)
{
    portENTER_CRITICAL(&s_mux);
    for (int b = 0; b < SPEC_BANDS; b++) {
        s_level[b] *= 0.8f;
        s_out[b] = (uint8_t)s_level[b];
    }
    s_seq++;
    portEXIT_CRITICAL(&s_mux);
}

void spectrum_get(uint8_t out[SPEC_BANDS])
{
    portENTER_CRITICAL(&s_mux);
    memcpy(out, s_out, SPEC_BANDS);
    portEXIT_CRITICAL(&s_mux);
}

uint8_t spectrum_seq(void) { return s_seq; }
