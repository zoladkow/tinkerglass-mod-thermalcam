/*
 * The thermal camera through the kernel's uvcvideo driver. SPDX-License-Identifier: AGPL-3.0-or-later AND MIT
 */
#ifndef CAMERA_H
#define CAMERA_H
#include <stddef.h>
#include <stdint.h>

/* A Topdon TM033. It starts as 2bdf:0106 and comes back about 3 s later as this one, the camera. */
#define CAM_VENDOR  0x2bdf
#define CAM_PRODUCT 0x0102

typedef struct camera camera;
/* The /dev/videoN number of the camera in a /sys/class/video4linux folder, -1: not there. The goggles' own cameras
 * are in the same folder. */
int camera_find(const char *sys);
/* Finds, sets up and starts it. NULL: why says the reason, or is empty when no camera is plugged in. */
camera *camera_open(char *why, size_t n);
/* The newest frame, older ones are dropped: 1 a frame (up to cap bytes in buf, *len), 0 none yet, -1 it is gone */
int camera_read(camera *c, uint8_t *buf, size_t cap, size_t *len);
void camera_close(camera *c);
#endif
