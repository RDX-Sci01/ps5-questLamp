/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Writes each game's own play history to /system_tmp for the label. Read-only on the system log. */
#include "mystats.h"
#include "sqlite3.h"
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define SL2 "file:/system_data/priv/system_logger2/nobackup/database/sl2_log.db?immutable=1"
#define APPDB_MAX_BYTES (32 * 1024 * 1024)

static int put_fails, put_errno;
static char put_first[32];
#define APPDB_TITLE_MAX 512
#define DELETED_GAME_MAX 3
struct appdb_title {
    char id[10];
    char title[128];
    int installed;
};
struct deleted_game {
    char id[10];
    char title[128];
    char date[32];
    unsigned played_minutes;
};
static struct appdb_title appdb_titles[APPDB_TITLE_MAX];
static size_t appdb_title_count;
static int appdb_status_available;

static void failed(const char *id, int step) {
    if (!put_fails++) {
        put_errno = errno;
        snprintf(put_first, sizeof put_first, "%d:%s", step, id);
    }
}

/* One file for all games: /system_tmp has no room for a file per game. */
static char all[48 * 1024];
static size_t all_used;

static int put(const char *id, const char *text) {
    int n = snprintf(all + all_used, sizeof all - all_used, "@%s\n%s\n", id, text);
    if (n < 0 || (size_t)n >= sizeof all - all_used) {
        all[all_used] = 0;
        errno = ENOMEM;
        failed(id, 1);
        return 0;
    }
    all_used += (size_t)n;
    return 1;
}

static void flush_all(void) {
    const char *path = "/system_tmp/hltb-my-stats.txt";
    const char *temp = "/system_tmp/hltb-my-stats.tmp";
    FILE *f = fopen(temp, "w");
    if (!f) {
        failed("file", 2);
        return;
    }
    int bad = fwrite(all, 1, all_used, f) != all_used;
    bad |= fclose(f) != 0;
    if (bad || rename(temp, path))
        failed("file", 3);
}

static int valid_title_id(const char *id) {
    if (!id || strlen(id) != 9 ||
        (strncmp(id, "PPSA", 4) && strncmp(id, "CUSA", 4)))
        return 0;
    for (size_t i = 4; i < 9; i++)
        if (id[i] < '0' || id[i] > '9')
            return 0;
    return 1;
}

static int usable(const char *id, long long sec) {
    return sec >= 60 && valid_title_id(id);
}

static void remember_appdb_title(const char *id, const char *title, int installed) {
    if (!valid_title_id(id))
        return;
    size_t i = 0;
    while (i < appdb_title_count && strcmp(appdb_titles[i].id, id))
        i++;
    if (i == appdb_title_count) {
        if (appdb_title_count == APPDB_TITLE_MAX)
            return;
        snprintf(appdb_titles[i].id, sizeof appdb_titles[i].id, "%s", id);
        appdb_title_count++;
    }
    if (!appdb_titles[i].title[0] && title) {
        size_t n = 0;
        for (const unsigned char *p = (const unsigned char *)title;
             *p && n + 1 < sizeof appdb_titles[i].title; p++)
            if (*p >= 32 && *p != 127)
                appdb_titles[i].title[n++] = (char)*p;
        appdb_titles[i].title[n] = 0;
    }
    appdb_titles[i].installed |= installed;
}

static const struct appdb_title *find_appdb_title(const char *id) {
    for (size_t i = 0; i < appdb_title_count; i++)
        if (!strcmp(appdb_titles[i].id, id))
            return &appdb_titles[i];
    return NULL;
}

