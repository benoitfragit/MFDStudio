/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
/**
 * @file
 * @brief Hidden-window render tests covering text and time primitive drawing.
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <utility>

#include <raylib.h>

#include "Canvas2D.h"
#include "TextLayoutCache.h"
#include "mfd/model/Reticle.h"
#include "mfd/render/OpenGlFramebufferReader.h"

namespace
{
constexpr int kRenderSize = 128;

std::filesystem::path StrokeFontPath()
{
    return std::filesystem::path(__FILE__).parent_path().parent_path().parent_path() /
           "examples/apilevel1/widgets/assets/fonts/ShareTechMono-Regular.ttf";
}

mfd::ColorRgba Green() noexcept
{
    return {0, 255, 0, 255};
}

mfd::ReticleGroup MakeTextAndTimeReticle()
{
    mfd::ReticleGroup reticle;
    reticle.id = "hud_text";

    mfd::Primitive text;
    text.id = "label";
    text.type = mfd::PrimitiveType::Text;
    text.transform.position = {0.0f, 0.35f};
    text.geometry = mfd::TextGeometry {"TXT", 0.20f, 0.01f};
    text.style.color = Green();
    reticle.primitives.push_back(std::move(text));

    mfd::Primitive time;
    time.id = "clock";
    time.type = mfd::PrimitiveType::Time;
    time.transform.position = {0.0f, -0.35f};
    time.geometry = mfd::TimeGeometry {"UTC", true, 0.20f, 0.01f};
    time.style.color = Green();
    reticle.primitives.push_back(std::move(time));

    return reticle;
}

mfd::ReticleGroup MakeSmallTextReticle(const mfd::Vec2 position)
{
    mfd::ReticleGroup reticle;
    reticle.id = "tiny_text";

    mfd::Primitive text;
    text.id = "label";
    text.type = mfd::PrimitiveType::Text;
    text.transform.position = position;
    text.geometry = mfd::TextGeometry {"PIX", 0.06f, 0.0f};
    text.style.color = Green();
    reticle.primitives.push_back(std::move(text));

    return reticle;
}

mfd::ReticleGroup MakeAlignedTextReticle(const std::string& textValue,
                                         const mfd::Align align,
                                         const mfd::Vec2 position)
{
    mfd::ReticleGroup reticle;
    reticle.id = "aligned_text";

    mfd::Primitive text;
    text.id = "label";
    text.type = mfd::PrimitiveType::Text;
    text.transform.position = position;
    text.geometry = mfd::TextGeometry {textValue, 0.18f, 0.0f, align};
    text.style.color = Green();
    reticle.primitives.push_back(std::move(text));

    return reticle;
}

mfd::Rgba32Framebuffer RenderReticle(const mfd::ReticleGroup& reticle, mfd::TextLayoutCache& cache)
{
    BeginDrawing();
    ClearBackground(BLACK);
    mfd::Canvas2D canvas(kRenderSize, kRenderSize, {}, nullptr, BLACK, false, nullptr, nullptr, &cache);
    canvas.DrawReticle(reticle);
    const mfd::Rgba32Framebuffer framebuffer = mfd::OpenGlFramebufferReader::ReadRgba32();
    EndDrawing();
    return framebuffer;
}

std::size_t CountForegroundPixels(const mfd::Rgba32Framebuffer& framebuffer,
                                  const int minX,
                                  const int minY,
                                  const int maxX,
                                  const int maxY)
{
    std::size_t count = 0U;
    for (int y = minY; y < maxY; ++y)
    {
        for (int x = minX; x < maxX; ++x)
        {
            const std::size_t index =
                static_cast<std::size_t>(y) * static_cast<std::size_t>(framebuffer.width) +
                static_cast<std::size_t>(x);
            const mfd::Rgba8Pixel& pixel = framebuffer.pixels.at(index);
            if (pixel.g > 80U && pixel.g > pixel.r + 30U && pixel.g > pixel.b + 30U)
            {
                ++count;
            }
        }
    }

    return count;
}

std::size_t CountDifferentPixels(const mfd::Rgba32Framebuffer& lhs, const mfd::Rgba32Framebuffer& rhs)
{
    if (lhs.width != rhs.width || lhs.height != rhs.height || lhs.pixels.size() != rhs.pixels.size())
    {
        return static_cast<std::size_t>(-1);
    }

    std::size_t differenceCount = 0U;
    for (std::size_t index = 0; index < lhs.pixels.size(); ++index)
    {
        if (std::memcmp(&lhs.pixels[index], &rhs.pixels[index], sizeof(mfd::Rgba8Pixel)) != 0)
        {
            ++differenceCount;
        }
    }

    return differenceCount;
}

struct ForegroundSpan
{
    int minX = kRenderSize;
    int maxX = -1;

    [[nodiscard]] bool valid() const noexcept
    {
        return maxX >= minX;
    }
};

ForegroundSpan ComputeForegroundSpan(const mfd::Rgba32Framebuffer& framebuffer,
                                     const int minY,
                                     const int maxY)
{
    ForegroundSpan span;
    for (int y = minY; y < maxY; ++y)
    {
        for (int x = 0; x < framebuffer.width; ++x)
        {
            const std::size_t index =
                static_cast<std::size_t>(y) * static_cast<std::size_t>(framebuffer.width) +
                static_cast<std::size_t>(x);
            const mfd::Rgba8Pixel& pixel = framebuffer.pixels.at(index);
            if (pixel.g > 80U && pixel.g > pixel.r + 30U && pixel.g > pixel.b + 30U)
            {
                span.minX = std::min(span.minX, x);
                span.maxX = std::max(span.maxX, x);
            }
        }
    }

    return span;
}
/** @brief Bounding box of the green ink of one frame; invalid when nothing was drawn. */
struct InkBounds
{
    int minX = kRenderSize;
    int minY = kRenderSize;
    int maxX = -1;
    int maxY = -1;

