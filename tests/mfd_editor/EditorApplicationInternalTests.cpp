/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */

/**
 * @file
 * @brief Unit tests covering private editor helpers shared by the application implementation.
 */

#include "internal/application/EditorApplicationInternal.h"
#include "internal/application/EditorApplicationState.h"
#include "internal/application/EditorApplicationAuthoringSupport.h"
#include "internal/application/EditorContainerCreation.h"

#include "EditorUndoHistory.h"

#include <gtest/gtest.h>

#include <optional>
#include <string>
#include <vector>

TEST(EditorApplicationInternalTests, NewWindowDraftDefaultsToLegacyApiLevel)
{
    const editor::app::NewWindowDraft draft;
    EXPECT_EQ(draft.apiLevel, mfd::ApiLevel::Legacy);
}

TEST(EditorApplicationInternalTests, NewStreamsHaveDistinctValidIdentifiersAcrossOwnersAndPrimitives)
{
    mfd::Primitive first;
    first.id = "primitive_01";
    first.type = mfd::PrimitiveType::ExternalStream;
    first.geometry = mfd::ExternalStreamGeometry {};
    auto second = first;
    editor::app::InitializeExternalStreamIdentifier(first, "Camera one / A");
    editor::app::InitializeExternalStreamIdentifier(second, "Camera two / B");
    const auto firstId = std::get<mfd::ExternalStreamGeometry>(first.geometry).streamId;
    const auto secondId = std::get<mfd::ExternalStreamGeometry>(second.geometry).streamId;
    EXPECT_TRUE(mfd::IsValidStreamId(firstId));
    EXPECT_TRUE(mfd::IsValidStreamId(secondId));
    EXPECT_NE(firstId, secondId);
    second.id = "primitive_02";
    editor::app::InitializeExternalStreamIdentifier(second, "Camera one / A");
    EXPECT_NE(firstId, std::get<mfd::ExternalStreamGeometry>(second.geometry).streamId);
}

TEST(EditorApplicationInternalTests, FooterStatusSeverityLabelMarksErrorsWithoutRelyingOnColor)
{
    EXPECT_STREQ(editor::detail::FooterStatusSeverityLabel(true), "[Error]");
    EXPECT_STREQ(editor::detail::FooterStatusSeverityLabel(false), "");
}

TEST(EditorApplicationInternalTests, LayerPreviewSlotSkipsRebuildsUntilItsContentKeyChanges)
{
    editor::app::LayerPreviewTextureSlot slot;
    editor::LayerFocusStripEntry entry;
    entry.layerId = "symbols";

    constexpr int kFrameCount = 300;
    constexpr int kWidth = 240;
    constexpr int kHeight = 96;
    std::uint64_t revision = 7U;
    int rebuildCount = 0;

    for (int frame = 0; frame < kFrameCount; ++frame)
    {
        if (!slot.Matches("Radar", entry, kWidth, kHeight, revision))
        {
            slot.width = kWidth;
            slot.height = kHeight;
            slot.MarkRendered("Radar", entry, revision);
            ++rebuildCount;
        }
    }

    EXPECT_EQ(rebuildCount, 1);

    ++revision;
    ASSERT_FALSE(slot.Matches("Radar", entry, kWidth, kHeight, revision));
    slot.MarkRendered("Radar", entry, revision);
    ++rebuildCount;

    EXPECT_TRUE(slot.Matches("Radar", entry, kWidth, kHeight, revision));
    EXPECT_EQ(rebuildCount, 2);
}

TEST(EditorApplicationInternalTests, LayerPreviewSlotInvalidatesOnlyWhenTheRequestedIdentityChanges)
{
    editor::app::LayerPreviewTextureSlot slot;
    editor::LayerFocusStripEntry symbolsEntry;
    symbolsEntry.layerId = "symbols";
    slot.width = 240;
    slot.height = 96;
    slot.MarkRendered("Radar", symbolsEntry, 3U);

    editor::LayerFocusStripEntry overlayEntry = symbolsEntry;
    overlayEntry.layerId = "overlay";
    editor::LayerFocusStripEntry hiddenSymbolsEntry = symbolsEntry;
    hiddenSymbolsEntry.visible = false;
    editor::LayerFocusStripEntry fullViewEntry = symbolsEntry;
    fullViewEntry.fullView = true;

    EXPECT_TRUE(slot.Matches("Radar", symbolsEntry, 240, 96, 3U));
    EXPECT_FALSE(slot.Matches("Radar", overlayEntry, 240, 96, 3U));
    EXPECT_FALSE(slot.Matches("Radar", hiddenSymbolsEntry, 240, 96, 3U));
    EXPECT_FALSE(slot.Matches("Radar", fullViewEntry, 240, 96, 3U));
    EXPECT_FALSE(slot.Matches("Navigation", symbolsEntry, 240, 96, 3U));
    EXPECT_FALSE(slot.Matches("Radar", symbolsEntry, 241, 96, 3U));
}

TEST(EditorApplicationInternalTests, SeedPrimitiveFillColorIfNeededUsesStrokeWhenFillIsTransparent)
{
    mfd::PrimitiveStyle style;
    style.color = mfd::ColorRgba {12, 34, 56, 255};
    style.fillColor = mfd::ColorRgba {0, 0, 0, 0};
    style.filled = true;

    editor::detail::SeedPrimitiveFillColorIfNeeded(style);

    EXPECT_EQ(style.fillColor.r, style.color.r);
    EXPECT_EQ(style.fillColor.g, style.color.g);
    EXPECT_EQ(style.fillColor.b, style.color.b);
    EXPECT_EQ(style.fillColor.a, style.color.a);
}

