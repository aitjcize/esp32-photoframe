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
enum { CS, CS1, DC, RST, BUSY };
int levels[5];
bool acquired;
int command, fail_command, fail_row, busy_after, refreshes, power_offs;
std::vector<int> commands;

class Nca : public testing::Test
{
   protected:
    std::vector<uint8_t> image = std::vector<uint8_t>(1200 * 1600 / 2);

    void SetUp() override
    {
        command = -1;
        commands.clear();
        fail_command = busy_after = -2;
        fail_row = refreshes = power_offs = 0;
        epaper_config_t cfg = {};
        cfg.pin_cs = CS;
        cfg.pin_cs1 = CS1;
        cfg.pin_dc = DC;
        cfg.pin_rst = RST;
        cfg.pin_busy = BUSY;
        cfg.pin_enable = -1;
        epaper_select(&epaper_panel_13in3_spectra6);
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
    levels[pin] = level;
    return ESP_OK;
}

extern "C" int gpio_get_level(gpio_num_t pin)
{
    EXPECT_EQ(pin, BUSY);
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
    if (!levels[DC]) {
        command = *static_cast<const uint8_t *>(tx->tx_buffer);
        commands.push_back(command);
        if (command == fail_command) {
            return ESP_FAIL;
        }
        refreshes += command == 0x12;
        power_offs += command == 0x02;
    } else if (command == 0x10 && fail_row && --fail_row == 0) {
        return ESP_FAIL;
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
    EXPECT_EQ(commands,
              (std::vector<int>{0x74, 0xF0, 0x00, 0x50, 0x60, 0x86, 0xE3, 0x61, 0x01, 0xB6, 0x06,
                                0xB7, 0x05, 0xB0, 0xB1, 0xE0, 0x10, 0x10, 0x04, 0x12, 0x02}));
}

TEST_F(Nca, PowerOffFailureDoesNotUndoConfirmedRefresh)
{
    fail_command = 0x02;
    EXPECT_TRUE(epaper_display(image.data()));
    EXPECT_EQ(refreshes, 1);
}