    [[nodiscard]] bool valid() const noexcept
    {
        return maxX >= minX && maxY >= minY;
    }
};

bool IsInk(const mfd::Rgba32Framebuffer& framebuffer, const int x, const int y)
{
    const mfd::Rgba8Pixel& pixel = framebuffer.pixels.at(
        static_cast<std::size_t>(y) * static_cast<std::size_t>(framebuffer.width) + static_cast<std::size_t>(x));
    return pixel.g > 80U && pixel.g > pixel.r + 30U && pixel.g > pixel.b + 30U;
}

InkBounds ComputeInkBounds(const mfd::Rgba32Framebuffer& framebuffer)
{
    InkBounds bounds;
    for (int y = 0; y < framebuffer.height; ++y)
    {
        for (int x = 0; x < framebuffer.width; ++x)
        {
            if (IsInk(framebuffer, x, y))
            {
                bounds.minX = std::min(bounds.minX, x);
                bounds.maxX = std::max(bounds.maxX, x);
                bounds.minY = std::min(bounds.minY, y);
                bounds.maxY = std::max(bounds.maxY, y);
            }
        }
    }
    return bounds;
}

/** @brief Longest run of consecutive ink pixels found on one framebuffer row. */
int LongestInkRunOnRow(const mfd::Rgba32Framebuffer& framebuffer, const int y)
{
    int longest = 0;
    int current = 0;
    for (int x = 0; x < framebuffer.width; ++x)
    {
        current = IsInk(framebuffer, x, y) ? current + 1 : 0;
        longest = std::max(longest, current);
    }
    return longest;
}

/** @brief Longest horizontal ink run found on any row of an inclusive row range. */
int LongestInkRunInRows(const mfd::Rgba32Framebuffer& framebuffer, const int firstRow, const int lastRow)
{
    int longest = 0;
    for (int y = std::max(0, firstRow); y <= std::min(framebuffer.height - 1, lastRow); ++y)
    {
        longest = std::max(longest, LongestInkRunOnRow(framebuffer, y));
    }
    return longest;
}

