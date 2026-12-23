/**
 * \file lib/src/core/strip_overlay_compositor/strip_overlay_compositor.cpp
 * \brief StripOverlayCompositor implementation — rasterise overlays, composite per slice via libvips.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 *
 * \author ShadobaDev <shadobadev@gmail.com>
 * \date 2026-08-31
 *
 * \copyright Copyright (c) 2026 Bartlomiej Mucha <shadobadev@gmail.com>
 */

#include <platemaker/core/strip_overlay_compositor/strip_overlay_compositor.hpp>

#include "infrastructure/file/file_reader.hpp"
#include "infrastructure/vips_start/vips_start.hpp"

#include <platemaker/core/scaled_strip/scaled_strip.hpp>
#include <platemaker/infrastructure/file/path_utf8.hpp>
#include <platemaker/infrastructure/log/log.hpp>

#include <vips/vips.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <stdexcept>
#include <string>

namespace { namespace Log = Platemaker::Infrastructure::Log; }

namespace Platemaker::Core {

namespace {

//! Unref \p img if non-null and throw — leak-free error paths without a web of gotos.
[[noreturn]] void failVips(VipsImage* img, const std::string& what)
{
    const std::string err = vips_error_buffer();
    vips_error_clear();
    if (img) g_object_unref(img);
    throw std::runtime_error("StripOverlayCompositor::composite — " + what + ": " + err);
}

//! libvips' error text on one line, taken: its buffer is left empty.
std::string takeVipsError()
{
    std::string text = vips_error_buffer();
    vips_error_clear();
    while (!text.empty() && text.back() == '\n')
        text.pop_back();
    std::replace(text.begin(), text.end(), '\n', ';');
    return text;
}

//! Logs what of an overlay could not be drawn, and adds it to @p failures if there is one.
void reportFailure(std::vector<std::string>* failures, const std::string& what)
{
    PLATEMAKER_LOG(Log::StripOverlayCompositor, what);
    if (failures)
        failures->push_back(what);
}

//! True when the overlay's strip-Y span [y, y+h) overlaps the slice's [top, top+height).
bool intersectsSlice(const LoadedOverlay& ov, int sliceTop, int sliceH)
{
    return ov.y < sliceTop + sliceH && ov.y + ov.h > sliceTop;
}

//! Maps the model's curated blend set to the matching libvips blend mode.
VipsBlendMode toVipsBlend(Models::BlendMode b)
{
    switch (b) {
        case Models::BlendMode::Multiply: return VIPS_BLEND_MODE_MULTIPLY;
        case Models::BlendMode::Screen:   return VIPS_BLEND_MODE_SCREEN;
        case Models::BlendMode::Overlay:  return VIPS_BLEND_MODE_OVERLAY;
        case Models::BlendMode::Darken:   return VIPS_BLEND_MODE_DARKEN;
        case Models::BlendMode::Lighten:  return VIPS_BLEND_MODE_LIGHTEN;
        case Models::BlendMode::Over:
        default:                          return VIPS_BLEND_MODE_OVER;
    }
}

//! @p image laid at (@p x, @p y) in a transparent @p w × @p h layer, what lies outside it clipped; null on failure.
VipsImage* laidIn(VipsImage* image, int x, int y, int w, int h)
{
    double bg[4] = {0.0, 0.0, 0.0, 0.0};
    VipsArrayDouble* bgArr = vips_array_double_new(bg, 4);
    VipsImage* layer = nullptr;
    const int rc = vips_embed(image, &layer, x, y, w, h, "extend", VIPS_EXTEND_BACKGROUND, "background", bgArr, nullptr);
    vips_area_unref(VIPS_AREA(bgArr));
    return rc == 0 ? layer : nullptr;
}

/**
 * \brief How far a raster's scale may miss 1.0 and still load untouched. A scale a consumer works out (a width over a
 *        natural width, through fractions) can miss it in its last bits, and resampling then changes pixels though
 *        not the size; a billionth is a pixel's drift only past a billion pixels wide.
 */
constexpr double k_unitScaleTolerance = 1e-9;

//! Shows what a mask's SVG covers (Models::k_maskCoverageClass): a rule beats the attribute that hides it.
const std::string k_coverageStyle = std::string("<style xmlns=\"http://www.w3.org/2000/svg\">.")
                                    + Models::k_maskCoverageClass + " { opacity: 1 }</style>";

constexpr std::size_t k_svgReadBlock = 64 * 1024;

/**
 * \brief The SVG at @p assetPath with what a mask covers shown; empty when it hides nothing under
 *        Models::k_maskCoverageClass, and the file is to be loaded as it is.
 *
 * The rule goes into the text, before the root's closing tag, because svgload takes a stylesheet only since
 * libvips 8.17.
 */
std::string svgWithCoverageShown(const std::string& assetPath)
{
    Infrastructure::FileReader       file(Infrastructure::utf8ToPath(assetPath));
    std::array<char, k_svgReadBlock> block;
    std::string                      svg;
    while (const std::size_t count = file.read(block.data(), block.size()))
        svg.append(block.data(), count);

    const std::size_t rootEnd = svg.rfind("</");
    if (rootEnd == std::string::npos || svg.find(Models::k_maskCoverageClass) == std::string::npos)
        return {};
    return svg.insert(rootEnd, k_coverageStyle);
}

/**
 * \brief Loads @p assetPath at @p scale as RGBA (StripOverlayCompositor::rasterizeOverlay()); with @p coverage, an
 *        SVG with what a mask covers shown.
 */
PixelBuffer load(const std::string& assetPath, double scale, bool coverage)
{
    if (assetPath.empty())
        return {};
    Infrastructure::startVips();

    // Vector and raster reach the requested size by genuinely different routes, and "scale" is not a
    // shared option: svgload takes it (it is a render resolution), pngload does not even accept the
    // argument and the load fails outright if it is passed. So ask which loader will handle the file
    // *before* opening it — vips_foreign_find_load() sniffs content without decoding — and take the
    // matching route. This is the difference the whole vector-overlay design is for: an SVG re-renders
    // sharp at the new size, a PNG can only be resampled.
    const char* const loader = vips_foreign_find_load(assetPath.c_str());
    if (!loader)
        return {};   // caller logs — it has the uid, which is what makes the message useful

    std::string name = loader;
    std::transform(name.begin(), name.end(), name.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    const bool vector = name.find("svg") != std::string::npos;

    const std::string shown = vector && coverage ? svgWithCoverageShown(assetPath) : std::string();
    VipsImage*        img   = nullptr;
    if (!shown.empty()) {
        // The image is read lazily, after this function: the blob keeps a copy of the text for as long.
        VipsBlob* const blob = vips_blob_copy(shown.data(), shown.size());
        vips_call("svgload_buffer", blob, &img, "access", VIPS_ACCESS_RANDOM, "scale", scale, nullptr);
        vips_area_unref(VIPS_AREA(blob));
    } else if (vector) {
        img = vips_image_new_from_file(assetPath.c_str(), "access", VIPS_ACCESS_RANDOM, "scale", scale, nullptr);
    } else {
        img = vips_image_new_from_file(assetPath.c_str(), "access", VIPS_ACCESS_RANDOM, nullptr);
    }
    if (!img)
        return {};

    if (!vector && std::abs(scale - 1.0) > k_unitScaleTolerance) {
        VipsImage* resized = nullptr;
        const int rc = vips_resize(img, &resized, scale, nullptr);
        g_object_unref(img);
        if (rc != 0)
            return {};
        img = resized;
    }

    // Into sRGB first, as ScaledStrip folds its pages: a greyscale bubble, the commonest there is, loads
    // as one band (two with alpha), and compositing needs three colours. A 16-bit image comes down to
    // 8 bits here too, its values scaled rather than clipped.
    if (img->Type != VIPS_INTERPRETATION_sRGB && img->Type != VIPS_INTERPRETATION_RGB) {
        VipsImage* rgb = nullptr;
        const int rc = vips_colourspace(img, &rgb, VIPS_INTERPRETATION_sRGB, nullptr);
        g_object_unref(img);
        if (rc != 0)
            return {};
        img = rgb;
    }

    // Promote to RGBA so compositing has a consistent 4-band layout (an opaque bubble gains a
    // fully-opaque alpha; an RGBA bubble is untouched — svgload already returns 4 bands).
    if (!vips_image_hasalpha(img)) {
        VipsImage* wa = nullptr;
        const int rc = vips_addalpha(img, &wa, nullptr);
        g_object_unref(img);
        if (rc != 0)
            return {};
        img = wa;
    }

    return PixelBuffer{img};
}

//! @p assetPath loaded @p width pixels wide (StripOverlayCompositor::rasterizeOverlayAtWidth()), as load().
PixelBuffer loadAtWidth(const std::string& assetPath, int width, bool coverage)
{
    if (width <= 0)
        return load(assetPath, 1.0, coverage);
    Infrastructure::startVips();

    // Probe for the natural width. libvips loaders are lazy, so this reads enough of the asset to know
    // its size without decoding pixels — for an SVG, a parse of a few KB.
    VipsImage* probe = vips_image_new_from_file(assetPath.c_str(), "access", VIPS_ACCESS_SEQUENTIAL,
                                                nullptr);
    if (!probe)
        return {};   // caller logs, as for load()
    const int natural = probe->Xsize;
    g_object_unref(probe);
    if (natural <= 0)
        return {};

    return load(assetPath, static_cast<double>(width) / natural, coverage);
}

/**
 * \brief Cuts @p mask out of every overlay in @p below that its box meets and its group reaches (a mask in a group,
 *        only that group's): each keeps its alpha times one less the mask's (`DEST_OUT`). One it cannot be cut out
 *        of is left whole and reported to @p failures, as a broken overlay is.
 */
void cutBelow(std::vector<LoadedOverlay>& below, const LoadedOverlay& mask, const std::string& uid,
              std::vector<std::string>* failures)
{
    for (LoadedOverlay& ov : below) {
        if (!mask.group.empty() && ov.group != mask.group)
            continue;
        if (mask.x >= ov.x + ov.w || mask.x + mask.w <= ov.x || mask.y >= ov.y + ov.h || mask.y + mask.h <= ov.y)
            continue;
        VipsImage* layer = laidIn(mask.bitmap.vipsImage(), mask.x - ov.x, mask.y - ov.y, ov.w, ov.h);
        VipsImage* cut   = nullptr;
        if (!layer || vips_composite2(ov.bitmap.vipsImage(), layer, &cut, VIPS_BLEND_MODE_DEST_OUT, nullptr) != 0) {
            if (layer)
                g_object_unref(layer);
            reportFailure(failures, "Mask " + uid + " not applied to an overlay: " + takeVipsError());
            continue;
        }
        g_object_unref(layer);
        ov.bitmap = PixelBuffer{cut};
    }
}

constexpr double k_minCensorPx     = 1.0;   //!< Under it a censor obscures nothing: a block or sigma under a pixel.
constexpr double k_blurReachSigmas = 3.0;   //!< How far a Gaussian reads: past it a pixel weighs under 1 %.

//! @p v rounded down to a multiple of @p step (> 0), negative values too.
int floorTo(int v, int step)
{
    return (v >= 0 ? v / step : -((-v + step - 1) / step)) * step;
}

//! @p v rounded up to a multiple of @p step (> 0), negative values too.
int ceilTo(int v, int step)
{
    return -floorTo(-v, step);
}

/**
 * \brief One libvips step on @p image: its result replaces it. False, @p image released, if the step fails, so a
 *        chain of them joined by `&&` stops at the first failure and leaves nothing behind.
 */
template <typename Step>
bool then(PixelBuffer& image, Step step)
{
    VipsImage* out = nullptr;
    const bool ok  = step(image.vipsImage(), &out) == 0;
    image          = ok ? PixelBuffer{out} : PixelBuffer{};
    return ok;
}

//! Pixelate's block, in whole pixels, for a censor's @p size (at least k_minCensorPx).
int blockOf(double size)
{
    return static_cast<int>(std::lround(size));
}

//! How far Blur reads past what it shows, for a censor's @p size.
int blurReach(double size)
{
    return static_cast<int>(std::ceil(k_blurReachSigmas * size));
}

/**
 * \brief @p image obscured by @p effect at @p size (at least k_minCensorPx), its top-left pixel at (@p originX,
 *        @p originY) on the strip (StripOverlayCompositor::obscureRgba()); invalid if a step fails.
 */
PixelBuffer obscured(PixelBuffer image, Models::CensorEffect effect, double size, int originX, int originY)
{
    const int w = image.vipsImage()->Xsize;
    const int h = image.vipsImage()->Ysize;
    if (effect == Models::CensorEffect::Pixelate) {
        // Padded out to whole blocks of the strip's grid, the edges repeated; each block its mean, spread back.
        const int b    = blockOf(size);
        const int left = originX - floorTo(originX, b);
        const int top  = originY - floorTo(originY, b);
        const bool ok =
            then(image, [&](VipsImage* in, VipsImage** out) {
                return vips_embed(in, out, left, top, ceilTo(left + w, b), ceilTo(top + h, b), "extend",
                                  VIPS_EXTEND_COPY, nullptr);
            }) && then(image, [&](VipsImage* in, VipsImage** out) { return vips_shrink(in, out, b, b, nullptr); })
            && then(image, [&](VipsImage* in, VipsImage** out) { return vips_zoom(in, out, b, b, nullptr); })
            && then(image, [&](VipsImage* in, VipsImage** out) {
                   return vips_extract_area(in, out, left, top, w, h, nullptr);
               });
        return ok ? std::move(image) : PixelBuffer{};
    }
    const int  r  = blurReach(size);
    const bool ok =
        then(image, [&](VipsImage* in, VipsImage** out) {
            return vips_embed(in, out, r, r, w + 2 * r, h + 2 * r, "extend", VIPS_EXTEND_COPY, nullptr);
        }) && then(image, [&](VipsImage* in, VipsImage** out) { return vips_gaussblur(in, out, size, nullptr); })
        && then(image, [&](VipsImage* in, VipsImage** out) { return vips_extract_area(in, out, r, r, w, h, nullptr); });
    return ok ? std::move(image) : PixelBuffer{};
}

/**
 * \brief A censor's patch (StripOverlayCompositor::rasterizeOverlays()): the strip round @p coverage's box with
 *        @p below composited on, obscured, cut to the box, its alpha times @p coverage's. Invalid if a step fails. The
 *        box must meet the strip.
 * \throws std::runtime_error from ScaledStrip::span().
 */
PixelBuffer censorPatch(const LoadedOverlay& coverage, const Models::PlacedOverlay& censor,
                        const std::vector<LoadedOverlay>& below, ScaledStrip& strip)
{
    // What the effect reads round the box: whole blocks of the strip's grid, or its reach.
    int x0 = coverage.x;
    int y0 = coverage.y;
    int x1 = coverage.x + coverage.w;
    int y1 = coverage.y + coverage.h;
    if (censor.censor == Models::CensorEffect::Pixelate) {
        const int b = blockOf(censor.censorSize);
        x0 = floorTo(x0, b);
        y0 = floorTo(y0, b);
        x1 = ceilTo(x1, b);
        y1 = ceilTo(y1, b);
    } else {
        const int r = blurReach(censor.censorSize);
        x0 -= r;
        y0 -= r;
        x1 += r;
        y1 += r;
    }
    // The part of that on the strip; the rest is the strip's edges repeated.
    const int left   = std::max(0, x0);
    const int top    = std::max(0, y0);
    const int right  = std::min(strip.width(), x1);
    const int bottom = std::min(strip.totalHeight(), y1);

    PixelBuffer work = strip.span(top, bottom - top);
    bool        ok   = then(work, [&](VipsImage* in, VipsImage** out) {
        return vips_extract_area(in, out, left, 0, right - left, bottom - top, nullptr);
    });
    // As an overlay is loaded: sRGB, with alpha, so what is below composites onto it as onto a slice.
    if (ok && work.vipsImage()->Type != VIPS_INTERPRETATION_sRGB && work.vipsImage()->Type != VIPS_INTERPRETATION_RGB)
        ok = then(work, [](VipsImage* in, VipsImage** out) {
            return vips_colourspace(in, out, VIPS_INTERPRETATION_sRGB, nullptr);
        });
    if (ok && !vips_image_hasalpha(work.vipsImage()))
        ok = then(work, [](VipsImage* in, VipsImage** out) { return vips_addalpha(in, out, nullptr); });
    for (const LoadedOverlay& ov : below) {
        if (!ok)
            break;
        if (ov.x >= right || ov.x + ov.w <= left || ov.y >= bottom || ov.y + ov.h <= top)
            continue;
        PixelBuffer layer{laidIn(ov.bitmap.vipsImage(), ov.x - left, ov.y - top, right - left, bottom - top)};
        ok = layer.isValid() && then(work, [&](VipsImage* in, VipsImage** out) {
            return vips_composite2(in, layer.vipsImage(), out, toVipsBlend(ov.blend), nullptr);
        });
    }
    ok = ok && then(work, [&](VipsImage* in, VipsImage** out) {
        return vips_embed(in, out, left - x0, top - y0, x1 - x0, y1 - y0, "extend", VIPS_EXTEND_COPY, nullptr);
    });
    if (ok) {
        work = obscured(std::move(work), censor.censor, censor.censorSize, x0, y0);
        ok   = work.isValid();
    }
    // Cut to the box; where the asset covers partly, the patch is partly there (alpha times alpha).
    ok = ok && then(work, [&](VipsImage* in, VipsImage** out) {
        return vips_extract_area(in, out, coverage.x - x0, coverage.y - y0, coverage.w, coverage.h, nullptr);
    }) && then(work, [&](VipsImage* in, VipsImage** out) {
        return vips_composite2(in, coverage.bitmap.vipsImage(), out, VIPS_BLEND_MODE_DEST_IN, nullptr);
    });
    return ok ? std::move(work) : PixelBuffer{};
}

//! Flattens a loaded image to the RGBA bytes OverlayRaster promises. Shared by both entry points.
OverlayRaster toRgba(const PixelBuffer& buf)
{
    if (!buf.isValid())
        return {};

    // Force 8-bit: svgload already gives uchar, but a 16-bit PNG would otherwise hand back twice the
    // bytes the caller is told to expect.
    VipsImage* img = buf.vipsImage();
    VipsImage* cast = nullptr;
    if (img->BandFmt != VIPS_FORMAT_UCHAR) {
        if (vips_cast(img, &cast, VIPS_FORMAT_UCHAR, nullptr) != 0) {
            vips_error_clear();
            return {};
        }
        img = cast;
    }

    OverlayRaster out;
    out.width  = img->Xsize;
    out.height = img->Ysize;

    std::size_t bytes = 0;
    // write_to_memory hands over a malloc'd block; copying into the vector keeps the ownership story
    // simple for a caller that only wants the pixels.
    void* raw = vips_image_write_to_memory(img, &bytes);
    if (raw) {
        const auto* p = static_cast<const unsigned char*>(raw);
        out.rgba.assign(p, p + bytes);
        g_free(raw);
    }
    if (cast)
        g_object_unref(cast);

    const std::size_t expected = static_cast<std::size_t>(out.width) * out.height * 4;
    if (out.rgba.size() != expected)
        return {};   // not the 4-band layout promised — better empty than misread by the caller

    return out;
}

} // namespace

PixelBuffer StripOverlayCompositor::rasterizeOverlay(const std::string& assetPath, double scale) const
{
    return load(assetPath, scale, /*coverage=*/false);
}

OverlayRaster StripOverlayCompositor::rasterizeOverlayRgba(const std::string& assetPath,
                                                           double scale) const
{
    return toRgba(rasterizeOverlay(assetPath, scale));
}

OverlayRaster StripOverlayCompositor::rasterizeSvgRgba(const std::string& svg, double scale) const
{
    if (svg.empty())
        return {};
    Infrastructure::startVips();

    VipsImage* img = nullptr;
    // svgload_buffer does not copy: the block must outlive the load. It does — svg is alive for this
    // whole function, and toRgba() materialises the pixels before returning.
    if (vips_svgload_buffer(const_cast<char*>(svg.data()), svg.size(), &img,
                            "access", VIPS_ACCESS_RANDOM, "scale", scale, nullptr) != 0) {
        vips_error_clear();
        return {};
    }

    // svgload already yields 4 bands, but say so rather than assume it.
    if (!vips_image_hasalpha(img)) {
        VipsImage* wa = nullptr;
        const int rc = vips_addalpha(img, &wa, nullptr);
        g_object_unref(img);
        if (rc != 0) {
            vips_error_clear();
            return {};
        }
        img = wa;
    }

    return toRgba(PixelBuffer{img});
}

PixelBuffer StripOverlayCompositor::rasterizeOverlayAtWidth(const std::string& assetPath,
                                                            int width) const
{
    PixelBuffer loaded = loadAtWidth(assetPath, width, /*coverage=*/false);
    if (!loaded.isValid())
        vips_error_clear();
    return loaded;
}

OverlayRaster StripOverlayCompositor::obscureRgba(const OverlayRaster& image, Models::CensorEffect effect, double size,
                                                  int originX, int originY) const
{
    if (!image.isValid() || image.rgba.size() != static_cast<std::size_t>(image.width) * image.height * 4)
        return {};
    if (size < k_minCensorPx)
        return image;
    Infrastructure::startVips();
    VipsImage* const in = vips_image_new_from_memory_copy(image.rgba.data(), image.rgba.size(), image.width,
                                                          image.height, 4, VIPS_FORMAT_UCHAR);
    OverlayRaster out = in ? toRgba(obscured(PixelBuffer{in}, effect, size, originX, originY)) : OverlayRaster{};
    vips_error_clear();   // a failure is the empty result
    return out;
}

std::vector<LoadedOverlay> StripOverlayCompositor::rasterizeOverlays(
    const std::vector<Models::PlacedOverlay>& overlays, ScaledStrip* strip,
    std::vector<std::string>* failures) const
{
    std::vector<LoadedOverlay> out;
    out.reserve(overlays.size());

    for (const auto& ov : overlays) {
        if (!ov.enabled || ov.assetPath.empty())
            continue;

        const bool mask   = ov.role == Models::OverlayRole::Mask;
        const bool censor = ov.role == Models::OverlayRole::Censor;
        if (censor && ov.censorSize < k_minCensorPx) {
            PLATEMAKER_LOG(Log::StripOverlayCompositor,
                           "skip censor '" + ov.uid + "': under a pixel, it obscures nothing");
            continue;
        }
        PixelBuffer buf = loadAtWidth(ov.assetPath, ov.width, mask || censor);
        if (!buf.isValid()) {
            reportFailure(failures, "Skipping overlay " + ov.uid + ": cannot load " + ov.assetPath + ": "
                                        + takeVipsError());
            continue;
        }
        LoadedOverlay lo;
        lo.w = buf.vipsImage()->Xsize;   // read before the move, so no pointer outlives its owner here
        lo.h = buf.vipsImage()->Ysize;
        lo.bitmap = std::move(buf);
        lo.x = ov.x;
        lo.y = ov.y;
        lo.blend = ov.blend;
        lo.group = ov.group;
        if (mask) {   // cuts what is below it, and is not drawn itself
            cutBelow(out, lo, ov.uid, failures);
            PLATEMAKER_LOG(Log::StripOverlayCompositor, "applied mask '" + ov.uid + "'");
            continue;
        }
        if (censor && strip
            && (lo.x >= strip->width() || lo.x + lo.w <= 0 || lo.y >= strip->totalHeight() || lo.y + lo.h <= 0)) {
            PLATEMAKER_LOG(Log::StripOverlayCompositor,
                           "skip censor '" + ov.uid + "': off the strip, it obscures nothing");
            continue;
        }
        if (censor) {   // drawn as its patch: what is below it, obscured
            PixelBuffer patch;
            std::string why;
            try {
                if (strip)
                    patch = censorPatch(lo, ov, out, *strip);
                why = strip ? takeVipsError() : "no strip to read";
            } catch (const std::exception& e) {
                why = e.what();
                vips_error_clear();
            }
            if (!patch.isValid()) {
                reportFailure(failures, "Skipping censor " + ov.uid + ": " + why);
                continue;
            }
            lo.bitmap = std::move(patch);
            lo.blend  = Models::BlendMode::Over;
            PLATEMAKER_LOG(Log::StripOverlayCompositor, "applied censor '" + ov.uid + "'");
            out.push_back(std::move(lo));
            continue;
        }
        PLATEMAKER_LOG(Log::StripOverlayCompositor,
                "loaded overlay '" + ov.uid + "' " + std::to_string(lo.w) + "x" + std::to_string(lo.h)
                + " @ (" + std::to_string(lo.x) + "," + std::to_string(lo.y) + ")");
        out.push_back(std::move(lo));
    }
    return out;
}

PixelBuffer StripOverlayCompositor::composite(
    PixelBuffer slice, int stripTopY, const std::vector<LoadedOverlay>& overlays) const
{
    if (!slice.isValid())
        throw std::runtime_error("StripOverlayCompositor::composite — slice is invalid (null VipsImage)");
    if (overlays.empty())
        return slice;

    VipsImage* const base   = slice.vipsImage();
    const int        sliceW = base->Xsize;
    const int        sliceH = base->Ysize;

    // Untouched (byte-identical) unless an overlay actually covers this slice.
    bool any = false;
    for (const auto& ov : overlays)
        if (intersectsSlice(ov, stripTopY, sliceH)) { any = true; break; }
    if (!any)
        return slice;

    // Promote the slice to RGBA so it can blend with the RGBA overlay layers.
    VipsImage* work = nullptr;
    if (vips_image_hasalpha(base)) {
        work = base;
        g_object_ref(work);
    } else if (vips_addalpha(base, &work, nullptr) != 0) {
        failVips(nullptr, "add alpha to slice");
    }

    for (const auto& ov : overlays) {
        if (!intersectsSlice(ov, stripTopY, sliceH))
            continue;

        // Embed the overlay into a slice-sized transparent layer at its slice-local position. Any part
        // outside the slice is clipped, so an overlay straddling a slice cut lands on both slices.
        VipsImage* layer = laidIn(ov.bitmap.vipsImage(), ov.x, ov.y - stripTopY, sliceW, sliceH);
        if (!layer)
            failVips(work, "embed overlay layer");

        // Blend the layer onto the slice; transparent regions of the layer leave the slice untouched.
        VipsImage* comp = nullptr;
        const int crc = vips_composite2(work, layer, &comp, toVipsBlend(ov.blend), nullptr);
        g_object_unref(layer);
        if (crc != 0)
            failVips(work, "composite overlay");
        g_object_unref(work);
        work = comp;
    }

    return PixelBuffer{work};
}

} // namespace Platemaker::Core