TEST(EditorApplicationInternalTests, SeedPrimitiveFillColorIfNeededPreservesExistingVisibleFill)
{
    mfd::PrimitiveStyle style;
    style.color = mfd::ColorRgba {12, 34, 56, 255};
    style.fillColor = mfd::ColorRgba {90, 80, 70, 60};
    style.filled = true;

    editor::detail::SeedPrimitiveFillColorIfNeeded(style);

    EXPECT_EQ(style.fillColor.r, 90U);
    EXPECT_EQ(style.fillColor.g, 80U);
    EXPECT_EQ(style.fillColor.b, 70U);
    EXPECT_EQ(style.fillColor.a, 60U);
}

TEST(EditorApplicationInternalTests, SeedReticleFillOverrideIfNeededUsesFallbackStrokeWhenEnabled)
{
    mfd::ReticleStyleOverride overrides;
    overrides.filled = true;

    editor::detail::SeedReticleFillOverrideIfNeeded(overrides, mfd::ColorRgba {10, 20, 30, 255});

    ASSERT_TRUE(overrides.fillColor.has_value());
    EXPECT_EQ(overrides.fillColor->r, 10U);
    EXPECT_EQ(overrides.fillColor->g, 20U);
    EXPECT_EQ(overrides.fillColor->b, 30U);
    EXPECT_EQ(overrides.fillColor->a, 255U);
}

TEST(EditorApplicationInternalTests, ReticleHasFillCapablePrimitiveDetectsRectangleTemplate)
{
    mfd::ReticleGroup reticle;

    mfd::Primitive rectangle;
    rectangle.id = "box";
    rectangle.type = mfd::PrimitiveType::Rectangle;
    rectangle.geometry = mfd::RectangleGeometry {0.20f, 0.10f};
    reticle.primitives.push_back(rectangle);

    EXPECT_TRUE(editor::detail::ReticleHasFillCapablePrimitive(reticle));
}

TEST(EditorApplicationInternalTests, ReticleHasFillCapablePrimitiveRejectsLineOnlyTemplate)
{
    mfd::ReticleGroup reticle;

    mfd::Primitive line;
    line.id = "guide";
    line.type = mfd::PrimitiveType::Line;
    line.geometry = mfd::LineGeometry {};
    reticle.primitives.push_back(line);

    EXPECT_FALSE(editor::detail::ReticleHasFillCapablePrimitive(reticle));
}

TEST(EditorApplicationInternalTests, ReticleLibraryIdExistsNormalizedDetectsCaseAndWhitespaceCollisions)
{
    mfd::ReticleLibrary library;

    mfd::ReticleGroup reticle;
    reticle.id = "Radar Track";
    library.emplace(reticle.id, reticle);

    EXPECT_TRUE(editor::detail::ReticleLibraryIdExistsNormalized(library, "radar track"));
    EXPECT_TRUE(editor::detail::ReticleLibraryIdExistsNormalized(library, " Radar Track "));
    EXPECT_FALSE(editor::detail::ReticleLibraryIdExistsNormalized(library, "nav_track"));
}

TEST(EditorApplicationInternalTests, MakeUniqueLibraryReticleIdSkipsNormalizedCollisions)
{
    mfd::ReticleLibrary library;

    mfd::ReticleGroup original;
    original.id = "Radar Track";
    library.emplace(original.id, original);

    mfd::ReticleGroup sibling;
    sibling.id = "radar track_1";
    library.emplace(sibling.id, sibling);

    EXPECT_EQ(editor::detail::MakeUniqueLibraryReticleId(library, "radar track"), "radar track_2");
}

TEST(EditorApplicationInternalTests, MakeUniquePageReticleInstanceIdSkipsStaticReticleAndStrobeCollisions)
{
    mfd::PageDefinition page;

    mfd::ReticleGroup reticle;
    reticle.id = "Ownship";
    page.staticReticles.push_back(reticle);

    mfd::PageStrobeDefinition strobe;
    strobe.reticle.id = "ownship_1";
    page.strobes.push_back(strobe);

    EXPECT_EQ(editor::detail::MakeUniquePageReticleInstanceId(page, "ownship"), "ownship_2");
}

TEST(EditorApplicationInternalTests, MakeUniquePageReticleInstanceIdAllowsEditingCurrentReticleWithoutSuffix)
{
    mfd::PageDefinition page;

    mfd::ReticleGroup reticle;
    reticle.id = "Page1Ownship";
    page.staticReticles.push_back(reticle);

    mfd::ReticleGroup sibling;
    sibling.id = "CircleMask";
    page.staticReticles.push_back(sibling);

    EXPECT_EQ(editor::detail::MakeUniquePageReticleInstanceId(page, "Page1Ownship", "Page1Ownship"), "Page1Ownship");
}

TEST(EditorApplicationInternalTests, MakeUniquePageReticleInstanceIdFallsBackToReticleWhenRequestedIdIsBlank)
{
    mfd::PageDefinition page;

    EXPECT_EQ(editor::detail::MakeUniquePageReticleInstanceId(page, "   "), "reticle");
}

TEST(EditorApplicationInternalTests, ShouldAdvanceTutorialOnSuccessfulSaveAcceptsShortcutOnTutorialSaveStep)
{
    EXPECT_TRUE(editor::detail::ShouldAdvanceTutorialOnSuccessfulSave(true, true, false));
}

TEST(EditorApplicationInternalTests, ShouldAdvanceTutorialOnSuccessfulSaveRequiresSuccessfulSave)
{
    EXPECT_FALSE(editor::detail::ShouldAdvanceTutorialOnSuccessfulSave(false, true, true));
}

