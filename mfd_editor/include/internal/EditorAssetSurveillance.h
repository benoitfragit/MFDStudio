/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
#pragma once

/** @file @brief Internal, thread-free file surveillance state driven in bounded cycles by EditorAssetWatcher. */

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <vector>

#include "mfd/io/AssetFileRevision.h"

namespace editor::internal
{
/** @brief Largest file whose content is compared when its metadata did not change. */
constexpr std::uintmax_t kMaxFingerprintedAssetBytes = mfd::kMaxAssetFingerprintBytes;

/** @brief Existence, timestamp and size of one file, read without opening its content. */
struct AssetFileMetadata
{
    /** @brief `false` when the timestamp cannot be read: the file is missing or unreachable. */
    bool present = false;
    std::filesystem::file_time_type writeTime {};
    /** @brief Zero when @ref sizeKnown is `false`. */
    std::uintmax_t size = 0;
    /** @brief `false` when the file exists but its size cannot be read; its content is then not compared. */
    bool sizeKnown = false;
};

/** @brief Outcome of one bounded content read. */
enum class AssetFingerprintStatus
{
    Hashed,
    /** @brief The file cannot be opened or read right now (locked, permission, transient I/O error). */
    Unreadable,
    /** @brief The file holds more bytes than the limit given to the read. */
    LimitExceeded
};

/** @brief Content hash of one file together with the bytes it cost. */
struct AssetFingerprint
{
    AssetFingerprintStatus status = AssetFingerprintStatus::Unreadable;
    /** @brief 64-bit FNV-1a of the content; meaningful only when @ref status is `Hashed`. */
    std::uint64_t hash = 0;
    /** @brief Bytes hashed by this read, never more than the limit it was given. */
    std::uintmax_t bytesHashed = 0;
};

/**
 * @brief Filesystem boundary of the surveillance, replaced only by deterministic tests.
 * @note Called from the single thread that drives the surveillance, never concurrently.
 */
class AssetFileProbe
{
public:
    AssetFileProbe() = default;
    virtual ~AssetFileProbe() = default;
    AssetFileProbe(const AssetFileProbe&) = delete;
    AssetFileProbe& operator=(const AssetFileProbe&) = delete;

    /** @brief Reads existence, timestamp and size without opening the file content. */
    [[nodiscard]] virtual AssetFileMetadata ReadMetadata(const std::filesystem::path& file) = 0;

    /**
     * @brief Hashes the file content, reading at most @p maxBytes of it.
     * @param maxBytes Hard read bound, enforced while reading: a file that grew past it after its size
     * was observed yields `LimitExceeded` instead of an unbounded read.
     */
    [[nodiscard]] virtual AssetFingerprint Fingerprint(const std::filesystem::path& file, std::uintmax_t maxBytes) = 0;
};

/** @brief Production probe reading the real filesystem through one reusable buffer. */
class DiskAssetFileProbe final : public AssetFileProbe
{
public:
    DiskAssetFileProbe();

