// Run-time drawn icons (see icons.h). Shapes are signed distance functions in a unit square (y down);
// painting covers a pixel by how far its centre is inside the shape, which gives smooth edges at any size.
#include <math.h>
#include <string.h>
#include <stdlib.h>
#include "icons.h"
#include "esp_heap_caps.h"

#define MAX_CACHED 112

typedef struct { icon_id_t id; int size; lv_image_dsc_t dsc; } cached_t;
static cached_t s_cache[MAX_CACHED];
static int s_count;

typedef struct { uint32_t *px; int n; } canvas_t;

typedef float (*sdf_t)(float x, float y, const float *a);

static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
static float len2(float x, float y) { return sqrtf(x * x + y * y); }

// ---- shapes: a[] holds the parameters ----

static float sd_circle(float x, float y, const float *a) { return len2(x - a[0], y - a[1]) - a[2]; }

static float sd_capsule(float x, float y, const float *a)   // ax ay bx by r
{
    float pax = x - a[0], pay = y - a[1], bax = a[2] - a[0], bay = a[3] - a[1];
    float h = clampf((pax * bax + pay * bay) / (bax * bax + bay * bay), 0, 1);
    return len2(pax - bax * h, pay - bay * h) - a[4];
}

static float sd_rbox(float x, float y, const float *a)      // cx cy hw hh r
{
    float qx = fabsf(x - a[0]) - a[2] + a[4], qy = fabsf(y - a[1]) - a[3] + a[4];
    return len2(fmaxf(qx, 0), fmaxf(qy, 0)) + fminf(fmaxf(qx, qy), 0) - a[4];
}

static float sd_star(float x, float y, const float *a)      // cx cy r inner-ratio
{
    const float k1x = 0.809016994375f, k1y = -0.587785252292f, k2x = -k1x, k2y = k1y;
    float px = fabsf(x - a[0]), py = -(y - a[1]);
    float d = fmaxf(k1x * px + k1y * py, 0);
    px -= 2 * d * k1x; py -= 2 * d * k1y;
    d = fmaxf(k2x * px + k2y * py, 0);
    px -= 2 * d * k2x; py -= 2 * d * k2y;
    px = fabsf(px);
    py -= a[2];
    float bax = a[3] * -k1y, bay = a[3] * k1x - 1;
    float h = clampf((px * bax + py * bay) / (bax * bax + bay * bay), 0, a[2]);
    float s = py * bax - px * bay;
    return len2(px - bax * h, py - bay * h) * (s > 0 ? 1 : -1);
}

static float sd_poly(float x, float y, const float *a)      // n, then n points
{
    int n = (int)a[0];
    const float *v = a + 1;
    float d = (x - v[0]) * (x - v[0]) + (y - v[1]) * (y - v[1]), s = 1;
    for (int i = 0, j = n - 1; i < n; j = i, i++) {
        float ex = v[2 * j] - v[2 * i], ey = v[2 * j + 1] - v[2 * i + 1];
        float wx = x - v[2 * i], wy = y - v[2 * i + 1];
        float t = clampf((wx * ex + wy * ey) / (ex * ex + ey * ey), 0, 1);
        float bx = wx - ex * t, by = wy - ey * t;
        d = fminf(d, bx * bx + by * by);
        bool c1 = y >= v[2 * i + 1], c2 = y < v[2 * j + 1], c3 = ex * wy > ey * wx;
        if ((c1 && c2 && c3) || (!c1 && !c2 && !c3)) s = -s;
    }
    return s * sqrtf(d);
}

static float sd_heart(float x, float y, const float *a)     // cx cy size
{
    float px = fabsf(x - a[0]) / a[2], py = -(y - a[1]) / a[2] + 0.5f;
    float d;
    if (py + px > 1.0f) d = len2(px - 0.25f, py - 0.75f) - 0.35355339f;
    else {
        float m = 0.5f * fmaxf(px + py, 0);
        float d1 = (px) * (px) + (py - 1) * (py - 1), d2 = (px - m) * (px - m) + (py - m) * (py - m);
        d = sqrtf(fminf(d1, d2)) * (px - py > 0 ? 1 : -1);
    }
    return d * a[2];
}