TEST(EditorApplicationInternalTests, ShouldAdvanceTutorialOnSuccessfulSaveRejectsUnrelatedSave)
{
    EXPECT_FALSE(editor::detail::ShouldAdvanceTutorialOnSuccessfulSave(true, false, false));
}

namespace
{
mfd::PageDefinition MakeThreeLayerPage()
{
    mfd::PageDefinition page;
    page.layers = {
        mfd::PageLayerDefinition {"background"},
        mfd::PageLayerDefinition {"symbols"},
        mfd::PageLayerDefinition {"overlay"}};
    page.editor.layers = {
        mfd::EditorLayerDefinition {"background", true},
        mfd::EditorLayerDefinition {"symbols", false},
        mfd::EditorLayerDefinition {"overlay", true}};

    mfd::ReticleGroup symbolReticle;
    symbolReticle.id = "track";
    symbolReticle.layerId = "symbols";
    page.staticReticles.push_back(symbolReticle);

    mfd::DynamicReticleLayerBinding binding;
    binding.templateId = "radar";
    binding.layerId = "symbols";
    binding.orderInLayer = 7;
    page.dynamicReticleBindings.push_back(binding);

    return page;
}

std::vector<std::string> LayerIds(const mfd::PageDefinition& page)
{
    std::vector<std::string> ids;
    ids.reserve(page.layers.size());
    for (const mfd::PageLayerDefinition& layer : page.layers)
    {
        ids.push_back(layer.id);
    }
    return ids;
}

std::vector<std::string> EditorLayerIds(const mfd::PageDefinition& page)
{
    std::vector<std::string> ids;
    ids.reserve(page.editor.layers.size());
    for (const mfd::EditorLayerDefinition& layer : page.editor.layers)
    {
        ids.push_back(layer.id);
    }
    return ids;
}
} // namespace

TEST(EditorApplicationInternalTests, MovePageLayerUpMovesRuntimeAndEditorVectorsTogether)
{
    mfd::PageDefinition page = MakeThreeLayerPage();

    EXPECT_TRUE(editor::detail::MovePageLayer(page, 1U, editor::detail::PageLayerMoveDirection::Up));

    EXPECT_EQ(LayerIds(page), (std::vector<std::string> {"symbols", "background", "overlay"}));
    EXPECT_EQ(EditorLayerIds(page), (std::vector<std::string> {"symbols", "background", "overlay"}));
}

TEST(EditorApplicationInternalTests, MovePageLayerDownMovesRuntimeAndEditorVectorsTogether)
{
    mfd::PageDefinition page = MakeThreeLayerPage();

    EXPECT_TRUE(editor::detail::MovePageLayer(page, 1U, editor::detail::PageLayerMoveDirection::Down));

    EXPECT_EQ(LayerIds(page), (std::vector<std::string> {"background", "overlay", "symbols"}));
    EXPECT_EQ(EditorLayerIds(page), (std::vector<std::string> {"background", "overlay", "symbols"}));
}

TEST(EditorApplicationInternalTests, MovePageLayerFirstUpIsNoOp)
{
    mfd::PageDefinition page = MakeThreeLayerPage();

    EXPECT_FALSE(editor::detail::MovePageLayer(page, 0U, editor::detail::PageLayerMoveDirection::Up));
    EXPECT_EQ(LayerIds(page), (std::vector<std::string> {"background", "symbols", "overlay"}));
}

TEST(EditorApplicationInternalTests, MovePageLayerLastDownIsNoOp)
{
    mfd::PageDefinition page = MakeThreeLayerPage();

    EXPECT_FALSE(editor::detail::MovePageLayer(page, 2U, editor::detail::PageLayerMoveDirection::Down));
    EXPECT_EQ(LayerIds(page), (std::vector<std::string> {"background", "symbols", "overlay"}));
}

TEST(EditorApplicationInternalTests, MovePageLayerInvalidIndexIsNoOp)
{
    mfd::PageDefinition page = MakeThreeLayerPage();

    EXPECT_FALSE(editor::detail::MovePageLayer(page, 9U, editor::detail::PageLayerMoveDirection::Up));
    EXPECT_EQ(LayerIds(page), (std::vector<std::string> {"background", "symbols", "overlay"}));
}

TEST(EditorApplicationInternalTests, MovePageLayerKeepsEditorVisibilityWithItsLayer)
{
    mfd::PageDefinition page = MakeThreeLayerPage();

    ASSERT_TRUE(editor::detail::MovePageLayer(page, 1U, editor::detail::PageLayerMoveDirection::Up));

    const mfd::EditorLayerDefinition* symbols = nullptr;
    for (const mfd::EditorLayerDefinition& layer : page.editor.layers)
    {
        if (layer.id == "symbols")
        {
            symbols = &layer;
        }
    }
    ASSERT_NE(symbols, nullptr);
    EXPECT_FALSE(symbols->visible);
}

TEST(EditorApplicationInternalTests, MovePageLayerPreservesReticleAndBindingLayerReferences)
{
    mfd::PageDefinition page = MakeThreeLayerPage();

    ASSERT_TRUE(editor::detail::MovePageLayer(page, 1U, editor::detail::PageLayerMoveDirection::Down));

    ASSERT_EQ(page.staticReticles.size(), 1U);
    EXPECT_EQ(page.staticReticles.front().layerId, "symbols");
    ASSERT_EQ(page.dynamicReticleBindings.size(), 1U);
    EXPECT_EQ(page.dynamicReticleBindings.front().layerId, "symbols");
    EXPECT_EQ(page.dynamicReticleBindings.front().orderInLayer, 7);
}

