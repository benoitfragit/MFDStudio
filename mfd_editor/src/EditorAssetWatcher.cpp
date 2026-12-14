/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
/**
 * @file
 * @brief Implementation for EditorAssetWatcher: bounded surveillance cycles on one persistent worker.
 */

#include "EditorAssetWatcher.h"

#include "internal/EditorAssetSurveillance.h"

#include <algorithm>
#include <condition_variable>
#include <exception>
#include <fstream>
#include <mutex>
#include <system_error>
#include <thread>
#include <utility>

namespace editor
{
namespace internal
{
namespace
{
/** @brief Reads the real filesystem through one reusable buffer. */
class DiskAssetFileProbe final : public AssetFileProbe
{
public:
    [[nodiscard]] AssetFileMetadata ReadMetadata(const std::filesystem::path& file) override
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
        metadata.size = error ? 0U : size;
        return metadata;
    }

    [[nodiscard]] std::optional<std::uint64_t> Fingerprint(const std::filesystem::path& file,
                                                           const std::uintmax_t maxBytes) override
    {
        std::ifstream input(file, std::ios::binary);
        if (!input.is_open())
        {
            return std::nullopt;
        }

        // 64-bit FNV-1a.
        std::uint64_t hash = 14695981039346656037ULL;
        std::uintmax_t remaining = maxBytes;
        while (input)
        {
            // One byte past the limit is requested so growth beyond it is noticed without being hashed.
            const std::size_t request =
                remaining < buffer_.size() ? static_cast<std::size_t>(remaining) + 1U : buffer_.size();
            input.read(buffer_.data(), static_cast<std::streamsize>(request));
            const std::size_t count = static_cast<std::size_t>(input.gcount());
            if (count > remaining)
            {
                return std::nullopt;
            }

            for (std::size_t index = 0; index < count; ++index)
            {
                hash ^= static_cast<unsigned char>(buffer_[index]);
                hash *= 1099511628211ULL;
            }
            remaining -= count;
        }

        return input.bad() ? std::nullopt : std::optional<std::uint64_t> {hash};
    }

private:
    std::vector<char> buffer_ = std::vector<char>(64U * 1024U);
};

bool MetadataDiffers(const AssetFileMetadata& baseline, const AssetFileMetadata& current) noexcept
{
    if (baseline.present != current.present)
    {
        return true;
    }

    return current.present && (baseline.writeTime != current.writeTime || baseline.size != current.size);
}

/** @brief Lexically normalizes, sorts and deduplicates the paths; no filesystem access. */
void NormalizeWatchedFiles(std::vector<std::filesystem::path>& files)
{
    for (std::filesystem::path& file : files)
    {
        file = file.lexically_normal();
    }

    std::sort(files.begin(), files.end());
    files.erase(std::unique(files.begin(), files.end()), files.end());
}
} // namespace

std::unique_ptr<AssetFileProbe> MakeDiskAssetFileProbe()
{
    return std::make_unique<DiskAssetFileProbe>();
}

void AssetFileSurveillance::Rearm(std::vector<std::filesystem::path>& files)
{
    // Only this allocation can throw; the tracked set and the caller's list are then both unchanged.
    std::vector<WatchedFile> armed(files.size());
    for (std::size_t index = 0; index < files.size(); ++index)
    {
        armed[index].path = std::move(files[index]);
    }

    files.clear();
    files_.swap(armed);
    metadataCursor_ = 0;
    fingerprintCursor_ = 0;
    baselineRemaining_ = files_.size();
}

bool AssetFileSurveillance::RunCycle(const std::atomic<bool>& interrupted)
{
    if (files_.empty())
    {
        return false;
    }

    const bool metadataChanged = SweepMetadata(interrupted);
    return SweepFingerprints(interrupted) || metadataChanged;
}

bool AssetFileSurveillance::SweepMetadata(const std::atomic<bool>& interrupted)
{
    bool changed = false;
    const std::size_t count = (std::min)(kMaxFilesPerCycle, files_.size());
    for (std::size_t visited = 0; visited < count && !interrupted.load(); ++visited)
    {
        WatchedFile& file = files_[metadataCursor_];
        metadataCursor_ = (metadataCursor_ + 1U) % files_.size();
        const AssetFileMetadata current = probe_.ReadMetadata(file.path);
        if (file.baselined && MetadataDiffers(file.metadata, current))
        {
            // The content now belongs to the new baseline: its fingerprint is retaken, not compared.
            file.fingerprint.reset();
            changed = true;
        }

        file.metadata = current;
        file.baselined = true;
    }

    return changed;
}

bool AssetFileSurveillance::SweepFingerprints(const std::atomic<bool>& interrupted)
{
    bool changed = false;
    std::uintmax_t budget = kMaxFingerprintBytesPerCycle;
    std::size_t contentReads = 0;
    for (std::size_t visited = 0; visited < files_.size() && !interrupted.load(); ++visited)
    {
        WatchedFile& file = files_[fingerprintCursor_];
        if (!file.baselined || contentReads == kMaxFilesPerCycle)
        {
            break;
        }

        if (file.metadata.present && file.metadata.size <= EditorAssetWatcher::kMaxFingerprintedBytes)
        {
            // The first file of a cycle may use the whole per-file limit so a large file cannot starve.
            const std::uintmax_t limit =
                contentReads == 0U ? EditorAssetWatcher::kMaxFingerprintedBytes
                                   : (std::min)(budget, EditorAssetWatcher::kMaxFingerprintedBytes);
            if (file.metadata.size > limit)
            {
                break;
            }

            const std::optional<std::uint64_t> current = probe_.Fingerprint(file.path, limit);
            budget -= (std::min)(budget, file.metadata.size);
            ++contentReads;
            // Unreadable right now or grown past the limit: the baseline is kept and compared later.
            if (current.has_value())
            {
                if (file.fingerprint.has_value() && *file.fingerprint != *current)
                {
                    // The edit usually moved the timestamp too: adopting it now reports one edit once.
                    file.metadata = probe_.ReadMetadata(file.path);
                    changed = true;
                }
                file.fingerprint = current;
            }
        }

        fingerprintCursor_ = (fingerprintCursor_ + 1U) % files_.size();
        baselineRemaining_ -= baselineRemaining_ > 0U ? 1U : 0U;
    }

    return changed;
}
} // namespace internal

