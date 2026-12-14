/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
#include "EditorAssetWatcher.h"

#include "internal/EditorAssetSurveillance.h"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace
{
using editor::internal::AssetFileMetadata;
using editor::internal::AssetFileSurveillance;

/** @brief Generous bound for worker hand-offs; reached only when the worker is stuck. */
constexpr std::chrono::seconds kWorkerDeadline {30};
const std::atomic<bool> kNeverInterrupted {false};

class ScopedTempDir
{
public:
    ScopedTempDir()
    {
        const auto ticks = std::chrono::steady_clock::now().time_since_epoch().count();
        path_ = std::filesystem::temp_directory_path() /
                std::filesystem::path("mfd_asset_watcher_tests_" + std::to_string(ticks));
        std::filesystem::create_directories(path_);
    }

    ~ScopedTempDir()
    {
        std::error_code error;
        std::filesystem::remove_all(path_, error);
    }

    [[nodiscard]] const std::filesystem::path& Path() const noexcept { return path_; }

private:
    std::filesystem::path path_;
};

std::filesystem::path WriteFile(const std::filesystem::path& path, const char* content)
{
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    stream << content;
    return path;
}

void BumpModificationTime(const std::filesystem::path& path)
{
    const std::filesystem::file_time_type current = std::filesystem::last_write_time(path);
    std::filesystem::last_write_time(path, current + std::chrono::seconds(10));
}

/** @brief Waits until the worker has captured the baseline or finished its scheduled cycle. */
void Settle(editor::EditorAssetWatcher& watcher)
{
    ASSERT_TRUE(watcher.WaitUntilIdle(kWorkerDeadline)) << "the surveillance worker did not become idle";
}

/** @brief Hands a file set to the watcher and waits for its baseline, as after an editor load or save. */
void WatchAndSettle(editor::EditorAssetWatcher& watcher, std::vector<std::filesystem::path> files)
{
    watcher.Watch(std::move(files));
    Settle(watcher);
}

/**
 * @brief One poll as the editor experiences it over two frames: schedule a cycle, let it finish, collect
 * its outcome. The worker is idle on return, so the test may touch the files again.
 */
bool PollAfterCycle(editor::EditorAssetWatcher& watcher)
{
    const bool earlier = watcher.DetectExternalChange();
    Settle(watcher);
    const bool current = watcher.DetectExternalChange();
    Settle(watcher);
    return earlier || current;
}

TEST(EditorAssetWatcherTests, ReportsNoChangeRightAfterWatching)
{
    ScopedTempDir dir;
    const auto file = WriteFile(dir.Path() / "page.json", "{}");

    editor::EditorAssetWatcher watcher;
    WatchAndSettle(watcher, {file});
    EXPECT_EQ(watcher.WatchedCount(), 1U);
    EXPECT_FALSE(PollAfterCycle(watcher));
}

TEST(EditorAssetWatcherTests, DetectsAnExternalModificationOnce)
{
    ScopedTempDir dir;
    const auto file = WriteFile(dir.Path() / "page.json", "{}");

    editor::EditorAssetWatcher watcher;
    WatchAndSettle(watcher, {file});

    BumpModificationTime(file);
    EXPECT_TRUE(PollAfterCycle(watcher));
    // The change is re-baselined, so it is not reported again.
    EXPECT_FALSE(PollAfterCycle(watcher));
}

TEST(EditorAssetWatcherTests, DetectsChangeInAnyWatchedFile)
{
    ScopedTempDir dir;
    const auto first = WriteFile(dir.Path() / "window.json", "{}");
    const auto second = WriteFile(dir.Path() / "reticle.json", "{}");

    editor::EditorAssetWatcher watcher;
    WatchAndSettle(watcher, {first, second});

    BumpModificationTime(second);
    EXPECT_TRUE(PollAfterCycle(watcher));
}

TEST(EditorAssetWatcherTests, TracksMissingFilesAsAbsentAndClearResets)
{
    ScopedTempDir dir;
    const auto file = WriteFile(dir.Path() / "page.json", "{}");

    editor::EditorAssetWatcher watcher;
    WatchAndSettle(watcher, {file, dir.Path() / "does_not_exist.json"});
    // Missing files are tracked as absent so a later reappearance can be reported.
    EXPECT_EQ(watcher.WatchedCount(), 2U);
    EXPECT_FALSE(PollAfterCycle(watcher));

    watcher.Clear();
    EXPECT_EQ(watcher.WatchedCount(), 0U);
    EXPECT_FALSE(PollAfterCycle(watcher));
}

TEST(EditorAssetWatcherTests, DetectsDeletionOfAWatchedFileOnce)
{
    ScopedTempDir dir;
    const auto file = WriteFile(dir.Path() / "page.json", "{}");

    editor::EditorAssetWatcher watcher;
    WatchAndSettle(watcher, {file});

    std::filesystem::remove(file);
    EXPECT_TRUE(PollAfterCycle(watcher));
    // The deletion is re-baselined, so it is not reported again.
    EXPECT_FALSE(PollAfterCycle(watcher));
}

TEST(EditorAssetWatcherTests, DetectsReappearanceOfAWatchedFileOnce)
{
    ScopedTempDir dir;
    const auto missing = dir.Path() / "page.json";

    editor::EditorAssetWatcher watcher;
    WatchAndSettle(watcher, {missing});
    EXPECT_FALSE(PollAfterCycle(watcher));

    WriteFile(missing, "{}");
    EXPECT_TRUE(PollAfterCycle(watcher));
    EXPECT_FALSE(PollAfterCycle(watcher));
}
} // namespace

