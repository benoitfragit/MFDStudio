/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
#pragma once

/** @file @brief Internal, thread-free file surveillance driven in bounded cycles by EditorAssetWatcher. */

#include "EditorAssetWatcher.h"

#include <atomic>
#include <optional>

namespace editor::internal
{
/** @brief Existence, timestamp and size of one file; the size is zero when it cannot be read. */
struct AssetFileMetadata
{
    bool present = false;
    std::filesystem::file_time_type writeTime {};
    std::uintmax_t size = 0;
};

/** @brief Filesystem boundary of the surveillance, replaced only by deterministic tests. */
class AssetFileProbe
{
public:
    virtual ~AssetFileProbe() = default;

    /** @brief Reads existence, timestamp and size without opening the file content. */
    [[nodiscard]] virtual AssetFileMetadata ReadMetadata(const std::filesystem::path& file) = 0;

    /**
     * @brief Hashes the file content.
     * @return Empty when the file is unreadable right now or holds more than @p maxBytes; that bound is
     * enforced while reading, so a file growing after its size was observed is never read further.
     */
    [[nodiscard]] virtual std::optional<std::uint64_t> Fingerprint(const std::filesystem::path& file,
                                                                   std::uintmax_t maxBytes) = 0;
};

/** @brief Returns the production probe reading the real filesystem. */
[[nodiscard]] std::unique_ptr<AssetFileProbe> MakeDiskAssetFileProbe();

/**
 * @brief Tracks a set of files and detects external changes in bounded cycles.
 *
 * @details A cycle sweeps inexpensive metadata, then spends a byte budget on content fingerprints so an
 * edit keeping timestamp and size is still detected. Both sweeps are round-robin: a collection larger
 * than one budget is covered over several cycles. The first observation of a file after @ref Rearm is its
 * baseline and never reports a change.
 * @note Not thread-safe: one thread owns the instance; only the interruption flag is shared.
 */
class AssetFileSurveillance
{
public:
    /** @brief Metadata reads and content reads per cycle. */
    static constexpr std::size_t kMaxFilesPerCycle = 512U;
    /** @brief Bytes hashed per cycle; one whole file is always allowed so a large file cannot starve. */
    static constexpr std::uintmax_t kMaxFingerprintBytesPerCycle = 2U * EditorAssetWatcher::kMaxFingerprintedBytes;

    /** @param probe Filesystem boundary; must outlive this object. */
    explicit AssetFileSurveillance(AssetFileProbe& probe) noexcept : probe_(probe) {}

    /** @brief Replaces the tracked set with @p files (distinct paths), consumed unless the call throws. */
    void Rearm(std::vector<std::filesystem::path>& files);

    /**
     * @brief Runs one bounded cycle of filesystem work.
     * @param interrupted Polled between files; when set the cycle returns early.
     * @return `true` when a file changed since its baseline; that file has been re-baselined.
     */
    [[nodiscard]] bool RunCycle(const std::atomic<bool>& interrupted);

    /** @brief Returns whether some file still lacks its first observation since the rearm. */
    [[nodiscard]] bool BaselinePending() const noexcept { return baselineRemaining_ > 0U; }

private:
    struct WatchedFile
    {
        std::filesystem::path path;
        AssetFileMetadata metadata;
        /** @brief Baseline content hash; empty until the content could be read within the limit. */
        std::optional<std::uint64_t> fingerprint;
        bool baselined = false;
    };

    [[nodiscard]] bool SweepMetadata(const std::atomic<bool>& interrupted);
    [[nodiscard]] bool SweepFingerprints(const std::atomic<bool>& interrupted);

    AssetFileProbe& probe_;
    std::vector<WatchedFile> files_;
    std::size_t metadataCursor_ = 0;
    std::size_t fingerprintCursor_ = 0;
    /** @brief Files the fingerprint sweep has not passed yet since the rearm. */
    std::size_t baselineRemaining_ = 0;
};
} // namespace editor::internal
