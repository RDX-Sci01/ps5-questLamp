/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "cJSON.h"
#include "cache.h"
#include "catalog.h"
#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/file.h>
#include <time.h>
#include <unistd.h>
static void put_be16(unsigned char *p, uint16_t v) { p[0] = (unsigned char)(v >> 8); p[1] = (unsigned char)v; }
static void put_be32(unsigned char *p, uint32_t v) {
    p[0] = (unsigned char)(v >> 24); p[1] = (unsigned char)(v >> 16);
    p[2] = (unsigned char)(v >> 8); p[3] = (unsigned char)v;
}
/* Write a minimal 3-page SQLite3 DB exercising sqlite_master + tbl_contentinfo + tbl_conceptmetadata. */
static void write_test_appdb(const char *path) {
    unsigned char db[3 * 512];
    memset(db, 0, sizeof db);
    memcpy(db, "SQLite format 3\0", 16);
    put_be16(db + 16, 512);
    db[18] = 1; db[19] = 1; db[21] = 64; db[22] = 32; db[23] = 32;
    put_be32(db + 28, 3);
    /* Page 1 (sqlite_master leaf): 2 rows -> tbl_contentinfo (root=2), tbl_conceptmetadata (root=3). */
    const char *s1 = "CREATE TABLE tbl_contentinfo (titleId TEXT, titleName TEXT, conceptId INT)";
    const char *s2 = "CREATE TABLE tbl_conceptmetadata (conceptId INT, conceptName TEXT)";
    unsigned char *p1 = db;
    p1[100] = 0x0d; put_be16(p1 + 103, 2);
    unsigned off = 512;
    const char *names[2] = {"tbl_contentinfo", "tbl_conceptmetadata"};
    const char *sqls[2] = {s1, s2};
    for (int i = 0; i < 2; i++) {
        size_t nl = strlen(names[i]), sl = strlen(sqls[i]);
        unsigned char rec[256];
        size_t h = 0, d = 0;
        rec[h++] = 0; /* placeholder hdr len */
        rec[h++] = (unsigned char)(13 + 2 * 5); /* "table" */
        rec[h++] = (unsigned char)(13 + 2 * nl);
        rec[h++] = (unsigned char)(13 + 2 * nl);
        rec[h++] = 1; /* 1-byte int rootpage */
        uint64_t sst = 13 + 2 * sl;
        rec[h++] = (unsigned char)(0x80 | (sst >> 7));
        rec[h++] = (unsigned char)(sst & 0x7f);
        rec[0] = (unsigned char)h;
        d = h;
        memcpy(rec + d, "table", 5); d += 5;
        memcpy(rec + d, names[i], nl); d += nl;
        memcpy(rec + d, names[i], nl); d += nl;
        rec[d++] = (unsigned char)(i + 2);
        memcpy(rec + d, sqls[i], sl); d += sl;
        size_t cell_len = 2 + 1 + d;
        off -= (unsigned)cell_len;
        p1[off] = (unsigned char)(0x80 | (d >> 7));
        p1[off + 1] = (unsigned char)(d & 0x7f);
        p1[off + 2] = (unsigned char)(i + 1);
        memcpy(p1 + off + 3, rec, d);
        put_be16(p1 + 108 + i * 2, (uint16_t)off);
    }
    /* Page 2 (tbl_contentinfo leaf): CUSA01113 (cid=4242) + PPSA38500 (cid=10000730). */
    unsigned char *p2 = db + 512;
    p2[0] = 0x0d; put_be16(p2 + 3, 2);
    off = 512;
    const char *ids[2] = {"CUSA01113", "PPSA38500"};
    const char *tns[2] = {"Gravity Rush™", "Grand Theft Auto VI"};
    uint32_t cids[2] = {4242, 10000730};
    for (int i = 0; i < 2; i++) {
        size_t tl = strlen(tns[i]);
        unsigned char rec[128];
        rec[0] = 4; rec[1] = 13 + 2 * 9; rec[2] = (unsigned char)(13 + 2 * tl); rec[3] = 4;
        size_t d = 4;
        memcpy(rec + d, ids[i], 9); d += 9;
        memcpy(rec + d, tns[i], tl); d += tl;
        put_be32(rec + d, cids[i]); d += 4;
        off -= (unsigned)(2 + d);
        p2[off] = (unsigned char)d; p2[off + 1] = (unsigned char)(i + 1);
        memcpy(p2 + off + 2, rec, d);
        put_be16(p2 + 8 + i * 2, (uint16_t)off);
    }
    /* Page 3 (tbl_conceptmetadata leaf): cid=4242 -> "Gravity Rush Localized". */
    unsigned char *p3 = db + 1024;
    p3[0] = 0x0d; put_be16(p3 + 3, 1);
    const char *cn = "Gravity Rush Localized";
    size_t cl = strlen(cn);
    unsigned char rec[128];
    rec[0] = 3; rec[1] = 4; rec[2] = (unsigned char)(13 + 2 * cl);
    put_be32(rec + 3, 4242);
    memcpy(rec + 7, cn, cl);
    size_t d = 7 + cl;
    off = 512 - (unsigned)(2 + d);
    p3[off] = (unsigned char)d; p3[off + 1] = 1;
    memcpy(p3 + off + 2, rec, d);
    put_be16(p3 + 8, (uint16_t)off);
    FILE *f = fopen(path, "wb");
    assert(f);
    assert(fwrite(db, 1, sizeof db, f) == sizeof db);
    fclose(f);
}

