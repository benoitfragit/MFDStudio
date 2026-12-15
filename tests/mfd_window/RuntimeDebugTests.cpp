/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
/**
 * @file
 * @brief GoogleTest coverage for the integrated `mfd_window` runtime debug mode.
 */

#include <gtest/gtest.h>

#include <cstdint>
#include <optional>
#include <ostream>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "mfd/control/CommandTypes.h"
#include "mfd/model/PageDefinition.h"
#include "mfd/model/PageName.h"
#include "mfd/runtime/SceneRegistry.h"

#include "mfd/window/debug/RuntimeDebugInspectorFrameState.hpp"
#include "mfd/window/debug/RuntimeDebugOverlay.hpp"
#include "mfd/window/debug/RuntimeDebugPreview.hpp"
#include "mfd/window/debug/RuntimeDebugState.hpp"
#include "internal/RuntimeDebugOverlayInternalAccess.hpp"

namespace
{
mfd::Primitive MakeLinePrimitive(std::string id)
{
    mfd::Primitive primitive;
    primitive.id = std::move(id);
    primitive.type = mfd::PrimitiveType::Line;
    primitive.geometry = mfd::LineGeometry {};
    return primitive;
}

mfd::ReticleGroup MakeReticle(std::string id, const mfd::Vec2 position = {})
{
    mfd::ReticleGroup reticle;
    reticle.id = std::move(id);
    reticle.transform.position = position;
    reticle.primitives.push_back(MakeLinePrimitive("line"));
    return reticle;
}

mfd::ReticleGroup MakeTimeReticle(std::string id)
{
    mfd::ReticleGroup reticle;
    reticle.id = std::move(id);

    mfd::Primitive primitive;
    primitive.id = "clock";
    primitive.type = mfd::PrimitiveType::Time;
    primitive.geometry = mfd::TimeGeometry {};
    reticle.primitives.push_back(std::move(primitive));
    return reticle;
}

mfd::ReticleGroup MakeTextReticle(std::string id, const mfd::TextDecoration decoration = {})
{
    mfd::ReticleGroup reticle;
    reticle.id = std::move(id);

    mfd::TextGeometry geometry;
    geometry.text = "LOCK";
    geometry.decoration = decoration;

    mfd::Primitive primitive;
    primitive.id = "caption";
    primitive.type = mfd::PrimitiveType::Text;
    primitive.geometry = std::move(geometry);
    reticle.primitives.push_back(std::move(primitive));
    return reticle;
}

mfd::PageBlinkDefinition MakeBlinkType(std::string name, const std::uint32_t durationMs)
{
    mfd::PageBlinkDefinition blinkType;
    blinkType.name = std::move(name);
    blinkType.normalizedName = mfd::NormalizePageName(blinkType.name);
    blinkType.durationMs = durationMs;
    return blinkType;
}

mfd::PageStrobeDefinition MakeStrobe(std::string name, std::string reticleId, const mfd::Vec2 position = {})
{
    mfd::PageStrobeDefinition strobe;
    strobe.name = std::move(name);
    strobe.normalizedName = mfd::NormalizePageName(strobe.name);
    strobe.reticle = MakeReticle(std::move(reticleId), position);
    strobe.capture.shape = mfd::StrobeCaptureShape::Circle;
    strobe.capture.radius = 0.12f;
    return strobe;
}

mfd::PageDefinition MakePage(std::string name, const bool defaultPage, std::vector<mfd::ReticleGroup> staticReticles)
{
    mfd::PageDefinition page;
    page.name = std::move(name);
    page.normalizedName = mfd::NormalizePageName(page.name);
    page.title = page.name;
    page.defaultPage = defaultPage;
    page.staticReticles = std::move(staticReticles);
    return page;
}

mfd::MfdDocument MakeRuntimeDebugDocument()
{
    mfd::MfdDocument document;
    document.pages.push_back(
        MakePage(
            "Radar",
            true,
            {MakeReticle("Ownship", mfd::Vec2 {-0.15f, 0.05f}),
             MakeReticle("Target", mfd::Vec2 {0.20f, -0.10f})}));
    document.pages.push_back(
        MakePage(
            "Nav",
            false,
            {MakeReticle("Route", mfd::Vec2 {0.0f, 0.0f})}));
    return document;
}

mfd::MfdDocument MakeRuntimeDebugDocumentWithStrobes()
{
    mfd::MfdDocument document = MakeRuntimeDebugDocument();
    for (mfd::PageDefinition& page : document.pages)
    {
        if (page.name != "Radar")
        {
            continue;
        }

        page.strobes.push_back(MakeStrobe("Default", "DefaultStrobe"));
        page.strobes.push_back(MakeStrobe("Strobe1", "AlternativeStrobe", mfd::Vec2 {0.42f, -0.18f}));
        page.activeStrobeName = "Default";
        page.normalizedActiveStrobeName = mfd::NormalizePageName(page.activeStrobeName);
        break;
    }

    return document;
}

mfd::GeneratedTransportMap MakeRuntimeDebugTransportMapWithStrobes()
{
    mfd::GeneratedTransportMap map;
    map.mappingHash = "runtime_debug_map";
    map.pages.push_back({11U, "Radar", mfd::NormalizePageName("Radar"), true, true});
    map.pages.push_back({12U, "Nav", mfd::NormalizePageName("Nav"), false, false});
    map.strobes.push_back({101U, 11U, "Default", mfd::NormalizePageName("Default"), "DefaultStrobe", true});
    map.strobes.push_back({102U, 11U, "Strobe1", mfd::NormalizePageName("Strobe1"), "AlternativeStrobe", false});
    return map;
}

mfd::SceneRegistry MakeScene()
{
    mfd::SceneRegistry scene;
    scene.LoadDocument(MakeRuntimeDebugDocument());
    scene.SetActivePage("Radar");
    return scene;
}

mfd::SceneRegistry MakeMultiStrobeScene()
{
    mfd::SceneRegistry scene;
    scene.LoadDocument(MakeRuntimeDebugDocumentWithStrobes());
    scene.SetActivePage("Radar");
    return scene;
}

mfd::SceneRegistry MakeMultiStrobeSceneWithTransportMap()
{
    mfd::SceneRegistry scene;
    scene.LoadDocument(MakeRuntimeDebugDocumentWithStrobes(), MakeRuntimeDebugTransportMapWithStrobes());
    scene.SetActivePage("Radar");
    return scene;
}

mfd::UdpRuntimeBridgeMetrics MakeTransportMetrics()
{
    mfd::UdpRuntimeBridgeMetrics metrics;
    metrics.receivedPackets = 12U;
    metrics.decodedBatches = 9U;
    metrics.droppedBatches = 2U;
    metrics.appliedCommands = 21U;
    metrics.coalescedCommands = 5U;
    metrics.feedbackSent = 7U;
    metrics.feedbackDropped = 1U;
    metrics.inboundQueueDepth = 3U;
    metrics.outboundQueueDepth = 4U;
    return metrics;
}

void AddBlinkCatalogToPage(mfd::MfdDocument& document,
                           const std::string_view pageName,
                           std::vector<mfd::PageBlinkDefinition> blinkTypes,
                           const std::string_view defaultBlinkTypeName)
{
    for (mfd::PageDefinition& page : document.pages)
    {
        if (page.name != pageName)
        {
            continue;
        }

        page.blinkTypes = std::move(blinkTypes);
        page.defaultBlinkTypeName = std::string(defaultBlinkTypeName);
        page.normalizedDefaultBlinkTypeName = mfd::NormalizePageName(defaultBlinkTypeName);
        return;
    }
}

void AssignReticleBlink(mfd::MfdDocument& document,
                        const std::string_view pageName,
                        const std::string_view reticleId,
                        const std::string_view blinkTypeName)
{
    for (mfd::PageDefinition& page : document.pages)
    {
        if (page.name != pageName)
        {
            continue;
        }

        const mfd::PageBlinkDefinition* blinkType = mfd::FindPageBlinkDefinition(page, blinkTypeName);
        if (blinkType == nullptr)
        {
            return;
        }

        for (mfd::ReticleGroup& reticle : page.staticReticles)
        {
            if (reticle.id != reticleId)
            {
                continue;
            }

            reticle.blink.enabled = true;
            reticle.blink.typeName = blinkType->name;
            reticle.blink.normalizedTypeName = blinkType->normalizedName;
            reticle.blink.durationMs = blinkType->durationMs;
            return;
        }

        return;
    }
}

mfd::SceneRegistry MakeSceneWithBlinkTypes()
{
    mfd::MfdDocument document = MakeRuntimeDebugDocument();
    AddBlinkCatalogToPage(
        document,
        "Nav",
        {MakeBlinkType("flash", 250U), MakeBlinkType("slow", 1000U)},
        "flash");

    mfd::SceneRegistry scene;
    scene.LoadDocument(document);
    scene.SetActivePage("Radar");
    return scene;
}

mfd::SceneRegistry MakeSceneWithAuthoredBlinkReticle()
{
    mfd::MfdDocument document = MakeRuntimeDebugDocument();
    AddBlinkCatalogToPage(
        document,
        "Nav",
        {MakeBlinkType("flash", 250U), MakeBlinkType("slow", 1000U)},
        "flash");
    AssignReticleBlink(document, "Nav", "Route", "slow");

    mfd::SceneRegistry scene;
    scene.LoadDocument(document);
    scene.SetActivePage("Radar");
    return scene;
}

const mfd::ReticleGroup* FindReticle(const mfd::SceneRegistry& scene,
                                     const std::string_view pageName,
                                     const std::string_view reticleId)
{
    for (const mfd::ReticleGroup* reticle : scene.CollectPageReticlePointers(pageName))
    {
        if (reticle != nullptr && reticle->id == reticleId)
        {
            return reticle;
        }
    }

    return nullptr;
}

const mfd::TimeGeometry* FindTimeGeometry(const mfd::ReticleGroup& reticle, const std::string_view primitiveId)
{
    const mfd::Primitive* primitive = mfd::FindPrimitive(reticle, primitiveId);
    if (primitive == nullptr)
    {
        return nullptr;
    }

    return std::get_if<mfd::TimeGeometry>(&primitive->geometry);
}

/** @brief Document whose Radar page also holds the text reticle "Label" with primitive "caption". */
mfd::MfdDocument MakeDocumentWithTextReticle(const mfd::TextDecoration authoredDecoration)
{
    mfd::MfdDocument document = MakeRuntimeDebugDocument();
    for (mfd::PageDefinition& page : document.pages)
    {
        if (page.name == "Radar")
        {
            page.staticReticles.push_back(MakeTextReticle("Label", authoredDecoration));
            break;
        }
    }

    return document;
}

/** @brief Live scene whose Radar page also holds the text reticle "Label" with primitive "caption". */
mfd::SceneRegistry MakeSceneWithTextReticle(const mfd::TextDecoration authoredDecoration)
{
    mfd::SceneRegistry scene;
    scene.LoadDocument(MakeDocumentWithTextReticle(authoredDecoration));
    scene.SetActivePage("Radar");
    return scene;
}

/**
 * @brief Same scene with a transport map: page Radar is 11, reticle "Label" 21 and its "caption" 31.
 * @note Commands received over UDP designate their target by these generated ids only.
 */
mfd::SceneRegistry MakeSceneWithTextReticleAndGeneratedIds()
{
    mfd::GeneratedTransportMap map;
    map.mappingHash = "runtime_debug_map";
    map.pages.push_back({11U, "Radar", mfd::NormalizePageName("Radar"), false, true});
    map.pages.push_back({12U, "Nav", mfd::NormalizePageName("Nav"), false, false});
    map.reticles.push_back({21U, 11U, "Label", mfd::NormalizePageName("Label"), "static"});
    map.primitives.push_back({31U,
                              mfd::TransportPrimitiveOwnerKind::Reticle,
                              21U,
                              "caption",
                              mfd::NormalizePageName("caption"),
                              "text",
                              true});

    mfd::SceneRegistry scene;
    scene.LoadDocument(MakeDocumentWithTextReticle(mfd::TextDecoration {}), std::move(map));
    scene.SetActivePage("Radar");
    return scene;
}

/** @brief Client update of "Label" as the UDP transport delivers it: generated ids, no name. */
mfd::CommandBatch MakeLabelUpdateByGeneratedIds()
{
    mfd::PrimitivePatch captionPatch;
    captionPatch.text = std::string {"LIVE"};
    captionPatch.textDecoration.boxed = true;

    mfd::UpdateReticleCommand update;
    update.target.pageId = 11U;
    update.target.reticleId = 21U;
    update.patch.color = mfd::ColorRgba {1, 2, 3, 255};
    update.patch.thickness = 0.01f;
    update.patch.primitivePatchesById.emplace(31U, captionPatch);

    mfd::CommandBatch batch;
    batch.mappingHash = "runtime_debug_map";
    batch.commands.push_back(std::move(update));
    return batch;
}

/** @brief Returns the decorations of "caption" in reticle "Label", or nothing when it is missing. */
std::optional<mfd::TextDecoration> FindLabelDecoration(const mfd::SceneRegistry& scene)
{
    const mfd::ReticleGroup* label = FindReticle(scene, "Radar", "Label");
    const mfd::Primitive* caption = label == nullptr ? nullptr : mfd::FindPrimitive(*label, "caption");
    const mfd::TextGeometry* text = caption == nullptr ? nullptr : std::get_if<mfd::TextGeometry>(&caption->geometry);
    return text == nullptr ? std::nullopt : std::optional<mfd::TextDecoration> {text->decoration};
}

/** @brief Returns the text geometry of "caption" in reticle "Label", or null when it is missing. */
const mfd::TextGeometry* FindLabelText(const mfd::SceneRegistry& scene)
{
    const mfd::ReticleGroup* label = FindReticle(scene, "Radar", "Label");
    const mfd::Primitive* caption = label == nullptr ? nullptr : mfd::FindPrimitive(*label, "caption");
    return caption == nullptr ? nullptr : std::get_if<mfd::TextGeometry>(&caption->geometry);
}

/** @brief Applies one client patch to "caption" of the live reticle "Label". */
bool PatchLiveCaption(mfd::SceneRegistry& liveScene, const mfd::PrimitivePatch& captionPatch)
{
    mfd::ReticlePatch patch;
    patch.primitivePatches.emplace("caption", captionPatch);
    return liveScene.ApplyReticlePatch("Radar", "Label", patch);
}

/**
 * @brief Freezes one static Radar reticle: the draft is a copy of what the preview shows now.
 * @return The bypass, or null (with a test failure) when the preview does not hold the reticle.
 */
mfd::window::debug::ReticleBypassState* BypassRadarReticle(mfd::window::debug::RuntimeDebugState& state,
                                                           const mfd::window::debug::RuntimeDebugPreview& preview,
                                                           const std::string& reticleId)
{
    const mfd::ReticleGroup* shown = FindReticle(preview.Scene(), "Radar", reticleId);
    if (shown == nullptr)
    {
        ADD_FAILURE() << "the preview has no reticle " << reticleId;
        return nullptr;
    }

    return &state.EnsureReticleBypass(
        mfd::window::debug::ReticleKey {"Radar", reticleId, mfd::window::debug::ReticleKind::Static}, *shown);
}

/** @brief Text geometry of "caption" in the draft of a bypass of "Label", or null when it is missing. */
mfd::TextGeometry* DraftCaption(mfd::window::debug::ReticleBypassState* bypass)
{
    mfd::Primitive* caption = bypass == nullptr ? nullptr : mfd::FindPrimitive(bypass->draft, "caption");
    return caption == nullptr ? nullptr : std::get_if<mfd::TextGeometry>(&caption->geometry);
}

mfd::Primitive MakeKitPrimitive(std::string id, const mfd::PrimitiveType type, mfd::PrimitiveGeometry geometry)
{
    mfd::Primitive primitive;
    primitive.id = std::move(id);
    primitive.type = type;
    primitive.geometry = std::move(geometry);
    return primitive;
}

/** @brief Reticle "Kit": one primitive of every kind whose geometry the debug preview replays. */
mfd::ReticleGroup MakeKitReticle()
{
    mfd::ReticleGroup reticle;
    reticle.id = "Kit";
    reticle.primitives.push_back(MakeKitPrimitive("text", mfd::PrimitiveType::Text, mfd::TextGeometry {"LOCK"}));
    reticle.primitives.push_back(MakeKitPrimitive("time", mfd::PrimitiveType::Time, mfd::TimeGeometry {}));
    reticle.primitives.push_back(MakeKitPrimitive("line", mfd::PrimitiveType::Line, mfd::LineGeometry {}));
    reticle.primitives.push_back(MakeKitPrimitive("circle", mfd::PrimitiveType::Circle, mfd::CircleGeometry {}));
    reticle.primitives.push_back(MakeKitPrimitive("ring", mfd::PrimitiveType::Ring, mfd::RingGeometry {}));
    reticle.primitives.push_back(
        MakeKitPrimitive("rectangle", mfd::PrimitiveType::Rectangle, mfd::RectangleGeometry {}));
    reticle.primitives.push_back(MakeKitPrimitive("ellipse", mfd::PrimitiveType::Ellipse, mfd::EllipseGeometry {}));
    reticle.primitives.push_back(MakeKitPrimitive("square", mfd::PrimitiveType::Square, mfd::SquareGeometry {}));
    reticle.primitives.push_back(MakeKitPrimitive("diamond", mfd::PrimitiveType::Diamond, mfd::DiamondGeometry {}));
    return reticle;
}

/** @brief Live scene whose Radar page also holds the reticle "Kit". */
mfd::SceneRegistry MakeSceneWithKitReticle()
{
    mfd::MfdDocument document = MakeRuntimeDebugDocument();
    for (mfd::PageDefinition& page : document.pages)
    {
        if (page.name == "Radar")
        {
            page.staticReticles.push_back(MakeKitReticle());
            break;
        }
    }

    mfd::SceneRegistry scene;
    scene.LoadDocument(document);
    scene.SetActivePage("Radar");
    return scene;
}

/** @brief Fields a client can change on any primitive, all different from the authored defaults. */
mfd::PrimitivePatch MakeClientStylePatch()
{
    mfd::PrimitivePatch patch;
    patch.visible = false;
    patch.position = mfd::Vec2 {0.11f, -0.07f};
    patch.rotationDegrees = 30.0f;
    patch.scale = mfd::Vec2 {2.0f, 0.5f};
    patch.color = mfd::ColorRgba {200, 10, 20, 255};
    patch.fillColor = mfd::ColorRgba {9, 8, 7, 200};
    patch.filled = true;
    patch.thickness = 0.02f;
    patch.lineStyle = mfd::LineStyle::Dashed;
    return patch;
}

/** @brief One client update of "Kit" that changes every reticle and primitive field the preview replays. */
mfd::ReticlePatch MakeClientPatchOfEveryReplayedKitField()
{
    mfd::ReticlePatch patch;
    patch.visible = false;
    patch.position = mfd::Vec2 {0.3f, 0.2f};
    patch.rotationDegrees = 45.0f;
    patch.scale = mfd::Vec2 {0.25f, 0.5f};
    patch.color = mfd::ColorRgba {1, 2, 3, 255};
    patch.thickness = 0.01f;

    mfd::PrimitivePatch text = MakeClientStylePatch();
    text.text = std::string {"LIVE"};
    text.letterSpacing = 0.03f;
    text.textDecoration.boxed = true;
    text.textDecoration.crossed = true;
    text.textDecoration.underlined = true;
    text.textDecoration.struckThrough = true;
    patch.primitivePatches.emplace("text", text);

    mfd::PrimitivePatch time = MakeClientStylePatch();
    time.letterSpacing = 0.04f;
    time.timeValue = mfd::TimeValue {2026, 6, 5, 14, 3, 9};
    time.timeUtc = true;
    time.timeFields = mfd::TimeFieldVisibility {true, true, true, true, true, false};
    patch.primitivePatches.emplace("time", time);

    mfd::PrimitivePatch line = MakeClientStylePatch();
    line.lineStart = mfd::Vec2 {-0.2f, 0.1f};
    line.lineEnd = mfd::Vec2 {0.2f, -0.1f};
    patch.primitivePatches.emplace("line", line);

    mfd::PrimitivePatch circle = MakeClientStylePatch();
    circle.radius = 0.09f;
    patch.primitivePatches.emplace("circle", circle);

    mfd::PrimitivePatch ring = MakeClientStylePatch();
    ring.innerRadius = 0.05f;
    ring.outerRadius = 0.08f;
    patch.primitivePatches.emplace("ring", ring);

    mfd::PrimitivePatch box = MakeClientStylePatch();
    box.width = 0.12f;
    box.height = 0.06f;
    patch.primitivePatches.emplace("rectangle", box);
    patch.primitivePatches.emplace("ellipse", box);
    patch.primitivePatches.emplace("diamond", box);

    mfd::PrimitivePatch square = MakeClientStylePatch();
    square.width = 0.12f;
    square.height = 0.12f;
    patch.primitivePatches.emplace("square", square);
    return patch;
}

void DescribeVector(std::ostream& out, const char* name, const mfd::Vec2 value)
{
    out << ' ' << name << '=' << value.x << ',' << value.y;
}

void DescribeColor(std::ostream& out, const char* name, const mfd::ColorRgba value)
{
    out << ' ' << name << '=' << static_cast<int>(value.r) << ',' << static_cast<int>(value.g) << ','
        << static_cast<int>(value.b) << ',' << static_cast<int>(value.a);
}

/** @brief Lists the geometry fields the debug preview replays for one primitive. */
void DescribeReplayedGeometry(std::ostream& out, const mfd::Primitive& primitive)
{
    if (const auto* text = std::get_if<mfd::TextGeometry>(&primitive.geometry))
    {
        out << " text=" << text->text << " spacing=" << text->letterSpacing << " boxed=" << text->decoration.boxed
            << " crossed=" << text->decoration.crossed << " underlined=" << text->decoration.underlined
            << " struckThrough=" << text->decoration.struckThrough;
    }
    else if (const auto* time = std::get_if<mfd::TimeGeometry>(&primitive.geometry))
    {
        out << " spacing=" << time->letterSpacing << " value=";
        if (time->runtimeValueOverride.has_value())
        {
            out << time->runtimeValueOverride->year << '-' << time->runtimeValueOverride->month << '-'
                << time->runtimeValueOverride->day << 'T' << time->runtimeValueOverride->hour << ':'
                << time->runtimeValueOverride->minute << ':' << time->runtimeValueOverride->second;
        }
        out << " utc=";
        if (time->runtimeUtc.has_value())
        {
            out << *time->runtimeUtc;
        }
        out << " fields=";
        if (time->runtimeFields.has_value())
        {
            out << time->runtimeFields->year << time->runtimeFields->month << time->runtimeFields->day
                << time->runtimeFields->hour << time->runtimeFields->minute << time->runtimeFields->second;
        }
    }
    else if (const auto* line = std::get_if<mfd::LineGeometry>(&primitive.geometry))
    {
        DescribeVector(out, "start", line->start);
        DescribeVector(out, "end", line->end);
    }
    else if (const auto* circle = std::get_if<mfd::CircleGeometry>(&primitive.geometry))
    {
        out << " radius=" << circle->radius;
    }
    else if (const auto* ring = std::get_if<mfd::RingGeometry>(&primitive.geometry))
    {
        out << " inner=" << ring->innerRadius << " outer=" << ring->outerRadius;
    }
    else if (const auto* rectangle = std::get_if<mfd::RectangleGeometry>(&primitive.geometry))
    {
        out << " size=" << rectangle->width << 'x' << rectangle->height;
    }
    else if (const auto* ellipse = std::get_if<mfd::EllipseGeometry>(&primitive.geometry))
    {
        out << " size=" << ellipse->width << 'x' << ellipse->height;
    }
    else if (const auto* square = std::get_if<mfd::SquareGeometry>(&primitive.geometry))
    {
        out << " size=" << square->width << 'x' << square->height;
    }
    else if (const auto* diamond = std::get_if<mfd::DiamondGeometry>(&primitive.geometry))
    {
        out << " size=" << diamond->width << 'x' << diamond->height;
    }
}

/**
 * @brief One line for the reticle and one per primitive, listing every field the debug preview replays.
 * @note Two reticles with the same description are shown the same by the preview; a difference names
 * the field in the test failure.
 */
std::string DescribeReplayedState(const mfd::ReticleGroup& reticle)
{
    std::ostringstream out;
    out << std::boolalpha << "reticle " << reticle.id << " visible=" << reticle.visible;
    DescribeVector(out, "position", reticle.transform.position);
    out << " rotation=" << reticle.transform.rotationDegrees;
    DescribeVector(out, "scale", reticle.transform.scale);
    out << " blink=" << reticle.blink.enabled << '/'
        << reticle.blink.typeName << " color=";
    if (reticle.overrides.color.has_value())
    {
        DescribeColor(out, "override", *reticle.overrides.color);
    }
    out << " thickness=";
    if (reticle.overrides.thickness.has_value())
    {
        out << *reticle.overrides.thickness;
    }
    out << '\n';

    for (const mfd::Primitive& primitive : reticle.primitives)
    {
        out << "  " << primitive.id << " visible=" << primitive.style.visible;
        DescribeVector(out, "position", primitive.transform.position);
        out << " rotation=" << primitive.transform.rotationDegrees;
        DescribeVector(out, "scale", primitive.transform.scale);
        DescribeColor(out, "color", primitive.style.color);
        DescribeColor(out, "fill", primitive.style.fillColor);
        out << " filled=" << primitive.style.filled << " thickness=" << primitive.style.thickness
            << " lineStyle=" << static_cast<int>(primitive.style.lineStyle);
        DescribeReplayedGeometry(out, primitive);
        out << '\n';
    }
    return out.str();
}

/** @brief Replayed state of every reticle of the Radar and Nav pages, in scene order. */
std::string DescribeReplayedState(const mfd::SceneRegistry& scene)
{
    std::string description;
    for (const char* pageName : {"Radar", "Nav"})
    {
        for (const mfd::ReticleGroup* reticle : scene.CollectPageReticlePointers(pageName))
        {
            if (reticle != nullptr)
            {
                description += DescribeReplayedState(*reticle);
            }
        }
    }
    return description;
}

/** @brief One decoration flag, the matching patch field and the authored value of the flag. */
struct DecorationFlagCase
{
    const char* name;
    bool mfd::TextDecoration::* flag;
    std::optional<bool> mfd::TextDecorationPatch::* patchField;
    bool authored;
};

/** @brief Prints a case by its flag name: the member pointers have no readable value. */
void PrintTo(const DecorationFlagCase& flagCase, std::ostream* out)
{
    *out << flagCase.name << (flagCase.authored ? " authored on" : " authored off");
}

std::string DecorationFlagCaseName(const testing::TestParamInfo<DecorationFlagCase>& info)
{
    return std::string(info.param.name) + (info.param.authored ? "AuthoredOn" : "AuthoredOff");
}

/** @brief Runs one test per decoration flag and per authored value of that flag. */
class BypassedDecorationFlagTests : public testing::TestWithParam<DecorationFlagCase>
{
};
} // namespace

