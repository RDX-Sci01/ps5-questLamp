/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "cache.h"
#include "cJSON.h"
#include <stdio.h>
#include <errno.h>
#include <unistd.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>
struct cache_override {
    char title[501];
    hltb_result result;
    time_t timestamp;
};
struct hltb_cache_snapshot {
    cJSON *rows;
    struct cache_override *overrides;
    size_t override_count;
};
#ifndef HLTB_CACHE_PATH
#define HLTB_CACHE_PATH "/user/hltb/cache.json"
#define HLTB_CACHE_DEFAULT_PATH
#endif
#ifdef HLTB_CACHE_DEFAULT_PATH
#define HLTB_CACHE_LEGACY_PATH "/system_tmp/hltb-cache.json"
#endif
#if defined(HLTB_CACHE_DEFAULT_PATH) || defined(HLTB_CACHE_LOCK_PATH)
#include <fcntl.h>
#include <sys/file.h>
#endif
/* Persistent storage: enough for the full installed-game catalog. Never evict
 * an unexpired result to cache a newer game. Parsing memory stays bounded. */
static int save_bytes(const char *bytes) {
#ifdef HLTB_CACHE_DEFAULT_PATH
    if (mkdir("/user/hltb", 0755) && errno != EEXIST)
        return -1;
#endif
    char tmp[128];
    if (snprintf(tmp, sizeof tmp, "%s.%d.tmp", HLTB_CACHE_PATH, (int)getpid()) >= (int)sizeof tmp)
        return -1;
    FILE *f = fopen(tmp, "wb");
    if (!f)
        return -1;
    size_t n = strlen(bytes);
    int ok = fwrite(bytes, 1, n, f) == n;
    if (fflush(f) || fsync(fileno(f)))
        ok = 0;
    if (fclose(f))
        ok = 0;
    int rc = ok ? rename(tmp, HLTB_CACHE_PATH) : -1;
    if (rc) {
        int failure = errno;
        unlink(tmp);
        errno = failure;
    }
    return rc;
}
static cJSON *load(int persist_migration) {
    FILE *f = fopen(HLTB_CACHE_PATH, "rb");
#ifdef HLTB_CACHE_LEGACY_PATH
    int migrate = 0;
    if (!f && errno == ENOENT) {
        f = fopen(HLTB_CACHE_LEGACY_PATH, "rb");
        migrate = f != NULL;
    }
#endif
    if (!f)
        return errno == ENOENT ? cJSON_CreateArray() : NULL;
    char *bytes = malloc(HLTB_CACHE_BYTES + 1);
    if (!bytes) {
        fclose(f);
        return NULL;
    }
    size_t n = fread(bytes, 1, HLTB_CACHE_BYTES, f);
    int extra = fgetc(f), failed = ferror(f);
    fclose(f);
    if (extra != EOF || failed) {
        free(bytes);
        return NULL;
    }
    bytes[n] = 0;
    cJSON *j = cJSON_Parse(bytes);
#ifdef HLTB_CACHE_LEGACY_PATH
    if (persist_migration && migrate && cJSON_IsArray(j))
        (void)save_bytes(bytes);
#endif
    free(bytes);
    if (!cJSON_IsArray(j)) {
        cJSON_Delete(j);
        return NULL;
    }
    return j;
}
int hltb_cache_read(const char *title, hltb_result *out) {
    return hltb_cache_read_state(title, out, NULL, NULL);
}
int hltb_cache_read_until(const char *title, hltb_result *out, time_t *expires) {
    return hltb_cache_read_state(title, out, expires, NULL);
}
hltb_cache_snapshot *hltb_cache_snapshot_open(void) {
    hltb_cache_snapshot *snapshot = calloc(1, sizeof *snapshot);
    if (!snapshot)
        return NULL;
    snapshot->rows = load(0);
    if (!snapshot->rows) {
        free(snapshot);
        return NULL;
    }
    return snapshot;
}
void hltb_cache_snapshot_close(hltb_cache_snapshot *snapshot) {
    if (snapshot) {
        cJSON_Delete(snapshot->rows);
        free(snapshot->overrides);
        free(snapshot);
    }
}
static int read_result(const char *title, const cJSON *data, double timestamp, time_t now,
                       hltb_result *out, time_t *expires, int *needs_refresh) {
    if (timestamp > (double)now || timestamp <= (double)now - HLTB_CACHE_TTL)
        return -1;
    char *bytes = cJSON_PrintUnformatted(data);
    if (!bytes)
        return -1;
    int rc = hltb_parse_result(bytes, title, out);
    free(bytes);
    if (!rc) {
        if (expires)
            *expires = (time_t)timestamp + HLTB_CACHE_TTL;
        if (needs_refresh)
            *needs_refresh = (double)now - timestamp >= (double)HLTB_REFRESH_AGE;
    }
    return rc;
}
int hltb_cache_snapshot_read_state(const hltb_cache_snapshot *snapshot, const char *title,
                                   hltb_result *out, time_t *expires, int *needs_refresh) {
    if (!title || !out)
        return -1;
    if (needs_refresh)
        *needs_refresh = 0;
    if (!snapshot)
        return -1;
    time_t now = time(NULL);
    for (size_t i = 0; i < snapshot->override_count; i++) {
        const struct cache_override *override = &snapshot->overrides[i];
        if (!strcmp(override->title, title) &&
            override->timestamp <= now &&
            override->timestamp > now - HLTB_CACHE_TTL) {
            *out = override->result;
            if (expires)
                *expires = override->timestamp + HLTB_CACHE_TTL;
            if (needs_refresh)
                *needs_refresh = now - override->timestamp >= HLTB_REFRESH_AGE;
            return 0;
        }
    }
    int rc = -1;
    cJSON *row;
    cJSON_ArrayForEach(row, snapshot->rows) {
        cJSON *t = cJSON_GetObjectItemCaseSensitive(row, "title"),
              *at = cJSON_GetObjectItemCaseSensitive(row, "timestamp"),
              *data = cJSON_GetObjectItemCaseSensitive(row, "response"),
              *version = cJSON_GetObjectItemCaseSensitive(row, "version");
        if (cJSON_IsNumber(version) && version->valueint == 2 && cJSON_IsString(t) &&
            !strcmp(t->valuestring, title) && cJSON_IsNumber(at) && cJSON_IsObject(data)) {
            rc = read_result(title, data, at->valuedouble, now, out, expires, needs_refresh);
            if (!rc)
                break;
        }
    }
    return rc;
}
int hltb_cache_snapshot_store(hltb_cache_snapshot *snapshot, const char *title,
                              const hltb_result *result) {
    if (!snapshot || !title || strlen(title) > 500 || !result || !result->main_seconds)
        return -1;
    size_t index = 0;
    while (index < snapshot->override_count &&
           strcmp(snapshot->overrides[index].title, title))
        index++;
    if (index == snapshot->override_count) {
        if (snapshot->override_count == HLTB_CACHE_ENTRIES)
            return -1;
        struct cache_override *overrides =
            realloc(snapshot->overrides, (snapshot->override_count + 1) * sizeof *overrides);
        if (!overrides)
            return -1;
        snapshot->overrides = overrides;
        snapshot->override_count++;
    }
    struct cache_override *override = &snapshot->overrides[index];
    snprintf(override->title, sizeof override->title, "%s", title);
    override->result = *result;
    override->timestamp = time(NULL);
    return 0;
}
int hltb_cache_read_state(const char *title, hltb_result *out, time_t *expires,
                          int *needs_refresh) {
    if (!title || !out)
        return -1;
    if (needs_refresh)
        *needs_refresh = 0;
    hltb_cache_snapshot *snapshot = hltb_cache_snapshot_open();
    if (!snapshot)
        return -1;
    int rc = hltb_cache_snapshot_read_state(snapshot, title, out, expires, needs_refresh);
    hltb_cache_snapshot_close(snapshot);
    return rc;
}
static int lock_cache(void) {
#ifdef HLTB_CACHE_DEFAULT_PATH
    if (mkdir("/user/hltb", 0755) && errno != EEXIST)
        return -1;
    const char *path = "/user/hltb/.lock";
#elif defined(HLTB_CACHE_LOCK_PATH)
    const char *path = HLTB_CACHE_LOCK_PATH;
#else
    return 0;
#endif
#if defined(HLTB_CACHE_DEFAULT_PATH) || defined(HLTB_CACHE_LOCK_PATH)
    int fd = open(path, O_CREAT | O_RDWR, 0600);
    if (fd < 0)
        return -1;
    for (unsigned attempt = 0; attempt < 100; attempt++) {
        if (!flock(fd, LOCK_EX | LOCK_NB))
            return fd;
        if (errno == EINTR)
            continue;
        if (errno != EWOULDBLOCK && errno != EAGAIN) {
            int failure = errno;
            close(fd);
            errno = failure;
            return -1;
        }
        if (attempt == 99) {
            close(fd);
            errno = ETIMEDOUT;
            return -1;
        }
        usleep(10000);
    }
    close(fd);
    errno = ETIMEDOUT;
    return -1;
#endif
}
static void unlock_cache(int fd) {
#if defined(HLTB_CACHE_DEFAULT_PATH) || defined(HLTB_CACHE_LOCK_PATH)
    if (fd >= 0) {
        (void)flock(fd, LOCK_UN);
        close(fd);
    }
#else
    (void)fd;
#endif
}
int hltb_cache_write(const char *title, const hltb_result *r) {
    if (!title || !*title || strnlen(title, 501) > 500 || !r || !r->main_seconds ||
        r->game_id <= 0 ||
        !memchr(r->game_name, 0, sizeof r->game_name) ||
        !*r->game_name ||
        r->main_seconds > 315360000 || r->extra_seconds > 315360000 ||
        r->completionist_seconds > 315360000)
        return -1;
    int lock_fd = lock_cache(), rc = -1;
    if (lock_fd < 0)
        return -1;
    cJSON *j = load(1);
    if (!j)
        goto out;
    for (int i = cJSON_GetArraySize(j) - 1; i >= 0; i--) {
        cJSON *t = cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(j, i), "title");
        if (cJSON_IsString(t) && !strcmp(t->valuestring, title))
            cJSON_DeleteItemFromArray(j, i);
    }
    cJSON *row = cJSON_CreateObject();
    if (!row || !cJSON_AddNumberToObject(row, "version", 2) ||
        !cJSON_AddStringToObject(row, "title", title) ||
        !cJSON_AddNumberToObject(row, "timestamp", (double)time(NULL))) {
        cJSON_Delete(row);
        goto failed;
    }
    cJSON *response = cJSON_AddObjectToObject(row, "response");
    cJSON *data = response ? cJSON_AddArrayToObject(response, "data") : NULL;
    cJSON *game = cJSON_CreateObject();
    if (!data || !game || !cJSON_AddNumberToObject(game, "game_id", r->game_id) ||
        !cJSON_AddStringToObject(game, "game_name", r->game_name) ||
        !cJSON_AddNumberToObject(game, "comp_main", r->main_seconds) ||
        !cJSON_AddNumberToObject(game, "comp_plus", r->extra_seconds) ||
        !cJSON_AddNumberToObject(game, "comp_100", r->completionist_seconds)) {
        cJSON_Delete(game);
        cJSON_Delete(row);
        goto failed;
    }
    if (!cJSON_AddItemToArray(data, game) || !cJSON_AddItemToArray(j, row)) {
        cJSON_Delete(row);
        goto failed;
    }
    /* Remove expired records only; keep every valid record for its full TTL. */
    time_t now = time(NULL);
    for (int i = cJSON_GetArraySize(j) - 1; i >= 0; i--) {
        cJSON *at = cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(j, i), "timestamp");
        if (!cJSON_IsNumber(at) || at->valuedouble > (double)now ||
            at->valuedouble <= (double)now - HLTB_CACHE_TTL)
            cJSON_DeleteItemFromArray(j, i);
    }
    char *bytes = cJSON_PrintUnformatted(j);
    int count = cJSON_GetArraySize(j);
    cJSON_Delete(j);
    if (bytes && strlen(bytes) <= HLTB_CACHE_BYTES && count <= HLTB_CACHE_ENTRIES)
        rc = save_bytes(bytes);
    free(bytes);
    goto out;
failed:
    cJSON_Delete(j);
out:
    unlock_cache(lock_fd);
    return rc;
}
