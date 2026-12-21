#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

#include "cJSON.h"
#include "cron.h"

// The rotation schedules (#180): each has its rules and everything about where
// its pictures come from. Kept free of ESP-IDF headers so it is host-tested.

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    RULE_SOURCE_STORAGE = 0,
    RULE_SOURCE_URL,
} rule_source_t;

#define SCHEDULE_ID_LEN 8               // lowercase hex
#define SCHEDULE_MAX_RULES 7            // MAX_CRON_RULES, across all schedules
#define SCHEDULE_RULE_MAX_LEN 64        // CRON_RULE_MAX_LEN
#define SCHEDULE_URL_MAX_LEN 256        // IMAGE_URL_MAX_LEN
#define SCHEDULE_TOKEN_MAX_LEN 512      // ACCESS_TOKEN_MAX_LEN
#define SCHEDULE_HEADER_KEY_MAX_LEN 64  // HTTP_HEADER_KEY_MAX_LEN
#define SCHEDULE_HEADER_VALUE_MAX_LEN 512
// What NVS stores of the schedules (its string limit, NUL included)
#define SCHEDULE_STORE_MAX_LEN 4000

// All zero is the default: storage, random order, nothing else set
typedef struct {
    char id[SCHEDULE_ID_LEN + 1];  // valid, or "" until one is assigned
    int n_rules;
    char rules[SCHEDULE_MAX_RULES][SCHEDULE_RULE_MAX_LEN];
    rule_source_t source;
    bool sequential;  // storage order
    char url[SCHEDULE_URL_MAX_LEN];
    char access_token[SCHEDULE_TOKEN_MAX_LEN];
    char header_key[SCHEDULE_HEADER_KEY_MAX_LEN];
    char header_value[SCHEDULE_HEADER_VALUE_MAX_LEN];
    bool save_downloaded;
    bool manage_config;  // url's server may push config
} schedule_t;

bool schedule_id_valid(const char *id);

// Gives every schedule without a valid id a fresh one, unused by the others.
// Returns whether any id changed.
bool schedules_assign_ids(schedule_t *s, int n, uint32_t (*rand32)(void));

int schedules_rule_count(const schedule_t *s, int n);

// Whether `url`'s server may push config: some URL schedule fetches from it
// and every such schedule has manage_config, so a mixed list fails closed
bool schedules_may_manage(const schedule_t *s, int n, const char *url);

// A rule with its fields separated by single spaces, so rules compare by
// text; false if it doesn't fit in `len`
bool schedule_rule_normalize(const char *in, char *out, size_t len);

// Parses `rotate_schedules`. A field left out keeps the value of the schedule
// in `cur` with the same id, else the default. Returns the count (<= max), or
// -1 with a message in `err`.
int schedules_from_json(const cJSON *arr, const schedule_t *cur, int cur_n, schedule_t *out,
                        int max, char *err, size_t err_len);

// `full` writes every field (GET); otherwise only those not at their default
// (the NVS form, read back by schedules_from_json). NULL when out of memory,
// never a partial list.
cJSON *schedules_to_json(const schedule_t *s, int n, bool full);

// The schedule whose slot is the latest at or before `now`, searching actual
// instants back two weeks so DST changes count right; -1 if none. The first
// schedule wins a shared minute.
int schedules_latest(const schedule_t *s, int n, time_t now);

// Replaces the rules (rotate_cron from a client without schedules): a rule
// whose text a schedule had stays there (each old rule at most once), new ones
// join the first schedule, and schedules left without rules go. `rules` are
// normalized. Returns the count, or -1 when out of memory (`s` unchanged).
int schedules_carry_rules(schedule_t *s, int n, const char *const *rules, int n_rules);

#ifdef __cplusplus
}
#endif
