// epaper.h's functions, for the panel picked at boot: each calls the panel's
// controller driver
#include "epaper.h"

#include <stddef.h>

static const epaper_panel_t *s_panel;

void epaper_select(const epaper_panel_t *panel)
{
    s_panel = panel;
}

const epaper_panel_t *epaper_get_panel(void)
{
    return s_panel;
}

const char *epaper_get_display_type(void)
{
    return s_panel ? s_panel->display_type : "spectra6";
}

void epaper_init(const epaper_config_t *cfg)
{
    s_panel->driver->init(cfg, s_panel);
    s_panel->driver->set_mirror(s_panel->mirror);
}

bool epaper_display(uint8_t *image)
{
    const epaper_driver_t *driver = s_panel->driver;
    driver->display(image);
    return !driver->last_display_succeeded || driver->last_display_succeeded();
}

void epaper_clear(uint8_t *image, uint8_t color)
{
    s_panel->driver->clear(image, color);
}

bool epaper_stream_begin(bool flip_180)
{
    const epaper_driver_t *driver = s_panel->driver;
    return driver->stream_begin && driver->stream_begin(flip_180);
}

void epaper_stream_write(const uint8_t *data, size_t len)
{
    if (s_panel->driver->stream_write) {
        s_panel->driver->stream_write(data, len);
    }
}

bool epaper_stream_end(bool refresh)
{
    const epaper_driver_t *driver = s_panel->driver;
    return driver->stream_end && driver->stream_end(refresh);
}

void epaper_set_temperature(int8_t celsius)
{
    if (s_panel && s_panel->driver->set_temperature) {
        s_panel->driver->set_temperature(celsius);
    }
}

void epaper_enter_deepsleep(void)
{
    s_panel->driver->enter_deepsleep();
}

epaper_sleep_plan_t epaper_sleep_plan(const epaper_config_t *cfg)
{
    epaper_sleep_plan_t plan = {
        .cut_enable = cfg->pin_enable >= 0,
    };
    plan.park_lines = plan.cut_enable || cfg->rail_cut_by_board;
    return plan;
}

uint16_t epaper_get_width(void)
{
    return s_panel->driver->get_width();
}

uint16_t epaper_get_height(void)
{
    return s_panel->driver->get_height();
}
