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
#include <limits>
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

/** @brief Production probe reading the real filesystem through reusable buffers. */
class DiskAssetFileProbe final : public AssetFileProbe
{
public:
    DiskAssetFileProbe();

    [[nodiscard]] AssetFileMetadata ReadMetadata(const std::filesystem::path& file) override;
    [[nodiscard]] AssetFingerprint Fingerprint(const std::filesystem::path& file, std::uintmax_t maxBytes) override;

private:
    /** @brief Receives the content blocks that are hashed. */
    std::vector<char> buffer_;
    /**
     * @brief Handed to each file stream before it opens, so that opening a file allocates no stream buffer
     * where the standard library honours it (libstdc++ does; others may ignore it, harmlessly).
     */
    std::vector<char> streamBuffer_;
};

/**
 * @brief Upper bounds of the filesystem work done by one surveillance cycle; values below one behave as one.
 *
 * @details Content reads come from two separate pools, so that neither can starve the other.
 * - Verification (files whose metadata did not change) is paid from a byte credit that nothing else
 *   spends: each cycle adds @ref maxFingerprintBytes to it, every verification read spends the bytes it
 *   hashed, and a file is read only when the credit covers its size. The credit is capped at
 *   `maxFingerprintBytes + kMaxFingerprintedAssetBytes`, so verification averages at most
 *   @ref maxFingerprintBytes per cycle and a file of the largest fingerprinted size waits at most
 *   `ceil(kMaxFingerprintedAssetBytes / maxFingerprintBytes)` cycles.
 * - New baselines (files armed without a revision, files whose metadata just changed) are paid from
 *   @ref maxBaselineBytes, granted afresh each cycle and never carried over.
 *
 * One cycle therefore hashes at most `maxBaselineBytes + maxFingerprintBytes + kMaxFingerprintedAssetBytes`.
 *
 * Guarantee, for at most N fingerprinted files holding at most S bytes, a file budget F and a byte budget B:
 * every file's content is verified again within `ceil(N / F) + ceil((S + kMaxFingerprintedAssetBytes) / B) + 3`
 * cycles not cut short by an interruption, whatever the other files do: changes, baselines and re-arms do not
 * spend the verification credit, and both sweeps keep their position across a re-arm. An edit that keeps
 * size and timestamp is reported within that many cycles. Typical, not guaranteed: when F files fit in B
 * bytes (files under 8 KiB on average with the defaults) the file budget sets the pace, about `N / F` cycles.
 */
struct AssetScanBudget
{
    /**
     * @brief Metadata reads (existence, timestamp, size) per cycle.
     * @note About one microsecond per file on a warm cache, against eight for a content read of a few
     * kilobytes, so the whole collection of a typical project is checked on every cycle. One extra metadata
     * read follows each content change detected without a metadata change.
     */
    std::size_t maxMetadataReads = 2048U;
    /** @brief Content reads per cycle that verify files whose metadata did not change. */
    std::size_t maxFingerprintFiles = 64U;
    /** @brief Bytes of content credited per cycle to the verification, see the class description. */
    std::uintmax_t maxFingerprintBytes = 512U * 1024U;
    /**
     * @brief Bytes hashed per cycle to take new content baselines, see the class description.
     * @note Values below kMaxFingerprintedAssetBytes behave as that value, so every cycle can baseline at
     * least one file of any fingerprinted size: the baseline completes after a bounded number of cycles.
     */
    std::uintmax_t maxBaselineBytes = kMaxFingerprintedAssetBytes;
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
    /**
     * @brief Number of this cycle, starting at one. A change reported by a cycle is delivered to the editor
     * once that report has been collected; see @ref AssetFileSurveillance::Rearm.
     */
    std::uint64_t cycle = 0;
};

/** @brief Returns @p files lexically normalized, sorted and without duplicates. Performs no I/O. */
[[nodiscard]] std::vector<std::filesystem::path> NormalizeWatchedFiles(std::vector<std::filesystem::path> files);

/**
 * @brief Normalizes @p files like @ref NormalizeWatchedFiles, in place. Performs no I/O.
 * @note When it throws (out of memory), @p files still holds every file, some of them already normalized.
 */
void NormalizeWatchedFilesInPlace(std::vector<std::filesystem::path>& files);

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
 * @details Each cycle first sweeps inexpensive metadata (existence, timestamp, size), then verifies a few
 * content fingerprints so an edit that keeps timestamp and size is still detected. Both sweeps are
 * round-robin and keep their position across a rearm: a collection larger than one budget is covered over
 * several cycles, and frequent saves do not restart the verification from the first file. Verification
 * runs in every cycle; a file whose content was already read in the cycle counts as verified.
 *
 * A file without a supplied revision takes its baseline, metadata and content together, the first time the
 * metadata sweep reaches it; @ref BaselinePending stays `true` until every such file has one. A file whose
 * metadata changed takes its new content baseline in the same cycle when the baseline allowance covers it,
 * and otherwise when the verification sweep reaches it. Supplied revisions are never replaced by what the disk
 * holds: their metadata is compared from the first cycle and their content when the verification sweep
 * reaches them, so an edit between a load/save and that moment is reported, not adopted. The same holds for
 * the reference a rearm keeps for a file still watched without a revision (see @ref Rearm).
 *
 * @note Not thread-safe: one thread owns the instance. Only the interruption flag is shared.
 */
