/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
#pragma once

/** @file @brief Internal execution entry points of the two global renames, with the commit fault-injection hook. */

#include <string>
#include <string_view>

#include "EditorPageRenameService.h"
#include "EditorReticleRenameService.h"
#include "internal/EditorFileCommit.h"

namespace editor::internal
{
/**
 * @brief Applies one page-rename plan; `PageRenameService::Execute` is this function without a checkpoint.
 * @param plan Plan produced by `PageRenameService::BuildPlan`.
 * @param loaded Open document; renamed only once the files are committed.
 * @param files File layout of the open document.
 * @param result Optional details; its `warning` is set when the committed transaction left files behind.
 * @param error Optional reason of a failure; cleared when the rename is applied.
 * @param revisions Optional revisions of the committed files; unchanged when nothing was committed.
 * @param checkpoint Commit fault injection of deterministic tests; empty in production.
 * @return `true` when the files are committed and the open document carries the new name. A cleanup
 * failure after the commit is not a failure of the rename: the disk already holds the new name, so
 * keeping the old one in the document would write it back at the next Save.
 */
bool ExecutePageRename(const RenamePagePlan& plan,
                       mfd::LoadedWindowConfiguration& loaded,
                       EditorFileLayout& files,
                       RenamePageResult* result,
                       std::string* error,
                       mfd::AssetFileRevisions* revisions,
                       const FileCommitCheckpoint& checkpoint);

/**
 * @brief Applies one reticle-rename plan; `ReticleRenameService::Execute` is this function without a checkpoint.
 * @param plan Plan produced by `ReticleRenameService::BuildPlan`.
 * @param loaded Open document; renamed only once the files are committed.
 * @param files File layout of the open document; follows the template file when it moves.
 * @param result Optional details; its `warning` is set when the committed transaction left files behind.
 * @param error Optional reason of a failure; cleared when the rename is applied.
 * @param revisions Optional revisions of the committed files; unchanged when nothing was committed.
 * @param checkpoint Commit fault injection of deterministic tests; empty in production.
 * @return `true` when the files are committed and the open document carries the new id, under the same
 * rule as @ref ExecutePageRename for a cleanup failure after the commit.
 */
bool ExecuteReticleRename(const RenameReticlePlan& plan,
                          mfd::LoadedWindowConfiguration& loaded,
                          EditorFileLayout& files,
                          RenameReticleResult* result,
                          std::string* error,
                          mfd::AssetFileRevisions* revisions,
                          const FileCommitCheckpoint& checkpoint);

/**
 * @brief Builds the status shown once a global rename is committed.
 * @param summary Sentence describing what was renamed.
 * @param commitWarning `RenamePageResult::warning` or `RenameReticleResult::warning`.
 * @return @p summary alone, or followed by the warning when the transaction left files behind.
 */
[[nodiscard]] inline std::string DescribeCommittedRename(std::string summary, const std::string_view commitWarning)
{
    if (!commitWarning.empty())
    {
        summary += " Warning: ";
        summary += commitWarning;
    }

    return summary;
}
} // namespace editor::internal
