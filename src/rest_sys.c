/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Polls SystemStateMgr's event flag for the standby request, without clearing
 * it. Flag name, bit and method are from HearBridge-PS5 by X-F1REBALL-X
 * (GPL-3.0). */
#include "rest.h"
#include <stddef.h>
#include <stdint.h>

#define SSM_FLAG_NAME "SceSystemStateMgrStatus"
#define SSM_BIT_STANDBY UINT64_C(0x400)
#define EVF_WAITMODE_OR 0x02u

extern int sceKernelOpenEventFlag(void **event, const char *name);
extern int sceKernelPollEventFlag(void *event, uint64_t bits,
                                  uint32_t wait_mode, uint64_t *result);

static void *event_flag;
static int initialized;

int hltb_rest_watch_available(void) {
    if (!initialized) {
        initialized = 1;
        if (sceKernelOpenEventFlag(&event_flag, SSM_FLAG_NAME))
            event_flag = NULL;
    }
    return event_flag != NULL;
}

int hltb_rest_pending(void) {
    uint64_t result = 0;
    if (!hltb_rest_watch_available())
        return 0;

    return !sceKernelPollEventFlag(event_flag, SSM_BIT_STANDBY,
                                   EVF_WAITMODE_OR, &result) &&
           (result & SSM_BIT_STANDBY) != 0;
}
