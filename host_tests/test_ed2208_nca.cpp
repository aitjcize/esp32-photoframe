// The ED2208-NCA driver (E1004) over a fake SPI bus and BUSY pin: a failed
// transfer or wait never refreshes a partial frame, and is reported
#include <gtest/gtest.h>

#include <vector>

extern "C" {
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "epaper.h"
}

namespace
{
enum { CS, CS1, DC, RST, BUSY, ENABLE, PIN_COUNT };
int levels[PIN_COUNT];
bool acquired, command_pending, canvas, gen2;
int busy_polls;                        // reads that find the panel busy after a command
std::vector<int> selected_while_busy;  // commands held in their CS window meanwhile
std::vector<int> left_only;
int reset_pulses, rows[2];
std::vector<std::vector<uint8_t>> payloads;
int command, fail_command, fail_row, busy_after, refreshes, power_offs;
std::vector<int> commands;

class Nca : public testing::Test
{
   protected:
    std::vector<uint8_t> image = std::vector<uint8_t>(1200 * 1600 / 2);

    void SetUp() override
    {
        init(false);
    }

    void init(bool bloomin8, bool second = false,
              const epaper_panel_t *panel = &epaper_panel_13in3_spectra6, bool waveshare = false)
    {
        canvas = bloomin8 || second;
        gen2 = second;
        busy_polls = 0;
        selected_while_busy.clear();
        left_only.clear();
        command_pending = false;
        reset_pulses = rows[0] = rows[1] = 0;
        payloads.clear();
        command = -1;
        commands.clear();
        fail_command = busy_after = -2;
        fail_row = refreshes = power_offs = 0;
        epaper_config_t cfg = {};
        cfg.pin_cs = CS;
        cfg.pin_cs1 = CS1;
        cfg.pin_dc = gen2 ? -1 : DC;
        cfg.pin_rst = RST;
        cfg.pin_busy = BUSY;
        cfg.pin_enable = ENABLE;
        cfg.nca_bloomin8 = bloomin8;
        cfg.nca_bloomin8_gen2 = gen2;
        cfg.nca_waveshare = waveshare;
        epaper_select(panel);
        epaper_init(&cfg);
    }

    void TearDown() override
    {
        EXPECT_FALSE(acquired);
    }
};
}  // namespace

extern "C" esp_err_t gpio_set_level(gpio_num_t pin, int level)
{
    // A missing pin must never reach the GPIO driver
    if (pin < 0 || pin >= PIN_COUNT) {
        ADD_FAILURE() << "GPIO " << pin;
        return ESP_FAIL;
    }
    if ((pin == CS || pin == CS1) && !level) {
        command_pending = true;
    }
    if (pin == RST && !level) {
        reset_pulses++;
    }
    if (pin == ENABLE && !level) {
        // Check at the falling edge, before back-feeding can occur.
        for (int output : {CS, CS1, DC, RST}) {
            EXPECT_TRUE(levels[output] == 0 || (gen2 && output == DC));
        }
    }
    levels[pin] = level;
    return ESP_OK;
}

extern "C" int gpio_get_level(gpio_num_t pin)
{
    EXPECT_EQ(pin, BUSY);
    if (busy_polls > 0) {
        busy_polls--;
        if (!levels[CS] && !levels[CS1]) {
            selected_while_busy.push_back(command);
        }
        return 0;
    }
    return command != busy_after;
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
    EXPECT_EQ(levels[CS], 1);
    EXPECT_EQ(levels[CS1], 1);
    acquired = false;
}

extern "C" esp_err_t spi_device_transmit(spi_device_handle_t, spi_transaction_t *tx)
{
    EXPECT_TRUE(acquired);
    const auto *bytes = static_cast<const uint8_t *>(tx->tx_buffer);
    if (!gen2) {
        EXPECT_EQ(levels[DC], !canvas && !command_pending);
    }
    if (command_pending) {
        command_pending = false;
        EXPECT_EQ(tx->length, 8u);
        command = bytes[0];
        payloads.emplace_back();
        commands.push_back(command);
        if (levels[CS1]) {
            left_only.push_back(command);
        }
        busy_polls = gen2 && (command == 0x04 || command == 0x12 || command == 0x02);
        if (command == fail_command) {
            return ESP_FAIL;
        }
        refreshes += command == 0x12;
        power_offs += command == 0x02;
    } else if (command == 0x10) {
        EXPECT_NE(levels[CS], levels[CS1]);
        EXPECT_EQ(tx->length, 300u * 8);
        const int half = levels[CS];
        if (canvas) {
            EXPECT_EQ(bytes[0], half == 0 ? 0x23 : 0x56);
        }
        rows[half]++;
        if (fail_row && --fail_row == 0) {
            return ESP_FAIL;
        }
    } else {
        payloads.back().assign(bytes, bytes + tx->length / 8);
    }
    return ESP_OK;
}

