// Random rotation picks during the album walk (#165): every image equally
// likely, the image on the panel only when there is nothing else, and an image
// that just failed to display never. With the history of the cycle
// (shown_history.c), every image is shown once before any repeats (#114).

#include <gtest/gtest.h>
#include <unistd.h>

#include <algorithm>
#include <map>
#include <random>
#include <set>
#include <string>
#include <vector>

extern "C" {
#include "image_pick.h"
#include "shown_history.h"
}

namespace
{

std::vector<std::string> album(int n)
{
    std::vector<std::string> paths;
    for (int i = 0; i < n; i++) {
        paths.push_back("/sdcard/images/Album/photo" + std::to_string(i) + ".epdgz");
    }
    return paths;
}

const char *pick_from(image_pick_t *pick, const std::vector<std::string> &paths, std::mt19937 &rng,
                      const char *avoid = nullptr, const char *exclude = nullptr)
{
    image_pick_init(pick, avoid, exclude);
    for (const auto &p : paths) {
        image_pick_offer(pick, p.c_str(), rng());
    }
    return image_pick_finish(pick);
}

TEST(ImagePick, NothingOfferedPicksNothing)
{
    image_pick_t pick;
    image_pick_init(&pick, nullptr, nullptr);
    EXPECT_EQ(image_pick_finish(&pick), nullptr);
}

TEST(ImagePick, EveryImageIsEquallyLikely)
{
    const auto paths = album(10);
    std::mt19937 rng(1);
    image_pick_t pick;
    std::map<std::string, int> counts;
    const int trials = 100000;
    for (int t = 0; t < trials; t++) {
        counts[pick_from(&pick, paths, rng)]++;
    }
    ASSERT_EQ(counts.size(), paths.size());
    for (const auto &[path, count] : counts) {
        // Expected 10000 each; 5 standard deviations is about 475
        EXPECT_NEAR(count, trials / 10, 500) << path;
    }
}

TEST(ImagePick, NeverRepeatsTheImageOnThePanel)
{
    const auto paths = album(5);
    std::mt19937 rng(2);
    image_pick_t pick;
    std::map<std::string, int> counts;
    for (int t = 0; t < 50000; t++) {
        counts[pick_from(&pick, paths, rng, paths[2].c_str())]++;
    }
    EXPECT_EQ(counts.count(paths[2]), 0u);
    EXPECT_EQ(counts.size(), 4u);
    for (const auto &[path, count] : counts) {
        EXPECT_NEAR(count, 50000 / 4, 500) << path;
    }
}

TEST(ImagePick, RepeatsTheImageOnThePanelWhenItIsTheOnlyOne)
{
    const auto paths = album(1);
    std::mt19937 rng(3);
    image_pick_t pick;
    // A separate buffer, as the caller's last-shown path is
    std::string last = paths[0];
    EXPECT_STREQ(pick_from(&pick, paths, rng, last.c_str()), paths[0].c_str());
}

TEST(ImagePick, NeverPicksAnExcludedImage)
{
    const auto paths = album(3);
    std::mt19937 rng(4);
    image_pick_t pick;
    for (int t = 0; t < 1000; t++) {
        const char *got = pick_from(&pick, paths, rng, paths[0].c_str(), paths[1].c_str());
        ASSERT_STREQ(got, paths[2].c_str());
    }
    // Excluding the only other image falls back to the one on the panel...
    const std::vector<std::string> two(paths.begin(), paths.begin() + 2);
    EXPECT_STREQ(pick_from(&pick, two, rng, paths[0].c_str(), paths[1].c_str()), paths[0].c_str());
    // ...and excluding everything picks nothing
    const std::vector<std::string> one(paths.begin(), paths.begin() + 1);
    EXPECT_EQ(pick_from(&pick, one, rng, nullptr, paths[0].c_str()), nullptr);
}

TEST(ImagePick, EmptyAvoidAndExcludeMeanNone)
{
    // The caller passes its last-shown buffer even when nothing was shown yet
    const auto paths = album(1);
    std::mt19937 rng(5);
    image_pick_t pick;
    EXPECT_STREQ(pick_from(&pick, paths, rng, "", ""), paths[0].c_str());
}

TEST(ImagePick, ThousandsOfImagesNeedNoMoreMemory)
{
    // The pick is one fixed-size struct, whatever the album size
    const auto paths = album(5000);
    std::mt19937 rng(6);
    image_pick_t pick;
    const char *got = pick_from(&pick, paths, rng, paths[0].c_str());
    ASSERT_NE(got, nullptr);
    EXPECT_STRNE(got, paths[0].c_str());
    EXPECT_EQ(pick.candidates, 4999u);
}

// --- the cycle's history (#114) ----------------------------------------------

std::vector<uint32_t> sorted_hashes(const std::vector<std::string> &paths)
{
    std::vector<uint32_t> h;
    for (const auto &p : paths) {
        h.push_back(image_pick_hash(p.c_str()));
    }
    std::sort(h.begin(), h.end());
    return h;
}

TEST(ImagePickHistory, PicksOnlyImagesNotYetShownAllEquallyLikely)
{
    const auto paths = album(10);
    const auto shown = sorted_hashes({paths.begin(), paths.begin() + 6});
    std::mt19937 rng(7);
    image_pick_t pick;
    std::map<std::string, int> counts;
    for (int t = 0; t < 40000; t++) {
        image_pick_init(&pick, nullptr, nullptr);
        image_pick_use_history(&pick, shown.data(), shown.size());
        for (const auto &p : paths) {
            image_pick_offer(&pick, p.c_str(), rng());
        }
        counts[image_pick_finish(&pick)]++;
        ASSERT_FALSE(pick.new_cycle);
    }
    ASSERT_EQ(counts.size(), 4u);
    for (const auto &[path, count] : counts) {
        EXPECT_GE(path, paths[6]);
        EXPECT_NEAR(count, 10000, 500) << path;
    }
}

TEST(ImagePickHistory, AllShownStartsANewCycleAwayFromThePanel)
{
    const auto paths = album(4);
    const auto shown = sorted_hashes(paths);
    std::mt19937 rng(8);
    image_pick_t pick;
    std::set<std::string> seen;
    for (int t = 0; t < 1000; t++) {
        image_pick_init(&pick, paths[1].c_str(), nullptr);
        image_pick_use_history(&pick, shown.data(), shown.size());
        for (const auto &p : paths) {
            image_pick_offer(&pick, p.c_str(), rng());
        }
        const char *got = image_pick_finish(&pick);
        ASSERT_TRUE(pick.new_cycle);
        ASSERT_STRNE(got, paths[1].c_str());
        seen.insert(got);
    }
    EXPECT_EQ(seen.size(), 3u);
}

class ShownHistoryTest : public ::testing::Test
{
   protected:
    void SetUp() override
    {
        path_ = ::testing::TempDir() + "shown_history_" + std::to_string(getpid());
        unlink(path_.c_str());
    }
    void TearDown() override
    {
        unlink(path_.c_str());
    }
    std::vector<uint32_t> Load()
    {
        size_t n = 0;
        uint32_t *h = shown_history_load(path_.c_str(), &n);
        std::vector<uint32_t> out(h, h + n);
        free(h);
        return out;
    }
    std::string path_;
};

// Rotations on a frame: load, pick (not the panel's image), record
TEST_F(ShownHistoryTest, EveryImageOnceBeforeAnyRepeats)
{
    const auto paths = album(20);
    std::mt19937 rng(9);
    std::vector<std::string> order;
    std::string panel;
    for (int r = 0; r < 60; r++) {
        auto shown = Load();
        image_pick_t pick;
        image_pick_init(&pick, panel.c_str(), nullptr);
        image_pick_use_history(&pick, shown.data(), shown.size());
        for (const auto &p : paths) {
            image_pick_offer(&pick, p.c_str(), rng());
        }
        panel = image_pick_finish(&pick);
        ASSERT_TRUE(
            shown_history_record(path_.c_str(), image_pick_hash(panel.c_str()), pick.new_cycle));
        order.push_back(panel);
    }
    for (int cycle = 0; cycle < 3; cycle++) {
        std::set<std::string> once(order.begin() + cycle * 20, order.begin() + cycle * 20 + 20);
        EXPECT_EQ(once.size(), 20u) << "cycle " << cycle;
    }
    for (size_t i = 1; i < order.size(); i++) {
        EXPECT_NE(order[i], order[i - 1]);
    }
}

TEST_F(ShownHistoryTest, NoFileIsAnEmptyHistory)
{
    EXPECT_TRUE(Load().empty());
}

TEST_F(ShownHistoryTest, LoadsSortedAndANewCycleStartsOver)
{
    ASSERT_TRUE(shown_history_record(path_.c_str(), 30, false));
    ASSERT_TRUE(shown_history_record(path_.c_str(), 10, false));
    ASSERT_TRUE(shown_history_record(path_.c_str(), 20, false));
    EXPECT_EQ(Load(), (std::vector<uint32_t>{10, 20, 30}));
    ASSERT_TRUE(shown_history_record(path_.c_str(), 5, true));
    EXPECT_EQ(Load(), (std::vector<uint32_t>{5}));
}

// Power lost mid-append leaves a partial entry, which is dropped
TEST_F(ShownHistoryTest, IgnoresAPartialEntry)
{
    ASSERT_TRUE(shown_history_record(path_.c_str(), 7, false));
    FILE *fp = fopen(path_.c_str(), "ab");
    fputs("xy", fp);
    fclose(fp);
    EXPECT_EQ(Load(), (std::vector<uint32_t>{7}));
}

// Appending after the partial entry would misalign every later one
TEST_F(ShownHistoryTest, RecordsAfterAPartialEntryStayAligned)
{
    ASSERT_TRUE(shown_history_record(path_.c_str(), 7, false));
    FILE *fp = fopen(path_.c_str(), "ab");
    fputs("xy", fp);
    fclose(fp);
    ASSERT_TRUE(shown_history_record(path_.c_str(), 8, false));
    ASSERT_TRUE(shown_history_record(path_.c_str(), 9, false));
    EXPECT_EQ(Load(), (std::vector<uint32_t>{7, 8, 9}));
}

TEST_F(ShownHistoryTest, AFullHistoryStartsOver)
{
    for (uint32_t i = 0; i < SHOWN_HISTORY_MAX; i++) {
        ASSERT_TRUE(shown_history_record(path_.c_str(), i, false));
    }
    EXPECT_EQ(Load().size(), (size_t) SHOWN_HISTORY_MAX);
    ASSERT_TRUE(shown_history_record(path_.c_str(), 99999, false));
    EXPECT_EQ(Load(), (std::vector<uint32_t>{99999}));
}

}  // namespace