TEST(EditorApplicationInternalTests, ForEachPrimitiveBoundsLocalPointEnumeratesImageCorners)
{
    mfd::Primitive primitive;
    mfd::ImageGeometry image;
    image.width = 0.40f;
    image.height = 0.20f;
    primitive.id = "image";
    primitive.type = mfd::PrimitiveType::Image;
    primitive.geometry = image;

    std::vector<mfd::Vec2> points;
    editor::detail::ForEachPrimitiveBoundsLocalPoint(
        primitive,
        [&points](const mfd::Vec2 point)
        {
            points.push_back(point);
        });

    ASSERT_EQ(points.size(), 4U);
    EXPECT_FLOAT_EQ(points[0].x, -0.20f);
    EXPECT_FLOAT_EQ(points[0].y, -0.10f);
    EXPECT_FLOAT_EQ(points[1].x, 0.20f);
    EXPECT_FLOAT_EQ(points[1].y, -0.10f);
    EXPECT_FLOAT_EQ(points[2].x, 0.20f);
    EXPECT_FLOAT_EQ(points[2].y, 0.10f);
    EXPECT_FLOAT_EQ(points[3].x, -0.20f);
    EXPECT_FLOAT_EQ(points[3].y, 0.10f);
}

TEST(EditorApplicationInternalTests, ExternalStreamBoundsMatchImageAndRespectVisibility)
{
    mfd::Primitive primitive;
    primitive.type = mfd::PrimitiveType::ExternalStream;
    mfd::ExternalStreamGeometry stream;
    stream.width = 0.40f;
    stream.height = 0.20f;
    primitive.geometry = stream;
    std::vector<mfd::Vec2> points;
    editor::detail::ForEachPrimitiveBoundsLocalPoint(primitive, [&points](mfd::Vec2 point) { points.push_back(point); });
    ASSERT_EQ(points.size(), 4U);
    EXPECT_FLOAT_EQ(points[0].x, -0.20f);
    EXPECT_FLOAT_EQ(points[0].y, -0.10f);
    EXPECT_FLOAT_EQ(points[2].x, 0.20f);
    EXPECT_FLOAT_EQ(points[2].y, 0.10f);
    primitive.style.visible = false;
    points.clear();
    editor::detail::ForEachPrimitiveBoundsLocalPoint(primitive, [&points](mfd::Vec2 point) { points.push_back(point); });
    EXPECT_TRUE(points.empty());
    EXPECT_FALSE(mfd::SupportsReticleClipPrimitive(primitive));
    EXPECT_FALSE(mfd::SupportsFilledPrimitive(primitive));
}

TEST(EditorApplicationInternalTests, ForEachPrimitiveBoundsLocalPointSkipsInvisibleImage)
{
    mfd::Primitive primitive;
    mfd::ImageGeometry image;
    image.width = 0.40f;
    image.height = 0.20f;
    primitive.id = "image";
    primitive.type = mfd::PrimitiveType::Image;
    primitive.style.visible = false;
    primitive.geometry = image;

    std::vector<mfd::Vec2> points;
    editor::detail::ForEachPrimitiveBoundsLocalPoint(
        primitive,
        [&points](const mfd::Vec2 point)
        {
            points.push_back(point);
        });

    EXPECT_TRUE(points.empty());
}

TEST(EditorApplicationInternalTests, ForEachPrimitiveBoundsLocalPointKeepsCenteredTextBoundsByDefault)
{
    mfd::Primitive primitive;
    primitive.id = "caption";
    primitive.type = mfd::PrimitiveType::Text;
    primitive.geometry = mfd::TextGeometry {"UTC", 0.04f, 0.002f};

    std::vector<mfd::Vec2> points;
    editor::detail::ForEachPrimitiveBoundsLocalPoint(
        primitive,
        [&points](const mfd::Vec2 point)
        {
            points.push_back(point);
        });

    const auto& text = std::get<mfd::TextGeometry>(primitive.geometry);
    const float halfWidth = editor::detail::EstimatePrimitiveTextHalfWidth(text);
    const float halfHeight = editor::detail::EstimatePrimitiveTextHalfHeight(text);

    ASSERT_EQ(points.size(), 4U);
    EXPECT_FLOAT_EQ(points[0].x, -halfWidth);
    EXPECT_FLOAT_EQ(points[0].y, -halfHeight);
    EXPECT_FLOAT_EQ(points[1].x, halfWidth);
    EXPECT_FLOAT_EQ(points[1].y, -halfHeight);
    EXPECT_FLOAT_EQ(points[2].x, halfWidth);
    EXPECT_FLOAT_EQ(points[2].y, halfHeight);
    EXPECT_FLOAT_EQ(points[3].x, -halfWidth);
    EXPECT_FLOAT_EQ(points[3].y, halfHeight);
}

