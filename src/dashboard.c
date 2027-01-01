/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "dashboard.h"
#include <limits.h>
#include <stdio.h>
#include <string.h>

static int valid_id(const char *id, size_t len) {
    if (len != 9 || (memcmp(id, "PPSA", 4) && memcmp(id, "CUSA", 4)))
        return 0;
    for (size_t i = 4; i < len; i++)
        if (id[i] < '0' || id[i] > '9')
            return 0;
    return 1;
}

static int read_uint(const char **cursor, const char *end, unsigned *out) {
    const char *p = *cursor;
    if (p >= end || *p < '0' || *p > '9')
        return 0;
    unsigned value = 0;
    do {
        unsigned digit = (unsigned)(*p++ - '0');
        if (value > (UINT_MAX - digit) / 10)
            return 0;
        value = value * 10 + digit;
    } while (p < end && *p >= '0' && *p <= '9');
    *cursor = p;
    *out = value;
    return 1;
}

static const char *record(const char *text, const char *key, const char **end_out) {
    if (!text || !key)
        return NULL;
    char marker[24];
    int n = snprintf(marker, sizeof marker, "@%s\n", key);
    if (n < 0 || (size_t)n >= sizeof marker)
        return NULL;
    size_t len = (size_t)n;
    const char *found = NULL, *found_end = NULL;
    for (const char *at = text; (at = strstr(at, marker)) != NULL; at++) {
        if (at != text && at[-1] != '\n')
            continue;
        found = at + len;
        const char *next = strstr(found, "\n@");
        found_end = next ? next : found + strlen(found);
    }
    if (found && end_out)
        *end_out = found_end;
    return found;
}

static int usable(const char *id, const char *skip_id, int (*known)(const char *)) {
    return (!skip_id || strcmp(id, skip_id)) && known && known(id);
}

static int is_deleted(const struct hltb_dashboard *d, const char *id) {
    for (unsigned i = 0; i < d->deleted_count; i++)
        if (!strcmp(d->deleted[i].id, id))
            return 1;
    return 0;
}

static void read_deleted(const char *stats, const char *skip_id, struct hltb_dashboard *out) {
    const char *end = NULL;
    const char *at = record(stats, "_DELETED", &end);
    if (!at)
        return;
    out->deleted_known = 1;
    while (at < end && out->deleted_count < HLTB_DELETED_MAX) {
        const char *line_end = memchr(at, '\n', (size_t)(end - at));
        const char *stop = line_end ? line_end : end;
        const char *id_end = memchr(at, '\t', (size_t)(stop - at));
        const char *minutes_end =
            id_end ? memchr(id_end + 1, '\t', (size_t)(stop - id_end - 1)) : NULL;
        if (id_end && minutes_end && valid_id(at, (size_t)(id_end - at))) {
            char id[10];
            memcpy(id, at, 9);
            id[9] = 0;
            const char *minutes = id_end + 1;
            unsigned played;
            size_t title_len = (size_t)(stop - minutes_end - 1);
            const char *title = minutes_end + 1;
            if (title_len && title[title_len - 1] == '\r')
                title_len--;
            if ((!skip_id || strcmp(id, skip_id)) && !is_deleted(out, id) &&
                read_uint(&minutes, minutes_end, &played) && minutes == minutes_end &&
                title_len && title_len < sizeof out->deleted[0].title) {
                unsigned i = out->deleted_count++;
                memcpy(out->deleted[i].id, id, sizeof id);
                memcpy(out->deleted[i].title, title, title_len);
                out->deleted[i].title[title_len] = 0;
                out->deleted[i].played_minutes = played;
            }
        }
        if (!line_end)
            break;
        at = line_end + 1;
    }
}

static int played_minutes(const char *body, const char *end, unsigned *minutes) {
    static const char prefix[] = "You: ";
    if ((size_t)(end - body) < sizeof prefix - 1 ||
        memcmp(body, prefix, sizeof prefix - 1))
        return 0;
    const char *p = body + sizeof prefix - 1;
    unsigned hours, mins;
    if (!read_uint(&p, end, &hours) || p >= end || *p++ != 'h' || p >= end || *p++ != ' ' ||
        !read_uint(&p, end, &mins) || p >= end || *p++ != 'm' || mins >= 60 ||
    hours > (UINT_MAX - mins) / 60)
        return 0;
    *minutes = hours * 60 + mins;
    return 1;
}

