// random_rotation.c: one random rotation from storage, with the album walk
// and the panel faked: every image once before any repeats (#114), and an
// image that won't display neither stalls the cycle nor blames the panel.

#include <gtest/gtest.h>
#include <unistd.h>

#include <map>
#include <random>
#include <set>
#include <string>
#include <vector>

extern "C" {
#include "random_rotation.h"
#include "shown_history.h"
}

namespace
{

struct FakeFrame {
    std::vector<std::string> images;
    std::set<std::string> broken;
    bool panel_down = false;
    std::mt19937 rng{42};
    std::vector<std::string> attempts;
};

void OfferAll(image_pick_t *pick, void *ctx)
{
    auto *f = static_cast<FakeFrame *>(ctx);
    for (const auto &p : f->images) {
        image_pick_offer(pick, p.c_str(), f->rng());
    }
}

random_show_result_t Show(const char *path, void *ctx)
{
    auto *f = static_cast<FakeFrame *>(ctx);
    f->attempts.push_back(path);
    if (f->panel_down) {
        return RANDOM_PANEL_DOWN;
    }
    return f->broken.count(path) ? RANDOM_IMAGE_FAILED : RANDOM_SHOWN;
}

std::vector<std::string> Album(int n)
{
    std::vector<std::string> v;
    for (int i = 0; i < n; i++) {
        v.push_back("/storage/images/A/p" + std::to_string(i) + ".epdgz");
    }
    return v;
}

class RandomRotationTest : public ::testing::Test
{
   protected:
    void SetUp() override
    {
        history_ = ::testing::TempDir() + "random_rotation_" + std::to_string(getpid());
        unlink(history_.c_str());
    }
    void TearDown() override
    {
        unlink(history_.c_str());
    }

    // One rotation; the panel's image follows what was shown
    bool Rotate()
    {
        random_rotation_t r = {history_.c_str(), panel_.c_str(), OfferAll, Show, &frame_};
        char shown[IMAGE_PICK_PATH_MAX];
        if (!random_rotation_run(&r, shown)) {
            return false;
        }
        panel_ = shown;
        return true;
    }

    std::set<uint32_t> History()
    {
        size_t n = 0;
        uint32_t *h = shown_history_load(history_.c_str(), &n);
        std::set<uint32_t> out(h, h + n);
        free(h);
        return out;
    }

    std::string history_;
    std::string panel_;
    FakeFrame frame_;
};

TEST_F(RandomRotationTest, ShowsEveryImageOnceBeforeAnyRepeats)
{
    frame_.images = Album(12);
    std::vector<std::string> order;
    for (int i = 0; i < 36; i++) {
        ASSERT_TRUE(Rotate());
        order.push_back(panel_);
    }
    for (int cycle = 0; cycle < 3; cycle++) {
        std::set<std::string> once(order.begin() + cycle * 12, order.begin() + cycle * 12 + 12);
        EXPECT_EQ(once.size(), 12u) << "cycle " << cycle;
    }
}

// Two images that never display used to be picked every rotation once the
// good ones had been shown: the cycle never moved on
TEST_F(RandomRotationTest, ImagesThatWontDisplayDontStallTheCycle)
{
    frame_.images = Album(10);
    frame_.broken = {frame_.images[3], frame_.images[7]};
    int shown = 0;
    std::map<std::string, int> counts;
    for (int i = 0; i < 80; i++) {
        if (Rotate()) {
            shown++;
            counts[panel_]++;
        }
    }
    // A rotation fails only when both its pick and the retry are broken
    EXPECT_GE(shown, 75);
    for (const auto &img : frame_.images) {
        if (!frame_.broken.count(img)) {
            EXPECT_GE(counts[img], 8) << img;
        }
    }
}

TEST_F(RandomRotationTest, AFailedImageIsRetriedWithAnotherAndRecorded)
{
    frame_.images = Album(3);
    frame_.broken = {frame_.images[0], frame_.images[1]};
    frame_.rng.seed(1);
    for (int i = 0; i < 2; i++) {
        Rotate();
    }
    // Both broken images were tried and recorded; the good one was shown
    EXPECT_TRUE(History().count(image_pick_hash(frame_.images[0].c_str())));
    EXPECT_TRUE(History().count(image_pick_hash(frame_.images[1].c_str())));
    EXPECT_EQ(panel_, frame_.images[2]);
}

// Not the image's fault: it stays unshown for a later rotation
TEST_F(RandomRotationTest, APanelFailureRecordsNothing)
{
    frame_.images = Album(5);
    frame_.panel_down = true;
    EXPECT_FALSE(Rotate());
    EXPECT_EQ(frame_.attempts.size(), 1u);
    EXPECT_TRUE(History().empty());
}

// The pick that starts a new cycle fails: the retry joins that cycle instead
// of starting another one, which would forget the failed image
TEST_F(RandomRotationTest, AFailureThatStartsANewCycleStaysInIt)
{
    frame_.images = Album(2);
    frame_.broken = {frame_.images[0]};
    panel_ = frame_.images[1];
    for (const auto &img : frame_.images) {
        shown_history_record(history_.c_str(), image_pick_hash(img.c_str()), false);
    }
    ASSERT_TRUE(Rotate());  // picks p0 (not the panel's), fails, falls back to p1
    EXPECT_EQ(frame_.attempts.front(), frame_.images[0]);
    EXPECT_EQ(History(), (std::set<uint32_t>{image_pick_hash(frame_.images[0].c_str()),
                                             image_pick_hash(frame_.images[1].c_str())}));
}

TEST_F(RandomRotationTest, NoImagesShowsNothing)
{
    EXPECT_FALSE(Rotate());
    EXPECT_TRUE(frame_.attempts.empty());
}

}  // namespace
