/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "rest.h"
#include <assert.h>
#include <stdio.h>

/* Host-test stub; PS5 event flags are tested on-console. */
int hltb_rest_pending(void) { return 0; }

int main(void) {
    assert(!hltb_resume_gap(0, 500000, 0, 500000));       /* first tick */
    assert(!hltb_resume_gap(1000, 2000, 1000, 2000));     /* normal tick */
    assert(hltb_resume_gap(1000, 2000, 1000, 3600000));   /* monotonic stopped */
    assert(hltb_resume_gap(1000, 3600000, 1000, 3600000)); /* monotonic ran on */
    assert(!hltb_resume_gap(1000, 16000, 1000, 16000));   /* slow lookup */

    struct hltb_rest r = {0, 0};
    assert(!hltb_rest_step(&r, 0, 0, 1000));
    assert(hltb_rest_step(&r, 1, 0, 2000));  /* request: pause */
    assert(!hltb_rest_step(&r, 1, 1, 9000)); /* woke, flag still set */
    assert(!hltb_rest_step(&r, 1, 0, 10000));
    assert(!hltb_rest_step(&r, 0, 0, 11000));
    assert(hltb_rest_step(&r, 1, 0, 12000)); /* next request pauses again */
    assert(!hltb_rest_step(&r, 1, 0, 12000 + HLTB_REST_GIVEUP_MS));
    puts("Rest Mode wake detection and pause state passed");
    return 0;
}
