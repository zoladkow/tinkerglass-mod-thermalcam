/*
 * Thermal Camera: the camera's picture over the whole screen, its readings at the top, a control panel at the foot.
 *
 *   OK          opens the panel; in it, OK and Up/Down change the chosen setting, Left/Right move
 *   Left/Right  without the panel: the palette
 *   Back        closes the panel, then the program
 *
 * One process reads the camera and draws: when the camera goes (unplugged, or the goggles slept) the last picture is
 * taken off the screen, not left standing, and the camera is looked for again. The status file (Home, and ui/hook.c,
 * which keeps the goggles awake) is written when it changes.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "camera.h"
#include "../ui/record.h"
#include "tg_status.h"
#include "../toolkit/tg_ui.h"
#include "../toolkit/tgc.h"
#include "thermal.h"

#define MOD "zoladkow_thermalcam"
#define STALE_MS 1000                   /* no frame for this long: the picture is not live any more */
#define REOPEN_MS 500
#define PANEL_MS 10000
#define SAVE_MS 1500                    /* after the last change: the settings are on flash */
#ifndef WAIT_AWAKE_MS                   /* the test's is shorter */
#define WAIT_AWAKE_MS 300000            /* without a picture the goggles may sleep after this */
#endif
#define REPORT_MS 30000

#define C_TEXT   0xffffffffu
#define C_DIM    0xffa0a8aeu
#define C_AMBER  0xffffb020u
#define C_HOT    0xffff5046u
#define C_COLD   0xff5ab4ffu
#define C_BAND   0xa0101214u
#define C_BAR    0xd8101214u
#define C_TILE   0xff1c1f23u
#define C_TILE_ON 0xff2c3137u

enum { T_PALETTE, T_RANGE, T_VIEW, T_SMOOTH, T_ROTATE, T_MIRROR, T_MARKERS, T_UNIT, T_FREEZE, T_RECORD, T_COUNT };
static const char *const CAPTION[T_COUNT] = { "Palette", "Range", "View", "Smoothing", "Rotate", "Mirror", "Markers", "Readings", "Picture", "Video" };
/* mod.json's settings, in the order above; the range's lock, the frozen picture and the recording are not kept */
static const char *const KEY[T_COUNT] = { "palette", NULL, "view", "smooth", "rotate", "mirror", "markers", "unit", NULL, NULL };
static const char *const VIEWS[] = { "Fit", "Fill", "Stretch" }, *const TURNS[] = { "0", "90", "180", "270" };
static const char *const RANGES[] = { "Auto", "Locked" }, *const SWITCH[] = { "Off", "On" }, *const PICTURE[] = { "Live", "Frozen" };
static const char *const MARKERS[] = { "Off", "Fast", "Slow" };
enum { U_RAW, U_C, U_F, U_COUNT };
static const char *const UNITS[] = { "Raw", "Celsius", "Fahrenheit" }, *const UNIT_SIGN[] = { "Raw", "\u00b0C", "\u00b0F" };
static const char *const VIDEO[] = { "Record", "Stop" };
static const struct { const char *const *names; int n; } CHOICE[T_COUNT] = {
    { th_palette_names, PAL_COUNT }, { RANGES, 2 }, { VIEWS, 3 }, { SWITCH, 2 }, { TURNS, 4 }, { SWITCH, 2 }, { MARKERS, 3 }, { UNITS, U_COUNT }, { PICTURE, 2 }, { VIDEO, 2 },
};

static int g_set[T_COUNT] = { [T_SMOOTH] = 1, [T_MARKERS] = 2, [T_UNIT] = U_C };   /* mod.json's defaults */

static void settings_load(void) {
    char at_0[TGC_CFG_VALUE] = "", at_100[TGC_CFG_VALUE] = "";
    if (tgc_cfg_get(MOD, "raw_0", at_0, sizeof at_0) >= 0 && tgc_cfg_get(MOD, "raw_100", at_100, sizeof at_100) >= 0 &&
        th_calibrate((float)atoi(at_0), (float)atoi(at_100)) < 0)
        tgc_log('W', MOD, "water's freezing and boiling point not used: %s and %s", at_0, at_100);
    for (int i = 0; i < T_COUNT; i++) {
        char v[TGC_CFG_VALUE] = "";
        if (!KEY[i] || tgc_cfg_get(MOD, KEY[i], v, sizeof v) < 0) continue;
        if (CHOICE[i].names == SWITCH) { g_set[i] = v[0] == '1'; continue; }
        for (int k = 0; k < CHOICE[i].n; k++) if (!strcmp(v, CHOICE[i].names[k])) g_set[i] = k;
    }
}

