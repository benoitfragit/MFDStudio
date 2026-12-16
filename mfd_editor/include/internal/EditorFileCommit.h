/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
#pragma once

/** @file @brief Internal, recoverable asset writes and atomic recovery-file replacement. */

#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "mfd/io/AssetFileRevision.h"

namespace editor::internal
{
/** @brief One fully serialized asset, prepared before changing live files. */
struct AssetFileWrite
{
    std::filesystem::path target;
    std::string content;
    bool replaceExisting = true;
};

/** @brief I/O boundaries available to deterministic failure-injection tests. */
enum class FileCommitPoint { Stage, Write, Flush, Close, Verify, Backup, Promote, Delete, Rollback, RestoreBackup, RemovePromoted, Cleanup };
using FileCommitCheckpoint = std::function<void(FileCommitPoint, const std::filesystem::path&)>;

/**
 * @brief Tells why a transaction must not write or delete one asset file because a link lies on its path.
 * @param file Target of a write or of a deletion.
 * @param assetRoot Folder the transaction stays in. The folders between it and @p file are checked too; the
 * root itself and the folders above it are not, so a project kept behind a link still works. Empty, or not
 * a parent of @p file: @p file alone is checked.
 * @note @p file is examined as the system opens it: a `..` is not folded lexically, because `link/..` is the
 * parent of the folder the link leads to, not the folder that holds the link.
 * @return Empty when @p file is not a symbolic link and no checked folder is a symbolic link, a junction or
 * another entry that is not a plain folder; otherwise a refusal that names the link and where it leads.
 * @note Renaming a staged file over a link replaces the link with a regular file and leaves the file it led
 * to unchanged, so a transaction never goes through one. The asset scan still reads `*.json` links: only
 * writing or deleting through them is refused. Hard links are not detected.
 */
[[nodiscard]] std::string DescribeLinkOnAssetPath(const std::filesystem::path& file,
                                                  const std::filesystem::path& assetRoot);

/**
 * @brief Leading folders of @p file that may be the asset root when it is matched by its resolved path.
 * @param file Absolute path of a file to write or delete.
 * @return Every absolute leading folder of @p file, shortest first. Never the bare root path (`/`, `C:\`),
 * never a root name alone (`C:`, which Windows resolves against the current folder of that drive), and never
 * @p file itself. Empty when @p file has no root directory.
 * @note Built from `root_path()` and `relative_path()`, so the same decomposition holds on every system.
 */
[[nodiscard]] std::vector<std::filesystem::path> AssetRootCandidates(const std::filesystem::path& file);

/**
 * @brief Applies @ref DescribeLinkOnAssetPath to every file a rename plan writes or deletes.
 * @param files Files of the plan, in the order its review lists them.
 * @param assetRoot Scanned root of the plan.
 * @return The refusal for the first file that a link makes unsafe, or an empty string.
 * @note The review calls it with the paths and root the commit receives, so a plan that it accepts is never
 * refused by the commit for a link that was already there.
 */
[[nodiscard]] std::string DescribeFirstLinkOnAssetPaths(const std::vector<std::filesystem::path>& files,
                                                        const std::filesystem::path& assetRoot);

/**
 * @brief Stages all bytes, backs up originals, then promotes writes and removes obsolete assets.
 * @param writes Serialized assets; targets must be distinct from each other and deletions.
 * @param deletions Obsolete files removed only after all writes have been promoted.
 * @param checkpoint Optional internal I/O fault injection; empty in production.
 * @param revisions Optional output of the revisions of every written file, skipped unchanged files included;
 * replaced only on successful commit. A target holding `..` is keyed by its resolved folder and its own name.
 * @param assetRoot Folder the transaction stays in, given to @ref DescribeLinkOnAssetPath for every target so
 * that a linked folder below it is refused as well; empty checks the targets alone.
 * @throws std::exception On failure, including retained backup paths if rollback fails. A cleanup failure
 * after the commit is thrown too, with "Assets committed" in its message and without publishing
 * @p revisions; a caller that must tell it from a rolled-back failure uses
 * @ref CommitAssetFilesReportingCleanup. A write or deletion target that is a symbolic link is refused
 * before anything is staged, with the message of @ref DescribeLinkOnAssetPath. A replacing write whose target
 * already holds exactly its bytes (read through a link if it is one) is skipped: it is not checked for links,
 * staged, backed up nor promoted, and its revision is the file as it is, with its own write time.
 * @note Provides handled-failure rollback, not multi-file crash atomicity. No concurrent writers.
 */
void CommitAssetFiles(const std::vector<AssetFileWrite>& writes,
                      const std::vector<std::filesystem::path>& deletions,
                      const FileCommitCheckpoint& checkpoint = {},
                      mfd::AssetFileRevisions* revisions = nullptr,
                      const std::filesystem::path& assetRoot = {});

/** @brief What a transaction left behind once every write and deletion was committed. */
struct AssetCommitOutcome
{
    /** @brief Empty when every backup and staging file was removed; otherwise one line per file left behind. */
    std::string cleanupFailures;
};

/**
 * @brief Runs the transaction of @ref CommitAssetFiles and returns a cleanup failure instead of throwing it.
 * @param writes Serialized assets; targets must be distinct from each other and deletions.
 * @param deletions Obsolete files removed only after all writes have been promoted.
 * @param checkpoint Optional internal I/O fault injection; empty in production.
 * @param revisions Optional output of the revisions of every written file, skipped unchanged files included;
 * replaced whenever the function returns.
 * @param assetRoot Folder the transaction stays in, given to @ref DescribeLinkOnAssetPath for every target so
 * that a linked folder below it is refused as well; empty checks the targets alone.
 * @return What the committed transaction left behind. Every write is promoted and every deletion is
 * done when this function returns, even when the outcome reports files that could not be removed.
 * @throws std::exception Only when the transaction failed and its changes were rolled back, or was refused
 * before anything was staged; the message lists what the rollback itself could not restore.
 * @note For callers that update state after the commit: an exception means "the files are as before",
 * a returned outcome means "the files are committed", so the two cases can never be confused.
 */
[[nodiscard]] AssetCommitOutcome CommitAssetFilesReportingCleanup(const std::vector<AssetFileWrite>& writes,
                                                                  const std::vector<std::filesystem::path>& deletions,
                                                                  const FileCommitCheckpoint& checkpoint = {},
                                                                  mfd::AssetFileRevisions* revisions = nullptr,
                                                                  const std::filesystem::path& assetRoot = {});

/**
 * @brief Describes a committed transaction that left files behind.
 * @param outcome Outcome whose `cleanupFailures` is not empty.
 * @return The message @ref CommitAssetFiles throws for the same situation.
 */
[[nodiscard]] std::string IncompleteCleanupMessage(const AssetCommitOutcome& outcome);

/**
 * @brief Replaces one recovery file only after an adjacent temporary file is fully written.
 * @param target Existing recovery filename, preserved on staging/promotion failure.
 * @param content Complete serialized recovery bundle.
 * @param checkpoint Optional internal I/O fault injection.
 * @note Atomic visibility on the same filesystem; no power-loss durability guarantee.
 */
void WriteRecoveryFile(const std::filesystem::path& target, std::string_view content,
                       const FileCommitCheckpoint& checkpoint = {});
}