mfd::ReticleGroup MakeDecoratedTextReticle(const mfd::TextDecoration& decoration)
{
    mfd::ReticleGroup reticle = MakeAlignedTextReticle("TXT", mfd::Align::Center, {});
    std::get<mfd::TextGeometry>(reticle.primitives.front().geometry).decoration = decoration;
    return reticle;
}
} // namespace

TEST(CanvasTextRenderTests, TextAndTimePrimitivesStillRenderVisiblePixels)
{
    SetConfigFlags(FLAG_WINDOW_HIDDEN);
    InitWindow(kRenderSize, kRenderSize, "mfd_canvas_text_render_tests");
    ASSERT_TRUE(IsWindowReady());

    mfd::TextLayoutCache cache;
    const mfd::ReticleGroup reticle = MakeTextAndTimeReticle();

    BeginDrawing();
    ClearBackground(BLACK);
    mfd::Canvas2D firstCanvas(kRenderSize, kRenderSize, {}, nullptr, BLACK, false, nullptr, nullptr, &cache);
    firstCanvas.DrawReticle(reticle);
    EndDrawing();

    BeginDrawing();
    ClearBackground(BLACK);
    mfd::Canvas2D secondCanvas(kRenderSize, kRenderSize, {}, nullptr, BLACK, false, nullptr, nullptr, &cache);
    secondCanvas.DrawReticle(reticle);
    const mfd::Rgba32Framebuffer framebuffer = mfd::OpenGlFramebufferReader::ReadRgba32();
    EndDrawing();

    CloseWindow();

    const std::size_t topPixels = CountForegroundPixels(framebuffer, 20, 18, 108, 58);
    const std::size_t bottomPixels = CountForegroundPixels(framebuffer, 20, 70, 108, 110);
    EXPECT_GT(topPixels, 12U);
    EXPECT_GT(bottomPixels, 12U);

    const mfd::TextLayoutCache::Stats stats = cache.CacheStats();
    EXPECT_EQ(stats.staticMisses, 1U);
    EXPECT_GE(stats.staticHits, 1U);
}

TEST(CanvasTextRenderTests, TextAndTimePrimitivesRenderWithoutInjectedTextLayoutCache)
{
    SetConfigFlags(FLAG_WINDOW_HIDDEN);
    InitWindow(kRenderSize, kRenderSize, "mfd_canvas_text_no_cache_tests");
    ASSERT_TRUE(IsWindowReady());

    const mfd::ReticleGroup reticle = MakeTextAndTimeReticle();

    BeginDrawing();
    ClearBackground(BLACK);
    mfd::Canvas2D canvas(kRenderSize, kRenderSize, {}, nullptr, BLACK, false, nullptr, nullptr, nullptr);
    canvas.DrawReticle(reticle);
    const mfd::Rgba32Framebuffer framebuffer = mfd::OpenGlFramebufferReader::ReadRgba32();
    EndDrawing();

    CloseWindow();

    const std::size_t topPixels = CountForegroundPixels(framebuffer, 20, 18, 108, 58);
    const std::size_t bottomPixels = CountForegroundPixels(framebuffer, 20, 70, 108, 110);
    EXPECT_GT(topPixels, 12U);
    EXPECT_GT(bottomPixels, 12U);
}

