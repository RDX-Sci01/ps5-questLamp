/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "cJSON.h"
#include "hltb.h"
#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
int main(void) {
    const char *json = "{\"data\":[{\"game_id\":1,\"game_name\":\"Elden Ring: "
                       "Nightreign\",\"comp_main\":100000},{\"game_id\":2,\"game_name\":\"ELDEN "
                       "RING™\",\"comp_main\":216464}]}";
    hltb_result r = {0};
    assert(hltb_parse_result(json, "Elden Ring", &r) == 0);
    assert(r.game_id == 2);
    assert(r.main_seconds == 216464);
    assert(hltb_parse_result(json, "Elden Ring II", &r) == 1);
    assert(hltb_parse_result("{}", "Elden Ring", &r) == -1);
    const char *dash_json =
        "{\"data\":[{\"game_id\":3,\"game_name\":\"Samson \\u2013 A Tyndalston Story\","
        "\"comp_main\":3600}]}";
    static const char *const dash_variants[] = {
        "\xe2\x80\x90", "\xe2\x80\x91", "\xe2\x80\x92", "\xe2\x80\x93",
        "\xe2\x80\x94", "\xe2\x80\x95", "\xe2\x88\x92", "\xef\xb9\x98",
        "\xef\xb9\xa3", "\xef\xbc\x8d"};
    char dash_title[128];
    for (size_t i = 0; i < sizeof dash_variants / sizeof dash_variants[0]; i++) {
        snprintf(dash_title, sizeof dash_title, "Samson %s A Tyndalston Story", dash_variants[i]);
        assert(!hltb_parse_result(dash_json, dash_title, &r));
    }
    assert(!hltb_parse_result(dash_json, "Samson - A Tyndalston Story", &r));
    assert(hltb_parse_result("{\"data\":[{\"game_id\":1,\"game_name\":\"X\",\"comp_main\":0}]}",
                             "X", &r) == 2);
    assert(hltb_parse_result("{\"data\":[{\"game_id\":1,\"game_name\":\"X\",\"comp_main\":1e300}]}",
                             "X", &r) == 2);
    char label[100];
    assert(!hltb_format_time(216464, label, sizeof label));
    assert(!strcmp(label, "Main Story: 60h 08m"));
    assert(!hltb_format_time(1800, label, sizeof label));
    assert(!strcmp(label, "Main Story: 30m"));
    assert(hltb_format_time(0, label, sizeof label) == -1);
    assert(hltb_format_time(10000, label, 5) == -1);
    assert(hltb_format_time(UINT_MAX, label, sizeof label) == 0);
    assert(hltb_format_time(10000, NULL, sizeof label) == -1);
    hltb_normalize("ignored", NULL, 1);
    hltb_normalize("ignored", label, 0);
    hltb_normalize(NULL, label, sizeof label);
    assert(!label[0]);
    {
        const char truncated[] = {(char)0xe2, 0};
        hltb_normalize(truncated, label, sizeof label);
        assert(label[0] == truncated[0] && !label[1]);
    }
    assert(!hltb_parse_result("{\"data\":[{\"game_id\":1,\"game_name\":\"X\",\"comp_main\":3600,"
                              "\"comp_plus\":7200,\"comp_100\":10800}]}",
                              "X", &r));
    assert(r.extra_seconds == 7200 && r.completionist_seconds == 10800);
    char metrics[320];
    assert(!hltb_format_metrics(&r, metrics, sizeof metrics));
    assert(!strcmp(metrics, "Main Story: 1h 00m\nMain + Extra: 2h 00m\nCompletionist: 3h 00m"));
    assert(hltb_format_metrics(&r, metrics, 8) == -1);
    assert(!hltb_parse_result("{\"data\":[{\"game_id\":1,\"game_name\":\"X\",\"comp_main\":3600,"
                              "\"comp_plus\":-1,\"comp_100\":1e300}]}",
                              "X", &r));
    assert(!r.extra_seconds && !r.completionist_seconds);
    assert(!hltb_format_metrics(&r, metrics, sizeof metrics));
    assert(strstr(metrics, "Main + Extra: N/A\nCompletionist: N/A"));
    char *body = hltb_search_body("A \"Quoted\" Game");
    assert(body);
    cJSON *root = cJSON_Parse(body);
    assert(root);
    cJSON *terms = cJSON_GetObjectItemCaseSensitive(root, "searchTerms");
    assert(cJSON_GetArraySize(terms) == 2);
    assert(!strcmp(cJSON_GetArrayItem(terms, 0)->valuestring, "Quoted"));
    assert(!strcmp(cJSON_GetArrayItem(terms, 1)->valuestring, "Game"));
    cJSON_Delete(root);
    free(body);
    /* Punctuation separates words; apostrophes and non-ASCII bytes stay. */
    body = hltb_search_body("Demon Slayer -Kimetsu no Yaiba- The Hinokami Chronicles 2");
    root = cJSON_Parse(body);
    terms = cJSON_GetObjectItemCaseSensitive(root, "searchTerms");
    assert(cJSON_GetArraySize(terms) == 8);
    assert(!strcmp(cJSON_GetArrayItem(terms, 2)->valuestring, "Kimetsu"));
    assert(!strcmp(cJSON_GetArrayItem(terms, 4)->valuestring, "Yaiba"));
    cJSON_Delete(root);
    free(body);
    body = hltb_search_body("Samson \xe2\x80\x93 A Tyndalston Story");
    root = cJSON_Parse(body);
    terms = cJSON_GetObjectItemCaseSensitive(root, "searchTerms");
    assert(cJSON_GetArraySize(terms) == 3);
    assert(!strcmp(cJSON_GetArrayItem(terms, 1)->valuestring, "Tyndalston"));
    cJSON_Delete(root);
    free(body);
    body = hltb_search_body("Marvel's Spider-Man: Pokémon");
    root = cJSON_Parse(body);
    terms = cJSON_GetObjectItemCaseSensitive(root, "searchTerms");
    assert(cJSON_GetArraySize(terms) == 4);
    assert(!strcmp(cJSON_GetArrayItem(terms, 0)->valuestring, "Marvel's"));
    assert(!strcmp(cJSON_GetArrayItem(terms, 3)->valuestring, "Pokémon"));
    cJSON_Delete(root);
    free(body);
    body = hltb_search_body("The Last Guardian™");
    assert(body);
    assert(!strstr(body, "™"));
    free(body);
    puts("HLTB parsing, title matching, request escaping and time formatting passed");
}
