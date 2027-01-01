/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../src/dashboard.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static int known_title(const char *id) {
    static const char *const ids[] = {
        "PPSA00001", "PPSA00002", "PPSA00003", "PPSA00004", "PPSA00005", "PPSA99777"};
    for (size_t i = 0; i < sizeof ids / sizeof ids[0]; i++)
        if (!strcmp(id, ids[i]))
            return 1;
    return 0;
}

int main(void) {
    const char stats[] =
        "@PPSA00001\nYou: 1h 00m | earlier record\n"
        "@PPSA00001\nYou: 12h 30m | 3 sessions\n"
        "@PPSA00003\nYou: 3h 45m | 2 sessions\n"
        "@_RECENT\nPPSA00003\nPPSA00001\n"
        "@_DELETED\nPPSA00003\t225\tDeleted Adventure\n"
        "PPSA00006\t125\tOlder Deleted Game\n"
        "PPSA00007\t60\tThird Deleted Game\n"
        "PPSA00008\t30\tIgnored Extra Game\n";
    const char trophies[] =
        "@PPSA00001\nTrophies 4/10\nProgress 120%\n"
        "@PPSA00001\nTrophies 5/10\nProgress 40%\n"
        "@PPSA00002\nTrophies 9/10\n"
        "@PPSA00003\nTrophies 9/10\n"
        "@PPSA00004\nTrophies 1/2\n"
        "@PPSA00005\nTrophies 5/5\n"
        "@PPSA99777\nTrophies 1/2\n"
        "@PPSA99999\nTrophies 9/10\n";
    struct hltb_dashboard d;
    hltb_dashboard_parse(stats, trophies, "PPSA99777", known_title, &d);
    assert(!strcmp(d.recent, "PPSA00001") && d.played_known && d.played_minutes == 750);
    assert(d.deleted_known && d.deleted_count == HLTB_DELETED_MAX);
    assert(!strcmp(d.deleted[0].id, "PPSA00003") &&
           !strcmp(d.deleted[0].title, "Deleted Adventure") &&
           d.deleted[0].played_minutes == 225);
    assert(!strcmp(d.deleted[2].id, "PPSA00007"));
    assert(d.almost_count == 3);
    assert(!strcmp(d.almost[0].id, "PPSA00002") && d.almost[0].percent == 90);
    assert(!strcmp(d.almost[1].id, "PPSA00004") && d.almost[1].percent == 50);
    assert(!strcmp(d.almost[2].id, "PPSA00001") && d.almost[2].percent == 40);

    hltb_dashboard_parse("@PPSA00002\nYou: 1h 99m\n@_RECENT\nPPSA00001x\nPPSA00002\n",
                         NULL, "PPSA99777", known_title, &d);
    assert(!strcmp(d.recent, "PPSA00002") && !d.played_known && !d.almost_count &&
           !d.deleted_known);

    hltb_dashboard_parse("@_DELETED\nPPSA00009\t4294967296\tOverflow\n"
                         "PPSA00010\t12\t\n",
                         NULL, "PPSA99777", known_title, &d);
    assert(d.deleted_known && !d.deleted_count);

    hltb_dashboard_parse(NULL, NULL, "PPSA99777", NULL, &d);
    assert(!d.recent[0] && !d.played_known && !d.almost_count && !d.deleted_known);
    puts("Dashboard recent-game parsing and trophy ranking passed");
    return 0;
}
