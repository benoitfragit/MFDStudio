/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
/**
 * @file
 * @brief Implementation for the bounded asset file surveillance.
 */

#include "internal/EditorAssetSurveillance.h"

#include <algorithm>
#include <fstream>
#include <limits>
#include <system_error>
#include <utility>

namespace editor::internal
{
namespace
{
constexpr std::size_t kReadBufferBytes = 64U * 1024U;
/** @brief Buffer of the file stream itself; the 64 KiB reads into the hashing buffer bypass it. */
constexpr std::size_t kStreamBufferBytes = 4U * 1024U;

/** @brief Compares two observations of one file; content is compared separately. */
bool MetadataDiffers(const AssetFileMetadata& baseline, const AssetFileMetadata& current) noexcept
{
    if (baseline.present != current.present)
    {
        return true;
    }
    if (!current.present)
    {
        return false;
    }

    return baseline.writeTime != current.writeTime || baseline.size != current.size;
}

/** @brief Returns whether the content of a file in this state is compared at all. */
bool IsFingerprintable(const AssetFileMetadata& metadata) noexcept
{
    return metadata.present && metadata.sizeKnown && metadata.size <= kMaxFingerprintedAssetBytes;
}

/**
 * @brief Returns @p budget with every bound raised to at least one, and the baseline allowance to at least
 * one file of the largest fingerprinted size, so that every cycle makes progress.
 */
AssetScanBudget EffectiveBudget(const AssetScanBudget& budget) noexcept
{
    AssetScanBudget effective = budget;
    effective.maxMetadataReads = (std::max)(effective.maxMetadataReads, std::size_t {1});
    effective.maxFingerprintFiles = (std::max)(effective.maxFingerprintFiles, std::size_t {1});
    effective.maxFingerprintBytes = (std::max)(effective.maxFingerprintBytes, std::uintmax_t {1});
    effective.maxBaselineBytes = (std::max)(effective.maxBaselineBytes, kMaxFingerprintedAssetBytes);
    return effective;
}

/** @brief Returns whether a file in this state is compared on content and @p available bytes cover it. */
bool FitsIn(const AssetFileMetadata& metadata, const std::uintmax_t available) noexcept
{
    return IsFingerprintable(metadata) && metadata.size <= available;
}

} // namespace

DiskAssetFileProbe::DiskAssetFileProbe() : buffer_(kReadBufferBytes), streamBuffer_(kStreamBufferBytes)
{
}

AssetFileMetadata DiskAssetFileProbe::ReadMetadata(const std::filesystem::path& file)
{
    AssetFileMetadata metadata;
    std::error_code error;
    const std::filesystem::file_time_type writeTime = std::filesystem::last_write_time(file, error);
    if (error)
    {
        return metadata;
    }

    metadata.present = true;
    metadata.writeTime = writeTime;
    const std::uintmax_t size = std::filesystem::file_size(file, error);
    if (error)
    {
        return metadata;
    }

    metadata.size = size;
    metadata.sizeKnown = true;
    return metadata;
}

AssetFingerprint DiskAssetFileProbe::Fingerprint(const std::filesystem::path& file, const std::uintmax_t maxBytes)
{
    AssetFingerprint fingerprint;
    std::ifstream input;
    // Set before opening: the stream then uses this buffer instead of allocating one for every file.
    input.rdbuf()->pubsetbuf(streamBuffer_.data(), static_cast<std::streamsize>(streamBuffer_.size()));
    input.open(file, std::ios::binary);
    if (!input.is_open())
    {
        return fingerprint;
    }

    std::uint64_t hash = mfd::detail::kAssetFingerprintOffsetBasis;
    while (input)
    {
        // One byte past the limit is requested so growth beyond it is noticed without being hashed.
        const std::uintmax_t remaining = maxBytes - fingerprint.bytesHashed;
        const std::size_t request =
            remaining < buffer_.size() ? static_cast<std::size_t>(remaining) + 1U : buffer_.size();
        input.read(buffer_.data(), static_cast<std::streamsize>(request));
        const std::size_t count = static_cast<std::size_t>(input.gcount());
        if (count > remaining)
        {
            fingerprint.status = AssetFingerprintStatus::LimitExceeded;
            return fingerprint;
        }

        hash = mfd::detail::AppendAssetFingerprint(hash, std::string_view(buffer_.data(), count));
        fingerprint.bytesHashed += count;
    }

    if (input.bad())
    {
        return fingerprint;
    }

    fingerprint.status = AssetFingerprintStatus::Hashed;
    fingerprint.hash = hash;
    return fingerprint;
}

std::vector<std::filesystem::path> NormalizeWatchedFiles(std::vector<std::filesystem::path> files)
{
    NormalizeWatchedFilesInPlace(files);
    return files;
}

void NormalizeWatchedFilesInPlace(std::vector<std::filesystem::path>& files)
{
    for (std::filesystem::path& file : files)
    {
        file = file.lexically_normal();
    }

    // The editor hands over sets that are usually sorted already: one linear check then saves the sort,
    // which costs about twice the normalization at 10,000 paths.
    if (!std::is_sorted(files.begin(), files.end()))
    {
        std::sort(files.begin(), files.end());
    }
    files.erase(std::unique(files.begin(), files.end()), files.end());
}

std::vector<std::filesystem::path> MergeWatchedAssetRevisions(mfd::AssetFileRevisions& known,
                                                              mfd::AssetFileRevisions captured,
                                                              std::vector<std::filesystem::path> watchedFiles,
                                                              const bool replaceDocument)
{
    if (replaceDocument)
    {
        // Keep the actual loader inputs watched even if the file layout discovered afterwards missed one.
        watchedFiles.reserve(watchedFiles.size() + captured.size());
        for (const auto& entry : captured)
        {
            watchedFiles.push_back(entry.first);
        }
        known = std::move(captured);
    }
    else
    {
        // A save or a rename updates only the files it wrote, not the other loaded JSON assets.
        for (auto& entry : captured)
        {
            known.insert_or_assign(entry.first, std::move(entry.second));
        }
    }

    watchedFiles = NormalizeWatchedFiles(std::move(watchedFiles));
    for (auto revision = known.begin(); revision != known.end();)
    {
        if (std::binary_search(watchedFiles.begin(), watchedFiles.end(), revision->first))
        {
            ++revision;
        }
        else
        {
            revision = known.erase(revision);
        }
    }

    return watchedFiles;
}

void ForgetAssetRevisionsAfterReportedChange(mfd::AssetFileRevisions& known) noexcept
{
    known.clear();
}

AssetFileSurveillance::AssetFileSurveillance(AssetFileProbe& probe) noexcept : probe_(probe)
{
}

void AssetFileSurveillance::Rearm(std::vector<std::filesystem::path>&& files,
                                 const mfd::AssetFileRevisions& revisions, const std::uint64_t deliveredThroughCycle)
{
    std::vector<WatchedFile> armed;
    armed.reserve(files.size());
    std::size_t metadataPending = 0;
    std::size_t mergePosition = 0;
    bool undeliveredChangeKept = false;
    for (std::filesystem::path& file : files)
    {
        armed.emplace_back();
        WatchedFile& watched = armed.back();
        const auto revision = revisions.find(file);
        const WatchedFile* const kept = KeptReference(file, mergePosition);
        if (revision != revisions.end())
        {
            watched.metadata = {true, revision->second.writeTime, revision->second.size, true};
            watched.fingerprint = revision->second.fingerprint;
            watched.baselined = true;
        }
        else if (kept != nullptr)
        {
            // Still the reference to compare with: taking the disk now would adopt an edit made meanwhile.
            watched.metadata = kept->metadata;
            watched.fingerprint = kept->fingerprint;
            watched.changedCycle = kept->changedCycle;
            watched.baselined = true;
            undeliveredChangeKept = undeliveredChangeKept || kept->changedCycle > deliveredThroughCycle;
        }
        else
        {
            ++metadataPending;
        }
        watched.path = std::move(file);
    }

    files.clear();
    files_.swap(armed);
    // `armed` now holds the previous set. Resuming where both sweeps stood, instead of at the first file,
    // keeps every file verified within the documented bound however often the editor saves.
    metadataCursor_ = ResumePosition(armed, metadataCursor_);
    fingerprintCursor_ = ResumePosition(armed, fingerprintCursor_);
    metadataBaselineRemaining_ = metadataPending;
    undeliveredChangeKept_ = undeliveredChangeKept;
}

AssetScanReport AssetFileSurveillance::RunCycle(const AssetScanBudget& budget, const std::atomic<bool>& interrupted)
{
    AssetScanReport report;
    if (files_.empty())
    {
        return report;
    }

    // A zero budget would make no progress and keep the baseline pending forever.
    const AssetScanBudget effective = EffectiveBudget(budget);
    ++cycle_;
    report.cycle = cycle_;
    if (undeliveredChangeKept_)
    {
        // A change adopted before the rearm never reached the editor: report it now, once.
        report.changed = true;
        undeliveredChangeKept_ = false;
    }
    GrantFingerprintCredit(effective.maxFingerprintBytes);
    // Baselines have their own allowance: however often the editor re-arms, and whatever size its files
    // without a revision have, they never spend the credit the verification below is waiting for.
    std::uintmax_t baselineAllowance = effective.maxBaselineBytes;
    SweepMetadata(effective, interrupted, baselineAllowance, report);
    if (!report.interrupted)
    {
        SweepFingerprints(effective, interrupted, report);
    }

    return report;
}

bool AssetFileSurveillance::BaselinePending() const noexcept
{
    return metadataBaselineRemaining_ > 0U;
}

std::size_t AssetFileSurveillance::WatchedCount() const noexcept
{
    return files_.size();
}

void AssetFileSurveillance::SweepMetadata(const AssetScanBudget& budget, const std::atomic<bool>& interrupted,
                                          std::uintmax_t& baselineAllowance, AssetScanReport& report)
{
    const std::size_t count = (std::min)(budget.maxMetadataReads, files_.size());
    for (std::size_t visited = 0; visited < count; ++visited)
    {
        if (interrupted.load(std::memory_order_relaxed))
        {
            report.interrupted = true;
            return;
        }

        WatchedFile& file = files_[metadataCursor_];
        const AssetFileMetadata current = probe_.ReadMetadata(file.path);
        ++report.metadataReads;
        if (!file.baselined)
        {
            if (IsFingerprintable(current) && !FitsIn(current, baselineAllowance))
            {
                // Metadata and content are baselined together: the next cycle, run at once, resumes here with
                // a fresh allowance, which always covers one file.
                return;
            }

            file.metadata = current;
            file.baselined = true;
            --metadataBaselineRemaining_;
            TakeFingerprintBaseline(file, baselineAllowance, report);
        }
        else if (MetadataDiffers(file.metadata, current))
        {
            // The content now belongs to the new baseline: its fingerprint is retaken, not compared. Taken
            // now when the allowance covers it, otherwise when the verification sweep reaches the file.
            file.metadata = current;
            file.fingerprint.reset();
            file.changedCycle = cycle_;
            report.changed = true;
            TakeFingerprintBaseline(file, baselineAllowance, report);
        }

        metadataCursor_ = (metadataCursor_ + 1U) % files_.size();
    }
}

void AssetFileSurveillance::SweepFingerprints(const AssetScanBudget& budget, const std::atomic<bool>& interrupted,
                                              AssetScanReport& report)
{
    std::size_t verified = 0;
    for (std::size_t visited = 0; visited < files_.size() && verified < budget.maxFingerprintFiles; ++visited)
    {
        if (interrupted.load(std::memory_order_relaxed))
        {
            report.interrupted = true;
            return;
        }

        WatchedFile& file = files_[fingerprintCursor_];
        // A file whose content this cycle already read, to baseline it, counts as verified.
        if (IsFingerprintable(file.metadata) && file.contentReadCycle != cycle_)
        {
            if (!FitsIn(file.metadata, fingerprintCredit_))
            {
                // Only verification spends the credit, which grows every cycle up to more than the largest
                // fingerprinted file: this file is read after a bounded wait, and the sweep resumes here.
                return;
            }

            CompareFingerprint(file, report);
            ++verified;
        }

        fingerprintCursor_ = (fingerprintCursor_ + 1U) % files_.size();
    }
}

void AssetFileSurveillance::GrantFingerprintCredit(const std::uintmax_t bytesPerCycle) noexcept
{
    constexpr std::uintmax_t kLargest = (std::numeric_limits<std::uintmax_t>::max)();
    const std::uintmax_t cap = bytesPerCycle > kLargest - kMaxFingerprintedAssetBytes
                                   ? kLargest
                                   : bytesPerCycle + kMaxFingerprintedAssetBytes;
    if (fingerprintCredit_ >= cap || cap - fingerprintCredit_ < bytesPerCycle)
    {
        fingerprintCredit_ = cap;
    }
    else
    {
        fingerprintCredit_ += bytesPerCycle;
    }
}

AssetFingerprint AssetFileSurveillance::ReadFingerprint(WatchedFile& file, std::uintmax_t& pool,
                                                       AssetScanReport& report)
{
    // The pool bounds the read itself: a file that grew past it since its size was read is not hashed.
    const std::uintmax_t limit = (std::min)(kMaxFingerprintedAssetBytes, pool);
    const AssetFingerprint current = probe_.Fingerprint(file.path, limit);
    file.contentReadCycle = cycle_;
    ++report.filesFingerprinted;
    report.bytesFingerprinted += current.bytesHashed;
    pool -= (std::min)(current.bytesHashed, pool);
    return current;
}

void AssetFileSurveillance::TakeFingerprintBaseline(WatchedFile& file, std::uintmax_t& baselineAllowance,
                                                    AssetScanReport& report)
{
    if (!FitsIn(file.metadata, baselineAllowance))
    {
        // Not compared on content, or not in this cycle: the verification sweep adopts the content when it
        // reaches it.
        return;
    }

    const AssetFingerprint current = ReadFingerprint(file, baselineAllowance, report);
    if (current.status == AssetFingerprintStatus::Hashed)
    {
        file.fingerprint = current.hash;
    }
}

void AssetFileSurveillance::CompareFingerprint(WatchedFile& file, AssetScanReport& report)
{
    const AssetFingerprint current = ReadFingerprint(file, fingerprintCredit_, report);
    if (current.status != AssetFingerprintStatus::Hashed)
    {
        // Locked right now, or grown past the limit since its size was read: the baseline is kept and
        // compared on a later cycle, while the metadata sweep reports any growth.
        return;
    }

    if (!file.fingerprint.has_value())
    {
        file.fingerprint = current.hash;
        return;
    }
    if (*file.fingerprint == current.hash)
    {
        return;
    }

    // The edit usually moved the timestamp too: adopting it now reports one edit exactly once.
    file.fingerprint = current.hash;
    file.metadata = probe_.ReadMetadata(file.path);
    file.changedCycle = cycle_;
    ++report.metadataReads;
    report.changed = true;
}

const AssetFileSurveillance::WatchedFile* AssetFileSurveillance::KeptReference(const std::filesystem::path& path,
                                                                             std::size_t& position) const noexcept
{
    while (position < files_.size() && files_[position].path < path)
    {
        ++position;
    }
    if (position < files_.size() && files_[position].path == path && files_[position].baselined)
    {
        return &files_[position];
    }

    return nullptr;
}

std::size_t AssetFileSurveillance::ResumePosition(const std::vector<WatchedFile>& previous,
                                                  const std::size_t cursor) const noexcept
{
    if (cursor >= previous.size())
    {
        return 0U;
    }

    const auto resume = std::lower_bound(files_.begin(), files_.end(), previous[cursor].path,
                                         [](const WatchedFile& file, const std::filesystem::path& path) noexcept
                                         { return file.path < path; });
    return resume == files_.end() ? 0U : static_cast<std::size_t>(resume - files_.begin());
}
} // namespace editor::internal
