/**
 * \file lib/include/platemaker/core/strip_overlay_compositor/strip_overlay_compositor.hpp
 * \brief StripOverlayCompositor — composites text/bubble RGBA overlays onto output slices at render.
 *
 * This is the strip-domain half of the optional overlay step (see \c Models::StripOverlay).  Overlays
 * are positioned in **strip coordinates** (the continuous, post-scale strip the slices are cut from),
 * so one overlay can straddle a slice cut: the compositor draws each overlay onto every output slice
 * whose vertical span it intersects, offset into that slice's local space.  libvips clips a layer that
 * extends past a slice edge, so a straddling overlay lands correctly on both adjacent slices.
 *
 * The library is deliberately format-agnostic: it composites an image asset supplied by the consumer,
 * **raster or vector**.  libvips dispatches on content, so a PNG loads through its own loader and an SVG
 * through librsvg, and neither this class nor its caller has to know which arrived.  What the asset
 * *depicts* — a balloon, laid-out lettering, an effect — stays entirely the consumer's concern; the lib
 * never grows a text engine, and an SVG changes nothing about that: it arrives as resolved geometry.
 *
 * Vector assets are why \c rasterizeOverlays() takes a scale.  A raster overlay authored for an 800 px
 * target is simply wrong at 1600 px and can only be resampled; a vector one re-renders sharp.  That is
 * the whole reason the scale is threaded through here rather than being the consumer's problem.
 *
 * Both entry points take overlays in **absolute strip coordinates**. A project stores them anchored to
 * a page instead (\c Models::StripOverlay::anchorInputUid), so the caller runs
 * \c Models::resolveOverlayAnchors() over the finished layout first; that keeps this class a placement
 * consumer with no opinion about how a chapter is laid out.
 *
 * Usage: call \c rasterizeOverlays() once (after the strip is built, before slicing), then \c composite()
 * per slice inside the pipeline's slice loop.  Stateless and thread-safe like the other Core steps; the
 * rasterised bitmaps live in the returned \c LoadedOverlay vector, not in the compositor.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 *
 * \author ShadobaDev <shadobadev@gmail.com>
 * \date 2026-08-31
 *
 * \copyright Copyright (c) 2026 Bartlomiej Mucha <shadobadev@gmail.com>
 */

#ifndef PLATEMAKER_CORE_STRIP_OVERLAY_COMPOSITOR_HPP
#define PLATEMAKER_CORE_STRIP_OVERLAY_COMPOSITOR_HPP

#include <string>
#include <vector>

#include "platemaker/platemaker_export.h"
#include <platemaker/core/pixel_buffer/pixel_buffer.hpp>
#include <platemaker/models/processing_steps.hpp>

namespace Platemaker::Core {

class ScaledStrip;

/**
 * \brief One decoded overlay ready to composite: its RGBA bitmap plus its strip-coordinate placement.
 *
 * Produced by \c StripOverlayCompositor::rasterizeOverlays().  The bitmap is produced once and reused (by
 * reference) across every slice it intersects, so a tall overlay is not re-read — or, for a vector asset,
 * not re-rendered — per slice.
 */
struct PLATEMAKER_EXPORT LoadedOverlay {
    PixelBuffer bitmap;   //!< Rasterised RGBA layer (promoted to 4-band on load).
    int x = 0;            //!< Top-left X in strip coordinates.
    int y = 0;            //!< Top-left Y in strip coordinates.
    int w = 0;            //!< Bitmap width in pixels.
    int h = 0;            //!< Bitmap height in pixels.
    Models::BlendMode blend = Models::BlendMode::Over; //!< How it blends onto the slice.
    std::string group;    //!< Its group's uid (\c PlacedOverlay::group): a mask in a group cuts only its group.
};

/**
 * \brief One overlay asset rasterised to straight RGBA — for a consumer that has no libvips of its own.
 *
 * \c rasterizeOverlay() hands back a \c PixelBuffer, which is a handle to a \c VipsImage: reading its
 * pixels means linking libvips. A GUI previewing a chapter should not have to. This is the same render,
 * flattened to bytes it can wrap in whatever image type it uses.
 */
struct PLATEMAKER_EXPORT OverlayRaster {
    int width  = 0;
    int height = 0;
    //! \c width * \c height * 4 bytes, RGBA, **straight** (unpremultiplied) alpha.
    std::vector<unsigned char> rgba;

