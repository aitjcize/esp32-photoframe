// The ED2208-GCA, UC8179, HX8717, SSD1677 and IT8951 drivers over a fake SPI bus and BUSY pin:
// a panel that stops answering is never refreshed, and the failure is reported
#include <gtest/gtest.h>

#include <algorithm>
#include <vector>

extern "C" {
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "epaper.h"
#include "esp_timer.h"
}

namespace
{
enum { CS = 1, DC = 2, RST = 3, BUSY = 4, ENABLE = 5 };
int levels[8];
uint64_t outputs, preloaded, retained, held;
bool acquired;
bool ssd1677, never_starts;
bool sticky, ssd2677;
int waveform, fail_command;
uint8_t temperature;
int busy_polls;
std::vector<uint8_t> pixels;
// ED2208-GCA: the data of the PSR command, whose first byte sets the scan
std::vector<uint8_t> panel_settings;
// The last command sent. BUSY stays asserted while it is stuck_on.
int command, stuck_on;
// Fail the Nth pixel-data transfer (IT8951 or SSD1677)
int fail_row;
// IT8951: the next word is a command; LUTAFSR reads report a refresh running
// until this time
bool next_is_command;
int64_t lut_busy_until;
std::vector<int> commands;

const uint16_t IT_PRE_CMD = 0x6000;
const int IT_DPY_AREA = 0x0034, IT_GET_DEV_INFO = 0x0302;

int Count(int cmd)
{
    return (int) std::count(commands.begin(), commands.end(), cmd);
}

void Reset()
{
    command = stuck_on = -2;
    fail_row = 0;
    next_is_command = false;
    lut_busy_until = 0;
    commands.clear();
}

void Init(const epaper_panel_t *panel, bool rail_cut_by_board = false)
{
    Reset();
    command = -1;
    epaper_config_t cfg = {};
    cfg.pin_cs = CS;
    cfg.pin_cs1 = -1;
    cfg.pin_dc = DC;
    cfg.pin_rst = RST;
    cfg.pin_busy = BUSY;
    std::fill_n(levels, 8, 0);
    outputs = preloaded = retained = held = 0;
    sticky = panel == &epaper_panel_3in97_gray4;
    ssd2677 = false;
    temperature = 21;
    waveform = fail_command = -1;
    ssd1677 = sticky || panel == &epaper_panel_4in26_bw;
    pixels.clear();
    panel_settings.clear();
    never_starts = false;
    cfg.pin_enable = ssd1677 ? ENABLE : -1;
    cfg.rail_cut_by_board = rail_cut_by_board;
    epaper_select(panel);
    epaper_init(&cfg);
    commands.clear();
}

void Command(int cmd)
{
    command = cmd;
    commands.push_back(cmd);
    busy_polls = 0;
}

std::vector<uint8_t> image(1872 * 1404 / 2);
}  // namespace

extern "C" esp_err_t gpio_config(const gpio_config_t *cfg)
{
    if (cfg->mode == GPIO_MODE_OUTPUT)
        outputs |= cfg->pin_bit_mask;
    return ESP_OK;
}

extern "C" esp_err_t gpio_hold_dis(gpio_num_t pin)
{
    if (levels[pin])
        preloaded |= outputs & (1ULL << pin);
    return ESP_OK;
}

extern "C" esp_err_t gpio_hold_en(gpio_num_t pin)
{
    if (levels[pin])
        held |= 1ULL << pin;
    return ESP_OK;
}

extern "C" esp_err_t gpio_sleep_sel_dis(gpio_num_t pin)
{
    retained |= 1ULL << pin;
    return ESP_OK;
}

extern "C" esp_err_t gpio_set_level(gpio_num_t pin, int level)
{
    levels[pin] = level;
    return ESP_OK;
}

extern "C" int gpio_get_level(gpio_num_t pin)
{
    EXPECT_EQ(pin, BUSY);
    test_esp_timer_now_us += 1000;  // IT8951 times out by the clock
    if (ssd2677) {
        if (command == 0x12 && !never_starts && ++busy_polls < 5)
            return 0;
        return command != stuck_on;
    }
    if (ssd1677 && command == 0x20 && !never_starts) {
        // BUSY rises after a delay, then drops when the panel is done.
        if (++busy_polls > 1 && busy_polls < 5) {
            return 1;
        }
    }
    return ssd1677 ? command == stuck_on : command != stuck_on;
}