TEST(CanvasTextRenderTests, SmallTextSubPixelTranslationKeepsRasterStable)
{
    SetConfigFlags(FLAG_WINDOW_HIDDEN);
    InitWindow(kRenderSize, kRenderSize, "mfd_canvas_text_subpixel_tests");
    ASSERT_TRUE(IsWindowReady());

    mfd::TextLayoutCache cache;
    const mfd::ReticleGroup aligned = MakeSmallTextReticle({0.0f, 0.0f});
    const mfd::ReticleGroup shifted = MakeSmallTextReticle({0.004f, 0.0f});

    const mfd::Rgba32Framebuffer alignedFramebuffer = RenderReticle(aligned, cache);
    const mfd::Rgba32Framebuffer shiftedFramebuffer = RenderReticle(shifted, cache);

    CloseWindow();

    EXPECT_GT(CountForegroundPixels(alignedFramebuffer, 40, 48, 88, 80), 8U);
    EXPECT_GT(CountForegroundPixels(shiftedFramebuffer, 40, 48, 88, 80), 8U);
    EXPECT_EQ(CountDifferentPixels(alignedFramebuffer, shiftedFramebuffer), 0U);
}

TEST(CanvasTextRenderTests, LeftAndRightAlignedTextKeepTheirAnchoredSideWhenWidthChanges)
{
    SetConfigFlags(FLAG_WINDOW_HIDDEN);
    InitWindow(kRenderSize, kRenderSize, "mfd_canvas_text_alignment_tests");
    ASSERT_TRUE(IsWindowReady());

    mfd::TextLayoutCache cache;
    const mfd::Rgba32Framebuffer leftShort = RenderReticle(MakeAlignedTextReticle("UTC", mfd::Align::Left, {-0.35f, 0.0f}), cache);
    const mfd::Rgba32Framebuffer leftLong = RenderReticle(MakeAlignedTextReticle("UTCX", mfd::Align::Left, {-0.35f, 0.0f}), cache);
    const mfd::Rgba32Framebuffer rightShort = RenderReticle(MakeAlignedTextReticle("UTC", mfd::Align::Right, {0.35f, 0.0f}), cache);
    const mfd::Rgba32Framebuffer rightLong = RenderReticle(MakeAlignedTextReticle("UTCX", mfd::Align::Right, {0.35f, 0.0f}), cache);

    CloseWindow();

    const ForegroundSpan leftShortSpan = ComputeForegroundSpan(leftShort, 44, 84);
    const ForegroundSpan leftLongSpan = ComputeForegroundSpan(leftLong, 44, 84);
    const ForegroundSpan rightShortSpan = ComputeForegroundSpan(rightShort, 44, 84);
    const ForegroundSpan rightLongSpan = ComputeForegroundSpan(rightLong, 44, 84);

    ASSERT_TRUE(leftShortSpan.valid());
    ASSERT_TRUE(leftLongSpan.valid());
    ASSERT_TRUE(rightShortSpan.valid());
    ASSERT_TRUE(rightLongSpan.valid());

    EXPECT_LE(std::abs(leftShortSpan.minX - leftLongSpan.minX), 1);
    EXPECT_GT(leftLongSpan.maxX, leftShortSpan.maxX + 1);
    EXPECT_LE(std::abs(rightShortSpan.maxX - rightLongSpan.maxX), 1);
    EXPECT_LT(rightLongSpan.minX, rightShortSpan.minX - 1);
}
TEST(CanvasTextRenderTests, LargeConfiguredFontKeepsIndependentMeasuredStemWidths)
{
    const std::filesystem::path path = StrokeFontPath();
    ASSERT_TRUE(std::filesystem::exists(path));
    SetConfigFlags(FLAG_WINDOW_HIDDEN);
    InitWindow(kRenderSize, kRenderSize, "large font stroke width");
    ASSERT_TRUE(IsWindowReady());
    const Font native = LoadFont(path.string().c_str());
    ASSERT_NE(native.texture.id, GetFontDefault().texture.id);
    {
        mfd::TextLayoutCache cache;
        cache.SetOutlineFontSource(path);
        EXPECT_EQ(cache.SelectFont(native, 16).texture.id, native.texture.id);
        EXPECT_GE(cache.SelectFont(native, 96).baseSize, 96);

        for (const auto type : {mfd::PrimitiveType::Text, mfd::PrimitiveType::Time})
        {
            for (const float height : {64.0f, 112.0f})
            {
                for (const float width : {2.0f, 5.0f})
                {
                    auto reticle = MakeAlignedTextReticle("I", mfd::Align::Center, {});
                    auto& primitive = reticle.primitives.front();
                    primitive.type = type;
                    if (type == mfd::PrimitiveType::Text)
                    {
                        auto& text = std::get<mfd::TextGeometry>(primitive.geometry);
                        text.useStrokeThickness = true;
                        text.fontSize = height / (kRenderSize / 2);
                    }
                    else
                    {
                        mfd::TimeGeometry clock {"I", true, height / (kRenderSize / 2), 0.0f};
                        clock.useStrokeThickness = true;
                        primitive.geometry = clock;
                    }
                    reticle.overrides.thickness = width / (kRenderSize / 2);
                    BeginDrawing();
                    ClearBackground(BLACK);
                    mfd::Canvas2D canvas(kRenderSize, kRenderSize, {}, &native, BLACK, false, nullptr, nullptr, &cache);
                    canvas.DrawReticle(reticle);
                    const auto frame = mfd::OpenGlFramebufferReader::ReadRgba32();
                    EndDrawing();

                    float ink = 0.0f;
                    for (int x = 0; x < kRenderSize; ++x)
                    {
                        ink += frame.pixels[(kRenderSize / 2) * kRenderSize + x].g / 255.0f;
                    }
                    EXPECT_NEAR(ink, width, 0.6f) << "Character height " << height;
                }
            }
        }
        const Font enlarged = cache.SelectFont(native, 232.0f);
        EXPECT_GE(enlarged.baseSize, 232);
        EXPECT_EQ(cache.SelectFont(native, 64.0f).texture.id, enlarged.texture.id);
    }
    UnloadFont(native);
    CloseWindow();
}

