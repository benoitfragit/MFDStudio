/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
#pragma once

/**
 * @file
 * @brief Decisions about the crash-recovery snapshot when the files on disk change under it.
 */

namespace editor::app
{
/** @brief What the editor does with the crash-recovery snapshot stored on disk. */
enum class RecoverySnapshotAction
{
    /** @brief The snapshot on disk is left as it is. */
    Keep,
    /** @brief The snapshot is written again from the document in memory. */
    Rewrite,
    /** @brief The snapshot is removed. */
    Clear
};

/**
 * @brief Decides what a committed global rename does to the recovery snapshot.
 * @param documentDirty Whether the document still holds unsaved changes once the rename is applied.
 * @return `Rewrite` for a dirty document, so its unsaved changes stay recoverable under the new names;
 * `Clear` for a clean one, which has nothing to recover. Never `Keep`.
 * @note A snapshot holds the whole document and its file layout. One written before the rename still
 *       carries the old page name, template id or template file: recovering it after an abnormal exit
 *       would write those names back while the other windows of the project keep the new ones.
 */
[[nodiscard]] constexpr RecoverySnapshotAction ResolveRecoverySnapshotAfterGlobalRename(
    const bool documentDirty) noexcept
{
    return documentDirty ? RecoverySnapshotAction::Rewrite : RecoverySnapshotAction::Clear;
}

/**
 * @brief Decides what follows an attempt to write the snapshot again.
 * @param written Whether the new snapshot reached the disk.
 * @return `Keep` when it did. `Clear` otherwise: the file still on disk is the one the rewrite was
 * meant to replace, and no snapshot is safer than a stale one.
 */
[[nodiscard]] constexpr RecoverySnapshotAction ResolveRecoverySnapshotAfterRewrite(const bool written) noexcept
{
    return written ? RecoverySnapshotAction::Keep : RecoverySnapshotAction::Clear;
}

/**
 * @brief Decides what a successful load or reload of a window does to the recovery snapshot.
 * @param recoveryPromptPending Whether the snapshot of the previous session still waits for the answer
 * of the user to the **Recover session** prompt.
 * @return `Keep` while that prompt is pending: the snapshot is the only copy of the work it offers.
 * `Clear` otherwise: the loaded document is clean, and a snapshot written before the load describes
 * changes the user discarded or a disk state that has been replaced since.
 */
[[nodiscard]] constexpr RecoverySnapshotAction ResolveRecoverySnapshotAfterLoad(
    const bool recoveryPromptPending) noexcept
{
    return recoveryPromptPending ? RecoverySnapshotAction::Keep : RecoverySnapshotAction::Clear;
}
} // namespace editor::app
