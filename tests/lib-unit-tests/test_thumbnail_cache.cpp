/**
 * \file
 * \brief Unit tests for ThumbnailCache freshness (on-disk preview invalidation).
 *
 * The cache filename is a digest of the source *path* only, so a file overwritten in place — which is
 * exactly what a re-render does to each `output_00N` slice — keeps its digest. These pin that a stale
 * preview is never served: getOrGenerate() must regenerate when the source is newer than the cached
 * thumbnail (the black-band-slice regression), yet must still reuse the cache when nothing changed.
 *
 * VIPS is initialised once for the whole test binary by test_scaled_strip.cpp's global environment, so
 * these tests just synthesise small PNGs on disk.
 *
 * \author ShadobaDev <shadobadev@gmail.com>
 * \date 2026-08-17
 *
 * \copyright Copyright (c) 2026 Bartlomiej Mucha <shadobadev@gmail.com>
 */

#include <gtest/gtest.h>

#include <platemaker/infrastructure/thumbnail_cache/thumbnail_cache.hpp>
#include <platemaker/core/pixel_buffer/pixel_buffer.hpp>

#include <vips/vips.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <latch>
#include <regex>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace Platemaker::Infrastructure {
namespace {

namespace fs = std::filesystem;

/// A temp directory unique to one test, removed on destruction.
class TempDir {
public:
    explicit TempDir(const std::string& tag)
        : m_path(fs::temp_directory_path() /
                 ("platemaker-thumb-" + tag + "-" +
                  std::to_string(::testing::UnitTest::GetInstance()->random_seed())))
    {
        fs::remove_all(m_path);
        fs::create_directories(m_path);
    }
    ~TempDir() { std::error_code ec; fs::remove_all(m_path, ec); }