/** @brief Returns the green channel of one framebuffer pixel, or 0 outside the framebuffer. */
int GreenAt(const mfd::Rgba32Framebuffer& framebuffer, const int x, const int y)
{
    if (x < 0 || y < 0 || x >= framebuffer.width || y >= framebuffer.height)
    {
        return 0;
    }
    return framebuffer.pixels[static_cast<std::size_t>(y) * static_cast<std::size_t>(framebuffer.width) +
                              static_cast<std::size_t>(x)].g;
}

/**
 * @brief Counts solid ink of a 4x reference render that has no counterpart in the small render.
 * @note The reference is box-filtered by its scale around the shared center. One pixel of slack
 * absorbs the sub-pixel layout difference between the two font resolutions.
 */
int CountMissingInk(const mfd::Rgba32Framebuffer& small, const mfd::Rgba32Framebuffer& reference, const int scale)
{
    const int centerX = small.width / 2;
    const int centerY = small.height / 2;
    int missing = 0;
    for (int dy = -centerY / scale; dy < centerY / scale; ++dy)
    {
        for (int dx = -centerX / scale; dx < centerX / scale; ++dx)
        {
            int sum = 0;
            for (int by = 0; by < scale; ++by)
            {
                for (int bx = 0; bx < scale; ++bx)
                {
                    sum += GreenAt(reference, centerX + dx * scale + bx, centerY + dy * scale + by);
                }
            }
            if (sum < 153 * scale * scale)
            {
                continue;
            }

            int best = 0;
            for (int ny = -1; ny <= 1; ++ny)
            {
                for (int nx = -1; nx <= 1; ++nx)
                {
                    best = std::max(best, GreenAt(small, centerX + dx + nx, centerY + dy + ny));
                }
            }
            if (best < 90)
            {
                ++missing;
            }
        }
    }
    return missing;
}

constexpr int kSegmentProbeWidth = 512;
constexpr int kSegmentProbeHeight = 160;

