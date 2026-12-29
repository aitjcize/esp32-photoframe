// The BMP reader draws an album's .bmp files, whose headers can say anything
#include <gtest/gtest.h>
#include <unistd.h>

#include <cstdio>
#include <string>
#include <vector>

extern "C" {
#include "GUI_BMPfile.h"
#include "GUI_Paint.h"
}

namespace
{
constexpr int W = 5, H = 3;  // rows of 15 bytes, padded to 16
constexpr UBYTE BLACK_INDEX = 0, WHITE_INDEX = 1, RED_INDEX = 3;

class BmpReaderTest : public ::testing::Test
{
   protected:
    void SetUp() override
    {
        file.bType = 0x4d42;
        file.bOffset = sizeof(file) + sizeof(info);
        info.biInfoSize = sizeof(info);
        info.biWidth = W;
        info.biHeight = H;
        info.biBitCount = 24;
        // Bottom row first, blue first: white, but red at the top left
        rows.assign(16 * H, 0xff);
        rows[16 * (H - 1)] = rows[16 * (H - 1) + 1] = 0;
        panel.assign(16 * 16, 0x00);
        Paint_NewImage(panel.data(), 8, 8, 0, 0);
        Paint_SetScale(6);
    }
    void TearDown() override
    {
        remove(path.c_str());
    }

    UBYTE read(size_t data_bytes = 16 * H, UWORD x = 0, UWORD y = 0)
    {
        FILE *fp = fopen(path.c_str(), "wb");
        fwrite(&file, sizeof(file), 1, fp);
        fwrite(&info, sizeof(info), 1, fp);
        fwrite(rows.data(), 1, data_bytes, fp);
        fclose(fp);
        return GUI_ReadBmp_RGB_6Color(path.c_str(), x, y);
    }
    int at(int x, int y) const
    {
        UBYTE pair = panel[y * 4 + x / 2];
        return x % 2 ? pair & 0xf : pair >> 4;
    }
    bool untouched() const
    {
        return panel == std::vector<UBYTE>(panel.size(), 0x00);
    }

    // ctest runs the tests side by side, each in its own process
    std::string path = ::testing::TempDir() + "bmp_reader_" + std::to_string(getpid()) + ".bmp";
    BMPFILEHEADER file = {};
    BMPINFOHEADER info = {};
    std::vector<UBYTE> rows, panel;
};

TEST_F(BmpReaderTest, DrawsTheLastRowOfTheFileAtTheTop)
{
    ASSERT_EQ(read(), 0);
    EXPECT_EQ(at(0, 0), RED_INDEX);
    EXPECT_EQ(at(1, 0), WHITE_INDEX);
    EXPECT_EQ(at(0, H - 1), WHITE_INDEX);
    EXPECT_EQ(at(W, 0), BLACK_INDEX);
    EXPECT_EQ(at(0, H), BLACK_INDEX);
}

TEST_F(BmpReaderTest, DrawsOnlyWhatFitsOnThePanel)
{
    ASSERT_EQ(read(16 * H, 6, 7), 0);
    EXPECT_EQ(at(6, 7), RED_INDEX);
    EXPECT_EQ(at(7, 7), WHITE_INDEX);
    EXPECT_EQ(std::vector<UBYTE>(panel.begin() + 8 * 4, panel.end()),
              std::vector<UBYTE>(panel.size() - 8 * 4, 0x00));
}

TEST_F(BmpReaderTest, RefusesSizesItCantHold)
{
    for (UDOUBLE bad : {0u, 4097u, 0x55555556u, 0xffffffffu, (UDOUBLE) -H}) {
        info.biWidth = bad;
        info.biHeight = H;
        EXPECT_NE(read(), 0) << "width " << bad;
        info.biWidth = W;
        info.biHeight = bad;
        EXPECT_NE(read(), 0) << "height " << bad;
    }
    EXPECT_TRUE(untouched());
}

TEST_F(BmpReaderTest, RefusesOtherDepths)
{
    for (UWORD bits : {1, 4, 8, 32}) {
        info.biBitCount = bits;
        EXPECT_NE(read(), 0) << bits;
    }
    EXPECT_TRUE(untouched());
}

TEST_F(BmpReaderTest, FailsOnAFileCutShort)
{
    EXPECT_NE(read(16 * H - 1), 0);
    EXPECT_NE(GUI_ReadBmp_RGB_6Color("no_such_file.bmp", 0, 0), 0);
}

TEST_F(BmpReaderTest, GrayPanelsGetTheLuminance)
{
    ASSERT_EQ(read(), 0);
    ASSERT_EQ(GUI_ReadBmp_RGB_Gray16(path.c_str(), 0, 0), 0);
    EXPECT_EQ(at(0, 0), 4);  // red
    EXPECT_EQ(at(1, 0), 15);
}
}  // namespace
