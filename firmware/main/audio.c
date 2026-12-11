// ES8311 (I2S slave, MCLK = 256 fs from the P4) + speaker amplifier on GPIO53, and the PixTone player.
//
// The player is a port of AudioPlayer.cs (reTerminal): PTON packets (7.5 ms, 48 kHz stereo s16le) go into a
// FIFO; one task writes them to I2S, whose DMA paces it. Start (and restart after an underrun) waits for a
// cushion of network jitter; every underrun adds 30 ms up to 300, a quiet minute takes 10 off. Host and I2S
// clocks drift, so FIFO + DMA is held near the target by dropping or repeating one frame per packet when it is
// more than 15 ms off; far too late (a burst after a stall) the packet is skipped. The ES8311 drives one
// speaker: L and R are mixed. Test tones play while no stream is live; alarm tones (audio_alarm) go before
// everything and at full volume.
#include <math.h>
#include <string.h>
#include "audio.h"
#include "board.h"
#include "spectrum.h"
#include "esp_log.h"
#include "esp_check.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "driver/i2s_std.h"
#include "esp_codec_dev.h"
#include "esp_codec_dev_defaults.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#define FRAMES       360                     // per PTON packet
#define HEADER       16
#define SLOTS        80                      // 600 ms
#define DMA_DESC     4
#define DMA_FRAMES   384                     // 8 ms, a multiple the I2S driver keeps
#define DMA_MS       (DMA_DESC * DMA_FRAMES * 1000 / AUDIO_RATE)   // 32 ms in the I2S DMA
#define MIN_CUSHION  40
#define MAX_CUSHION  300
#define START_CUSHION 60                     // Wi-Fi: a little more than the reTerminal's cable minimum
#define LOW_MS       8                       // below this much left in the DMA an empty FIFO is an underrun
#define SILENCE_MS   8000

static const char *TAG = "audio";
static esp_codec_dev_handle_t s_spk;
static i2s_chan_handle_t s_tx;
static QueueHandle_t s_q, s_alarm_q;
static SemaphoreHandle_t s_vol_mx;
static bool s_boost;                         // an alarm tone plays: the codec is at 100 %, s_vol waits
static int s_vol = 70;
static bool s_muted;

typedef struct { float hz; int ms; } note_t;

// FIFO of packets
typedef struct { int frames; int16_t pcm[(FRAMES + 1) * 2]; } slot_t;
static slot_t *s_slots;
static int s_head, s_count;
static SemaphoreHandle_t s_mx, s_wake;
static uint32_t s_next_index;
static bool s_have_index;

static audio_stats_t s_st = { .cushion_ms = START_CUSHION };

// The panel's own radio (lradio.c): 48 kHz stereo frames in a ring the player takes from while no PTON
// stream is live. The writer blocks while the ring is full, so the decoder runs at the pace of the I2S DMA.
#define LOCAL_FRAMES   (AUDIO_RATE * 3 / 2)          // 1.5 s
#define LOCAL_PREFILL  (AUDIO_RATE * 3 / 10)         // start with 300 ms
static int16_t *s_local;
static volatile uint32_t s_lw, s_lr;                 // frame counters (wrap)
static volatile bool s_local_run;
static SemaphoreHandle_t s_local_space;
static int64_t s_last_underrun, s_last_shrink, s_gap_window;
static int s_gap_max;

static int queued_frames_locked(void)
{
    int n = 0;
    for (int i = 0; i < s_count; i++) n += s_slots[(s_head + i) % SLOTS].frames;
    return n;
}

static volatile bool s_claim;
void audio_local_claim(bool on)
{
    if (on == s_claim) return;
    s_claim = on;
    if (on && s_mx) {   // what verpixeld sent before is not played out over the radio's start
        xSemaphoreTake(s_mx, portMAX_DELAY);
        s_count = 0;
        s_have_index = false;
        xSemaphoreGive(s_mx);
    }
}