/** @brief Renders one centered filled label at the requested character height in pixels. */
mfd::Rgba32Framebuffer RenderSegmentProbe(mfd::TextLayoutCache& cache, const Font& font, const float pixelHeight)
{
    auto reticle = MakeAlignedTextReticle("E1FH07", mfd::Align::Center, {});
    std::get<mfd::TextGeometry>(reticle.primitives.front().geometry).fontSize =
        pixelHeight / (kSegmentProbeHeight / 2);
    BeginDrawing();
    ClearBackground(BLACK);
    mfd::Canvas2D canvas(kSegmentProbeWidth, kSegmentProbeHeight, {}, &font, BLACK, false, nullptr, nullptr, &cache);
    canvas.DrawReticle(reticle);
    const mfd::Rgba32Framebuffer frame = mfd::OpenGlFramebufferReader::ReadRgba32();
    EndDrawing();
    return frame;
}

TEST(CanvasTextRenderTests, SmallConfiguredFontKeepsEveryGlyphSegment)
{
    constexpr int kReferenceScale = 4;
    const std::filesystem::path path = StrokeFontPath();
    ASSERT_TRUE(std::filesystem::exists(path));
    SetConfigFlags(FLAG_WINDOW_HIDDEN);
    InitWindow(kSegmentProbeWidth, kSegmentProbeHeight, "small font segments");
    ASSERT_TRUE(IsWindowReady());
    const Font native = LoadFont(path.string().c_str());
    ASSERT_NE(native.texture.id, GetFontDefault().texture.id);
    {
        mfd::TextLayoutCache cache;
        cache.SetOutlineFontSource(path);
        for (int pixelHeight = 9; pixelHeight < native.baseSize; ++pixelHeight)
        {
            const auto reference = RenderSegmentProbe(cache, native, static_cast<float>(pixelHeight * kReferenceScale));
            const auto small = RenderSegmentProbe(cache, native, static_cast<float>(pixelHeight));
            EXPECT_EQ(CountMissingInk(small, reference, kReferenceScale), 0) << "Character height " << pixelHeight;
        }
    }
    UnloadFont(native);
    CloseWindow();
}

TEST(CanvasTextRenderTests, RepeatedStrokeLabelsShareOneBoundedAtlasPage)
{
    const std::filesystem::path path = StrokeFontPath();
    ASSERT_TRUE(std::filesystem::exists(path));
    SetConfigFlags(FLAG_WINDOW_HIDDEN);
    InitWindow(kRenderSize, kRenderSize, "stroke glyph atlas batching");
    ASSERT_TRUE(IsWindowReady());
    const Font font = LoadFont(path.string().c_str());
    ASSERT_NE(font.texture.id, GetFontDefault().texture.id);

    mfd::GlyphStrokeRenderer renderer;
    const std::string label = "TRACK0123";
    const float fontSize = 20.0f;
    const float spacing = 1.0f;
    const Vector2 measured = MeasureTextEx(font, label.c_str(), fontSize, spacing);
    const Vector2 anchor {kRenderSize * 0.5f, kRenderSize * 0.5f};
    const Vector2 origin {measured.x * 0.5f, measured.y * 0.5f};

    BeginDrawing();
    ClearBackground(BLACK);
    bool everyDrawSucceeded = true;
    for (std::size_t labelIndex = 0U; labelIndex < 200U; ++labelIndex)
    {
        if (!renderer.Draw(label, font, fontSize, spacing, anchor, origin, 0.0f, GREEN, 2.0f))
        {
            everyDrawSucceeded = false;
            break;
        }
    }
    const mfd::Rgba32Framebuffer framebuffer = mfd::OpenGlFramebufferReader::ReadRgba32();
    EndDrawing();

    const mfd::GlyphStrokeRenderer::Stats stats = renderer.CacheStats();
    EXPECT_TRUE(everyDrawSucceeded);
    EXPECT_EQ(stats.atlasDraws, 200U);
    EXPECT_EQ(stats.legacyDraws, 0U);
    EXPECT_EQ(stats.atlasPages, 1U);
    EXPECT_EQ(stats.atlasGlyphs, 9U);
    EXPECT_EQ(stats.legacyGlyphs, 0U);
    EXPECT_GT(CountForegroundPixels(framebuffer, 0, 32, kRenderSize, 96), 20U);

    renderer.Clear();
    UnloadFont(font);
    CloseWindow();
}

