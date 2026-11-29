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

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <system_error>
#include <unordered_map>
#include <vector>

namespace editor
{
/**
 * @brief Tracks a set of files and reports external modifications.
 *
 * @details The watcher records each file's existence, modification time, size and content fingerprint
 * when @ref Watch is called (after a load or a save). A later poll reports a change when the timestamp
 * or the size differs, when a watched file disappeared or reappeared, or when the content fingerprint
 * differs although the metadata is unchanged (tools that restore timestamps, coarse filesystem clocks).
 * It is the editor's responsibility to re-arm the watcher after it writes those files itself, so only
 * third-party edits surface. The component performs no throttling; callers poll at whatever cadence
 * they prefer.
 *
 * @note Content is fingerprinted only up to @ref kMaxFingerprintedBytes per file so one poll stays
 * bounded; larger files are compared on existence, timestamp and size only.
 */
class EditorAssetWatcher
{
public:
    /** @brief Largest file whose content is compared when its metadata did not change. */
    static constexpr std::uintmax_t kMaxFingerprintedBytes = 4U * 1024U * 1024U;

    /**
     * @brief Records the current state of each file as the new baseline.
     * @param files Files to track. Missing or unreadable files are recorded as absent so that a later
     * reappearance is reported as an external change.
     */
    void Watch(const std::vector<std::filesystem::path>& files)
    {
        states_.clear();
        states_.reserve(files.size());
        for (const std::filesystem::path& file : files)
        {
            states_[file.lexically_normal().generic_string()] = ReadState(file);
        }
    }

    /**
     * @brief Returns whether any watched file changed on disk since the last baseline.
     * @return `true` when at least one tracked file has a different timestamp, size or content, has
     * disappeared, or has reappeared since the baseline was taken.
     * @note Detected files are re-baselined so a single external edit, deletion, or reappearance is
     * reported once. A file that exists but cannot be read during one poll keeps its baseline
     * fingerprint: the comparison is retried on the next poll instead of raising a false change.
     */
    [[nodiscard]] bool DetectExternalChange()
    {
        bool changed = false;
        for (auto& [path, baseline] : states_)
        {
            const WatchedFileState current = ReadState(path);
            if (!Differs(baseline, current))
            {
                // A baseline taken while the file was locked gains its fingerprint on the first readable poll.
                if (!baseline.fingerprint.has_value())
                {
                    baseline.fingerprint = current.fingerprint;
                }
                continue;
            }

            baseline = current;
            changed = true;
        }

        return changed;
    }

    /** @brief Stops tracking every file. */
    void Clear() noexcept
    {
        states_.clear();
    }

    /** @brief Returns the number of files currently tracked. */
    [[nodiscard]] std::size_t WatchedCount() const noexcept
    {
        return states_.size();
    }

private:
    struct WatchedFileState
    {
        bool present = false;
        std::filesystem::file_time_type writeTime {};
        std::uintmax_t size = 0;
        /** @brief Content hash; empty when the file is absent, too large or unreadable. */
        std::optional<std::uint64_t> fingerprint;
    };

    /** @brief Captures existence, timestamp, size and bounded content fingerprint of one file. */
    [[nodiscard]] static WatchedFileState ReadState(const std::filesystem::path& file)
    {
        WatchedFileState state;
        std::error_code error;
        const std::filesystem::file_time_type writeTime = std::filesystem::last_write_time(file, error);
        if (error)
        {
            return state;
        }

        state.present = true;
        state.writeTime = writeTime;
        const std::uintmax_t size = std::filesystem::file_size(file, error);
        if (error)
        {
            return state;
        }

        state.size = size;
        if (size <= kMaxFingerprintedBytes)
        {
            state.fingerprint = FingerprintContent(file);
        }

        return state;
    }

    /** @brief Hashes the file bytes with 64-bit FNV-1a; empty when the file cannot be read. */
    [[nodiscard]] static std::optional<std::uint64_t> FingerprintContent(const std::filesystem::path& file)
    {
        std::ifstream input(file, std::ios::binary);
        if (!input.is_open())
        {
            return std::nullopt;
        }

        std::uint64_t hash = 14695981039346656037ULL;
        char buffer[4096];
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

        return input.bad() ? std::nullopt : std::optional<std::uint64_t> {hash};
    }

    /** @brief Compares two observations; content is compared only when both fingerprints exist. */
    [[nodiscard]] static bool Differs(const WatchedFileState& baseline, const WatchedFileState& current) noexcept
    {
        if (baseline.present != current.present)
        {
            return true;
        }
        if (!current.present)
        {
            return false;
        }
        if (baseline.writeTime != current.writeTime || baseline.size != current.size)
        {
            return true;
        }

        return baseline.fingerprint.has_value() && current.fingerprint.has_value() &&
               *baseline.fingerprint != *current.fingerprint;
    }

    std::unordered_map<std::string, WatchedFileState> states_;
};
} // namespace editor
