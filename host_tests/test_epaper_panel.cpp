// Tests for epaper_panel.c and epaper.c: which of a board's panels is driven,
// and the epaper.h calls reaching that panel's driver
#include <gtest/gtest.h>

#include <string>
#include <vector>

extern "C" {
#include "epaper.h"
#include "epaper_panel.h"
}

namespace
{

std::vector<std::string> g_calls;

void fake_init(const epaper_config_t *, const epaper_panel_t *panel)
{
    g_calls.push_back(std::string("init ") + panel->id);
}
void fake_display(uint8_t *)
{
    g_calls.push_back("display");
}
void fake_clear(uint8_t *, uint8_t color)
{
    g_calls.push_back("clear " + std::to_string(color));
}
void fake_sleep(void)
{
    g_calls.push_back("sleep");
}
void fake_mirror(bool mirror)
{
    g_calls.push_back(mirror ? "mirror on" : "mirror off");
}
void fake_temperature(int8_t c)
{
    g_calls.push_back("temperature " + std::to_string(c));
}
uint16_t fake_width(void)
{
    return 800;
}
uint16_t fake_height(void)
{
    return 480;
}

const epaper_driver_t kDriver = {fake_init,   fake_display,     fake_clear, fake_sleep,
                                 fake_mirror, fake_temperature, fake_width, fake_height};
const epaper_driver_t kNoTemperature = {fake_init,   fake_display, fake_clear, fake_sleep,
                                        fake_mirror, nullptr,      fake_width, fake_height};

const epaper_panel_t kColor = {"color", "Color", "spectra6", "50-pin", &kDriver, false, false};
const epaper_panel_t kGray = {"gray", "Gray", "gc4", "24-pin", &kNoTemperature, false, false};
const epaper_panel_t kMirrored = {"mirrored", "Mirrored", "gc16", nullptr, &kDriver, true, true};

const epaper_panel_t *const kBoard[] = {&kColor, &kGray, &kMirrored};
const epaper_panel_t *const kOnePanel[] = {&kColor};

}  // namespace

TEST(EpaperPanel, NothingStoredIsTheBoardDefault)
{
    EXPECT_EQ(epaper_panel_choose(kBoard, 3, nullptr), &kColor);
    EXPECT_EQ(epaper_panel_choose(kBoard, 3, ""), &kColor);
}

TEST(EpaperPanel, TheStoredChoiceIsDriven)
{
    EXPECT_EQ(epaper_panel_choose(kBoard, 3, "gray"), &kGray);
}

TEST(EpaperPanel, APanelTheBoardDoesntListFallsBackToTheDefault)
{
    EXPECT_EQ(epaper_panel_choose(kBoard, 3, "13in3_spectra6"), &kColor);
}

TEST(EpaperPanel, FindByIdOnly)
{
    EXPECT_EQ(epaper_panel_find(kBoard, 3, "mirrored"), &kMirrored);
    EXPECT_EQ(epaper_panel_find(kBoard, 3, "Mirrored"), nullptr);
    EXPECT_EQ(epaper_panel_find(kBoard, 3, nullptr), nullptr);
}

TEST(Epaper, CallsReachTheSelectedPanelsDriver)
{
    g_calls.clear();
    epaper_select(&kMirrored);
    EXPECT_EQ(epaper_get_panel(), &kMirrored);
    EXPECT_STREQ(epaper_get_display_type(), "gc16");

    epaper_config_t cfg = {};
    epaper_init(&cfg);
    uint8_t buf[4] = {};
    EXPECT_TRUE(epaper_display(buf));
    epaper_clear(buf, 1);
    epaper_set_temperature(25);
    epaper_enter_deepsleep();
    EXPECT_EQ(epaper_get_width(), 800);
    EXPECT_EQ(epaper_get_height(), 480);
    // the panel's mirror goes to the driver as it starts
    EXPECT_EQ(g_calls, (std::vector<std::string>{"init mirrored", "mirror on", "display", "clear 1",
                                                 "temperature 25", "sleep"}));
}

TEST(Epaper, ATemperatureIsOnlyForDriversThatTakeOne)
{
    g_calls.clear();
    epaper_select(&kGray);
    epaper_set_temperature(25);
    EXPECT_TRUE(g_calls.empty());

    epaper_config_t cfg = {};
    epaper_init(&cfg);
    EXPECT_EQ(g_calls, (std::vector<std::string>{"init gray", "mirror off"}));
}

TEST(EpaperPanel, OnlyABoardWithColorAndGrayPanelsMixesColorModels)
{
    EXPECT_TRUE(epaper_panels_mix_color_models(kBoard, 3));  // the EE04's kind
    const epaper_panel_t *const gray_only[] = {&kGray, &kMirrored};
    EXPECT_FALSE(epaper_panels_mix_color_models(gray_only, 2));  // the EE03's
    EXPECT_FALSE(epaper_panels_mix_color_models(kOnePanel, 1));
}

TEST(EpaperSleepPlan, PanelThatKeepsPowerIsLeftAlone)
{
    epaper_config_t cfg = {};
    cfg.pin_enable = -1;
    epaper_sleep_plan_t plan = epaper_sleep_plan(&cfg);
    EXPECT_FALSE(plan.park_lines);
    EXPECT_FALSE(plan.cut_enable);
}

TEST(EpaperSleepPlan, EnablePinParksLinesAndCutsIt)
{
    epaper_config_t cfg = {};
    cfg.pin_enable = 11;
    epaper_sleep_plan_t plan = epaper_sleep_plan(&cfg);
    EXPECT_TRUE(plan.park_lines);
    EXPECT_TRUE(plan.cut_enable);
}

TEST(EpaperSleepPlan, RailCutByBoardParksLinesWithoutAnEnablePin)
{
    epaper_config_t cfg = {};
    cfg.pin_enable = -1;
    cfg.rail_cut_by_board = true;
    epaper_sleep_plan_t plan = epaper_sleep_plan(&cfg);
    EXPECT_TRUE(plan.park_lines);
    EXPECT_FALSE(plan.cut_enable);
}
