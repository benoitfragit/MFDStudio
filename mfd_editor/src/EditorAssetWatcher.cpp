/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
/**
 * @file
 * @brief Implementation for EditorAssetWatcher: one persistent worker driving bounded surveillance cycles.
 */

#include "EditorAssetWatcher.h"

#include "internal/EditorAssetSurveillance.h"

#include <atomic>
#include <condition_variable>
#include <exception>
#include <mutex>
#include <thread>
#include <utility>

namespace editor
{
static_assert(EditorAssetWatcher::kMaxFingerprintedBytes == internal::kMaxFingerprintedAssetBytes,
              "The public fingerprint bound must match the surveillance bound");

/**
 * @brief Owns the worker thread and the small mailbox it shares with the owner thread.
 *
 * @details The mutex guards only the mailbox fields below and is never held across a filesystem call, so
 * the owner's critical sections are a few assignments long. Each file set carries a generation number:
 * a cycle publishes its outcome only if its generation is still the current one, which discards results
 * computed for a project that has been saved, reloaded or replaced in the meantime. The mailbox also records
 * the last cycle whose change the owner collected, so that a rearm can report again a change of a file it
 * keeps that the owner never saw.
 */
class EditorAssetWatcher::Worker
{
public:
    Worker(std::unique_ptr<internal::AssetFileProbe> probe, const internal::AssetScanBudget& budget);
    ~Worker();
    Worker(const Worker&) = delete;
    Worker& operator=(const Worker&) = delete;

    /** @param forgetReferences `true` for Clear(): the references held so far are dropped, not kept. */
    void Rearm(std::vector<std::filesystem::path> files, mfd::AssetFileRevisions revisions, bool forgetReferences);
    [[nodiscard]] bool CollectChangeAndSchedule();
    [[nodiscard]] std::size_t WatchedCount() const noexcept;
    [[nodiscard]] bool WaitUntilIdle(std::chrono::milliseconds timeout);

private:
    /** @brief What the worker may publish after one cycle. */
    struct CycleOutcome
    {
        bool changed = false;
        bool baselinePending = false;
        /** @brief Number of the surveillance cycle; zero when the cycle failed. */
        std::uint64_t cycle = 0;
    };

    void Run();
    [[nodiscard]] bool WaitForWork(std::unique_lock<std::mutex>& lock);
    [[nodiscard]] bool Busy() const noexcept;
    /** @brief Arms the surveillance when due, then runs one bounded cycle; a failed cycle publishes nothing. */
    [[nodiscard]] CycleOutcome RunGuardedCycle(internal::AssetFileSurveillance& surveillance,
                                               std::vector<std::filesystem::path>& files, mfd::AssetFileRevisions& revisions,
                                               bool& rearmDue, bool& forgetDue,
                                               std::uint64_t deliveredThroughCycle) noexcept;

    const std::unique_ptr<internal::AssetFileProbe> probe_;
    const internal::AssetScanBudget budget_;

    std::mutex mutex_;
    std::condition_variable wake_;
    std::condition_variable idle_;
    /** @brief File set handed over by the owner and not taken by the worker yet. */
    std::vector<std::filesystem::path> pendingFiles_;
    mfd::AssetFileRevisions pendingRevisions_;
    /** @brief Identifies the latest file set; older cycles must not publish. */
    std::uint64_t generation_ = 0;
    bool rearmPending_ = false;
    /** @brief A Clear() was handed over since the worker last took a file set; kept across a following Watch(). */
    bool forgetPending_ = false;
    bool scanRequested_ = false;
    bool cycleRunning_ = false;
    bool changePublished_ = false;
    bool stopping_ = false;
    /** @brief Cycle of the latest change published in the current generation. */
    std::uint64_t publishedThroughCycle_ = 0;
    /** @brief Cycle of the latest change the owner collected: every change adopted up to it reached the editor. */
    std::uint64_t deliveredThroughCycle_ = 0;

    /** @brief Asks the running cycle to return between two files; set and cleared under the mutex. */
    std::atomic<bool> interrupted_ {false};
    std::atomic<std::size_t> watchedCount_ {0};
    /** @brief Declared last: the thread starts once every field it reads exists. */
    std::thread thread_;
};

EditorAssetWatcher::Worker::Worker(std::unique_ptr<internal::AssetFileProbe> probe,
                                   const internal::AssetScanBudget& budget)
    : probe_(std::move(probe)), budget_(budget)
{
    thread_ = std::thread(&Worker::Run, this);
}

EditorAssetWatcher::Worker::~Worker()
{
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
        interrupted_.store(true);
    }
    wake_.notify_one();
    thread_.join();
}

void EditorAssetWatcher::Worker::Rearm(std::vector<std::filesystem::path> files, mfd::AssetFileRevisions revisions,
                                       const bool forgetReferences)
{
    // The worker normalizes the set when it takes it: the editor thread only hands it over.
    const std::size_t count = files.size();
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        pendingFiles_.swap(files);
        pendingRevisions_.swap(revisions);
        ++generation_;
        rearmPending_ = true;
        // A Watch() that replaces a Clear() not taken yet must not bring the cleared references back.
        forgetPending_ = forgetPending_ || forgetReferences;
        scanRequested_ = false;
        changePublished_ = false;
        interrupted_.store(true);
        watchedCount_.store(count);
    }
    wake_.notify_one();
}

bool EditorAssetWatcher::Worker::CollectChangeAndSchedule()
{
    bool changed = false;
    bool scheduled = false;
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        changed = changePublished_;
        if (changePublished_)
        {
            deliveredThroughCycle_ = publishedThroughCycle_;
        }
        changePublished_ = false;
        // At most one cycle per poll and never two at once: a pending or running cycle absorbs this poll.
        if (!Busy() && watchedCount_.load() > 0U)
        {
            scanRequested_ = true;
            scheduled = true;
        }
    }
    if (scheduled)
    {
        wake_.notify_one();
    }

    return changed;
}

