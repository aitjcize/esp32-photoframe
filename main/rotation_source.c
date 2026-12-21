#include "rotation_source.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "url_util.h"

bool schedule_id_valid(const char *id)
{
    if (!id || strlen(id) != SCHEDULE_ID_LEN) {
        return false;
    }
    for (int i = 0; i < SCHEDULE_ID_LEN; i++) {
        char c = id[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
            return false;
        }
    }
    return true;
}

static bool id_taken(const schedule_t *s, int n, const char *id)
{
    for (int i = 0; i < n; i++) {
        if (strcmp(s[i].id, id) == 0) {
            return true;
        }
    }
    return false;
}

bool schedules_assign_ids(schedule_t *s, int n, uint32_t (*rand32)(void))
{
    bool changed = false;
    for (int i = 0; i < n; i++) {
        if (schedule_id_valid(s[i].id)) {
            continue;
        }
        char id[SCHEDULE_ID_LEN + 1];
        do {
            snprintf(id, sizeof(id), "%08lx", (unsigned long) rand32());
        } while (id_taken(s, n, id));
        memcpy(s[i].id, id, sizeof(id));
        changed = true;
    }
    return changed;
}

int schedules_rule_count(const schedule_t *s, int n)
{
    int total = 0;
    for (int i = 0; i < n; i++) {
        total += s[i].n_rules;
    }
    return total;
}

bool schedules_may_manage(const schedule_t *s, int n, const char *url)
{
    bool any = false;
    for (int i = 0; i < n; i++) {
        if (s[i].source == RULE_SOURCE_URL && url_same_server(s[i].url, url)) {
            if (!s[i].manage_config) {
                return false;
            }
            any = true;
        }
    }
    return any;
}

bool schedule_rule_normalize(const char *in, char *out, size_t len)
{
    size_t o = 0;
    for (const char *p = in; *p;) {
        if (isspace((unsigned char) *p)) {
            p++;
            continue;
        }
        if (o > 0) {
            if (o + 1 >= len) {
                return false;
            }
            out[o++] = ' ';
        }
        while (*p && !isspace((unsigned char) *p)) {
            if (o + 1 >= len) {
                return false;
            }
            out[o++] = *p++;
        }
    }
    if (len == 0) {
        return false;
    }
    out[o] = '\0';
    return true;
}

static bool fail(char *err, size_t err_len, const char *msg, int index)
{
    if (err && err_len) {
        snprintf(err, err_len, "Schedule %d: %s", index + 1, msg);
    }
    return false;
}

// A string field: absent leaves `dst` alone; returns false (with err) on a
// wrong type or length
static bool take_string(const cJSON *obj, const char *key, char *dst, size_t size, int index,
                        char *err, size_t err_len)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(obj, key);
    if (!item) {
        return true;
    }
    if (!cJSON_IsString(item)) {
        char msg[64];
        snprintf(msg, sizeof(msg), "%s must be a string", key);
        return fail(err, err_len, msg, index);
    }
    if (strlen(item->valuestring) >= size) {
        char msg[64];
        snprintf(msg, sizeof(msg), "%s is too long (max %u)", key, (unsigned) (size - 1));
        return fail(err, err_len, msg, index);
    }
    snprintf(dst, size, "%s", item->valuestring);
    return true;
}

static bool take_bool(const cJSON *obj, const char *key, bool *dst, int index, char *err,
                      size_t err_len)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(obj, key);
    if (!item) {
        return true;
    }
    if (!cJSON_IsBool(item)) {
        char msg[64];
        snprintf(msg, sizeof(msg), "%s must be true or false", key);
        return fail(err, err_len, msg, index);
    }
    *dst = cJSON_IsTrue(item);
    return true;
}

