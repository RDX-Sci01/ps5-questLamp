/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Privileged background watcher: pre-fetches HLTB times on payload load, refreshes
 * entries older than 7 days, and re-exports the catalog when new games are installed. */
#include "cache.h"
#include "catalog.h"
#include "hltb.h"
#include "mystats.h"
#include "rest.h"
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define HLTB_WATCHER_PID "/system_tmp/hltb-watcher.pid"
#define HLTB_WATCHER_LOG "/system_tmp/hltb-watcher.log"
#define HLTB_WATCHER_POLL_SECS 15
#define HLTB_WATCHER_REFRESH_CHECK_SECS (6 * 3600)
#define HLTB_NEGATIVE_RETRY_SECS 86400
#define HLTB_WAKE_SYNC_DELAY_SECS 60

static FILE *wlog;

static void wlog_printf(const char *fmt, ...) {
    if (!wlog)
        return;
    if (ftell(wlog) > 6144) {
        fflush(wlog);
        if (!ftruncate(fileno(wlog), 0))
            fseek(wlog, 0, SEEK_SET);
    }
    va_list ap;
    va_start(ap, fmt);
    vfprintf(wlog, fmt, ap);
    va_end(ap);
    fflush(wlog);
}

static int write_pid_file(pid_t self) {
    char tmp[128];
    snprintf(tmp, sizeof tmp, "%s.%d.tmp", HLTB_WATCHER_PID, (int)self);
    FILE *f = fopen(tmp, "w");
    if (!f)
        return -1;
    fprintf(f, "%d\n", (int)self);
    if (fclose(f)) {
        unlink(tmp);
        return -1;
    }
    return rename(tmp, HLTB_WATCHER_PID);
}

static int watcher_active(pid_t self, pid_t shellui_pid) {
    if (access("/system_tmp/hltb-native.enable", F_OK) != 0)
        return 0;
    if (kill(shellui_pid, 0) != 0 && errno == ESRCH)
        return 0;
    FILE *f = fopen(HLTB_WATCHER_PID, "r");
    if (!f)
        return 0;
    int owner = 0;
    int got = fscanf(f, "%d", &owner);
    fclose(f);
    return got == 1 && owner == (int)self;
}

static long mono_now_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts))
        return -1;
    return ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}
static long wall_now_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_REALTIME, &ts))
        return -1;
    return ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}

static struct hltb_rest rest;
static long mono_prev, wall_prev;
static int woke_pending;
static int clocks_unavailable;

/* Call at least once between any two blocking operations. Returns 1 while work
 * should pause for Rest Mode, and latches woke_pending after a wake. */
static int rest_tick(void) {
    long mono = mono_now_ms(), wall = wall_now_ms();
    if (mono < 0 || wall < 0) {
        if (!clocks_unavailable)
            wlog_printf("rest: clock unavailable; pausing background work\n");
        clocks_unavailable = 1;
        return 1;
    }
    if (clocks_unavailable) {
        wlog_printf("rest: clock recovered\n");
        clocks_unavailable = 0;
    }
    int woke = hltb_resume_gap(mono_prev, mono, wall_prev, wall);
    if (woke) {
        wlog_printf("rest: woke, gap wall=%ldms mono=%ldms\n", wall - wall_prev, mono - mono_prev);
        woke_pending = 1;
    }
    mono_prev = mono;
    wall_prev = wall;
    return hltb_rest_step(&rest, hltb_rest_pending(), woke, mono);
}

static time_t file_mtime(const char *path) {
    struct stat st;
    return stat(path, &st) == 0 ? st.st_mtime : 0;
}

struct miss_entry {
    char id[16];
    time_t until;
};
static struct miss_entry misses[HLTB_CATALOG_MAX];
static size_t miss_count;

static int is_miss_cached(const char *id, time_t now) {
    for (size_t i = 0; i < miss_count; i++)
        if (!strcmp(misses[i].id, id))
            return now < misses[i].until;
    return 0;
}

static void record_miss(const char *id, time_t now) {
    for (size_t i = 0; i < miss_count; i++) {
        if (!strcmp(misses[i].id, id)) {
            misses[i].until = now + HLTB_NEGATIVE_RETRY_SECS;
            return;
        }
    }
    if (miss_count < HLTB_CATALOG_MAX) {
        snprintf(misses[miss_count].id, sizeof misses[miss_count].id, "%s", id);
        misses[miss_count].until = now + HLTB_NEGATIVE_RETRY_SECS;
        miss_count++;
    }
}