TEST(EditorAssetWatcherTests, DetectsSameSizeContentChangeWhenTimestampIsRestored)
{
    ScopedTempDir temp;
    const std::filesystem::path file = WriteFile(temp.Path() / "page.json", "{\"name\":\"Radar\"}");

    editor::EditorAssetWatcher watcher;
    WatchAndSettle(watcher, {file});
    const std::filesystem::file_time_type baseline = std::filesystem::last_write_time(file);

    WriteFile(file, "{\"name\":\"Sonar\"}");
    std::filesystem::last_write_time(file, baseline);
    ASSERT_EQ(std::filesystem::last_write_time(file), baseline);

    EXPECT_TRUE(PollAfterCycle(watcher));
    // Reported once, then the new content is the baseline.
    EXPECT_FALSE(PollAfterCycle(watcher));
}

TEST(EditorAssetWatcherTests, DetectsSizeChangeWhenTimestampIsRestored)
{
    ScopedTempDir temp;
    const std::filesystem::path file = WriteFile(temp.Path() / "page.json", "{}");

    editor::EditorAssetWatcher watcher;
    WatchAndSettle(watcher, {file});
    const std::filesystem::file_time_type baseline = std::filesystem::last_write_time(file);

    WriteFile(file, "{\"staticReticles\":[]}");
    std::filesystem::last_write_time(file, baseline);

    EXPECT_TRUE(PollAfterCycle(watcher));
    EXPECT_FALSE(PollAfterCycle(watcher));
}

TEST(EditorAssetWatcherTests, IdenticalRewriteWithRestoredTimestampIsNotAChange)
{
    ScopedTempDir temp;
    const std::filesystem::path file = WriteFile(temp.Path() / "page.json", "{\"name\":\"Radar\"}");

    editor::EditorAssetWatcher watcher;
    WatchAndSettle(watcher, {file});
    const std::filesystem::file_time_type baseline = std::filesystem::last_write_time(file);

    WriteFile(file, "{\"name\":\"Radar\"}");
    std::filesystem::last_write_time(file, baseline);

    for (int poll = 0; poll < 5; ++poll)
    {
        EXPECT_FALSE(PollAfterCycle(watcher)) << "poll " << poll;
    }
}

TEST(EditorAssetWatcherTests, RewatchingAfterAnEditorSaveAdoptsTheNewContent)
{
    ScopedTempDir temp;
    const std::filesystem::path file = WriteFile(temp.Path() / "page.json", "{\"name\":\"Radar\"}");

    editor::EditorAssetWatcher watcher;
    WatchAndSettle(watcher, {file});
    const std::filesystem::file_time_type baseline = std::filesystem::last_write_time(file);

    WriteFile(file, "{\"name\":\"Sonar\"}");
    std::filesystem::last_write_time(file, baseline);
    WatchAndSettle(watcher, {file});

    EXPECT_FALSE(PollAfterCycle(watcher));
}

