/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
#pragma once

/**
 * @file
 * @brief Internal cache for measured text layouts and formatted time strings.
 */

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_map>

#include <raylib.h>

#include "mfd/model/Reticle.h"
#include "GlyphStrokeRenderer.h"

namespace mfd
{
/**
 * @brief Measured text payload reused by the renderer across frames.
 */
struct CachedTextLayout
{
    /** @brief Text rendered by the layout. */
    std::string text {};
    /** @brief Full measured text bounds in pixels. */
    Vector2 size {};
    /** @brief Alignment-aware origin used by `DrawTextPro`. */
    Vector2 origin {};
};

/**
 * @brief Reuses measured layouts for static text and second-granularity time primitives.
 *
 * @note This helper stays private to the raylib renderer. It avoids repeated
 * `MeasureTextEx` and `strftime` work while keeping the public model and draw
 * behaviour unchanged.
 */
class TextLayoutCache
{
public:
    /**
     * @brief Lightweight cache counters exposed to unit tests.
     */
    struct Stats
    {
        std::size_t staticHits = 0U;
        std::size_t staticMisses = 0U;
        std::size_t timeHits = 0U;
        std::size_t timeMisses = 0U;
    };

    /**
     * @brief Callback used to measure one text run.
     */
    using MeasureTextCallback = Vector2 (*)(std::string_view text,
                                            const Font& font,
                                            float fontSize,
                                            float letterSpacing);

    /**
     * @brief Callback used to format one time primitive for one second bucket.
     */
    using FormatTimeCallback = std::string (*)(const TimeGeometry& geometry, std::time_t second);

    /**
     * @brief Creates one cache with optional injectable formatting and measurement callbacks.
     * @param measureText Optional measurement callback used on cache misses.
     * @param formatTime Optional time-format callback used on time cache misses.
     */
    explicit TextLayoutCache(MeasureTextCallback measureText = nullptr,
                             FormatTimeCallback formatTime = nullptr) noexcept;

    /**
     * @brief Returns one cached layout for static text.
     * @param text Text payload to render.
     * @param font Font used to measure and draw the text.
     * @param fontSize Font size in pixels.
     * @param letterSpacing Letter spacing in pixels.
     * @param align Horizontal alignment resolved by the caller.
     * @return Cached layout owned by the cache.
     */
    const CachedTextLayout& ResolveStaticText(std::string_view text,
                                              const Font& font,
                                              float fontSize,
                                              float letterSpacing,
                                              Align align);

    /**
     * @brief Returns one cached layout for a time primitive in one second bucket.
     * @param geometry Time primitive geometry to format.
     * @param font Font used to measure and draw the text.
     * @param fontSize Font size in pixels.
     * @param letterSpacing Letter spacing in pixels.
     * @param now Current time point resolved by the caller.
     * @return Cached layout owned by the cache.
     */
    const CachedTextLayout& ResolveTimeText(const TimeGeometry& geometry,
                                            const Font& font,
                                            float fontSize,
                                            float letterSpacing,
                                            std::chrono::system_clock::time_point now =
                                                std::chrono::system_clock::now());

    /**
     * @brief Clears layouts and releases cached font and stroke textures.
     */
    void Clear() noexcept;

    ~TextLayoutCache();
    /** @brief Sets the configured outline font used for large text in this rendering context. */
    void SetOutlineFontSource(const std::filesystem::path& source);
    /** @brief Selects the rasterization resolution used by both measurement and drawing. */
    const Font& SelectFont(const Font& native, float pixelSize);
    /**
     * @brief Selects the atlas sampled when @p font is drawn as filled glyphs at @p pixelSize.
     * @param font Font returned by @ref SelectFont for the same size.
     * @param pixelSize Character size in screen pixels.
     * @return A mip-mapped twin of @p font when its atlas would be minified, otherwise @p font.
     * @note Fonts keep point filtering for crisp glyphs at and above their native size. Below it,
     * point sampling skips atlas texels, so thin stems and bars disappear depending on the size and
     * position of the label. The twin shares glyph metrics, so layouts stay valid for both fonts.
     * The built-in raylib font is returned unchanged: its glyphs are packed without padding.
     */
    const Font& SelectRasterFont(const Font& font, float pixelSize);