/**
 * @brief Confirms the inspector frame starts with one valid snapshot.
 */
TEST(RuntimeDebugInspectorFrameStateTests, StartsWithValidSnapshot)
{
    mfd::window::debug::RuntimeDebugInspectorFrameState frameState;

    EXPECT_TRUE(frameState.SnapshotValid());
    EXPECT_EQ(
        mfd::window::debug::RuntimeDebugInspectorFrameState::RefreshNotice(),
        "The inspector state changed and will be refreshed on the next frame.");
}

/**
 * @brief Confirms one local preview rebuild invalidates the remaining widgets for the current frame.
 */
TEST(RuntimeDebugInspectorFrameStateTests, InvalidatesSnapshotAfterPreviewMutation)
{
    mfd::window::debug::RuntimeDebugInspectorFrameState frameState;

    frameState.InvalidateSnapshot();

    EXPECT_FALSE(frameState.SnapshotValid());
}

/**
 * @brief Ensures deactivation clears only interactive debug overrides.
 */
TEST(RuntimeDebugStateTests, DeactivateClearsInteractiveOverridesButKeepsObservedState)
{
    using namespace mfd::window::debug;

    RuntimeDebugState state;
    const ReticleKey key {"Radar", "Ownship", ReticleKind::Static};

    state.Activate();
    state.EnablePageBypass("Nav");
    state.EnableStrobeBypass("Radar", "Strobe1");
    state.SelectReticle(key);
    state.EnsureReticleBypass(key, MakeReticle("Ownship"));
    state.SetDynamicTemplateVisibility("Radar", "tracks", false);
    state.UpdateTransportState(true, true, false, false, MakeTransportMetrics(), "ready", "feedback disabled");
    state.NoteCommandTraffic(1U, 3U);
    state.SetTestPanelStatus("mutated");

    state.Deactivate();

    EXPECT_FALSE(state.Active());
    EXPECT_FALSE(state.PageBypassed());
    EXPECT_TRUE(state.ForcedActivePage().empty());
    EXPECT_FALSE(state.StrobeBypassed("Radar"));
    EXPECT_EQ(state.ForcedActiveStrobe("Radar"), nullptr);
    EXPECT_FALSE(state.SelectedReticle().has_value());
    EXPECT_TRUE(state.BypassedReticles().empty());
    EXPECT_TRUE(state.TestPanelStatus().empty());
    ASSERT_TRUE(state.DynamicTemplateVisibility("Radar", "tracks").has_value());
    EXPECT_FALSE(*state.DynamicTemplateVisibility("Radar", "tracks"));
    EXPECT_TRUE(state.Transport().commandConfigured);
    EXPECT_TRUE(state.Transport().observedCommandTraffic);
    EXPECT_EQ(state.Transport().metrics.appliedCommands, 21U);
}

