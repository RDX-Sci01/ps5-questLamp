/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Supervisor build: event-flag monitoring belongs to the injected ShellUI. */
#include "rest.h"

int hltb_rest_watch_available(void) {
    return 0;
}

int hltb_rest_pending(void) {
    return 0;
}