static void add_deleted(struct deleted_game games[DELETED_GAME_MAX], unsigned *count,
                        const char *id, const char *title, const char *date, long long seconds) {
    if (!title || !*title || !date || !*date)
        return;
    for (unsigned i = 0; i < *count; i++) {
        if (strcmp(games[i].id, id))
            continue;
        if (strcmp(date, games[i].date) <= 0)
            return;
        memmove(&games[i], &games[i + 1], (*count - i - 1) * sizeof games[0]);
        (*count)--;
        break;
    }
    unsigned at = 0;
    while (at < *count && strcmp(date, games[at].date) <= 0)
        at++;
    if (at >= DELETED_GAME_MAX)
        return;
    if (*count < DELETED_GAME_MAX)
        (*count)++;
    memmove(&games[at + 1], &games[at], (*count - at - 1) * sizeof games[0]);
    snprintf(games[at].id, sizeof games[at].id, "%s", id);
    snprintf(games[at].title, sizeof games[at].title, "%s", title);
    snprintf(games[at].date, sizeof games[at].date, "%.31s", date);
    games[at].played_minutes = seconds / 60 > UINT_MAX ? UINT_MAX : (unsigned)(seconds / 60);
}

static void add_recent(char ids[2][10], char dates[2][32], const char *id, const char *date) {
    if (!date || !*date)
        return;
    if (!ids[0][0] || strcmp(date, dates[0]) > 0) {
        memcpy(ids[1], ids[0], sizeof ids[1]);
        memcpy(dates[1], dates[0], sizeof dates[1]);
        snprintf(ids[0], sizeof ids[0], "%s", id);
        snprintf(dates[0], sizeof dates[0], "%.31s", date);
    } else if (strcmp(id, ids[0]) && (!ids[1][0] || strcmp(date, dates[1]) > 0)) {
        snprintf(ids[1], sizeof ids[1], "%s", id);
        snprintf(dates[1], sizeof dates[1], "%.31s", date);
    }
}

static int valid_iconinfo_table(const char *name) {
    static const char prefix[] = "tbl_iconinfo_";
    if (!name || strncmp(name, prefix, sizeof prefix - 1) || !name[sizeof prefix - 1])
        return 0;
    for (const char *p = name + sizeof prefix - 1; *p; p++)
        if ((*p < '0' || *p > '9') && (*p < 'A' || *p > 'Z') &&
            (*p < 'a' || *p > 'z') && *p != '_')
            return 0;
    return 1;
}

