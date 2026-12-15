/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
#include "EditorAssetWatcher.h"

#include "internal/EditorAssetSurveillance.h"
#include "internal/EditorFileCommit.h"
#include "mfd/io/JsonLoader.h"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace
{
using editor::internal::AssetFileMetadata;
using editor::internal::AssetFileSurveillance;
using editor::internal::AssetFingerprint;
using editor::internal::AssetFingerprintStatus;
using editor::internal::AssetScanBudget;
using editor::internal::AssetScanReport;
using editor::internal::ForgetAssetRevisionsAfterReportedChange;
using editor::internal::MergeWatchedAssetRevisions;
using editor::internal::NormalizeWatchedFiles;
using editor::internal::kMaxFingerprintedAssetBytes;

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
 * @brief Arms the watcher as the editor does after authoring I/O, then waits for the worker.
 * @note Two statements on purpose: the revisions handed over must be the merged ones, and the order in
 * which the arguments of a single call are evaluated is unspecified.
 */
void RearmLikeTheEditor(editor::EditorAssetWatcher& watcher, mfd::AssetFileRevisions& known,
                        mfd::AssetFileRevisions captured, std::vector<std::filesystem::path> layout,
                        const bool replaceDocument)
{
    std::vector<std::filesystem::path> files =
        MergeWatchedAssetRevisions(known, std::move(captured), std::move(layout), replaceDocument);
    watcher.Watch(std::move(files), known);
    Settle(watcher);
}

/**
 * @brief One complete poll as the editor experiences it over two frames: schedule a cycle, let it finish,
 * collect its outcome. The worker is idle on return, so the test may touch the files again.
 */
bool PollAfterCycle(editor::EditorAssetWatcher& watcher)
{
    const bool earlier = watcher.DetectExternalChange();
    Settle(watcher);
    const bool current = watcher.DetectExternalChange();
    Settle(watcher);
    return earlier || current;
}

/**
 * @brief In-memory filesystem shared by a test and the probe handed to the code under test.
 * @note Thread-safe: the test scripts it while a watcher worker reads it.
 */
class FakeDisk
{
public:
    /** @brief Creates or replaces a file and moves its timestamp forward, like an ordinary write. */
    void Write(const std::filesystem::path& file, const std::string& content)
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        File& entry = files_[file.generic_string()];
        entry.present = true;
        entry.content = content;
        entry.writeTick = ++clock_;
    }

    /** @brief Replaces the content but keeps the timestamp, like a tool that restores it. */
    void WriteKeepingTimestamp(const std::filesystem::path& file, const std::string& content)
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        files_[file.generic_string()].content = content;
    }

    void Remove(const std::filesystem::path& file)
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        files_[file.generic_string()].present = false;
    }

    /** @brief Makes the content unreadable (another process holds the file) while metadata stays visible. */
    void SetReadable(const std::filesystem::path& file, const bool readable)
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        files_[file.generic_string()].readable = readable;
    }

    /** @brief Appends bytes when the content is next opened: a writer racing the size check. */
    void GrowOnNextContentRead(const std::filesystem::path& file, const std::size_t extraBytes)
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        files_[file.generic_string()].growOnNextRead = extraBytes;
    }

    /** @brief Makes every metadata read wait until @ref ReleaseReads: the worker is then provably mid-cycle. */
    void HoldReads()
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        holdReads_ = true;
    }

    void ReleaseReads()
    {
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            holdReads_ = false;
        }
        changed_.notify_all();
    }

    [[nodiscard]] bool WaitForHeldRead()
    {
        std::unique_lock<std::mutex> lock(mutex_);
        const auto deadline = std::chrono::steady_clock::now() + kWorkerDeadline;
        while (heldReaders_ == 0U)
        {
            if (changed_.wait_until(lock, deadline) == std::cv_status::timeout)
            {
                return heldReaders_ != 0U;
            }
        }

        return true;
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
        if (found == files_.end() || !found->second.present)
        {
            return metadata;
        }

        metadata.present = true;
        metadata.writeTime = std::filesystem::file_time_type(std::chrono::seconds(found->second.writeTick));
        metadata.size = found->second.content.size();
        metadata.sizeKnown = true;
        return metadata;
    }

    [[nodiscard]] AssetFingerprint Fingerprint(const std::filesystem::path& file, const std::uintmax_t maxBytes)
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        ++contentReads_;
        callers_.insert(std::this_thread::get_id());
        AssetFingerprint fingerprint;
        const auto found = files_.find(file.generic_string());
        if (found == files_.end() || !found->second.present || !found->second.readable)
        {
            return fingerprint;
        }

        File& entry = found->second;
        if (entry.growOnNextRead > 0U)
        {
            entry.content.append(entry.growOnNextRead, 'g');
            entry.growOnNextRead = 0U;
            entry.writeTick = ++clock_;
        }
        if (entry.content.size() > maxBytes)
        {
            fingerprint.status = AssetFingerprintStatus::LimitExceeded;
            fingerprint.bytesHashed = maxBytes;
            return fingerprint;
        }

        fingerprint.status = AssetFingerprintStatus::Hashed;
        fingerprint.hash = std::hash<std::string> {}(entry.content);
        fingerprint.bytesHashed = entry.content.size();
        return fingerprint;
    }

    /** @brief Revision of the current bytes, as authoring I/O captures it when it loads or writes the file. */
    [[nodiscard]] mfd::AssetFileRevision Revision(const std::filesystem::path& file)
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        const File& entry = files_.at(file.generic_string());
        mfd::AssetFileRevision revision;
        revision.writeTime = std::filesystem::file_time_type(std::chrono::seconds(entry.writeTick));
        revision.size = entry.content.size();
        revision.fingerprint = std::hash<std::string> {}(entry.content);
        return revision;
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

    [[nodiscard]] bool WasReadFrom(const std::thread::id thread)
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        return callers_.count(thread) != 0U;
    }

