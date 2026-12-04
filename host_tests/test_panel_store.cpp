// Tests for panel_store.c: the panel remembered across boots and factory
// resets, and the old mirror setting turned into the panel it was for (#161)
#include <gtest/gtest.h>

#include <string>

#include "cJSON.h"
#include "fake_nvs.h"

extern "C" {
#include "config.h"
#include "epaper.h"
#include "panel_store.h"
}

namespace
{

void noop_init(const epaper_config_t *, const epaper_panel_t *) {}
void noop_image(uint8_t *) {}
void noop_clear(uint8_t *, uint8_t) {}
void noop(void) {}
void noop_mirror(bool) {}
uint16_t zero(void)
{
    return 0;
}

const epaper_driver_t kDriver = {noop_init,   noop_image, noop_clear, noop,
                                 noop_mirror, nullptr,    zero,       zero};
const epaper_panel_t kEd103 = {"10in3_ed103tc2", "ED103TC2", "gc16", nullptr,
                               &kDriver,         true,       false};
const epaper_panel_t kEs103 = {"10in3_es103tc1", "ES103TC1", "gc16", nullptr, &kDriver, true, true};
const epaper_panel_t *const kEe03[] = {&kEd103, &kEs103};
const epaper_panel_t *const kE1003[] = {&kEd103};

const epaper_panel_t *const *g_panels = kEe03;
// What the web flasher left in the "panel" partition, "" for nothing
std::string g_hint;
size_t g_count = 2;

const std::string NS = NVS_NAMESPACE;
const std::string PANEL_NS = NVS_PANEL_NAMESPACE;

std::string StoredPanel()
{
    std::string id;
    return fake_nvs_get_str_value(PANEL_NS, NVS_PANEL_ID_KEY, &id) ? id : "";
}

class PanelStoreTest : public ::testing::Test
{
   protected:
    void SetUp() override
    {
        fake_nvs_reset();
        g_panels = kEe03;
        g_count = 2;
        epaper_select(nullptr);
        g_hint.clear();
    }
};

}  // namespace

extern "C" bool panel_hint_read(char *id, size_t id_len)
{
    if (g_hint.empty() || g_hint.size() >= id_len) {
        return false;
    }
    snprintf(id, id_len, "%s", g_hint.c_str());
    return true;
}

extern "C" void panel_hint_clear(void)
{
    g_hint.clear();
}

extern "C" const epaper_panel_t *const *board_hal_get_panels(size_t *count)
{
    *count = g_count;
    return g_panels;
}

TEST_F(PanelStoreTest, ANewFrameDrivesTheBoardDefault)
{
    panel_store_select();
    EXPECT_EQ(epaper_get_panel(), &kEd103);
    EXPECT_EQ(StoredPanel(), "");  // nothing chosen yet, nothing written
}

TEST_F(PanelStoreTest, TheSavedPanelIsDrivenFromTheNextBoot)
{
    EXPECT_EQ(panel_store_save("10in3_es103tc1"), ESP_OK);
    EXPECT_EQ(StoredPanel(), "10in3_es103tc1");
    panel_store_select();
    EXPECT_EQ(epaper_get_panel(), &kEs103);
}

TEST_F(PanelStoreTest, OnlyTheBoardsOwnPanelsCanBeSaved)
{
    EXPECT_EQ(panel_store_save("7in5_bw"), ESP_ERR_NOT_FOUND);
    EXPECT_EQ(StoredPanel(), "");
}

TEST_F(PanelStoreTest, TheMirrorSettingBecomesTheMirroredPanelOnce)
{
    fake_nvs_put_u8(NS, NVS_DISPLAY_MIRROR_KEY, 1);
    panel_store_select();
    EXPECT_EQ(epaper_get_panel(), &kEs103);
    EXPECT_EQ(StoredPanel(), "10in3_es103tc1");
    EXPECT_FALSE(fake_nvs_has(NVS_NAMESPACE, NVS_DISPLAY_MIRROR_KEY));

    // and the owner can still choose the other panel afterwards
    EXPECT_EQ(panel_store_save("10in3_ed103tc2"), ESP_OK);
    panel_store_select();
    EXPECT_EQ(epaper_get_panel(), &kEd103);
}

TEST_F(PanelStoreTest, TheMirrorSettingIsDroppedWhereNoPanelNeedsIt)
{
    g_panels = kE1003;
    g_count = 1;
    fake_nvs_put_u8(NS, NVS_DISPLAY_MIRROR_KEY, 1);
    panel_store_select();
    EXPECT_EQ(epaper_get_panel(), &kEd103);
    EXPECT_EQ(StoredPanel(), "");
    EXPECT_FALSE(fake_nvs_has(NVS_NAMESPACE, NVS_DISPLAY_MIRROR_KEY));
}

TEST_F(PanelStoreTest, AMirrorSettingThatWasOffIsLeftAlone)
{
    fake_nvs_put_u8(NS, NVS_DISPLAY_MIRROR_KEY, 0);
    panel_store_select();
    EXPECT_EQ(epaper_get_panel(), &kEd103);
    EXPECT_EQ(StoredPanel(), "");
}

TEST_F(PanelStoreTest, AFactoryResetKeepsThePanel)
{
    EXPECT_EQ(panel_store_save("10in3_es103tc1"), ESP_OK);
    panel_store_select();
    fake_nvs_reset();  // nvs_flash_erase()
    EXPECT_EQ(panel_store_keep_after_erase(), ESP_OK);
    EXPECT_EQ(StoredPanel(), "10in3_es103tc1");
}