void audio_submit(const uint8_t *d, size_t len)
{
    if (len < HEADER + 4 || !s_slots || s_claim) return;
    uint32_t index = d[8] | d[9] << 8 | d[10] << 16 | (uint32_t)d[11] << 24;
    uint16_t flags = d[12] | d[13] << 8;
    int frames = (int)(len - HEADER) / 4;
    if (frames > FRAMES) frames = FRAMES;
    int64_t now = esp_timer_get_time();
    xSemaphoreTake(s_mx, portMAX_DELAY);
    // A discontinuity (new stream, seek) or a jump in the sample index: start fresh.
    if ((flags & 1) || !s_have_index || index != s_next_index) {
        s_st.jumps++;
        if ((flags & 1) || index < s_next_index || index - s_next_index > AUDIO_RATE / 2) {
            s_count = 0;
        }
    }
    s_next_index = index + frames;
    s_have_index = true;
    if (s_count == SLOTS) {   // more than 600 ms queued: the writer is not draining, keep the newest
        s_head = (s_head + 1) % SLOTS;
        s_count--;
        s_st.overruns++;
    }
    slot_t *s = &s_slots[(s_head + s_count) % SLOTS];
    memcpy(s->pcm, d + HEADER, frames * 4);
    s->frames = frames;
    s_count++;
    s_st.packets++;
    if (s_st.last_packet_us) {
        int gap = (int)((now - s_st.last_packet_us) / 1000);
        if (gap < 5000 && gap > s_gap_max) s_gap_max = gap;
    }
    if (now - s_gap_window >= 5000000) {
        s_st.max_gap_ms = s_gap_max;
        s_gap_max = 0;
        s_gap_window = now;
    }
    s_st.last_packet_us = now;
    xSemaphoreGive(s_mx);
    xSemaphoreGive(s_wake);
}

static void grow_cushion(int64_t now)
{
    s_last_underrun = now;
    s_st.cushion_ms = s_st.cushion_ms + 30 > MAX_CUSHION ? MAX_CUSHION : s_st.cushion_ms + 30;
}

static void shrink_cushion(int64_t now)
{
    if (s_st.cushion_ms <= MIN_CUSHION || now - s_last_underrun < 60000000 || now - s_last_shrink < 60000000) return;
    s_last_shrink = now;
    s_st.cushion_ms = s_st.cushion_ms - 10 < MIN_CUSHION ? MIN_CUSHION : s_st.cushion_ms - 10;
}

static bool live(int64_t now) { return s_st.last_packet_us && now - s_st.last_packet_us < 250000; }

static void write_i2s(const int16_t *pcm, int frames)
{
    size_t done = 0;
    i2s_channel_write(s_tx, pcm, frames * 4, &done, portMAX_DELAY);
}

static void tone(float hz, int ms, float level)
{
    enum { CHUNK = 480 };
    static int16_t buf[CHUNK * 2];
    const int total = AUDIO_RATE * ms / 1000;
    const int fade = AUDIO_RATE / 200;
    float phase = 0, step = 2.0f * (float)M_PI * hz / AUDIO_RATE;
    for (int done = 0; done < total; done += CHUNK) {
        int n = total - done < CHUNK ? total - done : CHUNK;
        for (int i = 0; i < n; i++) {
            int k = done + i;
            float env = 1.0f;
            if (k < fade) env = (float)k / fade;
            else if (k > total - fade) env = (float)(total - k) / fade;
            int16_t s = hz <= 1 ? 0 : (int16_t)(sinf(phase) * level * env * 32767.0f);
            phase += step;
            if (phase > 2.0f * (float)M_PI) phase -= 2.0f * (float)M_PI;
            buf[2 * i] = buf[2 * i + 1] = s;
        }
        write_i2s(buf, n);
    }
}

static int local_count(void) { return (int)(s_lw - s_lr); }

int audio_local_write(const int16_t *stereo, int frames, volatile bool *abort)
{
    if (!s_local) return -1;
    int done = 0;
    while (done < frames) {
        if (abort && *abort) return done;
        if (!s_claim && live(esp_timer_get_time())) return -2;   // verpixeld's sound has the speaker
        int space = LOCAL_FRAMES - local_count();
        if (space <= 0) {
            xSemaphoreTake(s_local_space, pdMS_TO_TICKS(50));
            continue;
        }
        int n = frames - done < space ? frames - done : space;
        for (int i = 0; i < n; i++) {
            uint32_t k = (s_lw + i) % LOCAL_FRAMES;
            s_local[2 * k] = stereo[2 * (done + i)];
            s_local[2 * k + 1] = stereo[2 * (done + i) + 1];
        }
        s_lw += n;
        done += n;
        xSemaphoreGive(s_wake);
    }
    return done;
}

