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
#include <string>
#include <string_view>

#include "TextDecorationGeometry.h"
#include "mfd/control/internal/TextDecorationPatch.h"

namespace
{
constexpr float kFontSize = 20.0f;
constexpr mfd::detail::TextLineMetrics kMetrics {4.0f, 16.0f};

/**
 * @brief One-glyph font whose capital `H` is placed by the caller, without any texture.
 * @note The glyph tables live in the fixture, so the `Font` stays valid for the fixture lifetime.
 */
class SingleCapitalFont
{
public:
    SingleCapitalFont(const int baseSize, const int offsetY, const float glyphHeight) noexcept
    {
        glyph_.value = 'H';
        glyph_.offsetY = offsetY;
        rectangle_.width = 6.0f;
        rectangle_.height = glyphHeight;
        font_.baseSize = baseSize;
        font_.glyphCount = 1;
        font_.glyphs = &glyph_;
        font_.recs = &rectangle_;
    }

    SingleCapitalFont(const SingleCapitalFont&) = delete;
    SingleCapitalFont& operator=(const SingleCapitalFont&) = delete;

    [[nodiscard]] const Font& Get() const noexcept
    {
        return font_;
    }

private:
    GlyphInfo glyph_ {};
    Rectangle rectangle_ {};
    Font font_ {};
};

/**
 * @brief Expects a capital that ends at the bottom of the font cell to keep its own metrics.
 * @param font Font whose capital `H` reaches the bottom of the cell.
 * @param capTopRatio Expected top of the capital, as a fraction of the character size.
 * @note Sweeps the character size from 8 to 120 pixels in hundredths: the scaled glyph bottom lands
 * one rounding step above the character size at some of them, which must not select the
 * proportional fallback (baseline at 0.8 of the character size).
 */
void ExpectCapitalReachesTheLineBottomAtEverySize(const Font& font, const float capTopRatio)
{
    constexpr int kFirstHundredth = 800;
    constexpr int kLastHundredth = 12000;
    for (int hundredth = kFirstHundredth; hundredth <= kLastHundredth; ++hundredth)
    {
        const float fontSize = static_cast<float>(hundredth) * 0.01f;
        const auto metrics = mfd::detail::ResolveTextLineMetrics(font, fontSize);
        ASSERT_NEAR(metrics.capTop, capTopRatio * fontSize, 1e-3f) << "fontSize " << fontSize;
        ASSERT_NEAR(metrics.baseline, fontSize, 1e-3f) << "fontSize " << fontSize;
        ASSERT_LE(metrics.baseline, fontSize) << "fontSize " << fontSize;
    }
}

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

TEST(TextDecorationGeometryTests, StrokesKeepTheMeasuredLineStepBeyondTheDecoratedLineLimit)
{
    constexpr std::size_t kTextLines = 20U;
    constexpr float kLineStep = 25.0f;
    const float blockHeight = kFontSize + static_cast<float>(kTextLines - 1U) * kLineStep;
    const auto outline =
        mfd::detail::BuildTextDecorationOutline({80.0f, blockHeight}, kFontSize, kTextLines, kMetrics);

    ASSERT_EQ(outline.lineCount, mfd::detail::kMaxDecoratedTextLines);
    for (std::size_t line = 0U; line < outline.lineCount; ++line)
    {
        const float lineTop = kLineStep * static_cast<float>(line);
        EXPECT_FLOAT_EQ(outline.strikethroughs[line].start.y, lineTop + 0.5f * (kMetrics.capTop + kMetrics.baseline))
            << "line " << line;
        EXPECT_FLOAT_EQ(outline.underlines[line].start.y, lineTop + kMetrics.baseline + 0.10f * kFontSize)
            << "line " << line;
    }
    EXPECT_FLOAT_EQ(outline.box[2].y, static_cast<float>(kTextLines - 1U) * kLineStep + kMetrics.baseline + 4.0f)
        << "the box still surrounds every measured line";
}

TEST(TextDecorationGeometryTests, MeasuredLineCountStopsAtTheFirstNulCharacter)
{
    using mfd::detail::CountMeasuredTextLines;

    EXPECT_EQ(CountMeasuredTextLines(""), 1U);
    EXPECT_EQ(CountMeasuredTextLines("A"), 1U);
    EXPECT_EQ(CountMeasuredTextLines("A\nB"), 2U);
    EXPECT_EQ(CountMeasuredTextLines("A\nB\n"), 3U) << "a trailing line break opens a line, as it is measured";

    // A C string ends at the first NUL: the line breaks behind it are neither measured nor drawn.
    EXPECT_EQ(CountMeasuredTextLines(std::string_view("A\nB\0\n\n", 6U)), 2U);
    EXPECT_EQ(CountMeasuredTextLines(std::string_view("\0\n\n", 3U)), 1U);
    EXPECT_EQ(CountMeasuredTextLines(std::string_view("\n\0", 2U)), 2U);
}

TEST(TextDecorationGeometryTests, StrokesOfAPayloadWithAnEmbeddedNulStayOnTheTwoLinesThatAreDrawn)
{
    // "AB\nCD" is what the renderer measures and draws; the two line breaks behind the NUL are not.
    const std::string payload("AB\nCD\0\n\n", 8U);
    constexpr float kLineSpacing = 2.0f;
    const float secondLineTop = kFontSize + kLineSpacing;
    const Vector2 measuredTwoLines {48.0f, secondLineTop + kFontSize};

    const mfd::detail::TextDecorationOutline outline = mfd::detail::BuildTextDecorationOutline(
        measuredTwoLines, kFontSize, mfd::detail::CountMeasuredTextLines(payload), kMetrics);

    ASSERT_EQ(outline.lineCount, 2U);
    const float strikethrough = 0.5f * (kMetrics.capTop + kMetrics.baseline);
    const float underline = kMetrics.baseline + 0.10f * kFontSize;
    EXPECT_FLOAT_EQ(outline.strikethroughs[0].start.y, strikethrough);
    EXPECT_FLOAT_EQ(outline.strikethroughs[1].start.y, secondLineTop + strikethrough);
    EXPECT_FLOAT_EQ(outline.underlines[0].start.y, underline);
    EXPECT_FLOAT_EQ(outline.underlines[1].start.y, secondLineTop + underline);
}

TEST(TextDecorationGeometryTests, CapitalFillingTheFontCellKeepsItsMetricsAtEveryCharacterSize)
{
    // Same cell as the raylib default font: the capital is as tall as the base size.
    const SingleCapitalFont font {10, 0, 10.0f};

    ExpectCapitalReachesTheLineBottomAtEverySize(font.Get(), 0.0f);
}

TEST(TextDecorationGeometryTests, LoweredCapitalReachingTheCellBottomKeepsItsMetricsAtEveryCharacterSize)
{
    const SingleCapitalFont font {10, 2, 8.0f};

    ExpectCapitalReachesTheLineBottomAtEverySize(font.Get(), 0.2f);
}

TEST(TextDecorationGeometryTests, CapitalInsideTheFontCellScalesWithTheCharacterSize)
{
    const SingleCapitalFont font {32, 6, 20.0f};

    const auto metrics = mfd::detail::ResolveTextLineMetrics(font.Get(), 64.0f);
    EXPECT_FLOAT_EQ(metrics.capTop, 12.0f);
    EXPECT_FLOAT_EQ(metrics.baseline, 52.0f);
}

TEST(TextDecorationGeometryTests, CapitalOutsideTheFontCellFallsBackToProportions)
{
    const SingleCapitalFont tooTall {10, 2, 10.0f};
    const SingleCapitalFont aboveTheCell {10, -1, 8.0f};
    const SingleCapitalFont zeroHeight {10, 0, 0.0f};
    const SingleCapitalFont notFinite {10, 0, std::numeric_limits<float>::quiet_NaN()};

    for (const SingleCapitalFont* font : {&tooTall, &aboveTheCell, &zeroHeight, &notFinite})
    {
        const auto metrics = mfd::detail::ResolveTextLineMetrics(font->Get(), 40.0f);
        EXPECT_FLOAT_EQ(metrics.capTop, 8.0f);
        EXPECT_FLOAT_EQ(metrics.baseline, 32.0f);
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

namespace
{
/** @brief Tells whether every box corner and every stroke of the drawable lines is finite. */
bool HasOnlyFiniteCoordinates(const mfd::detail::TextDecorationOutline& outline)
{
    bool finite = true;
    for (const Vector2 corner : outline.box)
    {
        finite = finite && std::isfinite(corner.x) && std::isfinite(corner.y);
    }
    for (std::size_t line = 0U; line < outline.lineCount && line < mfd::detail::kMaxDecoratedTextLines; ++line)
    {
        for (const mfd::detail::TextDecorationSegment& stroke : {outline.underlines[line], outline.strikethroughs[line]})
        {
            finite = finite && std::isfinite(stroke.start.x) && std::isfinite(stroke.start.y) &&
                     std::isfinite(stroke.end.x) && std::isfinite(stroke.end.y);
        }
    }
    return finite;
}

/** @brief Finite, positive outline inputs for which one computed coordinate leaves the float range. */
struct OverflowingOutlineCase
{
    const char* overflow;
    Vector2 textSize;
    float fontSize;
    mfd::detail::TextLineMetrics metrics;
};
} // namespace

TEST(TextDecorationGeometryTests, FiniteInputsWhoseStrokesWouldOverflowProduceNothingToDraw)
{
    // Each input is finite and positive, and one computed coordinate exceeds the float range.
    const OverflowingOutlineCase cases[] = {
        {"box bottom", {60.0f, 20.0f}, 3.2e38f, {0.0f, 2.9e38f}},
        {"box right", {3.3e38f, 20.0f}, 1.0e38f, {0.2e38f, 0.8e38f}},
        {"strikethrough only", {60.0f, 20.0f}, 2.0e38f, {1.8e38f, 2.0e38f}},
        {"stress pass input", {130.0f, 5.02411981e9f}, std::numeric_limits<float>::max(),
         {4.03520092e36f, std::numeric_limits<float>::max()}},
    };
    for (const auto& overflowCase : cases)
    {
        const auto outline = mfd::detail::BuildTextDecorationOutline(
            overflowCase.textSize, overflowCase.fontSize, 1000U, overflowCase.metrics);
        EXPECT_EQ(outline.lineCount, 0U) << overflowCase.overflow;
        EXPECT_TRUE(HasOnlyFiniteCoordinates(outline)) << overflowCase.overflow;
    }

    // Guard: a large block that stays inside the float range is still drawn, with finite strokes.
    const auto large = mfd::detail::BuildTextDecorationOutline({1.0e37f, 1.0e37f}, 1.0e36f, 16U, {2.0e35f, 8.0e35f});
    EXPECT_EQ(large.lineCount, 16U);
    EXPECT_TRUE(HasOnlyFiniteCoordinates(large));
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