/**
 * @brief Confirms preview ownership is required only when one local bypass is active.
 */
TEST(RuntimeDebugStateTests, HasInteractiveOverridesTracksPageAndReticleBypasses)
{
    using namespace mfd::window::debug;

    RuntimeDebugState state;
    EXPECT_FALSE(state.HasInteractiveOverrides());

    state.EnablePageBypass("Radar");
    EXPECT_TRUE(state.HasInteractiveOverrides());

    state.DisablePageBypass();
    EXPECT_FALSE(state.HasInteractiveOverrides());

    state.EnableStrobeBypass("Radar", "Strobe1");
    EXPECT_TRUE(state.HasInteractiveOverrides());

    state.DisableStrobeBypass("Radar");
    EXPECT_FALSE(state.HasInteractiveOverrides());

    const ReticleKey key {"Radar", "Ownship", ReticleKind::Static};
    state.EnsureReticleBypass(key, MakeReticle("Ownship"));
    EXPECT_TRUE(state.HasInteractiveOverrides());

    state.ReleaseReticleBypass(key);
    EXPECT_FALSE(state.HasInteractiveOverrides());
}

/**
 * @brief Confirms observed runtime telemetry can be reset independently from interactive state.
 */
TEST(RuntimeDebugStateTests, ResetObservedRuntimeStateClearsTransportAndTemplateVisibility)
{
    using namespace mfd::window::debug;

    RuntimeDebugState state;
    state.SetDynamicTemplateVisibility("Radar", "tracks", true);
    state.UpdateTransportState(true, true, true, true, MakeTransportMetrics(), "commands ready", "feedback ready");
    state.NoteCommandTraffic(2U, 5U);

    state.ResetObservedRuntimeState();

    EXPECT_FALSE(state.DynamicTemplateVisibility("Radar", "tracks").has_value());
    EXPECT_FALSE(state.Transport().commandConfigured);
    EXPECT_FALSE(state.Transport().feedbackConfigured);
    EXPECT_FALSE(state.Transport().observedCommandTraffic);
    EXPECT_EQ(state.Transport().metrics.receivedPackets, 0U);
    EXPECT_EQ(state.Transport().metrics.inboundQueueDepth, 0U);
    EXPECT_LT(state.SecondsSinceLastCommandTraffic(), 0.0);
}

