#include "epaper_panel.h"

#include <string.h>

const epaper_panel_t *epaper_panel_find(const epaper_panel_t *const *panels, size_t n,
                                        const char *id)
{
    if (!id) {
        return NULL;
    }
    for (size_t i = 0; i < n; i++) {
        if (strcmp(panels[i]->id, id) == 0) {
            return panels[i];
        }
    }
    return NULL;
}

const epaper_panel_t *epaper_panel_choose(const epaper_panel_t *const *panels, size_t n,
                                          const char *stored_id, bool legacy_mirror)
{
    if (stored_id && stored_id[0]) {
        const epaper_panel_t *stored = epaper_panel_find(panels, n, stored_id);
        // A panel this build no longer lists falls back to the default
        return stored ? stored : panels[0];
    }
    if (legacy_mirror) {
        for (size_t i = 0; i < n; i++) {
            if (panels[i]->mirror) {
                return panels[i];
            }
        }
    }
    return panels[0];
}

bool epaper_panels_mix_color_models(const epaper_panel_t *const *panels, size_t n)
{
    bool color = false, gray = false;
    for (size_t i = 0; i < n; i++) {
        if (strcmp(panels[i]->display_type, "spectra6") == 0) {
            color = true;
        } else {
            gray = true;
        }
    }
    return color && gray;
}
