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
#ifndef HLTB_CACHE_PATH
#define HLTB_CACHE_PATH "/user/hltb/cache.json"
#define HLTB_CACHE_DEFAULT_PATH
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
static cJSON *load(void) {
    FILE *f = fopen(HLTB_CACHE_PATH, "rb");
#ifdef HLTB_CACHE_DEFAULT_PATH
    int migrate = 0;
    if (!f && errno == ENOENT) {
        f = fopen("/system_tmp/hltb-cache.json", "rb");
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
#ifdef HLTB_CACHE_DEFAULT_PATH
    if (migrate && cJSON_IsArray(j))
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
int hltb_cache_read_state(const char *title, hltb_result *out, time_t *expires,
                          int *needs_refresh) {
    if (!title || !out)
        return -1;
    if (needs_refresh)
        *needs_refresh = 0;
    time_t now = time(NULL);
    cJSON *j = load();
    if (!j)
        return -1;
    int rc = -1;
    cJSON *row;
    cJSON_ArrayForEach(row, j) {
        cJSON *t = cJSON_GetObjectItemCaseSensitive(row, "title"),
              *at = cJSON_GetObjectItemCaseSensitive(row, "timestamp"),
              *data = cJSON_GetObjectItemCaseSensitive(row, "response"),
              *version = cJSON_GetObjectItemCaseSensitive(row, "version");
        if (cJSON_IsNumber(version) && version->valueint == 2 && cJSON_IsString(t) &&
            !strcmp(t->valuestring, title) && cJSON_IsNumber(at) &&
            at->valuedouble <= (double)now &&
            at->valuedouble > (double)now - HLTB_CACHE_TTL && cJSON_IsObject(data)) {
            char *bytes = cJSON_PrintUnformatted(data);
            if (bytes) {
                rc = hltb_parse_result(bytes, title, out);
                if (!rc) {
                    if (expires)
                        *expires = (time_t)at->valuedouble + HLTB_CACHE_TTL;
                    if (needs_refresh)
                        *needs_refresh = ((double)now - at->valuedouble) >= (double)HLTB_REFRESH_AGE;
                }
                free(bytes);
            }
            break;
        }
    }
    cJSON_Delete(j);
    return rc;
}
static int lock_cache(void) {
#ifdef HLTB_CACHE_DEFAULT_PATH
    if (mkdir("/user/hltb", 0755) && errno != EEXIST)
        return -1;
    int fd = open("/user/hltb/.lock", O_CREAT | O_RDWR, 0600);
    if (fd < 0)
        return -1;
    while (flock(fd, LOCK_EX)) {
        if (errno == EINTR)
            continue;
        int err = errno;
        close(fd);
        errno = err;
        return -1;
    }
    return fd;
#endif
    return -1;
}
static void unlock_cache(int fd) {
#ifdef HLTB_CACHE_DEFAULT_PATH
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
#ifdef HLTB_CACHE_DEFAULT_PATH
    if (lock_fd < 0)
        return -1;
#endif
    cJSON *j = load();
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
    cJSON_AddItemToArray(data, game);
    cJSON_AddItemToArray(j, row);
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
