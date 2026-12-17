#include "random_rotation.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "esp_log.h"
#include "shown_history.h"

static const char *TAG = "random_rotation";

static void record(const random_rotation_t *r, const char *path, bool new_cycle)
{
    shown_history_record(r->history_path, image_pick_hash(path), new_cycle);
}

bool random_rotation_run(const random_rotation_t *r, char *shown)
{
    // Picked during the album walk so memory doesn't grow with the album (#165).
    // On the heap, since this runs on the 6 KB main task too.
    struct {
        image_pick_t pick;
        char failed[IMAGE_PICK_PATH_MAX];
    } *state = malloc(sizeof(*state));
    if (!state) {
        ESP_LOGE(TAG, "Failed to allocate random rotation state");
        return false;
    }

    size_t history_count = 0;
    uint32_t *history = shown_history_load(r->history_path, &history_count);
    image_pick_init(&state->pick, r->panel_image, NULL);
    image_pick_use_history(&state->pick, history, history_count);
    r->offer_all(&state->pick, r->ctx);
    const char *chosen = image_pick_finish(&state->pick);
    bool ok = false;
    if (!chosen) {
        ESP_LOGW(TAG, "No images found in enabled albums");
        goto done;
    }

    ESP_LOGI(TAG, "Displaying random image, %lu of %lu not yet shown: %s",
             (unsigned long) state->pick.fresh, (unsigned long) state->pick.candidates, chosen);
    random_show_result_t result = r->show(chosen, r->ctx);
    if (result == RANDOM_SHOWN) {
        record(r, chosen, state->pick.new_cycle);
        strcpy(shown, chosen);
        ok = true;
        goto done;
    }
    if (result == RANDOM_PANEL_DOWN) {
        ESP_LOGE(TAG, "Display unavailable; giving up this rotation");
        goto done;
    }

    ESP_LOGW(TAG, "Failed to display %s, trying a different image instead", chosen);
    // Tried for this cycle: unreadable images mustn't be picked over and over
    // ahead of the ones that display
    bool restarted = state->pick.new_cycle;
    record(r, chosen, restarted);
    // Recover from a transient read glitch with exactly one other image
    strcpy(state->failed, chosen);
    image_pick_init(&state->pick, r->panel_image, state->failed);
    // A cycle the failed pick began holds nothing else yet
    if (!restarted) {
        image_pick_use_history(&state->pick, history, history_count);
    }
    r->offer_all(&state->pick, r->ctx);
    const char *retry = image_pick_finish(&state->pick);
    result = retry ? r->show(retry, r->ctx) : RANDOM_PANEL_DOWN;
    if (retry && result != RANDOM_PANEL_DOWN) {
        record(r, retry, state->pick.new_cycle && !restarted);
    }
    if (result == RANDOM_SHOWN) {
        ESP_LOGI(TAG, "Recovered by displaying %s instead", retry);
        strcpy(shown, retry);
        ok = true;
    } else {
        ESP_LOGE(TAG, "Replacement image also failed to display; giving up this rotation");
    }

done:
    free(history);
    free(state);
    return ok;
}
