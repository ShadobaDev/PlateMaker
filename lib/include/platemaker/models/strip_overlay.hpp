/**
 * \file lib/include/platemaker/models/strip_overlay.hpp
 * \brief StripOverlay - a placed artwork asset in the strip domain, and how its page anchor resolves.
 *
 * The other optional processing step (see \c colour_correction.hpp).  An overlay is an image asset the
 * *consumer* authored — raster (PNG) or vector (SVG) — placed either at an absolute strip-Y or relative
 * to a page's top edge; \c resolveOverlayAnchors() is what turns the second form into the first, once a
 * render knows where each page actually landed.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 *
 * \author ShadobaDev <shadobadev@gmail.com>
 * \date 2026-09-05
 *
 * \copyright Copyright (c) 2026 Bartlomiej Mucha <shadobadev@gmail.com>
 */

#ifndef PLATEMAKER_MODELS_STRIP_OVERLAY_HPP
#define PLATEMAKER_MODELS_STRIP_OVERLAY_HPP

#include <cmath>
#include <string>
#include <unordered_map>
#include <vector>

namespace Platemaker::Models {

/**
 * \brief How an overlay is blended onto the slice beneath it — a curated subset of libvips' blend modes.
 *
 * \c Over is normal source-over (the default). The others are the painting modes useful for
 * bubbles/effects; the compositor maps each to the matching \c VipsBlendMode.
 */
enum class BlendMode {
    Over,     //!< Normal source-over (default).
    Multiply, //!< Darkens: result = base × overlay.
    Screen,   //!< Lightens: inverse-multiply.
    Overlay,  //!< Multiply/screen by base lightness (contrast).
    Darken,   //!< Per-channel minimum.
    Lighten   //!< Per-channel maximum.
};

/**
 * \brief What an overlay does to the strip: drawn onto it, or cutting the overlays below it.
 */
enum class OverlayRole {
    Overlay, //!< Drawn onto the slices (the default).
    Mask,    //!< Not drawn: hides the overlays below it where its asset covers them (StripOverlay::role).
    Censor,  //!< Not drawn: pixelates or blurs what is below it where its asset covers it (StripOverlay::censor).
};

/**
 * \brief How a censor (\c OverlayRole::Censor) obscures what is below it.
 */
enum class CensorEffect {
    Pixelate, //!< Blocks \c StripOverlay::censorSizeFrac wide, each the mean of its pixels, on the strip's grid.
    Blur,     //!< A Gaussian blur whose sigma is \c StripOverlay::censorSizeFrac.
};

/**
 * \brief The class of what a mask's SVG covers, when it draws that hidden: a group with \c opacity="0".
 *
 * The library shows it when it rasterises a mask (a stylesheet sets its opacity to 1), and nothing else does: a
 * viewer, or a library that does not know masks, draws the asset as the transparent image it is, rather than
 * as a black shape over the strip.
 */
inline constexpr const char* k_maskCoverageClass = "platemaker-coverage";

/**
 * \brief A named group of overlays (\c StripOverlay::groupUid): what the consumer gathers to work on together, and
 *        the reach of the masks inside it.
 *
 * A mask (\c OverlayRole::Mask) in a group cuts only the overlays of the same group below it; a mask in no group cuts
 * every overlay below it, those in groups included. A muted group's overlays are not composited, and each keeps its
 * own \c StripOverlay::enabled for when the group is enabled again. A censor obscures what is below it whatever the
 * groups. The library does not require a group's overlays to stand together in composite order.
 */
struct OverlayGroup {
    std::string uid;           //!< Local unique id ("grp-<hex>"), minted by ProjectItem::addOverlayGroup().
    std::string name;          //!< What the consumer calls it; never read by the library.
    bool enabled   = true;     //!< False: none of its overlays is composited.
    bool collapsed = false;    //!< The consumer's view of the group, kept so work resumes as it was left; never read.