void audio_local_flush(void)
{
    s_lr = s_lw;
    s_local_run = false;
    if (s_local_space) xSemaphoreGive(s_local_space);
}

int audio_local_ms(void) { return local_count() * 1000 / AUDIO_RATE; }

// The codec's volume: the panel's own, or 100 % while an alarm tone plays.
static void apply_volume(void)
{
    if (!s_spk) return;
    // esp_codec_dev maps 0..100 onto the ES8311's dB scale, which already feels even across the slider.
    esp_codec_dev_set_out_vol(s_spk, s_boost ? 100 : s_vol);
    esp_codec_dev_set_out_mute(s_spk, !s_boost && (s_muted || s_vol == 0));
}

static void boost(bool on)
{
    xSemaphoreTake(s_vol_mx, portMAX_DELAY);
    s_boost = on;
    apply_volume();
    xSemaphoreGive(s_vol_mx);
}

static void player_task(void *arg)
{
    static int16_t work[(FRAMES + 1) * 2];
    static float mono[FRAMES + 1];
    bool playing = false;
    int64_t playing_since = 0, last_write = 0, last_decay = 0;
    for (;;) {
        note_t alarm;
        if (xQueueReceive(s_alarm_q, &alarm, 0)) {
            // Let the music in the DMA run out first: it must not be heard at 100 %.
            vTaskDelay(pdMS_TO_TICKS(DMA_MS + 10));
            boost(true);
            do tone(alarm.hz, alarm.ms, 0.8f);
            while (xQueueReceive(s_alarm_q, &alarm, 0));
            vTaskDelay(pdMS_TO_TICKS(DMA_MS + 10));
            boost(false);
            playing = false;   // the stream starts again with a fresh cushion
            last_write = esp_timer_get_time();
        }
        int64_t now = esp_timer_get_time();
        int frames = 0;
        xSemaphoreTake(s_mx, portMAX_DELAY);
        int queued = queued_frames_locked();
        const int prefill = AUDIO_RATE * s_st.cushion_ms / 1000;
        if (!playing && s_count && queued >= prefill) {
            // Start with the newest cushion only: what piled up meanwhile is late already.
            while (s_count > 1 && queued - s_slots[s_head].frames >= prefill) {
                queued -= s_slots[s_head].frames;
                s_head = (s_head + 1) % SLOTS;
                s_count--;
            }
            playing = true;
            playing_since = now;
        }
        if (playing && s_count) {
            slot_t *s = &s_slots[s_head];
            frames = s->frames;
            memcpy(work, s->pcm, frames * 4);
            s_head = (s_head + 1) % SLOTS;
            s_count--;
            queued -= frames;
        }
        xSemaphoreGive(s_mx);

        // What is left in the DMA: it held DMA_MS after the last blocking write.
        int dma_left_ms = (int)(DMA_MS - (now - last_write) / 1000);
        if (dma_left_ms < 0) dma_left_ms = 0;

        if (!frames) {
            if (playing) {
                if (dma_left_ms > LOW_MS) {   // the next packet is late: wait while the DMA still plays
                    xSemaphoreTake(s_wake, pdMS_TO_TICKS(dma_left_ms - LOW_MS));
                    continue;
                }
                if (live(now) && now - playing_since > 3000000) {   // the first seconds do not count
                    s_st.underruns++;
                    grow_cushion(now);
                }
                playing = false;
            }
            // The panel's own radio while verpixeld sends nothing.
            if (!live(now) && s_local) {
                int have = local_count();
                if (!s_local_run && have >= LOCAL_PREFILL) s_local_run = true;
                if (s_local_run && have == 0) s_local_run = false;   // ran dry: fill up again
                if (s_local_run) {
                    int n = have < FRAMES ? have : FRAMES;
                    for (int i = 0; i < n; i++) {
                        uint32_t k = (s_lr + i) % LOCAL_FRAMES;
                        int m = (s_local[2 * k] + s_local[2 * k + 1]) / 2;
                        work[2 * i] = work[2 * i + 1] = (int16_t)m;
                        mono[i] = m / 32768.0f;
                    }
                    s_lr += n;
                    xSemaphoreGive(s_local_space);
                    spectrum_feed(mono, n);
                    write_i2s(work, n);
                    last_write = esp_timer_get_time();
                    continue;
                }
            }
            note_t n;
            if (!live(now) && xQueueReceive(s_q, &n, 0)) {
                tone(n.hz, n.ms, 0.5f);
                last_write = esp_timer_get_time();
                continue;
            }
            // auto_clear makes the DMA send zeros: the I2S clock keeps running, so no amplifier pop.
            if (now - last_decay > 50000) {
                last_decay = now;
                spectrum_decay();
            }
            xSemaphoreTake(s_wake, pdMS_TO_TICKS(20));
            continue;
        }

        // Drift: FIFO + DMA near cushion + DMA.
        shrink_cushion(now);
        const int total = queued + AUDIO_RATE * dma_left_ms / 1000;
        const int target = AUDIO_RATE * (s_st.cushion_ms + DMA_MS) / 1000;
        if (total > target + AUDIO_RATE * 50 / 1000) continue;            // far too late: skip
        if (total > target + AUDIO_RATE * 15 / 1000 && frames > 2) frames--;
        else if (total < target - AUDIO_RATE * 15 / 1000 && frames <= FRAMES) {
            work[frames * 2] = work[frames * 2 - 2];
            work[frames * 2 + 1] = work[frames * 2 - 1];
            frames++;
        }
        // One speaker: mix L and R into both slots; mono floats for the spectrum.
        for (int i = 0; i < frames; i++) {
            int m = (work[2 * i] + work[2 * i + 1]) / 2;
            work[2 * i] = work[2 * i + 1] = (int16_t)m;
            mono[i] = m / 32768.0f;
        }
        spectrum_feed(mono, frames);
        write_i2s(work, frames);
        last_write = esp_timer_get_time();
    }
}

