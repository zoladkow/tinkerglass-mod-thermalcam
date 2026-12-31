/* DJI's libsysmode_util, for hook_driver.c */
#include <stdint.h>
#include <stdio.h>
int sysmode_scene_notify(void *client, uint16_t host, int a, int b, int c, const char *event) {
    printf("event %d %d %d %d %s\n", host, a, b, c, event);
    return client ? 7 : 0;
}