static void settings_save(void) {
    const char *keys[T_COUNT], *vals[T_COUNT];
    char bad[TGC_CFG_KEY] = "";
    int n = 0, reload = 0;
    for (int i = 0; i < T_COUNT; i++) {
        if (!KEY[i]) continue;
        keys[n] = KEY[i];
        vals[n++] = CHOICE[i].names == SWITCH ? (g_set[i] ? "1" : "0") : CHOICE[i].names[g_set[i]];
    }
    if (tgc_cfg_set(MOD, n, keys, vals, &reload, bad, sizeof bad) < 0) tgc_log('W', MOD, "settings not saved %s", bad);
}

/* ---- the status file ---- */

static void status(const char *tone, const char *value, const char *detail) {
    static char last[400];
    char text[400], p[TGC_PATH_MAX];
    const char *dir = getenv("TG_RUN_DIR");
    if (!dir || !*dir) return;
    /* a reason not to run stays when the program is gone: no pid */
    int n = !strcmp(tone, "red") ? 0 : tg_status_self(text, sizeof text);
    snprintf(text + n, sizeof text - (size_t)n, "tone=%s\nvalue=%s\ndetail=%s\n", tone, value, detail);
    if (!strcmp(text, last)) return;
    if (tg_status_store(tgc_join(p, sizeof p, dir, TG_HOME_STATUS), text) == 0) snprintf(last, sizeof last, "%s", text);
}

/* ---- DJI's recorder, through ui/record.c ---- */

static struct { int64_t since, note_until; const char *note; } g_rec;     /* since: it records */

static void rec_want(int on) {
    char p[TGC_PATH_MAX];
    const char *dir = getenv("TG_RUN_DIR");
    if (dir && *dir && tgc_write_str(tgc_join(p, sizeof p, dir, RECORD_WANT), on ? "1" : "0") < 0) tgc_log('W', MOD, "recording: cannot ask for it");
    g_set[T_RECORD] = on;
}

static void rec_note(const char *s) { g_rec.note = s; g_rec.note_until = tgc_mono_ms() + 5000; }

/* 1: something to draw changed */
static int rec_step(void) {
    char p[TGC_PATH_MAX], s[64] = "";
    const char *dir = getenv("TG_RUN_DIR");
    const int64_t was = g_rec.since;
    long long since = 0;
    if (!dir || tgc_read(tgc_join(p, sizeof p, dir, RECORD_STATE), s, sizeof s) < 0) s[0] = 0;
    s[strcspn(s, "\n")] = 0;
    if (sscanf(s, "recording %lld", &since) != 1 || !g_set[T_RECORD]) since = 0;
    g_rec.since = since;
    if (g_set[T_RECORD]) {
        const char *why = !strcmp(s, "failed") ? "Not recorded: is there an SD card in the goggles?" :
            !strcmp(s, "busy") ? "Not recorded: DJI's recorder is in use" : !strcmp(s, "ended") ? "Recording ended: is the SD card full?" : NULL;
        if (why) { rec_note(why); rec_want(0); return 1; }
    }
    return was != g_rec.since;
}

static int aircraft(void) {
    char p[TGC_PATH_MAX], s[8] = "";
    const char *dir = getenv("TG_RUN_DIR");
    return dir && tgc_read(tgc_join(p, sizeof p, dir, AIRCRAFT_STATE), s, sizeof s) >= 0 && s[0] == '1';
}

/* ---- drawing ---- */

typedef struct { int x, y, w, h, rows; } view_t;

static view_t view(void) {
    if (g_set[T_VIEW]) return (view_t){ 0, 0, TG_UI_W, TG_UI_H, g_set[T_VIEW] == 1 ? TH_WIDE_ROWS : TH_N };
    return (view_t){ (TG_UI_W - TG_UI_H) / 2, 0, TG_UI_H, TG_UI_H, TH_N };
}

static void centred(tg_ui *ui, int font, int cx, int y, const char *s, uint32_t c) {
    tg_ui_text(ui, font, cx - tg_ui_text_width(ui, font, s) / 2, y, s, c);
}

