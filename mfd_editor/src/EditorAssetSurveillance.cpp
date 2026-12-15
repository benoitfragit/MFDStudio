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
#include <system_error>
#include <utility>

namespace editor::internal
{
namespace
{
constexpr std::size_t kReadBufferBytes = 64U * 1024U;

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

} // namespace

DiskAssetFileProbe::DiskAssetFileProbe() : buffer_(kReadBufferBytes)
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
    std::ifstream input(file, std::ios::binary);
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
    for (std::filesystem::path& file : files)
    {
        file = file.lexically_normal();
    }

    std::sort(files.begin(), files.end());
    files.erase(std::unique(files.begin(), files.end()), files.end());
    return files;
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
                                 const mfd::AssetFileRevisions& revisions)
{
    std::vector<WatchedFile> armed;
    armed.reserve(files.size());
    std::size_t metadataPending = 0;
    for (std::filesystem::path& file : files)
    {
        armed.emplace_back();
        WatchedFile& watched = armed.back();
        const auto revision = revisions.find(file);
        if (revision != revisions.end())
        {
            watched.metadata = {true, revision->second.writeTime, revision->second.size, true};
            watched.fingerprint = revision->second.fingerprint;
            watched.baselined = true;
        }
        else
        {
            ++metadataPending;
        }
        watched.path = std::move(file);
    }

    files.clear();
    files_.swap(armed);
    metadataCursor_ = 0;
    fingerprintCursor_ = 0;
    metadataBaselineRemaining_ = metadataPending;
    fingerprintBaselineRemaining_ = files_.size();
}

AssetScanReport AssetFileSurveillance::RunCycle(const AssetScanBudget& budget, const std::atomic<bool>& interrupted)
{
    AssetScanReport report;
    if (files_.empty())
    {
        return report;
    }

    // A zero budget would make no progress and keep the baseline pending forever.
    AssetScanBudget effective = budget;
    effective.maxFiles = (std::max)(effective.maxFiles, std::size_t {1});
    SweepMetadata(effective, interrupted, report);
    if (!report.interrupted)
    {
        SweepFingerprints(effective, interrupted, report);
    }

    return report;
}

bool AssetFileSurveillance::BaselinePending() const noexcept
{
    return metadataBaselineRemaining_ > 0U || fingerprintBaselineRemaining_ > 0U;
}

std::size_t AssetFileSurveillance::WatchedCount() const noexcept
{
    return files_.size();
}

void AssetFileSurveillance::SweepMetadata(const AssetScanBudget& budget, const std::atomic<bool>& interrupted,
                                          AssetScanReport& report)
{
    const std::size_t count = (std::min)(budget.maxFiles, files_.size());
    for (std::size_t visited = 0; visited < count; ++visited)
    {
        if (interrupted.load(std::memory_order_relaxed))
        {
            report.interrupted = true;
            return;
        }

        WatchedFile& file = files_[metadataCursor_];
        metadataCursor_ = (metadataCursor_ + 1U) % files_.size();
        const AssetFileMetadata current = probe_.ReadMetadata(file.path);
        ++report.metadataReads;
        if (!file.baselined)
        {
            file.metadata = current;
            file.baselined = true;
            --metadataBaselineRemaining_;
            continue;
        }

        if (MetadataDiffers(file.metadata, current))
        {
            // The content now belongs to the new baseline: its fingerprint is retaken, not compared.
            file.metadata = current;
            file.fingerprint.reset();
            report.changed = true;
        }
    }
}

void AssetFileSurveillance::SweepFingerprints(const AssetScanBudget& budget, const std::atomic<bool>& interrupted,
                                              AssetScanReport& report)
{
    for (std::size_t visited = 0; visited < files_.size(); ++visited)
    {
        if (interrupted.load(std::memory_order_relaxed))
        {
            report.interrupted = true;
            return;
        }

        WatchedFile& file = files_[fingerprintCursor_];
        if (!file.baselined || report.filesFingerprinted >= budget.maxFiles)
        {
            // Either the metadata sweep has not reached this file yet or the cycle is full: resume here.
            return;
        }

        if (IsFingerprintable(file.metadata))
        {
            const bool firstOfCycle = report.filesFingerprinted == 0U;
            const std::uintmax_t remaining =
                budget.maxFingerprintBytes - (std::min)(report.bytesFingerprinted, budget.maxFingerprintBytes);
            if (!firstOfCycle && file.metadata.size > remaining)
            {
                return;
            }

            // The first file of a cycle may use the whole per-file limit so a large file cannot starve.
            const std::uintmax_t limit =
                firstOfCycle ? kMaxFingerprintedAssetBytes : (std::min)(kMaxFingerprintedAssetBytes, remaining);
            CompareFingerprint(file, limit, report);
        }

        fingerprintCursor_ = (fingerprintCursor_ + 1U) % files_.size();
        if (fingerprintBaselineRemaining_ > 0U)
        {
            --fingerprintBaselineRemaining_;
        }
    }
}

void AssetFileSurveillance::CompareFingerprint(WatchedFile& file, const std::uintmax_t maxBytes,
                                               AssetScanReport& report)
{
    const AssetFingerprint current = probe_.Fingerprint(file.path, maxBytes);
    ++report.filesFingerprinted;
    report.bytesFingerprinted += current.bytesHashed;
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
    ++report.metadataReads;
    report.changed = true;
}
} // namespace editor::internal