TEST(EditorApplicationInternalTests, ForEachPrimitiveBoundsLocalPointHonorsLeftAndRightTextAlignment)
{
    mfd::Primitive leftPrimitive;
    leftPrimitive.id = "left_caption";
    leftPrimitive.type = mfd::PrimitiveType::Text;
    leftPrimitive.geometry = mfd::TextGeometry {"UTC", 0.04f, 0.002f, mfd::Align::Left};

    mfd::Primitive rightPrimitive;
    rightPrimitive.id = "right_caption";
    rightPrimitive.type = mfd::PrimitiveType::Time;
    rightPrimitive.geometry = mfd::TimeGeometry {"%H:%M:%S", true, 0.04f, 0.002f, mfd::Align::Right};

    std::vector<mfd::Vec2> leftPoints;
    editor::detail::ForEachPrimitiveBoundsLocalPoint(
        leftPrimitive,
        [&leftPoints](const mfd::Vec2 point)
        {
            leftPoints.push_back(point);
        });

    std::vector<mfd::Vec2> rightPoints;
    editor::detail::ForEachPrimitiveBoundsLocalPoint(
        rightPrimitive,
        [&rightPoints](const mfd::Vec2 point)
        {
            rightPoints.push_back(point);
        });

    const auto& leftText = std::get<mfd::TextGeometry>(leftPrimitive.geometry);
    const auto& rightTime = std::get<mfd::TimeGeometry>(rightPrimitive.geometry);
    const float leftHalfWidth = editor::detail::EstimatePrimitiveTextHalfWidth(leftText);
    const float leftHalfHeight = editor::detail::EstimatePrimitiveTextHalfHeight(leftText);
    const float leftWidth = editor::detail::EstimatedPrimitiveTextWidth(leftHalfWidth);
    const float rightHalfWidth = editor::detail::EstimatePrimitiveTextHalfWidth(rightTime);
    const float rightHalfHeight = editor::detail::EstimatePrimitiveTextHalfHeight(rightTime);
    const float rightWidth = editor::detail::EstimatedPrimitiveTextWidth(rightHalfWidth);

    ASSERT_EQ(leftPoints.size(), 4U);
    EXPECT_FLOAT_EQ(leftPoints[0].x, 0.0f);
    EXPECT_FLOAT_EQ(leftPoints[0].y, -leftHalfHeight);
    EXPECT_FLOAT_EQ(leftPoints[1].x, leftWidth);
    EXPECT_FLOAT_EQ(leftPoints[2].x, leftWidth);
    EXPECT_FLOAT_EQ(leftPoints[3].x, 0.0f);

    ASSERT_EQ(rightPoints.size(), 4U);
    EXPECT_FLOAT_EQ(rightPoints[0].x, -rightWidth);
    EXPECT_FLOAT_EQ(rightPoints[0].y, -rightHalfHeight);
    EXPECT_FLOAT_EQ(rightPoints[1].x, 0.0f);
    EXPECT_FLOAT_EQ(rightPoints[2].x, 0.0f);
    EXPECT_FLOAT_EQ(rightPoints[3].x, -rightWidth);
}

TEST(EditorApplicationInternalTests, GlyphStrokeEditUpdatesMatchingInstancesAndUndoesInOneStep)
{
    mfd::MfdDocument document;
    auto& source = document.reticleLibrary["caption"];
    source.id = "caption";
    mfd::Primitive label;
    label.id = "label";
    label.type = mfd::PrimitiveType::Text;
    label.geometry = mfd::TextGeometry {};
    mfd::Primitive clock;
    clock.type = mfd::PrimitiveType::Time;
    clock.geometry = mfd::TimeGeometry {};
    source.primitives = {label, clock};

    auto& page = document.pages.emplace_back();
    page.staticReticles.push_back(mfd::InstantiateReticle(source, "instance", {}, {}));
    page.strobes.emplace_back().reticle = mfd::InstantiateReticle(source, "strobe", {}, {});
    page.staticReticles.push_back(source); // Inline reticle with the same primitive ids.
    std::swap(page.staticReticles[0].primitives[0], page.staticReticles[0].primitives[1]);
    editor::UndoHistory<mfd::MfdDocument> history;
    history.Record(document);
    editor::app::ApplyTemplateGlyphStroke(document, source, 0U, true, 0.017f);
    const auto& instanceLabel = std::get<mfd::TextGeometry>(page.staticReticles[0].primitives[1].geometry);
    EXPECT_EQ(instanceLabel.useStrokeThickness, true);
    EXPECT_EQ(std::get<mfd::TextGeometry>(page.staticReticles[1].primitives[0].geometry).useStrokeThickness,
              false);
    EXPECT_FLOAT_EQ(page.staticReticles[0].primitives[1].style.thickness, 0.017f);
    const auto previous = history.Undo(document);
    ASSERT_TRUE(previous.has_value());
    EXPECT_EQ(std::get<mfd::TextGeometry>(previous->pages[0].strobes[0].reticle.primitives[0].geometry).useStrokeThickness,
              false);
    const auto next = history.Redo(*previous);
    ASSERT_TRUE(next.has_value());
    EXPECT_EQ(std::get<mfd::TextGeometry>(next->pages[0].strobes[0].reticle.primitives[0].geometry).useStrokeThickness,
              true);

    editor::app::ApplyTemplateGlyphStroke(document, source, 1U, true, 0.003f);
    EXPECT_EQ(std::get<mfd::TimeGeometry>(page.strobes[0].reticle.primitives[1].geometry).useStrokeThickness,
              true);
    EXPECT_EQ(instanceLabel.useStrokeThickness, true);
}

