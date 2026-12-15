/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
#include "TextDecorationGeometry.h"

#include <algorithm>
#include <cmath>

namespace mfd::detail
{
namespace
{
/** @brief Gap between the capital letters and the box, as a fraction of the character size. */
constexpr float kBoxPaddingRatio = 0.20f;
/** @brief Distance of the underline below the baseline, as a fraction of the character size. */
constexpr float kUnderlineOffsetRatio = 0.10f;
/** @brief Proportional metrics used when the font exposes no usable capital letter. */
constexpr float kFallbackCapTopRatio = 0.20f;
constexpr float kFallbackBaselineRatio = 0.80f;

TextLineMetrics FallbackLineMetrics(const float fontSize) noexcept
{
    return TextLineMetrics {fontSize * kFallbackCapTopRatio, fontSize * kFallbackBaselineRatio};
}

bool IsUsableLineMetrics(const TextLineMetrics metrics, const float fontSize) noexcept
{
    return std::isfinite(metrics.capTop) && std::isfinite(metrics.baseline) && metrics.capTop >= 0.0f &&
           metrics.baseline > metrics.capTop && metrics.baseline <= fontSize;
}

/** @brief Tells whether both coordinates of @p point are finite. */
bool IsFinitePoint(const Vector2 point) noexcept
{
    return std::isfinite(point.x) && std::isfinite(point.y);
}

/**
 * @brief Tells whether every box corner and every stroke of the decorated lines of @p outline is finite.
 * @note Finite inputs near the float limit can still overflow once padding and offsets are added.
 */
bool HasOnlyFiniteCoordinates(const TextDecorationOutline& outline) noexcept
{
    for (const Vector2 corner : outline.box)
    {
        if (!IsFinitePoint(corner))
        {
            return false;
        }
    }
    for (std::size_t line = 0U; line < outline.lineCount; ++line)
    {
        const TextDecorationSegment& underline = outline.underlines[line];
        const TextDecorationSegment& strikethrough = outline.strikethroughs[line];
        if (!IsFinitePoint(underline.start) || !IsFinitePoint(underline.end) || !IsFinitePoint(strikethrough.start) ||
            !IsFinitePoint(strikethrough.end))
        {
            return false;
        }
    }
    return true;
}

/**
 * @brief Tells whether a capital glyph lies inside the font cell, in unscaled font units.
 * @note The check runs before scaling: a glyph that fills the cell exactly would otherwise land one
 * rounding step above the character size at some sizes and be rejected there only.
 */
bool IsCapitalGlyphInsideFontCell(const int offsetY, const float glyphHeight, const int baseSize) noexcept
{
    return offsetY >= 0 && std::isfinite(glyphHeight) && glyphHeight > 0.0f &&
           static_cast<float>(offsetY) + glyphHeight <= static_cast<float>(baseSize);
}
} // namespace

TextLineMetrics ResolveTextLineMetrics(const Font& font, const float fontSize) noexcept
{
    if (!std::isfinite(fontSize) || fontSize <= 0.0f)
    {
        return {};
    }
    if (font.glyphs == nullptr || font.recs == nullptr || font.glyphCount <= 0 || font.baseSize <= 0)
    {
        return FallbackLineMetrics(fontSize);
    }

    const int index = GetGlyphIndex(font, 'H');
    if (index < 0 || index >= font.glyphCount || font.glyphs[index].value != 'H')
    {
        return FallbackLineMetrics(fontSize);
    }

    const int offsetY = font.glyphs[index].offsetY;
    const float glyphHeight = font.recs[index].height;
    if (!IsCapitalGlyphInsideFontCell(offsetY, glyphHeight, font.baseSize))
    {
        return FallbackLineMetrics(fontSize);
    }

    const float scale = fontSize / static_cast<float>(font.baseSize);
    const float capTop = static_cast<float>(offsetY) * scale;
    const TextLineMetrics metrics {capTop, std::min(capTop + glyphHeight * scale, fontSize)};
    return IsUsableLineMetrics(metrics, fontSize) ? metrics : FallbackLineMetrics(fontSize);
}

std::size_t CountMeasuredTextLines(const std::string_view text) noexcept
{
    // find() yields npos without a NUL character, which substr() reads as "up to the end".
    const std::string_view measured = text.substr(0U, text.find('\0'));
    return 1U + static_cast<std::size_t>(std::count(measured.begin(), measured.end(), '\n'));
}

TextDecorationOutline BuildTextDecorationOutline(const Vector2 textSize,
                                                 const float fontSize,
                                                 const std::size_t lineCount,
                                                 const TextLineMetrics metrics) noexcept
{
    TextDecorationOutline outline;
    if (!std::isfinite(textSize.x) || !std::isfinite(textSize.y) || !std::isfinite(fontSize) ||
        textSize.x <= 0.0f || textSize.y <= 0.0f || fontSize <= 0.0f || !IsUsableLineMetrics(metrics, fontSize))
    {
        return outline;
    }

    const std::size_t measuredLines = std::max<std::size_t>(lineCount, 1U);
    const std::size_t lines = std::min(measuredLines, kMaxDecoratedTextLines);
    // Lines share one height; the block height spreads the remaining space between them. The step
    // comes from the measured line count: the stroke limit must not stretch the lines that are kept.
    const float lastLineTop = measuredLines > 1U ? std::max(0.0f, textSize.y - fontSize) : 0.0f;
    const float lineStep = measuredLines > 1U ? lastLineTop / static_cast<float>(measuredLines - 1U) : 0.0f;
    const float padding = fontSize * kBoxPaddingRatio;

    const float left = -padding;
    const float right = textSize.x + padding;
    const float top = metrics.capTop - padding;
    const float bottom = lastLineTop + metrics.baseline + padding;
    outline.box = {{{left, top}, {right, top}, {right, bottom}, {left, bottom}}};

    for (std::size_t line = 0U; line < lines; ++line)
    {
        const float lineTop = lineStep * static_cast<float>(line);
        const float underlineY = lineTop + metrics.baseline + fontSize * kUnderlineOffsetRatio;
        const float strikethroughY = lineTop + 0.5f * (metrics.capTop + metrics.baseline);
        outline.underlines[line] = {{0.0f, underlineY}, {textSize.x, underlineY}};
        outline.strikethroughs[line] = {{0.0f, strikethroughY}, {textSize.x, strikethroughY}};
    }
    outline.lineCount = lines;
    // A coordinate that overflowed must not reach the renderer: the outline is then degenerate.
    return HasOnlyFiniteCoordinates(outline) ? outline : TextDecorationOutline {};
}

Vector2 TextSpaceToScreen(const Vector2 point, const Vector2 anchor, const Vector2 origin,
                          const float rotationDegrees) noexcept
{
    const float radians = rotationDegrees * DEG2RAD;
    const float cosine = std::cos(radians);
    const float sine = std::sin(radians);
    const Vector2 local {point.x - origin.x, point.y - origin.y};
    return Vector2 {anchor.x + local.x * cosine - local.y * sine, anchor.y + local.x * sine + local.y * cosine};
}
} // namespace mfd::detail
