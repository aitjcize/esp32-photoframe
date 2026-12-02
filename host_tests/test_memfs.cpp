// The RAM filesystem boards without persistent storage mount at
// FS_MOUNT_POINT (components/memfs). The tests call the callbacks memfs
// registers with the VFS, the way newlib's open/read/write reach them.

#include <fcntl.h>
#include <gtest/gtest.h>
#include <sys/stat.h>

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <string>

extern "C" {
#include "esp_vfs.h"
#include "memfs.h"
}

namespace
{

esp_vfs_t g_vfs;
std::string g_base;
int g_registrations = 0;

}  // namespace

extern "C" esp_err_t esp_vfs_register(const char *base_path, const esp_vfs_t *vfs, void *ctx)
{
    (void) ctx;
    g_vfs = *vfs;
    g_base = base_path;
    g_registrations++;
    return ESP_OK;
}

extern "C" esp_err_t esp_vfs_unregister(const char *base_path)
{
    (void) base_path;
    g_base.clear();
    return ESP_OK;
}

namespace
{

class MemfsTest : public ::testing::Test
{
   protected:
    void SetUp() override
    {
        ASSERT_EQ(memfs_mount("/storage", 4), ESP_OK);
    }

    void TearDown() override
    {
        memfs_unmount("/storage");
    }

    int Open(const char *path, int flags)
    {
        return g_vfs.open_p(nullptr, path, flags, 0644);
    }

    ssize_t Write(int fd, const std::string &data)
    {
        return g_vfs.write_p(nullptr, fd, data.data(), data.size());
    }

    std::string ReadAll(int fd)
    {
        std::string out;
        char buf[7];  // odd size: reads end mid-buffer
        ssize_t n;
        while ((n = g_vfs.read_p(nullptr, fd, buf, sizeof(buf))) > 0) {
            out.append(buf, static_cast<size_t>(n));
        }
        return out;
    }

    void WriteFile(const char *path, const std::string &data)
    {
        int fd = Open(path, O_WRONLY | O_CREAT | O_TRUNC);
        ASSERT_GE(fd, 0);
        ASSERT_EQ(Write(fd, data), static_cast<ssize_t>(data.size()));
        ASSERT_EQ(g_vfs.close_p(nullptr, fd), 0);
    }

    std::string ReadFile(const char *path)
    {
        int fd = Open(path, O_RDONLY);
        if (fd < 0) {
            return "<missing>";
        }
        std::string s = ReadAll(fd);
        g_vfs.close_p(nullptr, fd);
        return s;
    }