static int sync_all(pid_t self, pid_t shellui_pid, int reexport) {
    static struct hltb_game games[HLTB_CATALOG_MAX];
    size_t n = 0;
    if (reexport) {
        n = hltb_catalog_load(games, HLTB_CATALOG_MAX);
        if (n) {
            int rc = hltb_catalog_save("/system_tmp/hltb-catalog.bin", games, n);
            wlog_printf("catalog export count=%zu rc=%d\n", n, rc);
        }
    } else {
        n = hltb_catalog_read("/system_tmp/hltb-catalog.bin", games, HLTB_CATALOG_MAX);
        if (!n)
            n = hltb_catalog_load(games, HLTB_CATALOG_MAX);
    }
    hltb_cache_snapshot *cache = hltb_cache_snapshot_open();
    unsigned fetched = 0, skipped = 0, failed = 0, net_errors = 0;
    for (size_t i = 0; i < n; i++) {
        if (!watcher_active(self, shellui_pid)) {
            hltb_cache_snapshot_close(cache);
            return 0;
        }
        if (rest_tick()) {
            wlog_printf("rest: sync paused\n");
            hltb_cache_snapshot_close(cache);
            return 1; /* retried later */
        }
        /* Skip homebrew title IDs (PPSA99xxx). */
        if (!strncmp(games[i].id, "PPSA99", 6)) {
            skipped++;
            continue;
        }
        time_t now = time(NULL);
        if (is_miss_cached(games[i].id, now)) {
            skipped++;
            continue;
        }
        hltb_result r = {0};
        time_t exp = 0;
        int stale = 0;
        int cached = cache ? !hltb_cache_snapshot_read_state(cache, games[i].title, &r, &exp,
                                                              &stale)
                           : !hltb_cache_read_state(games[i].title, &r, &exp, &stale);
        if (cached && !stale) {
            skipped++;
            continue;
        }
        hltb_result fresh = {0};
        int rc = hltb_lookup(games[i].title, &fresh);
        if (!rc && fresh.main_seconds > 0) {
            int saved = hltb_cache_write(games[i].title, &fresh);
            if (cache)
                (void)hltb_cache_snapshot_store(cache, games[i].title, &fresh);
            wlog_printf("sync ok id=%s title=%s main=%u saved=%d stale=%d\n", games[i].id,
                        games[i].title, fresh.main_seconds, saved, stale);
            fetched++;
            net_errors = 0;
        } else {
            if (rc > 0) {
                record_miss(games[i].id, time(NULL));
                net_errors = 0;
            } else {
                net_errors++;
            }
            wlog_printf("sync miss id=%s title=%s rc=%d\n", games[i].id, games[i].title, rc);
            failed++;
            if (net_errors >= 3) {
                wlog_printf("sync abort: network unreachable\n");
                break;
            }
        }
        usleep(500000);
    }
    wlog_printf("sync pass total=%zu fetched=%u skipped=%u failed=%u\n", n, fetched, skipped,
                failed);
    hltb_cache_snapshot_close(cache);
    return net_errors >= 3;
}

void hltb_watcher_run(pid_t shellui_pid) {
    /* Close stdio so elfldr/deploy clients receive EOF right after startup output. */
    fflush(stdout);
    fflush(stderr);
    int devnull = open("/dev/null", O_RDWR);
    if (devnull >= 0) {
        dup2(devnull, 0);
        dup2(devnull, 1);
        dup2(devnull, 2);
        if (devnull > 2)
            close(devnull);
    }
    pid_t self = getpid();
    wlog = fopen(HLTB_WATCHER_LOG, "a"); /* keep history across reinjection */
    wlog_printf("watcher started pid=%d shellui=%d\n", (int)self, (int)shellui_pid);
    wlog_printf("rest: early warning %s\n",
                hltb_rest_watch_available() ? "on" : "unavailable");
    if (write_pid_file(self)) {
        wlog_printf("failed to write pid file\n");
        if (wlog)
            fclose(wlog);
        wlog = NULL;
        return;
    }
    time_t last_appdb = file_mtime("/system_data/priv/mms/app.db");
    time_t last_appmeta = file_mtime("/user/appmeta");
    time_t last_periodic = time(NULL);
    mono_prev = wall_prev = 0;
    woke_pending = 0;
    clocks_unavailable = 0;
    (void)rest_tick();
    char why[400] = {0};
    int mine = hltb_mystats_export(why, sizeof why);
    wlog_printf("own stats files=%d %s\n", mine, why);
    hltb_mytrophies_export(why, sizeof why);
    wlog_printf("own trophies %s\n", why);
    time_t last_stats = time(NULL);
    if (sync_all(self, shellui_pid, 0))
        last_periodic = time(NULL) - HLTB_WATCHER_REFRESH_CHECK_SECS + 300;
    while (watcher_active(self, shellui_pid)) {
        int paused = 0;
        for (int s = 0; s < HLTB_WATCHER_POLL_SECS; s++) {
            sleep(1);
            paused = rest_tick();
            if (!watcher_active(self, shellui_pid))
                goto out;
        }
        if (paused)
            continue;
        if (woke_pending) {
            /* Give the network time to return before refreshing. */
            woke_pending = 0;
            last_periodic =
                time(NULL) - HLTB_WATCHER_REFRESH_CHECK_SECS + HLTB_WAKE_SYNC_DELAY_SECS;
        }
        time_t cur_appdb = file_mtime("/system_data/priv/mms/app.db");
        time_t cur_appmeta = file_mtime("/user/appmeta");
        time_t now = time(NULL);
        if (now - last_stats >= 600) {
            last_stats = now;
            (void)hltb_mystats_export(why, sizeof why);
            (void)hltb_mytrophies_export(why, sizeof why);
        }
        if (cur_appdb != last_appdb || cur_appmeta != last_appmeta) {
            last_appdb = cur_appdb;
            last_appmeta = cur_appmeta;
            wlog_printf("metadata changed; rescanning\n");
            if (sync_all(self, shellui_pid, 1))
                last_periodic = time(NULL) - HLTB_WATCHER_REFRESH_CHECK_SECS + 300;
        } else if (now - last_periodic >= HLTB_WATCHER_REFRESH_CHECK_SECS) {
            last_periodic = now;
            if (sync_all(self, shellui_pid, 0))
                last_periodic = time(NULL) - HLTB_WATCHER_REFRESH_CHECK_SECS + 300;
        }
    }
out:
    wlog_printf("watcher exiting pid=%d\n", (int)self);
    if (wlog)
        fclose(wlog);
    wlog = NULL;
}
