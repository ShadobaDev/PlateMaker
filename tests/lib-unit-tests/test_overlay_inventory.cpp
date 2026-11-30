/**
 * \file
 * \brief Unit tests for ProjectItem's lib-owned overlay inventory — uid minting, SHA-256, dedup, remove.
 *
 * Overlays are a resource inventory parallel to input files: the consumer creates the bitmap, the
 * library inventories it. addOverlay() mints the uid, hashes the content, and dedups identical content.
 *
 * \author ShadobaDev <shadobadev@gmail.com>
 * \date 2026-08-31
 *
 * \copyright Copyright (c) 2026 Bartlomiej Mucha <shadobadev@gmail.com>
 */

#include <gtest/gtest.h>

#include <platemaker/models/project_item.hpp>

#include <filesystem>
#include <fstream>
#include <string>

namespace Platemaker::Models {

namespace {

namespace fs = std::filesystem;

/// A temp directory unique to one test, removed on destruction.
class TempDir {
public:
    explicit TempDir(const std::string& tag)
        : m_path(fs::temp_directory_path() /
                 ("pm-ovl-inv-" + tag + "-" +
                  std::to_string(::testing::UnitTest::GetInstance()->random_seed())))
    {
        fs::remove_all(m_path);
        fs::create_directories(m_path);
    }
    ~TempDir() { std::error_code ec; fs::remove_all(m_path, ec); }