TEST(EditorApplicationInternalTests, TextAndTimePrimitivesGetGlyphStrokeControlsNeverTheGenericThicknessField)
{
    mfd::Primitive label;
    label.type = mfd::PrimitiveType::Text;
    label.geometry = mfd::TextGeometry {};
    const bool* labelStroke = editor::app::FindGlyphStrokeFlag(label);
    ASSERT_NE(labelStroke, nullptr);
    EXPECT_FALSE(*labelStroke);

    mfd::Primitive clock;
    clock.type = mfd::PrimitiveType::Time;
    clock.geometry = mfd::TimeGeometry {};
    const bool* clockStroke = editor::app::FindGlyphStrokeFlag(clock);
    ASSERT_NE(clockStroke, nullptr) << "a time primitive must not fall back to the generic Thickness field";
    EXPECT_FALSE(*clockStroke);
    std::get<mfd::TimeGeometry>(clock.geometry).useStrokeThickness = true;
    EXPECT_TRUE(*editor::app::FindGlyphStrokeFlag(clock));
    std::get<mfd::TextGeometry>(label.geometry).useStrokeThickness = true;
    EXPECT_TRUE(*editor::app::FindGlyphStrokeFlag(label));

    // Every other primitive keeps the generic Thickness field as its only thickness editor.
    const std::vector<mfd::PrimitiveGeometry> strokedShapes {
        mfd::LineGeometry {}, mfd::CircleGeometry {}, mfd::RingGeometry {}, mfd::RectangleGeometry {},
        mfd::EllipseGeometry {}, mfd::SquareGeometry {}, mfd::DiamondGeometry {}, mfd::TriangleGeometry {},
        mfd::PolylineGeometry {}, mfd::BezierGeometry {}, mfd::ArcGeometry {}, mfd::ImageGeometry {},
        mfd::ExternalStreamGeometry {}};
    for (const mfd::PrimitiveGeometry& geometry : strokedShapes)
    {
        mfd::Primitive shape;
        shape.geometry = geometry;
        EXPECT_EQ(editor::app::FindGlyphStrokeFlag(shape), nullptr) << "geometry alternative " << geometry.index();
    }
}

TEST(EditorApplicationInternalTests, UndoPreservesDraftsOnlyOnSurvivingPagesOfTheSameWindow)
{
    editor::app::PageInspectorDrafts drafts;
    drafts.strobes["radar"].name = "incoming";
    drafts.bindings["radar"].layerId = "hud";
    drafts.strobes["removed"].name = "obsolete";
    mfd::LoadedWindowConfiguration current;
    current.window.sourceFile = "A/window.json";
    auto restored = current;
    restored.document.pages.emplace_back().normalizedName = "radar";
    drafts.RestoreFor(current, restored);
    ASSERT_EQ(drafts.strobes.size(), 1U);
    EXPECT_EQ(drafts.strobes.at("radar").name, "incoming");
    EXPECT_EQ(drafts.bindings.at("radar").layerId, "hud");
    restored.window.sourceFile = "B/window.json";
    drafts.RestoreFor(current, restored);
    EXPECT_TRUE(drafts.strobes.empty());
    EXPECT_TRUE(drafts.bindings.empty());
}

TEST(EditorApplicationInternalTests, UndoRestoresWidgetVisualTargetAndDeferredRenameTogether)
{
    editor::app::UndoSnapshot first;
    first.widgetVisual = {"Visual_A", "A.json", mfd::api1::WidgetVisualState::Normal, {}};
    first.widgetVisual.renames.push_back({"Visual_A", "before", "after"});
    editor::UndoHistory<editor::app::UndoSnapshot> history;
    history.Record(first);
    editor::app::UndoSnapshot second;
    second.widgetVisual = {"Visual_B", "B.json", mfd::api1::WidgetVisualState::Normal, {}};
    const auto previous = history.Undo(second);
    ASSERT_TRUE(previous);
    EXPECT_EQ(previous->widgetVisual.templateId, "Visual_A");
    EXPECT_EQ(previous->widgetVisual.definitionFile, "A.json");
    ASSERT_EQ(previous->widgetVisual.renames.size(), 1U);
    EXPECT_EQ(previous->widgetVisual.renames[0].next, "after");
    const auto next = history.Redo(*previous);
    ASSERT_TRUE(next);
    EXPECT_EQ(next->widgetVisual.templateId, "Visual_B");
    EXPECT_TRUE(next->widgetVisual.renames.empty());
}

TEST(EditorApplicationInternalTests, GlobalRenameLeavesNoUndoAndNoRedoStepBehind)
{
    editor::UndoHistory<editor::app::UndoSnapshot> history;
    editor::app::UndoSnapshot beforeEdit;
    beforeEdit.loaded.window.title = "before the edit";
    history.Record(beforeEdit);
    history.Record(beforeEdit);
    editor::app::UndoSnapshot current;
    ASSERT_TRUE(history.Undo(current).has_value());
    ASSERT_TRUE(history.CanUndo());
    ASSERT_TRUE(history.CanRedo());

    editor::app::DiscardHistoryAfterGlobalRename(history);

    // Either stack would restore the names, template ids and template files that the rename replaced.
    EXPECT_FALSE(history.CanUndo());
    EXPECT_FALSE(history.CanRedo());
    EXPECT_FALSE(history.Undo(current).has_value());
    EXPECT_FALSE(history.Redo(current).has_value());
}

TEST(EditorApplicationInternalTests, PageRenamePlanIsKeptUntilTheReviewedRequestChanges)
{
    using editor::app::IsRenamePlanCurrent;
    const editor::RenamePageRequest reviewed {2, "Tactical", "project/assets"};

    EXPECT_FALSE(IsRenamePlanCurrent(std::optional<editor::RenamePageRequest> {}, reviewed))
        << "a popup that just opened has no plan yet";
    EXPECT_TRUE(IsRenamePlanCurrent(std::optional<editor::RenamePageRequest> {reviewed}, reviewed))
        << "an unchanged request must not scan the asset tree again";

    editor::RenamePageRequest otherPage = reviewed;
    otherPage.pageIndex = 3;
    editor::RenamePageRequest otherName = reviewed;
    otherName.newPageName = "Tactical2";
    editor::RenamePageRequest otherRoot = reviewed;
    otherRoot.assetsRoot = "project";
    for (const editor::RenamePageRequest& changed : {otherPage, otherName, otherRoot})
    {
        EXPECT_FALSE(IsRenamePlanCurrent(std::optional<editor::RenamePageRequest> {reviewed}, changed));
    }
}