#define CROSS 28                        /* how far one reaches from its middle, with its outline */
static void cross(tg_ui *ui, int x, int y, uint32_t c) {
    static const int R[4][4] = { { -26, -2, 18, 4 }, { 8, -2, 18, 4 }, { -2, -26, 4, 18 }, { -2, 8, 4, 18 } };
    for (int i = 0; i < 4; i++) tg_ui_rect(ui, x + R[i][0] - 2, y + R[i][1] - 2, R[i][2] + 4, R[i][3] + 4, 0, 0xc0000000u);
    for (int i = 0; i < 4; i++) tg_ui_rect(ui, x + R[i][0], y + R[i][1], R[i][2], R[i][3], 0, c);
}

static void mark(tg_ui *ui, const view_t *v, const th_point *p, uint32_t c) {
    const float y0 = (float)(TH_N - v->rows) / 2;
    cross(ui, v->x + (int)((p->x + 0.5f) * (float)v->w / TH_N), v->y + (int)((p->y - y0 + 0.5f) * (float)v->h / (float)v->rows), c);
}

#define BAND_H 64

/* the camera's word (th_camera), averaged; it is about 5500 to 5800 */
static float g_camera;

static int in_unit(float c) { return (int)lroundf(g_set[T_UNIT] == U_F ? c * 1.8f + 32 : c); }

static void value_text(char *t, size_t n, float raw) {
    const float steady = raw - th_drift(g_camera), c = th_celsius(steady);
    if (g_set[T_UNIT] == U_RAW) snprintf(t, n, "%.0f", steady);
    else if (c < TH_COLD) snprintf(t, n, "<%d", in_unit(TH_COLD));
    else if (c > TH_HOT) snprintf(t, n, ">%d", in_unit(TH_HOT));
    else snprintf(t, n, "%d", in_unit(c));
}

static int reading(tg_ui *ui, int x, const char *name, int value, uint32_t c) {
    char t[24];
    x += tg_ui_text(ui, TG_FONT_SMALL, x, 20, name, c) + 10;
    value_text(t, sizeof t, (float)value);
    tg_ui_text(ui, TG_FONT_STRONG, x, 13, t, C_TEXT);
    return x + 120;                     /* the next one does not move with the digits */
}

static void draw_osd(tg_ui *ui, const th_stats *s, const th_range *r, double fps, int battery) {
    char t[96];
    tg_ui_rect(ui, 0, 0, TG_UI_W, BAND_H, 0, C_BAND);
    snprintf(t, sizeof t, "%dx%d   %.0f fps", TH_N, TH_N, fps);
    int x = 36 + tg_ui_text(ui, TG_FONT_SMALL, 36, 20, t, C_DIM) + 36;
    x += tg_ui_text(ui, TG_FONT_SMALL, x, 20, th_palette_names[g_set[T_PALETTE]], C_TEXT) + 36;
    if (g_set[T_RANGE]) {
        char lo[24], hi[24];
        value_text(lo, sizeof lo, r->lo);
        value_text(hi, sizeof hi, r->hi);
        snprintf(t, sizeof t, "Locked %s to %s", lo, hi);
    } else snprintf(t, sizeof t, "Auto");
    tg_ui_text(ui, TG_FONT_SMALL, x, 20, t, g_set[T_RANGE] ? C_AMBER : C_DIM);
    x = 760;
    x = reading(ui, x, "MAX", s->max.value, C_HOT);
    x = reading(ui, x, "MIN", s->min.value, C_COLD);
    x = reading(ui, x, "MID", s->mid.value, C_DIM);
    snprintf(t, sizeof t, "%s%s", UNIT_SIGN[g_set[T_UNIT]], g_set[T_UNIT] == U_RAW ? "" : " approx.");
    tg_ui_text(ui, TG_FONT_SMALL, x, 20, t, C_DIM);
    if (g_rec.since) {
        const int sec = (int)((tgc_mono_ms() - g_rec.since) / 1000);
        tg_ui_rect(ui, 1448, 22, 20, 20, 10, C_HOT);
        snprintf(t, sizeof t, "%d:%02d", sec / 60, sec % 60);
        tg_ui_text(ui, TG_FONT_STRONG, 1478, 13, t, C_TEXT);
    }
    if (g_set[T_FREEZE]) tg_ui_text(ui, TG_FONT_SMALL, 1600, 20, "FROZEN", C_AMBER);
    if (battery >= 0) {
        snprintf(t, sizeof t, "Goggles %d%%", battery);
        tg_ui_text(ui, TG_FONT_SMALL, TG_UI_W - 36 - tg_ui_text_width(ui, TG_FONT_SMALL, t), 20, t, battery <= 20 ? C_HOT : C_DIM);
    }
}