    std::string write(const std::string& name, const std::string& bytes) const
    {
        const fs::path p = m_path / name;
        std::ofstream(p, std::ios::binary) << bytes;
        return p.string();
    }

private:
    fs::path m_path;
};

} // namespace

TEST(OverlayInventoryTest, AddOverlayMintsUidHashesAndPlaces)
{
    TempDir tmp("add");
    const std::string f = tmp.write("a.png", "BUBBLE-BYTES-1");

    ProjectItem proj;
    const std::string uid = proj.addOverlay(f, 0.1, 0.2, 0.35, BlendMode::Multiply);

    ASSERT_EQ(proj.getStripOverlays().size(), 1u);
    const auto& o = proj.getStripOverlays().front();
    EXPECT_EQ(o.uid, uid);
    EXPECT_EQ(o.uid.rfind("ovl-", 0), 0u); // minted with the readable prefix
    EXPECT_FALSE(o.sha256.empty());        // content hashed by the lib
    EXPECT_EQ(o.assetPath, f);
    EXPECT_DOUBLE_EQ(o.xFrac, 0.1);
    EXPECT_DOUBLE_EQ(o.yFrac, 0.2);
    EXPECT_DOUBLE_EQ(o.wFrac, 0.35);
    EXPECT_EQ(o.blend, BlendMode::Multiply);
    EXPECT_TRUE(o.enabled);
}

TEST(OverlayInventoryTest, DedupReusesPathForIdenticalContent)
{
    TempDir tmp("dedup");
    const std::string f1 = tmp.write("a.png", "SAME-BYTES");
    const std::string f2 = tmp.write("b.png", "SAME-BYTES"); // identical content, different path
    const std::string f3 = tmp.write("c.png", "OTHER-BYTES");

    ProjectItem proj;
    const std::string u1 = proj.addOverlay(f1, 0.0, 0.0, 0.0);
    const std::string u2 = proj.addOverlay(f2, 0.05, 0.05, 0.0); // same content → reuse f1's stored path
    const std::string u3 = proj.addOverlay(f3, 0.09, 0.09, 0.0); // different content → keeps its own path

    ASSERT_EQ(proj.getStripOverlays().size(), 3u);
    const auto& ovs = proj.getStripOverlays();

    EXPECT_NE(u1, u2); // distinct placements even when they share a bitmap
    EXPECT_EQ(ovs[0].sha256, ovs[1].sha256);
    EXPECT_EQ(ovs[1].assetPath, f1) << "dedup: identical content reuses the already-stored path";
    EXPECT_NE(ovs[2].sha256, ovs[0].sha256);
    EXPECT_EQ(ovs[2].assetPath, f3);
    // The placement of the deduped overlay is still its own.
    EXPECT_DOUBLE_EQ(ovs[1].xFrac, 0.05);
    EXPECT_DOUBLE_EQ(ovs[1].yFrac, 0.05);

    // An overlay of that content that lost its path has no path to share.
    proj.getStripOverlays()[0].assetPath.clear();
    proj.getStripOverlays()[1].assetPath.clear();
    const std::string f4 = tmp.write("d.png", "SAME-BYTES");
    (void)proj.addOverlay(f4, 0.0, 0.0, 0.0);
    EXPECT_EQ(proj.getStripOverlays().back().assetPath, f4);
}

TEST(OverlayInventoryTest, RemoveOverlayById)
{
    TempDir tmp("remove");
    const std::string f1 = tmp.write("a.png", "AAA");
    const std::string f2 = tmp.write("b.png", "BBB");

    ProjectItem proj;
    const std::string u1 = proj.addOverlay(f1, 0.0, 0.0, 0.0);
    const std::string u2 = proj.addOverlay(f2, 0.0, 0.0, 0.0);

    EXPECT_TRUE(proj.removeOverlay(u1));
    EXPECT_FALSE(proj.removeOverlay("ovl-nonexistent"));
    ASSERT_EQ(proj.getStripOverlays().size(), 1u);
    EXPECT_EQ(proj.getStripOverlays().front().uid, u2);

    // Groups: each a minted uid, empty and enabled; removing one leaves its overlays, in no group.
    const std::string g1 = proj.addOverlayGroup("Page 1");
    const std::string g2 = proj.addOverlayGroup("Page 2");
    EXPECT_EQ(g1.rfind("grp-", 0), 0u);
    EXPECT_NE(g1, g2);
    ASSERT_EQ(proj.getOverlayGroups().size(), 2u);
    EXPECT_EQ(proj.getOverlayGroups()[0].name, "Page 1");
    EXPECT_TRUE(proj.getOverlayGroups()[0].enabled);
    const std::string u3 = proj.addOverlay(f1, 0.0, 0.0, 0.0);
    proj.getStripOverlays()[0].groupUid = g1;
    proj.getStripOverlays()[1].groupUid = g2;
    EXPECT_TRUE(proj.removeOverlayGroup(g1));
    EXPECT_FALSE(proj.removeOverlayGroup(g1));
    ASSERT_EQ(proj.getOverlayGroups().size(), 1u);
    ASSERT_EQ(proj.getStripOverlays().size(), 2u) << "its overlays stay";
    EXPECT_TRUE(proj.getStripOverlays()[0].groupUid.empty());
    EXPECT_EQ(proj.getStripOverlays()[1].groupUid, g2) << "another group's overlays are untouched";
    EXPECT_EQ(proj.getStripOverlays()[1].uid, u3);
}

TEST(OverlayInventoryTest, AnUnhashableAssetIsAddedWithoutDedup)
{
    // No hash, no content identity: two unreadable assets are kept as given, never merged by path.
    TempDir     tmp("unhashable");
    ProjectItem proj;
    const std::string missingA = (fs::temp_directory_path() / "pm-ovl-missing-a.svg").string();
    const std::string missingB = (fs::temp_directory_path() / "pm-ovl-missing-b.svg").string();
    (void)proj.addOverlay(missingA, 0.0, 0.0, 0.0);
    (void)proj.addOverlay(missingB, 0.0, 0.0, 0.0);
    ASSERT_EQ(proj.getStripOverlays().size(), 2u);
    EXPECT_TRUE(proj.getStripOverlays()[0].sha256.empty());
    EXPECT_EQ(proj.getStripOverlays()[0].assetPath, missingA);
    EXPECT_EQ(proj.getStripOverlays()[1].assetPath, missingB);
}

} // namespace Platemaker::Models