/**
 * @brief Confirms the overlay state stores the UDP runtime metrics snapshot verbatim.
 */
TEST(RuntimeDebugStateTests, UpdateTransportStateStoresUdpMetricsSnapshot)
{
    using namespace mfd::window::debug;

    RuntimeDebugState state;
    const mfd::UdpRuntimeBridgeMetrics metrics = MakeTransportMetrics();

    state.UpdateTransportState(true, false, true, false, metrics, "command warning", "feedback warning");

    EXPECT_TRUE(state.Transport().commandConfigured);
    EXPECT_FALSE(state.Transport().commandReady);
    EXPECT_TRUE(state.Transport().feedbackConfigured);
    EXPECT_FALSE(state.Transport().feedbackReady);
    EXPECT_EQ(state.Transport().metrics.receivedPackets, 12U);
    EXPECT_EQ(state.Transport().metrics.decodedBatches, 9U);
    EXPECT_EQ(state.Transport().metrics.droppedBatches, 2U);
    EXPECT_EQ(state.Transport().metrics.appliedCommands, 21U);
    EXPECT_EQ(state.Transport().metrics.coalescedCommands, 5U);
    EXPECT_EQ(state.Transport().metrics.feedbackSent, 7U);
    EXPECT_EQ(state.Transport().metrics.feedbackDropped, 1U);
    EXPECT_EQ(state.Transport().metrics.inboundQueueDepth, 3U);
    EXPECT_EQ(state.Transport().metrics.outboundQueueDepth, 4U);
    EXPECT_EQ(state.Transport().commandStatus, "command warning");
    EXPECT_EQ(state.Transport().feedbackStatus, "feedback warning");
}

/**
 * @brief Confirms an inactive overlay returns before storing any transport or batch telemetry.
 */
TEST(RuntimeDebugOverlayTests, SynchronizeDoesNothingWhenOverlayIsInactive)
{
    mfd::window::debug::RuntimeDebugOverlay overlay;
    mfd::SceneRegistry liveScene = MakeScene();

    mfd::UpdateReticleCommand update;
    update.target.page = "Radar";
    update.target.reticle = "Ownship";
    update.patch.position = mfd::Vec2 {0.25f, -0.10f};

    mfd::CommandBatch batch;
    batch.sequence = 1U;
    batch.commands.push_back(std::move(update));

    overlay.Synchronize(liveScene, nullptr, "command status", "feedback status", {batch});

    const mfd::window::debug::RuntimeDebugState& state =
        mfd::window::debug::internal::RuntimeDebugOverlayInternalAccess::State(overlay);
    EXPECT_FALSE(state.Active());
    EXPECT_FALSE(state.Transport().commandConfigured);
    EXPECT_FALSE(state.Transport().feedbackConfigured);
    EXPECT_FALSE(state.Transport().observedCommandTraffic);
    EXPECT_EQ(state.Transport().observedBatchCount, 0U);
    EXPECT_EQ(state.Transport().observedCommandCount, 0U);
    EXPECT_TRUE(state.Transport().commandStatus.empty());
    EXPECT_TRUE(state.Transport().feedbackStatus.empty());
    EXPECT_LT(state.SecondsSinceLastCommandTraffic(), 0.0);
}

/**
 * @brief Confirms an active overlay still records the telemetry it needs from live batches.
 */
TEST(RuntimeDebugOverlayTests, SynchronizeRecordsTelemetryWhenOverlayIsActive)
{
    mfd::window::debug::RuntimeDebugOverlay overlay;
    mfd::SceneRegistry liveScene = MakeScene();

    mfd::UpdateReticleCommand update;
    update.target.page = "Radar";
    update.target.reticle = "Ownship";
    update.patch.position = mfd::Vec2 {0.25f, -0.10f};

    mfd::CommandBatch batch;
    batch.sequence = 1U;
    batch.commands.push_back(std::move(update));

    mfd::window::debug::RuntimeDebugState& state =
        mfd::window::debug::internal::RuntimeDebugOverlayInternalAccess::State(overlay);
    state.Activate();

    overlay.Synchronize(liveScene, nullptr, "command status", "feedback status", {batch});

    EXPECT_TRUE(state.Active());
    EXPECT_FALSE(state.Transport().commandConfigured);
    EXPECT_FALSE(state.Transport().feedbackConfigured);
    EXPECT_TRUE(state.Transport().observedCommandTraffic);
    EXPECT_EQ(state.Transport().observedBatchCount, 1U);
    EXPECT_EQ(state.Transport().observedCommandCount, 1U);
    EXPECT_EQ(state.Transport().commandStatus, "command status");
    EXPECT_EQ(state.Transport().feedbackStatus, "feedback status");
    EXPECT_GE(state.SecondsSinceLastCommandTraffic(), 0.0);
}

/**
 * @brief Verifies releasing one reticle bypass restores the last live UDP-driven state.
 */
TEST(RuntimeDebugPreviewTests, ReleasingBypassRestoresLastLiveReticleState)
{
    using namespace mfd::window::debug;

    mfd::SceneRegistry liveScene = MakeScene();
    mfd::ReticlePatch livePatch;
    livePatch.visible = false;
    livePatch.position = mfd::Vec2 {0.35f, -0.25f};
    ASSERT_TRUE(liveScene.ApplyReticlePatch("Radar", "Ownship", livePatch));

    RuntimeDebugState state;
    state.Activate();

    RuntimeDebugPreview preview;
    ASSERT_TRUE(preview.ResetFromLive(liveScene, state));

    const mfd::ReticleGroup* liveReticle = FindReticle(liveScene, "Radar", "Ownship");
    ASSERT_NE(liveReticle, nullptr);
    const mfd::ReticleGroup* previewReticle = FindReticle(preview.Scene(), "Radar", "Ownship");
    ASSERT_NE(previewReticle, nullptr);
    EXPECT_FALSE(previewReticle->visible);
    EXPECT_FLOAT_EQ(previewReticle->transform.position.x, liveReticle->transform.position.x);
    EXPECT_FLOAT_EQ(previewReticle->transform.position.y, liveReticle->transform.position.y);

    const ReticleKey key {"Radar", "Ownship", ReticleKind::Static};
    ReticleBypassState& bypass = state.EnsureReticleBypass(key, *previewReticle);
    bypass.draft.visible = true;
    bypass.draft.transform.position = mfd::Vec2 {-0.60f, 0.40f};
    ASSERT_TRUE(preview.ApplyStateOverrides(state));

    previewReticle = FindReticle(preview.Scene(), "Radar", "Ownship");
    ASSERT_NE(previewReticle, nullptr);
    EXPECT_TRUE(previewReticle->visible);
    EXPECT_FLOAT_EQ(previewReticle->transform.position.x, -0.60f);
    EXPECT_FLOAT_EQ(previewReticle->transform.position.y, 0.40f);

    state.ReleaseReticleBypass(key);
    ASSERT_TRUE(preview.ResetFromLive(liveScene, state));

    previewReticle = FindReticle(preview.Scene(), "Radar", "Ownship");
    ASSERT_NE(previewReticle, nullptr);
    EXPECT_FALSE(previewReticle->visible);
    EXPECT_FLOAT_EQ(previewReticle->transform.position.x, liveReticle->transform.position.x);
    EXPECT_FLOAT_EQ(previewReticle->transform.position.y, liveReticle->transform.position.y);
}

/**
 * @brief Verifies a local debug bypass can clear a live numeric time override.
 */
TEST(RuntimeDebugPreviewTests, ReticleBypassCanClearRuntimeTimeValue)
{
    using namespace mfd::window::debug;

    mfd::MfdDocument document = MakeRuntimeDebugDocument();
    for (mfd::PageDefinition& page : document.pages)
    {
        if (page.name == "Radar")
        {
            page.staticReticles.push_back(MakeTimeReticle("Clock"));
            break;
        }
    }

    mfd::SceneRegistry liveScene;
    liveScene.LoadDocument(document);
    liveScene.SetActivePage("Radar");

    mfd::PrimitivePatch liveTimePatch;
    liveTimePatch.timeValue = mfd::TimeValue {2026, 6, 5, 14, 3, 9};
    liveTimePatch.timeUtc = true;
    liveTimePatch.timeFields = mfd::TimeFieldVisibility {true, true, true, true, true, false};

    mfd::ReticlePatch livePatch;
    livePatch.primitivePatches.emplace("clock", liveTimePatch);
    ASSERT_TRUE(liveScene.ApplyReticlePatch("Radar", "Clock", livePatch));

    RuntimeDebugState state;
    state.Activate();

    RuntimeDebugPreview preview;
    ASSERT_TRUE(preview.ResetFromLive(liveScene, state));

    const mfd::ReticleGroup* previewClock = FindReticle(preview.Scene(), "Radar", "Clock");
    ASSERT_NE(previewClock, nullptr);
    const mfd::TimeGeometry* time = FindTimeGeometry(*previewClock, "clock");
    ASSERT_NE(time, nullptr);
    ASSERT_TRUE(time->runtimeValueOverride.has_value());

    const ReticleKey key {"Radar", "Clock", ReticleKind::Static};
    ReticleBypassState& bypass = state.EnsureReticleBypass(key, *previewClock);
    mfd::Primitive* draftPrimitive = mfd::FindPrimitive(bypass.draft, "clock");
    ASSERT_NE(draftPrimitive, nullptr);
    auto* draftTime = std::get_if<mfd::TimeGeometry>(&draftPrimitive->geometry);
    ASSERT_NE(draftTime, nullptr);
    draftTime->runtimeValueOverride.reset();
    draftTime->runtimeUtc = true;
    draftTime->runtimeFields = mfd::TimeFieldVisibility {true, true, true, true, true, false};

    ASSERT_TRUE(preview.ResetFromLive(liveScene, state));

    previewClock = FindReticle(preview.Scene(), "Radar", "Clock");
    ASSERT_NE(previewClock, nullptr);
    time = FindTimeGeometry(*previewClock, "clock");
    ASSERT_NE(time, nullptr);
    EXPECT_FALSE(time->runtimeValueOverride.has_value());
    ASSERT_TRUE(time->runtimeUtc.has_value());
    EXPECT_TRUE(*time->runtimeUtc);
    ASSERT_TRUE(time->runtimeFields.has_value());
    EXPECT_TRUE(time->runtimeFields->year);
    EXPECT_FALSE(time->runtimeFields->second);
}

/**
 * @brief Verifies a rebuilt preview shows a text decoration that is the only runtime change of its primitive.
 */