    [[nodiscard]] std::string file(const std::string& name) const { return (m_path / name).string(); }

private:
    fs::path m_path;
};

/// Writes a synthetic black PNG of the given size to `path` (overwriting) and returns it.
std::string writePng(const std::string& path, int w, int h)
{
    VipsImage* img = nullptr;
    EXPECT_EQ(vips_black(&img, w, h, nullptr), 0) << "vips_black failed: " << vips_error_buffer();
    EXPECT_EQ(vips_image_write_to_file(img, path.c_str(), nullptr), 0)
        << "write failed: " << vips_error_buffer();
    g_object_unref(img);
    return path;
}

/// Pixel dimensions of an image file.
std::pair<int, int> imageSize(const std::string& path)
{
    VipsImage* img = vips_image_new_from_file(path.c_str(), nullptr);
    EXPECT_NE(img, nullptr) << "open failed: " << vips_error_buffer();
    if (!img) return {-1, -1};
    const std::pair<int, int> dims{img->Xsize, img->Ysize};
    g_object_unref(img);
    return dims;
}

/// Writes a JPEG carrying an EXIF Orientation tag and returns its path. libvips maps the "orientation"
/// header field onto the EXIF Orientation tag on JPEG save, so a later vips_thumbnail auto-rotates by it.
std::string writeJpegWithOrientation(const std::string& path, int w, int h, int orientation)
{
    VipsImage* img = nullptr;
    EXPECT_EQ(vips_black(&img, w, h, nullptr), 0) << "vips_black failed: " << vips_error_buffer();
    if (!img) return path;
    vips_image_set_int(img, "orientation", orientation);
    EXPECT_EQ(vips_image_write_to_file(img, path.c_str(), nullptr), 0)
        << "jpeg write failed: " << vips_error_buffer();
    g_object_unref(img);
    return path;
}

// A thumbnail is capped at 200 px wide and never upscaled (VIPS_SIZE_DOWN), so a landscape source
// yields a short thumbnail and a taller source a taller one — the height is what tells the two apart.

TEST(ThumbnailCacheTest, RegeneratesWhenSourceOverwrittenNewer)
{
    TempDir tmp("regen");
    const std::string cacheDir = tmp.file("cache");
    const std::string src      = tmp.file("output_001.png");

    ThumbnailCache cache(cacheDir);

    writePng(src, 400, 200);                              // landscape 2:1
    const std::string thumb1 = cache.getOrGenerate(src);
    const auto [w1, h1] = imageSize(thumb1);
    // vips_thumbnail fits within a 200x200 box, so a landscape source gives a wider-than-tall preview.
    EXPECT_GT(w1, h1) << "landscape source should give a landscape thumbnail";

    // Overwrite the source in place with the opposite shape, and make it strictly newer than the
    // thumbnail (real renders are seconds/minutes apart; pin it so the test can't race the clock).
    writePng(src, 400, 800);                              // portrait — thumbnail should flip to taller-than-wide
    fs::last_write_time(src, fs::last_write_time(thumb1) + std::chrono::seconds(2));

    const std::string thumb2 = cache.getOrGenerate(src);
    EXPECT_EQ(thumb2, thumb1) << "path-only digest should keep the same cache file";

    const auto [w2, h2] = imageSize(thumb2);
    // A stale cache hit would still return the old landscape thumbnail; the fix regenerates it from the
    // new portrait source, so the preview is now taller than wide (and different from the first).
    EXPECT_NE(std::make_pair(w2, h2), std::make_pair(w1, h1))
        << "thumbnail was not regenerated after the source was overwritten";
    EXPECT_GT(h2, w2) << "regenerated thumbnail should be portrait, matching the new source";
}

TEST(ThumbnailCacheTest, ReusesCacheWhenSourceUnchanged)
{
    TempDir tmp("reuse");
    const std::string cacheDir = tmp.file("cache");
    const std::string src      = tmp.file("output_001.png");

    ThumbnailCache cache(cacheDir);

    writePng(src, 400, 200);
    const std::string thumb1  = cache.getOrGenerate(src);
    const auto        thumbT1 = fs::last_write_time(thumb1);

    // Source untouched (older than the thumbnail): a second call must be a pure cache hit and not
    // rewrite the file — guards against over-invalidation regenerating on every access.
    const std::string thumb2 = cache.getOrGenerate(src);
    EXPECT_EQ(thumb2, thumb1);
    EXPECT_EQ(fs::last_write_time(thumb2), thumbT1) << "an unchanged source should not be regenerated";

    // An empty thumbnail (a write cut short) is no thumbnail: it is made again.
    std::ofstream(thumb1, std::ios::binary | std::ios::trunc).close();
    EXPECT_FALSE(cache.isCached(src));
    EXPECT_EQ(cache.getOrGenerate(src), thumb1);
    EXPECT_GT(fs::file_size(thumb1), 0u);

    // A source that is gone cannot vouch for its thumbnail, so it is read again — and that fails.
    fs::remove(src);
    EXPECT_THROW((void)cache.getOrGenerate(src), std::exception);
}

// --- in-RAM overload: generate(sourceFilePath, PixelBuffer) — the Arch C pre-warm path ---------------

Core::PixelBuffer blackBuffer(int w, int h)
{
    VipsImage* img = nullptr;
    EXPECT_EQ(vips_black(&img, w, h, nullptr), 0) << vips_error_buffer();
    return Core::PixelBuffer{img};
}

TEST(ThumbnailCacheTest, GenerateFromInRamImageWritesThumbnailUnderTheSourceDigest)
{
    TempDir tmp("inram");
    ThumbnailCache cache(tmp.file("cache"));

    // sourceFilePath is only the cache key; the pixels come from the in-RAM image, so the file need not
    // exist on disk. A landscape 400x200 source shrinks to a 200x100 preview (fits the 200px box).
    const std::string src   = tmp.file("output_001.jpg");
    const std::string thumb = cache.generateFromImage(src, blackBuffer(400, 200));

    ASSERT_TRUE(fs::exists(thumb));
    EXPECT_EQ(thumb, cache.thumbnailPath(src)) << "filed under the source path's digest";
    const auto [w, h] = imageSize(thumb);
    EXPECT_LE(w, 200);
    EXPECT_LE(h, 200);
    EXPECT_GT(w, h) << "a landscape source should give a landscape thumbnail";
}

TEST(ThumbnailCacheTest, WarmedInRamThumbnailIsServedWithoutReadingTheSource)
{
    TempDir tmp("warm");
    ThumbnailCache cache(tmp.file("cache"));

    // The Arch C guarantee: after the pipeline warms the cache from the in-RAM slice, the consumer's
    // getOrGenerate(path) is a cache hit that never re-reads the output. Prove it by making the on-disk
    // source LANDSCAPE (400x200) but warming from a PORTRAIT in-RAM image (200x400): a cache hit returns
    // the portrait thumbnail, whereas a re-read of the source would return a landscape one.
    const std::string src = writePng(tmp.file("output_001.png"), 400, 200);
    cache.generateFromImage(src, blackBuffer(200, 400));  // warm from RAM (portrait)
    // Make the source strictly older than the warmed thumbnail so the freshness check is a hit.
    fs::last_write_time(src, fs::last_write_time(cache.thumbnailPath(src)) - std::chrono::seconds(2));

    const auto [w, h] = imageSize(cache.getOrGenerate(src));
    EXPECT_GT(h, w) << "getOrGenerate returned the RAM-warmed (portrait) thumbnail — it did not re-open "
                       "the landscape source";
}

// --- EXIF orientation + cache-generation version --------------------------------------------------

TEST(ThumbnailCacheTest, ExifRotatedInputPreviewsUpright)
{
    TempDir tmp("exif");
    ThumbnailCache cache(tmp.file("cache"));

    // A landscape 400x200 JPEG tagged EXIF Orientation 6 (90° CW) *displays* as 200x400 portrait. The
    // preview must follow the display orientation (auto-rotate), giving a taller-than-wide thumbnail.
    // The pre-0.5.0 "no_rotate" path failed this — it left the sideways landscape thumbnail (the bug).
    const std::string src = writeJpegWithOrientation(tmp.file("photo.jpg"), 400, 200, 6);

    const auto [w, h] = imageSize(cache.getOrGenerate(src));
    EXPECT_GT(h, w) << "an EXIF-90° input must preview upright (portrait), not sideways";
}

TEST(ThumbnailCacheTest, ThumbnailFilenameIsASaltedDigest)
{
    TempDir tmp("salt");
    ThumbnailCache cache(tmp.file("cache"));

    // The digest must be salted, so a change in generation logic can re-key the whole cache — a path+mtime
    // cache cannot otherwise detect a logic change against an old-dated source. An unsalted digest is the
    // name a pre-0.5.0 (sideways, EXIF-ignoring) thumbnail has on disk: it must never be served again.
    const std::string src   = tmp.file("photo.jpg");
    const std::string stem  = fs::path(cache.thumbnailPath(src)).stem().string();
    std::ostringstream unsalted;
    unsalted << std::hex << std::setw(16) << std::setfill('0') << std::hash<std::string>{}(src);

    EXPECT_TRUE(std::regex_match(stem, std::regex("[0-9a-f]{16}"))) << "not a 16-digit hex digest: " << stem;
    EXPECT_NE(stem, unsalted.str()) << "thumbnail filename is the unsalted path digest";
}

// --- failures: every one is a throw, and none leaves a partial thumbnail behind --------------------

/// Two projects with the same page each ask for its thumbnail, at the same moment: each gets it.
TEST(ThumbnailCacheTest, SameSourceAskedForByManyThreadsAtOnceIsServedToEach)
{
    constexpr int kThreads = 8;
    constexpr int kSources = 20;
    constexpr int kWidth   = 400;
    constexpr int kHeight  = 320;
    constexpr int kThumbW  = 200;

    TempDir dir("many-threads");
    const std::string cacheDir = dir.file("cache");
    for (int s = 0; s < kSources; ++s) {
        const std::string src = writePng(dir.file("page" + std::to_string(s) + ".png"), kWidth, kHeight);

        std::vector<std::string> failures(kThreads);
        std::vector<std::string> thumbs(kThreads);
        std::latch               start(kThreads);
        std::vector<std::thread> threads;
        for (int i = 0; i < kThreads; ++i)
            threads.emplace_back([&, i] {
                start.arrive_and_wait();
                try {
                    thumbs[i] = ThumbnailCache(cacheDir).getOrGenerate(src);
                } catch (const std::exception& e) {
                    failures[i] = e.what();
                }
            });
        for (std::thread& t : threads)
            t.join();

        for (int i = 0; i < kThreads; ++i)
            EXPECT_EQ(failures[i], "") << "thread " << i << ", source " << s;
        EXPECT_EQ(imageSize(ThumbnailCache(cacheDir).thumbnailPath(src)).first, kThumbW);
    }
    for (const auto& left : fs::directory_iterator(cacheDir))
        EXPECT_EQ(left.path().extension(), ".png") << "left behind: " << left.path();
}

TEST(ThumbnailCacheTest, CacheDirectoryThatCannotBeCreatedIsRejected)
{
    TempDir tmp("baddir");
    const std::string file = writePng(tmp.file("not-a-dir.png"), 4, 4);
    // A directory cannot be created beneath a regular file.
    EXPECT_THROW(ThumbnailCache((fs::path(file) / "cache").string()), std::runtime_error);
}

TEST(ThumbnailCacheTest, UndecodableSourceThrows)
{
    TempDir tmp("undecodable");
    ThumbnailCache cache(tmp.file("cache"));
    EXPECT_THROW((void)cache.getOrGenerate(tmp.file("absent.png")), std::runtime_error);
    EXPECT_FALSE(fs::exists(cache.thumbnailPath(tmp.file("absent.png"))));
    vips_error_clear();
}

TEST(ThumbnailCacheTest, EmptyInRamImageThrows)
{
    TempDir tmp("emptyram");
    ThumbnailCache cache(tmp.file("cache"));
    EXPECT_THROW(cache.generateFromImage(tmp.file("output_001.png"), Core::PixelBuffer{}), std::runtime_error);
}

TEST(ThumbnailCacheTest, InRamImageThatCannotBeShrunkThrows)
{
    // A complex-valued image has no route to sRGB, so vips_thumbnail_image refuses it.
    TempDir tmp("complexram");
    ThumbnailCache cache(tmp.file("cache"));
    VipsImage* cx = nullptr;
    ASSERT_EQ(vips_cast(blackBuffer(8, 8).vipsImage(), &cx, VIPS_FORMAT_COMPLEX, nullptr), 0) << vips_error_buffer();
    EXPECT_THROW(cache.generateFromImage(tmp.file("output_001.png"), Core::PixelBuffer{cx}), std::runtime_error);
    EXPECT_FALSE(fs::exists(cache.thumbnailPath(tmp.file("output_001.png"))));
    vips_error_clear();
}

TEST(ThumbnailCacheTest, TemporaryFileThatCannotBeWrittenThrows)
{
    // The thumbnail is written to a temporary sibling first; with the cache directory gone the PNG save
    // fails, which must surface as a throw with no thumbnail published.
    TempDir tmp("tmpblocked");
    ThumbnailCache cache(tmp.file("cache"));
    const std::string src = tmp.file("output_001.png");
    fs::remove_all(tmp.file("cache"));

    EXPECT_THROW(cache.generateFromImage(src, blackBuffer(40, 20)), std::runtime_error);
    EXPECT_FALSE(cache.isCached(src));
    vips_error_clear();
}

TEST(ThumbnailCacheTest, ThumbnailThatCannotBePublishedThrows)
{
    // The final rename onto the thumbnail's own name fails when a non-empty directory holds it. The
    // decoded-from-file path must throw and remove its temporary.
    TempDir tmp("publishblocked");
    ThumbnailCache cache(tmp.file("cache"));
    const std::string src   = writePng(tmp.file("page.png"), 40, 20);
    const std::string thumb = cache.thumbnailPath(src);
    fs::create_directories(fs::path(thumb) / "occupied");

    EXPECT_THROW((void)cache.getOrGenerate(src), std::runtime_error);
    for (const auto& left : fs::directory_iterator(tmp.file("cache")))
        EXPECT_EQ(left.path(), fs::path(thumb)) << "left behind: " << left.path();
}

} // namespace
} // namespace Platemaker::Infrastructure
