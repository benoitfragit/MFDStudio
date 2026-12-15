/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
#pragma once

/**
 * @file
 * @brief Detects external edits to the authored files currently open in the editor.
 */

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <vector>

#include "mfd/io/AssetFileRevision.h"

namespace editor
{
namespace internal
{
class AssetFileProbe;
struct AssetScanBudget;
} // namespace internal

/**
 * @brief Tracks a set of files and reports external modifications without filesystem work on the caller.
 *
 * @details One persistent worker thread owns the surveillance state and performs every filesystem
 * operation in bounded cycles (a capped number of files and of hashed bytes per cycle). The owner only
 * exchanges small messages with it: @ref Watch hands over a new file set after a load or a save, and
 * @ref DetectExternalChange collects the outcome of the cycles finished so far and schedules the next one.
 *
 * A change is reported when a timestamp or a size differs, when a watched file disappeared or reappeared,
 * or when the content fingerprint differs although the metadata is unchanged (tools that restore
 * timestamps, coarse filesystem clocks). It is the editor's responsibility to re-arm the watcher after it
 * writes those files itself, with the revisions of what it wrote, so only third-party edits surface.
 *
 * @note Content is fingerprinted only up to @ref kMaxFingerprintedBytes per file, a bound enforced while
 * reading; larger files are compared on existence, timestamp and size only. A collection larger than one
 * cycle budget is covered round-robin over several cycles.
 * @note Every public function belongs to one owner thread (the editor thread). The worker never touches
 * editor objects.
 */
class EditorAssetWatcher
{
public:
    /** @brief Largest file whose content is compared when its metadata did not change. */
    static constexpr std::uintmax_t kMaxFingerprintedBytes = mfd::kMaxAssetFingerprintBytes;

    /** @brief Starts the idle worker; it sleeps until files are watched. */
    EditorAssetWatcher();

    /**
     * @brief Starts the worker on an injected filesystem boundary, for deterministic tests.
     * @param probe Filesystem boundary, called from the worker thread only.
     * @param budget Bounds of one surveillance cycle.
     */
    EditorAssetWatcher(std::unique_ptr<internal::AssetFileProbe> probe, const internal::AssetScanBudget& budget);

    /** @brief Stops the worker; waits at most for the file it is currently reading. */
    ~EditorAssetWatcher();

    EditorAssetWatcher(const EditorAssetWatcher&) = delete;
    EditorAssetWatcher& operator=(const EditorAssetWatcher&) = delete;

    /**
     * @brief Replaces the tracked files.
     * @param files Files to track, in any order and spelling: the worker normalizes them. Missing or unreadable
     * files are recorded as absent so that a later reappearance is reported as an external change.
     * @param revisions Known revisions from the bytes loaded or written. A file without one keeps the reference
     * the worker already holds for it; a file watched for the first time is baselined by the worker.
     * @note Returns without touching the filesystem. A change published but not collected yet is discarded for
     * the files given a revision (the caller wrote or read them); for a file that keeps the worker's reference,
     * a change the caller never collected is reported again. After @ref Clear, every file without a revision
     * is baselined as if watched for the first time, even when this call follows before the worker has taken
     * the Clear; a file with a revision takes that revision, as always.
     */
    void Watch(std::vector<std::filesystem::path> files, mfd::AssetFileRevisions revisions = {});

    /**
     * @brief Returns whether a finished cycle found an external change, then schedules the next cycle.
     * @return `true` once per detected edit, deletion or reappearance; the changed file is re-baselined.
     * @note Never blocks on the filesystem. A cycle already scheduled or running is not scheduled twice.
     * A file that exists but cannot be read keeps its baseline fingerprint and is retried on a later cycle
     * instead of raising a false change.
     */
    [[nodiscard]] bool DetectExternalChange();

    /** @brief Stops tracking every file, forgets their references and discards pending results. */
    void Clear() noexcept;

    /**
     * @brief Returns the number of files currently tracked: distinct files once the worker has taken the set,
     * the number of paths handed to @ref Watch until then.
     */
    [[nodiscard]] std::size_t WatchedCount() const noexcept;

    /**
     * @brief Blocks until the worker has no scheduled or running cycle, for tests and tooling.
     * @param timeout Longest time to wait.
     * @return `false` when the worker is still busy after @p timeout.
     * @note Must not be called from the render loop.
     */
    [[nodiscard]] bool WaitUntilIdle(std::chrono::milliseconds timeout);

private:
    class Worker;
    std::unique_ptr<Worker> worker_;
};
} // namespace editor