#define TILE_W 174
#define TILE_H 116
#define GAP 12
#define PAD 16
#define BAR_W (T_COUNT * TILE_W + (T_COUNT - 1) * GAP + 2 * PAD)
#define BAR_X ((TG_UI_W - BAR_W) / 2)
#define BAR_Y (TG_UI_H - TILE_H - 2 * PAD - 36)
_Static_assert(BAR_X >= 0, "the panel fits the screen");

static void draw_panel(tg_ui *ui, int sel) {
    tg_ui_rect(ui, BAR_X, BAR_Y, BAR_W, TILE_H + 2 * PAD, 24, C_BAR);
    for (int i = 0; i < T_COUNT; i++) {
        const int x = BAR_X + PAD + i * (TILE_W + GAP), y = BAR_Y + PAD;
        tg_ui_rect(ui, x, y, TILE_W, TILE_H, 14, i == sel ? C_TILE_ON : C_TILE);
        if (i == sel) tg_ui_outline(ui, x, y, TILE_W, TILE_H, 14, 4, C_TEXT);
        centred(ui, TG_FONT_SMALL, x + TILE_W / 2, y + 16, CAPTION[i], C_DIM);
        centred(ui, TG_FONT_BODY, x + TILE_W / 2, y + 56, i == T_UNIT ? UNIT_SIGN[g_set[i]] : CHOICE[i].names[g_set[i]],
                i == T_RECORD ? C_HOT : C_TEXT);
    }
}

static void draw_note(tg_ui *ui, const char *s) {
    const int w = tg_ui_text_width(ui, TG_FONT_BODY, s) + 64;
    tg_ui_rect(ui, (TG_UI_W - w) / 2, 96, w, 76, 20, C_BAR);
    centred(ui, TG_FONT_BODY, TG_UI_W / 2, 112, s, C_AMBER);
}

static void clear(tg_ui *ui, int x0, int x1, int y0, int y1) {
    uint32_t *px = tg_ui_pixels(ui);
    for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++) px[(size_t)y * TG_UI_W + x] = 0xff000000u;
}

static void draw_waiting(tg_ui *ui, const char *why) {
    clear(ui, 0, TG_UI_W, 0, TG_UI_H);
    centred(ui, TG_FONT_TITLE, TG_UI_W / 2, 440, *why ? "The thermal camera does not start" : "Plug in the thermal camera", C_TEXT);
    centred(ui, TG_FONT_BODY, TG_UI_W / 2, 540, *why ? why : "It takes about 5 seconds to start", C_DIM);
    centred(ui, TG_FONT_SMALL, TG_UI_W / 2, 960, "BACK  close", C_DIM);
}

/* ---- */

/* As the sensor has them, with the drift. For working out the temperatures: freeze the picture on a known one */
static void log_readings(const char *when, const th_stats *s, const uint8_t *frame, int battery) {
    tgc_log('I', MOD, "%s: mid %d max %d min %d, camera %d, battery %d%%", when, s->mid.value, s->max.value, s->min.value, th_camera(frame), battery);
}

static void change(int i, int dir) { g_set[i] = (g_set[i] + dir + CHOICE[i].n) % CHOICE[i].n; }

