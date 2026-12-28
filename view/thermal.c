/* See thermal.h. SPDX-License-Identifier: AGPL-3.0-or-later */
#include "thermal.h"
#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#define MIN_SPAN 60                     /* raw; one pixel's noise is about 1.5 */
#define MARK_AT (TH_N * 97)             /* the second metadata row begins with these */
#define MARK0 0xccdd
#define MARK1 0xaabb

const char *const th_palette_names[PAL_COUNT] = { "White hot", "Black hot", "Ironbow", "Rainbow", "Hot spots" };

static unsigned word(const uint8_t *f, int i) { return f[2 * i] | (unsigned)f[2 * i + 1] << 8; }

int th_decode(const uint8_t *f, size_t len, int turns, int mirror, th_image *out) {
    if (len < TH_FRAME_BYTES || word(f, MARK_AT) != MARK0 || word(f, MARK_AT + 1) != MARK1) return -1;
    for (int y = 0; y < TH_N; y++)
        for (int x = 0; x < TH_N; x++) {
            const int a = mirror ? TH_N - 1 - x : x, e = TH_N - 1;
            int sx = a, sy = y;
            switch (turns & 3) {
            case 1: sx = y; sy = e - a; break;
            case 2: sx = e - a; sy = e - y; break;
            case 3: sx = e - y; sy = a; break;
            }
            out->v[y * TH_N + x] = (uint16_t)word(f, sy * TH_N + sx);
        }
    return 0;
}

static int mean9(const th_image *im, int x, int y) {
    int sum = 0;
    for (int j = -1; j <= 1; j++) for (int i = -1; i <= 1; i++) sum += im->v[(y + j) * TH_N + x + i];
    return (sum + 4) / 9;
}

void th_measure(const th_image *im, int rows, th_stats *s) {
    static uint16_t count[65536];
    const int y0 = (TH_N - rows) / 2, n = rows * TH_N;
    const uint16_t *v = im->v + y0 * TH_N;
    int lo = 65535, hi = 0;
    for (int i = 0; i < n; i++) { count[v[i]]++; if (v[i] < lo) lo = v[i]; if (v[i] > hi) hi = v[i]; }
    /* leave out the darkest 0.5 % and the brightest 0.1 %: single bad pixels, but not a small hot thing */
    int cut = n / 200, a = lo, b = hi;
    while (a < hi && (cut -= count[a]) >= 0) a++;
    cut = n / 1000;
    while (b > a && (cut -= count[b]) >= 0) b--;
    for (int i = 0; i < n; i++) count[v[i]] = 0;
    s->lo = a; s->hi = b;
    s->min = (th_point){ 0, 0, 1 << 20 }; s->max = (th_point){ 0, 0, -1 };
    for (int y = y0 + 1; y < y0 + rows - 1; y++)
        for (int x = 1; x < TH_N - 1; x++) {
            const int m = mean9(im, x, y);
            if (m < s->min.value) s->min = (th_point){ (float)x, (float)y, m };
            if (m > s->max.value) s->max = (th_point){ (float)x, (float)y, m };
        }
    s->mid = (th_point){ TH_N / 2, TH_N / 2, mean9(im, TH_N / 2, TH_N / 2) };
}

int th_camera(const uint8_t *f) { return (int)word(f, TH_N * TH_N + 124); }

/* One TM033, 2026-12-28. In a still scene the raw values follow the camera's word by 0.9 to 1.1, so it is subtracted;
 * 5480 is where it settles. The rest is Planck's law at 10.5 um (B = 14388 um K / 10.5 um). TH_RAW_0 and TH_RAW_100 are
 * from ice water and water at 39.8. Not used for them: a kettle that showed 69 to 70 reads 73, boiling water about 97, a
 * freezer about -23. No correction for shiny surfaces, which read wrong. */
#define B 1370
#define G_0 0.0066782f                  /* 1 / (exp(B / T) - 1) at 273.15 and 373.15 K */
#define G_100 0.0261037f
static float g_0 = TH_RAW_0, g_100 = TH_RAW_100;

float th_drift(float camera) { return camera > 5000 && camera < 6500 ? camera - 5480 : 0; }

int th_calibrate(float raw_0, float raw_100) {
    if (!(raw_100 - raw_0 >= 100)) return -1;
    g_0 = raw_0;
    g_100 = raw_100;
    return 0;
}