class AssetFileSurveillance
{
public:
    /** @param probe Filesystem boundary; must outlive this object. */
    explicit AssetFileSurveillance(AssetFileProbe& probe) noexcept;

    /**
     * @brief Replaces the tracked set. Each file's reference comes, in this order, from its supplied revision,
     * from the reference this surveillance already holds for the same path, or from its first observation.
     * @param revisions Revisions captured by successful authoring I/O; they always win.
     * @param files Result of @ref NormalizeWatchedFiles (sorted: the references kept are found in one merge
     * pass, and both sweeps resume at the first file that does not precede the one they were about to read);
     * consumed on success, left untouched when the call throws.
     * @param deliveredThroughCycle Last cycle whose reported changes the editor has collected. A file kept
     * without a revision whose reference was adopted from a change in a later cycle carries a change the
     * editor never saw: the next cycle reports a change again, so that no edit is adopted silently.
     * @note A kept reference is never older than what the surveillance last observed, so an edit made before
     * the rearm is still compared with the reference from before the edit.
     */
    void Rearm(std::vector<std::filesystem::path>&& files, const mfd::AssetFileRevisions& revisions = {},
               std::uint64_t deliveredThroughCycle = (std::numeric_limits<std::uint64_t>::max)());

    /**
     * @brief Runs one bounded cycle of filesystem work.
     * @param budget Bounds of this cycle.
     * @param interrupted Polled between files; when set the cycle returns early.
     * @return The changes detected and the work performed by this cycle.
     */
    [[nodiscard]] AssetScanReport RunCycle(const AssetScanBudget& budget, const std::atomic<bool>& interrupted);

    /** @brief Returns whether some file armed without a supplied revision still lacks its baseline. */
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
        /** @brief Number of the last cycle that read the content; zero when never read. */
        std::uint64_t contentReadCycle = 0;
        /** @brief Number of the last cycle that adopted a detected change as the reference; zero when none. */
        std::uint64_t changedCycle = 0;
        /** @brief `false` until the first observation after a rearm of a file armed without a revision. */
        bool baselined = false;
    };

    /**
     * @brief Checks the metadata of the next files; takes the baselines still missing, metadata and content.
     * @param baselineAllowance Bytes this cycle may still hash for new baselines; spent by the reads.
     */
    void SweepMetadata(const AssetScanBudget& budget, const std::atomic<bool>& interrupted,
                       std::uintmax_t& baselineAllowance, AssetScanReport& report);
    /** @brief Compares the content of the next files whose metadata did not change, within the budget. */
    void SweepFingerprints(const AssetScanBudget& budget, const std::atomic<bool>& interrupted,
                           AssetScanReport& report);
    /** @brief Adds one cycle of byte credit, up to `bytesPerCycle + kMaxFingerprintedAssetBytes`. */
    void GrantFingerprintCredit(std::uintmax_t bytesPerCycle) noexcept;
    /**
     * @brief Hashes the file within @p pool, spends the bytes hashed from it and accounts the read.
     * @param pool The verification credit or the baseline allowance of this cycle.
     */
    [[nodiscard]] AssetFingerprint ReadFingerprint(WatchedFile& file, std::uintmax_t& pool, AssetScanReport& report);
    /** @brief Adopts the content of @p file when the allowance covers it; otherwise leaves it to the verification. */
    void TakeFingerprintBaseline(WatchedFile& file, std::uintmax_t& baselineAllowance, AssetScanReport& report);
    /** @brief Hashes @p file and reports a change when its content differs from the baseline. */
    void CompareFingerprint(WatchedFile& file, AssetScanReport& report);
    /**
     * @brief Returns the baselined entry of @p path in the current set, or `nullptr`.
     * @param position Merge position in the current set, advanced past every entry that precedes @p path;
     * successive calls must come in sorted order.
     */
    [[nodiscard]] const WatchedFile* KeptReference(const std::filesystem::path& path,
                                                   std::size_t& position) const noexcept;
    /**
     * @brief Returns the position in the current set of the first file that does not precede the file at
     * @p cursor in @p previous; zero when there is none.
     */
    [[nodiscard]] std::size_t ResumePosition(const std::vector<WatchedFile>& previous,
                                             std::size_t cursor) const noexcept;

    AssetFileProbe& probe_;
    std::vector<WatchedFile> files_;
    std::size_t metadataCursor_ = 0;
    std::size_t fingerprintCursor_ = 0;
    /** @brief Files armed without a supplied revision that still await their first observation. */
    std::size_t metadataBaselineRemaining_ = 0;
    /** @brief Bytes that verification reads may still hash, see @ref AssetScanBudget. Kept across rearms. */
    std::uintmax_t fingerprintCredit_ = 0;
    /** @brief Number of the running cycle, starting at one. */
    std::uint64_t cycle_ = 0;
    /** @brief Set by a rearm that kept an undelivered change; the next cycle reports a change and clears it. */
    bool undeliveredChangeKept_ = false;
};
} // namespace editor::internal