    [[nodiscard]] bool isValid() const { return width > 0 && height > 0 && !rgba.empty(); }
};

/**
 * \class StripOverlayCompositor
 * \brief Rasterises overlay assets and composites the ones intersecting a slice onto it.
 */
class PLATEMAKER_EXPORT StripOverlayCompositor {
public:
    StripOverlayCompositor() = default;

    /**
     * \brief Rasterises one overlay asset — raster or vector — to an RGBA buffer.
     *
     * Exposed publicly because a consumer previewing a chapter needs *the render's own* rasteriser, not
     * an approximation of it: a GUI that draws bubbles with its own vector engine and then renders them
     * through this one has two implementations to keep in step, and an SVG filter its engine cannot draw
     * (Qt SVG, for one, implements no \c feTurbulence) would appear only in the committed output.  Going
     * through here means what the author approves on screen is what the render bakes.
     *
     * \param assetPath Absolute path to a PNG, SVG, or anything else libvips can load.
     * \param scale     Render scale; for a vector asset this is resolution, for a raster one a resample.
     * \return The RGBA buffer, or an invalid \c PixelBuffer if the asset could not be loaded.
     */
    [[nodiscard]] PixelBuffer rasterizeOverlay(const std::string& assetPath, double scale = 1.0) const;

    /**
     * \brief Same render, delivered as RGBA bytes.
     *
     * The form a consumer wants when it is going to *show* the result rather than composite it — a
     * preview that draws what the render will bake, including the SVG filters its own toolkit cannot
     * draw. Sharing this call rather than approximating it is the point: an effect that appeared only
     * in the committed output would be an effect nobody could author.
     *
     * \return An empty (invalid) raster when the asset cannot be loaded.
     */
    [[nodiscard]] OverlayRaster rasterizeOverlayRgba(const std::string& assetPath,
                                                    double scale = 1.0) const;

    /**
     * \brief Rasterises SVG held **in memory**, without it having to be a file first.
     *
     * For a consumer showing something it is still editing. Going through the file would make the
     * preview depend on the write having landed *and* on the filesystem reporting it back faithfully —
     * which a synced or virtual drive does not reliably do straight after a write. From bytes, what is
     * shown is what the consumer holds, and the file only has to be right by the time a render reads it.
     *
     * \return An empty (invalid) raster when \p svg is not loadable SVG.
     */
    [[nodiscard]] OverlayRaster rasterizeSvgRgba(const std::string& svg, double scale = 1.0) const;

