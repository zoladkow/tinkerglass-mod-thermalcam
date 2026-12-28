/*
 * What the TM033's frames mean and how they are shown. No I/O: tested on the PC (test/thermal.test.ts).
 *
 * The 96x200 mode carries, as 16-bit little-endian words, 96 rows of raw values (higher is hotter), 4 rows of
 * metadata, then the camera's own picture, which is not used.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef THERMAL_H
#define THERMAL_H
#include <stddef.h>
#include <stdint.h>

#define TH_N 96                         /* the sensor is TH_N x TH_N */
#define TH_ROWS 200                     /* of the USB frame */
#define TH_FRAME_BYTES (TH_N * TH_ROWS * 2)
#define TH_WIDE_ROWS 54                 /* what a 16:9 picture as wide as the sensor shows */
#define TH_LUT 1024

enum { PAL_WHITE_HOT, PAL_BLACK_HOT, PAL_IRONBOW, PAL_RAINBOW, PAL_HOT_SPOTS, PAL_COUNT };
extern const char *const th_palette_names[PAL_COUNT];

typedef struct { uint16_t v[TH_N * TH_N]; } th_image;
typedef struct { float x, y; int value; } th_point;      /* in sensor pixels */
typedef struct {
    int lo, hi;                         /* where the colours begin and end, before th_range smooths them */
    th_point min, max, mid;             /* each the mean of 3x3 pixels */
} th_stats;
typedef struct { float lo, hi; int valid; } th_range;
typedef struct {
    float avg[TH_N * TH_N];             /* over time */
    struct { int x, y; float shown_x, shown_y; } spot[2];       /* coldest, hottest */
    int valid;
} th_track;

/* Checks the frame's length and metadata marker, then takes its raw values, turned clockwise by quarter turns and
 * then mirrored. 0, or -1: not a whole frame of this camera. */
int th_decode(const uint8_t *frame, size_t len, int turns, int mirror, th_image *out);
/* Over the rows that are shown: `rows` of them around the middle */
void th_measure(const th_image *im, int rows, th_stats *s);
/* Replaces the points of s by steady ones: measured on an average over about 0.2 s, or slow 1 s, and staying where
 * they are until another place is clearly colder or hotter. For a new view, clear t->valid. */
void th_steady(th_track *t, const th_image *im, int rows, int slow, th_stats *s);
/* The word of the metadata that falls as the camera warms up; all raw values fall by as much */
int th_camera(const uint8_t *frame);
#define TH_COLD -30                     /* what th_celsius was checked for, about */
#define TH_HOT 110
/* By how much all raw values are too high now, for the camera's word; 0 for a word that cannot be one */
float th_drift(float camera);
/* The raw values, without the drift, of 0 and 100 degrees Celsius. -1: not possible, the ones before stay */
#define TH_RAW_0 4460
#define TH_RAW_100 8130
int th_calibrate(float raw_0, float raw_100);
/* A raw value without the drift in degrees Celsius: within about 3 up to body heat, 5 above (thermal.c) */
float th_celsius(float raw);
/* Follows the scene without flicker; a flat scene is not stretched into noise */
void th_follow(th_range *r, const th_stats *s);
void th_lut(int palette, uint32_t lut[TH_LUT]);
/* The middle `rows` rows into w x h pixels of a canvas, on three threads. One call at a time. */
void th_draw(const th_image *im, int rows, const th_range *r, const uint32_t lut[TH_LUT], int smooth,
             uint32_t *px, int stride, int w, int h);
#endif
