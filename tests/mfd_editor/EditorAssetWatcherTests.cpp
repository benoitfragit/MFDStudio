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

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <random>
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

    /** @brief Makes every content read wait until @ref ReleaseReads: the worker is then provably mid-sweep. */
    void HoldContentReads()
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        holdContentReads_ = true;
    }

    void ReleaseReads()
    {
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            holdReads_ = false;
            holdContentReads_ = false;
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
        std::unique_lock<std::mutex> lock(mutex_);
        ++contentReads_;
        ++contentReadsByFile_[file.generic_string()];
        callers_.insert(std::this_thread::get_id());
        lastContentRead_ = file;
        while (holdContentReads_)
        {
            ++heldReaders_;
            changed_.notify_all();
            changed_.wait(lock);
            --heldReaders_;
        }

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

    /** @brief Number of content reads of one file. */
    [[nodiscard]] std::size_t ContentReadsOf(const std::filesystem::path& file)
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        const auto found = contentReadsByFile_.find(file.generic_string());
        return found == contentReadsByFile_.end() ? 0U : found->second;
    }

    /** @brief File whose content was read last: the file a verification sweep has just passed. */
    [[nodiscard]] std::filesystem::path LastContentRead()
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        return lastContentRead_;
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
    std::map<std::string, std::size_t> contentReadsByFile_;
    std::filesystem::path lastContentRead_;
    bool holdReads_ = false;
    bool holdContentReads_ = false;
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

    // The editor hands over the revision of the bytes it wrote, as every Save does; without it the watcher
    // keeps its own reference for a path it already watches.
    const char* const saved = "{\"name\":\"Sonar\"}";
    WriteFile(file, saved);
    std::filesystem::last_write_time(file, baseline);
    watcher.Watch({file}, {{file, mfd::MakeAssetFileRevision(saved, baseline)}});
    Settle(watcher);

    EXPECT_FALSE(PollAfterCycle(watcher));
}

TEST(EditorAssetWatcherTests, RewatchingWithoutARevisionKeepsTheReferenceAndReportsTheEdit)
{
    ScopedTempDir temp;
    const std::filesystem::path file = WriteFile(temp.Path() / "image.png", "{\"name\":\"Radar\"}");

    editor::EditorAssetWatcher watcher;
    WatchAndSettle(watcher, {file});
    const std::filesystem::file_time_type baseline = std::filesystem::last_write_time(file);

    // Not written by the editor (an image, for example): an edit made before the re-arm is still an edit.
    WriteFile(file, "{\"name\":\"Sonar\"}");
    std::filesystem::last_write_time(file, baseline);
    WatchAndSettle(watcher, {file});

    EXPECT_TRUE(PollAfterCycle(watcher));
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
    budget.maxMetadataReads = 64U;
    budget.maxFingerprintFiles = 16U;
    budget.maxFingerprintBytes = 16U * fileBytes;
    constexpr std::size_t metadataSweepCycles = 16U;    // ceil(1000 / 64)
    constexpr std::size_t fingerprintSweepCycles = 63U; // ceil(1000 / 16)
    // Baselines have their own allowance (at least one 4 MiB file), verification its credit.
    const std::uintmax_t cycleCap =
        kMaxFingerprintedAssetBytes + budget.maxFingerprintBytes + kMaxFingerprintedAssetBytes;

    // The files have no revision: the metadata sweep baselines 64 of them per cycle, metadata and content.
    std::size_t baselineCycles = 0;
    while (surveillance.BaselinePending() && baselineCycles < fingerprintSweepCycles)
    {
        const AssetScanReport report = surveillance.RunCycle(budget, kNeverInterrupted);
        EXPECT_FALSE(report.changed);
        EXPECT_LE(report.metadataReads, budget.maxMetadataReads);
        EXPECT_LE(report.filesFingerprinted, budget.maxMetadataReads + budget.maxFingerprintFiles);
        EXPECT_LE(report.bytesFingerprinted, cycleCap);
        ++baselineCycles;
    }
    EXPECT_FALSE(surveillance.BaselinePending());
    EXPECT_EQ(baselineCycles, metadataSweepCycles);

    // A steady state cycle costs the same bounded work whatever the collection size.
    const std::size_t metadataBefore = disk.MetadataReads();
    const std::size_t contentBefore = disk.ContentReads();
    EXPECT_FALSE(surveillance.RunCycle(budget, kNeverInterrupted).changed);
    EXPECT_EQ(disk.MetadataReads() - metadataBefore, budget.maxMetadataReads);
    EXPECT_EQ(disk.ContentReads() - contentBefore, 16U);

    // Every file is still reached: metadata within one metadata sweep, content within one content sweep.
    disk.Write(NumberedFile(500U), std::string(fileBytes, 'b'));
    EXPECT_EQ(CountChangedCycles(surveillance, budget, metadataSweepCycles), 1U);
    disk.WriteKeepingTimestamp(NumberedFile(977U), std::string(fileBytes, 'c'));
    EXPECT_EQ(CountChangedCycles(surveillance, budget, fingerprintSweepCycles), 1U);
    EXPECT_EQ(CountChangedCycles(surveillance, budget, fingerprintSweepCycles), 0U);
}

TEST(AssetFileSurveillanceTests, LargeFileWaitsForCreditButCannotStarve)
{
    FakeDisk disk;
    FakeProbe probe(disk);
    const std::filesystem::path large = "a_large.json";
    const std::filesystem::path small = "b_small.json";
    disk.Write(large, std::string(static_cast<std::size_t>(kMaxFingerprintedAssetBytes), 'a'));
    disk.Write(small, "{}");
    AssetFileSurveillance surveillance(probe);
    surveillance.Rearm(NormalizeWatchedFiles({large, small}));

    // The baseline allowance covers one file of the largest size per cycle: the small file is baselined in
    // the second cycle. Verification gets a quarter of the largest file per cycle: the large file waits up
    // to four cycles for its credit.
    AssetScanBudget budget;
    budget.maxFingerprintBytes = kMaxFingerprintedAssetBytes / 4U;
    const std::uintmax_t cycleCap = budget.maxFingerprintBytes + kMaxFingerprintedAssetBytes;
    EXPECT_EQ(CompleteBaseline(surveillance, budget, 8U), 2U);

    disk.WriteKeepingTimestamp(large, std::string(static_cast<std::size_t>(kMaxFingerprintedAssetBytes), 'b'));
    std::size_t cycles = 0;
    bool reported = false;
    while (!reported && cycles < 6U)
    {
        const AssetScanReport report = surveillance.RunCycle(budget, kNeverInterrupted);
        EXPECT_LE(report.bytesFingerprinted, cycleCap);
        reported = report.changed;
        ++cycles;
    }
    EXPECT_TRUE(reported) << "the large file starved";

    disk.WriteKeepingTimestamp(small, "[]");
    EXPECT_EQ(CountChangedCycles(surveillance, budget, 6U), 1U) << "the small file starved behind the large one";
}

TEST(AssetFileSurveillanceTests, ContentReadsAverageAtMostTheByteBudgetPerCycle)
{
    // Image-sized files that each exceed the per-cycle byte budget, armed as after a load.
    FakeDisk disk;
    FakeProbe probe(disk);
    std::vector<std::filesystem::path> files;
    for (std::size_t index = 0; index < 8U; ++index)
    {
        files.push_back(NumberedFile(index));
        disk.Write(files.back(), std::string(3U * 1024U * 1024U, 'a'));
    }
    files = NormalizeWatchedFiles(std::move(files));
    mfd::AssetFileRevisions revisions;
    for (const std::filesystem::path& file : files)
    {
        revisions.emplace(file, disk.Revision(file));
    }
    AssetFileSurveillance surveillance(probe);
    std::vector<std::filesystem::path> armed = files;
    surveillance.Rearm(std::move(armed), revisions);

    const AssetScanBudget budget;
    constexpr std::size_t cycles = 60U;
    std::uintmax_t total = 0;
    for (std::size_t cycle = 0; cycle < cycles; ++cycle)
    {
        const AssetScanReport report = surveillance.RunCycle(budget, kNeverInterrupted);
        EXPECT_FALSE(report.changed);
        EXPECT_LE(report.bytesFingerprinted, budget.maxFingerprintBytes + kMaxFingerprintedAssetBytes);
        total += report.bytesFingerprinted;
    }

    // The credit starts empty, so over any run of cycles no more than one budget per cycle is read.
    EXPECT_LE(total, cycles * budget.maxFingerprintBytes);
    EXPECT_GT(total, 0U);
}