TEST_F(PanelStoreTest, NothingToKeepBeforeAPanelIsSelected)
{
    EXPECT_EQ(panel_store_keep_after_erase(), ESP_ERR_INVALID_STATE);
}

TEST_F(PanelStoreTest, TheApiListsTheBoardsPanelsAndTheOneDriven)
{
    EXPECT_EQ(panel_store_save("10in3_es103tc1"), ESP_OK);
    panel_store_select();
    cJSON *obj = cJSON_CreateObject();
    panel_store_add_json(obj);
    char *json = cJSON_PrintUnformatted(obj);
    EXPECT_STREQ(
        json,
        R"({"panel":"10in3_es103tc1","panels":[)"
        R"({"id":"10in3_ed103tc2","label":"ED103TC2","display_type":"gc16","connector":null},)"
        R"({"id":"10in3_es103tc1","label":"ES103TC1","display_type":"gc16","connector":null}]})");
    free(json);
    cJSON_Delete(obj);
}

TEST_F(PanelStoreTest, AFailedMigrationKeepsTheMirrorSettingForTheNextBoot)
{
    fake_nvs_put_u8(NS, NVS_DISPLAY_MIRROR_KEY, 1);
    fake_nvs_fail_commit(ESP_FAIL);
    panel_store_select();
    EXPECT_EQ(epaper_get_panel(), &kEs103);  // this boot still drives it
    EXPECT_TRUE(fake_nvs_has(NVS_NAMESPACE, NVS_DISPLAY_MIRROR_KEY));

    fake_nvs_fail_commit(ESP_OK);
    panel_store_select();
    EXPECT_EQ(StoredPanel(), "10in3_es103tc1");
    EXPECT_FALSE(fake_nvs_has(NVS_NAMESPACE, NVS_DISPLAY_MIRROR_KEY));
}

// A 304 for the old panel's picture would leave the new one blank
TEST_F(PanelStoreTest, AnotherPanelForgetsTheImageServersEtag)
{
    panel_store_select();
    fake_nvs_put_str(NS, NVS_IMAGE_ETAG_KEY, "\"abc\"");
    EXPECT_EQ(panel_store_save("10in3_ed103tc2"), ESP_OK);  // the one driven
    EXPECT_TRUE(fake_nvs_has(NVS_NAMESPACE, NVS_IMAGE_ETAG_KEY));
    EXPECT_EQ(panel_store_save("10in3_es103tc1"), ESP_OK);
    EXPECT_FALSE(fake_nvs_has(NVS_NAMESPACE, NVS_IMAGE_ETAG_KEY));
}

// #169: a new EE04 with a 7.5" panel can't show its setup screen on the
// default driver, so the web flasher says which panel it is
TEST_F(PanelStoreTest, ThePanelPickedInTheWebFlasherIsDrivenAndStored)
{
    g_hint = "10in3_es103tc1";
    panel_store_select();
    EXPECT_EQ(epaper_get_panel(), &kEs103);
    EXPECT_EQ(StoredPanel(), "10in3_es103tc1");
    EXPECT_EQ(g_hint, "");  // cleared once stored

    // taken once: the next boot keeps whatever is stored
    EXPECT_EQ(panel_store_save("10in3_ed103tc2"), ESP_OK);
    panel_store_select();
    EXPECT_EQ(epaper_get_panel(), &kEd103);
}

TEST_F(PanelStoreTest, TheWebFlashersPanelWinsOverOneStoredBefore)
{
    EXPECT_EQ(panel_store_save("10in3_ed103tc2"), ESP_OK);
    fake_nvs_put_str(NS, NVS_IMAGE_ETAG_KEY, "\"abc\"");
    g_hint = "10in3_es103tc1";
    panel_store_select();
    EXPECT_EQ(epaper_get_panel(), &kEs103);
    EXPECT_EQ(StoredPanel(), "10in3_es103tc1");
    EXPECT_FALSE(fake_nvs_has(NVS_NAMESPACE, NVS_IMAGE_ETAG_KEY));
}

TEST_F(PanelStoreTest, AWebFlasherPanelTheBoardDoesntHaveIsIgnored)
{
    EXPECT_EQ(panel_store_save("10in3_es103tc1"), ESP_OK);
    g_hint = "7in5_bw";
    panel_store_select();
    EXPECT_EQ(epaper_get_panel(), &kEs103);
    EXPECT_EQ(StoredPanel(), "10in3_es103tc1");
    EXPECT_EQ(g_hint, "");  // never one of this board's: not read again
}

TEST_F(PanelStoreTest, TheWebFlashersPanelStaysUntilItIsStored)
{
    g_hint = "10in3_es103tc1";
    fake_nvs_fail_open(ESP_FAIL);
    panel_store_select();
    EXPECT_EQ(epaper_get_panel(), &kEs103);  // this boot drives it all the same
    EXPECT_EQ(g_hint, "10in3_es103tc1");     // and the next tries again

    fake_nvs_fail_open(ESP_OK);
    panel_store_select();
    EXPECT_EQ(StoredPanel(), "10in3_es103tc1");
    EXPECT_EQ(g_hint, "");
}