// A cloud: three circles over a rounded bar. a: dx dy scale
static float sd_cloud(float x, float y, const float *a)
{
    float s = a[2];
    x = (x - a[0]) / s;
    y = (y - a[1]) / s;
    float c1[] = { 0.33f, 0.58f, 0.15f }, c2[] = { 0.53f, 0.46f, 0.21f }, c3[] = { 0.72f, 0.6f, 0.13f };
    float b[] = { 0.52f, 0.65f, 0.33f, 0.09f, 0.09f };
    float d = fminf(fminf(sd_circle(x, y, c1), sd_circle(x, y, c2)), fminf(sd_circle(x, y, c3), sd_rbox(x, y, b)));
    return d * s;
}

// ---- painting ----

enum { FILL, STROKE, CUT };

static void paint(canvas_t *c, sdf_t f, const float *a, uint32_t rgb, int mode, float th)
{
    const int n = c->n;
    const float px = 1.0f / n;
    for (int j = 0; j < n; j++) {
        for (int i = 0; i < n; i++) {
            float x = (i + 0.5f) * px, y = (j + 0.5f) * px;
            float d = f(x, y, a);
            if (mode == STROKE) d = fabsf(d) - th;
            float cov = clampf(0.5f - d / px, 0, 1);
            if (cov <= 0) continue;
            uint32_t *p = &c->px[j * n + i];
            float da = (*p >> 24) / 255.0f;
            if (mode == CUT) {
                *p = (*p & 0xFFFFFF) | (uint32_t)(da * (1 - cov) * 255 + 0.5f) << 24;
                continue;
            }
            // straight alpha "over"
            float oa = cov + da * (1 - cov);
            if (oa <= 0) continue;
            float sr = (rgb >> 16) & 255, sg = (rgb >> 8) & 255, sb = rgb & 255;
            float dr = (*p >> 16) & 255, dg = (*p >> 8) & 255, db = *p & 255;
            float r = (sr * cov + dr * da * (1 - cov)) / oa;
            float g = (sg * cov + dg * da * (1 - cov)) / oa;
            float b = (sb * cov + db * da * (1 - cov)) / oa;
            *p = (uint32_t)(oa * 255 + 0.5f) << 24 | (uint32_t)(r + 0.5f) << 16 | (uint32_t)(g + 0.5f) << 8 |
                 (uint32_t)(b + 0.5f);
        }
    }
}

#define SUN   0xffc940
#define MOON  0xeae3c2
#define CLOUD 0xdfe5ee
#define DARK  0x9aa6b8
#define RAIN  0x4fb0ff
#define BOLT  0xffd23f
#define WHITE 0xffffff

static void sun(canvas_t *c, float cx, float cy, float s)
{
    float core[] = { cx, cy, 0.19f * s };
    paint(c, sd_circle, core, SUN, FILL, 0);
    for (int k = 0; k < 8; k++) {
        float ang = k * (float)M_PI / 4;
        float r0 = 0.28f * s, r1 = 0.4f * s;
        float ray[] = { cx + cosf(ang) * r0, cy + sinf(ang) * r0, cx + cosf(ang) * r1, cy + sinf(ang) * r1, 0.035f * s };
        paint(c, sd_capsule, ray, SUN, FILL, 0);
    }
}

