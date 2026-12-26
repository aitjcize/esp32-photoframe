// Albums (album_manager.c): directories under IMAGE_DIRECTORY and the
// enabled-album list kept in NVS. FS_MOUNT_POINT is a relative path (see
// CMakeLists) and every test runs in its own temporary directory, so the
// real path scheme is exercised against the host filesystem.

#include <gtest/gtest.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <string>
#include <vector>

#include "fake_nvs.h"

extern "C" {
#include "album_manager.h"
#include "config.h"

extern bool test_storage_persistent;
extern int test_semaphore_create_fails;
extern int test_semaphore_take_fails;
}

namespace
{

const std::string NS = NVS_NAMESPACE;

bool IsDir(const std::string &path)
{
    struct stat st;
    return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

std::vector<std::string> Take(char **list, int count)
{
    std::vector<std::string> out;
    for (int i = 0; i < count; i++) {
        out.push_back(list[i]);
    }
    album_manager_free_album_list(list, count);
    return out;
}

std::vector<std::string> Enabled()
{
    char **list = nullptr;
    int count = -1;
    EXPECT_EQ(album_manager_get_enabled_albums(&list, &count), ESP_OK);
    return Take(list, count);
}

std::vector<std::string> Listed()
{
    char **list = nullptr;
    int count = -1;
    EXPECT_EQ(album_manager_list_albums(&list, &count), ESP_OK);
    std::vector<std::string> out = Take(list, count);
    std::sort(out.begin(), out.end());
    return out;
}

std::string StoredList()
{
    std::string v;
    return fake_nvs_get_str_value(NS, NVS_ENABLED_ALBUMS_KEY, &v) ? v : "<missing>";
}

class AlbumManagerTest : public ::testing::Test
{
   protected:
    void SetUp() override
    {
        char cwd[4096];
        ASSERT_NE(getcwd(cwd, sizeof(cwd)), nullptr);
        old_cwd_ = cwd;
        std::string tmpl = ::testing::TempDir() + "albums_XXXXXX";
        std::vector<char> buf(tmpl.begin(), tmpl.end());
        buf.push_back('\0');
        ASSERT_NE(mkdtemp(buf.data()), nullptr);
        dir_ = buf.data();
        ASSERT_EQ(chdir(dir_.c_str()), 0);
        ASSERT_EQ(mkdir(FS_MOUNT_POINT, 0755), 0);

        fake_nvs_reset();
        test_storage_persistent = true;
        test_semaphore_create_fails = 0;
        test_semaphore_take_fails = 0;
    }

    void TearDown() override
    {
        test_semaphore_take_fails = 0;
        ASSERT_EQ(chdir(old_cwd_.c_str()), 0);
        std::string cmd = "rm -rf '" + dir_ + "'";
        system(cmd.c_str());
    }

    // A boot with the enabled list as stored (or nothing stored)
    void Boot(const char *stored_list = nullptr)
    {
        fake_nvs_put_str(NS, "unrelated", "x");
        if (stored_list) {
            fake_nvs_put_str(NS, NVS_ENABLED_ALBUMS_KEY, stored_list);
        }
        ASSERT_EQ(album_manager_init(), ESP_OK);
    }

    void MakeAlbum(const std::string &name)
    {
        ASSERT_EQ(mkdir((std::string(IMAGE_DIRECTORY) + "/" + name).c_str(), 0755), 0);
    }

    std::string old_cwd_;
    std::string dir_;
};

TEST_F(AlbumManagerTest, FirstBootCreatesAndEnablesTheDefaultAlbum)
{
    Boot();
    EXPECT_TRUE(IsDir(IMAGE_DIRECTORY));
    EXPECT_TRUE(IsDir(std::string(IMAGE_DIRECTORY) + "/" + DEFAULT_ALBUM_NAME));
    EXPECT_EQ(Enabled(), std::vector<std::string>{DEFAULT_ALBUM_NAME});
    EXPECT_TRUE(album_manager_is_album_enabled(DEFAULT_ALBUM_NAME));
}

// Before anything is saved the namespace doesn't exist; the default album is
// enabled and the list saved
TEST_F(AlbumManagerTest, BootWithoutNamespaceSavesTheDefaultList)
{
    // Start from the empty in-memory list a real boot has
    Boot();
    ASSERT_EQ(album_manager_set_album_enabled(DEFAULT_ALBUM_NAME, false), ESP_OK);
    fake_nvs_reset();

    ASSERT_EQ(album_manager_init(), ESP_OK);
    EXPECT_EQ(Enabled(), std::vector<std::string>{DEFAULT_ALBUM_NAME});
    EXPECT_EQ(StoredList(), DEFAULT_ALBUM_NAME);
}

TEST_F(AlbumManagerTest, BootLoadsTheStoredList)
{
    Boot("Default,Holiday");
    EXPECT_EQ(Enabled(), (std::vector<std::string>{"Default", "Holiday"}));
}

TEST_F(AlbumManagerTest, BootWithoutPersistentStorageTouchesNothing)
{
    test_storage_persistent = false;
    ASSERT_EQ(album_manager_init(), ESP_OK);
    EXPECT_FALSE(IsDir(IMAGE_DIRECTORY));
}

TEST_F(AlbumManagerTest, BootFailsWithoutAMutex)
{
    test_semaphore_create_fails = 1;
    EXPECT_EQ(album_manager_init(), ESP_ERR_NO_MEM);
    test_semaphore_create_fails = 0;
}

// app_main restarts on an error here, so a card that mounts but can't be used
// must not be one; the saved list waits for a card that works
TEST_F(AlbumManagerTest, BootContinuesWithUnusableStorage)
{
    // A file where the images directory should be: nothing can go under it
    std::ofstream(IMAGE_DIRECTORY) << "not a directory";
    fake_nvs_put_str(NS, NVS_ENABLED_ALBUMS_KEY, "Default,Holiday");
    EXPECT_EQ(album_manager_init(), ESP_OK);
    EXPECT_EQ(StoredList(), "Default,Holiday");
}

TEST_F(AlbumManagerTest, CreateAlbumMakesADirectoryOnce)
{
    Boot();
    EXPECT_EQ(album_manager_create_album("Holiday"), ESP_OK);
    EXPECT_TRUE(album_manager_album_exists("Holiday"));
    EXPECT_EQ(album_manager_create_album("Holiday"), ESP_ERR_INVALID_STATE);
    EXPECT_EQ(Listed(), (std::vector<std::string>{"Default", "Holiday"}));
}

TEST_F(AlbumManagerTest, CreateAlbumRefusesNamesOutsideTheImagesFolder)
{
    Boot();
    for (const char *bad : {"", ".", "..", "../up", "a/b", "a\\b", ".hidden", "x..y"}) {
        EXPECT_EQ(album_manager_create_album(bad), ESP_ERR_INVALID_ARG) << bad;
    }
    EXPECT_EQ(album_manager_create_album(nullptr), ESP_ERR_INVALID_ARG);
}

TEST_F(AlbumManagerTest, CreateAlbumReportsFilesystemErrors)
{
    Boot();
    ASSERT_EQ(system((std::string("rm -rf ") + IMAGE_DIRECTORY).c_str()), 0);
    EXPECT_EQ(album_manager_create_album("Holiday"), ESP_FAIL);
}

TEST_F(AlbumManagerTest, DeleteAlbumRemovesItsFilesAndDisablesIt)
{
    Boot();
    ASSERT_EQ(album_manager_create_album("Trip"), ESP_OK);
    ASSERT_EQ(album_manager_set_album_enabled("Trip", true), ESP_OK);
    std::string album = std::string(IMAGE_DIRECTORY) + "/Trip";
    std::ofstream(album + "/a.png") << "png";
    std::ofstream(album + "/a.jpg") << "jpg";

    EXPECT_EQ(album_manager_delete_album("Trip"), ESP_OK);
    EXPECT_FALSE(IsDir(album));
    EXPECT_EQ(Enabled(), std::vector<std::string>{"Default"});
    EXPECT_EQ(StoredList(), "Default");
}

TEST_F(AlbumManagerTest, DeleteAlbumRefusals)
{
    Boot();
    EXPECT_EQ(album_manager_delete_album(DEFAULT_ALBUM_NAME), ESP_ERR_INVALID_ARG);
    EXPECT_TRUE(album_manager_album_exists(DEFAULT_ALBUM_NAME));
    EXPECT_EQ(album_manager_delete_album(".."), ESP_ERR_INVALID_ARG);
    EXPECT_EQ(album_manager_delete_album("Missing"), ESP_ERR_NOT_FOUND);
}

TEST_F(AlbumManagerTest, DeleteAlbumReportsANonEmptySubdirectory)
{
    Boot();
    ASSERT_EQ(album_manager_create_album("Nested"), ESP_OK);
    std::string inner = std::string(IMAGE_DIRECTORY) + "/Nested/sub";
    ASSERT_EQ(mkdir(inner.c_str(), 0755), 0);
    std::ofstream(inner + "/x") << "x";
    // Only files are removed; the leftover directory keeps the album
    EXPECT_EQ(album_manager_delete_album("Nested"), ESP_FAIL);
    EXPECT_TRUE(album_manager_album_exists("Nested"));
}

TEST_F(AlbumManagerTest, EnablingNeedsAnExistingValidAlbum)
{
    Boot();
    EXPECT_EQ(album_manager_set_album_enabled("Missing", true), ESP_ERR_NOT_FOUND);
    EXPECT_EQ(album_manager_set_album_enabled("../x", true), ESP_ERR_INVALID_ARG);
    EXPECT_EQ(album_manager_set_album_enabled("", true), ESP_ERR_INVALID_ARG);
    EXPECT_EQ(album_manager_set_album_enabled(nullptr, false), ESP_ERR_INVALID_ARG);
    EXPECT_EQ(Enabled(), std::vector<std::string>{"Default"});
}

TEST_F(AlbumManagerTest, EnablingTwiceKeepsOneEntryAndOrder)
{
    Boot();
    MakeAlbum("A");
    MakeAlbum("B");
    ASSERT_EQ(album_manager_set_album_enabled("A", true), ESP_OK);
    ASSERT_EQ(album_manager_set_album_enabled("B", true), ESP_OK);
    ASSERT_EQ(album_manager_set_album_enabled("A", true), ESP_OK);
    EXPECT_EQ(Enabled(), (std::vector<std::string>{"Default", "A", "B"}));
    EXPECT_EQ(StoredList(), "Default,A,B");

    ASSERT_EQ(album_manager_set_album_enabled("A", false), ESP_OK);
    EXPECT_EQ(Enabled(), (std::vector<std::string>{"Default", "B"}));
    EXPECT_FALSE(album_manager_is_album_enabled("A"));
    EXPECT_TRUE(album_manager_is_album_enabled("B"));
}

// A name saved before album_name_is_valid() must still be removable
TEST_F(AlbumManagerTest, DisablingTakesAnyStoredName)
{
    Boot("Default,../legacy,Other");
    ASSERT_EQ(album_manager_set_album_enabled("../legacy", false), ESP_OK);
    EXPECT_EQ(Enabled(), (std::vector<std::string>{"Default", "Other"}));
    // Disabling a name not in the list changes nothing
    ASSERT_EQ(album_manager_set_album_enabled("Nope", false), ESP_OK);
    EXPECT_EQ(StoredList(), "Default,Other");
}

TEST_F(AlbumManagerTest, ListEntriesAreTrimmedOfSpaces)
{
    Boot(" Default ,  Holiday,Other  ");
    EXPECT_EQ(Enabled(), (std::vector<std::string>{"Default", "Holiday", "Other"}));
    EXPECT_TRUE(album_manager_is_album_enabled("Holiday"));
    EXPECT_TRUE(album_manager_is_album_enabled("Other"));
    EXPECT_FALSE(album_manager_is_album_enabled("Holi"));
    EXPECT_FALSE(album_manager_is_album_enabled(""));
    EXPECT_FALSE(album_manager_is_album_enabled(nullptr));

    // Rewriting the list stores the trimmed names
    MakeAlbum("New");
    ASSERT_EQ(album_manager_set_album_enabled("New", true), ESP_OK);
    EXPECT_EQ(StoredList(), "Default,Holiday,Other,New");
}

TEST_F(AlbumManagerTest, EmptyListGivesNoAlbums)
{
    Boot("");
    // The empty stored list is replaced by the default album at boot
    EXPECT_EQ(Enabled(), std::vector<std::string>{"Default"});

    ASSERT_EQ(album_manager_set_album_enabled("Default", false), ESP_OK);
    char **list = reinterpret_cast<char **>(0x1);
    int count = -1;
    EXPECT_EQ(album_manager_get_enabled_albums(&list, &count), ESP_OK);
    EXPECT_EQ(count, 0);
    EXPECT_EQ(list, nullptr);
    EXPECT_EQ(album_manager_get_enabled_albums(nullptr, &count), ESP_ERR_INVALID_ARG);
    EXPECT_EQ(album_manager_get_enabled_albums(&list, nullptr), ESP_ERR_INVALID_ARG);
}

TEST_F(AlbumManagerTest, ListingShowsOnlyVisibleDirectories)
{
    Boot();
    MakeAlbum("Visible");
    MakeAlbum(".hidden");
    std::ofstream(std::string(IMAGE_DIRECTORY) + "/loose.png") << "x";
    EXPECT_EQ(Listed(), (std::vector<std::string>{"Default", "Visible"}));
    EXPECT_EQ(album_manager_list_albums(nullptr, nullptr), ESP_ERR_INVALID_ARG);
}

TEST_F(AlbumManagerTest, ListingAnEmptyOrMissingImagesFolder)
{
    Boot();
    ASSERT_EQ(rmdir((std::string(IMAGE_DIRECTORY) + "/Default").c_str()), 0);
    char **list = reinterpret_cast<char **>(0x1);
    int count = -1;
    EXPECT_EQ(album_manager_list_albums(&list, &count), ESP_OK);
    EXPECT_EQ(count, 0);
    EXPECT_EQ(list, nullptr);

    ASSERT_EQ(rmdir(IMAGE_DIRECTORY), 0);
    EXPECT_EQ(album_manager_list_albums(&list, &count), ESP_FAIL);
}

TEST_F(AlbumManagerTest, AlbumPathAndExistence)
{
    Boot();
    char path[64];
    ASSERT_EQ(album_manager_get_album_path("Default", path, sizeof(path)), ESP_OK);
    EXPECT_EQ(std::string(path), std::string(IMAGE_DIRECTORY) + "/Default");
    EXPECT_EQ(album_manager_get_album_path("../x", path, sizeof(path)), ESP_ERR_INVALID_ARG);
    EXPECT_EQ(album_manager_get_album_path("Default", nullptr, 10), ESP_ERR_INVALID_ARG);
    EXPECT_EQ(album_manager_get_album_path("Default", path, 0), ESP_ERR_INVALID_ARG);

    std::ofstream(std::string(IMAGE_DIRECTORY) + "/file") << "x";
    EXPECT_FALSE(album_manager_album_exists("file"));  // a file, not an album
    EXPECT_FALSE(album_manager_album_exists("Missing"));
    EXPECT_FALSE(album_manager_album_exists(".."));
    EXPECT_TRUE(album_manager_album_exists("Default"));
}

// The HTTP task and the rotation path share the list under a mutex; a lock
// that can't be taken in time fails safe
TEST_F(AlbumManagerTest, LockTimeoutsFailSafe)
{
    Boot();
    test_semaphore_take_fails = 1;
    EXPECT_EQ(album_manager_set_album_enabled("Default", false), ESP_ERR_TIMEOUT);
    EXPECT_FALSE(album_manager_is_album_enabled("Default"));
    char **list = reinterpret_cast<char **>(0x1);
    int count = -1;
    EXPECT_EQ(album_manager_get_enabled_albums(&list, &count), ESP_ERR_TIMEOUT);
    EXPECT_EQ(list, nullptr);
    test_semaphore_take_fails = 0;
    EXPECT_TRUE(album_manager_is_album_enabled("Default"));
}

}  // namespace