std::size_t EditorAssetWatcher::Worker::WatchedCount() const noexcept
{
    return watchedCount_.load();
}

bool EditorAssetWatcher::Worker::WaitUntilIdle(const std::chrono::milliseconds timeout)
{
    const std::chrono::steady_clock::time_point deadline = std::chrono::steady_clock::now() + timeout;
    std::unique_lock<std::mutex> lock(mutex_);
    while (Busy())
    {
        if (idle_.wait_until(lock, deadline) == std::cv_status::timeout)
        {
            return !Busy();
        }
    }

    return true;
}

void EditorAssetWatcher::Worker::Run()
{
    // The surveillance state lives on this thread only; the owner sees nothing but the published flag.
    internal::AssetFileSurveillance surveillance(*probe_);
    std::vector<std::filesystem::path> files;
    mfd::AssetFileRevisions revisions;
    std::uint64_t armedGeneration = 0;
    bool rearmDue = false;
    bool forgetDue = false;

    std::unique_lock<std::mutex> lock(mutex_);
    while (WaitForWork(lock))
    {
        if (rearmPending_)
        {
            files.swap(pendingFiles_);
            pendingFiles_.clear();
            revisions.swap(pendingRevisions_);
            pendingRevisions_.clear();
            armedGeneration = generation_;
            rearmPending_ = false;
            rearmDue = true;
            forgetDue = forgetDue || forgetPending_;
            forgetPending_ = false;
        }
        scanRequested_ = false;
        interrupted_.store(false);
        cycleRunning_ = true;
        const std::uint64_t deliveredThroughCycle = deliveredThroughCycle_;
        lock.unlock();

        const CycleOutcome outcome =
            RunGuardedCycle(surveillance, files, revisions, rearmDue, forgetDue, deliveredThroughCycle);

        lock.lock();
        cycleRunning_ = false;
        if (armedGeneration == generation_)
        {
            if (outcome.changed)
            {
                changePublished_ = true;
                publishedThroughCycle_ = outcome.cycle;
            }
            if (!rearmDue)
            {
                // Distinct files once the set has been normalized; the owner stored the count it handed over.
                watchedCount_.store(surveillance.WatchedCount());
            }
            // Files watched for the first time without a revision are baselined in bounded cycles run back
            // to back, since an edit made before a file's baseline would silently become it. Loaded and saved
            // JSON files come with their revisions, and files still watched keep their reference: neither
            // needs these cycles.
            scanRequested_ = scanRequested_ || outcome.baselinePending;
        }
    }
}

bool EditorAssetWatcher::Worker::WaitForWork(std::unique_lock<std::mutex>& lock)
{
    while (!stopping_ && !rearmPending_ && !scanRequested_)
    {
        idle_.notify_all();
        wake_.wait(lock);
    }

    return !stopping_;
}

bool EditorAssetWatcher::Worker::Busy() const noexcept
{
    return rearmPending_ || scanRequested_ || cycleRunning_;
}

EditorAssetWatcher::Worker::CycleOutcome EditorAssetWatcher::Worker::RunGuardedCycle(
    internal::AssetFileSurveillance& surveillance, std::vector<std::filesystem::path>& files,
    mfd::AssetFileRevisions& revisions, bool& rearmDue, bool& forgetDue,
    const std::uint64_t deliveredThroughCycle) noexcept
{
    CycleOutcome outcome;
    try
    {
        if (forgetDue)
        {
            // Arming an empty set first leaves no reference to keep.
            surveillance.Rearm({}, {});
            forgetDue = false;
        }
        if (rearmDue)
        {
            // In place, so that a failure leaves the set intact for the retry at the next cycle.
            internal::NormalizeWatchedFilesInPlace(files);
            surveillance.Rearm(std::move(files), revisions, deliveredThroughCycle);
            revisions.clear();
            rearmDue = false;
        }

        const internal::AssetScanReport report = surveillance.RunCycle(budget_, interrupted_);
        outcome.changed = report.changed;
        outcome.baselinePending = surveillance.BaselinePending();
        outcome.cycle = report.cycle;
    }
    catch (const std::exception&)
    {
        // Out of memory while arming or reading: nothing is published and the next poll retries the cycle.
        outcome = CycleOutcome {};
    }

    return outcome;
}

EditorAssetWatcher::EditorAssetWatcher()
    : EditorAssetWatcher(std::make_unique<internal::DiskAssetFileProbe>(), internal::AssetScanBudget {})
{
}

EditorAssetWatcher::EditorAssetWatcher(std::unique_ptr<internal::AssetFileProbe> probe,
                                       const internal::AssetScanBudget& budget)
    : worker_(std::make_unique<Worker>(std::move(probe), budget))
{
}

EditorAssetWatcher::~EditorAssetWatcher() = default;

void EditorAssetWatcher::Watch(std::vector<std::filesystem::path> files, mfd::AssetFileRevisions revisions)
{
    worker_->Rearm(std::move(files), std::move(revisions), false);
}

bool EditorAssetWatcher::DetectExternalChange()
{
    return worker_->CollectChangeAndSchedule();
}

void EditorAssetWatcher::Clear() noexcept
{
    worker_->Rearm({}, {}, true);
}

std::size_t EditorAssetWatcher::WatchedCount() const noexcept
{
    return worker_->WatchedCount();
}

bool EditorAssetWatcher::WaitUntilIdle(const std::chrono::milliseconds timeout)
{
    return worker_->WaitUntilIdle(timeout);
}
} // namespace editor
