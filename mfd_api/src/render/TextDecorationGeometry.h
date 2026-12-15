/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
#pragma once

/**
 * @file
 * @brief Internal geometry of the box, cross, underline and strikethrough drawn around text.
 */

#include <array>
#include <cstddef>
#include <string_view>

#include <raylib.h>

namespace mfd::detail
{
/** @brief Largest number of text lines that receive their own underline and strikethrough. */
constexpr std::size_t kMaxDecoratedTextLines = 16U;

/**
 * @brief Vertical placement of capital letters inside one text line, in pixels from the line top.
 */
struct TextLineMetrics
{
    /** @brief Top of a capital letter. */
    float capTop = 0.0f;
    /** @brief Baseline the letters sit on. */
    float baseline = 0.0f;
};

/** @brief One straight decoration stroke. */
struct TextDecorationSegment
{
    Vector2 start {};
    Vector2 end {};
};

/**
 * @brief Decoration strokes of one text block, expressed in text space.
 *
 * @note Text space has its origin at the top-left corner of the measured text block, x to the right
 * and y downwards, in pixels. @ref TextSpaceToScreen maps it to the screen.
 */
struct TextDecorationOutline
{
    /** @brief Box corners, clockwise from the top-left one. The cross joins opposite corners. */
    std::array<Vector2, 4> box {};
    /** @brief One underline per decorated text line. */
    std::array<TextDecorationSegment, kMaxDecoratedTextLines> underlines {};
    /** @brief One strikethrough per decorated text line. */
    std::array<TextDecorationSegment, kMaxDecoratedTextLines> strikethroughs {};
    /** @brief Number of valid entries in @ref underlines and @ref strikethroughs. */
    std::size_t lineCount = 0U;
};

/**
 * @brief Derives the capital-letter placement from the font, with a proportional fallback.
 * @param font Font used to lay the text out.
 * @param fontSize Character size in pixels.
 * @return Metrics inside `[0, fontSize]`; proportional defaults when the font carries no usable glyph.
 */
[[nodiscard]] TextLineMetrics ResolveTextLineMetrics(const Font& font, float fontSize) noexcept;

/**
 * @brief Counts the text lines of a payload the way the renderer measures and draws it.
 * @param text Text payload; it may hold an embedded NUL character.
 * @return One more than the number of line breaks that precede the first NUL character.
 * @note The text block is measured and drawn as a C string, so nothing after an embedded NUL belongs
 * to the layout. Counting the line breaks found there would hand @ref BuildTextDecorationOutline more
 * lines than were measured and spread the underlines and strikethroughs across the drawn lines.
 */
[[nodiscard]] std::size_t CountMeasuredTextLines(std::string_view text) noexcept;

/**
 * @brief Builds the decoration strokes of one measured text block.
 * @param textSize Measured block size in pixels.
 * @param fontSize Character size in pixels, also the height of one line.
 * @param lineCount Number of text lines of the measured block; zero is read as one line. Only the
 * first `kMaxDecoratedTextLines` lines receive an underline and a strikethrough, at their own height;
 * the box always surrounds the whole block.
 * @param metrics Capital-letter placement inside one line.
 * @return Box corners and per-line strokes in text space. Non-finite or non-positive inputs yield a
 * degenerate outline with `lineCount == 0`, which callers must not draw. Otherwise every coordinate of
 * the box and of the drawn strokes is finite: finite inputs so close to the float limit that a padded
 * or offset coordinate would overflow also yield the degenerate outline.
 */
[[nodiscard]] TextDecorationOutline BuildTextDecorationOutline(Vector2 textSize,
                                                               float fontSize,
                                                               std::size_t lineCount,
                                                               TextLineMetrics metrics) noexcept;

/**
 * @brief Maps a text-space point to the screen exactly like the glyphs are placed.
 * @param point Point in text space.
 * @param anchor Screen position of the text anchor.
 * @param origin Alignment origin of the text block, in text space.
 * @param rotationDegrees Clockwise rotation applied around @p anchor.
 * @return Screen position of @p point.
 */
[[nodiscard]] Vector2 TextSpaceToScreen(Vector2 point, Vector2 anchor, Vector2 origin, float rotationDegrees) noexcept;
} // namespace mfd::detail
