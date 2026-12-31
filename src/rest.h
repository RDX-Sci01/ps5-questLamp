/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Rest Mode logic, free of PS5 calls so it can be host tested. The approach
 * follows HearBridge-PS5 by X-F1REBALL-X (GPL-3.0). */
#pragma once

#include <sys/types.h>

#ifdef __cplusplus
extern "C" {
#endif

/* A gap longer than this between two ticks means the console slept. Ticks
 * around blocking network work must stay below it. */
#define HLTB_WAKE_GAP_MS 30000L
/* A rest request that never ends in sleep stops pausing work after this. */
#define HLTB_REST_GIVEUP_MS 120000L
/* A replacement ShellUI must remain stable before it is safe to attach. */
#define HLTB_SHELLUI_SETTLE_SECS 30
#define HLTB_SHELLUI_SETTLE_CLOCK_GAP_MS 5000L

/* 1 if the console slept between two ticks. The monotonic clock may or may not
 * advance during sleep, so both clocks are checked. 0,0 means first tick. */
int hltb_resume_gap(long mono_prev, long mono_now, long wall_prev, long wall_now);

struct hltb_rest {
    long pending_since;
    int ignore; /* set until the request flag clears */
};
/* 1 while background work should pause because Rest Mode is on the way. */
int hltb_rest_step(struct hltb_rest *r, int pending, int woke, long now);

struct hltb_shellui_settle {
    pid_t seen_pid;
    long wall_prev;
    int stable_seconds;
};
/* 1 once a replacement ShellUI has stayed on the same PID for 30 seconds.
 * Wall-clock jumps reset the window because they indicate sleep/wake. */
int hltb_shellui_settle_step(struct hltb_shellui_settle *s, pid_t old_pid,
                             pid_t current_pid, long wall_now);

/* PS5 only (rest_sys.c): 1 if the system has requested Rest Mode. Returns 0
 * when the event flag is not available on this firmware. */
int hltb_rest_pending(void);
int hltb_rest_watch_available(void);
/* Renderer-side gate: pauses during standby and briefly after wake. Call it
 * continuously (every worker pass), or idle time looks like a sleep. */
int hltb_rest_work_paused(void);

#ifdef __cplusplus
}
#endif