extern "C" esp_err_t spi_device_acquire_bus(spi_device_handle_t, TickType_t)
{
    EXPECT_FALSE(acquired);
    acquired = true;
    return ESP_OK;
}

extern "C" void spi_device_release_bus(spi_device_handle_t)
{
    EXPECT_TRUE(acquired);
    acquired = false;
}

extern "C" esp_err_t spi_device_transmit(spi_device_handle_t, spi_transaction_t *)
{
    return ESP_OK;
}

// ED2208-GCA and UC8179: a command travels in the command phase
extern "C" esp_err_t spi_device_polling_start(spi_device_handle_t, spi_transaction_t *tx,
                                              TickType_t)
{
    if (tx->flags & SPI_TRANS_VARIABLE_CMD) {
        Command(tx->cmd);
    } else if (command == 0x10 || command == 0x00) {
        const auto *bytes = static_cast<const uint8_t *>(tx->tx_buffer);
        auto &sent = command == 0x10 ? pixels : panel_settings;
        sent.insert(sent.end(), bytes, bytes + tx->length / 8);
    }
    return ESP_OK;
}

extern "C" esp_err_t spi_device_polling_end(spi_device_handle_t, TickType_t)
{
    return ESP_OK;
}

// IT8951: 16-bit words, a command preceded by its preamble
extern "C" esp_err_t spi_device_polling_transmit(spi_device_handle_t, spi_transaction_t *tx)
{
    EXPECT_TRUE(acquired);
    if (ssd1677) {
        EXPECT_EQ(levels[CS], 0);
        const auto *bytes = static_cast<const uint8_t *>(tx->tx_buffer);
        if (tx->rx_buffer) {
            EXPECT_TRUE(sticky);
            EXPECT_EQ(tx->rxlength, 8u);
            EXPECT_TRUE(command == 0x70 || command == 0x40);
            *static_cast<uint8_t *>(tx->rx_buffer) =
                command == 0x70 ? (ssd2677 ? 7 : 0) : temperature;
        } else if (!levels[DC]) {
            EXPECT_EQ(tx->length, 8u);
            Command(*bytes);
            if (command == fail_command)
                return ESP_FAIL;
        } else if (command == 0x24 || command == 0x26 || (ssd2677 && command == 0x10)) {
            EXPECT_EQ(tx->length, ssd2677 ? 1600u : 800u);
            if (fail_row && --fail_row == 0) {
                return ESP_FAIL;
            }
            pixels.insert(pixels.end(), bytes, bytes + tx->length / 8);
        } else if (command == 0x10) {
            EXPECT_EQ(*bytes, sticky ? 0x03 : 0x01);
        } else if (command == 0x22) {
            EXPECT_EQ(*bytes, sticky ? 0xd7 : 0xf7);
        } else if (command == 0xe6) {
            waveform = *bytes;
        }
        return ESP_OK;
    }
    if (tx->rx_buffer) {
        auto *rx = static_cast<uint8_t *>(tx->rx_buffer);
        std::fill(rx, rx + tx->length / 8, 0);
        if (command == IT_GET_DEV_INFO && tx->length / 8 == 40) {
            rx[1] = rx[3] = 100;  // 100x100 panel
            rx[7] = 0x10;         // image buffer at 0x100000
        } else if (test_esp_timer_now_us < lut_busy_until) {
            rx[1] = 1;
        }
        return ESP_OK;
    }
    const auto *tx_bytes = static_cast<const uint8_t *>(tx->tx_buffer);
    if (tx->length == 16) {
        uint16_t word = (uint16_t) (tx_bytes[0] << 8 | tx_bytes[1]);
        if (next_is_command) {
            Command(word);
        }
        next_is_command = word == IT_PRE_CMD;
    } else if (fail_row && --fail_row == 0) {
        return ESP_FAIL;
    }
    return ESP_OK;
}

class SpiPanel : public testing::TestWithParam<const epaper_panel_t *>
{
};