TEST_F(Nca, NeverRefreshAPartialFrame)
{
    for (int row : {1, 1601}) {
        fail_row = row;
        EXPECT_FALSE(epaper_display(image.data()));
        EXPECT_EQ(refreshes, 0);
        EXPECT_FALSE(acquired);
    }
    EXPECT_TRUE(epaper_display(image.data()));
    EXPECT_EQ(refreshes, 1);
}

TEST_F(Nca, PowerOnTimeoutSkipsRefreshButStillPowersOff)
{
    busy_after = 0x04;
    EXPECT_FALSE(epaper_display(image.data()));
    EXPECT_EQ(refreshes, 0);
    EXPECT_EQ(power_offs, 1);
}

TEST_F(Nca, FailedCommandOrBusyTimeoutDoesNotReusePreviousSuccess)
{
    EXPECT_TRUE(epaper_display(image.data()));
    for (int cmd : {0x74, 0xE0, 0x10, 0x04, 0x12}) {
        fail_command = cmd;
        EXPECT_FALSE(epaper_display(image.data()));
    }
    fail_command = -2;
    busy_after = 0x12;
    EXPECT_FALSE(epaper_display(image.data()));
    busy_after = -2;
    EXPECT_TRUE(epaper_display(image.data()));
}

TEST_F(Nca, ClearPreparesTheBufferForOneCheckedRefresh)
{
    epaper_clear(image.data(), EPD_7IN3E_WHITE);
    EXPECT_EQ(refreshes, 0);
    EXPECT_EQ(image.front(), 0x11);
    EXPECT_TRUE(epaper_display(image.data()));
    EXPECT_EQ(refreshes, 1);
    EXPECT_EQ(reset_pulses, 1);
    ASSERT_EQ(payloads.size(), 21u);
    EXPECT_EQ(payloads[2], (std::vector<uint8_t>{0xDF, 0x69}));
    EXPECT_EQ(payloads[3], (std::vector<uint8_t>{0x37}));
    EXPECT_EQ(payloads[19], (std::vector<uint8_t>{0x01}));
    EXPECT_EQ(commands,
              (std::vector<int>{0x74, 0xF0, 0x00, 0x50, 0x60, 0x86, 0xE3, 0x61, 0x01, 0xB6, 0x06,
                                0xB7, 0x05, 0xB0, 0xB1, 0xE0, 0x10, 0x10, 0x04, 0x12, 0x02}));
}

class Canvas : public Nca
{
   protected:
    void SetUp() override
    {
        init(true);
        for (size_t i = 0; i < image.size(); i += 600) {
            image[i] = 0x23;
            image[i + 300] = 0x56;
        }
    }
};

TEST_F(Canvas, Gen1DrivesBothHalvesAndReinitializesOnTheNextRefresh)
{
    for (int pass = 1; pass <= 2; pass++) {
        commands.clear();
        payloads.clear();
        ASSERT_TRUE(epaper_display(image.data()));
        EXPECT_EQ(reset_pulses, pass * 2);
        EXPECT_EQ(rows[0], pass * 1600);
        EXPECT_EQ(rows[1], pass * 1600);
        ASSERT_EQ(commands, (std::vector<int>{0x74, 0xF0, 0x00, 0xA5, 0x30, 0x50, 0x60, 0x86,
                                              0xE3, 0xE0, 0x61, 0x01, 0xB6, 0x06, 0xB7, 0x05,
                                              0xB0, 0xB1, 0x10, 0x10, 0x04, 0x12, 0x02}));
        EXPECT_EQ(payloads[2], (std::vector<uint8_t>{0xDF, 0x6B}));
        EXPECT_EQ(payloads[3], (std::vector<uint8_t>{0x44}));
        EXPECT_EQ(payloads[4], (std::vector<uint8_t>{0x08}));
        EXPECT_EQ(payloads[5], (std::vector<uint8_t>{0xF7}));
        EXPECT_EQ(payloads[9], (std::vector<uint8_t>{0x01}));
        EXPECT_EQ(payloads[21], (std::vector<uint8_t>{0x00}));
    }
}