static void moon(canvas_t *c, float cx, float cy, float s)
{
    float m[] = { cx, cy, 0.3f * s }, cut[] = { cx + 0.15f * s, cy - 0.11f * s, 0.25f * s };
    canvas_t tmp = { heap_caps_calloc(c->n * c->n, 4, MALLOC_CAP_SPIRAM), c->n };
    if (!tmp.px) return;
    paint(&tmp, sd_circle, m, MOON, FILL, 0);
    paint(&tmp, sd_circle, cut, 0, CUT, 0);
    // merge over c
    for (int i = 0; i < c->n * c->n; i++) {
        uint32_t s2 = tmp.px[i];
        float sa = (s2 >> 24) / 255.0f, da = (c->px[i] >> 24) / 255.0f;
        if (sa <= 0) continue;
        float oa = sa + da * (1 - sa);
        uint32_t d = c->px[i];
        uint32_t out = (uint32_t)(oa * 255 + 0.5f) << 24;
        for (int sh = 0; sh <= 16; sh += 8) {
            float v = (((s2 >> sh) & 255) * sa + ((d >> sh) & 255) * da * (1 - sa)) / oa;
            out |= (uint32_t)(v + 0.5f) << sh;
        }
        c->px[i] = out;
    }
    free(tmp.px);
}

static void cloud(canvas_t *c, float dx, float dy, float s, uint32_t col)
{
    float a[] = { dx, dy, s };
    paint(c, sd_cloud, a, col, FILL, 0);
}

