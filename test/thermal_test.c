/* Drives view/thermal.c and camera_find. argv: a 96x200 recording, a pretended /sys/class/video4linux */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "../view/camera.h"
#include "../view/thermal.h"
#define CHECK(c) do { if (!(c)) { printf("line %d: %s\n", __LINE__, #c); exit(1); } } while (0)

static uint8_t f[TH_FRAME_BYTES];
static void put(int x, int y, int v) { f[2 * (y * TH_N + x)] = (uint8_t)v; f[2 * (y * TH_N + x) + 1] = (uint8_t)(v >> 8); }
static void blank(int v) {
    memset(f, 0, sizeof f);
    for (int y = 0; y < TH_N; y++) for (int x = 0; x < TH_N; x++) put(x, y, v);
    put(0, 97, 0xccdd); put(1, 97, 0xaabb);
}

int main(int argc, char **argv) {
    static th_image im;
    static uint32_t lut[TH_LUT], px[1920 * 1080 + 1];
    th_stats s;
    th_range r = { 0 };
    CHECK(argc == 3);

    /* what is no frame */
    blank(5000);
    CHECK(th_decode(f, sizeof f - 1, 0, 0, &im) == -1);
    CHECK(th_decode(f, sizeof f, 0, 0, &im) == 0);
    put(0, 97, 0);
    CHECK(th_decode(f, sizeof f, 0, 0, &im) == -1);

    /* a hot corner, turned clockwise: top left, top right, bottom right, bottom left; mirrored after turning */
    blank(5000);
    for (int y = 0; y < 3; y++) for (int x = 0; x < 3; x++) put(x, y, 6000);
    static const int at[4][2] = { { 1, 1 }, { 94, 1 }, { 94, 94 }, { 1, 94 } };
    for (int t = 0; t < 4; t++) for (int m = 0; m < 2; m++) {
        CHECK(th_decode(f, sizeof f, t, m, &im) == 0);
        th_measure(&im, TH_N, &s);
        CHECK(s.max.value == 6000 && s.max.x == (m ? 95 - at[t][0] : at[t][0]) && s.max.y == at[t][1]);
        CHECK(s.mid.value == 5000);
    }
    /* outside a 16:9 picture it does not count */
    th_measure(&im, TH_WIDE_ROWS, &s);
    CHECK(s.max.value == 5000 && s.max.y >= 21 && s.max.y < 75);
    /* one bad pixel does not set the range; a small hot thing does */
    blank(5000); put(40, 40, 9000);
    th_decode(f, sizeof f, 0, 0, &im); th_measure(&im, TH_N, &s);
    CHECK(s.hi == 5000);
    for (int y = 40; y < 44; y++) for (int x = 40; x < 44; x++) put(x, y, 5400);
    th_decode(f, sizeof f, 0, 0, &im); th_measure(&im, TH_N, &s);
    CHECK(s.hi == 5400);

    /* measured: ice water twice, warm water, a kettle, all with the camera's word; it drifts out */
#define NEAR(raw, cam, c, by) CHECK(fabsf(th_celsius((raw) - th_drift(cam)) - (c)) < (by))
    NEAR(4470, 5477, 0, 1); NEAR(4462, 5489, 0, 1); NEAR(5607, 5484, 39.8f, 1); NEAR(6955, 5557, 69.5f, 4.5f);
    NEAR(8000, 5480, 100, 4); NEAR(5511, 5668, th_celsius(5454 - th_drift(5602)), 1);
    CHECK(th_celsius(0) == -100 && th_celsius(4000) > -30);
    CHECK(th_drift(0) == 0 && th_drift(65535) == 0 && th_drift(5500) == 20);
    /* another camera's two points; ones that cannot be leave them */
    CHECK(th_calibrate(1000, 3000) == 0);
    NEAR(1000, 0, 0, 0.1f); NEAR(3000, 0, 100, 0.1f);
    CHECK(th_celsius(2000) > 50 && th_celsius(2000) < 65);
    CHECK(th_calibrate(3000, 3050) == -1 && th_calibrate(3000, 1000) == -1);
    NEAR(3000, 0, 100, 0.1f);
    CHECK(th_calibrate(TH_RAW_0, TH_RAW_100) == 0);

    /* the marker: two equal spots with noise do not make it jump; a clearly hotter one takes it, slowly later */
    static th_track tr;
    int moves[2] = { 0 }, after[2] = { 0 };
    for (int slow = 0; slow < 2; slow++) {
        tr.valid = 0;
        float x = -1;
        srand(1);
        for (int n = 0; n < 200; n++) {
            blank(5000);
            for (int y = 0; y < TH_N; y++) for (int a = 0; a < TH_N; a++) put(a, y, 4998 + rand() % 5);
            for (int j = 0; j < 5; j++) for (int i = 0; i < 5; i++) {
                put(20 + i, 40 + j, 5300 + rand() % 5);
                put(70 + i, 40 + j, (n < 100 ? 5300 : 5400) + rand() % 5);
            }
            CHECK(th_decode(f, sizeof f, 0, 0, &im) == 0);
            th_measure(&im, TH_N, &s);
            th_steady(&tr, &im, TH_N, slow, &s);
            if (n && n < 100 && (s.max.x > 46) != (x > 46)) moves[slow]++;
            if (n >= 100 && !after[slow] && s.max.x > 60) after[slow] = n - 99;
            x = s.max.x;
        }
        CHECK(s.max.x > 68 && s.max.x < 76 && s.max.value > 5390 && s.max.value < 5410 && s.mid.value > 4990 && s.mid.value < 5010);
    }
    CHECK(!moves[0] && !moves[1] && after[0] >= 1 && after[0] <= 3 && after[1] > after[0] && after[1] <= 12);

    /* a flat scene stays flat; the range follows a change */
    blank(5000); th_decode(f, sizeof f, 0, 0, &im); th_measure(&im, TH_N, &s); th_follow(&r, &s);
    CHECK(r.hi - r.lo >= 59 && r.lo < 5000 && r.hi > 5000);
    s.lo = 6000; s.hi = 6500;
    for (int i = 0; i < 60; i++) th_follow(&r, &s);
    CHECK(r.lo > 5990 && r.lo < 6001 && r.hi > 6490 && r.hi < 6501);

    for (int p = 0; p < PAL_COUNT; p++) { th_lut(p, lut); for (int i = 0; i < TH_LUT; i++) CHECK(lut[i] >> 24 == 255); }
    th_lut(PAL_BLACK_HOT, lut); CHECK(lut[0] == 0xffffffffu && lut[TH_LUT - 1] == 0xff000000u);

    /* the steepest edges stay inside the palette, also just below the range */
    blank(0);
    for (int y = 0; y < TH_N; y++) for (int x = 0; x < TH_N; x++) put(x, y, (x ^ y) & 1 ? 65535 : 0);
    put(0, 97, 0xccdd); put(1, 97, 0xaabb);
    CHECK(th_decode(f, sizeof f, 0, 0, &im) == 0);
    th_draw(&im, TH_N, &(th_range){ 5000, 5060, 1 }, lut, 1, px, 1080, 1080, 1080);
    th_draw(&im, TH_WIDE_ROWS, &(th_range){ 0, 65535, 1 }, lut, 1, px, 1920, 1920, 1080);

    /* the recording: every frame, hot is bright, both views and nothing past the end */
    FILE *in = fopen(argv[1], "rb");
    CHECK(in);
    int n = 0;
    double ms = 0;
    th_lut(PAL_WHITE_HOT, lut);
    for (; fread(f, 1, sizeof f, in) == sizeof f; n++) {
        CHECK(th_decode(f, sizeof f, 0, 0, &im) == 0);
        th_measure(&im, TH_N, &s);
        CHECK(s.min.value > 5290 && s.max.value < 5520 && s.min.value < s.mid.value && s.mid.value < s.max.value);
        r.valid = 0; th_follow(&r, &s);
        for (int wide = 0; wide < 2; wide++) for (int smooth = 0; smooth < 2; smooth++) {
            const int w = wide ? 1920 : 1080, rows = wide ? TH_WIDE_ROWS : TH_N;
            px[(size_t)w * 1080] = 0x12345678u;
            struct timespec a, b;
            clock_gettime(CLOCK_MONOTONIC, &a);
            th_draw(&im, rows, &r, lut, smooth, px, w, w, 1080);
            clock_gettime(CLOCK_MONOTONIC, &b);
            ms += (double)(b.tv_sec - a.tv_sec) * 1e3 + (double)(b.tv_nsec - a.tv_nsec) / 1e6;
            CHECK(px[(size_t)w * 1080] == 0x12345678u);
            for (int i = 0; i < w * 1080; i++) CHECK(px[i] >> 24 == 255);
            if (!wide) CHECK((px[((int)s.max.y * 1080 / 96 + 5) * 1080 + (int)s.max.x * 1080 / 96 + 5] & 255) > 220);
        }
    }
    CHECK(n == 10);
    CHECK(camera_find(argv[2]) == 21);
    CHECK(camera_find("/nonexistent") == -1);
    printf("ok, %.1f ms a picture\n", ms / n / 4);
    return 0;
}