INSTANTIATE_TEST_SUITE_P(Drivers, SpiPanel,
                         testing::Values(&epaper_panel_7in3_spectra6, &epaper_panel_7in5_gray4,
                                         &epaper_panel_7in5_bw, &epaper_panel_4in2_bwry),
                         [](const auto &info) { return std::string(info.param->id); });

TEST_P(SpiPanel, RefreshesOnceAndReportsIt)
{
    Init(GetParam());
    EXPECT_TRUE(epaper_display(image.data()));
    EXPECT_EQ(Count(0x12), 1);  // DRF
}

TEST_P(SpiPanel, ClearLeavesTheRefreshToTheCaller)
{
    Init(GetParam());
    epaper_clear(image.data(), EPD_7IN3E_WHITE);
    EXPECT_TRUE(commands.empty());
}

TEST_P(SpiPanel, UnansweredResetLoadsNothing)
{
    Init(GetParam());
    stuck_on = -1;
    EXPECT_FALSE(epaper_display(image.data()));
    EXPECT_EQ(Count(0x10), 0);  // no frame sent
    EXPECT_EQ(Count(0x12), 0);
    EXPECT_EQ(Count(0x07), 1);  // still put to sleep
}

TEST_P(SpiPanel, PowerOnTimeoutSkipsRefreshButPowersOff)
{
    Init(GetParam());
    stuck_on = 0x04;  // PON
    EXPECT_FALSE(epaper_display(image.data()));
    EXPECT_EQ(Count(0x12), 0);
    EXPECT_EQ(Count(0x02), 1);  // POF
    EXPECT_EQ(Count(0x07), 1);
}

TEST_P(SpiPanel, RefreshTimeoutIsAFailureAndTheNextRefreshRecovers)
{
    Init(GetParam());
    stuck_on = 0x12;
    EXPECT_FALSE(epaper_display(image.data()));
    stuck_on = -2;
    EXPECT_TRUE(epaper_display(image.data()));
}

// A board without the RAM for a frame sends it a row at a time
TEST(StreamedFrame, ReachesThePanelLikeAWholeOne)
{
    std::vector<uint8_t> frame(800 / 2 * 480);
    for (size_t i = 0; i < frame.size(); i++) {
        frame[i] = (uint8_t) (i * 7 + i / 400);
    }
    Init(&epaper_panel_7in3_spectra6);
    ASSERT_TRUE(epaper_display(frame.data()));
    auto whole = commands;
    EXPECT_EQ(pixels, frame);

    commands.clear();
    pixels.clear();
    ASSERT_TRUE(epaper_stream_begin(false));
    for (int y = 0; y < 480; y++) {
        epaper_stream_write(&frame[y * 400], 400);
    }
    EXPECT_EQ(Count(0x12), 0);
    EXPECT_TRUE(epaper_stream_end(true));
    EXPECT_EQ(pixels, frame);
    EXPECT_EQ(commands, whole);
}

TEST(StreamedFrame, FlipsTheScanForThatFrameOnly)
{
    Init(&epaper_panel_7in3_spectra6);
    ASSERT_TRUE(epaper_stream_begin(true));
    EXPECT_TRUE(epaper_stream_end(true));
    ASSERT_TRUE(epaper_stream_begin(false));
    EXPECT_TRUE(epaper_stream_end(true));
    ASSERT_EQ(panel_settings.size(), 4u);
    EXPECT_EQ(panel_settings[0], panel_settings[2] ^ 0x0C);
}

// PicPak
TEST(FourColorPanel, TakesTwoBitsPerPixelAndItsOwnWindow)
{
    // black, white, yellow, red, then blue, green, unused and gray
    const uint8_t src[] = {0x01, 0x23, 0x56, 0x4F};
    std::vector<uint8_t> frame(400 / 2 * 300);
    for (size_t i = 0; i < frame.size(); i++) {
        frame[i] = src[i % 4];
    }
    Init(&epaper_panel_4in2_bwry);
    ASSERT_TRUE(epaper_display(frame.data()));
    ASSERT_EQ(pixels.size(), 30000u);
    for (size_t i = 0; i < pixels.size(); i += 2) {
        ASSERT_EQ(pixels[i], 0x1B);
        ASSERT_EQ(pixels[i + 1], 0x05);
    }
    auto window = std::find(commands.begin(), commands.end(), 0x83);
    ASSERT_NE(window, commands.end());
    EXPECT_EQ(*(window + 1), 0x10);
    EXPECT_EQ(epaper_get_width() * epaper_get_height(), 400 * 300);

    auto whole = pixels;
    pixels.clear();
    ASSERT_TRUE(epaper_stream_begin(true));
    for (int y = 0; y < 300; y++) {
        epaper_stream_write(&frame[y * 200], 200);
    }
    EXPECT_TRUE(epaper_stream_end(true));
    EXPECT_EQ(pixels, whole);
    ASSERT_EQ(panel_settings.size(), 4u);
    EXPECT_EQ(panel_settings[0], panel_settings[2] ^ 0x0C);
}