TEST(EditorAssetWatcherTests, RecreatedFileWithDifferentContentIsReportedOnce)
{
    ScopedTempDir temp;
    const std::filesystem::path file = WriteFile(temp.Path() / "page.json", "{\"name\":\"Radar\"}");

    editor::EditorAssetWatcher watcher;
    WatchAndSettle(watcher, {file});
    const std::filesystem::file_time_type baseline = std::filesystem::last_write_time(file);

    std::filesystem::remove(file);
    WriteFile(file, "{\"name\":\"Sonar\"}");
    std::filesystem::last_write_time(file, baseline);

    EXPECT_TRUE(PollAfterCycle(watcher));
    EXPECT_FALSE(PollAfterCycle(watcher));
}

TEST(EditorAssetWatcherTests, FilesAboveTheFingerprintBoundFallBackToMetadata)
{
    ScopedTempDir temp;
    const std::filesystem::path file = temp.Path() / "large.json";
    const std::string large(static_cast<std::size_t>(editor::EditorAssetWatcher::kMaxFingerprintedBytes) + 1U, 'a');
    WriteFile(file, large.c_str());

    editor::EditorAssetWatcher watcher;
    WatchAndSettle(watcher, {file});
    EXPECT_FALSE(PollAfterCycle(watcher));

    BumpModificationTime(file);
    EXPECT_TRUE(PollAfterCycle(watcher));
    EXPECT_FALSE(PollAfterCycle(watcher));
}

namespace
{
/**
 * @brief Scripted filesystem shared by a test and the probe handed to the code under test.
 * @note Thread-safe: the test scripts it while a watcher worker reads it.
 */
class FakeDisk
{
public:
    /** @brief Creates or rewrites a file: new content and a newer timestamp, like an ordinary write. */
    void Write(const std::filesystem::path& file, const std::uintmax_t size = 64U)
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        files_[file.generic_string()] = File {size, ++clock_, ++clock_, true};
    }

    /** @brief Changes the content but keeps timestamp and size, like a tool that restores them. */
    void RewriteKeepingTimestamp(const std::filesystem::path& file)
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        files_.at(file.generic_string()).content = ++clock_;
    }

    /** @brief Makes the content unreadable (another process holds the file) while metadata stays visible. */
    void SetReadable(const std::filesystem::path& file, const bool readable)
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        files_.at(file.generic_string()).readable = readable;
    }

    /** @brief Grows the file when its content is next opened: a writer racing the size check. */
    void GrowOnNextContentRead(const std::filesystem::path& file, const std::uintmax_t size)
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        growth_[file.generic_string()] = size;
    }

    /** @brief Makes metadata reads wait until @ref ReleaseReads: the worker is then provably mid-cycle. */
    void HoldReads()
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        holdReads_ = true;
    }

    void ReleaseReads()
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        holdReads_ = false;
        changed_.notify_all();
    }

    [[nodiscard]] bool WaitForHeldRead()
    {
        std::unique_lock<std::mutex> lock(mutex_);
        const auto deadline = std::chrono::steady_clock::now() + kWorkerDeadline;
        while (heldReaders_ == 0U && changed_.wait_until(lock, deadline) != std::cv_status::timeout)
        {
        }

        return heldReaders_ != 0U;
    }

    [[nodiscard]] AssetFileMetadata ReadMetadata(const std::filesystem::path& file)
    {
        std::unique_lock<std::mutex> lock(mutex_);
        ++metadataReads_;
        callers_.insert(std::this_thread::get_id());
        while (holdReads_)
        {
            ++heldReaders_;
            changed_.notify_all();
            changed_.wait(lock);
            --heldReaders_;
        }

        AssetFileMetadata metadata;
        const auto found = files_.find(file.generic_string());
        if (found != files_.end())
        {
            metadata.present = true;
            metadata.writeTime = std::filesystem::file_time_type(std::chrono::seconds(found->second.writeTick));
            metadata.size = found->second.size;
        }

        return metadata;
    }

    [[nodiscard]] std::optional<std::uint64_t> Fingerprint(const std::filesystem::path& file,
                                                           const std::uintmax_t maxBytes)
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        ++contentReads_;
        callers_.insert(std::this_thread::get_id());
        const auto found = files_.find(file.generic_string());
        if (found == files_.end() || !found->second.readable)
        {
            return std::nullopt;
        }

        const auto growth = growth_.find(file.generic_string());
        if (growth != growth_.end())
        {
            found->second = File {growth->second, ++clock_, ++clock_, true};
            growth_.erase(growth);
        }
        if (found->second.size > maxBytes)
        {
            return std::nullopt;
        }

        bytesHashed_ += found->second.size;
        return static_cast<std::uint64_t>(found->second.content);
    }

    [[nodiscard]] std::size_t MetadataReads()
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        return metadataReads_;
    }

    [[nodiscard]] std::size_t ContentReads()
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        return contentReads_;
    }

    [[nodiscard]] std::uintmax_t BytesHashed()
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        return bytesHashed_;
    }

    [[nodiscard]] bool WasReadFrom(const std::thread::id thread)
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        return callers_.count(thread) != 0U;
    }