    [[nodiscard]] AssetFileMetadata ReadMetadata(const std::filesystem::path& file) override;
    [[nodiscard]] AssetFingerprint Fingerprint(const std::filesystem::path& file, std::uintmax_t maxBytes) override;

private:
    std::vector<char> buffer_;
};

/** @brief Upper bounds of the filesystem work done by one surveillance cycle. */
struct AssetScanBudget
{
    /**
     * @brief Metadata reads and content reads per cycle; values below one behave as one.
     * @note One extra metadata read follows each detected content change.
     */
    std::size_t maxFiles = 512U;
    /** @brief Bytes hashed per cycle. One whole file is always allowed so a large file cannot starve. */
    std::uintmax_t maxFingerprintBytes = 2U * kMaxFingerprintedAssetBytes;
};

/** @brief What one surveillance cycle observed and how much filesystem work it cost. */
struct AssetScanReport
{
    /** @brief At least one file changed since its baseline; that file has been re-baselined. */
    bool changed = false;
    /** @brief The cycle stopped early on request; its observations so far remain valid. */
    bool interrupted = false;
    std::size_t metadataReads = 0;
    /** @brief Content reads attempted, including unreadable files. */
    std::size_t filesFingerprinted = 0;
    std::uintmax_t bytesFingerprinted = 0;
};

/** @brief Returns @p files lexically normalized, sorted and without duplicates. Performs no I/O. */
[[nodiscard]] std::vector<std::filesystem::path> NormalizeWatchedFiles(std::vector<std::filesystem::path> files);

/**
 * @brief Folds the revisions captured by successful authoring I/O into the ones the editor holds.
 * @param known Revisions the open document is known to match; updated in place.
 * @param captured Revisions of the bytes just parsed by a load, or committed by a save or a global rename.
 * @param watchedFiles Files the open document depends on.
 * @param replaceDocument `true` after a load: @p captured replaces @p known, and its files are watched
 * even when the file layout no longer lists them. `false` after a write: only the written files change
 * and every other known revision is kept.
 * @return The files to watch: lexically normalized, sorted and without duplicates.
 * @post @p known holds no revision of a file that is not returned.
 * @note Owner-thread bookkeeping. Performs no I/O.
 */
[[nodiscard]] std::vector<std::filesystem::path> MergeWatchedAssetRevisions(
    mfd::AssetFileRevisions& known, mfd::AssetFileRevisions captured,
    std::vector<std::filesystem::path> watchedFiles, bool replaceDocument);

/**
 * @brief Forgets the known revisions once the surveillance has reported an external change.
 * @param known Revisions the editor holds; empty on return.
 * @note A report does not say which file changed, and the worker has already adopted the changed file
 * as its baseline. A revision kept past the report would be handed back at the next partial re-arm
 * and the same edit reported again. Files written afterwards get fresh revisions; the others are
 * baselined again by the worker, from the disk, at that re-arm.
 */
void ForgetAssetRevisionsAfterReportedChange(mfd::AssetFileRevisions& known) noexcept;

/**
 * @brief Tracks a set of files and detects external changes in bounded cycles.
 *
 * @details Each cycle first sweeps inexpensive metadata (existence, timestamp, size), then spends a byte
 * budget on content fingerprints so an edit that keeps timestamp and size is still detected. Both sweeps
 * are round-robin: a collection larger than one budget is covered over several cycles. The first
 * observation of a file without a supplied revision is its baseline. Supplied revisions are compared
 * from the first cycle, so an edit between a load/save and that cycle cannot become the baseline.
 *
 * @note Not thread-safe: one thread owns the instance. Only the interruption flag is shared.
 */
class AssetFileSurveillance
{
public:
    /** @param probe Filesystem boundary; must outlive this object. */
    explicit AssetFileSurveillance(AssetFileProbe& probe) noexcept;

    /**
     * @brief Replaces the tracked set, using supplied revisions instead of retaking their baselines.
     * @param revisions Revisions captured by successful authoring I/O.
     * @param files Result of @ref NormalizeWatchedFiles; consumed on success, left untouched when the call throws.
     */
    void Rearm(std::vector<std::filesystem::path>&& files, const mfd::AssetFileRevisions& revisions = {});

    /**
     * @brief Runs one bounded cycle of filesystem work.
     * @param budget Bounds of this cycle.
     * @param interrupted Polled between files; when set the cycle returns early.
     * @return The changes detected and the work performed by this cycle.
     */
    [[nodiscard]] AssetScanReport RunCycle(const AssetScanBudget& budget, const std::atomic<bool>& interrupted);

    /** @brief Returns whether some file still lacks its first metadata or fingerprint observation. */
    [[nodiscard]] bool BaselinePending() const noexcept;

    /** @brief Returns the number of files currently tracked. */
    [[nodiscard]] std::size_t WatchedCount() const noexcept;

private:
    struct WatchedFile
    {
        std::filesystem::path path;
        AssetFileMetadata metadata;
        /** @brief Baseline content hash; empty until the content could be read within the limit. */
        std::optional<std::uint64_t> fingerprint;
        /** @brief `false` until the first metadata observation after a rearm. */
        bool baselined = false;
    };

    void SweepMetadata(const AssetScanBudget& budget, const std::atomic<bool>& interrupted, AssetScanReport& report);
    void SweepFingerprints(const AssetScanBudget& budget, const std::atomic<bool>& interrupted,
                           AssetScanReport& report);
    void CompareFingerprint(WatchedFile& file, std::uintmax_t maxBytes, AssetScanReport& report);

    AssetFileProbe& probe_;
    std::vector<WatchedFile> files_;
    std::size_t metadataCursor_ = 0;
    std::size_t fingerprintCursor_ = 0;
    /** @brief Files still awaiting their first metadata, respectively fingerprint, pass since the rearm. */
    std::size_t metadataBaselineRemaining_ = 0;
    std::size_t fingerprintBaselineRemaining_ = 0;
};
} // namespace editor::internal
