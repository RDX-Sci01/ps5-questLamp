/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "rest.h"
#include <time.h>

int hltb_resume_gap(long mono_prev, long mono_now, long wall_prev, long wall_now) {
    if (!mono_prev && !wall_prev)
        return 0;
    long dm = mono_now - mono_prev, dw = wall_now - wall_prev;
    if (dm > HLTB_WAKE_GAP_MS)
        return 1;
    return dw > HLTB_WAKE_GAP_MS && dw - dm > HLTB_WAKE_GAP_MS;
}

int hltb_rest_step(struct hltb_rest *r, int pending, int woke, long now) {
    if (!pending) {
        r->pending_since = 0;
        r->ignore = 0;
        return 0;
    }
    if (woke)
        r->ignore = 1;
    if (r->ignore)
        return 0;
    if (!r->pending_since)
        r->pending_since = now ? now : 1;
    if (now - r->pending_since >= HLTB_REST_GIVEUP_MS) {
        r->ignore = 1;
        return 0;
    }
    return 1;
}

/*
 * Renderer-local Rest Mode monitor. This runs on the renderer's worker thread,
 * independently of the privileged watcher process.
 */
int hltb_rest_work_paused(void) {
    static struct hltb_rest state;
    static long previous_mono, previous_wall;
    static long resume_after;

    struct timespec mt, wt;
    if (clock_gettime(CLOCK_MONOTONIC, &mt) ||
        clock_gettime(CLOCK_REALTIME, &wt))
        return 1; /* Fail closed if the clocks cannot be read. */

    long mono = mt.tv_sec * 1000L + mt.tv_nsec / 1000000L;
    long wall = wt.tv_sec * 1000L + wt.tv_nsec / 1000000L;

    int woke = hltb_resume_gap(previous_mono, mono, previous_wall, wall);
    previous_mono = mono;
    previous_wall = wall;

    if (woke)
        resume_after = mono + 15000L; /* let the network return */

    int paused = hltb_rest_step(&state, hltb_rest_pending(), woke, mono);
    return paused || (resume_after && mono < resume_after);
}