TEST(RuntimeDebugPreviewTests, ResetFromLiveMirrorsDecorationThatIsTheOnlyChangeOfATextPrimitive)
{
    mfd::SceneRegistry liveScene = MakeSceneWithTextReticle(mfd::TextDecoration {});
    mfd::PrimitivePatch boxOnly;
    boxOnly.textDecoration.boxed = true;
    mfd::ReticlePatch livePatch;
    livePatch.primitivePatches.emplace("caption", boxOnly);
    ASSERT_TRUE(liveScene.ApplyReticlePatch("Radar", "Label", livePatch));

    mfd::window::debug::RuntimeDebugState state;
    state.Activate();
    mfd::window::debug::RuntimeDebugPreview preview;
    ASSERT_TRUE(preview.ResetFromLive(liveScene, state));

    const std::optional<mfd::TextDecoration> previewDecoration = FindLabelDecoration(preview.Scene());
    ASSERT_TRUE(previewDecoration.has_value());
    EXPECT_TRUE(previewDecoration->boxed) << "the live box must not be dropped from the preview";
    EXPECT_FALSE(previewDecoration->crossed);
    EXPECT_FALSE(previewDecoration->underlined);
    EXPECT_FALSE(previewDecoration->struckThrough);
}

/**
 * @brief Verifies a rebuilt preview drops an authored text decoration that the runtime cleared.
 */
TEST(RuntimeDebugPreviewTests, ResetFromLiveMirrorsAuthoredDecorationClearedAtRuntime)
{
    mfd::TextDecoration authored;
    authored.boxed = true;
    authored.underlined = true;
    mfd::SceneRegistry liveScene = MakeSceneWithTextReticle(authored);
    mfd::PrimitivePatch clearBox;
    clearBox.textDecoration.boxed = false;
    mfd::ReticlePatch livePatch;
    livePatch.primitivePatches.emplace("caption", clearBox);
    ASSERT_TRUE(liveScene.ApplyReticlePatch("Radar", "Label", livePatch));

    mfd::window::debug::RuntimeDebugState state;
    state.Activate();
    mfd::window::debug::RuntimeDebugPreview preview;
    ASSERT_TRUE(preview.ResetFromLive(liveScene, state));

    const std::optional<mfd::TextDecoration> previewDecoration = FindLabelDecoration(preview.Scene());
    ASSERT_TRUE(previewDecoration.has_value());
    EXPECT_FALSE(previewDecoration->boxed) << "the authored box must not reappear in the preview";
    EXPECT_TRUE(previewDecoration->underlined) << "an authored flag the runtime left alone stays";
    EXPECT_FALSE(previewDecoration->crossed);
    EXPECT_FALSE(previewDecoration->struckThrough);
}

/**
 * @brief Verifies a local bypass draft applies a text decoration that is its only primitive change.
 */
TEST(RuntimeDebugPreviewTests, ReticleBypassDraftAppliesDecorationThatIsItsOnlyPrimitiveChange)
{
    mfd::SceneRegistry liveScene = MakeSceneWithTextReticle(mfd::TextDecoration {});
    mfd::window::debug::RuntimeDebugState state;
    state.Activate();
    mfd::window::debug::RuntimeDebugPreview preview;
    ASSERT_TRUE(preview.ResetFromLive(liveScene, state));

    const mfd::ReticleGroup* previewLabel = FindReticle(preview.Scene(), "Radar", "Label");
    ASSERT_NE(previewLabel, nullptr);
    const mfd::window::debug::ReticleKey key {"Radar", "Label", mfd::window::debug::ReticleKind::Static};
    mfd::window::debug::ReticleBypassState& bypass = state.EnsureReticleBypass(key, *previewLabel);
    mfd::Primitive* draftCaption = mfd::FindPrimitive(bypass.draft, "caption");
    ASSERT_NE(draftCaption, nullptr);
    auto* draftText = std::get_if<mfd::TextGeometry>(&draftCaption->geometry);
    ASSERT_NE(draftText, nullptr);
    draftText->decoration.struckThrough = true;
    ASSERT_TRUE(preview.ApplyStateOverrides(state));

    const std::optional<mfd::TextDecoration> previewDecoration = FindLabelDecoration(preview.Scene());
    ASSERT_TRUE(previewDecoration.has_value());
    EXPECT_TRUE(previewDecoration->struckThrough);
    EXPECT_FALSE(previewDecoration->boxed);
}

/**
 * @brief Ensures preview rebuild mirrors the live active strobe selection on the current page.
 */
TEST(RuntimeDebugPreviewTests, ResetFromLiveMirrorsCurrentActiveStrobe)
{
    using namespace mfd::window::debug;

    mfd::SceneRegistry liveScene = MakeMultiStrobeScene();
    ASSERT_TRUE(liveScene.SelectStrobe("Radar", "Strobe1"));
    ASSERT_TRUE(liveScene.SetStrobePosition("Radar", {0.26f, -0.14f}));

    RuntimeDebugState state;
    state.Activate();

    RuntimeDebugPreview preview;
    ASSERT_TRUE(preview.ResetFromLive(liveScene, state));

    const auto previewStrobe = preview.Scene().ActiveStrobeSummary();
    ASSERT_TRUE(previewStrobe.has_value());
    EXPECT_EQ(previewStrobe->strobeName, "Strobe1");
    EXPECT_EQ(previewStrobe->reticleId, "AlternativeStrobe");
    EXPECT_FLOAT_EQ(previewStrobe->position.x, 0.26f);
    EXPECT_FLOAT_EQ(previewStrobe->position.y, -0.14f);
}

/**
 * @brief Ensures live commands keep updating the preview except for locally bypassed reticles.
 */
TEST(RuntimeDebugPreviewTests, ApplyLiveBatchesKeepsBypassedReticlesLocal)
{
    using namespace mfd::window::debug;

    mfd::SceneRegistry liveScene = MakeScene();
    RuntimeDebugState state;
    state.Activate();

    RuntimeDebugPreview preview;
    ASSERT_TRUE(preview.ResetFromLive(liveScene, state));

    const mfd::ReticleGroup* previewOwnship = FindReticle(preview.Scene(), "Radar", "Ownship");
    ASSERT_NE(previewOwnship, nullptr);
    const ReticleKey bypassedKey {"Radar", "Ownship", ReticleKind::Static};
    ReticleBypassState& bypass = state.EnsureReticleBypass(bypassedKey, *previewOwnship);
    bypass.draft.transform.position = mfd::Vec2 {-0.50f, 0.33f};
    ASSERT_TRUE(preview.ApplyStateOverrides(state));

    mfd::UpdateReticleCommand bypassedUpdate;
    bypassedUpdate.target.page = "Radar";
    bypassedUpdate.target.reticle = "Ownship";
    bypassedUpdate.patch.position = mfd::Vec2 {0.75f, 0.75f};

    mfd::UpdateReticleCommand liveUpdate;
    liveUpdate.target.page = "Radar";
    liveUpdate.target.reticle = "Target";
    liveUpdate.patch.position = mfd::Vec2 {0.65f, -0.45f};

    mfd::CommandBatch batch;
    batch.sequence = 1U;
    batch.commands.push_back(bypassedUpdate);
    batch.commands.push_back(liveUpdate);

    ASSERT_TRUE(preview.ApplyLiveBatches({batch}, state));

    previewOwnship = FindReticle(preview.Scene(), "Radar", "Ownship");
    const mfd::ReticleGroup* previewTarget = FindReticle(preview.Scene(), "Radar", "Target");
    ASSERT_NE(previewOwnship, nullptr);
    ASSERT_NE(previewTarget, nullptr);
    EXPECT_FLOAT_EQ(previewOwnship->transform.position.x, -0.50f);
    EXPECT_FLOAT_EQ(previewOwnship->transform.position.y, 0.33f);
    EXPECT_FLOAT_EQ(previewTarget->transform.position.x, 0.65f);
    EXPECT_FLOAT_EQ(previewTarget->transform.position.y, -0.45f);
}

/**
 * @brief Ensures one local strobe-selection bypass owns the preview selection and ignores live strobe commands.
 */
TEST(RuntimeDebugPreviewTests, ApplyLiveBatchesKeepsBypassedStrobeSelectionLocal)
{
    using namespace mfd::window::debug;

    mfd::SceneRegistry liveScene = MakeMultiStrobeScene();
    RuntimeDebugState state;
    state.Activate();
    state.EnableStrobeBypass("Radar", "Strobe1");

    RuntimeDebugPreview preview;
    ASSERT_TRUE(preview.ResetFromLive(liveScene, state));

    const auto initialPreviewStrobe = preview.Scene().ActiveStrobeSummary();
    ASSERT_TRUE(initialPreviewStrobe.has_value());
    EXPECT_EQ(initialPreviewStrobe->strobeName, "Strobe1");
    EXPECT_EQ(initialPreviewStrobe->reticleId, "AlternativeStrobe");

    mfd::UpdateStrobeCommand liveUpdate;
    liveUpdate.page = "Radar";
    liveUpdate.strobe = "Default";
    liveUpdate.active = false;
    liveUpdate.position = mfd::Vec2 {0.63f, 0.44f};

    mfd::CommandBatch batch;
    batch.sequence = 1U;
    batch.commands.push_back(liveUpdate);

    ASSERT_TRUE(preview.ApplyLiveBatches({batch}, state));

    const auto previewStrobeAfterBatch = preview.Scene().ActiveStrobeSummary();
    ASSERT_TRUE(previewStrobeAfterBatch.has_value());
    EXPECT_EQ(previewStrobeAfterBatch->strobeName, "Strobe1");
    EXPECT_EQ(previewStrobeAfterBatch->reticleId, "AlternativeStrobe");
    EXPECT_FLOAT_EQ(previewStrobeAfterBatch->position.x, initialPreviewStrobe->position.x);
    EXPECT_FLOAT_EQ(previewStrobeAfterBatch->position.y, initialPreviewStrobe->position.y);
    EXPECT_EQ(previewStrobeAfterBatch->visible, initialPreviewStrobe->visible);
}

/**
 * @brief Ensures strobe-selection bypass also holds when live batches use generated transport ids only.
 */
