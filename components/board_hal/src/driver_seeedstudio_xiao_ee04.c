#include "board_hal.h"

// First panel is the default. Only EE04 has a 50-pin connector.
static const epaper_panel_t *const s_panels[] = {
    &epaper_panel_7in3_spectra6,
    &epaper_panel_7in5_gray4,
    &epaper_panel_7in5_bw,
};

const epaper_panel_t *const *board_hal_get_panels(size_t *count)
{
    *count = sizeof(s_panels) / sizeof(s_panels[0]);
    return s_panels;
}
