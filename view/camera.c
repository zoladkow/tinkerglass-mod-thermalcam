/*
 * See camera.h. The 344-byte v4l2_format of the Goggles N3's kernel and the way to the camera's node are from
 * GoggleCam's v4l2_capture.c (THIRD-PARTY-NOTICES):
 * Copyright (c) 2026 LAP87 and GoggleCam contributors, MIT License.
 *
 * Only standard streaming calls: the camera's vendor controls are never touched.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later AND MIT
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "camera.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include "thermal.h"

#define SYS_V4L "/sys/class/video4linux"
#define BUFS 4

/* The N3's kernel has a larger v4l2_format than the NDK, and the ioctl's number contains the size */
typedef struct {
    uint32_t type, pad;
    union { struct v4l2_pix_format pix; uint8_t raw[336]; } fmt;
} n3_format;
_Static_assert(sizeof(n3_format) == 344, "the N3's v4l2_format");
_Static_assert(offsetof(n3_format, fmt) == offsetof(struct v4l2_format, fmt), "same beginning");

struct camera {
    int fd, n;
    struct { void *at; size_t len; } buf[BUFS];
    FILE *play;                         /* PC tests: recorded frames instead */
    int64_t next;
};

static int xioctl(int fd, unsigned long req, void *arg) {
    int r;
    do r = ioctl(fd, req, arg); while (r < 0 && errno == EINTR);
    return r;
}

static long read_num(const char *dir, const char *name, int base) {
    char p[600], t[16] = "", *end;
    snprintf(p, sizeof p, "%s/%s", dir, name);
    FILE *f = fopen(p, "re");
    if (!f) return -1;
    const char *got = fgets(t, sizeof t, f);
    fclose(f);
    const long v = got ? strtol(t, &end, base) : -1;
    return got && end != t ? v : -1;
}

int camera_find(const char *sys) {
    DIR *d = opendir(sys);
    if (!d) return -1;
    int best = -1;
    for (struct dirent *e; (e = readdir(d));) {
        int id;
        char end, dir[300], p[340], drv[300];
        if (sscanf(e->d_name, "video%d%c", &id, &end) != 1) continue;
        snprintf(dir, sizeof dir, "%s/video%d", sys, id);
        snprintf(p, sizeof p, "%s/device/driver", dir);
        const ssize_t n = readlink(p, drv, sizeof drv - 1);
        if (n <= 0) continue;
        drv[n] = 0;
        const char *base = strrchr(drv, '/');
        if (strcmp(base ? base + 1 : drv, "uvcvideo") || read_num(dir, "index", 10) != 0) continue;
        /* device: the USB interface; above it the USB device */
        if (read_num(dir, "device/../idVendor", 16) != CAM_VENDOR || read_num(dir, "device/../idProduct", 16) != CAM_PRODUCT) continue;
        if (best < 0 || id < best) best = id;
    }
    closedir(d);
    return best;
}

static int64_t mono_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000LL + t.tv_nsec / 1000000;
}

static camera *fail(camera *c, char *why, size_t n, const char *what) {
    snprintf(why, n, "%s: %s", what, strerror(errno));
    camera_close(c);
    return NULL;
}

