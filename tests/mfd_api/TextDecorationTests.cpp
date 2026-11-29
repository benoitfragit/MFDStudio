/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
/**
 * @file
 * @brief Unit tests for the text-decoration geometry and the shared decoration-patch rules.
 */

#include <gtest/gtest.h>

#include <cmath>
#include <limits>

#include "TextDecorationGeometry.h"
#include "mfd/control/internal/TextDecorationPatch.h"

namespace
{
constexpr float kFontSize = 20.0f;
constexpr mfd::detail::TextLineMetrics kMetrics {4.0f, 16.0f};

TEST(TextDecorationGeometryTests, BoxSurroundsTheCapitalLettersWithSymmetricPadding)
{
    const auto outline = mfd::detail::BuildTextDecorationOutline({60.0f, kFontSize}, kFontSize, 1U, kMetrics);

    ASSERT_EQ(outline.lineCount, 1U);
    const float padding = 4.0f;
    EXPECT_FLOAT_EQ(outline.box[0].x, -padding);
    EXPECT_FLOAT_EQ(outline.box[0].y, kMetrics.capTop - padding);
    EXPECT_FLOAT_EQ(outline.box[1].x, 60.0f + padding);
    EXPECT_FLOAT_EQ(outline.box[1].y, outline.box[0].y);
    EXPECT_FLOAT_EQ(outline.box[2].x, outline.box[1].x);
    EXPECT_FLOAT_EQ(outline.box[2].y, kMetrics.baseline + padding);
    EXPECT_FLOAT_EQ(outline.box[3].x, outline.box[0].x);
    EXPECT_FLOAT_EQ(outline.box[3].y, outline.box[2].y);
}

TEST(TextDecorationGeometryTests, UnderlineSitsBelowTheBaselineAndStrikethroughCrossesTheCapitals)
{
    const auto outline = mfd::detail::BuildTextDecorationOutline({60.0f, kFontSize}, kFontSize, 1U, kMetrics);

    ASSERT_EQ(outline.lineCount, 1U);
    const auto& underline = outline.underlines[0];
    EXPECT_FLOAT_EQ(underline.start.x, 0.0f);
    EXPECT_FLOAT_EQ(underline.end.x, 60.0f);
    EXPECT_FLOAT_EQ(underline.start.y, underline.end.y);
    EXPECT_GT(underline.start.y, kMetrics.baseline);
    EXPECT_LT(underline.start.y, outline.box[2].y) << "the underline stays inside the box";

    const auto& strike = outline.strikethroughs[0];
    EXPECT_FLOAT_EQ(strike.start.y, strike.end.y);
    EXPECT_FLOAT_EQ(strike.start.y, 0.5f * (kMetrics.capTop + kMetrics.baseline));
    EXPECT_FLOAT_EQ(strike.end.x - strike.start.x, 60.0f);
}

TEST(TextDecorationGeometryTests, EveryTextLineGetsItsOwnUnderlineAndStrikethrough)
{
    const float blockHeight = 3.0f * kFontSize + 2.0f * 5.0f;
    const auto outline = mfd::detail::BuildTextDecorationOutline({80.0f, blockHeight}, kFontSize, 3U, kMetrics);

    ASSERT_EQ(outline.lineCount, 3U);
    const float lineStep = kFontSize + 5.0f;
    for (std::size_t line = 0U; line < 3U; ++line)
    {
        EXPECT_FLOAT_EQ(outline.strikethroughs[line].start.y,
                        lineStep * static_cast<float>(line) + 0.5f * (kMetrics.capTop + kMetrics.baseline));
        EXPECT_GT(outline.underlines[line].start.y, outline.strikethroughs[line].start.y);
    }
    EXPECT_FLOAT_EQ(outline.box[2].y, 2.0f * lineStep + kMetrics.baseline + 4.0f)
        << "the box reaches below the last line";
}

TEST(TextDecorationGeometryTests, LineCountIsClampedToTheSupportedRange)
{
    const auto none = mfd::detail::BuildTextDecorationOutline({60.0f, kFontSize}, kFontSize, 0U, kMetrics);
    EXPECT_EQ(none.lineCount, 1U);

    const auto many = mfd::detail::BuildTextDecorationOutline({60.0f, 4000.0f}, kFontSize, 1000U, kMetrics);
    EXPECT_EQ(many.lineCount, mfd::detail::kMaxDecoratedTextLines);
    for (std::size_t line = 0U; line < many.lineCount; ++line)
    {
        EXPECT_TRUE(std::isfinite(many.underlines[line].start.y));
    }
}

TEST(TextDecorationGeometryTests, InvalidInputsProduceNothingToDraw)
{
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float infinity = std::numeric_limits<float>::infinity();
    EXPECT_EQ(mfd::detail::BuildTextDecorationOutline({nan, kFontSize}, kFontSize, 1U, kMetrics).lineCount, 0U);
    EXPECT_EQ(mfd::detail::BuildTextDecorationOutline({60.0f, infinity}, kFontSize, 1U, kMetrics).lineCount, 0U);
    EXPECT_EQ(mfd::detail::BuildTextDecorationOutline({60.0f, kFontSize}, nan, 1U, kMetrics).lineCount, 0U);
    EXPECT_EQ(mfd::detail::BuildTextDecorationOutline({60.0f, kFontSize}, 0.0f, 1U, kMetrics).lineCount, 0U);
    EXPECT_EQ(mfd::detail::BuildTextDecorationOutline({0.0f, kFontSize}, kFontSize, 1U, kMetrics).lineCount, 0U);
    EXPECT_EQ(mfd::detail::BuildTextDecorationOutline({60.0f, kFontSize}, kFontSize, 1U, {nan, 16.0f}).lineCount, 0U);
    EXPECT_EQ(mfd::detail::BuildTextDecorationOutline({60.0f, kFontSize}, kFontSize, 1U, {16.0f, 4.0f}).lineCount, 0U);
}

TEST(TextDecorationGeometryTests, LineMetricsFallBackToProportionsWithoutAUsableFont)
{
    const Font empty {};
    const auto metrics = mfd::detail::ResolveTextLineMetrics(empty, 40.0f);
    EXPECT_GT(metrics.capTop, 0.0f);
    EXPECT_GT(metrics.baseline, metrics.capTop);
    EXPECT_LE(metrics.baseline, 40.0f);

    const auto invalid = mfd::detail::ResolveTextLineMetrics(empty, std::numeric_limits<float>::quiet_NaN());
    EXPECT_EQ(mfd::detail::BuildTextDecorationOutline({60.0f, 40.0f}, 40.0f, 1U, invalid).lineCount, 0U);
}

TEST(TextDecorationGeometryTests, TextSpaceFollowsTheAnchorOriginAndRotationOfTheGlyphs)
{
    const Vector2 anchor {100.0f, 50.0f};
    const Vector2 origin {30.0f, 10.0f};

    const Vector2 unrotated = mfd::detail::TextSpaceToScreen({40.0f, 10.0f}, anchor, origin, 0.0f);
    EXPECT_FLOAT_EQ(unrotated.x, 110.0f);
    EXPECT_FLOAT_EQ(unrotated.y, 50.0f);

    // Screen y grows downwards: a clockwise quarter turn sends +x to +y.
    const Vector2 quarter = mfd::detail::TextSpaceToScreen({40.0f, 10.0f}, anchor, origin, 90.0f);
    EXPECT_NEAR(quarter.x, 100.0f, 1e-4f);
    EXPECT_NEAR(quarter.y, 60.0f, 1e-4f);

    const Vector2 pivot = mfd::detail::TextSpaceToScreen(origin, anchor, origin, 137.0f);
    EXPECT_NEAR(pivot.x, anchor.x, 1e-4f);
    EXPECT_NEAR(pivot.y, anchor.y, 1e-4f);
}

TEST(TextDecorationPatchTests, NewerFlagsOverrideOlderOnesWithoutResettingTheOthers)
{
    mfd::TextDecorationPatch accumulated;
    accumulated.boxed = true;
    accumulated.crossed = true;

    mfd::TextDecorationPatch newer;
    newer.crossed = false;
    newer.underlined = true;

    mfd::detail::OverrideTextDecorationPatch(accumulated, newer);

    EXPECT_EQ(accumulated.boxed, true);
    EXPECT_EQ(accumulated.crossed, false);
    EXPECT_EQ(accumulated.underlined, true);
    EXPECT_FALSE(accumulated.struckThrough.has_value());
}

TEST(TextDecorationPatchTests, PendingFlagsSurviveOnlyWhereTheNewestPatchIsSilent)
{
    mfd::TextDecorationPatch newest;
    newest.boxed = false;

    mfd::TextDecorationPatch pending;
    pending.boxed = true;
    pending.struckThrough = true;

    mfd::detail::FillAbsentTextDecorationPatch(newest, pending);

    EXPECT_EQ(newest.boxed, false);
    EXPECT_EQ(newest.struckThrough, true);
    EXPECT_FALSE(newest.crossed.has_value());
    EXPECT_FALSE(newest.underlined.has_value());
}

TEST(TextDecorationPatchTests, DeltaCarriesOnlyTheFlagsThatChanged)
{
    mfd::TextDecorationPatch previous;
    previous.boxed = true;
    previous.underlined = false;

    mfd::TextDecorationPatch desired = previous;
    desired.underlined = true;
    desired.crossed = true;

    mfd::TextDecorationPatch delta;
    mfd::detail::CopyChangedTextDecorationPatch(desired, previous, delta);

    EXPECT_FALSE(delta.boxed.has_value());
    EXPECT_EQ(delta.underlined, true);
    EXPECT_EQ(delta.crossed, true);
    EXPECT_FALSE(delta.struckThrough.has_value());
    EXPECT_TRUE(mfd::detail::EqualTextDecorationPatch(previous, previous));
    EXPECT_FALSE(mfd::detail::EqualTextDecorationPatch(previous, desired));
}

TEST(TextDecorationPatchTests, ApplyingAPatchChangesOnlyTheFlagsItCarries)
{
    mfd::TextDecoration decoration;
    decoration.boxed = true;
    decoration.underlined = true;

    mfd::TextDecorationPatch patch;
    patch.underlined = false;
    patch.struckThrough = true;

    EXPECT_TRUE(mfd::detail::ApplyTextDecorationPatch(patch, decoration));
    EXPECT_TRUE(decoration.boxed);
    EXPECT_FALSE(decoration.crossed);
    EXPECT_FALSE(decoration.underlined);
    EXPECT_TRUE(decoration.struckThrough);

    const mfd::TextDecoration before = decoration;
    EXPECT_FALSE(mfd::detail::ApplyTextDecorationPatch(mfd::TextDecorationPatch {}, decoration));
    EXPECT_EQ(decoration, before);
    EXPECT_TRUE(mfd::detail::IsEmptyTextDecorationPatch(mfd::TextDecorationPatch {}));
}

TEST(TextDecorationPatchTests, FullStatePatchReproducesTheDecorations)
{
    mfd::TextDecoration source;
    source.crossed = true;
    source.struckThrough = true;

    mfd::TextDecoration target;
    target.boxed = true;
    EXPECT_TRUE(mfd::detail::ApplyTextDecorationPatch(mfd::detail::MakeTextDecorationPatch(source), target));
    EXPECT_EQ(target, source);
    EXPECT_TRUE(mfd::HasTextDecoration(target));
    EXPECT_FALSE(mfd::HasTextDecoration(mfd::TextDecoration {}));
}
} // namespace
