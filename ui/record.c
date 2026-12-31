/*
 * DJI's media service encodes what the display shows and writes the usual DJI_nnnn.MOV to the SD card. It asks for no
 * aircraft, only DJI's Record button does: so this calls DJI's RecordManager, as the button would.
 *
 * Two things are lent and given back once the recorder is idle: its frame rate, set to the panel's 59.94 Hz (left at 50
 * the file plays too slowly), and its source, which after boot can be the aircraft's video, where no frames come from.
 * What DJI had is written down for a session after one that ended meanwhile; the recorder's state does not outlive a boot.
 *
 * After record.c of the tinkerglass mod Analog and mod/record_hook.c of GoggleCam (THIRD-PARTY-NOTICES).
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "record.h"
#include "tg_status.h"
#include "tg_sym.h"

enum { IDLE = 1, STARTING, RECORDING, STOPPING };       /* media_rec_record_status_e */
enum { SOURCE_WIRELESS = 0, SOURCE_PANEL = 1 };
#define NUM 60000u
#define DEN 1001u
#define START_MS 8000
#define STOP_AGAIN_MS 5000

/* media_rec_param (600 bytes); the server reads `mask` and the fields it names */
typedef struct { uint32_t mask, id; uint8_t pad0[0x28]; uint32_t num, den; uint8_t pad1[600 - 0x38]; } param_t;
_Static_assert(sizeof(param_t) == 600 && __builtin_offsetof(param_t, num) == 0x30, "media_rec_param");
#define PARAM_FPS (1u << 6)
enum { RM_HANDLE = 0x18, RM_ID = 0x2c };        /* RecordManager */

static const tg_host *H;
static const tg_display_api *g_display;
static struct {
    void *(*get)(void);
    int (*start)(void *), (*stop)(void *), (*state)(void *);
    void **instance, **media;
    int (*param_get)(void *, param_t *), (*param_set)(void *, param_t *), (*source_get)(void *, int *);
    _Bool (*source_set)(void *, int, _Bool);
} R;
static char g_want[300], g_state[300], g_note[300];
static struct { int rate, source; uint32_t num, den; int fails; } L;    /* lent: what DJI had */
static enum { OFF, BEGIN, ON, END, OVER } g_phase;
static int64_t g_at;
static int g_answer;                    /* the UI thread's: 0 none yet, 2 starting, 1 done, -1 refused or called off */
static int g_late, g_failed;            /* in END: a start may still show; it is reported as failed */

static int64_t now_ms(void) { struct timespec t; clock_gettime(CLOCK_BOOTTIME, &t); return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000; }

static void tell(const char *state) {
    static char last[64];
    if (strcmp(state, last) && tg_status_store(g_state, state) == 0) snprintf(last, sizeof last, "%s", state);
}

static void boot_id(char b[64]) {
    if (tg_status_read("/proc/sys/kernel/random/boot_id", b, 64) < 0) b[0] = 0;
    b[strcspn(b, "\n")] = 0;
}

static void note(void) {
    char boot[64], t[160];
    if (!L.rate && !L.source) { unlink(g_note); return; }
    boot_id(boot);
    snprintf(t, sizeof t, "%s %d %u %u %d\n", boot, L.rate, L.num, L.den, L.source);
    if (tg_status_store(g_note, t)) TG_LOG(H, TG_WARN, "recording: cannot write down DJI's settings");
}

static void note_load(void) {
    char boot[64], was[64], t[160];
    int rate, source;
    uint32_t num, den;
    if (tg_status_read(g_note, t, sizeof t) < 0) return;
    boot_id(boot);
    if (boot[0] && sscanf(t, "%63s %d %u %u %d", was, &rate, &num, &den, &source) == 5 && !strcmp(was, boot) && (!rate || den)) {
        L.rate = rate; L.num = num; L.den = den; L.source = source;
    } else unlink(g_note);
}