static bool parse_one(const cJSON *obj, const schedule_t *cur, int cur_n, schedule_t *out,
                      int index, char *err, size_t err_len)
{
    if (!cJSON_IsObject(obj)) {
        return fail(err, err_len, "must be an object", index);
    }
    const cJSON *id = cJSON_GetObjectItemCaseSensitive(obj, "id");
    const char *id_str = cJSON_IsString(id) ? id->valuestring : "";
    if (id && !cJSON_IsString(id)) {
        return fail(err, err_len, "id must be a string", index);
    }
    if (id_str[0] != '\0' && !schedule_id_valid(id_str)) {
        return fail(err, err_len, "id must be 8 lowercase hex digits", index);
    }

    memset(out, 0, sizeof(*out));
    for (int i = 0; id_str[0] != '\0' && i < cur_n; i++) {
        if (strcmp(cur[i].id, id_str) == 0) {
            *out = cur[i];
            break;
        }
    }
    snprintf(out->id, sizeof(out->id), "%s", id_str);

    const cJSON *cron = cJSON_GetObjectItemCaseSensitive(obj, "cron");
    int n_cron = cJSON_IsArray(cron) ? cJSON_GetArraySize(cron) : 0;
    if (n_cron == 0) {
        return fail(err, err_len, "needs at least one cron rule", index);
    }
    if (n_cron > SCHEDULE_MAX_RULES) {
        return fail(err, err_len, "too many cron rules", index);
    }
    out->n_rules = 0;
    const cJSON *rule;
    cJSON_ArrayForEach(rule, cron)
    {
        char *dst = out->rules[out->n_rules];
        cron_rule_t parsed;
        if (!cJSON_IsString(rule) ||
            !schedule_rule_normalize(rule->valuestring, dst, SCHEDULE_RULE_MAX_LEN) ||
            !cron_parse(dst, &parsed)) {
            return fail(err, err_len, "invalid cron rule", index);
        }
        out->n_rules++;
    }

    const cJSON *source = cJSON_GetObjectItemCaseSensitive(obj, "source");
    if (source) {
        if (cJSON_IsString(source) && strcmp(source->valuestring, "storage") == 0) {
            out->source = RULE_SOURCE_STORAGE;
        } else if (cJSON_IsString(source) && strcmp(source->valuestring, "url") == 0) {
            out->source = RULE_SOURCE_URL;
        } else {
            return fail(err, err_len, "source must be \"storage\" or \"url\"", index);
        }
    }
    const cJSON *order = cJSON_GetObjectItemCaseSensitive(obj, "order");
    if (order) {
        if (cJSON_IsString(order) && strcmp(order->valuestring, "random") == 0) {
            out->sequential = false;
        } else if (cJSON_IsString(order) && strcmp(order->valuestring, "sequential") == 0) {
            out->sequential = true;
        } else {
            return fail(err, err_len, "order must be \"random\" or \"sequential\"", index);
        }
    }
    if (!take_string(obj, "url", out->url, sizeof(out->url), index, err, err_len) ||
        !take_string(obj, "access_token", out->access_token, sizeof(out->access_token), index, err,
                     err_len) ||
        !take_string(obj, "http_header_key", out->header_key, sizeof(out->header_key), index, err,
                     err_len) ||
        !take_string(obj, "http_header_value", out->header_value, sizeof(out->header_value), index,
                     err, err_len) ||
        !take_bool(obj, "save_downloaded_images", &out->save_downloaded, index, err, err_len) ||
        !take_bool(obj, "manage_config", &out->manage_config, index, err, err_len)) {
        return false;
    }
    if (out->url[0] != '\0' && strncmp(out->url, "http://", 7) != 0 &&
        strncmp(out->url, "https://", 8) != 0) {
        return fail(err, err_len, "url must start with http:// or https://", index);
    }
    return true;
}

int schedules_from_json(const cJSON *arr, const schedule_t *cur, int cur_n, schedule_t *out,
                        int max, char *err, size_t err_len)
{
    if (err && err_len) {
        err[0] = '\0';
    }
    if (!cJSON_IsArray(arr) || cJSON_GetArraySize(arr) == 0) {
        if (err && err_len) {
            snprintf(err, err_len, "rotate_schedules must be a non-empty array");
        }
        return -1;
    }
    if (cJSON_GetArraySize(arr) > max) {
        if (err && err_len) {
            snprintf(err, err_len, "At most %d schedules", max);
        }
        return -1;
    }
    int n = 0;
    const cJSON *obj;
    cJSON_ArrayForEach(obj, arr)
    {
        if (!parse_one(obj, cur, cur_n, &out[n], n, err, err_len)) {
            return -1;
        }
        if (out[n].id[0] != '\0' && id_taken(out, n, out[n].id)) {
            fail(err, err_len, "repeats another schedule's id", n);
            return -1;
        }
        n++;
    }
    if (schedules_rule_count(out, n) > SCHEDULE_MAX_RULES) {
        if (err && err_len) {
            snprintf(err, err_len, "At most %d cron rules across all schedules",
                     SCHEDULE_MAX_RULES);
        }
        return -1;
    }
    return n;
}

// A string field into `o`; false when out of memory
static bool add_str(cJSON *o, const char *key, const char *value)
{
    return cJSON_AddStringToObject(o, key, value) != NULL;
}

