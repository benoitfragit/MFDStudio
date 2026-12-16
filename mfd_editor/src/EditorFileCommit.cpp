/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
#include "internal/EditorFileCommit.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cwctype>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <system_error>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>
#endif

namespace editor::internal
{
namespace
{
void Checkpoint(const FileCommitCheckpoint& checkpoint, const FileCommitPoint point,
                const std::filesystem::path& target)
{
    if (checkpoint)
    {
        checkpoint(point, target);
    }
}

void RemoveTemporary(const std::filesystem::path& path) noexcept
{
    if (!path.empty())
    {
        std::error_code error;
        std::filesystem::remove(path, error);
        if (error)
        {
            // A backup may inherit the original's read-only attribute. Only
            // owned temporary files reach this helper; never alter live assets.
            std::filesystem::permissions(path, std::filesystem::perms::owner_write,
                                         std::filesystem::perm_options::add, error);
            std::filesystem::remove(path, error);
        }
    }
}

std::filesystem::path ReserveSibling(const std::filesystem::path& target, const char* suffix)
{
    static std::atomic<unsigned long long> sequence {0};
    const auto ticks = std::chrono::steady_clock::now().time_since_epoch().count();
    for (unsigned int attempt = 0; attempt < 100U; ++attempt)
    {
        std::filesystem::path candidate = target;
        candidate += std::string(suffix) + std::to_string(ticks) + "_" + std::to_string(sequence++);
#if defined(_WIN32)
        const HANDLE file = CreateFileW(candidate.c_str(), GENERIC_WRITE, 0, nullptr,
                                        CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file != INVALID_HANDLE_VALUE)
        {
            if (!CloseHandle(file))
            {
                const auto error = GetLastError();
                RemoveTemporary(candidate);
                throw std::system_error(static_cast<int>(error), std::system_category(), "Close temporary file");
            }
            return candidate;
        }
        const auto error = GetLastError();
        if (error != ERROR_FILE_EXISTS && error != ERROR_ALREADY_EXISTS)
        {
            throw std::system_error(static_cast<int>(error), std::system_category(), candidate.string());
        }
#else
        const int file = ::open(candidate.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0600);
        if (file >= 0)
        {
            if (::close(file) != 0)
            {
                const int error = errno;
                RemoveTemporary(candidate);
                throw std::system_error(error, std::generic_category(), "Close temporary file");
            }
            return candidate;
        }
        if (errno != EEXIST)
        {
            throw std::system_error(errno, std::generic_category(), candidate.string());
        }
#endif
    }
    throw std::runtime_error("Unable to reserve temporary file beside " + target.string());
}

void Promote(const std::filesystem::path& source, const std::filesystem::path& target,
             const bool replaceExisting)
{
#if defined(_WIN32)
    if (!MoveFileExW(source.c_str(), target.c_str(), replaceExisting ? MOVEFILE_REPLACE_EXISTING : 0))
    {
        throw std::system_error(static_cast<int>(GetLastError()), std::system_category(),
                                "Unable to promote " + source.string() + " to " + target.string());
    }
#else
    if (replaceExisting)
    {
        std::filesystem::rename(source, target);
    }
    else
    {
        // Link creation fails if another writer has created the destination.
        std::filesystem::create_hard_link(source, target);
        RemoveTemporary(source);
    }
#endif
}

void WriteStaged(const std::filesystem::path& staged, const std::filesystem::path& target,
                 const std::string_view content, const FileCommitCheckpoint& checkpoint)
{
    Checkpoint(checkpoint, FileCommitPoint::Stage, target);
    std::ofstream stream;
    stream.exceptions(std::ios::failbit | std::ios::badbit);
    stream.open(staged, std::ios::binary | std::ios::trunc);
    Checkpoint(checkpoint, FileCommitPoint::Write, target);
    stream << content;
    Checkpoint(checkpoint, FileCommitPoint::Flush, target);
    stream.flush();
    Checkpoint(checkpoint, FileCommitPoint::Close, target);
    stream.close();
    Checkpoint(checkpoint, FileCommitPoint::Verify, target);
    std::ifstream verification(staged, std::ios::binary);
    verification.exceptions(std::ios::badbit);
    const std::string actual {std::istreambuf_iterator<char>(verification), std::istreambuf_iterator<char>()};
    if (!verification.is_open() || actual != content)
    {
        throw std::runtime_error("Staged file verification failed: " + staged.string());
    }
}

struct CommitEntry
{
    std::filesystem::path target;
    std::filesystem::path staged;
    std::filesystem::path backup;
    bool changed = false;
    /** @brief The target already holds the bytes to write: it is neither checked for links, staged nor promoted. */
    bool unchanged = false;
};

/**
 * @brief Tells whether @p target already holds exactly @p content, read through a link if it is one.
 * @note Compares the sizes first, then reads in blocks and stops at the first block that differs. Any
 * failure to read answers `false`, so the file is written, and checked, as before.
 */
bool HoldsContent(const std::filesystem::path& target, const std::string_view content)
{
    std::error_code error;
    if (!std::filesystem::is_regular_file(target, error) || error)
    {
        return false;
    }
    const std::uintmax_t size = std::filesystem::file_size(target, error);
    if (error || size != content.size())
    {
        return false;
    }
    std::ifstream input(target, std::ios::binary);
    std::array<char, 16U * 1024U> block {};
    std::size_t offset = 0U;
    while (offset < content.size())
    {
        const std::size_t wanted = std::min(block.size(), content.size() - offset);
        input.read(block.data(), static_cast<std::streamsize>(wanted));
        if (static_cast<std::size_t>(input.gcount()) != wanted ||
            content.compare(offset, wanted, std::string_view(block.data(), wanted)) != 0)
        {
            return false;
        }
        offset += wanted;
    }
    return input.is_open();
}

std::wstring TargetKey(const std::filesystem::path& target)
{
    std::wstring key = std::filesystem::weakly_canonical(target).wstring();
#if defined(_WIN32)
    std::transform(key.begin(), key.end(), key.begin(),
                   [](const wchar_t character) { return static_cast<wchar_t>(std::towlower(character)); });
#endif
    return key;
}

/** @brief Absolute, lexically normal spelling of @p path; @p path normalized when it cannot be made absolute. */
std::filesystem::path NormalizedAssetPath(const std::filesystem::path& path)
{
    std::error_code error;
    const std::filesystem::path absolutePath = std::filesystem::absolute(path, error);
    return error ? path.lexically_normal() : absolutePath.lexically_normal();
}

/** @brief Tells whether @p path holds a `..` component. */
bool HasParentReference(const std::filesystem::path& path)
{
    return std::any_of(path.begin(), path.end(),
                       [](const std::filesystem::path& component) { return component == ".."; });
}

/**
 * @brief Absolute spelling of @p path, with every `..` kept.
 * @note `lexically_normal()` folds `folder/..` without following `folder`: when `folder` is a link, the folded
 * path names another file than the one the system opens. The link check walks the path the system opens.
 */
std::filesystem::path AbsoluteAssetPath(const std::filesystem::path& path)
{
    std::error_code error;
    const std::filesystem::path absolutePath = std::filesystem::absolute(path, error);
    return error ? path : absolutePath;
}

/**
 * @brief Key of the revision of one written file: the path the caller gave, normalized.
 * @note A `..` is folded only once the folders before it are resolved, so that the key names the file written.
 */
std::filesystem::path RevisionKey(const std::filesystem::path& target)
{
    if (!HasParentReference(target))
    {
        return target.lexically_normal();
    }
    std::error_code error;
    const std::filesystem::path folder = std::filesystem::weakly_canonical(target.parent_path(), error);
    return error ? target.lexically_normal() : (folder / target.filename()).lexically_normal();
}

/** @brief ASCII lowercase copy: asset paths are compared the way the rename services compare them. */
std::string AsciiLowercase(std::string text)
{
    for (char& character : text)
    {
        if (character >= 'A' && character <= 'Z')
        {
            character = static_cast<char>(character - 'A' + 'a');
        }
    }
    return text;
}

/**
 * @brief Counts the leading components of @p file that spell @p root, ASCII case ignored.
 * @return 0 when @p root is empty, is not a parent of @p file, or is @p file itself.
 */
std::size_t CountRootComponents(const std::filesystem::path& file, const std::filesystem::path& root)
{
    auto fileComponent = file.begin();
    std::size_t count = 0U;
    for (const std::filesystem::path& rootComponent : root)
    {
        // A trailing separator ends a normalized folder path with an empty component.
        if (rootComponent.empty())
        {
            continue;
        }
        if (fileComponent == file.end() ||
            AsciiLowercase(fileComponent->u8string()) != AsciiLowercase(rootComponent.u8string()))
        {
            return 0U;
        }
        ++fileComponent;
        ++count;
    }
    return fileComponent == file.end() ? 0U : count;
}

/**
 * @brief Counts the leading components of @p file that spell the asset root, whatever the spellings.
 * @param file Path as @ref AbsoluteAssetPath spells it.
 * @param assetRoot Root as the caller gives it.
 * @return 0 when the root is empty or no leading part of @p file is the root.
 * @note The root is normalized here, once, for every caller. The lexical spelling is tried first; otherwise the
 * first leading part of @p file that resolves to the resolved root is the root, so a file spelled through a link
 * above the root, or through the resolved root that a loader keeps, still gets its folders checked.
 */
std::size_t CountAssetRootComponents(const std::filesystem::path& file, const std::filesystem::path& assetRoot)
{
    if (assetRoot.empty())
    {
        return 0U;
    }
    const std::filesystem::path lexicalRoot = NormalizedAssetPath(assetRoot);
    const std::size_t lexicalCount = CountRootComponents(file, lexicalRoot);
    if (lexicalCount > 0U)
    {
        return lexicalCount;
    }
    std::error_code error;
    const std::filesystem::path resolvedRoot = std::filesystem::weakly_canonical(lexicalRoot, error);
    if (error)
    {
        return 0U;
    }
    for (const std::filesystem::path& candidate : AssetRootCandidates(file))
    {
        const std::filesystem::path resolvedCandidate = std::filesystem::weakly_canonical(candidate, error);
        if (!error && resolvedCandidate == resolvedRoot)
        {
            // Counted in the elements the folder walk iterates: `/`, or `C:` and `\`, then each folder.
            return static_cast<std::size_t>(std::distance(candidate.begin(), candidate.end()));
        }
    }
    return 0U;
}

/** @brief Where one link leads, from the folder that holds it; empty when the link cannot be read. */
std::filesystem::path LinkTarget(const std::filesystem::path& link)
{
    std::error_code error;
    const std::filesystem::path target = std::filesystem::read_symlink(link, error);
    if (error)
    {
        return {};
    }
    if (target.is_absolute())
    {
        return target.lexically_normal();
    }
    // A relative target is read from the folder that holds the link, as the system resolves that folder.
    std::filesystem::path folder = link.parent_path();
    if (HasParentReference(folder))
    {
        const std::filesystem::path resolvedFolder = std::filesystem::weakly_canonical(folder, error);
        folder = error ? folder : resolvedFolder;
    }
    return (folder / target).lexically_normal();
}

/** @brief Refusal for an asset file that is itself a symbolic link. */
std::string LinkedFileMessage(const std::filesystem::path& file)
{
    const std::filesystem::path target = LinkTarget(file);
    std::error_code error;
    std::string link = "a symbolic link whose target cannot be read";
    if (!target.empty())
    {
        const std::string leadsTo = std::filesystem::exists(target, error) ? " to '" : " to the missing file '";
        link = "a symbolic link" + leadsTo + target.string() + "'";
    }
    return "'" + file.string() + "' is " + link +
           ". Saves and global renames never write or delete an asset through a link: the link would become a "
           "separate regular file and the file it leads to would keep its old content. Nothing was written, and "
           "the open window keeps its changes: replace the link with the file itself, or remove it, then try again.";
}

/** @brief Refusal for a folder between the asset root and an asset file that is not a plain folder. */
std::string LinkedFolderMessage(const std::filesystem::path& folder,
                                const std::filesystem::path& file,
                                const std::filesystem::file_status status)
{
    const std::filesystem::path target = LinkTarget(folder);
    const std::string link = std::filesystem::is_symlink(status) ? "a symbolic link" : "a junction or another link";
    const std::string leadsTo = target.empty() ? std::string() : " to '" + target.string() + "'";
    return "The folder '" + folder.string() + "' on the path of '" + file.string() + "' is " + link + leadsTo +
           ". Saves and global renames never write or delete an asset through a linked folder: the files behind "
           "it may belong to other projects, which a rename does not scan. Replace the link with the folder "
           "itself, then try again.";
}

/** @brief Refusal for a path whose type cannot be read, so that a link on it cannot be ruled out. */
std::string UnexaminedAssetPathMessage(const std::filesystem::path& path, const std::error_code& error)
{
    return "'" + path.string() + "' could not be examined, so it may be a link that a save or a rename must not "
           "replace: " + error.message();
}

void ValidateTargets(const std::vector<CommitEntry>& entries, const std::filesystem::path& assetRoot)
{
    std::vector<std::wstring> keys;
    keys.reserve(entries.size());
    for (const CommitEntry& entry : entries)
    {
        // Before the collision test: a link and the file it leads to collide, and only the link says what to fix.
        // A file that keeps its bytes is not written, so a link to it is not replaced and is not refused.
        const std::string linkRefusal = entry.unchanged ? std::string() : DescribeLinkOnAssetPath(entry.target, assetRoot);
        if (!linkRefusal.empty())
        {
            throw std::runtime_error(linkRefusal);
        }
        keys.push_back(TargetKey(entry.target));
        if (std::filesystem::exists(entry.target) && !std::filesystem::is_regular_file(entry.target))
        {
            throw std::runtime_error("Asset target is not a regular file: " + entry.target.string());
        }
    }
    std::sort(keys.begin(), keys.end());
    if (std::adjacent_find(keys.begin(), keys.end()) != keys.end())
    {
        throw std::runtime_error("Duplicate or colliding asset transaction targets");
    }
}

void CleanupTransactionFile(const std::filesystem::path& path,
                            const FileCommitCheckpoint& checkpoint,
                            std::string& failures)
{
    if (path.empty()) return;
    try
    {
        Checkpoint(checkpoint, FileCommitPoint::Cleanup, path);
        std::error_code removeError;
        std::filesystem::remove(path, removeError);
        if (removeError)
        {
            // Backups may inherit a read-only attribute. Only owned transaction
            // paths reach this helper; report any failure of the retry as well.
            std::filesystem::permissions(path, std::filesystem::perms::owner_write,
                                         std::filesystem::perm_options::add);
            std::filesystem::remove(path);
        }
    }
    catch (const std::exception& exception)
    {
        failures += "\nCleanup failed for " + path.string() + ": " + exception.what();
    }
}

std::string Rollback(std::vector<CommitEntry>& entries, const FileCommitCheckpoint& checkpoint)
{
    std::string failures;
    for (auto iterator = entries.rbegin(); iterator != entries.rend(); ++iterator)
    {
        CommitEntry& entry = *iterator;
        try
        {
            if (entry.changed)
            {
                Checkpoint(checkpoint, FileCommitPoint::Rollback, entry.target);
                if (!entry.backup.empty())
                {
                    Checkpoint(checkpoint, FileCommitPoint::RestoreBackup, entry.target);
                    Promote(entry.backup, entry.target, true);
                }
                else
                {
                    Checkpoint(checkpoint, FileCommitPoint::RemovePromoted, entry.target);
                    std::filesystem::remove(entry.target);
                }
            }
            CleanupTransactionFile(entry.backup, checkpoint, failures);
        }
        catch (const std::exception& exception)
        {
            failures += "\nRollback failed for " + entry.target.string() + ": " + exception.what();
            failures += entry.backup.empty()
                            ? "; newly created target retained."
                            : "; retained backup: " + entry.backup.string();
        }
        CleanupTransactionFile(entry.staged, checkpoint, failures);
    }
    return failures;
}
}

std::string DescribeLinkOnAssetPath(const std::filesystem::path& file, const std::filesystem::path& assetRoot)
{
    const std::filesystem::path normalizedFile = AbsoluteAssetPath(file);
    const std::size_t rootComponents = CountAssetRootComponents(normalizedFile, assetRoot);
    if (rootComponents > 0U)
    {
        // Every folder strictly between the root and the file; the last component is the file itself.
        std::filesystem::path folder;
        std::size_t component = 0U;
        for (auto iterator = normalizedFile.begin(); std::next(iterator) != normalizedFile.end(); ++iterator)
        {
            folder /= *iterator;
            ++component;
            if (component <= rootComponents)
            {
                continue;
            }
            std::error_code error;
            const std::filesystem::file_status status = std::filesystem::symlink_status(folder, error);
            if (status.type() == std::filesystem::file_type::not_found)
            {
                // Nothing below a missing folder exists, so no link either; the write itself will fail.
                break;
            }
            if (error)
            {
                return UnexaminedAssetPathMessage(folder, error);
            }
            if (status.type() != std::filesystem::file_type::directory)
            {
                return LinkedFolderMessage(folder, normalizedFile, status);
            }
        }
    }

    std::error_code error;
    const std::filesystem::file_status status = std::filesystem::symlink_status(normalizedFile, error);
    if (status.type() == std::filesystem::file_type::not_found)
    {
        return {};
    }
    if (error)
    {
        return UnexaminedAssetPathMessage(normalizedFile, error);
    }
    return std::filesystem::is_symlink(status) ? LinkedFileMessage(normalizedFile) : std::string();
}

std::vector<std::filesystem::path> AssetRootCandidates(const std::filesystem::path& file)
{
    std::vector<std::filesystem::path> candidates;
    if (!file.has_root_directory())
    {
        return candidates;
    }
    // Start from the whole root path (`/`, `C:\`), never from its first element (`C:` alone is drive-relative).
    const std::filesystem::path relative = file.relative_path();
    std::filesystem::path prefix = file.root_path();
    for (auto iterator = relative.begin(); iterator != relative.end() && std::next(iterator) != relative.end();
         ++iterator)
    {
        prefix /= *iterator;
        candidates.push_back(prefix);
    }
    return candidates;
}

std::string DescribeFirstLinkOnAssetPaths(const std::vector<std::filesystem::path>& files,
                                          const std::filesystem::path& assetRoot)
{
    for (const std::filesystem::path& file : files)
    {
        std::string refusal = DescribeLinkOnAssetPath(file, assetRoot);
        if (!refusal.empty())
        {
            return refusal;
        }
    }
    return {};
}

AssetCommitOutcome CommitAssetFilesReportingCleanup(const std::vector<AssetFileWrite>& writes,
                                                    const std::vector<std::filesystem::path>& deletions,
                                                    const FileCommitCheckpoint& checkpoint,
                                                    mfd::AssetFileRevisions* revisions,
                                                    const std::filesystem::path& assetRoot)
{
    mfd::AssetFileRevisions committedRevisions;
    std::vector<CommitEntry> entries;
    entries.reserve(writes.size() + deletions.size());
    for (const AssetFileWrite& write : writes)
    {
        // A new file must not exist at all, so only a replacement can be found unchanged.
        entries.push_back({write.target, {}, {}, false, write.replaceExisting && HoldsContent(write.target, write.content)});
    }
    for (const auto& deletion : deletions)
    {
        entries.push_back({deletion, {}, {}, false, false});
    }
    // Links first: a link at the place of a new file is reported as a link, not as an existing destination.
    ValidateTargets(entries, assetRoot);
    for (const AssetFileWrite& write : writes)
    {
        if (!write.replaceExisting && std::filesystem::exists(write.target))
        {
            throw std::runtime_error("Asset destination already exists: " + write.target.string());
        }
    }
    try
    {
        for (std::size_t index = 0; index < writes.size(); ++index)
        {
            CommitEntry& entry = entries[index];
            if (entry.unchanged)
            {
                // The file on disk is the revision: same bytes, and the write time it already has.
                if (revisions != nullptr)
                {
                    committedRevisions.emplace(RevisionKey(entry.target), mfd::MakeAssetFileRevision(
                        writes[index].content, std::filesystem::last_write_time(entry.target)));
                }
                continue;
            }
            entry.staged = ReserveSibling(entry.target, ".mfd_tmp_");
            WriteStaged(entry.staged, entry.target, writes[index].content, checkpoint);
            if (revisions != nullptr)
            {
                // The staging file is already verified; promotion preserves its write time and bytes.
                committedRevisions.emplace(RevisionKey(entry.target), mfd::MakeAssetFileRevision(
                    writes[index].content, std::filesystem::last_write_time(entry.staged)));
            }
        }
        for (CommitEntry& entry : entries)
        {
            if (!entry.unchanged && std::filesystem::exists(entry.target))
            {
                Checkpoint(checkpoint, FileCommitPoint::Backup, entry.target);
                entry.backup = ReserveSibling(entry.target, ".mfd_backup_");
                std::filesystem::copy_file(entry.target, entry.backup, std::filesystem::copy_options::overwrite_existing);
            }
        }
        for (std::size_t index = 0; index < writes.size(); ++index)
        {
            CommitEntry& entry = entries[index];
            if (entry.unchanged)
            {
                continue;
            }
            Checkpoint(checkpoint, FileCommitPoint::Promote, entry.target);
            Promote(entry.staged, entry.target, writes[index].replaceExisting);
            entry.changed = true;
        }
        for (std::size_t index = writes.size(); index < entries.size(); ++index)
        {
            CommitEntry& entry = entries[index];
            Checkpoint(checkpoint, FileCommitPoint::Delete, entry.target);
            entry.changed = std::filesystem::remove(entry.target);
        }
    }
    catch (const std::exception& exception)
    {
        const std::string failure = exception.what();
        const std::string rollbackFailures = Rollback(entries, checkpoint);
        throw std::runtime_error(failure + rollbackFailures);
    }
    // Promotion is committed. A cleanup failure must never start rollback after
    // earlier backups have already been deleted.
    AssetCommitOutcome outcome;
    for (const CommitEntry& entry : entries)
    {
        CleanupTransactionFile(entry.backup, checkpoint, outcome.cleanupFailures);
        CleanupTransactionFile(entry.staged, checkpoint, outcome.cleanupFailures);
    }
    if (revisions != nullptr)
    {
        *revisions = std::move(committedRevisions);
    }
    return outcome;
}

std::string IncompleteCleanupMessage(const AssetCommitOutcome& outcome)
{
    return "Assets committed, but transaction cleanup was incomplete:" + outcome.cleanupFailures;
}

void CommitAssetFiles(const std::vector<AssetFileWrite>& writes,
                      const std::vector<std::filesystem::path>& deletions,
                      const FileCommitCheckpoint& checkpoint, mfd::AssetFileRevisions* revisions,
                      const std::filesystem::path& assetRoot)
{
    // The revisions reach the caller only when nothing is thrown, as before the outcome existed.
    mfd::AssetFileRevisions committedRevisions;
    const AssetCommitOutcome outcome = CommitAssetFilesReportingCleanup(
        writes, deletions, checkpoint, revisions != nullptr ? &committedRevisions : nullptr, assetRoot);
    if (!outcome.cleanupFailures.empty())
    {
        throw std::runtime_error(IncompleteCleanupMessage(outcome));
    }
    if (revisions != nullptr)
    {
        *revisions = std::move(committedRevisions);
    }
}

void WriteRecoveryFile(const std::filesystem::path& target, const std::string_view content,
                       const FileCommitCheckpoint& checkpoint)
{
    if (target.has_parent_path())
    {
        std::filesystem::create_directories(target.parent_path());
    }
    const std::filesystem::path staged = ReserveSibling(target, ".mfd_tmp_");
    try
    {
        WriteStaged(staged, target, content, checkpoint);
        Checkpoint(checkpoint, FileCommitPoint::Promote, target);
        Promote(staged, target, true);
    }
    catch (...)
    {
        RemoveTemporary(staged);
        throw;
    }
}
}