TEST(RuntimeDebugPreviewTests, ApplyLiveBatchesKeepsBypassedStrobeSelectionLocalWithGeneratedIds)
{
    using namespace mfd::window::debug;

    mfd::SceneRegistry liveScene = MakeMultiStrobeSceneWithTransportMap();
    RuntimeDebugState state;
    state.Activate();
    state.EnableStrobeBypass("Radar", "Strobe1");

    RuntimeDebugPreview preview;
    ASSERT_TRUE(preview.ResetFromLive(liveScene, state));

    const auto initialPreviewStrobe = preview.Scene().ActiveStrobeSummary();
    ASSERT_TRUE(initialPreviewStrobe.has_value());
    EXPECT_EQ(initialPreviewStrobe->strobeName, "Strobe1");

    mfd::UpdateStrobeCommand liveUpdate;
    liveUpdate.pageId = 11U;
    liveUpdate.strobeId = 101U;
    liveUpdate.active = false;
    liveUpdate.position = mfd::Vec2 {0.63f, 0.44f};

    mfd::CommandBatch batch;
    batch.sequence = 1U;
    batch.mappingHash = "runtime_debug_map";
    batch.commands.push_back(liveUpdate);

    ASSERT_TRUE(preview.ApplyLiveBatches({batch}, state));

    const auto previewStrobeAfterBatch = preview.Scene().ActiveStrobeSummary();
    ASSERT_TRUE(previewStrobeAfterBatch.has_value());
    EXPECT_EQ(previewStrobeAfterBatch->strobeName, "Strobe1");
    EXPECT_FLOAT_EQ(previewStrobeAfterBatch->position.x, initialPreviewStrobe->position.x);
    EXPECT_FLOAT_EQ(previewStrobeAfterBatch->position.y, initialPreviewStrobe->position.y);
    EXPECT_EQ(previewStrobeAfterBatch->visible, initialPreviewStrobe->visible);
}

/**
 * @brief Ensures disabling one strobe-selection bypass restores the last live active strobe cleanly.
 */
TEST(RuntimeDebugPreviewTests, DisablingStrobeBypassRestoresLiveActiveStrobe)
{
    using namespace mfd::window::debug;

    mfd::SceneRegistry liveScene = MakeMultiStrobeScene();
    ASSERT_TRUE(liveScene.SelectStrobe("Radar", "Strobe1"));
    ASSERT_TRUE(liveScene.SetStrobePosition("Radar", {0.26f, -0.14f}));

    RuntimeDebugState state;
    state.Activate();
    state.EnableStrobeBypass("Radar", "Default");

    RuntimeDebugPreview preview;
    ASSERT_TRUE(preview.ResetFromLive(liveScene, state));

    const auto bypassedPreviewStrobe = preview.Scene().ActiveStrobeSummary();
    ASSERT_TRUE(bypassedPreviewStrobe.has_value());
    EXPECT_EQ(bypassedPreviewStrobe->strobeName, "Default");
    EXPECT_EQ(bypassedPreviewStrobe->reticleId, "DefaultStrobe");

    state.DisableStrobeBypass("Radar");
    ASSERT_TRUE(preview.ResetFromLive(liveScene, state));

    const auto restoredPreviewStrobe = preview.Scene().ActiveStrobeSummary();
    ASSERT_TRUE(restoredPreviewStrobe.has_value());
    EXPECT_EQ(restoredPreviewStrobe->strobeName, "Strobe1");
    EXPECT_EQ(restoredPreviewStrobe->reticleId, "AlternativeStrobe");
    EXPECT_FLOAT_EQ(restoredPreviewStrobe->position.x, 0.26f);
    EXPECT_FLOAT_EQ(restoredPreviewStrobe->position.y, -0.14f);
}

/**
 * @brief Verifies page bypass follows the debug override and returns to the live active page when released.
 */
TEST(RuntimeDebugPreviewTests, PageBypassRestoresLiveActivePageWhenReleased)
{
    using namespace mfd::window::debug;

    mfd::SceneRegistry liveScene = MakeScene();
    liveScene.SetActivePage("Radar");

    RuntimeDebugState state;
    state.Activate();

    RuntimeDebugPreview preview;
    ASSERT_TRUE(preview.ResetFromLive(liveScene, state));
    EXPECT_EQ(preview.Scene().ActivePageName(), "Radar");

    state.EnablePageBypass("Nav");
    ASSERT_TRUE(preview.ApplyStateOverrides(state));
    EXPECT_EQ(preview.Scene().ActivePageName(), "Nav");

    state.DisablePageBypass();
    ASSERT_TRUE(preview.ResetFromLive(liveScene, state));
    EXPECT_EQ(preview.Scene().ActivePageName(), "Radar");
}

/**
 * @brief Ensures one local reticle blink bypass does not disturb the currently forced preview page.
 */
TEST(RuntimeDebugPreviewTests, ReticleBlinkBypassKeepsForcedPreviewPageStable)
{
    using namespace mfd::window::debug;

    mfd::SceneRegistry liveScene = MakeSceneWithBlinkTypes();

    RuntimeDebugState state;
    state.Activate();
    state.EnablePageBypass("Nav");

    RuntimeDebugPreview preview;
    ASSERT_TRUE(preview.ResetFromLive(liveScene, state));
    EXPECT_EQ(preview.Scene().ActivePageName(), "Nav");

    const ReticleKey key {"Nav", "Route", ReticleKind::Static};
    const mfd::ReticleGroup* previewReticle = FindReticle(preview.Scene(), key.pageName, key.reticleId);
    ASSERT_NE(previewReticle, nullptr);

    ReticleBypassState& bypass = state.EnsureReticleBypass(key, *previewReticle);
    bypass.draft.blink.enabled = true;
    bypass.draft.blink.typeName = "flash";
    bypass.draft.blink.normalizedTypeName = mfd::NormalizePageName("flash");
    bypass.draft.blink.durationMs = 250U;

    ASSERT_TRUE(preview.ApplyStateOverrides(state));
    EXPECT_EQ(preview.Scene().ActivePageName(), "Nav");

    previewReticle = FindReticle(preview.Scene(), key.pageName, key.reticleId);
    ASSERT_NE(previewReticle, nullptr);
    EXPECT_TRUE(previewReticle->blink.enabled);
    EXPECT_EQ(previewReticle->blink.typeName, "flash");
    EXPECT_EQ(previewReticle->blink.durationMs, 250U);
}

/**
 * @brief Ensures one bypassed reticle can restore its authored blink type even when live UDP state differs.
 */
TEST(RuntimeDebugPreviewTests, ReticleBlinkBypassOverridesDifferentLiveBlinkType)
{
    using namespace mfd::window::debug;

    mfd::SceneRegistry liveScene = MakeSceneWithAuthoredBlinkReticle();
    mfd::ReticlePatch livePatch;
    livePatch.blinkType = std::string {"flash"};
    ASSERT_TRUE(liveScene.ApplyReticlePatch("Nav", "Route", livePatch));

    RuntimeDebugState state;
    state.Activate();
    state.EnablePageBypass("Nav");

    RuntimeDebugPreview preview;
    ASSERT_TRUE(preview.ResetFromLive(liveScene, state));

    const ReticleKey key {"Nav", "Route", ReticleKind::Static};
    const mfd::ReticleGroup* previewReticle = FindReticle(preview.Scene(), key.pageName, key.reticleId);
    ASSERT_NE(previewReticle, nullptr);
    EXPECT_EQ(previewReticle->blink.typeName, "flash");

    ReticleBypassState& bypass = state.EnsureReticleBypass(key, *previewReticle);
    bypass.draft.blink.enabled = true;
    bypass.draft.blink.typeName = "slow";
    bypass.draft.blink.normalizedTypeName = mfd::NormalizePageName("slow");
    bypass.draft.blink.durationMs = 1000U;

    ASSERT_TRUE(preview.ApplyStateOverrides(state));

    previewReticle = FindReticle(preview.Scene(), key.pageName, key.reticleId);
    ASSERT_NE(previewReticle, nullptr);
    EXPECT_TRUE(previewReticle->blink.enabled);
    EXPECT_EQ(previewReticle->blink.typeName, "slow");
    EXPECT_EQ(previewReticle->blink.durationMs, 1000U);
    EXPECT_EQ(preview.Scene().ActivePageName(), "Nav");
}

/**
 * @brief Verifies enabling blink on a page without any blink catalog is rejected by the preview.
 */
TEST(RuntimeDebugPreviewTests, ReticleBlinkBypassWithoutPageBlinkCatalogIsRejected)
{
    using namespace mfd::window::debug;

    mfd::SceneRegistry liveScene = MakeScene();

    RuntimeDebugState state;
    state.Activate();
    state.EnablePageBypass("Nav");

    RuntimeDebugPreview preview;
    ASSERT_TRUE(preview.ResetFromLive(liveScene, state));

    const ReticleKey key {"Nav", "Route", ReticleKind::Static};
    const mfd::ReticleGroup* previewReticle = FindReticle(preview.Scene(), key.pageName, key.reticleId);
    ASSERT_NE(previewReticle, nullptr);

    ReticleBypassState& bypass = state.EnsureReticleBypass(key, *previewReticle);
    bypass.draft.blink.enabled = true;
    bypass.draft.blink.typeName.clear();
    bypass.draft.blink.normalizedTypeName.clear();
    bypass.draft.blink.durationMs = 0U;

    EXPECT_FALSE(preview.ApplyStateOverrides(state));
    EXPECT_FALSE(preview.Ready());
    EXPECT_FALSE(preview.LastError().empty());
}

/**
 * @brief Verifies a frozen reticle keeps its draft text and decoration when the client changes them
 * and the preview is rebuilt afterwards.
 */
TEST(RuntimeDebugPreviewTests, RebuildKeepsTheDraftTextAndBoxOfABypassedReticleTheClientChangedAfterwards)
{
    mfd::SceneRegistry liveScene = MakeSceneWithTextReticle(mfd::TextDecoration {});
    mfd::window::debug::RuntimeDebugState state;
    state.Activate();
    mfd::window::debug::RuntimeDebugPreview preview;
    ASSERT_TRUE(preview.ResetFromLive(liveScene, state));
    ASSERT_NE(BypassRadarReticle(state, preview, "Label"), nullptr);

    mfd::PrimitivePatch clientPatch;
    clientPatch.text = std::string {"LIVE"};
    clientPatch.textDecoration.boxed = true;
    ASSERT_TRUE(PatchLiveCaption(liveScene, clientPatch));
    ASSERT_TRUE(preview.ResetFromLive(liveScene, state)) << preview.LastError();

    const mfd::TextGeometry* previewText = FindLabelText(preview.Scene());
    ASSERT_NE(previewText, nullptr);
    EXPECT_EQ(previewText->text, "LOCK") << "the draft text equals the authored one and must still win";
    EXPECT_FALSE(previewText->decoration.boxed) << "the draft has no box";
}

/**
 * @brief Verifies each decoration flag of a frozen reticle keeps its draft value, whatever it was
 * authored to, when the client inverts it before a rebuild.
 */