camera *camera_open(char *why, size_t n) {
    why[0] = 0;
    camera *c = calloc(1, sizeof *c);
    if (!c) return NULL;
    c->fd = -1;
#ifdef TG_HOST
    const char *rec = getenv("THERMAL_PLAY");
    if (!rec || !(c->play = fopen(rec, "re"))) { free(c); return NULL; }
    return c;
#endif
    const int id = camera_find(SYS_V4L);
    if (id < 0) { free(c); return NULL; }
    char dev[32];
    snprintf(dev, sizeof dev, "/dev/video%d", id);
    if ((c->fd = open(dev, O_RDWR | O_NONBLOCK | O_CLOEXEC)) < 0) return fail(c, why, n, dev);

    n3_format f;
    memset(&f, 0, sizeof f);
    f.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    f.fmt.pix.width = TH_N;
    f.fmt.pix.height = TH_ROWS;
    f.fmt.pix.pixelformat = V4L2_PIX_FMT_YUYV;
    f.fmt.pix.field = V4L2_FIELD_ANY;
    int r = xioctl(c->fd, _IOWR('V', 5, n3_format), &f);
    if (r < 0 && errno == ENOTTY) r = xioctl(c->fd, VIDIOC_S_FMT, &f);
    if (r < 0) return fail(c, why, n, "format");
    const struct v4l2_pix_format *px = &f.fmt.pix;
    if (px->width != TH_N || px->height != TH_ROWS || px->pixelformat != V4L2_PIX_FMT_YUYV || px->bytesperline != TH_N * 2) {
        snprintf(why, n, "the camera gives %ux%u instead of %dx%d", px->width, px->height, TH_N, TH_ROWS);
        camera_close(c);
        return NULL;
    }
    struct v4l2_requestbuffers rb = { .count = BUFS, .type = V4L2_BUF_TYPE_VIDEO_CAPTURE, .memory = V4L2_MEMORY_MMAP };
    if (xioctl(c->fd, VIDIOC_REQBUFS, &rb) < 0) return fail(c, why, n, "buffers");
    for (unsigned i = 0; i < rb.count && i < BUFS; i++) {
        struct v4l2_buffer b = { .index = i, .type = V4L2_BUF_TYPE_VIDEO_CAPTURE, .memory = V4L2_MEMORY_MMAP };
        if (xioctl(c->fd, VIDIOC_QUERYBUF, &b) < 0) return fail(c, why, n, "buffer");
        void *at = mmap(NULL, b.length, PROT_READ | PROT_WRITE, MAP_SHARED, c->fd, (off_t)b.m.offset);
        if (at == MAP_FAILED) return fail(c, why, n, "buffer memory");
        c->buf[i].at = at; c->buf[i].len = b.length;
        c->n++;
        if (xioctl(c->fd, VIDIOC_QBUF, &b) < 0) return fail(c, why, n, "queue");
    }
    enum v4l2_buf_type t = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (xioctl(c->fd, VIDIOC_STREAMON, &t) < 0) return fail(c, why, n, "start");
    return c;
}

int camera_read(camera *c, uint8_t *buf, size_t cap, size_t *len) {
    if (c->play) {                      /* round and round at the camera's 25 fps */
        const int64_t now = mono_ms();
        if (now < c->next) return 0;
        c->next = now + 40;
        if ((*len = fread(buf, 1, TH_FRAME_BYTES < cap ? TH_FRAME_BYTES : cap, c->play)) == TH_FRAME_BYTES) return 1;
        rewind(c->play);
        *len = fread(buf, 1, TH_FRAME_BYTES < cap ? TH_FRAME_BYTES : cap, c->play);
        return *len ? 1 : -1;
    }
    int got = 0;
    for (int i = 0; i < BUFS; i++) {
        struct v4l2_buffer b = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE, .memory = V4L2_MEMORY_MMAP };
        if (xioctl(c->fd, VIDIOC_DQBUF, &b) < 0) return errno == EAGAIN ? got : -1;
        if (b.index >= (unsigned)c->n) return -1;
        if (!(b.flags & V4L2_BUF_FLAG_ERROR) && b.bytesused <= c->buf[b.index].len) {
            *len = b.bytesused < cap ? b.bytesused : cap;
            memcpy(buf, c->buf[b.index].at, *len);
            got = 1;
        }
        if (xioctl(c->fd, VIDIOC_QBUF, &b) < 0) return -1;
    }
    return got;
}

void camera_close(camera *c) {
    if (!c) return;
    if (c->fd >= 0) {
        enum v4l2_buf_type t = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        xioctl(c->fd, VIDIOC_STREAMOFF, &t);
        for (int i = 0; i < c->n; i++) munmap(c->buf[i].at, c->buf[i].len);
        close(c->fd);
    }
    if (c->play) fclose(c->play);
    free(c);
}