/**
 * @brief Worker thread and the small mailbox it shares with the owner thread.
 *
 * @details The mutex guards the mailbox fields only and is never held across a filesystem call. Each
 * file set carries a generation number: a cycle publishes its outcome only if its generation is still
 * current, which discards results computed for files saved, reloaded or replaced in the meantime.
 */
struct EditorAssetWatcher::Impl
{
    explicit Impl(std::unique_ptr<internal::AssetFileProbe> fileProbe) : probe(std::move(fileProbe))
    {
        thread = std::thread(&Impl::Run, this);
    }

    ~Impl()
    {
        {
            const std::lock_guard<std::mutex> lock(mutex);
            stopping = true;
            interrupted.store(true);
        }
        wake.notify_one();
        thread.join();
    }

    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;

    [[nodiscard]] bool Busy() const noexcept { return rearmPending || scanRequested || cycleRunning; }

    void Run()
    {
        // The surveillance state lives on this thread only; the owner sees nothing but the mailbox.
        internal::AssetFileSurveillance surveillance(*probe);
        std::vector<std::filesystem::path> files;
        std::uint64_t armedGeneration = 0;
        bool rearmDue = false;

        std::unique_lock<std::mutex> lock(mutex);
        for (;;)
        {
            while (!stopping && !rearmPending && !scanRequested)
            {
                idle.notify_all();
                wake.wait(lock);
            }
            if (stopping)
            {
                return;
            }

            if (rearmPending)
            {
                files.swap(pendingFiles);
                pendingFiles.clear();
                armedGeneration = generation;
                rearmPending = false;
                rearmDue = true;
            }
            scanRequested = false;
            interrupted.store(false);
            cycleRunning = true;
            lock.unlock();

            bool changed = false;
            bool baselinePending = false;
            try
            {
                if (rearmDue)
                {
                    surveillance.Rearm(files);
                    rearmDue = false;
                }
                changed = surveillance.RunCycle(interrupted);
                baselinePending = surveillance.BaselinePending();
            }
            catch (const std::exception&)
            {
                // Out of memory: nothing is published and the next poll retries the cycle.
            }

            lock.lock();
            cycleRunning = false;
            if (armedGeneration == generation)
            {
                changePublished = changePublished || changed;
                // The baseline of a large collection spans several bounded cycles, run back to back.
                scanRequested = scanRequested || baselinePending;
            }
        }
    }

    const std::unique_ptr<internal::AssetFileProbe> probe;
    std::mutex mutex;
    std::condition_variable wake;
    std::condition_variable idle;
    /** @brief File set handed over by the owner and not taken by the worker yet. */
    std::vector<std::filesystem::path> pendingFiles;
    /** @brief Identifies the latest file set; cycles of an older one must not publish. */
    std::uint64_t generation = 0;
    bool rearmPending = false;
    bool scanRequested = false;
    bool cycleRunning = false;
    bool changePublished = false;
    bool stopping = false;
    /** @brief Asks the running cycle to return between two files; set and cleared under the mutex. */
    std::atomic<bool> interrupted {false};
    /** @brief Owner-thread only. */
    std::size_t watchedCount = 0;
    /** @brief Declared last: the thread starts once every field it reads exists. */
    std::thread thread;
};

EditorAssetWatcher::EditorAssetWatcher() : EditorAssetWatcher(internal::MakeDiskAssetFileProbe())
{
}

EditorAssetWatcher::EditorAssetWatcher(std::unique_ptr<internal::AssetFileProbe> probe)
    : impl_(std::make_unique<Impl>(std::move(probe)))
{
}

EditorAssetWatcher::~EditorAssetWatcher() = default;

void EditorAssetWatcher::Watch(std::vector<std::filesystem::path> files)
{
    internal::NormalizeWatchedFiles(files);
    impl_->watchedCount = files.size();
    const std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->pendingFiles.swap(files);
    ++impl_->generation;
    impl_->rearmPending = true;
    impl_->scanRequested = false;
    impl_->changePublished = false;
    impl_->interrupted.store(true);
    impl_->wake.notify_one();
}

bool EditorAssetWatcher::DetectExternalChange()
{
    const std::lock_guard<std::mutex> lock(impl_->mutex);
    const bool changed = std::exchange(impl_->changePublished, false);
    // At most one cycle per poll and never two at once: a pending or running cycle absorbs this poll.
    if (!impl_->Busy() && impl_->watchedCount > 0U)
    {
        impl_->scanRequested = true;
        impl_->wake.notify_one();
    }

    return changed;
}

void EditorAssetWatcher::Clear() noexcept
{
    Watch({});
}

std::size_t EditorAssetWatcher::WatchedCount() const noexcept
{
    return impl_->watchedCount;
}

bool EditorAssetWatcher::WaitUntilIdle(const std::chrono::milliseconds timeout)
{
    const std::chrono::steady_clock::time_point deadline = std::chrono::steady_clock::now() + timeout;
    std::unique_lock<std::mutex> lock(impl_->mutex);
    while (impl_->Busy())
    {
        if (impl_->idle.wait_until(lock, deadline) == std::cv_status::timeout)
        {
            return !impl_->Busy();
        }
    }

    return true;
}
} // namespace editor
