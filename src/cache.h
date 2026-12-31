/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include "hltb.h"
#include <time.h>
#define HLTB_CACHE_TTL (30 * 86400)
#define HLTB_REFRESH_AGE (7 * 86400)
#define HLTB_CACHE_BYTES (1024 * 1024)
#define HLTB_CACHE_ENTRIES 512
typedef struct hltb_cache_snapshot hltb_cache_snapshot;
/* Reuse one parsed cache during a catalog scan; stored results update this snapshot only. */
hltb_cache_snapshot *hltb_cache_snapshot_open(void);
void hltb_cache_snapshot_close(hltb_cache_snapshot *snapshot);
int hltb_cache_snapshot_read_state(const hltb_cache_snapshot *snapshot, const char *title,
                                   hltb_result *result, time_t *expires, int *needs_refresh);
int hltb_cache_snapshot_store(hltb_cache_snapshot *snapshot, const char *title,
                              const hltb_result *result);
int hltb_cache_read_state(const char *title, hltb_result *result, time_t *expires,
                          int *needs_refresh);
int hltb_cache_read_until(const char *title, hltb_result *result, time_t *expires);
int hltb_cache_read(const char *title, hltb_result *result);
int hltb_cache_write(const char *title, const hltb_result *result);
