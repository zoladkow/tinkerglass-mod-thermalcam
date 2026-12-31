/* ui/hook.c with a pretended idle manager that falls asleep, and a pretended recorder. argv: the run folder, and what the
 * recorder does: "", "refuse" (its start), "never" (begins), "late" (begins after 10 s), "stuck" (the UI thread, for 10 s) or
 * "busy". The file "drone" there is a connected aircraft; "event" holds one that DJI's UI then sends (sysmode.c). Prints the idle state on each change; "rec" with
 * the recorder's state, rate and source, on each change. The file "full" in the run folder ends a recording. */
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "tg.h"
#define EXPORT __attribute__((visibility("default")))
static int g_state = 1;
EXPORT int DuPowerManagementgIdleManager, __vmt_DuPowerManagementIdleManager;
EXPORT void *EwGetAutoObject(void *a, void *b) { (void)b; return a; }
EXPORT int MxPowerManagementIdleManager_OnGetState(void *o) { (void)o; return g_state; }
EXPORT int MxPowerManagementIdleManager_Busy(void *o) { (void)o; return 0; }
EXPORT void MxPowerManagementIdleManager_onLeaveBusy(void *o) { (void)o; g_state = 0; }
EXPORT void MxPowerManagementIdleManager_onBecomeBusy(void *o) { (void)o; g_state = 3; }
static const char *g_run, *g_how = "";
static struct { void (*fn)(void *); void *arg; } g_held[256];
static int g_nheld, g_stuck;
static int post(void (*fn)(void *), void *arg) {
    if (!g_stuck) fn(arg);
    else if (g_nheld < 256) { g_held[g_nheld].fn = fn; g_held[g_nheld++].arg = arg; }
    return 0;
}
EXPORT int DuOSDgCommonStatus, __vmt_DuOSDCommonStatus;
EXPORT int DuOSDCommonStatus_OnGetIsUavConnectedProp(void *o) {
    char p[300];
    (void)o;
    snprintf(p, sizeof p, "%s/drone", g_run);
    return access(p, F_OK) == 0;
}
static const tg_display_api D = { .ui_post = post };
static const void *get(const char *n, int v) { (void)n; (void)v; return &D; }
/* RecordManager: the handle at 0x18, the record id at 0x2c */
static int g_rec = 1, g_next, g_source, g_asked;
static uint32_t g_num = 50, g_den = 1;
static struct { char a[0x18]; void *handle; char b[0x0c]; uint32_t id; } g_rm = { .handle = &g_rec };
_Static_assert(__builtin_offsetof(__typeof__(g_rm), id) == 0x2c, "RecordManager");
EXPORT void *_ZN13RecordManager9mInstanceE = &g_rm, *_ZN19MediaServiceManager9mInstanceE = &g_source;
EXPORT void *_ZN13RecordManager11getInstanceEv(void) { return &g_rm; }
EXPORT int _ZN13RecordManager11startRecordEv(void *o) {
    (void)o;
    if (!strcmp(g_how, "refuse")) return -1;
    if (!strcmp(g_how, "late")) { g_asked = 1; return 0; }
    if (strcmp(g_how, "never")) { g_rec = 2; g_next = 3; }
    return 0;
}
EXPORT int _ZN13RecordManager10stopRecordEv(void *o) { (void)o; g_asked = 0; g_rec = 4; g_next = 1; return 0; }
EXPORT int _ZN13RecordManager11getRecStateEv(void *o) { (void)o; return g_rec; }
EXPORT int media_recorder_get_param(void *h, uint32_t *p) { (void)h; if (p[0] == 0x40) { p[12] = g_num; p[13] = g_den; } return 0; }
EXPORT int media_recorder_set_param(void *h, uint32_t *p) {
    (void)h;
    if (p[0] != 0x40 || g_rec != 1) return -1;
    g_num = p[12]; g_den = p[13];
    return 0;
}
EXPORT int _ZN19MediaServiceManager13getStreamTypeEPi(void *o, int *t) { (void)o; *t = g_source; return 0; }
EXPORT _Bool _ZN19MediaServiceManager26setStreamTypeSynchronouslyEib(void *o, int t, _Bool save) { (void)o; if (!save) g_source = t; return 1; }
static int path(int k, const char *m, char *o, int n) { (void)k; (void)m; return snprintf(o, (size_t)n, "%s", g_run); }
static void lg(char l, const char *c, const char *f, ...) { (void)l; (void)c; (void)f; }
int sysmode_scene_notify(void *client, uint16_t host, int a, int b, int c, const char *event);
static void *sender(void *arg) {
    char p[300], e[32];
    (void)arg;
    snprintf(p, sizeof p, "%s/event", g_run);
    for (;; usleep(5000)) {
        FILE *f = fopen(p, "r");
        if (!f) continue;
        const int n = fscanf(f, "%31s", e);
        fclose(f);
        if (n != 1) continue;
        unlink(p);
        printf("sent %d\n", sysmode_scene_notify(&g_rec, 0x1c00, 0, 3, 10, e));
    }
    return NULL;
}
int main(int argc, char **argv) {
    g_run = argv[1];
    if (argc > 2) g_how = argv[2];
    if (!strcmp(g_how, "busy")) g_rec = 3;
    static const tg_host h = { .mod_id = "zoladkow_thermalcam", .log = lg, .path = path, .service_get = get };
    if (tg_mod_init(&h)) return 1;
    setvbuf(stdout, NULL, _IOLBF, 0);
    puts("init");
    pthread_t t;
    pthread_create(&t, NULL, sender, NULL);
    char full[300], now[80], last[80] = "";
    snprintf(full, sizeof full, "%s/full", g_run);
    for (int was = -1, n = 0;; n++, usleep(20000)) {
        if (g_state != was) printf("%d\n", was = g_state);
        if (g_next && n % 10 == 9) { g_rec = g_next; g_next = 0; }
        if (g_asked && ++g_asked > 500) { g_asked = 0; g_rec = 3; }
        if (!strcmp(g_how, "stuck") && n < 600) g_stuck = 1;
        else if (g_stuck) { g_stuck = 0; for (int i = 0; i < g_nheld; i++) g_held[i].fn(g_held[i].arg); }
        if (g_rec == 3 && access(full, F_OK) == 0) { unlink(full); g_rec = 1; }
        snprintf(now, sizeof now, "rec %d %u/%u %d", g_rec, g_num, g_den, g_source);
        if (argc > 2 && strcmp(now, last)) { puts(now); memcpy(last, now, sizeof last); }
    }
}
