// PixTone on UDP: sound and panel data on 7779, the JPEG wall picture on 7780 (port of Board.cs).
// Panel buttons go back as VKEY to where the last VPLY came from (three times, one sequence); with the wall
// visualizer on, the spectrum goes there as VSPC; VALV goes there once a second.
#include <string.h>
#include "proto.h"
#include "host.h"
#include "audio.h"
#include "spectrum.h"
#include "esp_log.h"
#include "lwip/sockets.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#define M_PTON 0x4E4F5450u
#define M_PLAY 0x594C5056u
#define M_KEY  0x59454B56u
#define M_SPEC 0x43505356u

static const char *TAG = "proto";
static int s_sock = -1, s_pic = -1;
static struct sockaddr_in s_ctl, s_pcm_from;
static bool s_have_ctl;
static uint32_t s_senders;
static uint8_t s_key_seq;
static QueueHandle_t s_keys;
static char s_peer[16];

typedef struct { uint8_t key; uint16_t arg; uint8_t gen; } key_t_;

static int bind_udp(int port)
{
    int s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s < 0) return -1;
    int one = 1, buf = 256 * 1024;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    setsockopt(s, SOL_SOCKET, SO_RCVBUF, &buf, sizeof(buf));
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(port), .sin_addr.s_addr = htonl(INADDR_ANY) };
    if (bind(s, (struct sockaddr *)&a, sizeof(a)) < 0) {
        close(s);
        return -1;
    }
    return s;
}

static void main_rx(void *arg)
{
    static uint8_t buf[2048];
    for (;;) {
        struct sockaddr_in from;
        socklen_t fl = sizeof(from);
        int n = recvfrom(s_sock, buf, sizeof(buf), 0, (struct sockaddr *)&from, &fl);
        if (n < 4) continue;
        uint32_t magic = buf[0] | buf[1] << 8 | buf[2] << 16 | (uint32_t)buf[3] << 24;
        if (magic == M_PTON) {
            if (from.sin_addr.s_addr != s_pcm_from.sin_addr.s_addr || from.sin_port != s_pcm_from.sin_port) {
                s_pcm_from = from;
                s_senders++;
            }
            audio_submit(buf, n);
            continue;
        }
        if (magic == M_PLAY) {
            if (!s_have_ctl || s_ctl.sin_addr.s_addr != from.sin_addr.s_addr)
                inet_ntoa_r(from.sin_addr, s_peer, sizeof(s_peer));
            s_ctl = from;
            s_have_ctl = true;
        }
        host_apply(buf, n);
    }
}

static void pic_rx(void *arg)
{
    static uint8_t buf[2048];
    for (;;) {
        int n = recvfrom(s_pic, buf, sizeof(buf), 0, NULL, NULL);
        if (n > 16) host_jpeg_chunk(buf, n);
    }
}

static void key_task(void *arg)
{
    key_t_ k;
    for (;;) {
        if (!xQueueReceive(s_keys, &k, portMAX_DELAY) || !s_have_ctl) continue;
        uint8_t b[10] = { 'V', 'K', 'E', 'Y', k.key, ++s_key_seq, k.arg & 0xFF, k.arg >> 8, k.gen, 0 };
        for (int i = 0; i < 3; i++) {
            sendto(s_sock, b, sizeof(b), 0, (struct sockaddr *)&s_ctl, sizeof(s_ctl));
            vTaskDelay(pdMS_TO_TICKS(25));
        }
        ESP_LOGI(TAG, "key %d %u", k.key, k.arg);
    }
}

// VSPC about 30 times a second while verpixeld's wall visualizer runs on this board's spectrum.
static void spectrum_task(void *arg)
{
    uint8_t last = 0;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(33));
        if (!s_have_ctl || !(g_host.flags & HF_VISUALIZER)) continue;
        uint8_t seq = spectrum_seq();
        if (seq == last) continue;
        last = seq;
        uint8_t b[6 + SPEC_BANDS] = { 'V', 'S', 'P', 'C', seq, SPEC_BANDS };
        spectrum_get(b + 6);
        sendto(s_sock, b, sizeof(b), 0, (struct sockaddr *)&s_ctl, sizeof(s_ctl));
    }
}

// VALV once a second to verpixeld's control socket (where VPLY comes from), which verpixeld reads: the board is
// there even while /status is slow over Wi-Fi. verpixeld shows a board online on either. Uptime in seconds after it.
static void alive_task(void *arg)
{
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        if (!s_have_ctl) continue;
        uint32_t up = (uint32_t)(xTaskGetTickCount() / configTICK_RATE_HZ);
        uint8_t b[8] = { 'V', 'A', 'L', 'V', up & 0xFF, (up >> 8) & 0xFF, (up >> 16) & 0xFF, up >> 24 };
        sendto(s_sock, b, sizeof(b), 0, (struct sockaddr *)&s_ctl, sizeof(s_ctl));
    }
}

esp_err_t proto_init(void)
{
    s_sock = bind_udp(PROTO_PORT);
    s_pic = bind_udp(PROTO_PIC_PORT);
    if (s_sock < 0 || s_pic < 0) {
        ESP_LOGE(TAG, "cannot bind UDP %d/%d", PROTO_PORT, PROTO_PIC_PORT);
        return ESP_FAIL;
    }
    s_keys = xQueueCreate(8, sizeof(key_t_));
    // Sound on core 0 next to the player, at a high priority: a late packet is a gap.
    xTaskCreatePinnedToCore(main_rx, "pt_rx", 4096, NULL, 19, NULL, 0);
    xTaskCreatePinnedToCore(pic_rx, "pic_rx", 3072, NULL, 8, NULL, 0);
    xTaskCreatePinnedToCore(key_task, "keys", 3072, NULL, 9, NULL, 0);
    xTaskCreatePinnedToCore(spectrum_task, "vspc", 3072, NULL, 7, NULL, 0);
    xTaskCreatePinnedToCore(alive_task, "valv", 2560, NULL, 5, NULL, 0);
    ESP_LOGI(TAG, "listening on UDP %d (sound, panel) and %d (picture)", PROTO_PORT, PROTO_PIC_PORT);
    return ESP_OK;
}

bool proto_send_key(int key, uint16_t arg, uint8_t gen)
{
    if (!s_have_ctl || !s_keys) return false;
    key_t_ k = { (uint8_t)key, arg, gen };
    return xQueueSend(s_keys, &k, 0) == pdTRUE;
}

const char *proto_peer(void) { return s_peer; }
uint32_t proto_senders(void) { return s_senders; }