static int rate(void *rm, int set, uint32_t *num, uint32_t *den) {
    void *handle = *(void **)((uint8_t *)rm + RM_HANDLE);
    if (!handle || !R.param_get || !R.param_set) return -1;
    param_t p;
    memset(&p, 0, sizeof p);
    p.mask = PARAM_FPS;
    p.id = *(uint32_t *)((uint8_t *)rm + RM_ID);
    if (set) { p.num = *num; p.den = *den; }
    const int r = set ? R.param_set(handle, &p) : R.param_get(handle, &p);
    if (!set && !r) { *num = p.num; *den = p.den; }
    return r;
}

static void lend(void *rm) {
    uint32_t n = 0, d = 0, to_n = NUM, to_d = DEN;
    int from = -1, is = -1;
    void *ms = R.media ? *R.media : NULL;
    if (ms && R.source_get && R.source_set && !R.source_get(ms, &from) && from == SOURCE_WIRELESS) {
        L.source = 1;
        note();
        R.source_set(ms, SOURCE_PANEL, 0);
        R.source_get(ms, &is);
        TG_LOG(H, is == SOURCE_PANEL ? TG_INFO : TG_WARN, "recording: source %d, was %d", is, from);
    }
    if (rate(rm, 0, &n, &d) || !d) { TG_LOG(H, TG_WARN, "recording: DJI's frame rate is not known and stays"); return; }
    if ((uint64_t)n * DEN == (uint64_t)d * NUM) return;
    L.rate = 1; L.num = n; L.den = d;
    note();
    const int r = rate(rm, 1, &to_n, &to_d);
    TG_LOG(H, r ? TG_WARN : TG_INFO, "recording: frame rate %u/%u, was %u/%u: %d", to_n, to_d, n, d, r);
    L.fails = 0;
}

/* The recorder is idle. What is not ours any more (an aircraft's stream sets its own) is left alone */
static void give_back(void *rm) {
    if (!L.rate && !L.source) return;
    if (L.fails < 0) { L.fails++; return; }
    if (L.rate) {
        uint32_t n = 0, d = 0;
        int r = rate(rm, 0, &n, &d);
        if (!r && n == NUM && d == DEN) { r = rate(rm, 1, &L.num, &L.den); TG_LOG(H, r ? TG_WARN : TG_INFO, "recording: frame rate %u/%u again: %d", L.num, L.den, r); }
        if (!r) L.rate = 0;
    }
    if (L.source) {
        void *ms = R.media ? *R.media : NULL;
        int is = -1;
        if (ms && R.source_get && R.source_set && !R.source_get(ms, &is)) {
            if (is == SOURCE_PANEL) { R.source_set(ms, SOURCE_WIRELESS, 0); if (R.source_get(ms, &is)) is = SOURCE_PANEL; }
            if (is != SOURCE_PANEL) L.source = 0;
        }
    }
    if (L.rate || L.source) { if (++L.fails >= 3) { TG_LOG(H, TG_WARN, "recording: DJI's settings are not back yet"); L.fails = -40; } }
    else { L.fails = 0; note(); }
}