static void draw(canvas_t *c, icon_id_t id)
{
    switch (id) {
    case IC_STAR: { float a[] = { 0.5f, 0.54f, 0.46f, 0.5f }; paint(c, sd_star, a, WHITE, FILL, 0); break; }
    case IC_STAR_O: { float a[] = { 0.5f, 0.54f, 0.42f, 0.5f }; paint(c, sd_star, a, WHITE, STROKE, 0.045f); break; }
    case IC_HEART: { float a[] = { 0.5f, 0.52f, 0.62f }; paint(c, sd_heart, a, WHITE, FILL, 0); break; }
    case IC_RADIO: {
        float ant[] = { 0.28f, 0.36f, 0.74f, 0.12f, 0.03f };
        paint(c, sd_capsule, ant, WHITE, FILL, 0);
        float body[] = { 0.5f, 0.62f, 0.42f, 0.27f, 0.08f };
        paint(c, sd_rbox, body, WHITE, FILL, 0);
        float spk[] = { 0.32f, 0.62f, 0.14f };
        paint(c, sd_circle, spk, 0, CUT, 0);
        float dot[] = { 0.32f, 0.62f, 0.06f };
        paint(c, sd_circle, dot, WHITE, FILL, 0);
        float l1[] = { 0.58f, 0.55f, 0.8f, 0.55f, 0.03f }, l2[] = { 0.58f, 0.69f, 0.8f, 0.69f, 0.03f };
        paint(c, sd_capsule, l1, 0, CUT, 0);
        paint(c, sd_capsule, l2, 0, CUT, 0);
        break;
    }
    case IC_CAMERA: {
        float bump[] = { 0.38f, 0.3f, 0.13f, 0.08f, 0.04f };
        paint(c, sd_rbox, bump, WHITE, FILL, 0);
        float body[] = { 0.5f, 0.58f, 0.44f, 0.28f, 0.08f };
        paint(c, sd_rbox, body, WHITE, FILL, 0);
        float lens[] = { 0.5f, 0.58f, 0.19f };
        paint(c, sd_circle, lens, 0, CUT, 0);
        float in[] = { 0.5f, 0.58f, 0.11f };
        paint(c, sd_circle, in, WHITE, FILL, 0);
        break;
    }
    case IC_WALL:   // an LED matrix: 4 x 4 dots in a frame
        for (int j = 0; j < 4; j++)
            for (int i = 0; i < 4; i++) {
                float d[] = { 0.2f + i * 0.2f, 0.2f + j * 0.2f, 0.075f };
                paint(c, sd_circle, d, WHITE, FILL, 0);
            }
        break;
    case IC_QUEUE: {
        for (int k = 0; k < 3; k++) {
            float l[] = { 0.12f, 0.25f + k * 0.22f, 0.6f, 0.25f + k * 0.22f, 0.045f };
            paint(c, sd_capsule, l, WHITE, FILL, 0);
        }
        float tri[] = { 3, 0.68f, 0.56f, 0.68f, 0.9f, 0.94f, 0.73f };
        paint(c, sd_poly, tri, WHITE, FILL, 0);
        break;
    }
    case IC_W_SUN: sun(c, 0.5f, 0.5f, 1.15f); break;
    case IC_W_MOON: moon(c, 0.5f, 0.5f, 1.25f); break;
    case IC_W_PARTLY: sun(c, 0.36f, 0.36f, 0.8f); cloud(c, 0.06f, 0.1f, 0.9f, CLOUD); break;
    case IC_W_PARTLY_N: moon(c, 0.38f, 0.36f, 0.8f); cloud(c, 0.06f, 0.1f, 0.9f, CLOUD); break;
    case IC_W_CLOUD: cloud(c, -0.02f, 0.0f, 1.0f, CLOUD); break;
    case IC_W_FOG: {
        cloud(c, 0.0f, -0.1f, 0.95f, DARK);
        for (int k = 0; k < 2; k++) {
            float l[] = { 0.18f + k * 0.08f, 0.8f + k * 0.1f, 0.82f - k * 0.06f, 0.8f + k * 0.1f, 0.03f };
            paint(c, sd_capsule, l, CLOUD, FILL, 0);
        }
        break;
    }
    case IC_W_DRIZZLE:
    case IC_W_RAIN: {
        cloud(c, 0.0f, -0.12f, 0.95f, id == IC_W_RAIN ? DARK : CLOUD);
        int n = id == IC_W_RAIN ? 3 : 2;
        for (int k = 0; k < n; k++) {
            float x = (n == 3 ? 0.36f : 0.43f) + k * 0.15f;
            float l[] = { x, 0.72f, x - 0.05f, id == IC_W_RAIN ? 0.9f : 0.82f, 0.03f };
            paint(c, sd_capsule, l, RAIN, FILL, 0);
        }
        break;
    }
    case IC_W_SNOW: {
        cloud(c, 0.0f, -0.12f, 0.95f, CLOUD);
        for (int k = 0; k < 3; k++) {
            float d[] = { 0.34f + k * 0.16f, 0.8f + (k & 1) * 0.08f, 0.045f };
            paint(c, sd_circle, d, WHITE, FILL, 0);
        }
        break;
    }
    case IC_W_THUNDER: {
        cloud(c, 0.0f, -0.12f, 0.95f, DARK);
        float bolt[] = { 7, 0.56f, 0.58f, 0.4f, 0.79f, 0.5f, 0.79f, 0.44f, 0.97f, 0.66f, 0.71f, 0.55f, 0.71f, 0.62f, 0.58f };
        paint(c, sd_poly, bolt, BOLT, FILL, 0);
        break;
    }
    case IC_HOME: {
        float roof[] = { 3, 0.5f, 0.1f, 0.94f, 0.5f, 0.06f, 0.5f };
        paint(c, sd_poly, roof, WHITE, FILL, 0);
        float body[] = { 0.5f, 0.66f, 0.3f, 0.24f, 0.04f };
        paint(c, sd_rbox, body, WHITE, FILL, 0);
        float door[] = { 0.5f, 0.78f, 0.08f, 0.13f, 0.03f };
        paint(c, sd_rbox, door, 0, CUT, 0);
        break;
    }
    case IC_BULB: {
        float glass[] = { 0.5f, 0.38f, 0.27f };
        paint(c, sd_circle, glass, WHITE, FILL, 0);
        float neck[] = { 0.5f, 0.66f, 0.13f, 0.08f, 0.03f };
        paint(c, sd_rbox, neck, WHITE, FILL, 0);
        float b1[] = { 0.4f, 0.8f, 0.6f, 0.8f, 0.035f }, b2[] = { 0.44f, 0.9f, 0.56f, 0.9f, 0.03f };
        paint(c, sd_capsule, b1, WHITE, FILL, 0);
        paint(c, sd_capsule, b2, WHITE, FILL, 0);
        break;
    }
    case IC_PLUG: {
        float p1[] = { 0.38f, 0.1f, 0.38f, 0.3f, 0.045f }, p2[] = { 0.62f, 0.1f, 0.62f, 0.3f, 0.045f };
        paint(c, sd_capsule, p1, WHITE, FILL, 0);
        paint(c, sd_capsule, p2, WHITE, FILL, 0);
        float body[] = { 0.5f, 0.48f, 0.26f, 0.2f, 0.09f };
        paint(c, sd_rbox, body, WHITE, FILL, 0);
        float cord[] = { 0.5f, 0.66f, 0.5f, 0.92f, 0.05f };
        paint(c, sd_capsule, cord, WHITE, FILL, 0);
        break;
    }
    case IC_BLIND: {
        float bar[] = { 0.12f, 0.14f, 0.88f, 0.14f, 0.045f };
        paint(c, sd_capsule, bar, WHITE, FILL, 0);
        for (int k = 0; k < 5; k++) {
            float s[] = { 0.48f, 0.28f + k * 0.12f, 0.32f, 0.045f, 0.02f };
            paint(c, sd_rbox, s, WHITE, FILL, 0);
        }
        float cord[] = { 0.88f, 0.18f, 0.88f, 0.82f, 0.02f };
        paint(c, sd_capsule, cord, WHITE, FILL, 0);
        break;
    }
    case IC_THERMO: {
        float stem[] = { 0.5f, 0.16f, 0.5f, 0.62f, 0.11f };
        paint(c, sd_capsule, stem, WHITE, FILL, 0);
        float bulb[] = { 0.5f, 0.74f, 0.18f };
        paint(c, sd_circle, bulb, WHITE, FILL, 0);
        float hole[] = { 0.5f, 0.18f, 0.5f, 0.5f, 0.05f };
        paint(c, sd_capsule, hole, 0, CUT, 0);
        break;
    }
    case IC_LOCK: {
        float shackle[] = { 0.5f, 0.36f, 0.2f, 0.22f, 0.2f };
        paint(c, sd_rbox, shackle, WHITE, STROKE, 0.05f);
        float body[] = { 0.5f, 0.68f, 0.32f, 0.24f, 0.07f };
        paint(c, sd_rbox, body, WHITE, FILL, 0);
        float key[] = { 0.5f, 0.64f, 0.065f }, slot[] = { 0.5f, 0.64f, 0.5f, 0.78f, 0.03f };
        paint(c, sd_circle, key, 0, CUT, 0);
        paint(c, sd_capsule, slot, 0, CUT, 0);
        break;
    }
    case IC_FAN:
        for (int k = 0; k < 3; k++) {
            float ang = k * 2.0943951f - 1.5707963f;
            float b[] = { 0.5f + cosf(ang) * 0.22f, 0.5f + sinf(ang) * 0.22f, 0.19f };
            paint(c, sd_circle, b, WHITE, FILL, 0);
        }
        {
            float hub[] = { 0.5f, 0.5f, 0.09f }, dot[] = { 0.5f, 0.5f, 0.05f };
            paint(c, sd_circle, hub, 0, CUT, 0);
            paint(c, sd_circle, dot, WHITE, FILL, 0);
        }
        break;
    case IC_SPARKLE: {
        float big[] = { 8, 0.42f, 0.1f, 0.5f, 0.42f, 0.82f, 0.5f, 0.5f, 0.58f, 0.42f, 0.9f, 0.34f, 0.58f, 0.02f, 0.5f,
                        0.34f, 0.42f };
        paint(c, sd_poly, big, WHITE, FILL, 0);
        float small[] = { 8, 0.78f, 0.08f, 0.81f, 0.19f, 0.92f, 0.22f, 0.81f, 0.25f, 0.78f, 0.36f, 0.75f, 0.25f,
                          0.64f, 0.22f, 0.75f, 0.19f };
        paint(c, sd_poly, small, WHITE, FILL, 0);
        break;
    }
    case IC_BELL: {
        float knob[] = { 0.5f, 0.12f, 0.06f };
        paint(c, sd_circle, knob, WHITE, FILL, 0);
        float dome[] = { 0.5f, 0.42f, 0.25f };
        paint(c, sd_circle, dome, WHITE, FILL, 0);
        float skirt[] = { 4, 0.25f, 0.44f, 0.75f, 0.44f, 0.88f, 0.74f, 0.12f, 0.74f };
        paint(c, sd_poly, skirt, WHITE, FILL, 0);
        float clap[] = { 0.5f, 0.84f, 0.08f };
        paint(c, sd_circle, clap, WHITE, FILL, 0);
        break;
    }
    case IC_FLAME: {
        float round[] = { 0.5f, 0.64f, 0.25f };
        paint(c, sd_circle, round, WHITE, FILL, 0);
        float tip[] = { 3, 0.27f, 0.6f, 0.52f, 0.06f, 0.75f, 0.6f };
        paint(c, sd_poly, tip, WHITE, FILL, 0);
        float in[] = { 0.5f, 0.72f, 0.1f };
        paint(c, sd_circle, in, 0, CUT, 0);
        break;
    }
    default: break;
    }
}