private:
    struct File
    {
        std::uintmax_t size = 0;
        /** @brief Stands for the bytes: a different value is a different content. */
        std::int64_t content = 0;
        std::int64_t writeTick = 0;
        bool readable = true;
    };

    std::mutex mutex_;
    std::condition_variable changed_;
    std::map<std::string, File> files_;
    std::map<std::string, std::uintmax_t> growth_;
    std::set<std::thread::id> callers_;
    std::int64_t clock_ = 0;
    std::size_t metadataReads_ = 0;
    std::size_t contentReads_ = 0;
    std::uintmax_t bytesHashed_ = 0;
    std::size_t heldReaders_ = 0;
    bool holdReads_ = false;
};

/** @brief Probe reading a FakeDisk that the test owns and outlives. */
class FakeProbe final : public editor::internal::AssetFileProbe
{
public:
    explicit FakeProbe(FakeDisk& disk) noexcept : disk_(disk) {}

    [[nodiscard]] AssetFileMetadata ReadMetadata(const std::filesystem::path& file) override
    {
        return disk_.ReadMetadata(file);
    }

    [[nodiscard]] std::optional<std::uint64_t> Fingerprint(const std::filesystem::path& file,
                                                           const std::uintmax_t maxBytes) override
    {
        return disk_.Fingerprint(file, maxBytes);
    }

private:
    FakeDisk& disk_;
};

/** @brief Writes @p count files of @p size bytes; the returned paths are distinct and sorted. */
std::vector<std::filesystem::path> WriteCollection(FakeDisk& disk, const std::size_t count, const std::uintmax_t size)
{
    std::vector<std::filesystem::path> files;
    for (std::size_t index = 0; index < count; ++index)
    {
        files.push_back("file_" + std::to_string(100000U + index) + ".json");
        disk.Write(files.back(), size);
    }

    return files;
}

/** @brief Runs cycles until every baseline is taken; a baseline must never report a change. */
void TakeBaseline(AssetFileSurveillance& surveillance)
{
    for (int cycle = 0; cycle < 1000 && surveillance.BaselinePending(); ++cycle)
    {
        EXPECT_FALSE(surveillance.RunCycle(kNeverInterrupted)) << "baseline cycle " << cycle;
    }
    EXPECT_FALSE(surveillance.BaselinePending());
}

/** @brief Runs @p cycles cycles and returns how many of them reported a change. */
int CountChangedCycles(AssetFileSurveillance& surveillance, const int cycles)
{
    int changed = 0;
    for (int cycle = 0; cycle < cycles; ++cycle)
    {
        changed += surveillance.RunCycle(kNeverInterrupted) ? 1 : 0;
    }

    return changed;
}

void DestroyWatcher(std::unique_ptr<editor::EditorAssetWatcher> watcher, std::promise<void> destroyed)
{
    watcher.reset();
    destroyed.set_value();
}
} // namespace

TEST(AssetFileSurveillanceTests, UnreadableFileKeepsItsBaselineAndIsComparedOnceReadable)
{
    FakeDisk disk;
    FakeProbe probe(disk);
    std::vector<std::filesystem::path> files = WriteCollection(disk, 1U, 64U);
    const std::filesystem::path file = files.front();
    AssetFileSurveillance surveillance(probe);
    surveillance.Rearm(files);
    TakeBaseline(surveillance);

    // Another process holds the file while it rewrites it and restores the timestamp.
    disk.SetReadable(file, false);
    disk.RewriteKeepingTimestamp(file);
    EXPECT_EQ(CountChangedCycles(surveillance, 3), 0) << "an unreadable file must not raise a change";

    disk.SetReadable(file, true);
    EXPECT_EQ(CountChangedCycles(surveillance, 3), 1);
}