/* UI thread, as DJI's own button */
static void start_cb(void *rm) {
    int none = 0;
    if (!__atomic_compare_exchange_n(&g_answer, &none, 2, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) return;     /* called off */
    const int r = R.start(rm);
    TG_LOG(H, r ? TG_WARN : TG_INFO, "recording: start: %d", r);
    __atomic_store_n(&g_answer, r ? -1 : 1, __ATOMIC_RELEASE);
}
static void stop_cb(void *rm) {
    const int s = R.state(rm);
    if (s == STARTING || s == RECORDING) TG_LOG(H, TG_INFO, "recording: stop: %d", R.stop(rm));
}

static void phase(int to, const char *state) { g_phase = to; g_at = now_ms(); tell(state); }

/* `s`: idle means that the start has not shown yet, and may */
static void end(void *rm, int s, int failed) {
    g_late = s == IDLE;
    g_failed = failed;
    g_display->ui_post(stop_cb, rm);
    phase(END, failed ? "failed" : "idle");
}

void record_step(int lives) {
    char t[64] = "";
    void *rm = R.get && R.instance ? *R.instance : NULL;
    const int want = lives && tg_status_read(g_want, t, sizeof t) == 0 && t[0] == '1';
    if (!rm) { tell(want ? "failed" : "idle"); return; }
    const int s = R.state(rm);
    const int64_t in = now_ms() - g_at;
    switch (g_phase) {
    case OFF:
        if (!want) { if (s == IDLE) give_back(rm); return; }
        if (s != IDLE) { phase(OVER, "busy"); return; }
        lend(rm);
        __atomic_store_n(&g_answer, 0, __ATOMIC_RELEASE);
        phase(BEGIN, "starting");
        if (g_display->ui_post(start_cb, rm) < 0) phase(OVER, "failed");
        return;
    case BEGIN: {
        int answer = __atomic_load_n(&g_answer, __ATOMIC_ACQUIRE);
        if ((!answer || answer == 2) && in < START_MS) return;      /* not asked to stop before it was asked to start */
        if (!answer && __atomic_compare_exchange_n(&g_answer, &answer, -1, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
            TG_LOG(H, TG_WARN, "recording: DJI's UI does not answer: called off");
            answer = -1;
        }
        if (answer < 0) { phase(OVER, "failed"); return; }
        if (!want) { end(rm, s, 0); return; }
        if (s == RECORDING) {
            snprintf(t, sizeof t, "recording %lld", (long long)now_ms());
            phase(ON, t);
            TG_LOG(H, TG_INFO, "recording: runs");
        } else if (in > START_MS) {
            TG_LOG(H, TG_WARN, "recording: did not begin (state %d)", s);
            end(rm, s, 1);
        }
        return;
    }
    case ON:
        if (!want) end(rm, s, 0);
        else if (s == IDLE) { TG_LOG(H, TG_WARN, "recording: DJI ended it"); phase(OVER, "ended"); }
        return;
    case END:                           /* a start that shows late is stopped too */
        if (s == IDLE && in > (g_late ? START_MS : 1000)) { if (g_failed && want) phase(OVER, "failed"); else phase(OFF, "idle"); }
        else if (s != IDLE && in > STOP_AGAIN_MS) { g_display->ui_post(stop_cb, rm); g_at = now_ms(); }
        return;
    case OVER:
        if (s == IDLE) give_back(rm);
        if (!want) phase(OFF, "idle");
        return;
    }
}

void record_init(const tg_host *host, const tg_display_api *display, const char *run_dir) {
    char data[256];
    H = host;
    g_display = display;
    snprintf(g_want, sizeof g_want, "%s/" RECORD_WANT, run_dir);
    snprintf(g_state, sizeof g_state, "%s/" RECORD_STATE, run_dir);
    unlink(g_want);
    if (H->path(TG_PATH_KIND_DATA, NULL, data, sizeof data) <= 0) return;
    snprintf(g_note, sizeof g_note, "%s/recorder", data);
    *(void **)&R.start = tg_sym("_ZN13RecordManager11startRecordEv");
    *(void **)&R.stop = tg_sym("_ZN13RecordManager10stopRecordEv");
    *(void **)&R.state = tg_sym("_ZN13RecordManager11getRecStateEv");
    R.instance = tg_sym("_ZN13RecordManager9mInstanceE");
    *(void **)&R.param_get = tg_sym("media_recorder_get_param");
    *(void **)&R.param_set = tg_sym("media_recorder_set_param");
    R.media = tg_sym("_ZN19MediaServiceManager9mInstanceE");
    *(void **)&R.source_get = tg_sym("_ZN19MediaServiceManager13getStreamTypeEPi");
    *(void **)&R.source_set = tg_sym("_ZN19MediaServiceManager26setStreamTypeSynchronouslyEib");
    if (R.start && R.stop && R.state && R.instance) *(void **)&R.get = tg_sym("_ZN13RecordManager11getInstanceEv");
    if (!R.get) TG_LOG(H, TG_WARN, "recording: DJI's recorder was not found");
    note_load();
    tell("idle");
}
