/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

#define HLTB_ALMOST_MAX 3
#define HLTB_DELETED_MAX 3

struct hltb_dashboard {
    char recent[10];
    int played_known;
    unsigned played_minutes;
    unsigned almost_count;
    int deleted_known;
    unsigned deleted_count;
    struct {
        char id[10];
        unsigned percent;
        unsigned earned;
        unsigned total;
    } almost[HLTB_ALMOST_MAX];
    struct {
        char id[10];
        char title[128];
        unsigned played_minutes;
    } deleted[HLTB_DELETED_MAX];
};

void hltb_dashboard_parse(const char *stats, const char *trophies, const char *skip_id,
                          int (*known)(const char *id), struct hltb_dashboard *out);
