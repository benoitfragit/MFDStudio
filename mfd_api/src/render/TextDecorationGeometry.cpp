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

    const float scale = fontSize / static_cast<float>(font.baseSize);
    const float capTop = static_cast<float>(font.glyphs[index].offsetY) * scale;
    const TextLineMetrics metrics {capTop, capTop + font.recs[index].height * scale};
    return IsUsableLineMetrics(metrics, fontSize) ? metrics : FallbackLineMetrics(fontSize);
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

    const std::size_t lines = std::clamp<std::size_t>(lineCount, 1U, kMaxDecoratedTextLines);
    // Lines share one height; the block height spreads the remaining space between them.
    const float lineStep =
        lines > 1U ? std::max(0.0f, textSize.y - fontSize) / static_cast<float>(lines - 1U) : 0.0f;
    const float padding = fontSize * kBoxPaddingRatio;
    const float lastLineTop = lineStep * static_cast<float>(lines - 1U);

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
    return outline;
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