TEST(EditorApplicationInternalTests, ReticleRenamePlanIsKeptUntilTheReviewedRequestChanges)
{
    using editor::app::IsRenamePlanCurrent;
    const editor::RenameReticleRequest reviewed {"track_box", "threat_box", "project/assets", true};

    EXPECT_FALSE(IsRenamePlanCurrent(std::optional<editor::RenameReticleRequest> {}, reviewed));
    EXPECT_TRUE(IsRenamePlanCurrent(std::optional<editor::RenameReticleRequest> {reviewed}, reviewed));

    editor::RenameReticleRequest otherTemplate = reviewed;
    otherTemplate.oldTemplateId = "cursor";
    editor::RenameReticleRequest otherName = reviewed;
    otherName.newTemplateId = "threat_box2";
    editor::RenameReticleRequest otherRoot = reviewed;
    otherRoot.assetsRoot = "project";
    editor::RenameReticleRequest logicalOnly = reviewed;
    logicalOnly.renameTemplateFile = false;
    for (const editor::RenameReticleRequest& changed : {otherTemplate, otherName, otherRoot, logicalOnly})
    {
        EXPECT_FALSE(IsRenamePlanCurrent(std::optional<editor::RenameReticleRequest> {reviewed}, changed));
    }
}

TEST(EditorApplicationInternalTests, ApplyingEditedWidgetVisualDropsBindingsToDeletedPrimitives)
{
    mfd::api1::WidgetVisual visual;
    mfd::Primitive label;
    label.id = "label";
    label.type = mfd::PrimitiveType::Text;
    label.geometry = mfd::TextGeometry {};
    visual.composition.primitives.push_back(label);
    visual.bindings.push_back({"label", mfd::api1::WidgetBindingTarget::Text, 0.0, 1.0});
    visual.bindings.push_back({"removed", mfd::api1::WidgetBindingTarget::Text, 0.0, 1.0});

    EXPECT_EQ(editor::app::PruneOrphanedWidgetBindings(visual), 1U);
    ASSERT_EQ(visual.bindings.size(), 1U);
    EXPECT_EQ(visual.bindings.front().primitiveId, "label");
    EXPECT_EQ(editor::app::PruneOrphanedWidgetBindings(visual), 0U);
}

TEST(EditorApplicationInternalTests, RemovingLastBlinkClearsBothDefaultIdentifiersAndSupportsUndoRedo)
{
    mfd::MfdDocument document;
    mfd::PageDefinition page;
    page.name = "Radar";
    mfd::PageBlinkDefinition blink;
    blink.name = "Pulse";
    blink.normalizedName = "pulse";
    blink.durationMs = 500U;
    page.blinkTypes.push_back(blink);
    page.defaultBlinkTypeName = "Pulse";
    page.normalizedDefaultBlinkTypeName = "pulse";
    document.pages.push_back(page);

    editor::UndoHistory<mfd::MfdDocument> history;
    history.Record(document);
    auto& editedPage = document.pages.front();
    editedPage.blinkTypes.clear();
    editor::app::UpdateDefaultBlinkAfterRemoval(editedPage, "pulse");
    editor::app::RefreshPageBlinkStateForEditor(editedPage);

    EXPECT_TRUE(editedPage.defaultBlinkTypeName.empty());
    EXPECT_TRUE(editedPage.normalizedDefaultBlinkTypeName.empty());

    const auto previous = history.Undo(document);
    ASSERT_TRUE(previous.has_value());
    ASSERT_EQ(previous->pages.front().blinkTypes.size(), 1U);
    EXPECT_EQ(previous->pages.front().defaultBlinkTypeName, "Pulse");
    EXPECT_EQ(previous->pages.front().normalizedDefaultBlinkTypeName, "pulse");

    const auto next = history.Redo(*previous);
    ASSERT_TRUE(next.has_value());
    EXPECT_TRUE(next->pages.front().blinkTypes.empty());
    EXPECT_TRUE(next->pages.front().defaultBlinkTypeName.empty());
    EXPECT_TRUE(next->pages.front().normalizedDefaultBlinkTypeName.empty());
}

TEST(EditorApplicationInternalTests, RemovingDefaultBlinkSelectsRemainingDefinition)
{
    mfd::PageDefinition page;
    mfd::PageBlinkDefinition surviving;
    surviving.name = "Slow";
    surviving.normalizedName = "slow";
    page.blinkTypes.push_back(surviving);
    page.defaultBlinkTypeName = "Fast";
    page.normalizedDefaultBlinkTypeName = "fast";

    editor::app::UpdateDefaultBlinkAfterRemoval(page, "fast");
    editor::app::RefreshPageBlinkStateForEditor(page);

    EXPECT_EQ(page.defaultBlinkTypeName, "Slow");
    EXPECT_EQ(page.normalizedDefaultBlinkTypeName, "slow");
}