    [[nodiscard]] bool operator==(const OverlayGroup& o) const noexcept
    {
        return uid == o.uid && name == o.name && enabled == o.enabled && collapsed == o.collapsed;
    }
    [[nodiscard]] bool operator!=(const OverlayGroup& o) const noexcept { return !(*this == o); }
};

/**
 * \brief One text/bubble overlay composited onto the strip at render time (strip domain).
 *
 * The overlay is a consumer-authored image asset positioned by its top-left corner in **strip
 * coordinates** (the continuous, post-scale strip the slices are cut from).  The compositor draws it
 * onto every output slice its box intersects; libvips clips a layer that straddles a slice cut, so an
 * overlay spanning two slices lands correctly on both.
 *
 * Treated as a **resource parallel to an input file**: the consumer creates the asset, but the library
 * owns the inventory — \c ProjectItem::addOverlay() mints the \c uid, computes the \c sha256, and dedups
 * identical content. Prefer that over constructing a record by hand (see \c ProjectItem).
 */
struct StripOverlay {
    std::string uid;        //!< Local unique id (e.g. "ovl-<hex>"), minted by ProjectItem::addOverlay().

    /**
     * \brief Absolute path to the artwork on disk — **raster (PNG) or vector (SVG)**.
     *
     * The loader dispatches on content, so the consumer chooses the format and the library never needs
     * to know which it got.  A vector asset is the better choice for authored text and bubbles: it
     * rasterises at whatever size \c wFrac asks for, so re-profiling a chapter to a wider target width
     * costs a re-render rather than a resample.
     *
     * The library reads this path and never copies or writes it, exactly as it treats an input page.
     */
    std::string assetPath;
    std::string sha256;     //!< SHA-256 of the asset — feeds staleness + dedup (a re-authored asset re-renders output).

    /**
     * \brief The input page this overlay rides on — empty means absolute strip coordinates.
     *
     * Keyed by \c InputFile::uid, the same stable page identity \c ColourCorrection::excludedInputUids
     * uses, so a rename does not detach a bubble from its page.  When set, \c y is measured from that
     * page's top edge in the strip rather than from the strip's; \c resolveOverlayAnchors() turns the
     * pair back into an absolute strip-Y once the layout is known.
     *
     * This is what survives editing the chapter.  A bubble stored at an absolute strip-Y drifts onto the
     * wrong artwork the moment anything above it changes height — a page inserted or reordered, a canvas
     * profile's margins edited, a page dropped as unreadable — and the drift is silent.  Anchored, the
     * bubble moves with its page and only its own page can move it.
     */
    std::string anchorInputUid;

    /**
     * \brief Top-left X, as a **fraction of the render's target width**.
     *
     * Every coordinate here is measured in one unit: the width the strip is rendered at. Pixels are
     * meaningless without the width they were measured against, and every mechanism for remembering
     * that width can be captured at the wrong moment, lost, or disagreed about by two consumers — a
     * fraction cannot, because there is nothing to remember. Re-profiling a chapter from 800 px to
     * 1600 px is a no-op on this record: \c 0.42 means the same place at either width.
     *
     * Every page is scaled to that same target width, so the strip and a page share one X origin and
     * \c xFrac means the same thing anchored or not.
     */
    double    xFrac = 0.0;

    /**
     * \brief Top-left Y, in the same unit as \c xFrac: fractions of the **target width**.
     *
     * Of the width, not the height, deliberately. One unit for both axes means the placement carries no
     * dependence on a page's aspect ratio, and it is the only rule that also works for an unanchored
     * overlay — which has no page to be a fraction of. A page several screens tall simply gives \c yFrac
     * greater than 1.
     *
     * Measured from the anchor page's top edge when \c anchorInputUid is set, else from the strip's.
     */
    double    yFrac = 0.0;

    /**
     * \brief Rendered width, in the same unit again. **0 means "the asset's own pixel size"**.
     *
     * This is what makes an overlay self-describing: the asset's natural size stops being load-bearing,
     * so re-emitting a bubble's SVG at a different internal size can no longer change how big it
     * renders. Only its aspect ratio still comes from the file, and the height follows from that — one
     * number, not two.
     *
     * \c 0 is the honest default for artwork placed before this existed, and for a consumer that simply
     * wants the asset drawn at its own size.
     */
    double    wFrac = 0.0;

    bool      enabled = true;           //!< Per-overlay toggle; a disabled overlay is not composited.
    BlendMode blend   = BlendMode::Over; //!< How it blends onto the slice beneath.

    /**
     * \brief Drawn (\c Overlay), or a \c Mask: its asset's alpha is how much it hides of every overlay **below**
     *        it in composite order, where they meet — wholly where it is opaque, partly where it is partly so.
     *
     * The pages and the overlays above it are untouched, and a mask is never drawn itself; \c blend is not read.
     * An SVG mask may draw what it covers hidden, under \c k_maskCoverageClass, so that only a library that
     * knows masks sees it; a raster mask's alpha is read as it is. A disabled mask hides nothing.
     */
    OverlayRole role = OverlayRole::Overlay;

