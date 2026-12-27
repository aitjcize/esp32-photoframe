// The ED2208-GCA, UC8179, SSD1677 and IT8951 drivers over a fake SPI bus and BUSY pin:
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
bool acquired;
bool ssd1677, never_starts;
int busy_polls;
std::vector<uint8_t> pixels;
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
    ssd1677 = panel == &epaper_panel_4in26_bw;
    pixels.clear();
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

extern "C" esp_err_t gpio_set_level(gpio_num_t pin, int level)
{
    levels[pin] = level;
    return ESP_OK;
}

extern "C" int gpio_get_level(gpio_num_t pin)
{
    EXPECT_EQ(pin, BUSY);
    test_esp_timer_now_us += 1000;  // IT8951 times out by the clock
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
        if (!levels[DC]) {
            EXPECT_EQ(tx->length, 8u);
            Command(*bytes);
        } else if (command == 0x24) {
            EXPECT_EQ(tx->length, 800u);
            if (fail_row && --fail_row == 0) {
                return ESP_FAIL;
            }
            pixels.insert(pixels.end(), bytes, bytes + tx->length / 8);
        } else if (command == 0x22) {
            EXPECT_EQ(*bytes, 0xf7);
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
                                         &epaper_panel_7in5_bw),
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
