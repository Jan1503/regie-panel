#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include "esp_err.h"

#define AUDIO_RATE 48000

typedef struct {
    int cushion_ms;          // current jitter cushion
    int target_ms;           // cushion + I2S DMA: the delay the player aims for ("lat" in /status)
    int queued_frames;
    bool live;               // a packet within 250 ms
    uint32_t packets, underruns, overruns, jumps;
    int max_gap_ms;          // longest gap between packets in the last 5 s
    int64_t last_packet_us;
} audio_stats_t;

esp_err_t audio_init(void);
void audio_submit(const uint8_t *datagram, size_t len);   // one PTON datagram (header + PCM)
// Queues a sine tone with short fades; plays only while no stream is live. Returns at once.
void audio_play(float hz, int ms);
// An alarm tone (doorbell, smoke; hz <= 1: a pause): at full volume whatever the slider and mute say. Music or
// radio pause while it plays, and the panel's own volume is back right after. audio_volume() does not change.
void audio_alarm(float hz, int ms);
void audio_alarm_stop(void);   // drops the alarm tones still waiting
void audio_set_volume(int percent, bool muted);
int audio_volume(void);
bool audio_muted(void);
void audio_stats(audio_stats_t *out);

// The panel's own radio: 48 kHz stereo frames. Blocks while the 1.5 s ring is full. Returns the frames taken,
// -2 when a PTON stream is live (verpixeld has the speaker), -1 before audio_init. abort: stop waiting.
int audio_local_write(const int16_t *stereo, int frames, volatile bool *abort);
void audio_local_flush(void);
// While claimed, verpixeld's sound (PTON) is dropped: the panel's radio keeps the speaker even though verpixeld
// sends something all the time (a camera's sound, say). The radio claims it and lets go when it stops.
void audio_local_claim(bool on);
int audio_local_ms(void);   // what the ring holds