    /**
     * \brief A censor's effect; read only when \c role is \c OverlayRole::Censor.
     *
     * A censor is not drawn: what is below it, the strip and the overlays before it in composite order, is
     * obscured by the effect where its asset covers it, wholly where the asset is opaque, partly where it is partly
     * so. It is drawn in its place in composite order, so the overlays above it are untouched and a mask above it
     * cuts it as any overlay (what is below it then shows as it is). Its asset covers as a mask's does
     * (\c k_maskCoverageClass).
     */
    CensorEffect censor = CensorEffect::Pixelate;
    /**
     * \brief The censor's strength, in the placement's unit (a fraction of the target width): Pixelate's block, Blur's
     *        sigma. Read only for a censor; one that comes to under a pixel obscures nothing.
     */
    double censorSizeFrac = 0.0;

    /**
     * \brief The \c OverlayGroup::uid of the group it is in; empty for none.
     *
     * One that names no group of the project is in no group: the render treats it so, and the uid is kept, as an
     * anchor to a page that is gone is kept (see \c groupOf()).
     */
    std::string groupUid;

    /**
     * \brief What the consumer made the asset from — its own editable description — as the text of a JSON
     *        object; empty for none.
     *
     * The library stores it with the overlay and never reads it: it renders the asset, and the content is
     * whatever the consumer needs to edit the asset again (a bubble's shape, line and words). So the
     * description lives in the workspace file beside the placement it belongs to, and the asset can be
     * derived from it again. The workspace file embeds it as a JSON object; text that is not one is not
     * written, and a value that is not one is not read, so a consumer always gets back an object or nothing.
     * It takes no part in staleness: the asset's \c sha256 is what a render depends on.
     */
    std::string content;