TEST(CanvasTextRenderTests, WideStrokeUsesLegacyTextureFallback)
{
    const std::filesystem::path path = StrokeFontPath();
    ASSERT_TRUE(std::filesystem::exists(path));
    SetConfigFlags(FLAG_WINDOW_HIDDEN);
    InitWindow(kRenderSize, kRenderSize, "wide stroke texture fallback");
    ASSERT_TRUE(IsWindowReady());
    const Font font = LoadFont(path.string().c_str());
    ASSERT_NE(font.texture.id, GetFontDefault().texture.id);

    mfd::GlyphStrokeRenderer renderer;
    const float fontSize = 64.0f;
    const Vector2 measured = MeasureTextEx(font, "I", fontSize, 0.0f);
    BeginDrawing();
    ClearBackground(BLACK);
    const bool drawSucceeded = renderer.Draw(
        "I",
        font,
        fontSize,
        0.0f,
        Vector2 {kRenderSize * 0.5f, kRenderSize * 0.5f},
        Vector2 {measured.x * 0.5f, measured.y * 0.5f},
        0.0f,
        GREEN,
        32.0f);
    const mfd::Rgba32Framebuffer framebuffer = mfd::OpenGlFramebufferReader::ReadRgba32();
    EndDrawing();

    const mfd::GlyphStrokeRenderer::Stats stats = renderer.CacheStats();
    EXPECT_TRUE(drawSucceeded);
    EXPECT_EQ(stats.atlasDraws, 0U);
    EXPECT_EQ(stats.legacyDraws, 1U);
    EXPECT_EQ(stats.legacyGlyphs, 1U);
    EXPECT_GT(CountForegroundPixels(framebuffer, 32, 16, 96, 112), 100U);

    renderer.Clear();
    UnloadFont(font);
    CloseWindow();
}

