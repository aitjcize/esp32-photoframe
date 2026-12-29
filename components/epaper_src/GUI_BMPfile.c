/*****************************************************************************
* | File      	:   GUI_BMPfile.h
* | Author      :   Waveshare team
* | Function    :   Hardware underlying interface
* | Info        :
*                Used to shield the underlying layers of each master
*                and enhance portability
*----------------
* |	This version:   V2.3
* | Date        :   2022-07-27
* | Info        :
* -----------------------------------------------------------------------------
* V2.3(2022-07-27):
* 1.Add GUI_ReadBmp_RGB_4Color()
* V2.2(2020-07-08):
* 1.Add GUI_ReadBmp_RGB_7Color()
* V2.1(2019-10-10):
* 1.Add GUI_ReadBmp_4Gray()
* V2.0(2018-11-12):
* 1.Change file name: GUI_BMP.h -> GUI_BMPfile.h
* 2.fix: GUI_ReadBmp()
*   Now Xstart and Xstart can control the position of the picture normally,
*   and support the display of images of any size. If it is larger than
*   the actual display range, it will not be displayed.
#
# Permission is hereby granted, free of charge, to any person obtaining a copy
# of this software and associated documnetation files (the "Software"), to deal
# in the Software without restriction, including without limitation the rights
# to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
# copies of the Software, and to permit persons to  whom the Software is
# furished to do so, subject to the following conditions:
#
# The above copyright notice and this permission notice shall be included in
# all copies or substantial portions of the Software.
#
# THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
# IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
# FITNESS OR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
# AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
# LIABILITY WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
# OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
# THE SOFTWARE.
#
******************************************************************************/

#include "GUI_BMPfile.h"

#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include "GUI_ColorMap.h"
#include "GUI_Paint.h"
#include "esp_heap_caps.h"
#include "esp_log.h"

static const char *TAG = "GUI_BMPfile";

// Largest width or height accepted, px: well past the largest panel (1872)
#define BMP_MAX_DIMENSION 4096

static UBYTE read_bmp24_mapped(const char *path, UWORD Xstart, UWORD Ystart, GUI_RGBMapFn map_rgb)
{
    FILE *fp;                     // Define a file pointer
    BMPFILEHEADER bmpFileHeader;  // Define a bmp file header structure
    BMPINFOHEADER bmpInfoHeader;  // Define a bmp info header structure

    // Binary file open
    if ((fp = fopen(path, "rb")) == NULL) {
        ESP_LOGE(TAG, "Cann't open the file!");
        return 1;
    }

    // Set the file pointer from the beginning
    fseek(fp, 0, SEEK_SET);
    if (fread(&bmpFileHeader, sizeof(BMPFILEHEADER), 1, fp) != 1 ||
        fread(&bmpInfoHeader, sizeof(BMPINFOHEADER), 1, fp) != 1) {
        ESP_LOGE(TAG, "BMP header truncated");
        fclose(fp);
        return 1;
    }
    ESP_LOGI(TAG, "BMP: width=%ld, height=%ld, bitCount=%d", (long) (int32_t) bmpInfoHeader.biWidth,
             (long) (int32_t) bmpInfoHeader.biHeight, bmpInfoHeader.biBitCount);

    if (bmpInfoHeader.biBitCount != 24) {
        ESP_LOGE(TAG, "Bmp image is not 24 bitmap!");
        fclose(fp);
        return 1;
    }

    // The header's size is the file's word: a huge width overflowed the row
    // size below into a tiny buffer that each row was then read far past. A
    // top-down BMP (negative height, which reads as huge here) isn't
    // supported, and used to draw nothing yet report success.
    if (bmpInfoHeader.biWidth < 1 || bmpInfoHeader.biWidth > BMP_MAX_DIMENSION ||
        bmpInfoHeader.biHeight < 1 || bmpInfoHeader.biHeight > BMP_MAX_DIMENSION) {
        ESP_LOGE(TAG, "BMP size %ld x %ld not supported (1..%d, bottom-up)",
                 (long) (int32_t) bmpInfoHeader.biWidth, (long) (int32_t) bmpInfoHeader.biHeight,
                 BMP_MAX_DIMENSION);
        fclose(fp);
        return 1;
    }

    // Allocate buffer for one row (3 bytes per pixel)
    // Row size in BMP is padded to 4 bytes
    int width = (int) bmpInfoHeader.biWidth;
    int height = (int) bmpInfoHeader.biHeight;
    size_t row_padded = ((size_t) width * 3 + 3) & ~(size_t) 3;

    UBYTE *row_data = (UBYTE *) heap_caps_malloc(row_padded, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!row_data) {
        ESP_LOGE(TAG, "Failed to allocate row buffer");
        fclose(fp);
        return 1;
    }

    fseek(fp, bmpFileHeader.bOffset, SEEK_SET);

    // BMP stores lines from bottom to top
    // So current file row 'y' corresponds to display row 'height - 1 - y'
    int y;
    for (y = 0; y < height; y++) {
        if (fread(row_data, 1, row_padded, fp) != row_padded) {
            ESP_LOGE(TAG, "Get Bmpdata Failure");
            break;
        }

        int display_y = height - 1 - y;
        if (Ystart + display_y >= Paint.Height) {
            continue;
        }

        for (int x = 0; x < width; x++) {
            if (Xstart + x >= Paint.Width) {
                break;
            }

            int offset = x * 3;
            uint8_t r = row_data[offset + 2];  // BMP is BGR
            uint8_t g = row_data[offset + 1];
            uint8_t b = row_data[offset + 0];

            // Paint pixel directly
            Paint_SetPixel(Xstart + x, Ystart + display_y, map_rgb(r, g, b));
        }
    }

    heap_caps_free(row_data);
    fclose(fp);

    if (y < height) {
        // A read failed partway through (seen live: an SD card I/O glitch
        // mid-file, sdmmc_read_sectors_dma). Rows are stored bottom-to-top, so
        // whatever got drawn before the break is the BOTTOM of the image -
        // the rest of the panel is just whatever Paint_Clear() left it as
        // (white), not a decode of this file. This used to fall through to
        // the same "return 0" as a real success, so the caller displayed a
        // half-blank panel and logged it as done; report failure instead,
        // like every other error path in this function already does.
        ESP_LOGE(TAG, "BMP read incomplete: only %d of %d row(s) decoded", y, height);
        return 1;
    }

    ESP_LOGI(TAG, "BMP displayed successfully (stream processing)");
    return 0;
}

UBYTE GUI_ReadBmp_RGB_6Color(const char *path, UWORD Xstart, UWORD Ystart)
{
    return read_bmp24_mapped(path, Xstart, Ystart, GUI_RGBToSpectra6);
}

UBYTE GUI_ReadBmp_RGB_Gray16(const char *path, UWORD Xstart, UWORD Ystart)
{
    return read_bmp24_mapped(path, Xstart, Ystart, GUI_RGBToGray16);
}