int main(void) {
    char temp[] = "/tmp/hltb-storage-XXXXXX";
    assert(mkdtemp(temp));
    assert(!chdir(temp));
    hltb_result r = {.game_id = 169267,
                     .game_name = "Resident Evil Requiem",
                     .main_seconds = 39800,
                     .extra_seconds = 45000,
                     .completionist_seconds = 72000},
                out = {0};
    hltb_result invalid = r;
    memset(invalid.game_name, 'x', sizeof invalid.game_name);
    assert(hltb_cache_write("invalid", &invalid) == -1);
    invalid = r;
    invalid.game_id = 0;
    assert(hltb_cache_write("invalid", &invalid) == -1);
    assert(!mkdir("cache.lock", 0755));
    assert(hltb_cache_write("Resident Evil Requiem", &r) == -1);
    assert(!rmdir("cache.lock"));
    int lock_fd = open("cache.lock", O_CREAT | O_RDWR, 0644);
    assert(lock_fd >= 0 && !flock(lock_fd, LOCK_EX));
    assert(hltb_cache_write("Resident Evil Requiem", &r) == -1);
    assert(errno == ETIMEDOUT);
    assert(!flock(lock_fd, LOCK_UN));
    close(lock_fd);
    assert(hltb_cache_read("RESIDENT EVIL requiem", &out) == -1);
    assert(!mkdir("cache.json", 0700));
    assert(hltb_cache_write("Cannot replace unreadable cache", &r) == -1);
    assert(!rmdir("cache.json"));
    FILE *damaged = fopen("cache.json", "w");
    assert(damaged);
    fputs("{broken", damaged);
    fclose(damaged);
    assert(hltb_cache_read("RESIDENT EVIL requiem", &out) == -1);
    assert(hltb_cache_write("Cannot replace malformed cache", &r) == -1);
    damaged = fopen("cache.json", "r");
    assert(damaged);
    char damaged_bytes[16];
    size_t damaged_n = fread(damaged_bytes, 1, sizeof damaged_bytes, damaged);
    fclose(damaged);
    assert(damaged_n == 7 && !memcmp(damaged_bytes, "{broken", 7));
    char *oversized = malloc(HLTB_CACHE_BYTES + 1);
    assert(oversized);
    memset(oversized, 'x', HLTB_CACHE_BYTES + 1);
    damaged = fopen("cache.json", "wb");
    assert(damaged);
    assert(fwrite(oversized, 1, HLTB_CACHE_BYTES + 1, damaged) == HLTB_CACHE_BYTES + 1);
    fclose(damaged);
    free(oversized);
    assert(hltb_cache_write("Cannot replace oversized cache", &r) == -1);
    struct stat damaged_stat;
    assert(!stat("cache.json", &damaged_stat) &&
           damaged_stat.st_size == HLTB_CACHE_BYTES + 1);
    unlink("cache.json");
    strcpy(r.game_name, "Legacy source");
    assert(!hltb_cache_write("Legacy source", &r));
    assert(!rename("cache.json", "legacy-cache.json"));
    hltb_cache_snapshot *migration_snapshot = hltb_cache_snapshot_open();
    assert(migration_snapshot);
    assert(access("cache.json", F_OK) == -1 && errno == ENOENT);
    assert(!hltb_cache_snapshot_read_state(migration_snapshot, "Legacy source", &out, NULL, NULL));
    hltb_cache_snapshot_close(migration_snapshot);
    strcpy(r.game_name, "Migrated sibling");
    assert(!hltb_cache_write("Migrated sibling", &r));
    assert(!hltb_cache_read("Legacy source", &out));
    assert(!hltb_cache_read("Migrated sibling", &out));
    strcpy(r.game_name, "Resident Evil Requiem");
    unlink("cache.json");
    unlink("legacy-cache.json");
    assert(!hltb_cache_write("RESIDENT EVIL requiem", &r));
    assert(!hltb_cache_read("RESIDENT EVIL requiem", &out));
    assert(out.main_seconds == 39800 && out.game_id == 169267);
    assert(out.extra_seconds == 45000 && out.completionist_seconds == 72000);
    FILE *duplicate = fopen("cache.json", "w");
    assert(duplicate);
    fputs("[{\"version\":2,\"title\":\"RESIDENT EVIL requiem\",\"timestamp\":0,"
          "\"response\":{\"data\":[{\"game_id\":1,\"game_name\":\"Old\",\"comp_main\":1}]}},"
          "{\"version\":2,\"title\":\"RESIDENT EVIL requiem\",\"timestamp\":FRESH_TIMESTAMP,"
          "\"response\":{\"data\":[{\"game_id\":169267,"
          "\"game_name\":\"Resident Evil Requiem\",\"comp_main\":39800,"
          "\"comp_plus\":45000,\"comp_100\":72000}]}}]",
          duplicate);
    fclose(duplicate);
    duplicate = fopen("cache.json", "r+");
    assert(duplicate);
    char duplicate_bytes[1024];
    size_t duplicate_size = fread(duplicate_bytes, 1, sizeof duplicate_bytes - 1, duplicate);
    assert(!ferror(duplicate));
    duplicate_bytes[duplicate_size] = 0;
    char *timestamp = strstr(duplicate_bytes, "FRESH_TIMESTAMP");
    assert(timestamp);
    char timestamp_text[32];
    snprintf(timestamp_text, sizeof timestamp_text, "%lld",
             (long long)time(NULL));
    size_t placeholder_size = strlen("FRESH_TIMESTAMP");
    size_t timestamp_size = strlen(timestamp_text);
    assert(timestamp_size <= placeholder_size);
    memmove(timestamp + timestamp_size, timestamp + placeholder_size,
            strlen(timestamp + placeholder_size) + 1);
    memcpy(timestamp, timestamp_text, timestamp_size);
    assert(!ftruncate(fileno(duplicate), 0));
    rewind(duplicate);
    size_t new_size = strlen(duplicate_bytes);
    assert(fwrite(duplicate_bytes, 1, new_size, duplicate) == new_size);
    assert(!fflush(duplicate));
    fclose(duplicate);
    assert(!hltb_cache_read_state("RESIDENT EVIL requiem", &out, NULL, NULL));
    assert(out.game_id == r.game_id && out.main_seconds == r.main_seconds);
    assert(!hltb_cache_write("RESIDENT EVIL requiem", &r));
    hltb_cache_snapshot *snapshot = hltb_cache_snapshot_open();
    assert(snapshot);
    time_t snapshot_expires = 0;
    int snapshot_refresh = -1;
    assert(hltb_cache_snapshot_read_state(NULL, "RESIDENT EVIL requiem", &out, NULL,
                                          &snapshot_refresh) == -1);
    assert(snapshot_refresh == 0);
    assert(!hltb_cache_snapshot_read_state(snapshot, "RESIDENT EVIL requiem", &out,
                                           &snapshot_expires, &snapshot_refresh));
    assert(snapshot_expires > time(NULL) && snapshot_refresh == 0);
    assert(!hltb_cache_snapshot_store(snapshot, "Snapshot-only", &r));
    assert(!hltb_cache_snapshot_read_state(snapshot, "Snapshot-only", &out, NULL, NULL));
    assert(out.main_seconds == r.main_seconds);
    assert(hltb_cache_read("Snapshot-only", &out) == -1);
    hltb_cache_snapshot_close(snapshot);
    /* Keep disk values beyond the old seven-day TTL; expire exactly at 30 days. */
    for (int age = 0; age < 4; age++) {
        FILE *cf = fopen("cache.json", "r");
        assert(cf);
        char input[4096];
        size_t count = fread(input, 1, sizeof input - 1, cf);
        fclose(cf);
        input[count] = 0;
        cJSON *rows = cJSON_Parse(input);
        assert(rows);
        time_t now = time(NULL);
        int ages[] = {8 * 86400, HLTB_CACHE_TTL - 60, HLTB_CACHE_TTL, -60};
        cJSON_SetNumberValue(cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(rows, 0),
                                                           "timestamp"), now - ages[age]);
        char *output = cJSON_PrintUnformatted(rows);
        cJSON_Delete(rows);
        cf = fopen("cache.json", "w");
        assert(cf && output);
        fputs(output, cf);
        fclose(cf);
        free(output);
        time_t expires = 0;
        int needs_refresh = -1;
        int rc = hltb_cache_read_state("RESIDENT EVIL requiem", &out, &expires, &needs_refresh);
        assert(age < 2 ? rc == 0 : rc != 0);
        if (age < 2) {
            assert(expires == now - ages[age] + HLTB_CACHE_TTL);
            assert(needs_refresh == 1);
        }
    }
    /* Fresh entries (<7 days) do not need background refresh. */
    assert(!hltb_cache_write("RESIDENT EVIL requiem", &r));
    {
        int needs_refresh = -1;
        assert(!hltb_cache_read_state("RESIDENT EVIL requiem", &out, NULL, &needs_refresh));
        assert(needs_refresh == 0);
    }
    assert(!hltb_cache_write("RESIDENT EVIL requiem", &r));
    FILE *legacy = fopen("cache.json", "r");
    assert(legacy);
    char old_cache[8193];
    size_t old_n = fread(old_cache, 1, sizeof old_cache - 1, legacy);
    fclose(legacy);
    old_cache[old_n] = 0;
    cJSON *old_rows = cJSON_Parse(old_cache);
    assert(old_rows);
    cJSON_DeleteItemFromObjectCaseSensitive(cJSON_GetArrayItem(old_rows, 0), "version");
    char *legacy_bytes = cJSON_PrintUnformatted(old_rows);
    cJSON_Delete(old_rows);
    assert(legacy_bytes);
    legacy = fopen("cache.json", "w");
    assert(legacy);
    fputs(legacy_bytes, legacy);
    fclose(legacy);
    free(legacy_bytes);
    assert(hltb_cache_read("RESIDENT EVIL requiem", &out) == -1);
    assert(!hltb_cache_write("RESIDENT EVIL requiem", &r));
    assert(hltb_cache_read("Resident Evil 4", &out) == -1);
    assert(hltb_cache_write("", &r) == -1);
    strcpy(r.game_name, "");
    assert(hltb_cache_write("Empty cache name", &r) == -1);
    strcpy(r.game_name, "Resident Evil Requiem");
    const char *path = "cache.json";
    FILE *f = fopen(path, "w");
    assert(f);
    fputs("{\"title\":\"Different Game\",\"timestamp\":0,\"response\":{}}", f);
    fclose(f);
    assert(hltb_cache_read("RESIDENT EVIL requiem", &out) == -1);
    assert(hltb_cache_write("Cannot replace non-array cache", &r) == -1);
    f = fopen(path, "r");
    assert(f);
    char wrong_root[128];
    size_t wrong_root_n = fread(wrong_root, 1, sizeof wrong_root, f);
    fclose(f);
    assert(wrong_root_n == strlen("{\"title\":\"Different Game\",\"timestamp\":0,\"response\":{}}"));
    assert(!memcmp(wrong_root, "{\"title\":\"Different Game\",\"timestamp\":0,\"response\":{}}",
                   wrong_root_n));
    struct hltb_game games[2] = {
        {"PPSA31246", 10009999, "RESIDENT EVIL requiem", "Resident Evil Requiem Localized"},
        {"CUSA01113", 234567, "Gravity Rush™", ""}},
                     read[2];
    assert(!hltb_catalog_save("catalog.bin", games, 2));
    assert(hltb_catalog_read("catalog.bin", read, 2) == 2);
    assert(read[0].concept_id == 10009999 &&
           !strcmp(read[0].alias, "Resident Evil Requiem Localized"));
    assert(read[1].concept_id == 234567 && !strcmp(read[1].title, "Gravity Rush™"));
    struct hltb_game invalid_game = {"PPSA../..", 0, "Invalid", ""};
    assert(hltb_catalog_save("catalog.bin", &invalid_game, 1) == -1);
    assert(hltb_catalog_save(NULL, games, 2) == -1);
    assert(hltb_catalog_save("catalog.bin", NULL, 1) == -1);
    assert(!hltb_catalog_save("empty-catalog.bin", NULL, 0));
    assert(hltb_catalog_read("empty-catalog.bin", NULL, 0) == 0);
    assert(hltb_catalog_read(NULL, read, 2) == 0);
    assert(hltb_catalog_read("catalog.bin", NULL, 2) == 0);
    /* Malformed/missing app.db must be ignored safely without mutating entries. */
    assert(hltb_catalog_enrich_appdb("missing.db", read, 2, 2) == 2);
    FILE *bad_db = fopen("bad.db", "wb");
    assert(bad_db);
    fwrite("SQLite format 3\0\x00\x00", 1, 18, bad_db);
    fclose(bad_db);
    assert(hltb_catalog_enrich_appdb("bad.db", read, 2, 2) == 2);
    unlink("bad.db");
    /* Valid SQLite3 app.db enriches existing PS4 concept_id/alias and appends new DB titles. */
    struct hltb_game enriched[4] = {{"CUSA01113", 0, "Gravity Rush™", ""}};
    write_test_appdb("app.db");
    size_t en_count = hltb_catalog_enrich_appdb("app.db", enriched, 1, 4);
    assert(en_count == 2);
    assert(enriched[0].concept_id == 4242 &&
           !strcmp(enriched[0].alias, "Gravity Rush Localized"));
    assert(!strcmp(enriched[1].id, "PPSA38500") && enriched[1].concept_id == 10000730 &&
           !strcmp(enriched[1].title, "Grand Theft Auto VI"));
    unlink("app.db");
    assert(hltb_catalog_read("catalog.bin", read, 1) == 0);
    f = fopen("catalog.bin", "a");
    assert(f);
    fputs("trailing garbage", f);
    fclose(f);
    assert(hltb_catalog_read("catalog.bin", read, 2) == 0);
    unlink(path);
    assert(!hltb_cache_write("RESIDENT EVIL requiem", &r));
    // More than 16 valid titles must survive without eviction, within a bounded file.
    for (int i = 0; i < 40; i++) {
        char title[480];
        memset(title, 'A', 440);
        snprintf(title + 440, sizeof title - 440, " %d", i);
        strcpy(r.game_name, title);
        assert(!hltb_cache_write(title, &r));
        assert(!hltb_cache_read(title, &out));
        struct stat st;
        assert(!stat(path, &st));
        assert(st.st_size <= HLTB_CACHE_BYTES);
    }
    f = fopen(path, "r");
    assert(f);
    char bytes[HLTB_CACHE_BYTES + 1];
    size_t n = fread(bytes, 1, sizeof bytes - 1, f);
    fclose(f);
    bytes[n] = 0;
    cJSON *cache = cJSON_Parse(bytes);
    assert(cJSON_IsArray(cache));
    assert(cJSON_GetArraySize(cache) == 41);
    assert(!hltb_cache_read("RESIDENT EVIL requiem", &out));
    cJSON *latest = cJSON_GetArrayItem(cache, cJSON_GetArraySize(cache) - 1);
    cJSON *title = cJSON_GetObjectItemCaseSensitive(latest, "title");
    assert(cJSON_IsString(title));
    char expired[512];
    strcpy(expired, title->valuestring);
    cJSON_SetNumberValue(cJSON_GetObjectItemCaseSensitive(latest, "timestamp"), 0);
    char *old = cJSON_PrintUnformatted(cache);
    assert(old);
    cJSON_Delete(cache);
    f = fopen(path, "w");
    assert(f);
    fputs(old, f);
    fclose(f);
    free(old);
    assert(hltb_cache_read(expired, &out) == -1);
    /* Every catalog entry fits; a 513th record must preserve the existing file. */
    unlink(path);
    for (unsigned i = 0; i < HLTB_CACHE_ENTRIES; i++) {
        char name[32];
        snprintf(name, sizeof name, "Game %u", i);
        strcpy(r.game_name, name);
        assert(!hltb_cache_write(name, &r));
    }
    for (unsigned i = 0; i < HLTB_CACHE_ENTRIES; i++) {
        char name[32];
        snprintf(name, sizeof name, "Game %u", i);
        assert(!hltb_cache_read(name, &out));
    }
    strcpy(r.game_name, "Overflow");
    assert(hltb_cache_write("Overflow", &r) == -1);
    assert(!hltb_cache_read("Game 0", &out));
    assert(!hltb_cache_read("Game 511", &out));
    unlink(path);
    unlink("catalog.bin");
    unlink("empty-catalog.bin");
    unlink("cache.lock");
    unlink("legacy-cache.json");
    assert(!chdir("/"));
    rmdir(temp);
    puts("Cache identity, cached values, catalog round-trip and malformed storage checks passed");
}