float th_celsius(float raw) {
    const float g = G_0 + (raw - g_0) * (G_100 - G_0) / (g_100 - g_0);
    return g < 0.0003f ? -100 : B / logf(1 + 1 / g) - 273.15f;
}

static float mean9f(const float *v, int x, int y) {
    float sum = 0;
    for (int j = -1; j <= 1; j++) for (int i = -1; i <= 1; i++) sum += v[(y + j) * TH_N + x + i];
    return sum / 9;
}

void th_steady(th_track *t, const th_image *im, int rows, int slow, th_stats *s) {
    const float part = !t->valid ? 1 : slow ? 0.05f : 0.25f, clearly = slow ? 10 : 4;
    const int y0 = (TH_N - rows) / 2;
    for (int i = 0; i < TH_N * TH_N; i++) t->avg[i] = t->valid ? t->avg[i] + ((float)im->v[i] - t->avg[i]) * part : im->v[i];
    for (int hot = 0; hot < 2; hot++) {
        const float sign = hot ? 1 : -1;
        float best = -1e9f;
        int bx = 1, by = y0 + 1;
        for (int y = y0 + 1; y < y0 + rows - 1; y++)
            for (int x = 1; x < TH_N - 1; x++) {
                const float m = sign * mean9f(t->avg, x, y);
                if (m > best) { best = m; bx = x; by = y; }
            }
        const int x = t->spot[hot].x, y = t->spot[hot].y;
        /* next to it, it is the same thing that moved */
        const int near = t->valid && abs(bx - x) <= 2 && abs(by - y) <= 2;
        if (!t->valid || best > sign * mean9f(t->avg, x, y) + (near ? 1 : clearly)) { t->spot[hot].x = bx; t->spot[hot].y = by; }
        const float dx = (float)t->spot[hot].x - t->spot[hot].shown_x, dy = (float)t->spot[hot].y - t->spot[hot].shown_y;
        const float move = !t->valid || dx * dx + dy * dy > 64 ? 1 : slow ? 0.15f : 0.4f;
        t->spot[hot].shown_x += dx * move;
        t->spot[hot].shown_y += dy * move;
        *(hot ? &s->max : &s->min) = (th_point){ t->spot[hot].shown_x, t->spot[hot].shown_y,
                                                 (int)lroundf(mean9f(t->avg, t->spot[hot].x, t->spot[hot].y)) };
    }
    s->mid.value = (int)lroundf(mean9f(t->avg, TH_N / 2, TH_N / 2));
    t->valid = 1;
}

void th_follow(th_range *r, const th_stats *s) {
    float lo = (float)s->lo, hi = (float)s->hi;
    if (hi - lo < MIN_SPAN) { const float mid = (lo + hi) / 2; lo = mid - MIN_SPAN / 2; hi = mid + MIN_SPAN / 2; }
    if (!r->valid) { r->lo = lo; r->hi = hi; r->valid = 1; return; }
    r->lo += (lo - r->lo) * 0.15f;      /* about a quarter of a second at 25 fps */
    r->hi += (hi - r->hi) * 0.15f;
}

typedef struct { int at; uint32_t rgb; } stop_t;        /* at: 0..1000 */

void th_lut(int palette, uint32_t lut[TH_LUT]) {
    static const stop_t white[] = { { 0, 0x000000 }, { 1000, 0xffffff } };
    static const stop_t black[] = { { 0, 0xffffff }, { 1000, 0x000000 } };
    static const stop_t iron[] = { { 0, 0x00000a }, { 150, 0x20008c }, { 350, 0x9b009b }, { 550, 0xe0462a },
                                   { 750, 0xff9a00 }, { 900, 0xffe33c }, { 1000, 0xffffff } };
    static const stop_t rain[] = { { 0, 0x000050 }, { 200, 0x0050ff }, { 400, 0x00d2c8 }, { 550, 0x28c828 },
                                   { 700, 0xffeb00 }, { 850, 0xff6400 }, { 1000, 0xff1e1e } };
    static const stop_t spots[] = { { 0, 0x000000 }, { 850, 0xc8c8c8 }, { 851, 0xffc800 }, { 1000, 0xff1400 } };
    static const stop_t *const all[PAL_COUNT] = { white, black, iron, rain, spots };
    const stop_t *s = all[palette >= 0 && palette < PAL_COUNT ? palette : 0];
    for (int i = 0; i < TH_LUT; i++) {
        const int at = i * 1000 / (TH_LUT - 1);
        while (at > s[1].at) s++;
        const int t = at - s[0].at, d = s[1].at - s[0].at;
        uint32_t c = 0xff000000u;
        for (int sh = 0; sh < 24; sh += 8) {
            const int p = (s[0].rgb >> sh) & 255, q = (s[1].rgb >> sh) & 255;
            c |= (uint32_t)(p + (q - p) * t / d) << sh;
        }
        lut[i] = c;
    }
}