int main(void) {
    settings_load();
    status("amber", "Opening", "");      /* before the video plane is taken: ui/hook.c finds this process by it */
    tg_ui *ui = tg_ui_open(MOD);
    if (!ui) {                          /* the toolkit has logged which */
        status("red", "Did not open", "The screen is in use: is a drone or another app on?");
        return 1;
    }
    tg_ui_key_sounds(ui);
    rec_want(0);
    static uint8_t frame[TH_FRAME_BYTES];
    static th_image im;
    static th_track track;
    static uint32_t lut[TH_LUT];
    th_stats st = { 0 };
    th_range range = { 0 };
    camera *cam = NULL;
    char why[96] = "", logged[96] = "";
    int have = 0, panel = 0, sel = 0, dirty = 1, battery = -1, lut_of = -1, bad = 0;
    const int64_t begun = tgc_mono_ms();
    int64_t last_frame = begun, last_good = begun, reopen = 0, last_key = 0, save_at = 0, next_battery = 0, next_rec = 0, next_air = 0;
    int64_t rep_at = begun, fps_at = begun, spent = 0, worst = 0, drawing = 0;
    int rep_n = 0, fps_n = 0, sides = -1;
    double fps = 0;
    size_t len = 0;                     /* of the frame in `frame`: kept to turn a frozen picture */
    for (;;) {
        const int k = tg_ui_key(ui, 4);
        int64_t now = tgc_mono_ms();
        if (k == TG_UI_EXIT || (k == TG_UI_BACK && !panel)) break;
        if (k != TG_UI_NONE) {
            int set = -1, dir = 1;
            last_key = now;
            dirty = 1;
            if (k == TG_UI_BACK) panel = 0;
            else if (!have) panel = 0;
            else if (!panel) {
                if (k == TG_UI_OK) panel = 1;
                else if (k == TG_UI_LEFT || k == TG_UI_RIGHT) { set = T_PALETTE; dir = k == TG_UI_LEFT ? -1 : 1; }
            } else if (k == TG_UI_LEFT || k == TG_UI_RIGHT) sel = (sel + (k == TG_UI_LEFT ? T_COUNT - 1 : 1)) % T_COUNT;
            else if (k == TG_UI_OK || k == TG_UI_UP || k == TG_UI_DOWN) { set = sel; dir = k == TG_UI_DOWN ? -1 : 1; }
            if (set >= 0) {
                if (set == T_RECORD) {
                    if (k != TG_UI_OK) continue;        /* not by a slip of the stick */
                    rec_want(!g_set[T_RECORD]);
                    if (g_set[T_RECORD]) { panel = 0; g_rec.note = NULL; }  /* the panel would be in the video */
                    else if (g_rec.since) rec_note("Video saved to the SD card");
                    continue;
                }
                change(set, dir);
                if (set == T_VIEW || set == T_ROTATE || set == T_MIRROR) track.valid = 0;
                if (set == T_FREEZE && g_set[T_FREEZE]) log_readings("frozen", &st, frame, battery);
                if (KEY[set]) save_at = now + SAVE_MS;
                if (set == T_ROTATE || set == T_MIRROR) th_decode(frame, len, g_set[T_ROTATE], g_set[T_MIRROR], &im);
                if (g_set[T_FREEZE] && set != T_FREEZE) {
                    th_measure(&im, view().rows, &st);
                    track.valid = 0;
                    th_steady(&track, &im, view().rows, g_set[T_MARKERS] == 2, &st);
                    if (!g_set[T_RANGE]) { range.valid = 0; th_follow(&range, &st); }
                }
            }
        }
        if (panel && now - last_key > PANEL_MS) { panel = 0; dirty = 1; }
        if (save_at && now >= save_at) { settings_save(); save_at = 0; }
        if (now >= next_rec) {
            next_rec = now + 250;
            if (rec_step()) dirty = 1;
        }
        if (now >= next_air) {          /* its picture waits for this one to go (ui/hook.c) */
            next_air = now + 20;
            if (aircraft()) { tgc_log('I', MOD, "closing: an aircraft is connected"); break; }
        }
        if (g_rec.note && now > g_rec.note_until) { g_rec.note = NULL; sides = -1; dirty = 1; }
        if (now >= next_battery) {
            int soc, charging, temp;
            next_battery = now + 10000;
            battery = tgc_battery(&soc, &charging, &temp) ? soc : -1;
        }

        if (!cam && now >= reopen) {
            char was[96];
            snprintf(was, sizeof was, "%s", why);
            cam = camera_open(why, sizeof why);
            reopen = tgc_mono_ms() + REOPEN_MS;
            if (cam) { tgc_log('I', MOD, "camera streaming"); last_frame = tgc_mono_ms(); logged[0] = 0; }
            else if (*why && strcmp(why, logged)) { tgc_log('W', MOD, "camera: %s", why); snprintf(logged, sizeof logged, "%s", why); }
            if (strcmp(was, why)) dirty = 1;
        }
        if (cam) {
            size_t n = 0;
            static uint8_t in[TH_FRAME_BYTES];
            const int r = camera_read(cam, in, sizeof in, &n);
            now = tgc_mono_ms();
            if (r > 0) {
                static th_image next;
                if (th_decode(in, n, g_set[T_ROTATE], g_set[T_MIRROR], &next) == 0) {
                    last_frame = last_good = now;
                    fps_n++;
                    if (!g_set[T_FREEZE] || !have) {
                        im = next;
                        memcpy(frame, in, len = n);
                        const float word = (float)th_camera(in), was = th_drift(g_camera);
                        const int follow = have && range.valid;
                        g_camera = have ? g_camera + (word - g_camera) * 0.05f : word;
                        /* locked colours stay with their temperatures while the camera warms up */
                        if (g_set[T_RANGE] && follow) { range.lo += th_drift(g_camera) - was; range.hi += th_drift(g_camera) - was; }
                        th_measure(&im, view().rows, &st);
                        th_steady(&track, &im, view().rows, g_set[T_MARKERS] == 2, &st);
                        if (!g_set[T_RANGE] || !range.valid) th_follow(&range, &st);
                        have = dirty = 1;
                    }
                } else if (bad++ < 5) tgc_log('W', MOD, "not a frame: %zu bytes", n);
            }
            if (r < 0 || now - last_frame > STALE_MS) {
                tgc_log('W', MOD, r < 0 ? "camera gone" : "no frames: starting the camera again");
                camera_close(cam);
                cam = NULL;
                if (g_set[T_RECORD]) { rec_want(0); if (g_rec.since) rec_note("Recording ended: the camera is gone"); g_rec.since = 0; }
                have = panel = g_set[T_FREEZE] = track.valid = 0;
                fps = 0; fps_n = 0;
                if (!g_set[T_RANGE]) range.valid = 0;
                reopen = now + REOPEN_MS;
                dirty = 1;
            }
        }
        if (now - fps_at >= 1000) { fps = fps_n * 1000.0 / (double)(now - fps_at); fps_n = 0; fps_at = now; if (have) dirty = 1; }

        if (have) status("green", "Live", "OK: settings, Left/Right: palette");
        else {                          /* last_good, not last_frame: a camera that opens but gives no picture counts as none */
            const char *tone = now - last_good > WAIT_AWAKE_MS ? "grey" : "amber";
            if (*why) status(tone, "Camera does not start", why);
            else status(tone, "Waiting", "Plug in the thermal camera");
        }

        if (!dirty) continue;
        dirty = 0;
        const int64_t t0 = tgc_mono_ms();
        if (have) {
            const view_t v = view();
            if (lut_of != g_set[T_PALETTE]) th_lut(lut_of = g_set[T_PALETTE], lut);
            /* beside the picture only the bar, the panel and the crosses at its edges change */
            const int all = sides != v.x;
            if (v.x) for (int i = 0; i < 2; i++) {
                const int x0 = i ? v.x + v.w : 0, x1 = i ? TG_UI_W : v.x;
                if (all) clear(ui, x0, x1, 0, TG_UI_H);
                else {
                    clear(ui, x0, x1, 0, BAND_H);
                    clear(ui, i ? x0 : x1 - CROSS, i ? x0 + CROSS : x1, BAND_H, BAR_Y);
                    clear(ui, x0, x1, BAR_Y, TG_UI_H);
                }
            }
            sides = v.x;
            th_draw(&im, v.rows, &range, lut, g_set[T_SMOOTH], tg_ui_pixels(ui) + v.y * TG_UI_W + v.x, TG_UI_W, v.w, v.h);
            if (g_set[T_MARKERS]) { mark(ui, &v, &st.min, C_COLD); mark(ui, &v, &st.max, C_HOT); mark(ui, &v, &st.mid, C_TEXT); }
            draw_osd(ui, &st, &range, fps, battery);
            if (panel) draw_panel(ui, sel);
        } else { draw_waiting(ui, why); sides = -1; }
        if (g_rec.note) { draw_note(ui, g_rec.note); if (have && g_set[T_VIEW] == 0) sides = -1; }
        const int64_t t_drawn = tgc_mono_ms();
        tg_ui_present(ui);
        const int64_t t1 = tgc_mono_ms();
        if (have) { spent += t1 - t0; drawing += t_drawn - t0; if (t1 - t0 > worst) worst = t1 - t0; rep_n++; }
        if (t1 - rep_at >= REPORT_MS) {
            if (rep_n) {
                tgc_log('I', MOD, "%.1f pictures/s, %.1f ms each (%.1f to draw), at most %lld", rep_n * 1000.0 / (double)(t1 - rep_at),
                        (double)spent / rep_n, (double)drawing / rep_n, (long long)worst);
                log_readings("now", &st, frame, battery);
            }
            rep_at = t1; spent = worst = drawing = 0; rep_n = 0;
        }
    }
    if (save_at) settings_save();
    rec_want(0);
    camera_close(cam);
    tg_ui_close(ui);
    return 0;
}