// BUSY stays low in its deep sleep: waiting for it would keep the frame awake
TEST(FourColorPanel, GoesToSleepWithoutWaiting)
{
    Init(&epaper_panel_4in2_bwry);
    stuck_on = 0x07;
    int64_t before = test_esp_timer_now_us;
    epaper_enter_deepsleep();
    EXPECT_EQ(commands, std::vector<int>{0x07});
    EXPECT_EQ(test_esp_timer_now_us, before);
}

TEST(StreamedFrame, AbandonedLeavesThePictureAndSleeps)
{
    Init(&epaper_panel_7in3_spectra6);
    ASSERT_TRUE(epaper_stream_begin(false));
    EXPECT_TRUE(epaper_stream_end(false));
    EXPECT_EQ(Count(0x12), 0);
    EXPECT_EQ(Count(0x07), 1);
}

TEST(StreamedFrame, SilentPanelTakesNoRowsAndIsAFailure)
{
    Init(&epaper_panel_7in3_spectra6);
    stuck_on = -1;
    EXPECT_FALSE(epaper_stream_begin(false));
    epaper_stream_write(image.data(), 400);
    EXPECT_FALSE(epaper_stream_end(true));
    EXPECT_TRUE(pixels.empty());
    EXPECT_EQ(Count(0x12), 0);
    EXPECT_EQ(Count(0x07), 1);

    stuck_on = 0x12;  // the refresh never ends
    ASSERT_TRUE(epaper_stream_begin(false));
    EXPECT_FALSE(epaper_stream_end(true));
}

TEST(StreamedFrame, IsRefusedByADriverWithoutIt)
{
    Init(&epaper_panel_7in5_gray4);
    EXPECT_FALSE(epaper_stream_begin(false));
    epaper_stream_write(image.data(), 400);
    EXPECT_FALSE(epaper_stream_end(true));
    EXPECT_TRUE(commands.empty());
}

TEST(Ssd1677, SendsOneMirroredWhiteHighPlaneAndParksPins)
{
    Init(&epaper_panel_4in26_bw);
    EXPECT_STREQ(epaper_get_display_type(), "bw");
    EXPECT_EQ(epaper_get_width(), 800);
    EXPECT_EQ(epaper_get_height(), 480);
    EXPECT_EQ(levels[ENABLE], 1);
    epaper_clear(image.data(), EPD_7IN3E_WHITE);
    EXPECT_TRUE(commands.empty());
    image[0] = 0x0f;
    ASSERT_TRUE(epaper_display(image.data()));
    std::vector<uint8_t> expected(480 * 100, 0xff);
    expected[99] = 0xfe;
    EXPECT_EQ(pixels, expected);
    EXPECT_EQ(commands, (std::vector<int>{0x12, 0x0c, 0x3c, 0x01, 0x11, 0x44, 0x45, 0x18, 0x4e,
                                          0x4f, 0x24, 0x22, 0x20, 0x10}));
    epaper_enter_deepsleep();
    for (int pin : {CS, DC, RST, ENABLE}) {
        EXPECT_EQ(levels[pin], 0);
    }
}

// The reTerminal E1001 and E1002: RST low also switches the panel off
TEST(SleepParksLines, WhenTheBoardCutsThePanelsPower)
{
    for (const epaper_panel_t *panel : {&epaper_panel_7in3_spectra6, &epaper_panel_7in5_gray4}) {
        for (bool cut : {true, false}) {
            Init(panel, cut);
            levels[CS] = levels[DC] = levels[RST] = 1;
            epaper_enter_deepsleep();
            EXPECT_EQ(levels[RST], cut ? 0 : 1);
            EXPECT_TRUE(!cut || (levels[CS] == 0 && levels[DC] == 0));
        }
    }
}