TEST(AssetFileSurveillanceTests, FileGrowingPastTheLimitWhileReadIsNeverHashed)
{
    FakeDisk disk;
    FakeProbe probe(disk);
    std::vector<std::filesystem::path> files = WriteCollection(disk, 1U, 128U);
    const std::filesystem::path file = files.front();
    AssetFileSurveillance surveillance(probe);
    surveillance.Rearm(files);
    TakeBaseline(surveillance);
    const std::uintmax_t hashedAtBaseline = disk.BytesHashed();

    // The size check passed on 128 bytes; a writer then outgrows the fingerprint limit before the read.
    disk.GrowOnNextContentRead(file, editor::EditorAssetWatcher::kMaxFingerprintedBytes + 1U);
    EXPECT_FALSE(surveillance.RunCycle(kNeverInterrupted));
    // The growth itself is an external change, reported once through the metadata.
    EXPECT_EQ(CountChangedCycles(surveillance, 3), 1);
    EXPECT_EQ(disk.BytesHashed(), hashedAtBaseline);
}

TEST(AssetFileSurveillanceTests, DiskProbeEnforcesTheLimitWhileReading)
{
    ScopedTempDir temp;
    constexpr std::uintmax_t limit = 200000U;
    const auto atLimit = WriteFile(temp.Path() / "at_limit.bin", std::string(200000U, 'a').c_str());
    const auto beyondLimit = WriteFile(temp.Path() / "beyond_limit.bin", std::string(500000U, 'a').c_str());

    const std::unique_ptr<editor::internal::AssetFileProbe> probe = editor::internal::MakeDiskAssetFileProbe();
    EXPECT_TRUE(probe->Fingerprint(atLimit, limit).has_value());
    EXPECT_FALSE(probe->Fingerprint(beyondLimit, limit).has_value());
    EXPECT_FALSE(probe->Fingerprint(temp.Path() / "missing.bin", limit).has_value());
    EXPECT_NE(probe->Fingerprint(atLimit, limit), probe->Fingerprint(beyondLimit, 500000U));
}

TEST(AssetFileSurveillanceTests, LargeCollectionIsCoveredRoundRobinWithinTheCycleBudget)
{
    constexpr std::size_t fileCount = 1000U;
    constexpr std::uintmax_t fileBytes = 64U * 1024U;
    constexpr std::size_t filesHashedPerCycle =
        static_cast<std::size_t>(AssetFileSurveillance::kMaxFingerprintBytesPerCycle / fileBytes);
    FakeDisk disk;
    FakeProbe probe(disk);
    std::vector<std::filesystem::path> files = WriteCollection(disk, fileCount, fileBytes);
    const std::filesystem::path first = files.front();
    const std::filesystem::path last = files.back();
    AssetFileSurveillance surveillance(probe);
    surveillance.Rearm(files);
    TakeBaseline(surveillance);

    // A steady-state cycle costs the same bounded work whatever the collection size.
    const std::size_t metadataBefore = disk.MetadataReads();
    const std::uintmax_t bytesBefore = disk.BytesHashed();
    EXPECT_FALSE(surveillance.RunCycle(kNeverInterrupted));
    EXPECT_EQ(disk.MetadataReads() - metadataBefore, AssetFileSurveillance::kMaxFilesPerCycle);
    EXPECT_EQ(disk.BytesHashed() - bytesBefore, AssetFileSurveillance::kMaxFingerprintBytesPerCycle);

    // Every file is still reached: metadata within two cycles, content within one content sweep.
    disk.Write(first, fileBytes);
    EXPECT_EQ(CountChangedCycles(surveillance, 2), 1);
    disk.RewriteKeepingTimestamp(last);
    const int contentSweepCycles = static_cast<int>(fileCount / filesHashedPerCycle) + 1;
    EXPECT_EQ(CountChangedCycles(surveillance, contentSweepCycles), 1);
    EXPECT_EQ(CountChangedCycles(surveillance, contentSweepCycles), 0);
}