    GlyphStrokeRenderer& StrokeRenderer(const Font& font) noexcept
    {
        return largeFont_.texture.id && font.texture.id == largeFont_.texture.id ? largeStrokes_ : nativeStrokes_;
    }

    /**
     * @brief Returns the number of cached static-text layouts currently retained.
     * @return Number of static-text entries.
     */
    [[nodiscard]] std::size_t StaticEntryCount() const noexcept;

    /**
     * @brief Returns the number of cached time layouts currently retained.
     * @return Number of time entries.
     */
    [[nodiscard]] std::size_t TimeEntryCount() const noexcept;

    /**
     * @brief Returns cumulative cache hit and miss counters.
     * @return Current cache statistics.
     */
    [[nodiscard]] Stats CacheStats() const noexcept;

private:
    /** @brief Unloads the mip-mapped twin texture; the shared glyph tables stay with their owner. */
    void ReleaseMinifiedFont() noexcept;

    GlyphStrokeRenderer nativeStrokes_;
    GlyphStrokeRenderer largeStrokes_;
    std::filesystem::path outlineFontSource_;
    Font largeFont_ {};
    int attemptedAtlasSize_ = 0;
    /** @brief Shares glyphs and rectangles with its source font; only the texture is owned. */
    Font minifiedFont_ {};
    unsigned int minifiedSourceTexture_ = 0U;
    const GlyphInfo* minifiedSourceGlyphs_ = nullptr;
    struct StaticKey
    {
        std::string text {};
        std::size_t fontFingerprint = 0U;
        std::uint32_t fontSizeBits = 0U;
        std::uint32_t letterSpacingBits = 0U;
        Align align = Align::Center;

        [[nodiscard]] bool operator==(const StaticKey& other) const noexcept;
    };

    struct TimeKey
    {
        std::string format {};
        bool utc = false;
        std::time_t second = 0;
        bool hasValueOverride = false;
        TimeValue valueOverride {};
        bool hasStructuredFields = false;
        TimeFieldVisibility structuredFields {};
        std::size_t fontFingerprint = 0U;
        std::uint32_t fontSizeBits = 0U;
        std::uint32_t letterSpacingBits = 0U;
        Align align = Align::Center;

        [[nodiscard]] bool operator==(const TimeKey& other) const noexcept;
    };

    struct StaticKeyHasher
    {
        [[nodiscard]] std::size_t operator()(const StaticKey& key) const noexcept;
    };

    struct TimeKeyHasher
    {
        [[nodiscard]] std::size_t operator()(const TimeKey& key) const noexcept;
    };

    struct Entry
    {
        std::size_t lastUseSerial = 0U;
        CachedTextLayout layout {};
    };

    static Vector2 MeasureTextWithRaylib(std::string_view text,
                                         const Font& font,
                                         float fontSize,
                                         float letterSpacing);
    static std::string FormatTimeWithStrftime(const TimeGeometry& geometry, std::time_t second);
    static CachedTextLayout BuildLayout(std::string text,
                                        const Font& font,
                                        float fontSize,
                                        float letterSpacing,
                                        Align align,
                                        MeasureTextCallback measureText);

    template <typename Map>
    static void EvictLeastRecentlyUsed(Map& entries) noexcept;

    MeasureTextCallback measureText_ = nullptr;
    FormatTimeCallback formatTime_ = nullptr;
    std::unordered_map<StaticKey, Entry, StaticKeyHasher> staticEntries_ {};
    std::unordered_map<TimeKey, Entry, TimeKeyHasher> timeEntries_ {};
    std::size_t nextUseSerial_ = 1U;
    Stats stats_ {};
};
} // namespace mfd