esp_err_t audio_init(void)
{
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(BOARD_I2S_PORT, I2S_ROLE_MASTER);
    chan_cfg.auto_clear = true;
    chan_cfg.dma_desc_num = DMA_DESC;
    chan_cfg.dma_frame_num = DMA_FRAMES;
    ESP_RETURN_ON_ERROR(i2s_new_channel(&chan_cfg, &s_tx, NULL), TAG, "i2s channel");

    i2s_std_config_t std_cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(AUDIO_RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = BOARD_I2S_MCLK,
            .bclk = BOARD_I2S_BCLK,
            .ws = BOARD_I2S_WS,
            .dout = BOARD_I2S_DOUT,
            .din = I2S_GPIO_UNUSED,
        },
    };
    std_cfg.clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_256;
    ESP_RETURN_ON_ERROR(i2s_channel_init_std_mode(s_tx, &std_cfg), TAG, "i2s std");
    ESP_RETURN_ON_ERROR(i2s_channel_enable(s_tx), TAG, "i2s enable");

    audio_codec_i2s_cfg_t i2s_cfg = { .port = BOARD_I2S_PORT, .tx_handle = s_tx };
    const audio_codec_data_if_t *data_if = audio_codec_new_i2s_data(&i2s_cfg);
    audio_codec_i2c_cfg_t i2c_cfg = {
        .port = BOARD_I2C_PORT,
        .addr = ES8311_CODEC_DEFAULT_ADDR,
        .bus_handle = board_i2c(),
    };
    const audio_codec_ctrl_if_t *ctrl_if = audio_codec_new_i2c_ctrl(&i2c_cfg);
    const audio_codec_gpio_if_t *gpio_if = audio_codec_new_gpio();
    ESP_RETURN_ON_FALSE(data_if && ctrl_if && gpio_if, ESP_ERR_NO_MEM, TAG, "codec interfaces");

    es8311_codec_cfg_t es_cfg = {
        .ctrl_if = ctrl_if,
        .gpio_if = gpio_if,
        .codec_mode = ESP_CODEC_DEV_WORK_MODE_DAC,
        .pa_pin = BOARD_PA_EN,
        .pa_reverted = false,
        .master_mode = false,
        .use_mclk = true,
        .no_dac_ref = true,
        .hw_gain = { .pa_voltage = 5.0, .codec_dac_voltage = 3.3 },
        .mclk_div = I2S_MCLK_MULTIPLE_256,
    };
    const audio_codec_if_t *codec_if = es8311_codec_new(&es_cfg);
    ESP_RETURN_ON_FALSE(codec_if, ESP_FAIL, TAG, "ES8311 not answering at 0x%02X", BOARD_ES8311_ADDR);

    esp_codec_dev_cfg_t dev_cfg = {
        .dev_type = ESP_CODEC_DEV_TYPE_OUT,
        .codec_if = codec_if,
        .data_if = data_if,
    };
    s_spk = esp_codec_dev_new(&dev_cfg);
    ESP_RETURN_ON_FALSE(s_spk, ESP_FAIL, TAG, "codec dev");

    esp_codec_dev_sample_info_t fs = { .bits_per_sample = 16, .channel = 2, .sample_rate = AUDIO_RATE };
    ESP_RETURN_ON_FALSE(esp_codec_dev_open(s_spk, &fs) == ESP_CODEC_DEV_OK, ESP_FAIL, TAG, "codec open");
    s_vol_mx = xSemaphoreCreateMutex();
    ESP_RETURN_ON_FALSE(s_vol_mx, ESP_ERR_NO_MEM, TAG, "volume lock");
    audio_set_volume(s_vol, s_muted);

    s_slots = heap_caps_calloc(SLOTS, sizeof(slot_t), MALLOC_CAP_SPIRAM);
    ESP_RETURN_ON_FALSE(s_slots, ESP_ERR_NO_MEM, TAG, "fifo");
    s_mx = xSemaphoreCreateMutex();
    s_wake = xSemaphoreCreateBinary();
    s_q = xQueueCreate(16, sizeof(note_t));
    s_alarm_q = xQueueCreate(12, sizeof(note_t));
    ESP_RETURN_ON_FALSE(s_q && s_alarm_q, ESP_ERR_NO_MEM, TAG, "tone queues");
    s_local = heap_caps_calloc(LOCAL_FRAMES, 4, MALLOC_CAP_SPIRAM);
    s_local_space = xSemaphoreCreateBinary();
    spectrum_init();
    xTaskCreatePinnedToCore(player_task, "player", 6144, NULL, 20, NULL, 0);
    ESP_LOGI(TAG, "ES8311 ready, %d Hz, volume %d, DMA %d ms", AUDIO_RATE, s_vol, DMA_MS);
    return ESP_OK;
}

