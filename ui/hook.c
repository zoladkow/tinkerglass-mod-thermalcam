/*
 * Thermal Camera's part in dji_glasses: starts DJI's recorder for the view (record.c), and keeps the
 * goggles awake while the picture is on. DJI's idle manager does not
 * see the buttons an app gets: it starts its screen saver after 30 s and then sleeps, which cuts the camera's power
 * (seen with GoggleCam on 2026-12-28, N3 fw 01.00.0900).
 *
 * The way to the idle manager is the DVR Audio mod's (ui/hook.c there), which has it from the qol mod.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "record.h"
#include "tg.h"
#include "tg_status.h"
#include "tg_sym.h"

TG_MOD("zoladkow_thermalcam");

static const tg_host *H;
static const tg_display_api *g_display;
static char g_run[256], g_status[300];

enum { IDLE_ACTIVE = 0, IDLE_SCREENSAVER = 1, IDLE_BUSY = 3, IDLE_AWAY = 4 };
static struct {
    void *idle, *cls;
    void *(*object)(void *, void *);
    int (*state)(void *), (*reason)(void *);
    void (*busy)(void *), (*leave)(void *);
    int held;                           /* UI thread */
} A;

static void awake_cb(void *want) {
    if (!want && !A.held) return;
    void *o = A.object(A.idle, A.cls);
    if (!o) return;
    const int st = A.state(o);
    if (want && (st == IDLE_ACTIVE || st == IDLE_SCREENSAVER || st == IDLE_AWAY)) A.busy(o);
    else if (!want && st == IDLE_BUSY && !(A.reason(o) & 0xff)) A.leave(o);
    A.held = want != NULL;
}

static void awake_init(void) {
    A.idle = tg_sym("DuPowerManagementgIdleManager");
    A.cls = tg_sym("__vmt_DuPowerManagementIdleManager");
    *(void **)&A.object = tg_sym("EwGetAutoObject");
    *(void **)&A.state = tg_sym("MxPowerManagementIdleManager_OnGetState");
    *(void **)&A.reason = tg_sym("MxPowerManagementIdleManager_Busy");
    *(void **)&A.leave = tg_sym("MxPowerManagementIdleManager_onLeaveBusy");
    if (A.idle && A.cls && A.object && A.state && A.reason && A.leave) *(void **)&A.busy = tg_sym("MxPowerManagementIdleManager_onBecomeBusy");
}

/* the viewer lives; `awake`: and is not idle (view/main.c, status) */
static int viewer(int *awake) {
    static struct stat last;
    static tg_status s;
    const int lives = tg_status_load(g_status, &last, &s) >= 0 && s.pid > 1 && tg_status_writer_alive(&s);
    *awake = lives && s.tone != TG_TONE_GREY;
    return lives;
}

static void *worker(void *arg) {
    (void)arg;
    for (int i = 0; i < 100 && !tg_sym("DuPowerManagementgIdleManager"); i++) usleep(100000);
    awake_init();
    g_display = H->service_get(TG_SERVICE_DISPLAY, 2);
    const int can = A.busy && g_display;
    TG_LOG(H, can ? TG_INFO : TG_WARN, can ? "ready" : "cannot keep the goggles awake");
    if (!g_display) return NULL;
    record_init(H, g_display, g_run);
    for (int was = 0, n = 0;; n++, usleep(250000)) {
        int now;
        record_step(viewer(&now));
        if (!can || n % 4) continue;    /* again every second: DJI's UI may leave the state by itself */
        if (now != was) TG_LOG(H, TG_INFO, now ? "keeping the goggles awake" : "the goggles may sleep");
        if (now || was) g_display->ui_post(awake_cb, now ? (void *)1 : NULL);
        was = now;
    }
}

__attribute__((visibility("default"))) int tg_mod_init(const tg_host *host) {
    H = host;
    if (H->path(TG_PATH_KIND_RUN, NULL, g_run, sizeof g_run) <= 0) return -1;
    snprintf(g_status, sizeof g_status, "%s/" TG_HOME_STATUS, g_run);
    unlink(g_status);                   /* an earlier session's reason not to open */
    pthread_t t;
    if (pthread_create(&t, NULL, worker, NULL)) return -1;
    pthread_detach(t);
    return 0;
}
