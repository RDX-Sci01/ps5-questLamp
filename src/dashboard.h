/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

#define HLTB_ALMOST_MAX 3

struct hltb_dashboard {
    char recent[10];
    int played_known;
    unsigned played_minutes;
    unsigned almost_count;
    struct {
        char id[10];
        unsigned percent;
        unsigned earned;
        unsigned total;
    } almost[HLTB_ALMOST_MAX];
};

void hltb_dashboard_parse(const char *stats, const char *trophies, const char *skip_id,
                          int (*known)(const char *id), struct hltb_dashboard *out);