private:
    struct File
    {
        bool present = false;
        bool readable = true;
        std::string content;
        std::int64_t writeTick = 0;
        std::size_t growOnNextRead = 0;
    };

    std::mutex mutex_;
    std::condition_variable changed_;
    std::map<std::string, File> files_;
    std::set<std::thread::id> callers_;
    std::int64_t clock_ = 0;
    std::size_t metadataReads_ = 0;
    std::size_t contentReads_ = 0;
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

    [[nodiscard]] AssetFingerprint Fingerprint(const std::filesystem::path& file,
                                               const std::uintmax_t maxBytes) override
    {
        return disk_.Fingerprint(file, maxBytes);
    }

private:
    FakeDisk& disk_;
};

std::filesystem::path NumberedFile(const std::size_t index)
{
    return std::filesystem::path("assets") / ("file_" + std::to_string(index) + ".json");
}

/** @brief Fills the disk with @p count files of @p bytes bytes and returns their paths. */
std::vector<std::filesystem::path> WriteCollection(FakeDisk& disk, const std::size_t count, const std::size_t bytes)
{
    std::vector<std::filesystem::path> files;
    files.reserve(count);
    for (std::size_t index = 0; index < count; ++index)
    {
        files.push_back(NumberedFile(index));
        disk.Write(files.back(), std::string(bytes, 'a'));
    }

    return files;
}

/**
 * @brief Runs cycles until every baseline is taken and returns how many were needed.
 * @note Fails the test when a baseline cycle reports a change or when @p maxCycles is not enough.
 */
std::size_t CompleteBaseline(AssetFileSurveillance& surveillance, const AssetScanBudget& budget,
                             const std::size_t maxCycles)
{
    std::size_t cycles = 0;
    while (surveillance.BaselinePending() && cycles < maxCycles)
    {
        EXPECT_FALSE(surveillance.RunCycle(budget, kNeverInterrupted).changed) << "baseline cycle " << cycles;
        ++cycles;
    }

    EXPECT_FALSE(surveillance.BaselinePending()) << "baseline still pending after " << cycles << " cycles";
    return cycles;
}