    /**
     * Brief Value equality over every field.
     *
     * So that a consumer can ask whether an edit changed anything without re-deriving the answer field
     * by field — which is how a new field comes to be silently left out of the comparison. The
     * fractions are compared exactly rather than fuzzily: they are stored values, not computed ones,
     * and a placement that round-trips through a file has to compare equal to itself.
     */
    [[nodiscard]] bool operator==(const StripOverlay& o) const noexcept
    {
        return uid == o.uid && assetPath == o.assetPath && sha256 == o.sha256
            && anchorInputUid == o.anchorInputUid && xFrac == o.xFrac && yFrac == o.yFrac
            && wFrac == o.wFrac && enabled == o.enabled && blend == o.blend && role == o.role
            && censor == o.censor && censorSizeFrac == o.censorSizeFrac && groupUid == o.groupUid
            && content == o.content;
    }
    [[nodiscard]] bool operator!=(const StripOverlay& o) const noexcept 
    { 
        return !(*this == o); 
    }
};

/**
 * \brief One overlay resolved against a known layout: absolute strip **pixels**, ready to composite.
 *
 * A separate type from \c StripOverlay on purpose. The stored form is resolution-independent and the
 * drawable form is not, and they were previously the same struct with its fields quietly reinterpreted
 * — which made "resolve twice" a thing that compiled. It no longer is.
 */
struct PlacedOverlay {
    std::string uid;        //!< Copied from the record, so a diagnostic can name the overlay.
    std::string assetPath;  //!< Copied from the record.
    int  x = 0;             //!< Absolute strip X, in this render's pixels.
    int  y = 0;             //!< Absolute strip Y, in this render's pixels.
    int  width = 0;         //!< Rendered width in pixels; **0 = the asset's own size**.
    bool enabled = true;    //!< Carried through so the compositor skips it, exactly as before.
    BlendMode blend = BlendMode::Over;
    OverlayRole role = OverlayRole::Overlay;   //!< Copied from the record.
    CensorEffect censor = CensorEffect::Pixelate;   //!< Copied from the record.
    double censorSize = 0.0;   //!< The censor's strength in this render's pixels (\c StripOverlay::censorSizeFrac).
    std::string group;   //!< The uid of the group it is in, empty for none or for a group the project does not have.
};

/**
 * \brief The group @p overlay is in, among @p groups; null when it is in none, or names a group that is not there.
 *
 * The one reading of \c StripOverlay::groupUid, shared by the render and the staleness signature so they cannot
 * disagree. A linear search: a project has tens of groups, not thousands.
 */
[[nodiscard]] inline const OverlayGroup* groupOf(const StripOverlay&              overlay,
                                                 const std::vector<OverlayGroup>& groups) noexcept
{
    if (overlay.groupUid.empty())
        return nullptr;
    for (const auto& g : groups)
        if (g.uid == overlay.groupUid)
            return &g;
    return nullptr;
}

/**
 * \brief Turns page-anchored overlays into absolute strip coordinates for a known strip layout.
 *
 * The bridge between the two ways an overlay can be placed (see \c StripOverlay::anchorInputUid): the
 * durable, page-relative form the project stores, and the absolute strip-Y the compositor draws at.
 * Both the render and a consumer's preview call this with the layout they are about to draw, so the
 * preview cannot disagree with the render about where a bubble lands.
 *
 * Every fraction becomes pixels at \p targetWidth; an anchored overlay additionally gets its page's top
 * added to \c y.  The result is a different type (\c PlacedOverlay), so "resolve it twice" is no longer
 * something that compiles — it used to be the same struct with its fields reinterpreted, and the only
 * thing stopping a second call was a sentence in this comment.
 *
 * An overlay in a muted group (\c OverlayGroup::enabled false) comes out disabled, as one muted by its own
 * \c enabled does; its group's uid is carried for a mask's reach (\c PlacedOverlay::group).
 *
 * An overlay whose anchor page is **not in the layout** is *dropped from the result* and reported in
 * \p orphanedUids.  That is the honest reading of "the page it sat on is not being rendered": the page
 * may have been removed, or skipped this run as missing/unreadable.  Nothing is deleted — the record
 * stays in the project, so a consumer can list orphans and offer to re-anchor them, and the overlay
 * reappears by itself once its page is back.
 *
 * \param overlays          The project's overlays, in composite order.
 * \param groups            The project's overlay groups (\c ProjectItem::getOverlayGroups()).
 * \param pageTopByInputUid Strip-Y of each page's top edge, keyed by \c InputFile::uid — built from the
 *                          pages that actually landed in the strip (or, in a consumer, from the same
 *                          preview layout it is drawing).
 * \param targetWidth       The width this render (or preview) lays the strip out at. Every fraction on
 *                          the record is in this unit, so this is the only number needed to turn the
 *                          durable form into pixels — there is no authored width to remember.
 * \param orphanedUids      Optional: receives the \c uid of each overlay dropped for a missing anchor.
 * \return The overlays that can be placed, in the input order, all in absolute strip pixels.
 */
[[nodiscard]] inline std::vector<PlacedOverlay> resolveOverlayAnchors(
    const std::vector<StripOverlay>&            overlays,
    const std::vector<OverlayGroup>&            groups,
    const std::unordered_map<std::string, int>& pageTopByInputUid,
    int                                         targetWidth,
    std::vector<std::string>*                   orphanedUids = nullptr)
{
    const auto px = [targetWidth](double f) {
        return static_cast<int>(std::lround(f * targetWidth));
    };

    std::vector<PlacedOverlay> resolved;
    resolved.reserve(overlays.size());

    for (const auto& o : overlays) {
        PlacedOverlay p;
        p.uid       = o.uid;
        p.assetPath = o.assetPath;
        const OverlayGroup* group = groupOf(o, groups);
        p.enabled   = o.enabled && (!group || group->enabled);
        p.group     = group ? group->uid : std::string{};
        p.blend     = o.blend;
        p.role      = o.role;
        p.censor    = o.censor;
        p.censorSize = o.censorSizeFrac * targetWidth;   // not rounded: a sigma need not be whole
        p.x         = px(o.xFrac);
        p.width     = px(o.wFrac);   // 0 stays 0 — the asset's own size

        if (o.anchorInputUid.empty()) {   // already absolute: y is measured from the strip's top
            p.y = px(o.yFrac);
            resolved.push_back(std::move(p));
            continue;
        }

        const auto it = pageTopByInputUid.find(o.anchorInputUid);
        if (it == pageTopByInputUid.end()) {
            if (orphanedUids)
                orphanedUids->push_back(o.uid);
            continue;
        }

        // The offset scales; the page top does not — it is already in this render's own pixels.
        p.y = px(o.yFrac) + it->second;
        resolved.push_back(std::move(p));
    }

    return resolved;
}

} // namespace Platemaker::Models

#endif // PLATEMAKER_MODELS_STRIP_OVERLAY_HPP