void audio_play(float hz, int ms)
{
    note_t n = { hz, ms };
    if (s_q) xQueueSend(s_q, &n, 0);
}

void audio_alarm(float hz, int ms)
{
    note_t n = { hz, ms };
    if (!s_alarm_q) return;
    xQueueSend(s_alarm_q, &n, 0);
    xSemaphoreGive(s_wake);
}

void audio_alarm_stop(void)
{
    if (s_alarm_q) xQueueReset(s_alarm_q);
}

void audio_set_volume(int percent, bool muted)
{
    if (s_vol_mx) xSemaphoreTake(s_vol_mx, portMAX_DELAY);
    s_vol = percent < 0 ? 0 : percent > 100 ? 100 : percent;
    s_muted = muted;
    if (s_vol_mx) {
        if (!s_boost) apply_volume();   // during an alarm tone: when it is over
        xSemaphoreGive(s_vol_mx);
    }
}

int audio_volume(void) { return s_vol; }
bool audio_muted(void) { return s_muted; }

void audio_stats(audio_stats_t *out)
{
    if (!s_mx) { *out = s_st; return; }
    xSemaphoreTake(s_mx, portMAX_DELAY);
    *out = s_st;
    out->queued_frames = queued_frames_locked();
    xSemaphoreGive(s_mx);
    out->live = live(esp_timer_get_time());
    out->target_ms = out->cushion_ms + DMA_MS;
}