TEST(EditorApplicationInternalTests, DeleteTargetsTheFocusedLibraryPrimitiveNeverItsTemplate)
{
    using editor::app::LibraryDeleteTarget;
    using editor::app::ResolveLibraryDeleteTarget;
    using editor::app::SelectionKind;

    EXPECT_EQ(ResolveLibraryDeleteTarget(SelectionKind::LibraryPrimitive, true), LibraryDeleteTarget::Primitive);
    // A stale primitive selection is refused instead of escalating to the whole template.
    EXPECT_EQ(ResolveLibraryDeleteTarget(SelectionKind::LibraryPrimitive, false), LibraryDeleteTarget::None);
    EXPECT_EQ(ResolveLibraryDeleteTarget(SelectionKind::LibraryReticle, false), LibraryDeleteTarget::Reticle);
    EXPECT_EQ(ResolveLibraryDeleteTarget(SelectionKind::LibraryReticle, true), LibraryDeleteTarget::Reticle);

    for (const SelectionKind kind : {SelectionKind::Window, SelectionKind::Page, SelectionKind::PageReticle,
                                     SelectionKind::PageTitle, SelectionKind::PageStrobe, SelectionKind::Container,
                                     SelectionKind::Widget, SelectionKind::WidgetDefinition})
    {
        EXPECT_EQ(ResolveLibraryDeleteTarget(kind, true), LibraryDeleteTarget::None);
    }
}

TEST(EditorApplicationInternalTests, ErasingOneTemplatePrimitiveKeepsNeighboursOrderAndIdentifiers)
{
    for (const int removed : {0, 1, 2})
    {
        mfd::MfdDocument document;
        mfd::ReticleGroup source;
        source.id = "crosshair";
        for (const char* id : {"first", "middle", "last"})
        {
            mfd::Primitive primitive;
            primitive.id = id;
            source.primitives.push_back(primitive);
        }

        const int selected = editor::app::EraseTemplatePrimitive(document, source, removed, removed);

        std::vector<std::string> expected {"first", "middle", "last"};
        expected.erase(expected.begin() + removed);
        ASSERT_EQ(source.primitives.size(), expected.size());
        for (std::size_t index = 0; index < expected.size(); ++index)
        {
            EXPECT_EQ(source.primitives[index].id, expected[index]) << "removed " << removed;
        }
        EXPECT_EQ(selected, -1) << "the removed row no longer owns the selection";
    }

    mfd::MfdDocument document;
    mfd::ReticleGroup sole;
    sole.id = "single";
    sole.primitives.emplace_back();
    EXPECT_EQ(editor::app::EraseTemplatePrimitive(document, sole, 0, 0), -1);
    EXPECT_TRUE(sole.primitives.empty());
}

TEST(EditorApplicationInternalTests, TemplateTextDecorationReachesMaterializedInstancesButNotInlineReticles)
{
    mfd::MfdDocument document;
    mfd::ReticleGroup source;
    source.id = "caption";
    mfd::Primitive label;
    label.id = "label";
    label.type = mfd::PrimitiveType::Text;
    label.geometry = mfd::TextGeometry {};
    mfd::Primitive clock;
    clock.type = mfd::PrimitiveType::Time;
    clock.geometry = mfd::TimeGeometry {};
    source.primitives = {label, clock};

    auto& page = document.pages.emplace_back();
    page.staticReticles.push_back(mfd::InstantiateReticle(source, "instance", {}, {}));
    page.strobes.emplace_back().reticle = mfd::InstantiateReticle(source, "strobe", {}, {});
    page.staticReticles.push_back(source); // Inline reticle with the same primitive ids.
    std::swap(page.staticReticles[0].primitives[0], page.staticReticles[0].primitives[1]);

    const mfd::TextDecoration requested {true, false, true, false};
    editor::app::ApplyTemplateTextDecoration(document, source, 0U, requested);

    EXPECT_EQ(std::get<mfd::TextGeometry>(source.primitives[0].geometry).decoration, requested);
    EXPECT_EQ(std::get<mfd::TextGeometry>(page.staticReticles[0].primitives[1].geometry).decoration, requested);
    EXPECT_EQ(std::get<mfd::TextGeometry>(page.strobes[0].reticle.primitives[0].geometry).decoration, requested);
    EXPECT_EQ(std::get<mfd::TextGeometry>(page.staticReticles[1].primitives[0].geometry).decoration,
              mfd::TextDecoration {})
        << "an inline reticle is not an instance of the template";

    // A time primitive carries no decoration: the request changes neither it nor the text beside it.
    const mfd::TextDecoration other {false, true, false, true};
    editor::app::ApplyTemplateTextDecoration(document, source, 1U, other);
    EXPECT_TRUE(std::holds_alternative<mfd::TimeGeometry>(source.primitives[1].geometry));
    EXPECT_TRUE(std::holds_alternative<mfd::TimeGeometry>(page.strobes[0].reticle.primitives[1].geometry));
    EXPECT_EQ(std::get<mfd::TextGeometry>(page.staticReticles[0].primitives[1].geometry).decoration, requested);
}

TEST(EditorApplicationInternalTests, ContainerCreationMenuOffersEveryContainerKindOnceWithItsDescription)
{
    const auto& choices = editor::app::ContainerTypeChoices();
    for (const mfd::api1::ContainerType type : {mfd::api1::ContainerType::Canvas, mfd::api1::ContainerType::Linear,
                                                mfd::api1::ContainerType::Grid, mfd::api1::ContainerType::Overlay})
    {
        std::size_t matches = 0U;
        for (const editor::app::ContainerTypeChoice& choice : choices)
        {
            if (choice.type != type)
            {
                continue;
            }
            ++matches;
            EXPECT_NE(std::string(choice.label), "");
            EXPECT_NE(std::string(choice.description), "");
        }
        EXPECT_EQ(matches, 1U) << "container kind " << static_cast<std::uint32_t>(type);
    }
    EXPECT_EQ(choices.front().type, mfd::api1::ContainerType::Canvas) << "the historical default stays first";
}
