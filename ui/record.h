/* record — DJI's recorder, started and stopped for the view (record.c).
 * SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef THERMALCAM_RECORD_H
#define THERMALCAM_RECORD_H
#include "tg.h"

/* In the mod's run folder, both replaced by rename. The view writes "1" or "0"; the answer is one line: "idle",
 * "starting", "recording <CLOCK_BOOTTIME ms it began>", "ended" (DJI stopped it: a full card), "failed" or "busy" (DJI
 * records something itself). The last three stay until the view writes "0". */
#define RECORD_WANT "rec-want"
#define RECORD_STATE "rec-state"

/* Also there, from ui/hook.c: "1" while an aircraft is connected. The view then closes: it hides DJI's warnings. */
#define AIRCRAFT_STATE "aircraft"

void record_init(const tg_host *host, const tg_display_api *display, const char *run_dir);
void record_step(int view_lives);       /* the worker, about four times a second */
#endif