/* Fallback: the console's own per-game counter in app.db, read from a private copy. */
static int from_appdb(char *why, size_t cap) {
    if (!why || !cap)
        return 0;
    why[0] = 0;
    FILE *f = fopen("/system_data/priv/mms/app.db", "rb");
    long size = -1;
    unsigned char *img = NULL;
    if (f && !fseek(f, 0, SEEK_END) && (size = ftell(f)) > 100 &&
        size <= APPDB_MAX_BYTES && !fseek(f, 0, SEEK_SET))
        img = sqlite3_malloc64((sqlite3_uint64)size);
    int loaded = img && fread(img, 1, (size_t)size, f) == (size_t)size;
    if (f)
        fclose(f);
    if (!loaded) {
        sqlite3_free(img);
        snprintf(why, cap, "%s", size > APPDB_MAX_BYTES ? "app.db too large" : "cannot read app.db");
        return 0;
    }
    img[18] = img[19] = 1; /* an in-memory copy cannot use WAL */
    sqlite3 *db = NULL;
    sqlite3_stmt *t = NULL, *q = NULL;
    int written = 0, tables = 0, rows = 0;
    int opened = sqlite3_open(":memory:", &db) == SQLITE_OK;
    int deserialized = opened &&
        sqlite3_deserialize(db, "main", img, size, size,
                            SQLITE_DESERIALIZE_READONLY | SQLITE_DESERIALIZE_FREEONCLOSE) == SQLITE_OK;
    if (deserialized)
        img = NULL; /* SQLite now owns the image. */
    int prepared = deserialized &&
        sqlite3_prepare_v2(db, "SELECT name FROM sqlite_master WHERE substr(name,1,13)='tbl_iconinfo_'",
                           -1, &t, NULL) == SQLITE_OK;
    if (prepared) {
        int table_step;
        while ((table_step = sqlite3_step(t)) == SQLITE_ROW) {
            tables++;
            char sql[256];
            const char *name = (const char *)sqlite3_column_text(t, 0);
            if (!valid_iconinfo_table(name))
                continue;
            int sql_len = snprintf(sql, sizeof sql,
                                   "SELECT titleId, playedTimeOnConsole FROM \"%s\"", name);
            if (sql_len < 0 || (size_t)sql_len >= sizeof sql ||
                sqlite3_prepare_v2(db, sql, -1, &q, NULL) != SQLITE_OK) {
                snprintf(why, cap, "%s", sqlite3_errmsg(db));
                sqlite3_finalize(q);
                q = NULL;
                continue;
            }
            int row_step;
            while ((row_step = sqlite3_step(q)) == SQLITE_ROW) {
                const char *id = (const char *)sqlite3_column_text(q, 0);
                long long sec = sqlite3_column_int64(q, 1);
                if (!usable(id, sec))
                    continue;
                rows++;
                char text[64];
                snprintf(text, sizeof text, "You: %lldh %02lldm", sec / 3600, sec / 60 % 60);
                written += put(id, text);
            }
            if (row_step != SQLITE_DONE)
                snprintf(why, cap, "%s", sqlite3_errmsg(db));
            sqlite3_finalize(q);
            q = NULL;
            sql_len = snprintf(sql, sizeof sql,
                               "SELECT titleId, titleName, installStatus FROM \"%s\"", name);
            if (sql_len >= 0 && (size_t)sql_len < sizeof sql &&
                sqlite3_prepare_v2(db, sql, -1, &q, NULL) == SQLITE_OK) {
                appdb_status_available = 1;
                int title_step;
                while ((title_step = sqlite3_step(q)) == SQLITE_ROW) {
                    if (sqlite3_column_type(q, 2) == SQLITE_NULL)
                        continue;
                    const char *id = (const char *)sqlite3_column_text(q, 0);
                    const char *title = (const char *)sqlite3_column_text(q, 1);
                    /* app.db uses installStatus 2 for installed titles. */
                    int installed = sqlite3_column_int(q, 2) == 2;
                    remember_appdb_title(id, title, installed);
                }
                if (title_step != SQLITE_DONE && !why[0])
                    snprintf(why, cap, "%s", sqlite3_errmsg(db));
                sqlite3_finalize(q);
                q = NULL;
            }
        }
        if (table_step != SQLITE_DONE)
            snprintf(why, cap, "%s", sqlite3_errmsg(db));
    } else {
        snprintf(why, cap, "%s", sqlite3_errmsg(db));
    }
    if (!why[0])
        snprintf(why, cap, "tables=%d rows=%d", tables, rows);
    sqlite3_finalize(t);
    sqlite3_close(db);
    sqlite3_free(img);
    return written;
}