/** @brief Runs @p cycles cycles and returns how many of them reported a change. */
std::size_t CountChangedCycles(AssetFileSurveillance& surveillance, const AssetScanBudget& budget,
                               const std::size_t cycles)
{
    std::size_t changed = 0;
    for (std::size_t cycle = 0; cycle < cycles; ++cycle)
    {
        changed += surveillance.RunCycle(budget, kNeverInterrupted).changed ? 1U : 0U;
    }

    return changed;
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

// ---------------------------------------------------------------------------------------------------
// Surveillance cycles on a scripted filesystem: deterministic, no thread involved.
// ---------------------------------------------------------------------------------------------------

TEST(AssetFileSurveillanceTests, UnchangedFilesNeverReportAChange)
{
    FakeDisk disk;
    FakeProbe probe(disk);
    AssetFileSurveillance surveillance(probe);
    surveillance.Rearm(NormalizeWatchedFiles(WriteCollection(disk, 3U, 64U)));
    EXPECT_EQ(surveillance.WatchedCount(), 3U);

    const AssetScanBudget budget;
    EXPECT_EQ(CompleteBaseline(surveillance, budget, 4U), 1U);
    EXPECT_EQ(CountChangedCycles(surveillance, budget, 10U), 0U);
}

TEST(AssetFileSurveillanceTests, ContentChangeWithIdenticalTimestampAndSizeIsReportedOnce)
{
    FakeDisk disk;
    FakeProbe probe(disk);
    const std::filesystem::path file = "page.json";
    disk.Write(file, "{\"name\":\"Radar\"}");
    AssetFileSurveillance surveillance(probe);
    surveillance.Rearm(NormalizeWatchedFiles({file}));

    const AssetScanBudget budget;
    CompleteBaseline(surveillance, budget, 4U);
    disk.WriteKeepingTimestamp(file, "{\"name\":\"Sonar\"}");

    EXPECT_TRUE(surveillance.RunCycle(budget, kNeverInterrupted).changed);
    EXPECT_EQ(CountChangedCycles(surveillance, budget, 5U), 0U);
}

TEST(AssetFileSurveillanceTests, OrdinaryEditIsReportedOnceEvenThoughTimestampAndContentBothMoved)
{
    FakeDisk disk;
    FakeProbe probe(disk);
    const std::filesystem::path file = "page.json";
    disk.Write(file, "{}");
    AssetFileSurveillance surveillance(probe);
    surveillance.Rearm(NormalizeWatchedFiles({file}));

    const AssetScanBudget budget;
    CompleteBaseline(surveillance, budget, 4U);
    disk.Write(file, "{\"staticReticles\":[]}");

    EXPECT_EQ(CountChangedCycles(surveillance, budget, 5U), 1U);
}

TEST(AssetFileSurveillanceTests, DeletionAndReappearanceAreEachReportedOnce)
{
    FakeDisk disk;
    FakeProbe probe(disk);
    const std::filesystem::path file = "page.json";
    disk.Write(file, "{}");
    AssetFileSurveillance surveillance(probe);
    surveillance.Rearm(NormalizeWatchedFiles({file}));

    const AssetScanBudget budget;
    CompleteBaseline(surveillance, budget, 4U);

    disk.Remove(file);
    EXPECT_TRUE(surveillance.RunCycle(budget, kNeverInterrupted).changed);
    EXPECT_EQ(CountChangedCycles(surveillance, budget, 3U), 0U);

    disk.Write(file, "{}");
    EXPECT_TRUE(surveillance.RunCycle(budget, kNeverInterrupted).changed);
    EXPECT_EQ(CountChangedCycles(surveillance, budget, 3U), 0U);
}

TEST(AssetFileSurveillanceTests, TemporarilyUnreadableFileKeepsItsBaselineAndIsComparedOnceReadable)
{
    FakeDisk disk;
    FakeProbe probe(disk);
    const std::filesystem::path file = "page.json";
    disk.Write(file, "{\"name\":\"Radar\"}");
    AssetFileSurveillance surveillance(probe);
    surveillance.Rearm(NormalizeWatchedFiles({file}));

    const AssetScanBudget budget;
    CompleteBaseline(surveillance, budget, 4U);

    // Another process holds the file while it rewrites it and restores the timestamp.
    disk.SetReadable(file, false);
    disk.WriteKeepingTimestamp(file, "{\"name\":\"Sonar\"}");
    EXPECT_EQ(CountChangedCycles(surveillance, budget, 3U), 0U) << "an unreadable file must not raise a change";

    disk.SetReadable(file, true);
    EXPECT_TRUE(surveillance.RunCycle(budget, kNeverInterrupted).changed);
    EXPECT_EQ(CountChangedCycles(surveillance, budget, 3U), 0U);
}

TEST(AssetFileSurveillanceTests, FileUnreadableAtBaselineGainsItsFingerprintWithoutAChange)
{
    FakeDisk disk;
    FakeProbe probe(disk);
    const std::filesystem::path file = "page.json";
    disk.Write(file, "{\"name\":\"Radar\"}");
    disk.SetReadable(file, false);
    AssetFileSurveillance surveillance(probe);
    surveillance.Rearm(NormalizeWatchedFiles({file}));

    const AssetScanBudget budget;
    CompleteBaseline(surveillance, budget, 4U);
    disk.SetReadable(file, true);
    EXPECT_EQ(CountChangedCycles(surveillance, budget, 3U), 0U);

    disk.WriteKeepingTimestamp(file, "{\"name\":\"Sonar\"}");
    EXPECT_EQ(CountChangedCycles(surveillance, budget, 3U), 1U);
}

TEST(AssetFileSurveillanceTests, FileGrowingPastTheLimitWhileReadIsNeverHashedBeyondTheLimit)
{
    FakeDisk disk;
    FakeProbe probe(disk);
    const std::filesystem::path file = "log.json";
    disk.Write(file, std::string(128U, 'a'));
    AssetFileSurveillance surveillance(probe);
    surveillance.Rearm(NormalizeWatchedFiles({file}));

    const AssetScanBudget budget;
    CompleteBaseline(surveillance, budget, 4U);

    // The size check passed on 128 bytes; a writer then outgrows the fingerprint limit before the read.
    disk.GrowOnNextContentRead(file, static_cast<std::size_t>(kMaxFingerprintedAssetBytes));
    const AssetScanReport racing = surveillance.RunCycle(budget, kNeverInterrupted);
    EXPECT_FALSE(racing.changed);
    EXPECT_EQ(racing.filesFingerprinted, 1U);
    EXPECT_LE(racing.bytesFingerprinted, kMaxFingerprintedAssetBytes);

    // The growth itself is an external change, reported once through the metadata, never hashed.
    const AssetScanReport grown = surveillance.RunCycle(budget, kNeverInterrupted);
    EXPECT_TRUE(grown.changed);
    EXPECT_EQ(grown.filesFingerprinted, 0U);
    EXPECT_EQ(CountChangedCycles(surveillance, budget, 3U), 0U);
}

TEST(AssetFileSurveillanceTests, DiskProbeEnforcesTheLimitWhileReading)
{
    ScopedTempDir temp;
    const std::filesystem::path atLimit = temp.Path() / "at_limit.bin";
    const std::filesystem::path beyondLimit = temp.Path() / "beyond_limit.bin";
    const std::filesystem::path empty = temp.Path() / "empty.bin";
    constexpr std::uintmax_t limit = 200000U;
    WriteFile(atLimit, std::string(static_cast<std::size_t>(limit), 'a').c_str());
    WriteFile(beyondLimit, std::string(static_cast<std::size_t>(limit) + 300000U, 'a').c_str());
    WriteFile(empty, "");

    editor::internal::DiskAssetFileProbe probe;
    const AssetFingerprint exact = probe.Fingerprint(atLimit, limit);
    EXPECT_EQ(exact.status, AssetFingerprintStatus::Hashed);
    EXPECT_EQ(exact.bytesHashed, limit);

    const AssetFingerprint overflow = probe.Fingerprint(beyondLimit, limit);
    EXPECT_EQ(overflow.status, AssetFingerprintStatus::LimitExceeded);
    EXPECT_LE(overflow.bytesHashed, limit);

    const AssetFingerprint nothing = probe.Fingerprint(empty, limit);
    EXPECT_EQ(nothing.status, AssetFingerprintStatus::Hashed);
    EXPECT_EQ(nothing.bytesHashed, 0U);

    EXPECT_EQ(probe.Fingerprint(temp.Path() / "missing.bin", limit).status, AssetFingerprintStatus::Unreadable);
    EXPECT_NE(probe.Fingerprint(atLimit, limit).hash, nothing.hash);
}

TEST(AssetFileSurveillanceTests, LargeCollectionIsCoveredRoundRobinWithinTheCycleBudget)
{
    constexpr std::size_t fileCount = 1000U;
    constexpr std::size_t fileBytes = 1024U;
    FakeDisk disk;
    FakeProbe probe(disk);
    AssetFileSurveillance surveillance(probe);
    surveillance.Rearm(NormalizeWatchedFiles(WriteCollection(disk, fileCount, fileBytes)));

    AssetScanBudget budget;
    budget.maxFiles = 64U;
    budget.maxFingerprintBytes = 16U * fileBytes;
    constexpr std::size_t metadataSweepCycles = 16U;    // ceil(1000 / 64)
    constexpr std::size_t fingerprintSweepCycles = 63U; // ceil(1000 / 16)

    std::size_t baselineCycles = 0;
    while (surveillance.BaselinePending() && baselineCycles < fingerprintSweepCycles)
    {
        const AssetScanReport report = surveillance.RunCycle(budget, kNeverInterrupted);
        EXPECT_FALSE(report.changed);
        EXPECT_LE(report.metadataReads, budget.maxFiles);
        EXPECT_LE(report.filesFingerprinted, budget.maxFiles);
        EXPECT_LE(report.bytesFingerprinted, budget.maxFingerprintBytes);
        ++baselineCycles;
    }
    EXPECT_FALSE(surveillance.BaselinePending());
    EXPECT_EQ(baselineCycles, fingerprintSweepCycles);

    // A steady state cycle costs the same bounded work whatever the collection size.
    const std::size_t metadataBefore = disk.MetadataReads();
    const std::size_t contentBefore = disk.ContentReads();
    EXPECT_FALSE(surveillance.RunCycle(budget, kNeverInterrupted).changed);
    EXPECT_EQ(disk.MetadataReads() - metadataBefore, budget.maxFiles);
    EXPECT_EQ(disk.ContentReads() - contentBefore, 16U);

    // Every file is still reached: metadata within one metadata sweep, content within one content sweep.
    disk.Write(NumberedFile(500U), std::string(fileBytes, 'b'));
    EXPECT_EQ(CountChangedCycles(surveillance, budget, metadataSweepCycles), 1U);
    disk.WriteKeepingTimestamp(NumberedFile(977U), std::string(fileBytes, 'c'));
    EXPECT_EQ(CountChangedCycles(surveillance, budget, fingerprintSweepCycles), 1U);
    EXPECT_EQ(CountChangedCycles(surveillance, budget, fingerprintSweepCycles), 0U);
}

TEST(AssetFileSurveillanceTests, OneLargeFileIsAlwaysAllowedSoItCannotStarve)
{
    FakeDisk disk;
    FakeProbe probe(disk);
    const std::filesystem::path large = "a_large.json";
    const std::filesystem::path small = "b_small.json";
    disk.Write(large, std::string(static_cast<std::size_t>(kMaxFingerprintedAssetBytes), 'a'));
    disk.Write(small, "{}");
    AssetFileSurveillance surveillance(probe);
    surveillance.Rearm(NormalizeWatchedFiles({large, small}));

    AssetScanBudget budget;
    budget.maxFingerprintBytes = 1024U;
    EXPECT_EQ(CompleteBaseline(surveillance, budget, 4U), 2U);

    disk.WriteKeepingTimestamp(large, std::string(static_cast<std::size_t>(kMaxFingerprintedAssetBytes), 'b'));
    disk.WriteKeepingTimestamp(small, "[]");
    std::size_t changedCycles = 0;
    for (int cycle = 0; cycle < 4; ++cycle)
    {
        const AssetScanReport report = surveillance.RunCycle(budget, kNeverInterrupted);
        EXPECT_LE(report.bytesFingerprinted, kMaxFingerprintedAssetBytes);
        changedCycles += report.changed ? 1U : 0U;
    }
    EXPECT_EQ(changedCycles, 2U);
}

TEST(AssetFileSurveillanceTests, ZeroBudgetStillMakesProgress)
{
    FakeDisk disk;
    FakeProbe probe(disk);
    AssetFileSurveillance surveillance(probe);
    surveillance.Rearm(NormalizeWatchedFiles(WriteCollection(disk, 4U, 16U)));

    AssetScanBudget budget;
    budget.maxFiles = 0U;
    budget.maxFingerprintBytes = 0U;
    EXPECT_LE(CompleteBaseline(surveillance, budget, 16U), 8U);
}

TEST(AssetFileSurveillanceTests, InterruptedCycleStopsBeforeTheNextFile)
{
    FakeDisk disk;
    FakeProbe probe(disk);
    AssetFileSurveillance surveillance(probe);
    surveillance.Rearm(NormalizeWatchedFiles(WriteCollection(disk, 8U, 16U)));

    const std::atomic<bool> interrupted {true};
    const AssetScanReport report = surveillance.RunCycle(AssetScanBudget {}, interrupted);
    EXPECT_TRUE(report.interrupted);
    EXPECT_FALSE(report.changed);
    EXPECT_EQ(disk.MetadataReads(), 0U);
    EXPECT_EQ(disk.ContentReads(), 0U);
    EXPECT_TRUE(surveillance.BaselinePending());
}

TEST(AssetFileSurveillanceTests, NormalizationRemovesDuplicateSpellingsOfOneFile)
{
    const std::vector<std::filesystem::path> files = NormalizeWatchedFiles(
        {std::filesystem::path("assets") / "page.json", std::filesystem::path("assets") / "." / "page.json",
         std::filesystem::path("assets") / "sub" / ".." / "page.json", std::filesystem::path("assets") / "other.json"});
    EXPECT_EQ(files.size(), 2U);
}

// ---------------------------------------------------------------------------------------------------
// Worker lifecycle on a scripted filesystem: hand-offs are sequenced by the test, never by timing.
// ---------------------------------------------------------------------------------------------------

namespace
{
/** @brief A revision recognizable by its size, for bookkeeping tests that never read a file. */
mfd::AssetFileRevision RevisionOfSize(const std::uintmax_t size)
{
    mfd::AssetFileRevision revision;
    revision.size = size;
    return revision;
}
} // namespace

TEST(WatchedAssetRevisionsTests, LoadReplacesEveryKnownRevisionAndWatchesTheLoaderInputs)
{
    const std::filesystem::path window = "project/window.json";
    const std::filesystem::path page = "project/pages/main.json";
    const std::filesystem::path previousPage = "other/pages/old.json";
    const std::filesystem::path vanishedTemplate = "project/reticles/gone.json";
    // Still listed by the new layout, but not read by this load: only a load that replaces the known
    // revisions drops it. Pruning cannot, because the file stays watched; a load that merges keeps it.
    const std::filesystem::path unreadTemplate = "project/reticles/kept.json";
    mfd::AssetFileRevisions known {
        {previousPage, RevisionOfSize(1U)}, {window, RevisionOfSize(2U)}, {unreadTemplate, RevisionOfSize(3U)}};

    // The file layout discovered after the load lists the window, the page and the unread template.
    const std::vector<std::filesystem::path> watched = MergeWatchedAssetRevisions(
        known,
        {{window, RevisionOfSize(10U)}, {page, RevisionOfSize(11U)}, {vanishedTemplate, RevisionOfSize(12U)}},
        {window, page, unreadTemplate},
        true);

    EXPECT_EQ(watched, (std::vector<std::filesystem::path> {page, vanishedTemplate, unreadTemplate, window}));
    EXPECT_EQ(known.count(unreadTemplate), 0U)
        << "a revision of the previous document survived the load although the loader did not read the file";
    EXPECT_EQ(known.count(previousPage), 0U);
    ASSERT_EQ(known.size(), 3U) << "revisions of the previous document must not survive a load";
    EXPECT_EQ(known.at(window).size, 10U);
    EXPECT_EQ(known.at(page).size, 11U);
    EXPECT_EQ(known.at(vanishedTemplate).size, 12U) << "a loader input missing from the layout stays watched";
}

TEST(WatchedAssetRevisionsTests, PartialWriteUpdatesItsFilesAndKeepsEveryOtherRevision)
{
    const std::filesystem::path window = "project/window.json";
    const std::filesystem::path renamedPage = "project/pages/main.json";
    const std::filesystem::path untouchedPage = "project/pages/radar.json";
    mfd::AssetFileRevisions known {
        {window, RevisionOfSize(1U)}, {renamedPage, RevisionOfSize(2U)}, {untouchedPage, RevisionOfSize(3U)}};

    const std::vector<std::filesystem::path> watched = MergeWatchedAssetRevisions(
        known, {{renamedPage, RevisionOfSize(20U)}}, {window, renamedPage, untouchedPage}, false);

    EXPECT_EQ(watched, (std::vector<std::filesystem::path> {renamedPage, untouchedPage, window}));
    ASSERT_EQ(known.size(), 3U);
    EXPECT_EQ(known.at(renamedPage).size, 20U) << "the written file must take its committed revision";
    EXPECT_EQ(known.at(untouchedPage).size, 3U) << "a file the write did not touch keeps its loaded revision";
    EXPECT_EQ(known.at(window).size, 1U);
}

TEST(WatchedAssetRevisionsTests, RevisionsOfFilesNoLongerWatchedAreDropped)
{
    const std::filesystem::path window = "project/window.json";
    const std::filesystem::path movedFrom = "project/reticles/old_name.json";
    const std::filesystem::path movedTo = "project/reticles/new_name.json";
    mfd::AssetFileRevisions known {{window, RevisionOfSize(1U)}, {movedFrom, RevisionOfSize(2U)}};

    // A reticle rename moved the template file: the old path left the layout, the new one was written.
    const std::vector<std::filesystem::path> watched =
        MergeWatchedAssetRevisions(known, {{movedTo, RevisionOfSize(30U)}}, {window, movedTo}, false);

    EXPECT_EQ(watched, (std::vector<std::filesystem::path> {movedTo, window}));
    EXPECT_EQ(known.count(movedFrom), 0U);
    ASSERT_EQ(known.size(), 2U);
    EXPECT_EQ(known.at(movedTo).size, 30U);

    // A revision captured for a file the document does not depend on is not kept either.
    const std::vector<std::filesystem::path> afterStrayWrite = MergeWatchedAssetRevisions(
        known, {{"project/unrelated.json", RevisionOfSize(40U)}}, {window, movedTo}, false);
    EXPECT_EQ(afterStrayWrite, watched);
    EXPECT_EQ(known.size(), 2U);
}

TEST(WatchedAssetRevisionsTests, WatchedFilesAreNormalizedSortedAndUnique)
{
    const std::filesystem::path page = "project/pages/main.json";
    mfd::AssetFileRevisions known;

    const std::vector<std::filesystem::path> watched = MergeWatchedAssetRevisions(
        known,
        {{page, RevisionOfSize(1U)}},
        {"project/windows/../pages/main.json", "project/window.json", "project/./window.json"},
        false);

    EXPECT_EQ(watched, (std::vector<std::filesystem::path> {page, "project/window.json"}));
    EXPECT_EQ(known.count(page), 1U) << "a revision must match the watched file whatever spelling listed it";
}

TEST(WatchedAssetRevisionsTests, ReportedChangeLeavesNoRevisionToHandBack)
{
    mfd::AssetFileRevisions known {
        {"project/window.json", RevisionOfSize(1U)}, {"project/page.json", RevisionOfSize(2U)}};

    ForgetAssetRevisionsAfterReportedChange(known);

    EXPECT_TRUE(known.empty());
}

// What this test proves: driven in the order the editor follows (report collected, revisions
// forgotten, partial re-arm with the merged revisions), the worker and the two bookkeeping helpers
// report one external edit once. The test makes those calls itself, through
// ForgetAssetRevisionsAfterReportedChange and RearmLikeTheEditor. It is therefore not evidence that
// EditorApplication::ReportExternalAssetChange and EditorApplication::RearmAssetWatcher make them:
// that is a manual check of docs/targeted-corrections-2026-12-14.md.
TEST(EditorAssetWatcherTests, WorkerReportsAKeptChangeOnceWhenRevisionsAreForgottenBeforeAPartialRearm)
{
    FakeDisk disk;
    const std::filesystem::path window = "project/window.json";
    const std::filesystem::path renamedPage = "project/pages/main.json";
    const std::filesystem::path editedPage = "project/pages/radar.json";
    disk.Write(window, "{\"pages\":2}");
    disk.Write(renamedPage, "{\"name\":\"Main\"}");
    disk.Write(editedPage, "{\"name\":\"Radar\"}");
    const std::vector<std::filesystem::path> layout {window, renamedPage, editedPage};
    editor::EditorAssetWatcher watcher(std::make_unique<FakeProbe>(disk), AssetScanBudget {});

    // Load: the editor holds the revision of every JSON it parsed and arms the watcher with them.
    mfd::AssetFileRevisions known;
    RearmLikeTheEditor(watcher, known,
                       {{window, disk.Revision(window)},
                        {renamedPage, disk.Revision(renamedPage)},
                        {editedPage, disk.Revision(editedPage)}},
                       layout, true);
    ASSERT_EQ(known.size(), 3U);
    ASSERT_FALSE(PollAfterCycle(watcher));

    // Another program edits one page. The report is collected and the user chooses "Keep editing".
    disk.Write(editedPage, "{\"name\":\"Radar\",\"external\":1}");
    ASSERT_TRUE(PollAfterCycle(watcher));
    ForgetAssetRevisionsAfterReportedChange(known);

    // A global rename then rewrites the other page only and re-arms with what it wrote.
    disk.Write(renamedPage, "{\"name\":\"Home\"}");
    RearmLikeTheEditor(watcher, known, {{renamedPage, disk.Revision(renamedPage)}}, layout, false);
    ASSERT_EQ(known.count(renamedPage), 1U) << "the editor's own write is armed with its committed revision";
    EXPECT_FALSE(PollAfterCycle(watcher)) << "the edit the user chose to keep was reported a second time";

    // A further external edit is a new event: reported exactly once, on either kind of file.
    disk.Write(editedPage, "{\"name\":\"Radar\",\"external\":2}");
    EXPECT_TRUE(PollAfterCycle(watcher));
    EXPECT_FALSE(PollAfterCycle(watcher));
    disk.WriteKeepingTimestamp(renamedPage, "{\"name\":\"Away\"}");
    EXPECT_TRUE(PollAfterCycle(watcher)) << "an external edit of the file the editor wrote is still reported";
    EXPECT_FALSE(PollAfterCycle(watcher));
}

TEST(EditorAssetWatcherTests, OwnerThreadNeverTouchesTheFilesystem)
{
    FakeDisk disk;
    const std::vector<std::filesystem::path> files = WriteCollection(disk, 32U, 256U);
    editor::EditorAssetWatcher watcher(std::make_unique<FakeProbe>(disk), AssetScanBudget {});

    WatchAndSettle(watcher, files);
    EXPECT_EQ(watcher.WatchedCount(), 32U);
    EXPECT_FALSE(PollAfterCycle(watcher));
    disk.Write(files[7], "changed");
    EXPECT_TRUE(PollAfterCycle(watcher));
    watcher.Clear();
    Settle(watcher);

    EXPECT_GT(disk.MetadataReads(), 0U);
    EXPECT_GT(disk.ContentReads(), 0U);
    EXPECT_FALSE(disk.WasReadFrom(std::this_thread::get_id()));
}

TEST(EditorAssetWatcherTests, RepeatedPollsDoNotQueueMoreThanOneCycle)
{
    FakeDisk disk;
    const std::filesystem::path file = "page.json";
    disk.Write(file, "{}");
    editor::EditorAssetWatcher watcher(std::make_unique<FakeProbe>(disk), AssetScanBudget {});
    WatchAndSettle(watcher, {file});
    const std::size_t readsAfterBaseline = disk.MetadataReads();

    disk.HoldReads();
    for (int poll = 0; poll < 10; ++poll)
    {
        EXPECT_FALSE(watcher.DetectExternalChange());
    }
    ASSERT_TRUE(disk.WaitForHeldRead());
    disk.ReleaseReads();
    Settle(watcher);

    // Ten polls during one pending cycle ran that single cycle, not ten.
    EXPECT_EQ(disk.MetadataReads() - readsAfterBaseline, 1U);
}

TEST(EditorAssetWatcherTests, RearmingWhileACycleIsRunningRejectsItsStaleResult)
{
    FakeDisk disk;
    const std::vector<std::filesystem::path> previousProject = WriteCollection(disk, 100U, 64U);
    const std::filesystem::path nextProject = "next/window.json";
    disk.Write(nextProject, "{}");
    editor::EditorAssetWatcher watcher(std::make_unique<FakeProbe>(disk), AssetScanBudget {});
    WatchAndSettle(watcher, previousProject);
    const std::size_t readsBeforeCycle = disk.MetadataReads();

    // The worker is stopped inside the cycle, on the very file that carries an external edit.
    disk.Write(NumberedFile(0U), "{\"edited\":true}");
    disk.HoldReads();
    EXPECT_FALSE(watcher.DetectExternalChange());
    ASSERT_TRUE(disk.WaitForHeldRead());

    // The editor switches project while that cycle is still running.
    watcher.Watch({nextProject});
    disk.ReleaseReads();
    Settle(watcher);

    // The obsolete cycle stopped after its file in flight; only the new baseline was read afterwards.
    EXPECT_EQ(disk.MetadataReads() - readsBeforeCycle, 2U);
    EXPECT_EQ(watcher.WatchedCount(), 1U);
    EXPECT_FALSE(PollAfterCycle(watcher)) << "a change of the previous project leaked into the new one";
    disk.Write(nextProject, "{\"edited\":true}");
    EXPECT_TRUE(PollAfterCycle(watcher));
}

TEST(EditorAssetWatcherTests, RearmingWhileTheBaselineIsPendingAdoptsOnlyTheLatestFileSet)
{
    FakeDisk disk;
    const std::vector<std::filesystem::path> files = WriteCollection(disk, 200U, 64U);
    AssetScanBudget budget;
    budget.maxFiles = 8U;
    editor::EditorAssetWatcher watcher(std::make_unique<FakeProbe>(disk), budget);

    // Two saves in a row: the second rearm lands while the first baseline is still being captured.
    disk.HoldReads();
    watcher.Watch(files);
    ASSERT_TRUE(disk.WaitForHeldRead());
    disk.Write(files[3], "written by the second save");
    watcher.Watch(files);
    disk.ReleaseReads();
    Settle(watcher);

    EXPECT_FALSE(PollAfterCycle(watcher)) << "the editor's own save surfaced as an external change";
    disk.WriteKeepingTimestamp(files[150], std::string(64U, 'z'));
    bool detected = false;
    for (int poll = 0; poll < 200 && !detected; ++poll)
    {
        detected = PollAfterCycle(watcher);
    }
    EXPECT_TRUE(detected);
}

TEST(EditorAssetWatcherTests, ChangeNotCollectedBeforeAnEditorSaveIsDiscardedByTheRearm)
{
    FakeDisk disk;
    const std::filesystem::path file = "page.json";
    disk.Write(file, "{}");
    editor::EditorAssetWatcher watcher(std::make_unique<FakeProbe>(disk), AssetScanBudget {});
    WatchAndSettle(watcher, {file});

    // The worker publishes an external edit that the editor has not collected yet...
    disk.Write(file, "{\"external\":true}");
    EXPECT_FALSE(watcher.DetectExternalChange());
    Settle(watcher);

    // ...then the editor saves over it and re-arms: its own write must not come back as external.
    disk.Write(file, "{\"saved\":true}");
    WatchAndSettle(watcher, {file});
    EXPECT_FALSE(PollAfterCycle(watcher));
}

TEST(EditorAssetWatcherTests, ClearDiscardsPendingResultsAndStopsScheduling)
{
    FakeDisk disk;
    const std::filesystem::path file = "page.json";
    disk.Write(file, "{}");
    editor::EditorAssetWatcher watcher(std::make_unique<FakeProbe>(disk), AssetScanBudget {});
    WatchAndSettle(watcher, {file});

    disk.Write(file, "{\"external\":true}");
    EXPECT_FALSE(watcher.DetectExternalChange());
    Settle(watcher);
    watcher.Clear();
    Settle(watcher);

    const std::size_t readsAfterClear = disk.MetadataReads();
    EXPECT_FALSE(PollAfterCycle(watcher));
    EXPECT_EQ(disk.MetadataReads(), readsAfterClear);
}

TEST(EditorAssetWatcherTests, DestructionWhileIdleOrNeverUsedJoinsTheWorker)
{
    FakeDisk disk;
    {
        editor::EditorAssetWatcher neverUsed(std::make_unique<FakeProbe>(disk), AssetScanBudget {});
    }
    {
        editor::EditorAssetWatcher idle(std::make_unique<FakeProbe>(disk), AssetScanBudget {});
        WatchAndSettle(idle, WriteCollection(disk, 4U, 16U));
    }
    EXPECT_EQ(disk.MetadataReads(), 4U);
}

namespace
{
void DestroyWatcher(std::unique_ptr<editor::EditorAssetWatcher> watcher, std::promise<void> destroyed)
{
    watcher.reset();
    destroyed.set_value();
}
} // namespace

TEST(EditorAssetWatcherTests, DestructionRacingACycleInProgressJoinsTheWorker)
{
    constexpr std::size_t fileCount = 1000U;
    FakeDisk disk;
    const std::vector<std::filesystem::path> files = WriteCollection(disk, fileCount, 64U);
    auto watcher = std::make_unique<editor::EditorAssetWatcher>(std::make_unique<FakeProbe>(disk), AssetScanBudget {});

    disk.HoldReads();
    watcher->Watch(files);
    ASSERT_TRUE(disk.WaitForHeldRead());

    // The destroying thread starts while the worker is provably blocked inside a filesystem call. Nothing
    // tells this test when the destructor has raised its stop flags, so the read may be released just
    // before or just after them: the destructor then interrupts the cycle either mid-read or between two
    // files. Both orders must end the same way, which is what is asserted below.
    std::promise<void> destroyed;
    std::future<void> destroyedResult = destroyed.get_future();
    std::thread shutdown(DestroyWatcher, std::move(watcher), std::move(destroyed));
    disk.ReleaseReads();
    const std::future_status status = destroyedResult.wait_for(kWorkerDeadline);
    shutdown.join();

    ASSERT_EQ(status, std::future_status::ready) << "the watcher destructor did not return";
    // The worker is joined: the probe it used is destroyed and nothing reads the disk any more.
    const std::size_t readsAtShutdown = disk.MetadataReads();
    std::this_thread::yield();
    EXPECT_EQ(disk.MetadataReads(), readsAtShutdown);
}

// ---------------------------------------------------------------------------------------------------
// On-demand measurement, excluded from normal runs:
//   mfd_editor_tests --gtest_also_run_disabled_tests --gtest_filter=*AssetWatcherBenchmark*
// ---------------------------------------------------------------------------------------------------

namespace
{
/** @brief The former poll: every watched file is stat'ed, read and hashed on the calling thread. */
std::uint64_t LegacySynchronousPoll(const std::vector<std::filesystem::path>& files)
{
    std::uint64_t combined = 0;
    char buffer[4096];
    for (const std::filesystem::path& file : files)
    {
        std::error_code error;
        const std::filesystem::file_time_type writeTime = std::filesystem::last_write_time(file, error);
        const std::uintmax_t size = std::filesystem::file_size(file, error);
        std::uint64_t hash = 14695981039346656037ULL;
        std::ifstream input(file, std::ios::binary);
        while (input)
        {
            input.read(buffer, sizeof(buffer));
            const std::streamsize count = input.gcount();
            for (std::streamsize index = 0; index < count; ++index)
            {
                hash ^= static_cast<unsigned char>(buffer[index]);
                hash *= 1099511628211ULL;
            }
        }
        combined ^= hash + static_cast<std::uint64_t>(size) +
                    static_cast<std::uint64_t>(writeTime.time_since_epoch().count());
    }

    return combined;
}

double MillisecondsSince(const std::chrono::steady_clock::time_point start)
{
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

void MeasureCollection(const std::size_t fileCount)
{
    constexpr std::size_t fileBytes = 16U * 1024U;
    constexpr int polls = 20;
    ScopedTempDir temp;
    std::vector<std::filesystem::path> files;
    files.reserve(fileCount);
    const std::string content(fileBytes, 'a');
    for (std::size_t index = 0; index < fileCount; ++index)
    {
        files.push_back(WriteFile(temp.Path() / ("asset_" + std::to_string(index) + ".json"), content.c_str()));
    }

    std::uint64_t legacyChecksum = 0;
    double legacyWorstMs = 0.0;
    double legacyTotalMs = 0.0;
    for (int poll = 0; poll < polls; ++poll)
    {
        const std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
        legacyChecksum ^= LegacySynchronousPoll(files);
        const double elapsed = MillisecondsSince(start);
        legacyWorstMs = (std::max)(legacyWorstMs, elapsed);
        legacyTotalMs += elapsed;
    }

    editor::EditorAssetWatcher watcher;
    const std::chrono::steady_clock::time_point baselineStart = std::chrono::steady_clock::now();
    watcher.Watch(files);
    const double watchCallMs = MillisecondsSince(baselineStart);
    Settle(watcher);
    const double baselineMs = MillisecondsSince(baselineStart);

    double editorWorstMs = 0.0;
    double editorTotalMs = 0.0;
    double backgroundWorstMs = 0.0;
    double backgroundTotalMs = 0.0;
    bool changed = false;
    for (int poll = 0; poll < polls; ++poll)
    {
        const std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
        changed = watcher.DetectExternalChange() || changed;
        const double editorElapsed = MillisecondsSince(start);
        Settle(watcher);
        const double backgroundElapsed = MillisecondsSince(start);
        editorWorstMs = (std::max)(editorWorstMs, editorElapsed);
        editorTotalMs += editorElapsed;
        backgroundWorstMs = (std::max)(backgroundWorstMs, backgroundElapsed);
        backgroundTotalMs += backgroundElapsed;
    }
    EXPECT_FALSE(changed);

    std::printf("%5zu files x %zu KiB | legacy poll on editor thread: mean %8.3f ms, worst %8.3f ms | "
                "new editor-thread call: mean %7.4f ms, worst %7.4f ms (Watch() %7.4f ms) | "
                "background cycle: mean %8.3f ms, worst %8.3f ms, baseline %9.3f ms | checksum %llu\n",
                fileCount, fileBytes / 1024U, legacyTotalMs / polls, legacyWorstMs, editorTotalMs / polls,
                editorWorstMs, watchCallMs, backgroundTotalMs / polls, backgroundWorstMs, baselineMs,
                static_cast<unsigned long long>(legacyChecksum));
}
} // namespace

TEST(EditorAssetWatcherTests, LoadedJsonChangeBeforeFirstScanIsReportedWithRestoredTimestamp)
{
    ScopedTempDir dir;
    std::filesystem::create_directory(dir.Path() / "reticles");
    const auto window = WriteFile(dir.Path() / "window.json",
        R"json({"reticleLibraryFolder":"reticles","pages":["page.json"]})json");
    const auto page = WriteFile(dir.Path() / "page.json",
        R"json({"name":"Main","layers":[{"id":"default"}]})json");
    mfd::AssetFileRevisions revisions;
    const auto loaded = mfd::JsonLoader().LoadWindowConfigurationForAuthoring(window, revisions);
    ASSERT_EQ(loaded.document.pages.front().name, "Main");
    ASSERT_EQ(revisions.size(), 2U);
    const auto timestamp = revisions.at(page).writeTime;
    WriteFile(page, R"json({"name":"Next","layers":[{"id":"default"}]})json");
    std::filesystem::last_write_time(page, timestamp);

    editor::EditorAssetWatcher watcher;
    watcher.Watch({window, page}, revisions);
    Settle(watcher);
    EXPECT_TRUE(PollAfterCycle(watcher));
    EXPECT_FALSE(PollAfterCycle(watcher));
}

TEST(EditorAssetWatcherTests, UnchangedProjectLoadedForAuthoringRaisesNoChange)
{
    ScopedTempDir dir;
    std::filesystem::create_directory(dir.Path() / "reticles");
    std::filesystem::create_directory(dir.Path() / "widgets");
    const auto window = WriteFile(dir.Path() / "window.json",
        R"json({"apiLevel":1,"reticleLibraryFolder":"reticles","pages":["page.json"]})json");
    const auto page = WriteFile(dir.Path() / "page.json",
        R"json({"name":"Main","layers":[{"id":"default"}],
"staticReticles":[{"id":"mark","template":"cross","layerId":"default"}],
"widgets":[{"id":"Ok","definition":"widgets/button.json"}]})json");
    const auto reticle = WriteFile(dir.Path() / "reticles" / "cross.json",
        R"json({"id":"cross","elements":[{"id":"body","type":"text","text":"+","size":0.04}]})json");
    const auto widget = WriteFile(dir.Path() / "widgets" / "button.json",
        R"json({"schemaVersion":1,"id":"button","type":"button","visuals":[{"state":"normal",
"reticle":{"id":"face","elements":[{"id":"caption","type":"text","text":"OK","size":0.04}]}}]})json");

    mfd::AssetFileRevisions revisions;
    const auto loaded = mfd::JsonLoader().LoadWindowConfigurationForAuthoring(window, revisions);
    ASSERT_EQ(loaded.document.pages.front().widgets.size(), 1U);
    ASSERT_EQ(revisions.size(), 4U) << "window, page, template and widget definition";

    // Armed as the editor arms it after a load. Nothing touched the files: a revision captured
    // differently by the loader and by the disk probe (timestamp, size or content hash) would raise
    // Files changed right after every open.
    mfd::AssetFileRevisions known;
    editor::EditorAssetWatcher watcher;
    RearmLikeTheEditor(watcher, known, std::move(revisions), {window, page, reticle, widget}, true);
    ASSERT_EQ(known.size(), 4U) << "every loaded revision is handed to the worker";
    EXPECT_FALSE(PollAfterCycle(watcher));
    EXPECT_FALSE(PollAfterCycle(watcher));
}