TEST_F(Canvas, CutsPowerWithoutSendingTheSeeedSleepCommand)
{
    ASSERT_EQ(levels[ENABLE], 1);
    ASSERT_TRUE(epaper_display(image.data()));
    commands.clear();
    epaper_enter_deepsleep();
    EXPECT_TRUE(commands.empty());
    EXPECT_EQ(levels[ENABLE], 0);
}

TEST_F(Nca, SendsDeepSleepBeforeCuttingPower)
{
    ASSERT_EQ(levels[ENABLE], 1);
    ASSERT_TRUE(epaper_display(image.data()));
    commands.clear();
    payloads.clear();
    epaper_enter_deepsleep();
    ASSERT_EQ(commands, (std::vector<int>{0x07}));
    EXPECT_EQ(payloads[0], (std::vector<uint8_t>{0xA5}));
    EXPECT_EQ(levels[ENABLE], 0);
}

TEST_F(Canvas, FailedInitOrRightHalfSkipsRefresh)
{
    for (int cmd : {0xA5, 0x30, 0xE0}) {
        fail_command = cmd;
        EXPECT_FALSE(epaper_display(image.data()));
    }
    fail_command = -2;
    fail_row = 1601;
    EXPECT_FALSE(epaper_display(image.data()));
    EXPECT_EQ(refreshes, 0);
}

TEST_F(Nca, PowerOffFailureDoesNotUndoConfirmedRefresh)
{
    fail_command = 0x02;
    EXPECT_TRUE(epaper_display(image.data()));
    EXPECT_EQ(refreshes, 1);
}

class CanvasGen2 : public Canvas
{
    void SetUp() override
    {
        Canvas::SetUp();
        init(false, true);
    }
};

TEST_F(CanvasGen2, FollowsTheFactorySequence)
{
    for (int pass = 1; pass <= 2; pass++) {
        commands.clear();
        payloads.clear();
        left_only.clear();
        selected_while_busy.clear();
        const int resets = reset_pulses;
        ASSERT_TRUE(epaper_display(image.data()));
        EXPECT_EQ(reset_pulses, resets + 1);
        EXPECT_EQ(rows[0], pass * 1600);
        EXPECT_EQ(rows[1], pass * 1600);
        ASSERT_EQ(commands, (std::vector<int>{0x74, 0xF0, 0x00, 0xA5, 0x30, 0x50, 0x60, 0x86,
                                              0xE3, 0xE0, 0x61, 0x01, 0xB6, 0x06, 0xB7, 0x05,
                                              0xB0, 0xB1, 0x40, 0x10, 0x10, 0x04, 0x12, 0x02}));
        EXPECT_EQ(left_only, (std::vector<int>{0x74, 0xA5, 0x01, 0xB6, 0x06, 0xB7, 0x05, 0xB0, 0xB1,
                                               0x40, 0x10}));
        EXPECT_EQ(payloads[2], (std::vector<uint8_t>{0xDF, 0x6B}));
        EXPECT_EQ(payloads[3], (std::vector<uint8_t>{0x44}));
        EXPECT_TRUE(payloads[18].empty());
        EXPECT_EQ(payloads[22], (std::vector<uint8_t>{0x00}));
        // Both controllers stay selected until the panel is idle
        EXPECT_EQ(selected_while_busy, (std::vector<int>{0x04, 0x12, 0x02}));
    }
}

TEST_F(CanvasGen2, PowerOnTimeoutSkipsRefreshButStillPowersOff)
{
    busy_after = 0x04;
    EXPECT_FALSE(epaper_display(image.data()));
    EXPECT_EQ(refreshes, 0);
    EXPECT_EQ(power_offs, 1);
}

TEST_F(CanvasGen2, FailuresBeforePowerOnSkipRefresh)
{
    for (int cmd : {0xA5, 0x40}) {
        fail_command = cmd;
        EXPECT_FALSE(epaper_display(image.data()));
    }
    fail_command = -2;
    busy_after = 0x40;
    EXPECT_FALSE(epaper_display(image.data()));
    EXPECT_EQ(refreshes, 0);
}

