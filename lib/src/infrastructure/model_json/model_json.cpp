/**
 * \file lib/src/infrastructure/model_json/model_json.cpp
 * \brief Definitions of the Platemaker::Models JSON codec declared in model_json.hpp.
 *
 * Moved out of workspace_serializer.cpp so the same codec can be shared by the serializer (file
 * I/O) and by ProjectEditor / WorkspaceEditor (partial snapshot/restore for undo/redo).
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 *
 * \author ShadobaDev <shadobadev@gmail.com>
 * \copyright Copyright (c) 2026 Bartlomiej Mucha <shadobadev@gmail.com>
 */

#include <cctype>
#include "infrastructure/model_json/model_json.hpp"

#include <stdexcept>
#include <vector>

namespace Platemaker::Models {

// --- RGBA ---
void to_json(nlohmann::json& j, const RGBA& v) {
    j = nlohmann::json{{"r", v.r}, {"g", v.g}, {"b", v.b}, {"a", v.a}};
}
void from_json(const nlohmann::json& j, RGBA& v) {
    j.at("r").get_to(v.r);
    j.at("g").get_to(v.g);
    j.at("b").get_to(v.b);
    j.at("a").get_to(v.a);
}

// --- Size ---
void to_json(nlohmann::json& j, const Size& v) {
    j = nlohmann::json{{"width", v.width}, {"height", v.height}};
}
void from_json(const nlohmann::json& j, Size& v) {
    j.at("width").get_to(v.width);
    j.at("height").get_to(v.height);
}

// --- Margins ---
void to_json(nlohmann::json& j, const Margins& v) {
    j = nlohmann::json{
        {"top", v.top}, {"right", v.right},
        {"bottom", v.bottom}, {"left", v.left}};
}
void from_json(const nlohmann::json& j, Margins& v) {
    j.at("top").get_to(v.top);
    j.at("right").get_to(v.right);
    j.at("bottom").get_to(v.bottom);
    j.at("left").get_to(v.left);
}

// --- JpegOptions ---
void to_json(nlohmann::json& j, const JpegOptions& v) {
    j = nlohmann::json{
        {"quality",     v.quality},
        {"subsampling", v.subsampling},
        {"optimize",    v.optimize},
        {"progressive", v.progressive}
    };
}
void from_json(const nlohmann::json& j, JpegOptions& v) {
    j.at("quality").get_to(v.quality);
    j.at("subsampling").get_to(v.subsampling);
    j.at("optimize").get_to(v.optimize);
    j.at("progressive").get_to(v.progressive);
}

// --- PngOptions ---
void to_json(nlohmann::json& j, const PngOptions& v) {
    j = nlohmann::json{
        {"compression", v.compression},
        {"interlaced",  v.interlaced}
    };
}
void from_json(const nlohmann::json& j, PngOptions& v) {
    if (j.contains("compression")) j.at("compression").get_to(v.compression);
    if (j.contains("interlaced"))  j.at("interlaced").get_to(v.interlaced);
}

// --- WebpOptions ---
void to_json(nlohmann::json& j, const WebpOptions& v) {
    j = nlohmann::json{
        {"quality",  v.quality},
        {"lossless", v.lossless},
        {"effort",   v.effort}
    };
}
void from_json(const nlohmann::json& j, WebpOptions& v) {
    if (j.contains("quality"))  j.at("quality").get_to(v.quality);
    if (j.contains("lossless")) j.at("lossless").get_to(v.lossless);
    if (j.contains("effort"))   j.at("effort").get_to(v.effort);
}

// --- CanvasTemplateInfo ---
void to_json(nlohmann::json& j, const CanvasTemplateInfo& v) {
    j = nlohmann::json{
        {"path",        v.path},
        {"format",      v.format},
        {"fingerprint", v.fingerprint},
        {"sha256",      v.sha256},
        {"generatedAt", v.generatedAt}
    };
}
void from_json(const nlohmann::json& j, CanvasTemplateInfo& v) {
    if (j.contains("path"))        j.at("path").get_to(v.path);
    if (j.contains("fingerprint")) j.at("fingerprint").get_to(v.fingerprint);
    if (j.contains("sha256"))      j.at("sha256").get_to(v.sha256);
    if (j.contains("generatedAt")) j.at("generatedAt").get_to(v.generatedAt);
    if (j.contains("format")) {
        j.at("format").get_to(v.format);
    } else {
        // A version-2 entry recorded no format: the file's extension says what it is.
        const auto dot = v.path.find_last_of('.');
        std::string ext = dot == std::string::npos ? std::string{} : v.path.substr(dot + 1);
        for (auto& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        v.format = ext == "psd" ? TemplateFormat::Psd : TemplateFormat::Png;
    }
}

namespace {

// A version-2 workspace tracked one template per profile, under "templateInfo", with a signature that
// may predate the fields added since. Finish it with what that file really is, so the template checks
// as outdated for the right reason ("DPI 25.4 → 300") rather than a missing one: a file written before
// the resolution was recorded is 25.4 DPI (libvips' 1 px/mm), and its extension names its format. A
// PSD's empty layer was never recorded and stays missing — unknown, so that template is outdated too.
CanvasTemplateInfo migratedTemplateInfo(CanvasTemplateInfo t)
{
    if (!t.fingerprint.empty()) {
        if (t.fingerprint.find(";dpi=") == std::string::npos) t.fingerprint += ";dpi=25.4";
        if (t.fingerprint.find(";fmt=") == std::string::npos)
            t.fingerprint += t.format == TemplateFormat::Psd ? ";fmt=psd" : ";fmt=png";
    }
    return t;
}

} // namespace

// --- CanvasTemplateSettings ---
void to_json(nlohmann::json& j, const CanvasTemplateSettings& v) {
    j = nlohmann::json{
        {"format",     v.format},
        {"emptyLayer", v.emptyLayer}
    };
}
void from_json(const nlohmann::json& j, CanvasTemplateSettings& v) {
    if (j.contains("format"))     j.at("format").get_to(v.format);
    if (j.contains("emptyLayer")) j.at("emptyLayer").get_to(v.emptyLayer);
}

// --- CanvasProfile ---
void to_json(nlohmann::json& j, const CanvasProfile& v) {
    j = nlohmann::json{
        {"id",                     v.id},
        {"name",                   v.name},
        {"canvasSize",             v.canvasSize},
        {"margins",                v.margins},
        {"dpi",                    v.dpi},
        {"visualColour",           v.visualColour},
        {"backgroundColour",       v.backgroundColour},
        {"hintUserSafeAreaSelect", v.hintUserSafeAreaSelect},
        {"templates",              v.templates},
        {"templateSettings",       v.templateSettings}
    };
}
void from_json(const nlohmann::json& j, CanvasProfile& v) {
    // Left empty when absent (pre-id workspaces); load() mints a unique id and
    // relinks the legacy "cp-<name>" references.  See mintMissingProfileIds().
    if (j.contains("id")) j.at("id").get_to(v.id);
    j.at("name").get_to(v.name);
    j.at("canvasSize").get_to(v.canvasSize);
    j.at("margins").get_to(v.margins);
    if (j.contains("dpi"))                                    // additive
        j.at("dpi").get_to(v.dpi);
    if (j.contains("visualColour"))
        j.at("visualColour").get_to(v.visualColour);
    if (j.contains("backgroundColour"))
        j.at("backgroundColour").get_to(v.backgroundColour);
    if (j.contains("hintUserSafeAreaSelect"))
        j.at("hintUserSafeAreaSelect").get_to(v.hintUserSafeAreaSelect);
    if (j.contains("templates")) {
        j.at("templates").get_to(v.templates);
    } else if (j.contains("templateInfo")) {                  // version 2: one tracked file
        const auto legacy = j.at("templateInfo").get<CanvasTemplateInfo>();
        if (!legacy.path.empty())
            v.templates.push_back(migratedTemplateInfo(legacy));
    }
    if (j.contains("templateSettings"))                       // additive
        j.at("templateSettings").get_to(v.templateSettings);
}

// --- OutputProfile ---
void to_json(nlohmann::json& j, const OutputProfile& v) {
    j = nlohmann::json{
        {"id",              v.id},
        {"name",            v.name},
        {"targetWidth",     v.targetWidth},
        {"sliceHeight",     v.sliceHeight},
        {"lastSlicePolicy", v.lastSlicePolicy},
        {"outputFormat",    v.outputFormat},
        {"jpegOptions",     v.jpegOptions},
        {"pngOptions",      v.pngOptions},
        {"webpOptions",     v.webpOptions},
        {"startIndex",      v.startIndex},
        {"dpi",             v.dpi}
    };
}
void from_json(const nlohmann::json& j, OutputProfile& v) {
    if (j.contains("id")) j.at("id").get_to(v.id); // back-compat: missing in v1
    j.at("name").get_to(v.name);
    j.at("targetWidth").get_to(v.targetWidth);
    j.at("sliceHeight").get_to(v.sliceHeight);
    j.at("lastSlicePolicy").get_to(v.lastSlicePolicy);
    j.at("outputFormat").get_to(v.outputFormat);
    j.at("jpegOptions").get_to(v.jpegOptions);
    if (j.contains("pngOptions"))  j.at("pngOptions").get_to(v.pngOptions);   // additive
    if (j.contains("webpOptions")) j.at("webpOptions").get_to(v.webpOptions); // additive
    j.at("startIndex").get_to(v.startIndex);
    if (j.contains("dpi")) j.at("dpi").get_to(v.dpi);                         // additive
}

// --- CurvePoint ---
void to_json(nlohmann::json& j, const CurvePoint& v) {
    j = nlohmann::json{{"x", v.x}, {"y", v.y}};
}
void from_json(const nlohmann::json& j, CurvePoint& v) {
    j.at("x").get_to(v.x);
    j.at("y").get_to(v.y);
}

// --- ColourCurves ---
// The JSON keys stay "r"/"g"/"b" although the members are now red/green/blue: the field names are a
// C++ readability fix, and renaming the keys would make every existing workspace lose its curves.
void to_json(nlohmann::json& j, const ColourCurves& v) {
    j = nlohmann::json{
        {"master", v.master}, {"r", v.red}, {"g", v.green}, {"b", v.blue}
    };
}
void from_json(const nlohmann::json& j, ColourCurves& v) {
    if (j.contains("master")) j.at("master").get_to(v.master);
    if (j.contains("r"))      j.at("r").get_to(v.red);
    if (j.contains("g"))      j.at("g").get_to(v.green);
    if (j.contains("b"))      j.at("b").get_to(v.blue);
}

// --- ColourCorrection ---
void to_json(nlohmann::json& j, const ColourCorrection& v) {
    j = nlohmann::json{
        {"curves",            v.curves},
        {"brightness",        v.brightness},
        {"contrast",          v.contrast},
        {"saturation",        v.saturation},
        {"excludedInputUids", v.excludedInputUids}
    };
}
void from_json(const nlohmann::json& j, ColourCorrection& v) {
    // All additive: an old workspace has no "colourCorrection" object at all, and a future field left
    // out of an older file simply keeps its struct default (neutral / identity curves). An unknown key
    // is ignored, which is how a file written before the master toggle was dropped still loads — the
    // grade it carries is simply live, as its values always said it was.
    if (j.contains("curves"))            j.at("curves").get_to(v.curves);
    if (j.contains("brightness"))        j.at("brightness").get_to(v.brightness);
    if (j.contains("contrast"))          j.at("contrast").get_to(v.contrast);
    if (j.contains("saturation"))        j.at("saturation").get_to(v.saturation);
    if (j.contains("excludedInputUids")) j.at("excludedInputUids").get_to(v.excludedInputUids);
}

// --- StripOverlay ---
void to_json(nlohmann::json& j, const StripOverlay& v) {
    j = nlohmann::json{
        {"uid",        v.uid},
        {"assetPath",  v.assetPath},
        {"sha256",     v.sha256},
        {"anchorInputUid", v.anchorInputUid},
        {"xFrac",      v.xFrac},
        {"yFrac",      v.yFrac},
        {"wFrac",      v.wFrac},
        {"enabled",    v.enabled},
        {"blend",      v.blend}
    };
    // Only a mask or a censor says so: a workspace with neither is written as it was.
    if (v.role != OverlayRole::Overlay)
        j["role"] = v.role;
    if (v.role == OverlayRole::Censor) {
        j["censor"]         = v.censor;
        j["censorSizeFrac"] = v.censorSizeFrac;
    }
    if (!v.groupUid.empty())   // only in a group: a workspace with none is written as it was
        j["groupUid"] = v.groupUid;
    // Embedded as the object it is, so the file stays readable; parsed without throwing, and only an object
    // is written (StripOverlay::content).
    if (!v.content.empty()) {
        nlohmann::json content = nlohmann::json::parse(v.content, nullptr, /*allow_exceptions=*/false);
        if (content.is_object())
            j["content"] = std::move(content);
    }
}
void from_json(const nlohmann::json& j, StripOverlay& v) {
    if (j.contains("uid"))        j.at("uid").get_to(v.uid);
    if (j.contains("assetPath"))  j.at("assetPath").get_to(v.assetPath);
    if (j.contains("sha256"))     j.at("sha256").get_to(v.sha256);
    // Additive: absent → empty → the overlay keeps the absolute strip-Y an older workspace stored.
    if (j.contains("anchorInputUid")) j.at("anchorInputUid").get_to(v.anchorInputUid);
    if (j.contains("xFrac"))      j.at("xFrac").get_to(v.xFrac);
    if (j.contains("yFrac"))      j.at("yFrac").get_to(v.yFrac);
    if (j.contains("wFrac"))      j.at("wFrac").get_to(v.wFrac);
    if (j.contains("enabled"))    j.at("enabled").get_to(v.enabled);
    if (j.contains("blend"))      j.at("blend").get_to(v.blend); // additive (default Over)
    if (j.contains("role"))       j.at("role").get_to(v.role);   // additive (default Overlay)
    if (j.contains("censor"))     j.at("censor").get_to(v.censor);
    if (j.contains("censorSizeFrac")) j.at("censorSizeFrac").get_to(v.censorSizeFrac);
    if (j.contains("groupUid"))   j.at("groupUid").get_to(v.groupUid);   // additive (default: in no group)
    // Additive: absent, or not an object → no content (StripOverlay::content).
    if (j.contains("content") && j.at("content").is_object())
        v.content = j.at("content").dump();
}

// --- OverlayGroup ---
void to_json(nlohmann::json& j, const OverlayGroup& v) {
    j = nlohmann::json{
        {"uid",       v.uid},
        {"name",      v.name},
        {"enabled",   v.enabled},
        {"collapsed", v.collapsed}
    };
}
void from_json(const nlohmann::json& j, OverlayGroup& v) {
    if (j.contains("uid"))       j.at("uid").get_to(v.uid);
    if (j.contains("name"))      j.at("name").get_to(v.name);
    if (j.contains("enabled"))   j.at("enabled").get_to(v.enabled);
    if (j.contains("collapsed")) j.at("collapsed").get_to(v.collapsed);
}

// --- InputFile ---
void to_json(nlohmann::json& j, const InputFile& v) {
    j = nlohmann::json{
        {"uid", v.uid},
        {"filePath", v.filePath},
        {"sha256", v.sha256},
        {"order", v.order},
        {"thumbnailPath", v.thumbnailPath},
        {"status", v.status},
        {"lastProcessed", v.lastProcessed},
        {"contributesTo", v.contributesTo},
        {"canvasProfileId", v.canvasProfileId},
        {"canvasFingerprint", v.canvasFingerprint},
        {"width", v.width},
        {"height", v.height}
    };
}
void from_json(const nlohmann::json& j, InputFile& v) {
    // uid: absent in workspaces written under the old "uuid" key (no longer read) — left empty and
    // minted by ProjectItem::ensureUniqueFileUids() at load time.
    if (j.contains("uid")) j.at("uid").get_to(v.uid);
    j.at("filePath").get_to(v.filePath);
    j.at("sha256").get_to(v.sha256);
    j.at("order").get_to(v.order);
    j.at("thumbnailPath").get_to(v.thumbnailPath);
    j.at("status").get_to(v.status);
    j.at("lastProcessed").get_to(v.lastProcessed);
    j.at("contributesTo").get_to(v.contributesTo);
    // additive — absent in workspaces written before canvas-profile staleness was
    // tracked; an empty fingerprint simply means "no baseline for this page".
    if (j.contains("canvasProfileId"))   j.at("canvasProfileId").get_to(v.canvasProfileId);
    if (j.contains("canvasFingerprint")) j.at("canvasFingerprint").get_to(v.canvasFingerprint);
    // additive — the recorded display W×H (0 = unknown). Absent in workspaces written before
    // per-input dimensions were tracked; detectCanvasConfigChange() then falls back to the coarse
    // list comparison for that page until the next render records its size.
    if (j.contains("width"))  j.at("width").get_to(v.width);
    if (j.contains("height")) j.at("height").get_to(v.height);
}

// --- SourceSegment ---
void to_json(nlohmann::json& j, const SourceSegment& v) {
    j = nlohmann::json{
        {"sourceFilePath", v.sourceFilePath},
        {"srcY", v.sourceY},   // key kept: renaming it would orphan every stored provenance record
        {"height", v.height}
    };
}
void from_json(const nlohmann::json& j, SourceSegment& v) {
    j.at("sourceFilePath").get_to(v.sourceFilePath);
    j.at("srcY").get_to(v.sourceY);
    j.at("height").get_to(v.height);
}

// --- OutputFile ---
void to_json(nlohmann::json& j, const OutputFile& v) {
    j = nlohmann::json{
        {"uid", v.uid},
        {"fileName", v.fileName},
        {"sha256", v.sha256},
        {"sourceMap", v.sourceMap},
        {"status", v.status}
    };
}
void from_json(const nlohmann::json& j, OutputFile& v) {
    if (j.contains("uid")) j.at("uid").get_to(v.uid); // minted at load if absent (old "uuid" ignored)
    j.at("fileName").get_to(v.fileName);
    j.at("sha256").get_to(v.sha256);
    j.at("sourceMap").get_to(v.sourceMap);
    j.at("status").get_to(v.status);
}

// --- ProjectItem ---
void to_json(nlohmann::json& j, const ProjectItem& v) {
    j = nlohmann::json{
        {"name",             v.name},
        {"uid",              v.uid},
        {"inputDirectory",   v.inputDirectory},
        {"canvasProfileIds", v.canvasProfileIds()},
        {"outputProfileId",  v.outputProfileId()},
        {"outputSignature",  v.outputSignature},
        {"canvasProfileIdsAtRender", v.canvasProfileIdsAtRender},
        {"inputOrderAtRender", v.inputOrderAtRender},
        {"processingSignature", v.processingSignature},
        {"colourCorrection", v.colourCorrection},
        {"stripOverlays",    v.getStripOverlays()},
        {"inputFiles",       v.getInputImages()},
        {"outputFiles",      v.getOutputImages()},
        {"outputDirectory",  v.getOutputDirectory()}
    };
    if (!v.getOverlayGroups().empty())   // only with groups: a workspace with none is written as it was
        j["overlayGroups"] = v.getOverlayGroups();
}
void from_json(const nlohmann::json& j, ProjectItem& v) {
    if (j.contains("name"))             j.at("name").get_to(v.name);
    if (j.contains("uid"))              j.at("uid").get_to(v.uid); // minted at load if absent (old "uuid" ignored)
    if (j.contains("inputDirectory"))   j.at("inputDirectory").get_to(v.inputDirectory);
    // canvasProfileIds / outputProfileId are intentionally NOT read here: they are private and only
    // WorkspaceEditor / WorkspaceSerializer / ProjectEditor may write them. load() installs them per
    // project, and ProjectEditor::restore() reads them from the same JSON via the friend path.
    if (j.contains("outputSignature"))  j.at("outputSignature").get_to(v.outputSignature);
    if (j.contains("canvasProfileIdsAtRender"))
        j.at("canvasProfileIdsAtRender").get_to(v.canvasProfileIdsAtRender);
    if (j.contains("inputOrderAtRender"))
        j.at("inputOrderAtRender").get_to(v.inputOrderAtRender);
    if (j.contains("processingSignature"))
        j.at("processingSignature").get_to(v.processingSignature);
    // additive — absent in workspaces written before optional processing steps existed; an absent
    // object / array leaves colourCorrection disabled and stripOverlays empty (a byte-identical render).
    if (j.contains("colourCorrection")) j.at("colourCorrection").get_to(v.colourCorrection);
    // Additive: absent → 0 → the overlays were authored at whatever this render targets.
    if (j.contains("stripOverlays"))    j.at("stripOverlays").get_to(v.getStripOverlays());
    if (j.contains("overlayGroups"))    j.at("overlayGroups").get_to(v.getOverlayGroups());   // additive
    j.at("inputFiles").get_to(v.getInputImages());
    j.at("outputFiles").get_to(v.getOutputImages());
    j.at("outputDirectory").get_to(v.getOutputDirectory());
}

// --- Workspace ---
void to_json(nlohmann::json& j, const Workspace& v) {
    // Presets are baked-in and never persisted, and none can be here to filter: the palette is private
    // to WorkspaceEditor, whose every setter drops them.
    j = nlohmann::json{
        {"version",         v.version},
        {"canvasProfiles",  v.canvasProfiles()},
        {"outputProfiles",  v.outputProfiles()},
        {"projectItems",    v.projectItems},
        {"outputDirectory", v.outputDirectory},
        {"stripDirty",      v.stripDirty}
    };
}
void from_json(const nlohmann::json& j, Workspace& v) {
    // Detect legacy workspace format (pre-ProjectItem refactoring).
    if (j.contains("pages") || j.contains("processedFiles")) {
        throw std::runtime_error(
            "Workspace schema is incompatible with this version of Platemaker.\n"
            "  The workspace was created with an older version that stored 'pages'\n"
            "  and 'processedFiles' directly in the workspace.\n"
            "  Please create a new workspace with:\n"
            "    platemaker workspace create --output <new-workspace.platemaker.json>");
    }

    j.at("version").get_to(v.version);
    // Profile palettes are intentionally NOT read here: Workspace's vectors are private and only
    // WorkspaceEditor may write them.  load() parses the "canvasProfiles"/"outputProfiles" arrays
    // separately and hands them to WorkspaceEditor::installLoaded(), which enforces the invariants
    // (unique ids, no persisted presets) a loaded file is subject to.  Anyone calling
    // j.get<Workspace>() directly therefore gets a workspace with empty palettes by design.
    // activeCanvasProfileName / activeOutputProfileName removed in schema v2 — silently ignored.
    if (j.contains("projectItems"))    j.at("projectItems").get_to(v.projectItems);
    if (j.contains("outputDirectory")) j.at("outputDirectory").get_to(v.outputDirectory);
    if (j.contains("stripDirty"))      j.at("stripDirty").get_to(v.stripDirty);
}

} // namespace Platemaker::Models