/* The values are interpolated, not the colours: a palette's edges stay sharp. Positions along the colours are
 * 0..TH_LUT-1 with 12 more bits: a difference times 255 fits, and is divided last, so that nothing is ever outside
 * the two values it lies between. */
#define POS 12
#define THREADS 3                       /* of the N3's four cores: DJI's UI needs some too */

typedef struct { const int32_t *pos; const uint32_t *lut; uint32_t *px; int rows, smooth, stride, w, h, from, to; } part_t;

static void *draw_part(void *arg) {
    const part_t *p = arg;
    const int32_t *pos = p->pos;
    const uint32_t *lut = p->lut;
    const int rows = p->rows, w = p->w, h = p->h;
    int drawn = -1;                     /* the source row of the line above, not smoothed */
    for (int y = p->from; y < p->to; y++) {
        uint32_t *o = p->px + (size_t)y * p->stride;
        if (!p->smooth) {
            const int sy = y * rows / h;
            if (sy == drawn) { memcpy(o, o - p->stride, (size_t)w * 4); continue; }
            drawn = sy;
            for (int c = 0, x = 0; c < TH_N; c++) {
                const uint32_t v = lut[pos[sy * TH_N + c] >> POS];
                for (const int end = (c + 1) * w / TH_N; x < end; x++) o[x] = v;
            }
            continue;
        }
        /* pixel centres; 16 bits of fraction, 8 used */
        int64_t fy = (((int64_t)2 * y + 1) * rows << 16) / (2 * h) - 32768;
        if (fy < 0) fy = 0;
        int sy = (int)(fy >> 16), ty = (int)(fy >> 8) & 255;
        if (sy >= rows - 1) { sy = rows - 1; ty = 0; }
        const int32_t *a = pos + sy * TH_N, *b = ty ? a + TH_N : a;
        int32_t line[TH_N + 1];
        for (int x = 0; x < TH_N; x++) line[x] = a[x] + (((b[x] - a[x]) * ty) >> 8);
        line[TH_N] = line[TH_N - 1];
        const int32_t step = (int32_t)(((int64_t)TH_N << 16) / w);
        int32_t fx = step / 2 - 32768;
        for (int x = 0; x < w; x++, fx += step) {
            const int32_t f = fx < 0 ? 0 : fx;
            const int c = f >> 16;
            o[x] = lut[(line[c] + (((line[c + 1] - line[c]) * ((f >> 8) & 255)) >> 8)) >> POS];
        }
    }
    return NULL;
}

void th_draw(const th_image *im, int rows, const th_range *r, const uint32_t lut[TH_LUT], int smooth,
             uint32_t *px, int stride, int w, int h) {
    static int32_t pos[TH_N * TH_N];
    const int y0 = (TH_N - rows) / 2, top = (TH_LUT - 1) << POS;
    const float span = r->hi - r->lo > 1 ? r->hi - r->lo : 1, k = (float)top / span;
    for (int i = 0; i < rows * TH_N; i++) {
        const float p = ((float)im->v[y0 * TH_N + i] - r->lo) * k;
        pos[i] = p <= 0 ? 0 : p >= (float)top ? top : (int32_t)p;
    }
    part_t part[THREADS];
    pthread_t t[THREADS];
    int run[THREADS] = { 0 };
    for (int i = 0; i < THREADS; i++) {
        part[i] = (part_t){ pos, lut, px, rows, smooth, stride, w, h, h * i / THREADS, h * (i + 1) / THREADS };
        if (i) run[i] = pthread_create(&t[i], NULL, draw_part, &part[i]) == 0;
    }
    for (int i = 0; i < THREADS; i++) if (!run[i]) draw_part(&part[i]);
    for (int i = 0; i < THREADS; i++) if (run[i]) pthread_join(t[i], NULL);
}
