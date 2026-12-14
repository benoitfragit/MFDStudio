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

namespace editor
{
namespace internal
{
class AssetFileProbe;
} // namespace internal

/**
 * @brief Tracks a set of files and reports external modifications without filesystem work on the caller.
 *
 * @details One persistent worker thread performs every filesystem operation in bounded cycles. The owner
 * only hands over a file set after a load or a save (@ref Watch) and collects the outcome of finished
 * cycles (@ref DetectExternalChange). A change is reported when a timestamp or a size differs, when a
 * watched file disappeared or reappeared, or when the content fingerprint differs although the metadata
 * is unchanged (tools that restore timestamps, coarse filesystem clocks). It is the editor's
 * responsibility to re-arm the watcher after it writes those files itself, so only third-party edits
 * surface.
 *
 * @note Content is fingerprinted only up to @ref kMaxFingerprintedBytes per file; larger files are
 * compared on existence, timestamp and size only.
 * @note Every public function belongs to one owner thread. The worker never touches editor objects.
 */
class EditorAssetWatcher
{
public:
    /** @brief Largest file whose content is compared when its metadata did not change. */
    static constexpr std::uintmax_t kMaxFingerprintedBytes = 4U * 1024U * 1024U;

    EditorAssetWatcher();
    /** @brief Runs the worker on an injected filesystem boundary, for deterministic tests. */
    explicit EditorAssetWatcher(std::unique_ptr<internal::AssetFileProbe> probe);
    /** @brief Stops the worker; waits at most for the file it is currently reading. */
    ~EditorAssetWatcher();
    EditorAssetWatcher(const EditorAssetWatcher&) = delete;
    EditorAssetWatcher& operator=(const EditorAssetWatcher&) = delete;

    /**
     * @brief Replaces the tracked files; their current state becomes the new baseline.
     * @param files Files to track. Missing or unreadable files are recorded as absent so that a later
     * reappearance is reported as an external change.
     * @note Returns without touching the filesystem. Results of cycles started on the previous file set,
     * including a change not collected yet, are discarded.
     */
    void Watch(std::vector<std::filesystem::path> files);

    /**
     * @brief Returns whether a finished cycle found an external change, then schedules the next cycle.
     * @return `true` once per detected edit, deletion or reappearance; the changed file is re-baselined.
     * @note Never blocks on the filesystem; a cycle already scheduled or running is not scheduled twice.
     * A file that exists but cannot be read keeps its baseline fingerprint and is retried later.
     */
    [[nodiscard]] bool DetectExternalChange();

    /** @brief Stops tracking every file. */
    void Clear() noexcept;

    /** @brief Returns the number of distinct files currently tracked. */
    [[nodiscard]] std::size_t WatchedCount() const noexcept;

    /**
     * @brief Blocks until the worker has no scheduled or running cycle; for tests, never the render loop.
     * @return `false` when the worker is still busy after @p timeout.
     */
    [[nodiscard]] bool WaitUntilIdle(std::chrono::milliseconds timeout);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace editor