    off_t Size(const char *path)
    {
        struct stat st;
        return g_vfs.stat_p(nullptr, path, &st) == 0 ? st.st_size : -1;
    }
};

TEST_F(MemfsTest, MountRegistersTheCallbacksOnce)
{
    EXPECT_EQ(g_base, "/storage");
    EXPECT_EQ(g_vfs.flags, ESP_VFS_FLAG_CONTEXT_PTR);
    EXPECT_EQ(memfs_mount("/storage", 4), ESP_ERR_INVALID_STATE);
}

TEST_F(MemfsTest, WrittenDataReadsBack)
{
    WriteFile("/.current.png", "hello memfs");
    EXPECT_EQ(ReadFile("/.current.png"), "hello memfs");
    // The leading slash is optional
    EXPECT_EQ(ReadFile(".current.png"), "hello memfs");
    EXPECT_EQ(Size("/.current.png"), 11);
}

TEST_F(MemfsTest, LargeFilesGrowInPages)
{
    std::string big(100000, '\0');
    for (size_t i = 0; i < big.size(); i++) {
        big[i] = static_cast<char>(i * 31);
    }
    int fd = Open("/big", O_WRONLY | O_CREAT);
    ASSERT_GE(fd, 0);
    // Written in uneven pieces, as a decoder would
    for (size_t off = 0; off < big.size(); off += 3333) {
        std::string piece = big.substr(off, 3333);
        ASSERT_EQ(Write(fd, piece), static_cast<ssize_t>(piece.size()));
    }
    g_vfs.close_p(nullptr, fd);
    EXPECT_EQ(ReadFile("/big"), big);
    // Capacity is counted in 4 KiB pages
    EXPECT_EQ(memfs_get_total_used(), static_cast<size_t>((100000 + 4095) / 4096 * 4096));
}

TEST_F(MemfsTest, OpenFlags)
{
    EXPECT_EQ(Open("/missing", O_RDONLY), -1);
    EXPECT_EQ(errno, ENOENT);

    WriteFile("/f", "abcdef");
    EXPECT_EQ(Open("/f", O_WRONLY | O_CREAT | O_EXCL), -1);
    EXPECT_EQ(errno, EEXIST);

    // Append starts at the end
    int fd = Open("/f", O_WRONLY | O_APPEND);
    ASSERT_GE(fd, 0);
    Write(fd, "gh");
    g_vfs.close_p(nullptr, fd);
    EXPECT_EQ(ReadFile("/f"), "abcdefgh");

    // Truncate empties it; without truncation a write overwrites in place
    fd = Open("/f", O_WRONLY);
    Write(fd, "XY");
    g_vfs.close_p(nullptr, fd);
    EXPECT_EQ(ReadFile("/f"), "XYcdefgh");
    fd = Open("/f", O_WRONLY | O_TRUNC);
    g_vfs.close_p(nullptr, fd);
    EXPECT_EQ(Size("/f"), 0);
}

TEST_F(MemfsTest, SeekAndFstat)
{
    WriteFile("/s", "0123456789");
    int fd = Open("/s", O_RDWR);
    ASSERT_GE(fd, 0);
    EXPECT_EQ(g_vfs.lseek_p(nullptr, fd, 4, SEEK_SET), 4);
    char c;
    ASSERT_EQ(g_vfs.read_p(nullptr, fd, &c, 1), 1);
    EXPECT_EQ(c, '4');
    EXPECT_EQ(g_vfs.lseek_p(nullptr, fd, 2, SEEK_CUR), 7);
    ASSERT_EQ(g_vfs.read_p(nullptr, fd, &c, 1), 1);
    EXPECT_EQ(c, '7');
    EXPECT_EQ(g_vfs.lseek_p(nullptr, fd, -1, SEEK_END), 9);
    EXPECT_EQ(g_vfs.lseek_p(nullptr, fd, 0, 99), -1);
    EXPECT_EQ(errno, EINVAL);

    // Writing past the end leaves a gap and grows the file
    EXPECT_EQ(g_vfs.lseek_p(nullptr, fd, 12, SEEK_SET), 12);
    Write(fd, "Z");
    struct stat st;
    ASSERT_EQ(g_vfs.fstat_p(nullptr, fd, &st), 0);
    EXPECT_EQ(st.st_size, 13);
    EXPECT_TRUE(S_ISREG(st.st_mode));

    // Reading at or past the end gives 0
    EXPECT_EQ(g_vfs.lseek_p(nullptr, fd, 20, SEEK_SET), 20);
    EXPECT_EQ(g_vfs.read_p(nullptr, fd, &c, 1), 0);
    g_vfs.close_p(nullptr, fd);
}

TEST_F(MemfsTest, BadDescriptorsFail)
{
    char c;
    struct stat st;
    for (int fd : {-1, 0, 7, 8, 1000}) {
        EXPECT_EQ(g_vfs.write_p(nullptr, fd, "x", 1), -1) << fd;
        EXPECT_EQ(errno, EBADF);
        EXPECT_EQ(g_vfs.read_p(nullptr, fd, &c, 1), -1) << fd;
        EXPECT_EQ(g_vfs.lseek_p(nullptr, fd, 0, SEEK_SET), -1) << fd;
        EXPECT_EQ(g_vfs.close_p(nullptr, fd), -1) << fd;
        EXPECT_EQ(g_vfs.fstat_p(nullptr, fd, &st), -1) << fd;
    }
    // A closed descriptor is no longer valid
    WriteFile("/f", "x");
    int fd = Open("/f", O_RDONLY);
    g_vfs.close_p(nullptr, fd);
    EXPECT_EQ(g_vfs.read_p(nullptr, fd, &c, 1), -1);
}

// max_files files, and twice as many descriptors
TEST_F(MemfsTest, FileAndDescriptorLimits)
{
    for (const char *p : {"/a", "/b", "/c", "/d"}) {
        WriteFile(p, p);
    }
    EXPECT_EQ(Open("/e", O_WRONLY | O_CREAT), -1);
    EXPECT_EQ(errno, ENOSPC);

    int fds[8];
    for (int i = 0; i < 8; i++) {
        fds[i] = Open("/a", O_RDONLY);
        ASSERT_GE(fds[i], 0);
    }
    EXPECT_EQ(Open("/a", O_RDONLY), -1);
    EXPECT_EQ(errno, ENFILE);
    for (int fd : fds) {
        g_vfs.close_p(nullptr, fd);
    }
}

TEST_F(MemfsTest, UnlinkFreesTheSlot)
{
    WriteFile("/a", "aaaa");
    EXPECT_GT(memfs_get_total_used(), 0u);
    EXPECT_EQ(g_vfs.unlink_p(nullptr, "/a"), 0);
    EXPECT_EQ(Size("/a"), -1);
    EXPECT_EQ(memfs_get_total_used(), 0u);
    EXPECT_EQ(g_vfs.unlink_p(nullptr, "/a"), -1);
    EXPECT_EQ(errno, ENOENT);

    // An empty file has no data to free
    int fd = Open("/empty", O_WRONLY | O_CREAT);
    g_vfs.close_p(nullptr, fd);
    EXPECT_EQ(g_vfs.unlink_p(nullptr, "empty"), 0);
}

TEST_F(MemfsTest, OpenFilesCannotBeRemovedOrRenamed)
{
    WriteFile("/a", "a");
    WriteFile("/b", "b");
    int fd = Open("/a", O_RDONLY);
    EXPECT_EQ(g_vfs.unlink_p(nullptr, "/a"), -1);
    EXPECT_EQ(errno, EBUSY);
    EXPECT_EQ(g_vfs.rename_p(nullptr, "/a", "/c"), -1);
    EXPECT_EQ(errno, EBUSY);
    // Nor replaced by a rename onto them
    EXPECT_EQ(g_vfs.rename_p(nullptr, "/b", "/a"), -1);
    EXPECT_EQ(errno, EBUSY);
    g_vfs.close_p(nullptr, fd);
}

// The display flow publishes a file by renaming it over the old one
TEST_F(MemfsTest, RenameReplacesTheDestination)
{
    WriteFile("/.current.tmp", "new image");
    WriteFile("/.current.png", "old image");
    EXPECT_EQ(g_vfs.rename_p(nullptr, "/.current.tmp", "/.current.png"), 0);
    EXPECT_EQ(ReadFile("/.current.png"), "new image");
    EXPECT_EQ(Size("/.current.tmp"), -1);

    EXPECT_EQ(g_vfs.rename_p(nullptr, "/.current.png", "plain"), 0);
    EXPECT_EQ(ReadFile("/plain"), "new image");

    EXPECT_EQ(g_vfs.rename_p(nullptr, "/missing", "/x"), -1);
    EXPECT_EQ(errno, ENOENT);
    EXPECT_EQ(memfs_get_total_used(), 4096u);  // one file left
}

TEST_F(MemfsTest, UnmountFreesEverything)
{
    WriteFile("/a", "a");
    WriteFile("/b", std::string(5000, 'b'));
    EXPECT_EQ(memfs_get_total_used(), 4096u + 8192u);
    memfs_unmount("/storage");
    EXPECT_EQ(memfs_get_total_used(), 0u);
    EXPECT_EQ(g_base, "");
    // Mountable again, empty
    ASSERT_EQ(memfs_mount("/storage", 2), ESP_OK);
    EXPECT_EQ(Size("/a"), -1);
}

}  // namespace