TEST_P(BypassedDecorationFlagTests, RebuildKeepsTheDraftFlagTheClientInvertedAfterTheBypass)
{
    const DecorationFlagCase& flagCase = GetParam();
    mfd::TextDecoration authored;
    authored.*flagCase.flag = flagCase.authored;
    mfd::SceneRegistry liveScene = MakeSceneWithTextReticle(authored);
    mfd::window::debug::RuntimeDebugState state;
    state.Activate();
    mfd::window::debug::RuntimeDebugPreview preview;
    ASSERT_TRUE(preview.ResetFromLive(liveScene, state));
    ASSERT_NE(BypassRadarReticle(state, preview, "Label"), nullptr);

    mfd::PrimitivePatch clientPatch;
    clientPatch.textDecoration.*flagCase.patchField = !flagCase.authored;
    ASSERT_TRUE(PatchLiveCaption(liveScene, clientPatch));
    ASSERT_TRUE(preview.ResetFromLive(liveScene, state)) << preview.LastError();

    const std::optional<mfd::TextDecoration> liveDecoration = FindLabelDecoration(liveScene);
    ASSERT_TRUE(liveDecoration.has_value());
    ASSERT_EQ((*liveDecoration).*flagCase.flag, !flagCase.authored) << "the live scene follows the client";
    const std::optional<mfd::TextDecoration> previewDecoration = FindLabelDecoration(preview.Scene());
    ASSERT_TRUE(previewDecoration.has_value());
    EXPECT_EQ(*previewDecoration, authored) << "the frozen reticle keeps the four flags of its draft";
}

INSTANTIATE_TEST_SUITE_P(
    EveryFlagAndAuthoredValue,
    BypassedDecorationFlagTests,
    testing::Values(
        DecorationFlagCase {"Boxed", &mfd::TextDecoration::boxed, &mfd::TextDecorationPatch::boxed, false},
        DecorationFlagCase {"Boxed", &mfd::TextDecoration::boxed, &mfd::TextDecorationPatch::boxed, true},
        DecorationFlagCase {"Crossed", &mfd::TextDecoration::crossed, &mfd::TextDecorationPatch::crossed, false},
        DecorationFlagCase {"Crossed", &mfd::TextDecoration::crossed, &mfd::TextDecorationPatch::crossed, true},
        DecorationFlagCase {
            "Underlined", &mfd::TextDecoration::underlined, &mfd::TextDecorationPatch::underlined, false},
        DecorationFlagCase {
            "Underlined", &mfd::TextDecoration::underlined, &mfd::TextDecorationPatch::underlined, true},
        DecorationFlagCase {
            "StruckThrough", &mfd::TextDecoration::struckThrough, &mfd::TextDecorationPatch::struckThrough, false},
        DecorationFlagCase {
            "StruckThrough", &mfd::TextDecoration::struckThrough, &mfd::TextDecorationPatch::struckThrough, true}),
    DecorationFlagCaseName);

/**
 * @brief Verifies a draft flag that differs from the authored one survives a rebuild whatever the
 * client sent for that flag after the bypass.
 */
TEST(RuntimeDebugPreviewTests, RebuildKeepsADraftFlagThatDiffersFromTheAuthoredOneWhateverTheClientSent)
{
    for (const bool clientValue : {false, true})
    {
        SCOPED_TRACE(clientValue ? "the client sets the flag" : "the client clears the flag");
        mfd::SceneRegistry liveScene = MakeSceneWithTextReticle(mfd::TextDecoration {});
        mfd::window::debug::RuntimeDebugState state;
        state.Activate();
        mfd::window::debug::RuntimeDebugPreview preview;
        ASSERT_TRUE(preview.ResetFromLive(liveScene, state));
        mfd::TextGeometry* draftText = DraftCaption(BypassRadarReticle(state, preview, "Label"));
        ASSERT_NE(draftText, nullptr);
        draftText->decoration.underlined = true;

        mfd::PrimitivePatch clientPatch;
        clientPatch.textDecoration.underlined = clientValue;
        ASSERT_TRUE(PatchLiveCaption(liveScene, clientPatch));
        ASSERT_TRUE(preview.ResetFromLive(liveScene, state)) << preview.LastError();

        const std::optional<mfd::TextDecoration> previewDecoration = FindLabelDecoration(preview.Scene());
        ASSERT_TRUE(previewDecoration.has_value());
        EXPECT_TRUE(previewDecoration->underlined);
    }
}

/**
 * @brief Verifies a draft flag equal to the authored one survives a rebuild when the flag is the only
 * thing the client changed on a primitive the draft leaves as authored.
 */
TEST(RuntimeDebugPreviewTests, RebuildKeepsADraftFlagEqualToTheAuthoredOneOnAPrimitiveTheDraftLeavesAsAuthored)
{
    mfd::TextDecoration authored;
    authored.struckThrough = true;
    mfd::SceneRegistry liveScene = MakeSceneWithTextReticle(authored);
    mfd::window::debug::RuntimeDebugState state;
    state.Activate();
    mfd::window::debug::RuntimeDebugPreview preview;
    ASSERT_TRUE(preview.ResetFromLive(liveScene, state));
    ASSERT_NE(BypassRadarReticle(state, preview, "Label"), nullptr);

    mfd::PrimitivePatch clientPatch;
    clientPatch.textDecoration.struckThrough = false;
    ASSERT_TRUE(PatchLiveCaption(liveScene, clientPatch));
    ASSERT_TRUE(preview.ResetFromLive(liveScene, state)) << preview.LastError();

    const std::optional<mfd::TextDecoration> previewDecoration = FindLabelDecoration(preview.Scene());
    ASSERT_TRUE(previewDecoration.has_value());
    EXPECT_TRUE(previewDecoration->struckThrough);
}

/**
 * @brief Verifies a draft flag equal to the authored one survives a rebuild when the draft changes
 * another field of the same primitive.
 */
TEST(RuntimeDebugPreviewTests, RebuildKeepsADraftFlagEqualToTheAuthoredOneOnAPrimitiveWhoseDraftChangesAnotherField)
{
    mfd::SceneRegistry liveScene = MakeSceneWithTextReticle(mfd::TextDecoration {});
    mfd::window::debug::RuntimeDebugState state;
    state.Activate();
    mfd::window::debug::RuntimeDebugPreview preview;
    ASSERT_TRUE(preview.ResetFromLive(liveScene, state));
    mfd::TextGeometry* draftText = DraftCaption(BypassRadarReticle(state, preview, "Label"));
    ASSERT_NE(draftText, nullptr);
    draftText->text = "DRAFT";

    mfd::PrimitivePatch clientPatch;
    clientPatch.textDecoration.boxed = true;
    ASSERT_TRUE(PatchLiveCaption(liveScene, clientPatch));
    ASSERT_TRUE(preview.ResetFromLive(liveScene, state)) << preview.LastError();

    const mfd::TextGeometry* previewText = FindLabelText(preview.Scene());
    ASSERT_NE(previewText, nullptr);
    EXPECT_EQ(previewText->text, "DRAFT");
    EXPECT_FALSE(previewText->decoration.boxed);
}

/**
 * @brief Verifies a rebuild leaves a frozen reticle as its draft describes it for every field kind the
 * preview replays: transform, visibility, colours, thickness, text, letter spacing, decorations, time
 * overrides and the geometry of each primitive kind.
 */
TEST(RuntimeDebugPreviewTests, RebuildKeepsEveryReplayedFieldOfABypassedReticleTheClientChangedAfterwards)
{
    mfd::SceneRegistry liveScene = MakeSceneWithKitReticle();
    mfd::window::debug::RuntimeDebugState state;
    state.Activate();
    mfd::window::debug::RuntimeDebugPreview preview;
    ASSERT_TRUE(preview.ResetFromLive(liveScene, state));
    const mfd::window::debug::ReticleBypassState* bypass = BypassRadarReticle(state, preview, "Kit");
    ASSERT_NE(bypass, nullptr);
    const std::string frozen = DescribeReplayedState(bypass->draft);

    ASSERT_TRUE(liveScene.ApplyReticlePatch("Radar", "Kit", MakeClientPatchOfEveryReplayedKitField()));
    const mfd::ReticleGroup* liveKit = FindReticle(liveScene, "Radar", "Kit");
    ASSERT_NE(liveKit, nullptr);
    ASSERT_NE(DescribeReplayedState(*liveKit), frozen) << "the client patch must change the live reticle";
    ASSERT_TRUE(preview.ResetFromLive(liveScene, state)) << preview.LastError();

    const mfd::ReticleGroup* previewKit = FindReticle(preview.Scene(), "Radar", "Kit");
    ASSERT_NE(previewKit, nullptr);
    EXPECT_EQ(DescribeReplayedState(*previewKit), frozen);
}

/**
 * @brief Verifies the overlay action "remove the local colour override" on a frozen reticle whose
 * live state has such an override: a patch cannot take an override back, the rebuild must not replay it.
 */
TEST(RuntimeDebugPreviewTests, RebuildDropsTheColorAndThicknessOverridesTheDraftRemoved)
{
    mfd::SceneRegistry liveScene = MakeScene();
    mfd::ReticlePatch clientPatch;
    clientPatch.color = mfd::ColorRgba {1, 2, 3, 255};
    clientPatch.thickness = 0.01f;
    ASSERT_TRUE(liveScene.ApplyReticlePatch("Radar", "Ownship", clientPatch));
    mfd::window::debug::RuntimeDebugState state;
    state.Activate();
    mfd::window::debug::RuntimeDebugPreview preview;
    ASSERT_TRUE(preview.ResetFromLive(liveScene, state));

    mfd::window::debug::ReticleBypassState* bypass = BypassRadarReticle(state, preview, "Ownship");
    ASSERT_NE(bypass, nullptr);
    ASSERT_TRUE(bypass->draft.overrides.color.has_value()) << "the draft starts with the live override";
    bypass->draft.overrides.color.reset();
    bypass->draft.overrides.thickness.reset();
    ASSERT_TRUE(preview.ResetFromLive(liveScene, state)) << preview.LastError();

    const mfd::ReticleGroup* previewOwnship = FindReticle(preview.Scene(), "Radar", "Ownship");
    ASSERT_NE(previewOwnship, nullptr);
    EXPECT_FALSE(previewOwnship->overrides.color.has_value());
    EXPECT_FALSE(previewOwnship->overrides.thickness.has_value());
}

/**
 * @brief Verifies a rebuilt preview mirrors every replayed field of a reticle that is not bypassed.
 */
TEST(RuntimeDebugPreviewTests, RebuildMirrorsEveryReplayedFieldOfAReticleThatIsNotBypassed)
{
    mfd::SceneRegistry liveScene = MakeSceneWithKitReticle();
    ASSERT_TRUE(liveScene.ApplyReticlePatch("Radar", "Kit", MakeClientPatchOfEveryReplayedKitField()));
    mfd::window::debug::RuntimeDebugState state;
    state.Activate();
    mfd::window::debug::RuntimeDebugPreview preview;
    ASSERT_TRUE(preview.ResetFromLive(liveScene, state));

    EXPECT_EQ(DescribeReplayedState(preview.Scene()), DescribeReplayedState(liveScene));
}