TEST(EditorAssetWatcherTests, LoadedFileDeletionBeforeFirstScanIsReported)
{
    ScopedTempDir dir;
    const auto file = WriteFile(dir.Path() / "page.json", "old");
    mfd::AssetFileRevisions revisions {{file, mfd::MakeAssetFileRevision(
        "old", std::filesystem::last_write_time(file))}};
    ASSERT_TRUE(std::filesystem::remove(file));

    editor::EditorAssetWatcher watcher;
    watcher.Watch({file}, revisions);
    Settle(watcher);
    EXPECT_TRUE(PollAfterCycle(watcher));
    EXPECT_FALSE(PollAfterCycle(watcher));
}

TEST(EditorAssetWatcherTests, SuccessfulWriteRevisionDoesNotReportTheEditorsOwnWrite)
{
    ScopedTempDir dir;
    const auto file = WriteFile(dir.Path() / "page.json", "old");
    mfd::AssetFileRevisions revisions;
    editor::internal::CommitAssetFiles({{file, "new"}}, {}, {}, &revisions);
    ASSERT_EQ(revisions.size(), 1U);

    editor::EditorAssetWatcher watcher;
    watcher.Watch({file}, revisions);
    Settle(watcher);
    EXPECT_FALSE(PollAfterCycle(watcher));
}

TEST(EditorAssetWatcherTests, ExternalWriteAfterCommitBeforeFirstScanIsReported)
{
    ScopedTempDir dir;
    const auto file = WriteFile(dir.Path() / "page.json", "old");
    mfd::AssetFileRevisions revisions;
    editor::internal::CommitAssetFiles({{file, "new"}}, {}, {}, &revisions);
    const auto timestamp = std::filesystem::last_write_time(file);
    WriteFile(file, "ext");
    std::filesystem::last_write_time(file, timestamp);

    editor::EditorAssetWatcher watcher;
    watcher.Watch({file}, revisions);
    Settle(watcher);
    EXPECT_TRUE(PollAfterCycle(watcher));
    EXPECT_FALSE(PollAfterCycle(watcher));
}

TEST(EditorAssetWatcherTests, DISABLED_AssetWatcherBenchmark)
{
    MeasureCollection(100U);
    MeasureCollection(500U);
    MeasureCollection(1000U);
}