TEST_F(CanvasGen2, CutsPowerWithoutADcPin)
{
    ASSERT_EQ(levels[ENABLE], 1);
    commands.clear();
    epaper_enter_deepsleep();
    EXPECT_TRUE(commands.empty());
    EXPECT_EQ(levels[ENABLE], 0);
}

TEST_F(Nca, EE02SmallPanelHasItsOwnAnalogSettings)
{
    init(false, false, &epaper_panel_7in09_spectra6);
    ASSERT_TRUE(epaper_display(image.data()));
    ASSERT_EQ(commands,
              (std::vector<int>{0x74, 0xf0, 0x00, 0xa5, 0x50, 0x60, 0x86, 0xe3, 0x61, 0x01, 0xb6,
                                0x06, 0xb7, 0x05, 0xb0, 0xb1, 0xe0, 0x10, 0x10, 0x04, 0x12, 0x02}));
    EXPECT_EQ(payloads[0], (std::vector<uint8_t>{0, 12, 12, 0xd9, 0xdd, 0xdd, 0x15, 0x15, 0x55}));
    EXPECT_EQ(payloads[3], (std::vector<uint8_t>{0x44, 0x54, 0}));
    EXPECT_EQ(payloads[11], (std::vector<uint8_t>{0xe0, 0x20}));
    EXPECT_EQ(payloads[13], payloads[11]);
    EXPECT_EQ(rows[0], 1600);
    EXPECT_EQ(rows[1], 1600);
    epaper_enter_deepsleep();
    ASSERT_EQ(commands.back(), 0x07);
    EXPECT_EQ(payloads.back(), (std::vector<uint8_t>{0xa5}));
    EXPECT_EQ(left_only.back(), 0x07);
    init(false);
    ASSERT_TRUE(epaper_display(image.data()));
    EXPECT_EQ(payloads[0][0], 0xc0);
    EXPECT_EQ(commands[3], 0x50);
}

class Waveshare : public Nca
{
    void SetUp() override
    {
        init(false, false, &epaper_panel_13in3_spectra6, true);
    }
};

TEST_F(Waveshare, FollowsTheMakersSequence)
{
    for (int pass = 1; pass <= 2; pass++) {
        commands.clear();
        payloads.clear();
        left_only.clear();
        ASSERT_TRUE(epaper_display(image.data()));
        EXPECT_EQ(reset_pulses, pass * 2);
        EXPECT_EQ(rows[0], pass * 1600);
        EXPECT_EQ(rows[1], pass * 1600);
        ASSERT_EQ(commands, (std::vector<int>{0x74, 0xF0, 0x00, 0x50, 0x60, 0x86, 0xE3,
                                              0xE0, 0x61, 0x01, 0xB6, 0x06, 0xB7, 0x05,
                                              0xB0, 0xB1, 0x10, 0x10, 0x04, 0x12, 0x02}));
        EXPECT_EQ(left_only,
                  (std::vector<int>{0x74, 0x01, 0xB6, 0x06, 0xB7, 0x05, 0xB0, 0xB1, 0x10}));
        EXPECT_EQ(payloads[2], (std::vector<uint8_t>{0xDF, 0x69}));
        EXPECT_EQ(payloads[3], (std::vector<uint8_t>{0xF7}));
        EXPECT_EQ(payloads[7], (std::vector<uint8_t>{0x01}));
        EXPECT_EQ(payloads[11], (std::vector<uint8_t>{0xE8, 0x28}));
        EXPECT_EQ(payloads[13], payloads[11]);
        EXPECT_EQ(payloads[19], (std::vector<uint8_t>{0x00}));
    }
}

TEST_F(Waveshare, PutsBothControllersToSleepBeforeCuttingPower)
{
    ASSERT_TRUE(epaper_display(image.data()));
    commands.clear();
    payloads.clear();
    left_only.clear();
    epaper_enter_deepsleep();
    ASSERT_EQ(commands, (std::vector<int>{0x07}));
    EXPECT_EQ(payloads[0], (std::vector<uint8_t>{0xA5}));
    EXPECT_TRUE(left_only.empty());
    EXPECT_EQ(levels[ENABLE], 0);
}