const lv_image_dsc_t *icon(icon_id_t id, int size)
{
    for (int i = 0; i < s_count; i++)
        if (s_cache[i].id == id && s_cache[i].size == size) return &s_cache[i].dsc;
    if (s_count == MAX_CACHED || size < 8 || size > 256) return NULL;
    canvas_t c = { heap_caps_calloc(size * size, 4, MALLOC_CAP_SPIRAM), size };
    if (!c.px) return NULL;
    draw(&c, id);
    cached_t *e = &s_cache[s_count++];
    e->id = id;
    e->size = size;
    memset(&e->dsc, 0, sizeof(e->dsc));
    e->dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    e->dsc.header.cf = LV_COLOR_FORMAT_ARGB8888;
    e->dsc.header.w = size;
    e->dsc.header.h = size;
    e->dsc.header.stride = size * 4;
    e->dsc.data = (const uint8_t *)c.px;
    e->dsc.data_size = size * size * 4;
    return &e->dsc;
}

icon_id_t icon_weather(int code, bool day)
{
    if (code <= 0) return day ? IC_W_SUN : IC_W_MOON;
    if (code <= 2) return day ? IC_W_PARTLY : IC_W_PARTLY_N;
    if (code == 3) return IC_W_CLOUD;
    if (code == 45 || code == 48) return IC_W_FOG;
    if (code >= 51 && code <= 57) return IC_W_DRIZZLE;
    if ((code >= 61 && code <= 67) || (code >= 80 && code <= 82)) return IC_W_RAIN;
    if ((code >= 71 && code <= 77) || code == 85 || code == 86) return IC_W_SNOW;
    if (code >= 95) return IC_W_THUNDER;
    return IC_W_CLOUD;
}

const char *weather_text(int code)
{
    if (code <= 0) return "Clear";
    if (code == 1) return "Mostly clear";
    if (code == 2) return "Partly cloudy";
    if (code == 3) return "Overcast";
    if (code == 45 || code == 48) return "Fog";
    if (code >= 51 && code <= 57) return "Drizzle";
    if (code >= 61 && code <= 65) return "Rain";
    if (code == 66 || code == 67) return "Freezing rain";
    if (code >= 71 && code <= 77) return "Snow";
    if (code >= 80 && code <= 82) return "Showers";
    if (code == 85 || code == 86) return "Snow showers";
    if (code >= 95) return "Thunderstorm";
    return "";
}