int hltb_mystats_export(char *why, size_t cap) {
    if (!why || !cap)
        return 0;
    sqlite3 *db = NULL;
    sqlite3_stmt *q = NULL;
    char app[160] = {0}, journal[200] = {0};
    char recent_ids[2][10] = {{0}}, recent_dates[2][32] = {{0}};
    struct deleted_game deleted[DELETED_GAME_MAX] = {0};
    unsigned deleted_count = 0;
    int written = 0, rows = 0, rc = 0;
    put_fails = put_errno = 0;
    put_first[0] = 0;
    appdb_title_count = 0;
    appdb_status_available = 0;
    memset(appdb_titles, 0, sizeof appdb_titles);
    all_used = 0;
    all[0] = 0;
    int base = from_appdb(app, sizeof app);
    const char *sql =
        "SELECT t, sum(fg), count(*), max(d), min(d), "
        "sum(CASE WHEN substr(d,1,10) >= date('now','-6 days') THEN fg ELSE 0 END) FROM (SELECT json_extract(log,'$.appTitleId') t, "
        "max(CAST(json_extract(log,'$.totalFgTime') AS INTEGER)) fg, max(created_date) d FROM tbl_log "
        "WHERE event_id='ApplicationSessionEnd' AND CASE WHEN json_valid(log) "
        "THEN json_extract(log,'$.appCategoryType') LIKE '%game%' END "
        "GROUP BY json_extract(log,'$.appSessionId'), user_id0) WHERE t IS NOT NULL GROUP BY t";
    /* Sorting in memory: the payload may have nowhere to put temporary files. */
    if (sqlite3_open_v2(SL2, &db, SQLITE_OPEN_READONLY | SQLITE_OPEN_URI, NULL) == SQLITE_OK &&
        sqlite3_exec(db, "PRAGMA temp_store=MEMORY", NULL, NULL, NULL) == SQLITE_OK &&
        sqlite3_prepare_v2(db, sql, -1, &q, NULL) == SQLITE_OK) {
        while ((rc = sqlite3_step(q)) == SQLITE_ROW) {
            const char *id = (const char *)sqlite3_column_text(q, 0);
            long long sec = sqlite3_column_int64(q, 1);
            int sessions = sqlite3_column_int(q, 2);
            const char *last = (const char *)sqlite3_column_text(q, 3);
            if (!usable(id, sec))
                continue;
            add_recent(recent_ids, recent_dates, id, last);
            const struct appdb_title *title = find_appdb_title(id);
            if (appdb_status_available && title && title->title[0] && !title->installed)
                add_deleted(deleted, &deleted_count, id, title->title, last, sec);
            rows++;
            const char *first = (const char *)sqlite3_column_text(q, 4);
            long long week = sqlite3_column_int64(q, 5), avg = sec / (sessions > 0 ? sessions : 1);
            char text[160];
            snprintf(text, sizeof text,
                     "You: %lldh %02lldm | %d session%s\nWeek %lldh %02lldm | avg %lldh %02lldm\n"
                     "Last %.10s | from %.10s",
                     sec / 3600, sec / 60 % 60, sessions, sessions == 1 ? "" : "s", week / 3600,
                     week / 60 % 60, avg / 3600, avg / 60 % 60, last ? last : "?", first ? first : "?");
            written += put(id, text);
        }
    }
    if (recent_ids[0][0]) {
        char recent[24];
        if (recent_ids[1][0])
            snprintf(recent, sizeof recent, "%s\n%s", recent_ids[0], recent_ids[1]);
        else
            snprintf(recent, sizeof recent, "%s", recent_ids[0]);
        (void)put("_RECENT", recent);
    }
    if (appdb_status_available && rc == SQLITE_DONE) {
        char deleted_text[DELETED_GAME_MAX * 180] = {0};
        size_t used = 0;
        for (unsigned i = 0; i < deleted_count; i++) {
            int n = snprintf(deleted_text + used, sizeof deleted_text - used, "%s%s\t%u\t%s",
                             i ? "\n" : "", deleted[i].id, deleted[i].played_minutes,
                             deleted[i].title);
            if (n < 0 || (size_t)n >= sizeof deleted_text - used) {
                deleted_text[0] = 0;
                break;
            }
            used += (size_t)n;
        }
        (void)put("_DELETED", deleted_text);
    }
    snprintf(journal, sizeof journal, "rc=%d rows=%d %s", rc, rows,
             rc == SQLITE_DONE ? "ok" : sqlite3_errmsg(db));
    sqlite3_finalize(q);
    sqlite3_close(db);
    flush_all();
    snprintf(why, cap, "appdb=%d (%s) journal=%d (%s) deleted=%u metadata=%d "
                       "savefail=%d errno=%d first=%s",
             base, app, written, journal, deleted_count, appdb_status_available, put_fails,
             put_errno, put_first);
    return base + written;
}