TEST(EditorAssetWatcherTests, OwnerThreadNeverTouchesTheFilesystem)
{
    FakeDisk disk;
    const std::vector<std::filesystem::path> files = WriteCollection(disk, 32U, 256U);
    editor::EditorAssetWatcher watcher(std::make_unique<FakeProbe>(disk));

    WatchAndSettle(watcher, files);
    EXPECT_EQ(watcher.WatchedCount(), 32U);
    EXPECT_FALSE(PollAfterCycle(watcher));
    disk.Write(files[7]);
    EXPECT_TRUE(PollAfterCycle(watcher));

    EXPECT_GT(disk.MetadataReads(), 0U);
    EXPECT_GT(disk.ContentReads(), 0U);
    EXPECT_FALSE(disk.WasReadFrom(std::this_thread::get_id()));
}

TEST(EditorAssetWatcherTests, RearmingWhileACycleIsRunningRejectsItsStaleResult)
{
    FakeDisk disk;
    const std::vector<std::filesystem::path> previousProject = WriteCollection(disk, 100U, 64U);
    const std::filesystem::path nextProject = "next_window.json";
    disk.Write(nextProject);
    editor::EditorAssetWatcher watcher(std::make_unique<FakeProbe>(disk));
    WatchAndSettle(watcher, previousProject);
    const std::size_t readsBeforeCycle = disk.MetadataReads();

    // The worker is stopped inside the cycle, on the very file that carries an external edit.
    disk.Write(previousProject.front());
    disk.HoldReads();
    for (int poll = 0; poll < 10; ++poll)
    {
        EXPECT_FALSE(watcher.DetectExternalChange());
    }
    ASSERT_TRUE(disk.WaitForHeldRead());

    // The editor switches project while that cycle is still running.
    watcher.Watch({nextProject});
    disk.ReleaseReads();
    Settle(watcher);

    // Ten polls ran one cycle; it stopped after its file in flight, then only the new baseline was read.
    EXPECT_EQ(disk.MetadataReads() - readsBeforeCycle, 2U);
    EXPECT_FALSE(PollAfterCycle(watcher)) << "a change of the previous project leaked into the new one";
    disk.Write(nextProject);
    EXPECT_TRUE(PollAfterCycle(watcher));
}

TEST(EditorAssetWatcherTests, ChangeNotCollectedBeforeAnEditorSaveIsDiscardedByTheRearm)
{
    FakeDisk disk;
    const std::filesystem::path file = "page.json";
    disk.Write(file);
    editor::EditorAssetWatcher watcher(std::make_unique<FakeProbe>(disk));
    WatchAndSettle(watcher, {file});

    // The worker publishes an external edit that the editor has not collected yet...
    disk.Write(file);
    EXPECT_FALSE(watcher.DetectExternalChange());
    Settle(watcher);

    // ...then the editor saves over it and re-arms: its own write must not come back as external.
    disk.Write(file);
    WatchAndSettle(watcher, {file});
    EXPECT_FALSE(PollAfterCycle(watcher));
}

TEST(EditorAssetWatcherTests, DestructionWhileACycleIsRunningJoinsTheWorker)
{
    FakeDisk disk;
    auto watcher = std::make_unique<editor::EditorAssetWatcher>(std::make_unique<FakeProbe>(disk));
    disk.HoldReads();
    watcher->Watch(WriteCollection(disk, 1000U, 64U));
    ASSERT_TRUE(disk.WaitForHeldRead());

    // Shutdown is requested while the worker is blocked inside a filesystem call.
    std::promise<void> destroyed;
    std::future<void> destroyedResult = destroyed.get_future();
    std::thread shutdown(DestroyWatcher, std::move(watcher), std::move(destroyed));
    disk.ReleaseReads();
    const std::future_status status = destroyedResult.wait_for(kWorkerDeadline);
    shutdown.join();

    ASSERT_EQ(status, std::future_status::ready) << "the watcher destructor did not return";
    const std::size_t readsAtShutdown = disk.MetadataReads();
    std::this_thread::yield();
    EXPECT_EQ(disk.MetadataReads(), readsAtShutdown);
}