TEST(CanvasTextRenderTests, TextDecorationsDrawBoxCrossUnderlineAndStrikethroughAroundTheGlyphs)
{
    SetConfigFlags(FLAG_WINDOW_HIDDEN);
    InitWindow(kRenderSize, kRenderSize, "mfd_canvas_text_decoration_tests");
    ASSERT_TRUE(IsWindowReady());

    mfd::TextLayoutCache cache;
    const auto plainFrame = RenderReticle(MakeDecoratedTextReticle({}), cache);
    const auto boxedFrame = RenderReticle(MakeDecoratedTextReticle({true, false, false, false}), cache);
    const auto crossedFrame = RenderReticle(MakeDecoratedTextReticle({false, true, false, false}), cache);
    const auto underlinedFrame = RenderReticle(MakeDecoratedTextReticle({false, false, true, false}), cache);
    const auto struckFrame = RenderReticle(MakeDecoratedTextReticle({false, false, false, true}), cache);
    const auto allFrame = RenderReticle(MakeDecoratedTextReticle({true, true, true, true}), cache);
    const auto plainAgainFrame = RenderReticle(MakeDecoratedTextReticle({}), cache);

    CloseWindow();

    const InkBounds plain = ComputeInkBounds(plainFrame);
    const InkBounds boxed = ComputeInkBounds(boxedFrame);
    const InkBounds crossed = ComputeInkBounds(crossedFrame);
    const InkBounds underlined = ComputeInkBounds(underlinedFrame);
    const InkBounds struck = ComputeInkBounds(struckFrame);
    ASSERT_TRUE(plain.valid());
    ASSERT_TRUE(boxed.valid());
    const int textWidth = plain.maxX - plain.minX + 1;

    EXPECT_EQ(CountDifferentPixels(plainFrame, plainAgainFrame), 0U) << "undecorated text is unchanged";

    // The box encloses the glyphs on its four sides with closed horizontal edges.
    EXPECT_LT(boxed.minX, plain.minX);
    EXPECT_GT(boxed.maxX, plain.maxX);
    EXPECT_LT(boxed.minY, plain.minY);
    EXPECT_GT(boxed.maxY, plain.maxY);
    const int boxWidth = boxed.maxX - boxed.minX + 1;
    EXPECT_GE(LongestInkRunOnRow(boxedFrame, boxed.minY), boxWidth - 2);
    EXPECT_GE(LongestInkRunOnRow(boxedFrame, boxed.maxY), boxWidth - 2);

    // The cross joins the corners of the same rectangle.
    EXPECT_NEAR(crossed.minX, boxed.minX, 1);
    EXPECT_NEAR(crossed.maxX, boxed.maxX, 1);
    EXPECT_NEAR(crossed.minY, boxed.minY, 1);
    EXPECT_NEAR(crossed.maxY, boxed.maxY, 1);
    EXPECT_LT(LongestInkRunOnRow(crossedFrame, crossed.minY), boxWidth / 2) << "a cross has no horizontal edge";

    // The underline runs under the glyphs across the text width without widening the text.
    EXPECT_GT(underlined.maxY, plain.maxY);
    EXPECT_EQ(underlined.minY, plain.minY);
    EXPECT_LT(underlined.maxY, boxed.maxY + 1) << "the underline stays inside the box";
    EXPECT_GE(LongestInkRunOnRow(underlinedFrame, underlined.maxY), textWidth - 2);

    // The strikethrough crosses the glyphs between their top and bottom.
    EXPECT_EQ(struck.minY, plain.minY);
    EXPECT_EQ(struck.maxY, plain.maxY);
    EXPECT_GE(LongestInkRunInRows(struckFrame, plain.minY + 1, plain.maxY - 1), textWidth - 2);
    EXPECT_LT(LongestInkRunInRows(plainFrame, plain.minY + 1, plain.maxY - 1), textWidth - 2);

    // Combining the four decorations keeps the box extent.
    const InkBounds all = ComputeInkBounds(allFrame);
    EXPECT_EQ(all.minX, boxed.minX);
    EXPECT_EQ(all.maxX, boxed.maxX);
    EXPECT_EQ(all.minY, boxed.minY);
    EXPECT_EQ(all.maxY, boxed.maxY);
}

TEST(CanvasTextRenderTests, TextDecorationsRotateWithTheText)
{
    SetConfigFlags(FLAG_WINDOW_HIDDEN);
    InitWindow(kRenderSize, kRenderSize, "mfd_canvas_text_decoration_rotation_tests");
    ASSERT_TRUE(IsWindowReady());

    mfd::TextLayoutCache cache;
    mfd::ReticleGroup upright = MakeDecoratedTextReticle({true, false, false, false});
    mfd::ReticleGroup turned = upright;
    turned.primitives.front().transform.rotationDegrees = 90.0f;
    const auto uprightFrame = RenderReticle(upright, cache);
    const auto turnedFrame = RenderReticle(turned, cache);

    CloseWindow();

    const InkBounds uprightBounds = ComputeInkBounds(uprightFrame);
    const InkBounds turnedBounds = ComputeInkBounds(turnedFrame);
    ASSERT_TRUE(uprightBounds.valid());
    ASSERT_TRUE(turnedBounds.valid());
    const int uprightWidth = uprightBounds.maxX - uprightBounds.minX;
    const int uprightHeight = uprightBounds.maxY - uprightBounds.minY;
    ASSERT_GT(uprightWidth, uprightHeight + 4) << "the label must be wider than tall for this check";
    EXPECT_NEAR(turnedBounds.maxX - turnedBounds.minX, uprightHeight, 2);
    EXPECT_NEAR(turnedBounds.maxY - turnedBounds.minY, uprightWidth, 2);
}
