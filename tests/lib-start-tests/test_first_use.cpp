/**
 * \file
 * \brief The library's first call in a process may come from several threads at once (a GUI's tiles each make their
 *        thumbnail): it starts libvips once, and no thread uses it before it is ready.
 *
 * A failure is most often a crash. Only the first case a process runs is a first use: CTest gives each its own.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include <gtest/gtest.h>

#include <platemaker/core/colour_corrector/colour_corrector.hpp>
#include <platemaker/core/processing_pipeline/processing_pipeline.hpp>
#include <platemaker/core/scaler/scaler.hpp>
#include <platemaker/core/strip_overlay_compositor/strip_overlay_compositor.hpp>
#include <platemaker/core/template_generator/template_generator.hpp>
#include <platemaker/infrastructure/image_io/image_io.hpp>
#include <platemaker/infrastructure/thumbnail_cache/thumbnail_cache.hpp>

#include <filesystem>
#include <fstream>
#include <functional>
#include <latch>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace Platemaker::Core {
namespace {

constexpr int k_threads = 8;
constexpr int k_side    = 40;   //!< The drawing's width and height, in pixels.

const std::string k_svg = R"(<svg xmlns="http://www.w3.org/2000/svg" width="40" height="40">)"
                          R"(<rect width="40" height="40" fill="#c86432"/></svg>)";

//! A first call into the library: what thread @p n does with the drawing @p file, in the folder @p dir.
struct Entry
{
    const char*                                                              name;
    std::function<void(const std::string& file, const std::string& dir, int n)> call;
};

void require(bool ok)
{
    if (!ok)
        throw std::runtime_error("an empty result");
}

std::vector<unsigned char> pixels()
{
    return std::vector<unsigned char>(static_cast<std::size_t>(k_side) * k_side * 4, 100);
}

const std::vector<Entry> k_entries{
    {"Thumbnail", [](const std::string& file, const std::string& dir, int n) {
         Infrastructure::ThumbnailCache cache(dir + "/cache" + std::to_string(n));
         require(!cache.getOrGenerate(file).empty());
     }},
    {"Decode", [](const std::string& file, const std::string&, int) {
         require(Infrastructure::ImageIO().decode(file).isValid());
     }},
    {"Scale", [](const std::string& file, const std::string&, int) {
         require(Scaler().scale(file, k_side / 2).buffer.isValid());
     }},
    {"PagePreview", [](const std::string& file, const std::string&, int) {
         Models::InputFile page;
         page.filePath = file;
         Models::OutputProfile output;
         output.targetWidth = k_side;
         std::vector<unsigned char> rgba = pixels();
         ProcessingPipeline::decodePageToRgba(page, output, {}, {}, rgba.data(), k_side, k_side);
     }},
    {"OverlayFile", [](const std::string& file, const std::string&, int) {
         require(StripOverlayCompositor().rasterizeOverlay(file, 1.0).isValid());
     }},
    {"OverlayAtWidth", [](const std::string& file, const std::string&, int) {
         require(StripOverlayCompositor().rasterizeOverlayAtWidth(file, k_side / 2).isValid());
     }},
    {"OverlaySvg", [](const std::string&, const std::string&, int) {
         require(StripOverlayCompositor().rasterizeSvgRgba(k_svg, 1.0).isValid());
     }},
    {"Censor", [](const std::string&, const std::string&, int) {
         OverlayRaster image;
         image.width  = k_side;
         image.height = k_side;
         image.rgba   = pixels();
         require(StripOverlayCompositor().obscureRgba(image, Models::CensorEffect::Blur, 4.0, 0, 0).isValid());
     }},
    {"Grade", [](const std::string&, const std::string&, int) {
         Models::ColourCorrection grade;
         grade.brightness = 20.0;
         std::vector<unsigned char> rgba = pixels();
         ColourCorrector().applyToRgba(rgba.data(), k_side, k_side, grade);
     }},
    {"Template", [](const std::string&, const std::string& dir, int n) {
         Models::CanvasProfile canvas;
         canvas.canvasSize = {k_side, k_side};
         TemplateGenerator().generate(canvas, {}, dir + "/template" + std::to_string(n) + ".png");
     }},
};

class FirstUse : public ::testing::TestWithParam<Entry>
{
};

TEST_P(FirstUse, FromSeveralThreadsAtOnce)
{
    const std::filesystem::path dir =
        std::filesystem::path(::testing::TempDir()) / (std::string("platemaker-first-use-") + GetParam().name);
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    const std::string file = (dir / "drawing.svg").generic_string();
    std::ofstream(file) << k_svg;

    std::latch               together(k_threads);
    std::vector<std::string> failures(k_threads);
    std::vector<std::thread> threads;
    for (int n = 0; n < k_threads; ++n)
        threads.emplace_back([&, n] {
            together.arrive_and_wait();
            try {
                GetParam().call(file, dir.generic_string(), n);
            } catch (const std::exception& e) {
                failures[static_cast<std::size_t>(n)] = e.what();
            }
        });
    for (std::thread& t : threads)
        t.join();
    for (const std::string& failure : failures)
        EXPECT_EQ(failure, "");

    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
}

INSTANTIATE_TEST_SUITE_P(Library, FirstUse, ::testing::ValuesIn(k_entries),
                         [](const auto& info) { return std::string(info.param.name); });

} // namespace
} // namespace Platemaker::Core
