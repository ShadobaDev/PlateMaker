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

#include <platemaker/infrastructure/log/log.hpp>

#include <vips/vips.h>

#include <algorithm>
#include <cctype>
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
 * \brief Starts libvips unless a call already has. The library does not own the vips lifecycle, and a consumer has no
 *        vips headers to call VIPS_INIT with; the first calls here, vips_foreign_find_load() and a file's probe, do
 *        not start it themselves (svgload does), so a preview that rasterised an overlay first crashed.
 */
void ensureVips()
{
    // GCOVR_EXCL_START: VIPS_INIT fails only on a broken install, never once a test has started libvips
    if (VIPS_INIT("platemaker"))
        vips_error_clear();   // a genuine init failure surfaces as the load failing below
    // GCOVR_EXCL_STOP
}

//! Shows what a mask's SVG covers (Models::k_maskCoverageClass): a rule beats the attribute that hides it.
const std::string k_coverageStylesheet = std::string(".") + Models::k_maskCoverageClass + " { opacity: 1 }";

/**
 * \brief Loads @p assetPath at @p scale as RGBA (StripOverlayCompositor::rasterizeOverlay()); with @p coverage, an
 *        SVG with what a mask covers shown.
 */
PixelBuffer load(const std::string& assetPath, double scale, bool coverage)
{
    if (assetPath.empty())
        return {};
    ensureVips();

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

    VipsImage* img = !vector  ? vips_image_new_from_file(assetPath.c_str(), "access", VIPS_ACCESS_RANDOM, nullptr)
                   : coverage ? vips_image_new_from_file(assetPath.c_str(), "access", VIPS_ACCESS_RANDOM,
                                                         "scale", scale, "stylesheet", k_coverageStylesheet.c_str(),
                                                         nullptr)
                              : vips_image_new_from_file(assetPath.c_str(), "access", VIPS_ACCESS_RANDOM,
                                                         "scale", scale, nullptr);
    if (!img)
        return {};

    if (!vector && scale != 1.0) {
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
    ensureVips();

    // Probe for the natural width. libvips loaders are lazy, so this reads enough of the asset to know
    // its size without decoding pixels — for an SVG, a parse of a few KB.
    VipsImage* probe = vips_image_new_from_file(assetPath.c_str(), "access", VIPS_ACCESS_SEQUENTIAL,
                                                nullptr);
    if (!probe) {
        vips_error_clear();
        return {};
    }
    const int natural = probe->Xsize;
    g_object_unref(probe);
    if (natural <= 0)
        return {};

    return load(assetPath, static_cast<double>(width) / natural, coverage);
}

/**
 * \brief Cuts @p mask out of every overlay in @p below that its box meets: each keeps its alpha times one less the
 *        mask's (`DEST_OUT`). One it cannot be cut out of is left whole and logged, as a broken overlay is skipped.
 */
void cutBelow(std::vector<LoadedOverlay>& below, const LoadedOverlay& mask, const std::string& uid)
{
    for (LoadedOverlay& ov : below) {
        if (mask.x >= ov.x + ov.w || mask.x + mask.w <= ov.x || mask.y >= ov.y + ov.h || mask.y + mask.h <= ov.y)
            continue;
        VipsImage* layer = laidIn(mask.bitmap.vipsImage(), mask.x - ov.x, mask.y - ov.y, ov.w, ov.h);
        VipsImage* cut   = nullptr;
        if (!layer || vips_composite2(ov.bitmap.vipsImage(), layer, &cut, VIPS_BLEND_MODE_DEST_OUT, nullptr) != 0) {
            if (layer)
                g_object_unref(layer);
            PLATEMAKER_LOG(Log::StripOverlayCompositor,
                           "mask '" + uid + "' not applied to an overlay: " + vips_error_buffer());
            vips_error_clear();
            continue;
        }
        g_object_unref(layer);
        ov.bitmap = PixelBuffer{cut};
    }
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
    return loadAtWidth(assetPath, width, /*coverage=*/false);
}

std::vector<LoadedOverlay> StripOverlayCompositor::rasterizeOverlays(
    const std::vector<Models::PlacedOverlay>& overlays) const
{
    std::vector<LoadedOverlay> out;
    out.reserve(overlays.size());

    for (const auto& ov : overlays) {
        if (!ov.enabled || ov.assetPath.empty())
            continue;

        const bool  mask = ov.role == Models::OverlayRole::Mask;
        PixelBuffer buf  = loadAtWidth(ov.assetPath, ov.width, mask);
        if (!buf.isValid()) {
            PLATEMAKER_LOG(Log::StripOverlayCompositor,
                    "skip overlay '" + ov.uid + "': cannot load '" + ov.assetPath + "': "
                    + vips_error_buffer());
            vips_error_clear();
            continue;
        }
        LoadedOverlay lo;
        lo.w = buf.vipsImage()->Xsize;   // read before the move, so no pointer outlives its owner here
        lo.h = buf.vipsImage()->Ysize;
        lo.bitmap = std::move(buf);
        lo.x = ov.x;
        lo.y = ov.y;
        lo.blend = ov.blend;
        if (mask) {   // cuts what is below it, and is not drawn itself
            cutBelow(out, lo, ov.uid);
            PLATEMAKER_LOG(Log::StripOverlayCompositor, "applied mask '" + ov.uid + "'");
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