static void rank(struct hltb_dashboard *d, const char *id, unsigned percent, unsigned earned,
                 unsigned total) {
    unsigned at = 0;
    while (at < d->almost_count && strcmp(d->almost[at].id, id))
        at++;
    if (at < d->almost_count) {
        memmove(&d->almost[at], &d->almost[at + 1],
                (d->almost_count - at - 1) * sizeof d->almost[0]);
        d->almost_count--;
    }
    if (percent >= 100 || !earned)
        return;
    for (at = 0; at < d->almost_count && d->almost[at].percent >= percent; at++) {
    }
    if (at >= HLTB_ALMOST_MAX)
        return;
    if (d->almost_count < HLTB_ALMOST_MAX)
        d->almost_count++;
    memmove(&d->almost[at + 1], &d->almost[at],
            (d->almost_count - at - 1) * sizeof d->almost[0]);
    snprintf(d->almost[at].id, sizeof d->almost[at].id, "%s", id);
    d->almost[at].percent = percent;
    d->almost[at].earned = earned;
    d->almost[at].total = total;
}

static int trophy_values(const char *body, const char *end, unsigned *earned,
                         unsigned *total, unsigned *percent) {
    static const char prefix[] = "Trophies ";
    const char *line_end = memchr(body, '\n', (size_t)(end - body));
    if (!line_end)
        line_end = end;
    if ((size_t)(line_end - body) < sizeof prefix - 1 ||
        memcmp(body, prefix, sizeof prefix - 1))
        return 0;
    const char *p = body + sizeof prefix - 1;
    if (!read_uint(&p, line_end, earned) || p >= line_end || *p++ != '/' ||
        !read_uint(&p, line_end, total) || p != line_end || !*total || *earned > *total)
        return 0;

    *percent = (unsigned)((unsigned long long)*earned * 100 / *total);
    for (const char *line = line_end < end ? line_end + 1 : end; line < end;) {
        const char *next = memchr(line, '\n', (size_t)(end - line));
        const char *stop = next ? next : end;
        static const char progress_prefix[] = "Progress ";
        if ((size_t)(stop - line) >= sizeof progress_prefix - 1 &&
            !memcmp(line, progress_prefix, sizeof progress_prefix - 1)) {
            p = line + sizeof progress_prefix - 1;
            unsigned value;
            if (read_uint(&p, stop, &value) && p < stop && *p++ == '%' &&
                p == stop && value <= 100)
                *percent = value;
            break;
        }
        if (!next)
            break;
        line = next + 1;
    }
    return 1;
}

void hltb_dashboard_parse(const char *stats, const char *trophies, const char *skip_id,
                          int (*known)(const char *id), struct hltb_dashboard *out) {
    if (!out)
        return;
    memset(out, 0, sizeof *out);
    read_deleted(stats, skip_id, out);

    const char *recent_end = NULL;
    const char *at = record(stats, "_RECENT", &recent_end);
    for (int tried = 0; at && at < recent_end && tried < 2; tried++) {
        const char *line_end = memchr(at, '\n', (size_t)(recent_end - at));
        const char *stop = line_end ? line_end : recent_end;
        size_t len = (size_t)(stop - at);
        if (len == 10 && at[9] == '\r')
            len--;
        if (valid_id(at, len)) {
            char id[10];
            memcpy(id, at, 9);
            id[9] = 0;
            if (usable(id, skip_id, known) && !is_deleted(out, id)) {
                memcpy(out->recent, id, sizeof out->recent);
                const char *body_end = NULL;
                const char *body = record(stats, id, &body_end);
                if (body)
                    out->played_known = played_minutes(body, body_end, &out->played_minutes);
                break;
            }
        }
        if (!line_end)
            break;
        at = line_end + 1;
    }

    for (at = trophies; at && *at;) {
        while (*at == '\n' || *at == '\r')
            at++;
        if (!*at)
            break;
        if (*at != '@') {
            const char *next = strstr(at, "\n@");
            at = next ? next + 1 : NULL;
            continue;
        }
        const char *header_end = strchr(at, '\n');
        if (!header_end)
            break;
        size_t id_len = (size_t)(header_end - at - 1);
        const char *body = header_end + 1;
        const char *next = strstr(body, "\n@");
        const char *end = next ? next : body + strlen(body);
        if (valid_id(at + 1, id_len)) {
            char id[10];
            memcpy(id, at + 1, 9);
            id[9] = 0;
            unsigned earned, total, percent;
            if (usable(id, skip_id, known) && !is_deleted(out, id) &&
                trophy_values(body, end, &earned, &total, &percent))
                rank(out, id, percent, earned, total);
        }
        at = next ? next + 1 : NULL;
    }
}
