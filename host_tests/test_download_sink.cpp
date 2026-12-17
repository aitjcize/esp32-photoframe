// download_sink.c: writing a URL download to storage, and noticing when the
// storage can't hold it

#include <gtest/gtest.h>

#include <string>

extern "C" {
#include "download_sink.h"
#include "limited_file.h"
}

namespace
{

TEST(DownloadSink, StoresABodyThatFits)
{
    download_sink_t sink;
    download_sink_open(&sink, limited_file_open(1000));
    download_sink_expect(&sink, 600, 1000);
    std::string chunk(300, 'x');
    EXPECT_TRUE(download_sink_write(&sink, chunk.data(), chunk.size()));
    EXPECT_TRUE(download_sink_write(&sink, chunk.data(), chunk.size()));
    EXPECT_TRUE(download_sink_close(&sink));
    EXPECT_EQ(limited_file_stored(), 600u);
    EXPECT_FALSE(sink.too_large);
}

// The storage fills mid-body: the sink stops writing instead of failing on
// every chunk, and the download is reported as not stored
TEST(DownloadSink, StopsAtTheFirstWriteThatFails)
{
    download_sink_t sink;
    download_sink_open(&sink, limited_file_open(10000));
    std::string chunk(4096, 'x');
    int accepted = 0;
    for (int i = 0; i < 10; i++) {
        if (download_sink_write(&sink, chunk.data(), chunk.size())) {
            accepted++;
        }
    }
    EXPECT_LT(accepted, 10);
    size_t stored = limited_file_stored();
    for (int i = 0; i < 5; i++) {
        EXPECT_FALSE(download_sink_write(&sink, chunk.data(), chunk.size()));
    }
    EXPECT_EQ(limited_file_stored(), stored);  // no write tried after the failure
    EXPECT_FALSE(download_sink_close(&sink));
    EXPECT_FALSE(sink.too_large);
}

// The last bytes sit in the stdio buffer, and only fclose finds no room
TEST(DownloadSink, AFailedCloseMeansNotStored)
{
    download_sink_t sink;
    download_sink_open(&sink, limited_file_open(10));
    EXPECT_TRUE(download_sink_write(&sink, "0123456789abcdef", 16));  // buffered
    EXPECT_FALSE(download_sink_close(&sink));
}

TEST(DownloadSink, RefusesWhatTheFreeSpaceCannotHold)
{
    download_sink_t sink;
    download_sink_open(&sink, limited_file_open(1 << 20));
    download_sink_expect(&sink, 5760054, 2318336);
    EXPECT_TRUE(sink.too_large);
    EXPECT_FALSE(download_sink_write(&sink, "x", 1));
    EXPECT_FALSE(download_sink_close(&sink));
    EXPECT_EQ(limited_file_stored(), 0u);
}

TEST(DownloadSink, AnUnknownFreeSpaceOrLengthIsNotRefused)
{
    download_sink_t sink;
    download_sink_open(&sink, limited_file_open(100));
    download_sink_expect(&sink, 5760054, -1);  // MemFS: unknown
    download_sink_expect(&sink, -1, 50);       // no Content-Length
    EXPECT_FALSE(sink.too_large);
    EXPECT_TRUE(download_sink_write(&sink, "abc", 3));
    EXPECT_TRUE(download_sink_close(&sink));
}

// Only the image response counts, and a transfer that then failed doesn't
// hide it: the rest of the body was being discarded
TEST(DownloadSink, AStorageFailureIsFinalForTheImageResponse)
{
    download_sink_t sink;
    download_sink_open(&sink, limited_file_open(1 << 20));
    download_sink_expect(&sink, 5760054, 1000);
    download_sink_close(&sink);
    EXPECT_TRUE(download_sink_storage_failed(&sink, 200));
    EXPECT_FALSE(download_sink_storage_failed(&sink, 500));  // an error page

    download_sink_open(&sink, limited_file_open(1 << 20));
    EXPECT_TRUE(download_sink_write(&sink, "abc", 3));
    download_sink_close(&sink);
    EXPECT_FALSE(download_sink_storage_failed(&sink, 200));
}

TEST(DownloadSink, ClosesOnlyOnce)
{
    download_sink_t sink;
    download_sink_open(&sink, limited_file_open(100));
    EXPECT_TRUE(download_sink_close(&sink));
    EXPECT_TRUE(download_sink_close(&sink));
}

}  // namespace