TEST(AssetFileSurveillanceTests, DefaultBudgetIsTheDocumentedOne)
{
    // The handbook and EditorAssetSurveillance.h quote these numbers and the latency bound derived from them.
    const AssetScanBudget budget;
    EXPECT_EQ(budget.maxMetadataReads, 2048U);
    EXPECT_EQ(budget.maxFingerprintFiles, 64U);
    EXPECT_EQ(budget.maxFingerprintBytes, 512U * 1024U);
    EXPECT_EQ(budget.maxBaselineBytes, kMaxFingerprintedAssetBytes);
}

TEST(AssetFileSurveillanceTests, ZeroBudgetStillMakesProgress)
{
    FakeDisk disk;
    FakeProbe probe(disk);
    AssetFileSurveillance surveillance(probe);
    surveillance.Rearm(NormalizeWatchedFiles(WriteCollection(disk, 4U, 16U)));

    // Values below one behave as one, and the baseline allowance never drops below one file of the
    // largest size: one metadata read per cycle baselines the four files in four cycles.
    AssetScanBudget budget;
    budget.maxMetadataReads = 0U;
    budget.maxFingerprintFiles = 0U;
    budget.maxFingerprintBytes = 0U;
    budget.maxBaselineBytes = 0U;
    EXPECT_EQ(CompleteBaseline(surveillance, budget, 16U), 4U);

    // One byte of verification credit per cycle: a 16-byte file is compared every sixteen cycles, so one
    // sweep of the four files takes 64 cycles.
    disk.WriteKeepingTimestamp(NumberedFile(2U), std::string(16U, 'b'));
    EXPECT_EQ(CountChangedCycles(surveillance, budget, 4U * 16U + 16U), 1U);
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
    budget.maxMetadataReads = 8U;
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

    // ...then the editor saves over it and re-arms with the revision of its write: its own write must not
    // come back as external.
    disk.Write(file, "{\"saved\":true}");
    watcher.Watch({file}, {{file, disk.Revision(file)}});
    Settle(watcher);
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

// ---------------------------------------------------------------------------------------------------
// Cost bounds of the surveillance on unchanged collections (F05). Scripted filesystem: 10,000 files cost
// no disk. The real-disk CPU, byte and latency measurements are kept out of the test suite.
// ---------------------------------------------------------------------------------------------------

namespace
{
/** @brief Defaults documented in EditorAssetSurveillance.h and in the editor handbook. */
constexpr std::size_t kDocumentedMetadataReads = 2048U;
constexpr std::size_t kDocumentedFingerprintFiles = 64U;
constexpr std::uintmax_t kDocumentedFingerprintBytes = 512U * 1024U;

/** @brief Sizes of the JSON files of examples/: smallest, median, upper quartile and 90th percentile. */
constexpr std::array<std::size_t, 4> kExampleAssetSizes {110U, 768U, 2048U, 10855U};

std::size_t ExampleAssetSize(const std::size_t index)
{
    return kExampleAssetSizes[index % kExampleAssetSizes.size()];
}

/** @brief Fills the disk with @p count files of realistic sizes; returns them as the watcher keeps them. */
std::vector<std::filesystem::path> WriteRealisticCollection(FakeDisk& disk, const std::size_t count)
{
    std::vector<std::filesystem::path> files;
    files.reserve(count);
    for (std::size_t index = 0; index < count; ++index)
    {
        files.push_back(NumberedFile(index));
        disk.Write(files.back(), std::string(ExampleAssetSize(index), 'a'));
    }

    return NormalizeWatchedFiles(std::move(files));
}

std::uintmax_t RealisticCollectionBytes(const std::size_t count)
{
    std::uintmax_t bytes = 0;
    for (std::size_t index = 0; index < count; ++index)
    {
        bytes += ExampleAssetSize(index);
    }

    return bytes;
}

/** @brief Revisions of every file, as an authoring load captures them. */
mfd::AssetFileRevisions RevisionsOf(FakeDisk& disk, const std::vector<std::filesystem::path>& files)
{
    mfd::AssetFileRevisions revisions;
    for (const std::filesystem::path& file : files)
    {
        revisions.emplace(file, disk.Revision(file));
    }

    return revisions;
}

std::size_t CeilDivide(const std::uintmax_t value, const std::uintmax_t divisor)
{
    return static_cast<std::size_t>((value + divisor - 1U) / divisor);
}

/** @brief Documented worst case, in cycles, for verifying again the content of every file. */
std::size_t DocumentedVerificationBound(const std::size_t files, const std::uintmax_t bytes)
{
    return CeilDivide(files, kDocumentedFingerprintFiles) +
           CeilDivide(bytes + kMaxFingerprintedAssetBytes, kDocumentedFingerprintBytes) + 3U;
}

/** @brief Runs cycles until one reports a change; returns how many ran, or `maxCycles + 1` if none did. */
std::size_t CyclesUntilChange(AssetFileSurveillance& surveillance, const std::size_t maxCycles)
{
    for (std::size_t cycle = 1; cycle <= maxCycles; ++cycle)
    {
        if (surveillance.RunCycle(AssetScanBudget {}, kNeverInterrupted).changed)
        {
            return cycle;
        }
    }

    return maxCycles + 1U;
}

/** @brief Arms @p surveillance as after an authoring load: every file comes with its loaded revision. */
void ArmLikeALoad(AssetFileSurveillance& surveillance, FakeDisk& disk, const std::vector<std::filesystem::path>& files)
{
    std::vector<std::filesystem::path> armed = files;
    surveillance.Rearm(std::move(armed), RevisionsOf(disk, files));
}

class AssetSurveillanceCostTests : public ::testing::TestWithParam<std::size_t>
{
};
} // namespace

TEST_P(AssetSurveillanceCostTests, ArmingWithLoadedRevisionsNeedsOneBoundedCycle)
{
    const std::size_t count = GetParam();
    FakeDisk disk;
    const std::vector<std::filesystem::path> files = WriteRealisticCollection(disk, count);
    FakeProbe probe(disk);
    AssetFileSurveillance surveillance(probe);
    ArmLikeALoad(surveillance, disk, files);

    // The loader already hashed every file: nothing is left to baseline, so no cycle runs back to back.
    const AssetScanReport armed = surveillance.RunCycle(AssetScanBudget {}, kNeverInterrupted);
    EXPECT_FALSE(armed.changed);
    EXPECT_FALSE(surveillance.BaselinePending());
    EXPECT_EQ(armed.metadataReads, (std::min)(count, kDocumentedMetadataReads));
    EXPECT_LE(armed.filesFingerprinted, kDocumentedFingerprintFiles);
}

TEST_P(AssetSurveillanceCostTests, UnchangedCollectionCostsABoundedSteadyCycle)
{
    const std::size_t count = GetParam();
    FakeDisk disk;
    const std::vector<std::filesystem::path> files = WriteRealisticCollection(disk, count);
    FakeProbe probe(disk);
    AssetFileSurveillance surveillance(probe);
    ArmLikeALoad(surveillance, disk, files);

    for (int cycle = 0; cycle < 20; ++cycle)
    {
        const AssetScanReport report = surveillance.RunCycle(AssetScanBudget {}, kNeverInterrupted);
        EXPECT_FALSE(report.changed) << "cycle " << cycle;
        EXPECT_EQ(report.metadataReads, (std::min)(count, kDocumentedMetadataReads)) << "cycle " << cycle;
        EXPECT_EQ(report.filesFingerprinted, (std::min)(count, kDocumentedFingerprintFiles)) << "cycle " << cycle;
        EXPECT_LE(report.bytesFingerprinted, kDocumentedFingerprintBytes) << "cycle " << cycle;
    }
}

TEST_P(AssetSurveillanceCostTests, OrdinaryEditIsReportedWithinOneMetadataSweep)
{
    const std::size_t count = GetParam();
    FakeDisk disk;
    const std::vector<std::filesystem::path> files = WriteRealisticCollection(disk, count);
    FakeProbe probe(disk);
    AssetFileSurveillance surveillance(probe);
    ArmLikeALoad(surveillance, disk, files);
    const std::size_t metadataSweep = CeilDivide(count, kDocumentedMetadataReads);

    for (const std::size_t index : {std::size_t {0}, count / 2U, count - 1U})
    {
        disk.Write(files[index], "{\"edited\":true}");
        EXPECT_LE(CyclesUntilChange(surveillance, metadataSweep), metadataSweep) << files[index];
        EXPECT_EQ(CountChangedCycles(surveillance, AssetScanBudget {}, 2U), 0U) << files[index];
    }
}

TEST_P(AssetSurveillanceCostTests, SameSizeEditWithRestoredTimestampIsReportedWithinTheDocumentedBound)
{
    const std::size_t count = GetParam();
    FakeDisk disk;
    const std::vector<std::filesystem::path> files = WriteRealisticCollection(disk, count);
    FakeProbe probe(disk);
    AssetFileSurveillance surveillance(probe);
    ArmLikeALoad(surveillance, disk, files);
    const std::size_t bound = DocumentedVerificationBound(count, RealisticCollectionBytes(count));
    EXPECT_FALSE(surveillance.RunCycle(AssetScanBudget {}, kNeverInterrupted).changed);

    // Worst case: the file the verification sweep has just passed is edited behind its back.
    const std::filesystem::path justVerified = disk.LastContentRead();
    ASSERT_FALSE(justVerified.empty());
    const std::size_t size = disk.Revision(justVerified).size;
    disk.WriteKeepingTimestamp(justVerified, std::string(static_cast<std::size_t>(size), 'b'));

    const std::size_t cycles = CyclesUntilChange(surveillance, bound);
    EXPECT_LE(cycles, bound) << "a same-size edit with a restored timestamp was not reported within the bound";
    // These files are small: 64 of them fit in one cycle's credit, so the file budget sets the pace. One
    // sweep after the edited file, plus the partial cycles at both ends.
    EXPECT_LE(cycles, CeilDivide(count, kDocumentedFingerprintFiles) + 2U)
        << "verification slower than 64 files a cycle";
    EXPECT_EQ(CountChangedCycles(surveillance, AssetScanBudget {}, 3U), 0U);
}

TEST_P(AssetSurveillanceCostTests, RearmsBySavesDoNotRestartTheVerificationSweep)
{
    const std::size_t count = GetParam();
    FakeDisk disk;
    const std::vector<std::filesystem::path> files = WriteRealisticCollection(disk, count);
    FakeProbe probe(disk);
    AssetFileSurveillance surveillance(probe);
    mfd::AssetFileRevisions known = RevisionsOf(disk, files);
    std::vector<std::filesystem::path> armed = files;
    surveillance.Rearm(std::move(armed), known);
    const std::size_t bound = DocumentedVerificationBound(count, RealisticCollectionBytes(count));

    // An external tool edits the last file and restores its timestamp, while the editor keeps saving
    // another file every eight cycles and re-arms with the revisions it holds, as a Save does. Eight
    // cycles verify 512 files: fewer than one sweep of 1,000 or 10,000 files.
    const std::filesystem::path& edited = files.back();
    disk.WriteKeepingTimestamp(edited, std::string(ExampleAssetSize(count - 1U), 'b'));
    std::size_t cycles = 0;
    std::size_t changes = 0;
    while (changes == 0U && cycles < bound)
    {
        if (cycles % 8U == 7U)
        {
            disk.Write(files.front(), "{\"saved\":" + std::to_string(cycles) + "}");
            known[files.front()] = disk.Revision(files.front());
            armed = files;
            surveillance.Rearm(std::move(armed), known);
        }
        changes += surveillance.RunCycle(AssetScanBudget {}, kNeverInterrupted).changed ? 1U : 0U;
        ++cycles;
    }

    EXPECT_EQ(changes, 1U) << "the external edit was not reported within " << bound << " cycles of saves";
    EXPECT_EQ(CountChangedCycles(surveillance, AssetScanBudget {}, 3U), 0U) << "the editor's saves were reported";
}

INSTANTIATE_TEST_SUITE_P(UnchangedCollections, AssetSurveillanceCostTests, ::testing::Values(100U, 1000U, 10000U));

TEST(EditorAssetWatcherCostTests, ArmingALoadedProjectRunsNoBackToBackCycles)
{
    constexpr std::size_t count = 10000U;
    FakeDisk disk;
    const std::vector<std::filesystem::path> files = WriteRealisticCollection(disk, count);
    editor::EditorAssetWatcher watcher(std::make_unique<FakeProbe>(disk), AssetScanBudget {});

    watcher.Watch(files, RevisionsOf(disk, files));
    Settle(watcher);

    // One cycle ran for the arm, none after it: the loaded revisions need no baseline read.
    EXPECT_EQ(disk.MetadataReads(), kDocumentedMetadataReads);
    EXPECT_LE(disk.ContentReads(), kDocumentedFingerprintFiles);
    EXPECT_FALSE(PollAfterCycle(watcher));
}

TEST(EditorAssetWatcherCostTests, FilesWithoutRevisionsAreBaselinedOnceBeforeTheFirstPoll)
{
    constexpr std::size_t count = 1000U;
    FakeDisk disk;
    const std::vector<std::filesystem::path> files = WriteRealisticCollection(disk, count);
    editor::EditorAssetWatcher watcher(std::make_unique<FakeProbe>(disk), AssetScanBudget {});

    // Images and files the editor holds no revision of are baselined back to back, each read once. The
    // cycle that completes the baseline goes on checking metadata, at most one sweep of it.
    watcher.Watch(files);
    Settle(watcher);
    EXPECT_EQ(disk.ContentReads(), count);
    EXPECT_LE(disk.MetadataReads(), 2U * count);

    disk.WriteKeepingTimestamp(files[count / 2U], std::string(ExampleAssetSize(count / 2U), 'b'));
    const std::size_t bound = DocumentedVerificationBound(count, RealisticCollectionBytes(count));
    bool detected = false;
    for (std::size_t poll = 0; poll < bound && !detected; ++poll)
    {
        detected = PollAfterCycle(watcher);
    }
    EXPECT_TRUE(detected) << "the baseline taken before the first poll did not include the content";
}

TEST(EditorAssetWatcherCostTests, SaveDuringAVerificationSweepIsNotReportedAndTheSweepGoesOn)
{
    constexpr std::size_t count = 1000U;
    FakeDisk disk;
    const std::vector<std::filesystem::path> files = WriteRealisticCollection(disk, count);
    editor::EditorAssetWatcher watcher(std::make_unique<FakeProbe>(disk), AssetScanBudget {});
    mfd::AssetFileRevisions known;
    RearmLikeTheEditor(watcher, known, RevisionsOf(disk, files), files, true);

    // The worker is stopped inside a content read of a scheduled cycle when the editor saves.
    disk.HoldContentReads();
    EXPECT_FALSE(watcher.DetectExternalChange());
    ASSERT_TRUE(disk.WaitForHeldRead());
    disk.Write(files.front(), "{\"saved\":true}");
    mfd::AssetFileRevisions captured {{files.front(), disk.Revision(files.front())}};
    std::vector<std::filesystem::path> watched = MergeWatchedAssetRevisions(known, std::move(captured), files, false);
    watcher.Watch(std::move(watched), known);
    disk.ReleaseReads();
    Settle(watcher);

    EXPECT_FALSE(PollAfterCycle(watcher)) << "the editor's own save surfaced as an external change";
    disk.WriteKeepingTimestamp(files.back(), std::string(ExampleAssetSize(count - 1U), 'b'));
    const std::size_t bound = DocumentedVerificationBound(count, RealisticCollectionBytes(count));
    std::size_t reports = 0;
    for (std::size_t poll = 0; poll < bound; ++poll)
    {
        reports += PollAfterCycle(watcher) ? 1U : 0U;
    }
    EXPECT_EQ(reports, 1U);
}

TEST(EditorAssetWatcherCostTests, ShutdownDuringAVerificationSweepJoinsTheWorker)
{
    constexpr std::size_t count = 1000U;
    FakeDisk disk;
    const std::vector<std::filesystem::path> files = WriteRealisticCollection(disk, count);
    auto watcher = std::make_unique<editor::EditorAssetWatcher>(std::make_unique<FakeProbe>(disk), AssetScanBudget {});
    watcher->Watch(files, RevisionsOf(disk, files));
    Settle(*watcher);

    disk.HoldContentReads();
    EXPECT_FALSE(watcher->DetectExternalChange());
    ASSERT_TRUE(disk.WaitForHeldRead());
    const std::size_t metadataReadsAtHold = disk.MetadataReads();
    const std::size_t contentReadsAtHold = disk.ContentReads();

    // As in DestructionRacingACycleInProgressJoinsTheWorker, the read may be released before or after the
    // destructor raises its stop flags; both orders must end with the worker joined.
    std::promise<void> destroyed;
    std::future<void> destroyedResult = destroyed.get_future();
    std::thread shutdown(DestroyWatcher, std::move(watcher), std::move(destroyed));
    disk.ReleaseReads();
    const std::future_status status = destroyedResult.wait_for(kWorkerDeadline);
    shutdown.join();

    ASSERT_EQ(status, std::future_status::ready) << "the watcher destructor did not return";
    // Whichever order, the cycle in flight ends within its own budget and no cycle starts after the stop:
    // a new cycle would read metadata first.
    EXPECT_EQ(disk.MetadataReads(), metadataReadsAtHold) << "a cycle ran after the watcher was stopped";
    EXPECT_LT(disk.ContentReads() - contentReadsAtHold, kDocumentedFingerprintFiles);
}

// ---------------------------------------------------------------------------------------------------
// Progress of the content verification whatever else spends filesystem work (review R4B-01, R4B-05).
// ---------------------------------------------------------------------------------------------------

namespace
{
/** @brief Writes @p bytes bytes at @p file and returns it. */
std::filesystem::path WriteSized(FakeDisk& disk, const std::filesystem::path& file, const std::size_t bytes)
{
    disk.Write(file, std::string(bytes, 'a'));
    return file;
}

/** @brief Total size of @p files on the fake disk. */
std::uintmax_t BytesOf(FakeDisk& disk, const std::vector<std::filesystem::path>& files)
{
    std::uintmax_t bytes = 0;
    for (const std::filesystem::path& file : files)
    {
        bytes += disk.Revision(file).size;
    }

    return bytes;
}

/**
 * @brief Re-arms as a Save does: the saved file gets its new revision, every other known revision is kept,
 * files without a revision are baselined again. Runs the back-to-back cycles the worker runs for them.
 * @return Number of those cycles that reported a change.
 */
std::size_t SaveAndRearm(AssetFileSurveillance& surveillance, FakeDisk& disk, mfd::AssetFileRevisions& known,
                         const std::vector<std::filesystem::path>& files, const std::filesystem::path& saved,
                         const std::size_t serial)
{
    disk.Write(saved, "{\"save\":" + std::to_string(serial) + "}");
    known[saved] = disk.Revision(saved);
    std::vector<std::filesystem::path> armed = files;
    surveillance.Rearm(std::move(armed), known);
    std::size_t changes = 0;
    // The arm cycle, then the back-to-back ones while a baseline is pending (bounded by the file count).
    for (std::size_t cycle = 0; cycle <= files.size(); ++cycle)
    {
        changes += surveillance.RunCycle(AssetScanBudget {}, kNeverInterrupted).changed ? 1U : 0U;
        if (!surveillance.BaselinePending())
        {
            break;
        }
    }

    return changes;
}

/**
 * @brief Runs poll cycles, saving every @p savePeriod of them, until a change is reported.
 * @return The poll cycles that ran; `maxPolls + 1` when nothing was reported. Arm and back-to-back cycles
 * are not counted: the bound is checked against the poll cycles alone, which is stricter.
 */
std::size_t PollsUntilChangeWhileSaving(AssetFileSurveillance& surveillance, FakeDisk& disk,
                                        mfd::AssetFileRevisions& known, const std::vector<std::filesystem::path>& files,
                                        const std::filesystem::path& saved, const std::size_t savePeriod,
                                        const std::size_t maxPolls, std::size_t& reports)
{
    for (std::size_t poll = 1; poll <= maxPolls; ++poll)
    {
        if (poll % savePeriod == 0U)
        {
            reports += SaveAndRearm(surveillance, disk, known, files, saved, poll);
        }
        if (surveillance.RunCycle(AssetScanBudget {}, kNeverInterrupted).changed)
        {
            ++reports;
            return poll;
        }
        if (reports > 0U)
        {
            return poll;
        }
    }

    return maxPolls + 1U;
}
} // namespace

TEST(AssetVerificationProgressTests, FrequentSavesWithAnImageKeepTheVerificationSweepMoving)
{
    // 200 JSON files, one 4 MiB image that never has a revision, 200 more JSON files: the edited file sits
    // behind the image, which is re-baselined at every save.
    for (const std::size_t savePeriod : {std::size_t {2}, std::size_t {3}, std::size_t {4}})
    {
        FakeDisk disk;
        std::vector<std::filesystem::path> files;
        mfd::AssetFileRevisions known;
        for (std::size_t index = 0; index < 200U; ++index)
        {
            files.push_back(WriteSized(disk, "assets/a_" + std::to_string(1000U + index) + ".json", 768U));
            files.push_back(WriteSized(disk, "assets/z_" + std::to_string(1000U + index) + ".json", 768U));
        }
        for (const std::filesystem::path& file : files)
        {
            known.emplace(file, disk.Revision(file));
        }
        files.push_back(WriteSized(disk, "assets/m_image.png", static_cast<std::size_t>(kMaxFingerprintedAssetBytes)));
        files = NormalizeWatchedFiles(std::move(files));
        const std::size_t bound = DocumentedVerificationBound(files.size(), BytesOf(disk, files));

        FakeProbe probe(disk);
        AssetFileSurveillance surveillance(probe);
        const std::filesystem::path& saved = files.front();
        SaveAndRearm(surveillance, disk, known, files, saved, 0U);
        const std::filesystem::path& edited = files.back();
        disk.WriteKeepingTimestamp(edited, std::string(768U, 'b'));

        std::size_t reports = 0;
        const std::size_t polls =
            PollsUntilChangeWhileSaving(surveillance, disk, known, files, saved, savePeriod, 10U * bound, reports);
        EXPECT_LE(polls, bound) << "save every " << savePeriod << " cycles: the edit behind the image was not "
                                << "reported within the bound of " << bound << " cycles";
        EXPECT_EQ(reports, 1U) << "save every " << savePeriod << " cycles";
    }
}

TEST(AssetVerificationProgressTests, RandomizedSavesNeverDelayVerificationBeyondTheBound)
{
    std::mt19937 random(20261215U);
    for (int trial = 0; trial < 12; ++trial)
    {
        FakeDisk disk;
        const std::size_t count = std::uniform_int_distribution<std::size_t>(20U, 400U)(random);
        const std::size_t savePeriod = std::uniform_int_distribution<std::size_t>(1U, 6U)(random);
        std::vector<std::filesystem::path> files;
        std::vector<std::filesystem::path> images;
        mfd::AssetFileRevisions known;
        for (std::size_t index = 0; index < count; ++index)
        {
            const std::filesystem::path file = "assets/f_" + std::to_string(10000U + index) + ".json";
            const bool midSized = std::uniform_int_distribution<int>(0, 4)(random) == 0;
            const std::size_t bytes =
                midSized ? std::uniform_int_distribution<std::size_t>(8U * 1024U, 16U * 1024U)(random)
                         : ExampleAssetSize(index);
            files.push_back(WriteSized(disk, file, bytes));
            known.emplace(file, disk.Revision(file));
        }
        const std::size_t imageCount = std::uniform_int_distribution<std::size_t>(0U, 2U)(random);
        for (std::size_t index = 0; index < imageCount; ++index)
        {
            const std::size_t bytes = std::uniform_int_distribution<std::size_t>(
                256U * 1024U, static_cast<std::size_t>(kMaxFingerprintedAssetBytes))(random);
            const std::size_t position = std::uniform_int_distribution<std::size_t>(10000U, 10000U + count)(random);
            files.push_back(WriteSized(disk, "assets/f_" + std::to_string(position) + "_image.png", bytes));
        }
        files = NormalizeWatchedFiles(std::move(files));
        const std::size_t bound = DocumentedVerificationBound(files.size(), BytesOf(disk, files));

        FakeProbe probe(disk);
        AssetFileSurveillance surveillance(probe);
        const std::filesystem::path saved = "assets/f_10000.json";
        SaveAndRearm(surveillance, disk, known, files, saved, 0U);
        const std::size_t warmUp = std::uniform_int_distribution<std::size_t>(0U, 20U)(random);
        for (std::size_t cycle = 0; cycle < warmUp; ++cycle)
        {
            ASSERT_FALSE(surveillance.RunCycle(AssetScanBudget {}, kNeverInterrupted).changed) << "trial " << trial;
        }

        // A JSON file other than the saved one; worst case when it is the one the sweep has just passed.
        std::filesystem::path edited = disk.LastContentRead();
        if (edited.empty() || edited == saved || edited.extension() != ".json")
        {
            const std::size_t index = std::uniform_int_distribution<std::size_t>(0U, count - 2U)(random);
            edited = "assets/f_" + std::to_string(10001U + index) + ".json";
        }
        const std::size_t size = static_cast<std::size_t>(disk.Revision(edited).size);
        disk.WriteKeepingTimestamp(edited, std::string(size, 'b'));

        std::size_t reports = 0;
        const std::size_t polls =
            PollsUntilChangeWhileSaving(surveillance, disk, known, files, saved, savePeriod, 10U * bound, reports);
        EXPECT_LE(polls, bound) << "trial " << trial << ": " << count << " files, " << imageCount
                                << " images, save every " << savePeriod << " cycles";
        EXPECT_EQ(reports, 1U) << "trial " << trial;
    }
}

TEST(AssetVerificationProgressTests, ContinuouslyRewrittenFileDoesNotStallVerification)
{
    for (const std::size_t liveBytes : {std::size_t {600U * 1024U}, std::size_t {1024U * 1024U}})
    {
        FakeDisk disk;
        const std::filesystem::path live = WriteSized(disk, "assets/a_live.json", liveBytes);
        const std::filesystem::path waiting = WriteSized(disk, "assets/b_large.json", 2U * 1024U * 1024U);
        const std::filesystem::path target = WriteSized(disk, "assets/c_target.json", 768U);
        const std::vector<std::filesystem::path> files = NormalizeWatchedFiles({live, waiting, target});
        const std::size_t bound = DocumentedVerificationBound(files.size(), BytesOf(disk, files));
        mfd::AssetFileRevisions known = RevisionsOf(disk, files);
        FakeProbe probe(disk);
        AssetFileSurveillance surveillance(probe);
        std::vector<std::filesystem::path> armed = files;
        surveillance.Rearm(std::move(armed), known);

        // Another program rewrites one file every cycle; every cycle reports it, so progress is read on the
        // probe: the target's content must be compared within the bound.
        const std::size_t targetReadsBefore = disk.ContentReadsOf(target);
        std::size_t cycles = 0;
        while (disk.ContentReadsOf(target) == targetReadsBefore && cycles < 10U * bound)
        {
            disk.Write(live, std::string(liveBytes, cycles % 2U == 0U ? 'b' : 'c'));
            EXPECT_TRUE(surveillance.RunCycle(AssetScanBudget {}, kNeverInterrupted).changed);
            ++cycles;
        }
        EXPECT_LE(cycles, bound) << liveBytes << " bytes rewritten every cycle stalled the verification";
    }
}

TEST(AssetVerificationProgressTests, SameSizeEditIsReportedWithinTheBoundWhenTheCreditBinds)
{
    // 12 KiB files: 64 of them exceed one cycle's credit, so the byte budget sets the pace. Two files of
    // the largest fingerprinted size make the sweep wait for credit.
    FakeDisk disk;
    std::vector<std::filesystem::path> files;
    for (std::size_t index = 0; index < 1000U; ++index)
    {
        files.push_back(WriteSized(disk, NumberedFile(index), 12U * 1024U));
    }
    const std::size_t largest = static_cast<std::size_t>(kMaxFingerprintedAssetBytes);
    files.push_back(WriteSized(disk, "assets/file_250_large.json", largest));
    files.push_back(WriteSized(disk, "assets/file_750_large.json", largest));
    files = NormalizeWatchedFiles(std::move(files));
    const std::size_t bound = DocumentedVerificationBound(files.size(), BytesOf(disk, files));
    FakeProbe probe(disk);
    AssetFileSurveillance surveillance(probe);
    ArmLikeALoad(surveillance, disk, files);
    EXPECT_FALSE(surveillance.RunCycle(AssetScanBudget {}, kNeverInterrupted).changed);

    const std::filesystem::path justVerified = disk.LastContentRead();
    ASSERT_FALSE(justVerified.empty());
    disk.WriteKeepingTimestamp(justVerified, std::string(12U * 1024U, 'b'));
    EXPECT_LE(CyclesUntilChange(surveillance, bound), bound);
}

TEST(AssetVerificationProgressTests, MetadataSweepChecksExactly2048FilesPerCycle)
{
    for (const std::size_t count : {std::size_t {2048}, std::size_t {2049}})
    {
        FakeDisk disk;
        const std::vector<std::filesystem::path> files = WriteRealisticCollection(disk, count);
        FakeProbe probe(disk);
        AssetFileSurveillance surveillance(probe);
        ArmLikeALoad(surveillance, disk, files);
        EXPECT_EQ(surveillance.RunCycle(AssetScanBudget {}, kNeverInterrupted).metadataReads, kDocumentedMetadataReads)
            << count;

        // The arm cycle checked the files 0 to 2047. The file at index 2047 is now the one the metadata sweep
        // reaches last: every cycle covers it at 2,048 files, it waits one more cycle at 2,049.
        disk.Write(files[2047], "{\"edited\":true}");
        const std::size_t expected = count == 2048U ? 1U : 2U;
        EXPECT_EQ(CyclesUntilChange(surveillance, 4U), expected) << count << " files";
    }
}

TEST(AssetVerificationProgressTests, RearmBeforeEveryCycleStillVerifies)
{
    // Worst save cadence: a re-arm before every cycle, so every cycle starts with the image's baseline
    // pending. Verification must still run in each of them.
    FakeDisk disk;
    std::vector<std::filesystem::path> files;
    for (std::size_t index = 0; index < 100U; ++index)
    {
        files.push_back(WriteSized(disk, "assets/a_" + std::to_string(1000U + index) + ".json", 768U));
    }
    mfd::AssetFileRevisions known = RevisionsOf(disk, files);
    files.push_back(WriteSized(disk, "assets/b_image.png", static_cast<std::size_t>(kMaxFingerprintedAssetBytes)));
    files.push_back(WriteSized(disk, "assets/c_target.json", 768U));
    known.emplace("assets/c_target.json", disk.Revision("assets/c_target.json"));
    files = NormalizeWatchedFiles(std::move(files));
    const std::size_t bound = DocumentedVerificationBound(files.size(), BytesOf(disk, files));
    FakeProbe probe(disk);
    AssetFileSurveillance surveillance(probe);
    disk.WriteKeepingTimestamp("assets/c_target.json", std::string(768U, 'b'));

    std::size_t cycles = 0;
    bool reported = false;
    while (!reported && cycles < 10U * bound)
    {
        std::vector<std::filesystem::path> armed = files;
        surveillance.Rearm(std::move(armed), known);
        reported = surveillance.RunCycle(AssetScanBudget {}, kNeverInterrupted).changed;
        ++cycles;
    }
    EXPECT_TRUE(reported);
    EXPECT_LE(cycles, bound) << "a re-arm before every cycle stalled the verification";
}

// ---------------------------------------------------------------------------------------------------
// References kept across re-arms for files without a revision (review R4E-01).
// ---------------------------------------------------------------------------------------------------

namespace
{
/** @brief JSON files with revisions around one image without a revision, as a project after a load. */
std::vector<std::filesystem::path> WriteProjectWithImage(FakeDisk& disk, mfd::AssetFileRevisions& known,
                                                         const std::size_t jsonCount,
                                                         const std::filesystem::path& image,
                                                         const std::size_t imageBytes)
{
    std::vector<std::filesystem::path> files;
    for (std::size_t index = 0; index < jsonCount; ++index)
    {
        files.push_back(WriteSized(disk, "assets/page_" + std::to_string(1000U + index) + ".json", 768U));
        known.emplace(files.back(), disk.Revision(files.back()));
    }
    files.push_back(WriteSized(disk, image, imageBytes));
    return NormalizeWatchedFiles(std::move(files));
}

/** @brief A Save as the editor does it: one file written, its revision merged, every other one kept. */
void SaveOneFile(AssetFileSurveillance& surveillance, FakeDisk& disk, mfd::AssetFileRevisions& known,
                 const std::vector<std::filesystem::path>& files, const std::size_t serial)
{
    disk.Write(files.front(), "{\"save\":" + std::to_string(serial) + "}");
    known[files.front()] = disk.Revision(files.front());
    std::vector<std::filesystem::path> armed = files;
    surveillance.Rearm(std::move(armed), known);
}
} // namespace

TEST(AssetReferenceRearmTests, ImageEditFollowedBySaveIsReported)
{
    FakeDisk disk;
    mfd::AssetFileRevisions known;
    const std::filesystem::path image = "assets/zz_image.png";
    const std::vector<std::filesystem::path> files = WriteProjectWithImage(disk, known, 300U, image, 20000U);
    const std::size_t bound = DocumentedVerificationBound(files.size(), BytesOf(disk, files));
    FakeProbe probe(disk);
    AssetFileSurveillance surveillance(probe);
    std::vector<std::filesystem::path> armed = files;
    surveillance.Rearm(std::move(armed), known);
    EXPECT_EQ(CountChangedCycles(surveillance, AssetScanBudget {}, 20U), 0U);

    // An external tool rewrites the image with the same size and restores its timestamp; one cycle later,
    // before the verification reaches the image, the user saves another file.
    disk.WriteKeepingTimestamp(image, std::string(20000U, 'b'));
    EXPECT_FALSE(surveillance.RunCycle(AssetScanBudget {}, kNeverInterrupted).changed);
    SaveOneFile(surveillance, disk, known, files, 1U);

    EXPECT_EQ(CountChangedCycles(surveillance, AssetScanBudget {}, bound), 1U)
        << "the save took the edited image as its new reference";
}

TEST(AssetReferenceRearmTests, JsonWithoutRevisionKeepsItsReferenceAcrossARearm)
{
    // After Files changed and Keep editing the editor holds no revision: a later Save hands over only the
    // file it wrote. The watcher's own reference of every other file must survive that re-arm.
    FakeDisk disk;
    const std::vector<std::filesystem::path> files = WriteRealisticCollection(disk, 50U);
    FakeProbe probe(disk);
    AssetFileSurveillance surveillance(probe);
    ArmLikeALoad(surveillance, disk, files);
    EXPECT_EQ(CountChangedCycles(surveillance, AssetScanBudget {}, 3U), 0U);

    disk.WriteKeepingTimestamp(files[30], std::string(ExampleAssetSize(30U), 'b'));
    disk.Write(files[0], "{\"save\":1}");
    std::vector<std::filesystem::path> armed = files;
    surveillance.Rearm(std::move(armed), {{files[0], disk.Revision(files[0])}});

    EXPECT_FALSE(surveillance.BaselinePending()) << "files the watcher already knows were baselined again";
    EXPECT_EQ(CountChangedCycles(surveillance, AssetScanBudget {}, 4U), 1U);
}

TEST(AssetReferenceRearmTests, SaveDoesNotReReadFilesWithoutRevision)
{
    // 40 images of 1 MiB: a Save must not read them again (the reference the watcher holds is kept).
    FakeDisk disk;
    mfd::AssetFileRevisions known;
    std::vector<std::filesystem::path> files;
    for (std::size_t index = 0; index < 10U; ++index)
    {
        files.push_back(WriteSized(disk, "assets/page_" + std::to_string(index) + ".json", 768U));
        known.emplace(files.back(), disk.Revision(files.back()));
    }
    for (std::size_t index = 0; index < 40U; ++index)
    {
        files.push_back(WriteSized(disk, "assets/image_" + std::to_string(10U + index) + ".png", 1024U * 1024U));
    }
    files = NormalizeWatchedFiles(std::move(files));
    FakeProbe probe(disk);
    AssetFileSurveillance surveillance(probe);
    std::vector<std::filesystem::path> armed = files;
    surveillance.Rearm(std::move(armed), known);
    CompleteBaseline(surveillance, AssetScanBudget {}, 40U);
    EXPECT_EQ(CountChangedCycles(surveillance, AssetScanBudget {}, 5U), 0U);

    SaveOneFile(surveillance, disk, known, files, 1U);
    EXPECT_FALSE(surveillance.BaselinePending()) << "the save re-baselines the images back to back";
    const AssetScanReport cycle = surveillance.RunCycle(AssetScanBudget {}, kNeverInterrupted);
    EXPECT_FALSE(cycle.changed);
    EXPECT_LE(cycle.filesFingerprinted, kDocumentedFingerprintFiles);
    EXPECT_LE(cycle.bytesFingerprinted, kDocumentedFingerprintBytes + kMaxFingerprintedAssetBytes);
}

TEST(EditorAssetWatcherReferenceTests, ImageChangeNotCollectedBeforeASaveIsStillReported)
{
    FakeDisk disk;
    const std::filesystem::path image = "assets/a_image.png";
    const std::filesystem::path page = "assets/page.json";
    WriteSized(disk, image, 20000U);
    WriteSized(disk, page, 768U);
    editor::EditorAssetWatcher watcher(std::make_unique<FakeProbe>(disk), AssetScanBudget {});
    mfd::AssetFileRevisions known;
    RearmLikeTheEditor(watcher, known, {{page, disk.Revision(page)}}, {image, page}, true);
    EXPECT_FALSE(PollAfterCycle(watcher));

    // The worker detects the image edit; before the editor collects it, the user saves the page.
    disk.Write(image, std::string(20000U, 'b'));
    EXPECT_FALSE(watcher.DetectExternalChange());
    Settle(watcher);
    disk.Write(page, "{\"saved\":true}");
    RearmLikeTheEditor(watcher, known, {{page, disk.Revision(page)}}, {image, page}, false);

    EXPECT_TRUE(PollAfterCycle(watcher)) << "the image edit detected before the save was lost";
    EXPECT_FALSE(PollAfterCycle(watcher));
}

TEST(EditorAssetWatcherReferenceTests, ImageChangeAlreadyReportedIsNotReportedAgainAfterASave)
{
    FakeDisk disk;
    const std::filesystem::path image = "assets/a_image.png";
    const std::filesystem::path page = "assets/page.json";
    WriteSized(disk, image, 20000U);
    WriteSized(disk, page, 768U);
    editor::EditorAssetWatcher watcher(std::make_unique<FakeProbe>(disk), AssetScanBudget {});
    mfd::AssetFileRevisions known;
    RearmLikeTheEditor(watcher, known, {{page, disk.Revision(page)}}, {image, page}, true);

    disk.Write(image, std::string(20000U, 'b'));
    EXPECT_TRUE(PollAfterCycle(watcher));
    ForgetAssetRevisionsAfterReportedChange(known);
    disk.Write(page, "{\"saved\":true}");
    RearmLikeTheEditor(watcher, known, {{page, disk.Revision(page)}}, {image, page}, false);

    EXPECT_FALSE(PollAfterCycle(watcher)) << "a change the editor already collected was reported again";
    EXPECT_FALSE(PollAfterCycle(watcher));
}

TEST(EditorAssetWatcherReferenceTests, ChangeSeenByACycleThatTheSaveInterruptsIsReportedAfterTheSave)
{
    FakeDisk disk;
    const std::filesystem::path image = "assets/a_image.png";
    const std::filesystem::path page = "assets/page.json";
    WriteSized(disk, image, 20000U);
    WriteSized(disk, page, 768U);
    editor::EditorAssetWatcher watcher(std::make_unique<FakeProbe>(disk), AssetScanBudget {});
    mfd::AssetFileRevisions known;
    RearmLikeTheEditor(watcher, known, {{page, disk.Revision(page)}}, {image, page}, true);
    EXPECT_FALSE(PollAfterCycle(watcher));

    // The cycle is stopped on the image's metadata read, which will see the edit; the save re-arms
    // meanwhile, so that cycle's result is discarded.
    disk.Write(image, std::string(20000U, 'b'));
    disk.HoldReads();
    EXPECT_FALSE(watcher.DetectExternalChange());
    ASSERT_TRUE(disk.WaitForHeldRead());
    disk.Write(page, "{\"saved\":true}");
    std::vector<std::filesystem::path> watched =
        MergeWatchedAssetRevisions(known, {{page, disk.Revision(page)}}, {image, page}, false);
    watcher.Watch(std::move(watched), known);
    disk.ReleaseReads();
    Settle(watcher);

    EXPECT_TRUE(PollAfterCycle(watcher)) << "the edit adopted by the interrupted cycle was lost";
    EXPECT_FALSE(PollAfterCycle(watcher));
}

// ---------------------------------------------------------------------------------------------------
// Mechanisms the guarantee rests on, each pinned by a test that fails when it is removed (R4E-02, R4E-03).
// ---------------------------------------------------------------------------------------------------

TEST(AssetSweepMechanismTests, DeletionBeyondOneMetadataSweepIsReportedUnderFrequentSaves)
{
    // 5,000 files take three metadata cycles; a save before every cycle must not restart that sweep.
    FakeDisk disk;
    const std::vector<std::filesystem::path> files = WriteRealisticCollection(disk, 5000U);
    mfd::AssetFileRevisions known = RevisionsOf(disk, files);
    FakeProbe probe(disk);
    AssetFileSurveillance surveillance(probe);
    disk.Remove(files[4000]);

    const std::size_t metadataSweep = CeilDivide(files.size(), kDocumentedMetadataReads);
    std::size_t reports = 0;
    for (std::size_t cycle = 0; cycle < metadataSweep + 1U; ++cycle)
    {
        std::vector<std::filesystem::path> armed = files;
        surveillance.Rearm(std::move(armed), known);
        reports += surveillance.RunCycle(AssetScanBudget {}, kNeverInterrupted).changed ? 1U : 0U;
    }
    EXPECT_EQ(reports, 1U) << "a deletion past file 2,048 was not seen under a save every cycle";
}

TEST(AssetSweepMechanismTests, LargeFileIsVerifiedWhileMidSizedFilesSpendTheCredit)
{
    FakeDisk disk;
    std::vector<std::filesystem::path> files;
    for (std::size_t index = 0; index < 20U; ++index)
    {
        files.push_back(WriteSized(disk, "assets/f_" + std::to_string(10U + index) + ".json", 400U * 1024U));
    }
    const std::filesystem::path large =
        WriteSized(disk, "assets/f_19_large.json", static_cast<std::size_t>(kMaxFingerprintedAssetBytes));
    files.push_back(large);
    files = NormalizeWatchedFiles(std::move(files));
    const std::size_t bound = DocumentedVerificationBound(files.size(), BytesOf(disk, files));
    FakeProbe probe(disk);
    AssetFileSurveillance surveillance(probe);
    ArmLikeALoad(surveillance, disk, files);

    disk.WriteKeepingTimestamp(large, std::string(static_cast<std::size_t>(kMaxFingerprintedAssetBytes), 'b'));
    EXPECT_LE(CyclesUntilChange(surveillance, bound), bound) << "the 4 MiB file starved behind 400 KiB files";
}

TEST(AssetSweepMechanismTests, VerificationCreditNeverExceedsItsCap)
{
    // Four files a cycle: while the small files are swept, the unused credit would grow without a cap; the
    // large files then let one cycle hash far more than one budget plus one largest file.
    FakeDisk disk;
    std::vector<std::filesystem::path> files;
    for (std::size_t index = 0; index < 400U; ++index)
    {
        files.push_back(WriteSized(disk, "assets/a_" + std::to_string(1000U + index) + ".json", 1024U));
    }
    for (std::size_t index = 0; index < 8U; ++index)
    {
        files.push_back(WriteSized(disk, "assets/z_" + std::to_string(index) + ".json",
                                   static_cast<std::size_t>(kMaxFingerprintedAssetBytes)));
    }
    files = NormalizeWatchedFiles(std::move(files));
    FakeProbe probe(disk);
    AssetFileSurveillance surveillance(probe);
    ArmLikeALoad(surveillance, disk, files);

    AssetScanBudget budget;
    budget.maxFingerprintFiles = 4U;
    budget.maxFingerprintBytes = 1024U * 1024U;
    std::uintmax_t largest = 0;
    for (int cycle = 0; cycle < 160; ++cycle)
    {
        largest = (std::max)(largest, surveillance.RunCycle(budget, kNeverInterrupted).bytesFingerprinted);
    }
    EXPECT_LE(largest, budget.maxFingerprintBytes + kMaxFingerprintedAssetBytes);
    EXPECT_GE(largest, kMaxFingerprintedAssetBytes) << "the large files were never reached";
}

TEST(AssetSweepMechanismTests, ContentReadIsBoundedByTheRemainingCredit)
{
    FakeDisk disk;
    const std::filesystem::path file = WriteSized(disk, "assets/page.json", 100U);
    FakeProbe probe(disk);
    AssetFileSurveillance surveillance(probe);
    ArmLikeALoad(surveillance, disk, {file});

    // A writer appends 1 MiB between the size check (100 bytes, affordable) and the read: the read may not
    // hash more than the 512 KiB credit of this first cycle.
    disk.GrowOnNextContentRead(file, 1024U * 1024U);
    const AssetScanReport report = surveillance.RunCycle(AssetScanBudget {}, kNeverInterrupted);
    EXPECT_EQ(report.filesFingerprinted, 1U);
    EXPECT_LE(report.bytesFingerprinted, kDocumentedFingerprintBytes);
}

TEST(AssetSweepMechanismTests, NewReferenceIsTakenInTheCycleThatSeesTheMetadataChange)
{
    // An ordinary edit, then a same-size edit with the timestamp restored before the verification reaches
    // the file: two edits, two reports. Without the reference taken at once, the second edit would become
    // the reference.
    FakeDisk disk;
    const std::vector<std::filesystem::path> files = WriteRealisticCollection(disk, 400U);
    FakeProbe probe(disk);
    AssetFileSurveillance surveillance(probe);
    ArmLikeALoad(surveillance, disk, files);
    EXPECT_FALSE(surveillance.RunCycle(AssetScanBudget {}, kNeverInterrupted).changed);
    const std::filesystem::path edited = disk.LastContentRead();
    ASSERT_FALSE(edited.empty());
    const std::size_t size = static_cast<std::size_t>(disk.Revision(edited).size);

    disk.Write(edited, std::string(size + 1U, 'b'));
    EXPECT_TRUE(surveillance.RunCycle(AssetScanBudget {}, kNeverInterrupted).changed);
    disk.WriteKeepingTimestamp(edited, std::string(size + 1U, 'c'));
    const std::size_t bound = DocumentedVerificationBound(files.size(), BytesOf(disk, files));
    EXPECT_EQ(CountChangedCycles(surveillance, AssetScanBudget {}, bound), 1U) << "the second edit was adopted";
}

TEST(EditorAssetWatcherReferenceTests, WorkerNormalizesTheFilesItIsHanded)
{
    // The editor thread hands the set over as it is; the worker normalizes it before arming.
    FakeDisk disk;
    const std::filesystem::path page = "assets/page.json";
    WriteSized(disk, page, 768U);
    WriteSized(disk, "assets/other.json", 768U);
    editor::EditorAssetWatcher watcher(std::make_unique<FakeProbe>(disk), AssetScanBudget {});
    watcher.Watch({std::filesystem::path("assets") / "." / "page.json", "assets/sub/../page.json", page,
                   "assets/other.json"},
                  {{page, disk.Revision(page)}});
    Settle(watcher);

    EXPECT_EQ(watcher.WatchedCount(), 2U);
    EXPECT_FALSE(PollAfterCycle(watcher)) << "a spelling of page.json was baselined apart from its revision";
    disk.WriteKeepingTimestamp(page, std::string(768U, 'b'));
    EXPECT_TRUE(PollAfterCycle(watcher));
}

TEST(AssetFileSurveillanceTests, NormalizationSortsWhenNormalizingReordersASortedList)
{
    // Sorted as written, out of order once normalized: the already-sorted shortcut must look at the result.
    const std::vector<std::filesystem::path> files = NormalizeWatchedFiles(
        {std::filesystem::path("assets") / "b" / ".." / "z.json", std::filesystem::path("assets") / "c.json",
         std::filesystem::path("assets") / "c.json"});
    ASSERT_EQ(files.size(), 2U);
    EXPECT_EQ(files[0], std::filesystem::path("assets") / "c.json");
    EXPECT_EQ(files[1], std::filesystem::path("assets") / "z.json");
}

// ---------------------------------------------------------------------------------------------------
// Undelivered changes on both detection paths and across several saves; Clear() (review R4V-03, R4V-04).
// ---------------------------------------------------------------------------------------------------

namespace
{
/** @brief An image without a revision and a page with one, armed as after a load, then one quiet poll. */
void ArmImageAndPage(editor::EditorAssetWatcher& watcher, FakeDisk& disk, mfd::AssetFileRevisions& known,
                     const std::filesystem::path& image, const std::filesystem::path& page)
{
    WriteSized(disk, image, 20000U);
    WriteSized(disk, page, 768U);
    RearmLikeTheEditor(watcher, known, {{page, disk.Revision(page)}}, {image, page}, true);
    EXPECT_FALSE(PollAfterCycle(watcher));
}

/** @brief The editor saves the page: writes it and re-arms with its revision. */
void SavePage(editor::EditorAssetWatcher& watcher, FakeDisk& disk, mfd::AssetFileRevisions& known,
              const std::filesystem::path& image, const std::filesystem::path& page, const std::size_t serial)
{
    disk.Write(page, "{\"save\":" + std::to_string(serial) + "}");
    RearmLikeTheEditor(watcher, known, {{page, disk.Revision(page)}}, {image, page}, false);
}
} // namespace

TEST(EditorAssetWatcherReferenceTests, ContentOnlyChangeNotCollectedBeforeASaveIsStillReported)
{
    // Same size, timestamp restored: only the content verification sees this edit.
    FakeDisk disk;
    const std::filesystem::path image = "assets/a_image.png";
    const std::filesystem::path page = "assets/page.json";
    editor::EditorAssetWatcher watcher(std::make_unique<FakeProbe>(disk), AssetScanBudget {});
    mfd::AssetFileRevisions known;
    ArmImageAndPage(watcher, disk, known, image, page);

    disk.WriteKeepingTimestamp(image, std::string(20000U, 'b'));
    EXPECT_FALSE(watcher.DetectExternalChange());
    Settle(watcher);
    SavePage(watcher, disk, known, image, page, 1U);

    EXPECT_TRUE(PollAfterCycle(watcher)) << "the content-only edit detected before the save was lost";
    EXPECT_FALSE(PollAfterCycle(watcher));
}

TEST(EditorAssetWatcherReferenceTests, ChangeNotCollectedSurvivesTwoSaves)
{
    FakeDisk disk;
    const std::filesystem::path image = "assets/a_image.png";
    const std::filesystem::path page = "assets/page.json";
    editor::EditorAssetWatcher watcher(std::make_unique<FakeProbe>(disk), AssetScanBudget {});
    mfd::AssetFileRevisions known;
    ArmImageAndPage(watcher, disk, known, image, page);

    // Detected, not collected; then two saves before the next poll.
    disk.Write(image, std::string(20000U, 'b'));
    EXPECT_FALSE(watcher.DetectExternalChange());
    Settle(watcher);
    SavePage(watcher, disk, known, image, page, 1U);
    SavePage(watcher, disk, known, image, page, 2U);

    EXPECT_TRUE(PollAfterCycle(watcher)) << "the edit was lost by the second save";
    EXPECT_FALSE(PollAfterCycle(watcher));
}

TEST(EditorAssetWatcherReferenceTests, ClearForgetsReferencesEvenWhenTheNextWatchFollowsAtOnce)
{
    // Clear() then Watch() while a cycle runs: the worker takes both hand-overs at once. Clear must still
    // forget the references, as it does when the worker takes them one at a time.
    FakeDisk disk;
    const std::filesystem::path image = "assets/a_image.png";
    const std::filesystem::path page = "assets/page.json";
    editor::EditorAssetWatcher watcher(std::make_unique<FakeProbe>(disk), AssetScanBudget {});
    mfd::AssetFileRevisions known;
    ArmImageAndPage(watcher, disk, known, image, page);

    disk.WriteKeepingTimestamp(image, std::string(20000U, 'b'));
    disk.HoldReads();
    EXPECT_FALSE(watcher.DetectExternalChange());
    ASSERT_TRUE(disk.WaitForHeldRead());
    watcher.Clear();
    watcher.Watch({image, page}, {{page, disk.Revision(page)}});
    disk.ReleaseReads();
    Settle(watcher);

    EXPECT_FALSE(PollAfterCycle(watcher)) << "Clear() followed at once by Watch() kept the old references";
    EXPECT_FALSE(PollAfterCycle(watcher));
}

TEST(EditorAssetWatcherReferenceTests, WatchAfterClearStillDetectsEdits)
{
    // Clear() forgets once: the next file set is watched again.
    FakeDisk disk;
    const std::filesystem::path image = "assets/a_image.png";
    const std::filesystem::path page = "assets/page.json";
    editor::EditorAssetWatcher watcher(std::make_unique<FakeProbe>(disk), AssetScanBudget {});
    mfd::AssetFileRevisions known;
    ArmImageAndPage(watcher, disk, known, image, page);

    watcher.Clear();
    Settle(watcher);
    watcher.Watch({image, page}, {{page, disk.Revision(page)}});
    Settle(watcher);
    EXPECT_FALSE(PollAfterCycle(watcher));

    disk.Write(image, std::string(20000U, 'b'));
    EXPECT_TRUE(PollAfterCycle(watcher)) << "nothing is watched any more after Clear()";
    EXPECT_FALSE(PollAfterCycle(watcher));
}

TEST(EditorAssetWatcherReferenceTests, SaveAfterAClearStillKeepsReferences)
{
    // Clear() forgets once: a later Save keeps the references again, so an edit made just before it is
    // still reported.
    FakeDisk disk;
    const std::filesystem::path image = "assets/a_image.png";
    const std::filesystem::path page = "assets/page.json";
    editor::EditorAssetWatcher watcher(std::make_unique<FakeProbe>(disk), AssetScanBudget {});
    mfd::AssetFileRevisions known;
    ArmImageAndPage(watcher, disk, known, image, page);
    watcher.Clear();
    known.clear();
    RearmLikeTheEditor(watcher, known, {{page, disk.Revision(page)}}, {image, page}, true);
    EXPECT_FALSE(PollAfterCycle(watcher));

    disk.WriteKeepingTimestamp(image, std::string(20000U, 'b'));
    SavePage(watcher, disk, known, image, page, 1U);
    EXPECT_TRUE(PollAfterCycle(watcher)) << "the Save after a Clear() took the edited image as its reference";
    EXPECT_FALSE(PollAfterCycle(watcher));
}