/**
 * @brief Verifies a rebuild shows the fill colour, fill state and line style of every primitive and the
 * reticle scale that the operator set in a bypass draft, although the live reticle keeps the authored ones.
 */
TEST(RuntimeDebugPreviewTests, RebuildShowsTheFillLineStyleAndScaleOfABypassDraft)
{
    mfd::SceneRegistry liveScene = MakeSceneWithKitReticle();
    mfd::window::debug::RuntimeDebugState state;
    state.Activate();
    mfd::window::debug::RuntimeDebugPreview preview;
    ASSERT_TRUE(preview.ResetFromLive(liveScene, state));
    mfd::window::debug::ReticleBypassState* bypass = BypassRadarReticle(state, preview, "Kit");
    ASSERT_NE(bypass, nullptr);
    bypass->draft.transform.scale = mfd::Vec2 {0.25f, 0.5f};
    for (mfd::Primitive& primitive : bypass->draft.primitives)
    {
        primitive.style.fillColor = mfd::ColorRgba {9, 8, 7, 200};
        primitive.style.filled = true;
        primitive.style.lineStyle = mfd::LineStyle::Dashed;
    }
    ASSERT_TRUE(preview.ResetFromLive(liveScene, state)) << preview.LastError();

    const mfd::ReticleGroup* previewKit = FindReticle(preview.Scene(), "Radar", "Kit");
    ASSERT_NE(previewKit, nullptr);
    EXPECT_EQ(DescribeReplayedState(*previewKit), DescribeReplayedState(bypass->draft));
}

/**
 * @brief Verifies re-applying the bypasses without a rebuild gives a draft value equal to the authored
 * one priority over a different value the preview holds.
 */
TEST(RuntimeDebugPreviewTests, StateOverridesApplyADraftValueEqualToTheAuthoredOneOverADifferentPreviewValue)
{
    mfd::SceneRegistry liveScene = MakeSceneWithTextReticle(mfd::TextDecoration {});
    mfd::PrimitivePatch clientPatch;
    clientPatch.text = std::string {"LIVE"};
    clientPatch.letterSpacing = 0.03f;
    clientPatch.textDecoration.boxed = true;
    ASSERT_TRUE(PatchLiveCaption(liveScene, clientPatch));
    mfd::window::debug::RuntimeDebugState state;
    state.Activate();
    mfd::window::debug::RuntimeDebugPreview preview;
    ASSERT_TRUE(preview.ResetFromLive(liveScene, state));

    // The draft starts as the live reticle; the operator then puts the authored values back.
    mfd::TextGeometry* draftText = DraftCaption(BypassRadarReticle(state, preview, "Label"));
    ASSERT_NE(draftText, nullptr);
    ASSERT_EQ(draftText->text, "LIVE");
    const mfd::ReticleGroup authoredLabel = MakeTextReticle("Label");
    const auto* authoredText = std::get_if<mfd::TextGeometry>(&authoredLabel.primitives.front().geometry);
    ASSERT_NE(authoredText, nullptr);
    draftText->text = authoredText->text;
    draftText->letterSpacing = authoredText->letterSpacing;
    draftText->decoration = authoredText->decoration;
    ASSERT_TRUE(preview.ApplyStateOverrides(state)) << preview.LastError();

    const mfd::TextGeometry* previewText = FindLabelText(preview.Scene());
    ASSERT_NE(previewText, nullptr);
    EXPECT_EQ(previewText->text, "LOCK");
    EXPECT_FLOAT_EQ(previewText->letterSpacing, authoredText->letterSpacing);
    EXPECT_FALSE(previewText->decoration.boxed);
}

/**
 * @brief Verifies a draft that equals what the preview already shows is an applied draft, not a failure.
 */
TEST(RuntimeDebugPreviewTests, DraftEqualToThePreviewReticleStillCountsAsApplied)
{
    mfd::SceneRegistry liveScene = MakeSceneWithKitReticle();
    ASSERT_TRUE(liveScene.ApplyReticlePatch("Radar", "Kit", MakeClientPatchOfEveryReplayedKitField()));
    mfd::window::debug::RuntimeDebugState state;
    state.Activate();
    mfd::window::debug::RuntimeDebugPreview preview;
    ASSERT_TRUE(preview.ResetFromLive(liveScene, state));
    const mfd::window::debug::ReticleBypassState* bypass = BypassRadarReticle(state, preview, "Kit");
    ASSERT_NE(bypass, nullptr);
    const std::string frozen = DescribeReplayedState(bypass->draft);

    for (int pass = 0; pass < 2; ++pass)
    {
        EXPECT_TRUE(preview.ApplyStateOverrides(state)) << "pass " << pass << ": " << preview.LastError();
        EXPECT_TRUE(preview.Ready()) << "pass " << pass;
    }
    EXPECT_TRUE(preview.ResetFromLive(liveScene, state)) << preview.LastError();

    const mfd::ReticleGroup* previewKit = FindReticle(preview.Scene(), "Radar", "Kit");
    ASSERT_NE(previewKit, nullptr);
    EXPECT_EQ(DescribeReplayedState(*previewKit), frozen) << "the draft holds the live values it was taken from";
}

/**
 * @brief Verifies the whole life of a bypass: taken, kept through client patches and rebuilds, then
 * released, after which the preview is the live scene again.
 */
TEST(RuntimeDebugPreviewTests, ReleasedBypassGivesThePreviewBackToTheLiveSceneAfterClientPatchesAndRebuilds)
{
    mfd::SceneRegistry liveScene = MakeSceneWithKitReticle();
    mfd::window::debug::RuntimeDebugState state;
    state.Activate();
    mfd::window::debug::RuntimeDebugPreview preview;
    ASSERT_TRUE(preview.ResetFromLive(liveScene, state));
    const mfd::window::debug::ReticleKey kitKey {"Radar", "Kit", mfd::window::debug::ReticleKind::Static};
    mfd::window::debug::ReticleBypassState* bypass = BypassRadarReticle(state, preview, "Kit");
    ASSERT_NE(bypass, nullptr);
    bypass->draft.transform.position = mfd::Vec2 {-0.4f, 0.4f};
    const std::string frozen = DescribeReplayedState(bypass->draft);

    // First client patch: everything at once, on the frozen reticle and on a free one.
    ASSERT_TRUE(liveScene.ApplyReticlePatch("Radar", "Kit", MakeClientPatchOfEveryReplayedKitField()));
    mfd::ReticlePatch targetPatch;
    targetPatch.position = mfd::Vec2 {0.6f, -0.6f};
    ASSERT_TRUE(liveScene.ApplyReticlePatch("Radar", "Target", targetPatch));
    ASSERT_TRUE(preview.ResetFromLive(liveScene, state)) << preview.LastError();
    ASSERT_TRUE(preview.ResetFromLive(liveScene, state)) << preview.LastError();

    // Second client patch: some fields go back to their authored values, others change again.
    mfd::PrimitivePatch backToAuthored;
    backToAuthored.text = std::string {"LOCK"};
    backToAuthored.textDecoration.boxed = false;
    backToAuthored.visible = true;
    mfd::PrimitivePatch movedAgain;
    movedAgain.lineStart = mfd::Vec2 {-0.3f, 0.3f};
    mfd::ReticlePatch secondPatch;
    secondPatch.visible = true;
    secondPatch.color = mfd::ColorRgba {9, 8, 7, 255};
    secondPatch.primitivePatches.emplace("text", backToAuthored);
    secondPatch.primitivePatches.emplace("line", movedAgain);
    ASSERT_TRUE(liveScene.ApplyReticlePatch("Radar", "Kit", secondPatch));
    ASSERT_TRUE(preview.ResetFromLive(liveScene, state)) << preview.LastError();

    const mfd::ReticleGroup* previewKit = FindReticle(preview.Scene(), "Radar", "Kit");
    const mfd::ReticleGroup* previewTarget = FindReticle(preview.Scene(), "Radar", "Target");
    ASSERT_NE(previewKit, nullptr);
    ASSERT_NE(previewTarget, nullptr);
    EXPECT_EQ(DescribeReplayedState(*previewKit), frozen) << "the frozen reticle is still its draft";
    EXPECT_FLOAT_EQ(previewTarget->transform.position.x, 0.6f) << "a free reticle follows the client";
    ASSERT_NE(DescribeReplayedState(preview.Scene()), DescribeReplayedState(liveScene));

    state.ReleaseReticleBypass(kitKey);
    ASSERT_TRUE(preview.ResetFromLive(liveScene, state)) << preview.LastError();
    EXPECT_EQ(DescribeReplayedState(preview.Scene()), DescribeReplayedState(liveScene));
}

/**
 * @brief Verifies a frozen reticle stays as its draft when the client update reaches the preview
 * with generated ids only, which is what every command received over UDP carries.
 */
TEST(RuntimeDebugPreviewTests, ApplyLiveBatchesKeepsABypassedReticleLocalWhenTheBatchUsesGeneratedIdsOnly)
{
    mfd::SceneRegistry liveScene = MakeSceneWithTextReticleAndGeneratedIds();
    mfd::window::debug::RuntimeDebugState state;
    state.Activate();
    mfd::window::debug::RuntimeDebugPreview preview;
    ASSERT_TRUE(preview.ResetFromLive(liveScene, state));
    const mfd::window::debug::ReticleBypassState* bypass = BypassRadarReticle(state, preview, "Label");
    ASSERT_NE(bypass, nullptr);
    const std::string frozen = DescribeReplayedState(bypass->draft);

    ASSERT_TRUE(preview.ApplyLiveBatches({MakeLabelUpdateByGeneratedIds()}, state)) << preview.LastError();

    const mfd::ReticleGroup* previewLabel = FindReticle(preview.Scene(), "Radar", "Label");
    ASSERT_NE(previewLabel, nullptr);
    EXPECT_EQ(DescribeReplayedState(*previewLabel), frozen);

    // Control: once the bypass is released the same update does reach the preview reticle.
    state.ReleaseReticleBypass(bypass->key);
    ASSERT_TRUE(preview.ApplyLiveBatches({MakeLabelUpdateByGeneratedIds()}, state)) << preview.LastError();
    const mfd::TextGeometry* previewText = FindLabelText(preview.Scene());
    ASSERT_NE(previewText, nullptr);
    EXPECT_EQ(previewText->text, "LIVE");
    EXPECT_TRUE(previewText->decoration.boxed);
    previewLabel = FindReticle(preview.Scene(), "Radar", "Label");
    ASSERT_NE(previewLabel, nullptr);
    EXPECT_TRUE(previewLabel->overrides.color.has_value());
}