    /**
     * \brief Rasterises the enabled overlays' assets once each, in \p overlays order.
     *
     * A disabled overlay, one with an empty path, or one that fails to load is skipped (reported,
     * non-fatal — a broken bubble must not abort a whole chapter render).  Each result is promoted to
     * RGBA so compositing has a consistent band layout.
     *
     * Each overlay carries its own rendered width, so size and placement can no longer disagree: they
     * come out of one \c Models::resolveOverlayAnchors() call against one target width, rather than from
     * a scale the caller had to remember to pass to two functions.
     *
     * A **mask** (\c Models::OverlayRole::Mask) is not in the result: rasterised with what its SVG covers shown
     * (\c Models::k_maskCoverageClass), it is cut out of every overlay before it in \p overlays that its box
     * meets, each keeping its alpha times one less the mask's. So it hides only what is below it, before any
     * slice is cut, and the slices need not know of it. A mask that fails to load, or to be cut out of one
     * overlay, is reported and skipped there.
     *
     * A **censor** (\c Models::OverlayRole::Censor) is in the result as its **patch**: the strip read round its
     * box, the overlays before it that meet it composited on, obscured by its effect (\c obscureRgba()), its alpha
     * what its asset covers (read as a mask's). Drawn in its place, it obscures what is below it and nothing above;
     * a mask after it cuts it as any overlay. The strip's rows past its top and bottom are its edge rows repeated,
     * so an effect does not darken there. A censor that fails, or has no \p strip to read, is reported and skipped;
     * one off the strip, or whose size is under a pixel, obscures nothing and is only skipped.
     *
     * \param overlays Overlays already resolved to absolute strip pixels by
     *                 \c Models::resolveOverlayAnchors().
     * \param strip    The strip the overlays lie on, before it is sliced; read only for a censor.
     * \param failures Optional: receives a line, for the user, for each overlay that could not be drawn or applied.
     * \return The successfully rasterised overlays with their placement; empty when none are usable.
     */
    [[nodiscard]] std::vector<LoadedOverlay> rasterizeOverlays(
        const std::vector<Models::PlacedOverlay>& overlays, ScaledStrip* strip = nullptr,
        std::vector<std::string>* failures = nullptr) const;

    /**
     * \brief A censor's effect on RGBA bytes, as the render applies it: for a consumer showing a censor.
     *
     * Pixelate makes blocks of \p size pixels, each the mean of its pixels, laid on the strip's grid: \p originX and
     * \p originY say where the image's top-left pixel lies on the strip. Blur is a Gaussian of sigma \p size. The
     * image's edges are repeated outward as far as the effect reaches, so give it the pixels round what is shown
     * (a block's worth, or three sigmas) for it to agree with the render there.
     *
     * \return The image obscured, the same size; \p image as it is when \p size is under a pixel; empty (invalid)
     *         when \p image is.
     */
    [[nodiscard]] OverlayRaster obscureRgba(const OverlayRaster& image, Models::CensorEffect effect, double size,
                                            int originX, int originY) const;

    /**
     * \brief Renders \p assetPath so that it comes out \p width pixels wide. \c 0 → its own size.
     *
     * Neither svgload nor a resize takes a target width — both take a ratio — so this probes the asset's
     * natural width once and then renders at the ratio that lands on the requested one. For a vector
     * asset the probe is a parse and the render is the pass that matters: it draws at the final
     * resolution instead of resampling something drawn at another.
     */
    [[nodiscard]] PixelBuffer rasterizeOverlayAtWidth(const std::string& assetPath, int width) const;

    /**
     * \brief Composites every loaded overlay intersecting this slice onto \p slice.
     *
     * For each overlay whose strip-Y span \c [y, y+h) overlaps \c [stripTopY, stripTopY + sliceHeight),
     * the bitmap is embedded into a slice-sized transparent layer at \c (x, y - stripTopY) — which clips
     * any part outside the slice — and blended over the slice with source-over alpha.  A slice that no
     * overlay intersects is returned unchanged (same pixels and band count), so slices away from any
     * overlay stay byte-identical to an overlay-free render.
     *
     * \param slice     The output slice pixels (ownership transferred in).  Must be valid.
     * \param stripTopY The slice's top Y in strip coordinates (\c SliceResult::stripTopY).
     * \param overlays  The rasterised overlays from \c rasterizeOverlays().
     * \return The slice with intersecting overlays composited (RGBA when any was applied).
     * \throws std::runtime_error if \p slice is invalid or a libvips operation fails.
     */
    [[nodiscard]] PixelBuffer composite(
        PixelBuffer slice, int stripTopY, const std::vector<LoadedOverlay>& overlays) const;
};

} // namespace Platemaker::Core

#endif // PLATEMAKER_CORE_STRIP_OVERLAY_COMPOSITOR_HPP