cJSON *schedules_to_json(const schedule_t *s, int n, bool full)
{
    cJSON *arr = cJSON_CreateArray();
    bool ok = arr != NULL;
    for (int i = 0; ok && i < n; i++) {
        cJSON *o = cJSON_CreateObject();
        if (!o || !cJSON_AddItemToArray(arr, o)) {
            cJSON_Delete(o);
            ok = false;
            break;
        }
        ok = add_str(o, "id", s[i].id);
        cJSON *cron = ok ? cJSON_AddArrayToObject(o, "cron") : NULL;
        ok = cron != NULL;
        for (int r = 0; ok && r < s[i].n_rules; r++) {
            cJSON *rule = cJSON_CreateString(s[i].rules[r]);
            ok = rule && cJSON_AddItemToArray(cron, rule);
            if (!ok) {
                cJSON_Delete(rule);
            }
        }
        if (ok && (full || s[i].source != RULE_SOURCE_STORAGE)) {
            ok = add_str(o, "source", s[i].source == RULE_SOURCE_URL ? "url" : "storage");
        }
        if (ok && (full || s[i].sequential)) {
            ok = add_str(o, "order", s[i].sequential ? "sequential" : "random");
        }
        const struct {
            const char *key;
            const char *value;
        } strs[] = {
            {"url", s[i].url},
            {"access_token", s[i].access_token},
            {"http_header_key", s[i].header_key},
            {"http_header_value", s[i].header_value},
        };
        for (size_t k = 0; ok && k < sizeof(strs) / sizeof(strs[0]); k++) {
            if (full || strs[k].value[0] != '\0') {
                ok = add_str(o, strs[k].key, strs[k].value);
            }
        }
        if (ok && (full || s[i].save_downloaded)) {
            ok = cJSON_AddBoolToObject(o, "save_downloaded_images", s[i].save_downloaded) != NULL;
        }
        if (ok && (full || s[i].manage_config)) {
            ok = cJSON_AddBoolToObject(o, "manage_config", s[i].manage_config) != NULL;
        }
    }
    // Half a list would save schedules without some of their settings
    if (!ok) {
        cJSON_Delete(arr);
        return NULL;
    }
    return arr;
}

int schedules_latest(const schedule_t *s, int n, time_t now)
{
    cron_rule_t rules[SCHEDULE_MAX_RULES];
    int owner[SCHEDULE_MAX_RULES];
    int count = 0;
    for (int i = 0; i < n; i++) {
        for (int r = 0; r < s[i].n_rules && count < SCHEDULE_MAX_RULES; r++) {
            if (cron_parse(s[i].rules[r], &rules[count])) {
                owner[count++] = i;
            }
        }
    }
    if (count == 0) {
        return -1;
    }
    // Step back through real minutes: after a fall-back hour repeats, and a
    // skipped spring-forward hour never comes
    time_t t = now - (now % 60);
    // Two weeks: a weekly slot in an hour the clocks skip comes a week back
    for (int k = 0; k <= 14 * 24 * 60 + 60; k++, t -= 60) {
        struct tm tm;
        localtime_r(&t, &tm);
        for (int i = 0; i < count; i++) {
            if (cron_match(&rules[i], &tm)) {
                return owner[i];
            }
        }
    }
    return -1;
}

int schedules_carry_rules(schedule_t *s, int n, const char *const *rules, int n_rules)
{
    char(*old)[SCHEDULE_MAX_RULES][SCHEDULE_RULE_MAX_LEN] = malloc(sizeof(*old) * (n ? n : 1));
    int *old_n = calloc(n ? n : 1, sizeof(int));
    bool(*used)[SCHEDULE_MAX_RULES] = calloc(n ? n : 1, sizeof(*used));
    if (!old || !old_n || !used || n == 0) {
        free(old);
        free(old_n);
        free(used);
        return n == 0 ? 0 : -1;
    }
    for (int i = 0; i < n; i++) {
        memcpy(old[i], s[i].rules, sizeof(old[i]));
        old_n[i] = s[i].n_rules;
        s[i].n_rules = 0;
    }
    int unmatched[SCHEDULE_MAX_RULES];
    int n_unmatched = 0;
    for (int k = 0; k < n_rules && k < SCHEDULE_MAX_RULES; k++) {
        bool placed = false;
        for (int i = 0; i < n && !placed; i++) {
            for (int r = 0; r < old_n[i] && !placed; r++) {
                if (!used[i][r] && strcmp(old[i][r], rules[k]) == 0) {
                    used[i][r] = true;
                    snprintf(s[i].rules[s[i].n_rules++], SCHEDULE_RULE_MAX_LEN, "%s", rules[k]);
                    placed = true;
                }
            }
        }
        if (!placed) {
            unmatched[n_unmatched++] = k;
        }
    }
    // An edited rule of the first schedule stays with its settings
    for (int u = 0; u < n_unmatched; u++) {
        snprintf(s[0].rules[s[0].n_rules++], SCHEDULE_RULE_MAX_LEN, "%s", rules[unmatched[u]]);
    }
    int kept = 0;
    for (int i = 0; i < n; i++) {
        if (s[i].n_rules > 0) {
            if (kept != i) {
                s[kept] = s[i];
            }
            kept++;
        }
    }
    free(old);
    free(old_n);
    free(used);
    return kept;
}