TEST(Ssd1677, StuckBusyDuringResetSendsNoPixels)
{
    for (int phase : {-1, 0x12, 0x4f}) {
        Init(&epaper_panel_4in26_bw);
        stuck_on = phase;
        EXPECT_FALSE(epaper_display(image.data()));
        EXPECT_TRUE(pixels.empty());
        EXPECT_EQ(Count(0x20), 0);
    }
}

TEST(Ssd1677, DropsPartialFrameAndReleasesBus)
{
    Init(&epaper_panel_4in26_bw);
    fail_row = 30;
    EXPECT_FALSE(epaper_display(image.data()));
    EXPECT_EQ(Count(0x20), 0);
    EXPECT_FALSE(acquired);
    EXPECT_EQ(levels[CS], 1);
    EXPECT_TRUE(epaper_display(image.data()));
}

TEST(Ssd1677, IdleBusyPinAloneDoesNotConfirmRefresh)
{
    Init(&epaper_panel_4in26_bw);
    never_starts = true;
    EXPECT_FALSE(epaper_display(image.data()));
    EXPECT_EQ(Count(0x20), 1);
    never_starts = false;
    EXPECT_TRUE(epaper_display(image.data()));
}

TEST(Ssd1677, RefreshTimeoutFailsAndNextUpdateRecovers)
{
    Init(&epaper_panel_4in26_bw);
    stuck_on = 0x20;
    EXPECT_FALSE(epaper_display(image.data()));
    EXPECT_EQ(Count(0x10), 0);
    stuck_on = -2;
    EXPECT_TRUE(epaper_display(image.data()));
}

class It8951 : public testing::Test
{
   protected:
    void SetUp() override
    {
        Init(&epaper_panel_10in3_ed103tc2);
    }

    void TearDown() override
    {
        EXPECT_FALSE(acquired);
    }
};

TEST_F(It8951, RefreshesAndReportsIt)
{
    EXPECT_TRUE(epaper_display(image.data()));
    EXPECT_EQ(Count(IT_DPY_AREA), 2);  // INIT clear, then GC16
}

TEST_F(It8951, NeverRefreshesAPartialFrame)
{
    fail_row = 50;
    EXPECT_FALSE(epaper_display(image.data()));
    EXPECT_EQ(Count(IT_DPY_AREA), 0);
    EXPECT_TRUE(epaper_display(image.data()));
}

TEST_F(It8951, UnansweredLoadSkipsTheRefresh)
{
    stuck_on = 0x0021;  // LD_IMG_AREA
    EXPECT_FALSE(epaper_display(image.data()));
    EXPECT_EQ(Count(IT_DPY_AREA), 0);
}

TEST_F(It8951, SlowRefreshSucceeds)
{
    lut_busy_until = test_esp_timer_now_us + 10 * 1000 * 1000;
    EXPECT_TRUE(epaper_display(image.data()));
}

TEST_F(It8951, RefreshThatNeverEndsIsAFailure)
{
    lut_busy_until = INT64_MAX;
    EXPECT_FALSE(epaper_display(image.data()));
    lut_busy_until = 0;
    EXPECT_TRUE(epaper_display(image.data()));
}

TEST(Sticky, Ssd1677WritesInvertedHighThenLowPlanesBottomRowFirst)
{
    Init(&epaper_panel_3in97_gray4);
    EXPECT_STREQ(epaper_get_display_type(), "gc4");
    std::fill(image.begin(), image.end(), 0xff);
    image[479 * 400] = 0x05;
    image[479 * 400 + 1] = 0xaf;
    ASSERT_TRUE(epaper_display(image.data()));
    EXPECT_EQ(Count(0x70), 1);
    EXPECT_EQ(Count(0x1a), 1);
    ASSERT_EQ(pixels.size(), 96000u);
    EXPECT_EQ(pixels[0], 0xc0);
    EXPECT_EQ(pixels[48000], 0xa0);
    epaper_enter_deepsleep();
    EXPECT_EQ(levels[ENABLE], 1);
}

TEST(Sticky, Ssd2677StreamsPackedGraysBottomRowFirstWithTemperatureWaveform)
{
    for (int temp : {15, 16, 255}) {
        Init(&epaper_panel_3in97_gray4);
        ssd2677 = true;
        temperature = temp;
        std::fill(image.begin(), image.end(), 0xff);
        image[479 * 400] = 0x05;
        image[479 * 400 + 1] = 0xaf;
        ASSERT_TRUE(epaper_display(image.data()));
        EXPECT_EQ(Count(0x70), 1);
        EXPECT_EQ(Count(0x24), 0);
        ASSERT_EQ(pixels.size(), 96000u);
        EXPECT_EQ(pixels[0], 0x1b);
        EXPECT_EQ(waveform, temp == 16 ? 0xfa : 0xf1);
        EXPECT_EQ(Count(0x02), 1);
        EXPECT_EQ(Count(0x07), 1);
    }
}

TEST(Sticky, BothControllersRejectIncompleteFramesAndMissingRefresh)
{
    for (bool newer : {false, true}) {
        Init(&epaper_panel_3in97_gray4);
        ssd2677 = newer;
        fail_row = newer ? 480 : 960;
        EXPECT_FALSE(epaper_display(image.data()));
        EXPECT_EQ(Count(newer ? 0x12 : 0x20), 0);
        never_starts = true;
        EXPECT_FALSE(epaper_display(image.data()));
        never_starts = false;
        EXPECT_TRUE(epaper_display(image.data()));
    }
}

TEST(Sticky, WaitsForPanelSettingsBeforeBooster)
{
    Init(&epaper_panel_3in97_gray4);
    ssd2677 = true;
    stuck_on = 0x00;
    EXPECT_FALSE(epaper_display(image.data()));
    EXPECT_EQ(Count(0x06), 0);
}

TEST(Sticky, PowerOffFailureDoesNotUndoTheRefresh)
{
    for (bool timeout : {false, true}) {
        Init(&epaper_panel_3in97_gray4);
        ssd2677 = true;
        if (timeout)
            stuck_on = 0x02;
        else
            fail_command = 0x02;
        EXPECT_TRUE(epaper_display(image.data()));
        EXPECT_EQ(Count(0x07), 0);
        EXPECT_EQ(Count(0x02), timeout ? 1 : 2);
        fail_command = stuck_on = -1;
        commands.clear();
        epaper_enter_deepsleep();
        EXPECT_EQ(commands, (std::vector<int>{0x02, 0x07}));
    }
}

TEST(Sticky, RetriesPowerOffBeforeResettingForTheNextFrame)
{
    Init(&epaper_panel_3in97_gray4);
    ssd2677 = true;
    fail_command = 0x02;
    ASSERT_TRUE(epaper_display(image.data()));
    commands.clear();
    fail_command = -1;
    ASSERT_TRUE(epaper_display(image.data()));
    ASSERT_GE(commands.size(), 2u);
    EXPECT_EQ(commands[0], 0x02);
    EXPECT_EQ(commands[1], 0x70);
    EXPECT_EQ(Count(0x07), 1);
}

TEST(Sticky, RetriesFailedSleepOnTheRetainedRail)
{
    for (bool newer : {false, true}) {
        Init(&epaper_panel_3in97_gray4);
        ssd2677 = newer;
        int sleep = newer ? 0x07 : 0x10;
        fail_command = sleep;
        EXPECT_TRUE(epaper_display(image.data()));
        EXPECT_EQ(Count(sleep), 1);
        fail_command = -1;
        epaper_enter_deepsleep();
        EXPECT_EQ(Count(sleep), 2);
        epaper_enter_deepsleep();
        EXPECT_EQ(Count(sleep), 2);
    }
}

TEST(Sticky, RetainsTheRailAndIdlePinsAcrossSleepWithoutAnotherRefresh)
{
    constexpr uint64_t pins = (1ULL << ENABLE) | (1ULL << CS) | (1ULL << RST);
    Init(&epaper_panel_3in97_gray4);
    EXPECT_EQ(preloaded & pins, pins);
    EXPECT_EQ(retained & pins, pins);
    epaper_enter_deepsleep();
    EXPECT_EQ(held & pins, pins);
    EXPECT_EQ(Count(0x10), 1);
}
