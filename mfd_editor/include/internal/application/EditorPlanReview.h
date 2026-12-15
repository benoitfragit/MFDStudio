/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
#pragma once

/**
 * @file
 * @brief Decisions shared by the review popups that keep one plan between frames (global page rename,
 * global reticle rename, page import).
 *
 * @details A review popup scans the asset tree once per request and shows the kept plan on the
 * following frames. The plan also depends on the files on disk, which the request does not describe,
 * so two more events refresh it: an explicit rescan, and the comparison made when the user confirms.
 */

#include <filesystem>
#include <string>

#include "EditorPageImportService.h"
#include "EditorPageRenameService.h"
#include "EditorReticleRenameService.h"

namespace editor::app
{
/** @brief Reported when the plan computed at the confirmation is not the plan the user reviewed. */
constexpr const char* kReviewedPlanChangedMessage =
    "The assets changed since the review. Check the plan and confirm again.";

/**
 * @brief Line of a global rename review that names the scanned asset root.
 * @param assetsRoot Root of the reviewed plan; empty when no folder may be scanned.
 * @return The root, or for an empty one why there is none and what to change. The scan root is empty
 * only when the asset directory of the session is a filesystem root and the renamed file lies neither
 * below an `assets` folder nor in the tree of the open window.
 */
[[nodiscard]] inline std::string DescribeScannedAssetsRoot(const std::filesystem::path& assetsRoot)
{
    if (!assetsRoot.empty())
    {
        return "Scanned assets root: " + assetsRoot.string();
    }

    return "Scanned assets root: (none). The asset directory of this session is a drive or filesystem root, "
           "which is never scanned. Keep the window, its pages and its reticles in a dedicated folder, or start "
           "the editor with --asset-directory set to that folder.";
}

/** @brief Bookkeeping of one review popup, next to the request and the plan it keeps. */
struct PlanReviewState
{
    /**
     * @brief Asks for the kept plan to be computed again although the request did not change.
     * @note Set by **Rescan** and when the application window regains focus; cleared when the plan
     * is rebuilt.
     */
    bool rescanRequested = false;
    /**
     * @brief Tells that the displayed plan replaced the reviewed one at the last confirmation.
     * @note The popup shows @ref kReviewedPlanChangedMessage while it is set; cleared when the plan is
     * rebuilt.
     */
    bool changedSinceReview = false;
};

/** @brief What the confirmation button of a review popup does with the plan computed at the click. */
enum class ReviewConfirmation
{
    /** @brief The plan computed at the click is the plan the user reviewed: it is executed. */
    Execute,
    /** @brief The plans differ: the new one is displayed instead and nothing is written. */
    ReviewAgain
};

/**
 * @brief Tells whether the application window just came back to the foreground.
 * @param focusedOnPreviousFrame Focus state read on the previous frame.
 * @param focusedNow Focus state read on this frame.
 * @return `true` only on the frame where the focus returns: the user may have changed files in
 * another program meanwhile, so a kept plan is computed again.
 */
[[nodiscard]] constexpr bool ApplicationRegainedFocus(const bool focusedOnPreviousFrame,
                                                      const bool focusedNow) noexcept
{
    return focusedNow && !focusedOnPreviousFrame;
}

/**
 * @brief Compares what a global page rename review shows with the plan computed at the confirmation.
 * @param reviewed Plan displayed to the user.
 * @param fresh Plan computed when the user confirmed.
 * @return `true` when both plans refuse for the same reason, or both can execute with the same
 * window references and the same files to modify.
 * @note A refused plan lists whatever was found before the refusal, in no particular order, so only
 * its refusal is compared.
 */
[[nodiscard]] inline bool IsSameReviewedPlan(const editor::RenamePagePlan& reviewed,
                                             const editor::RenamePagePlan& fresh)
{
    if (reviewed.canExecute != fresh.canExecute || reviewed.error != fresh.error)
    {
        return false;
    }
    if (!fresh.canExecute)
    {
        return true;
    }
    if (reviewed.filesToModify != fresh.filesToModify || reviewed.references.size() != fresh.references.size())
    {
        return false;
    }

    for (std::size_t index = 0U; index < fresh.references.size(); ++index)
    {
        const editor::RenamePageReference& shown = reviewed.references[index];
        const editor::RenamePageReference& found = fresh.references[index];
        if (shown.windowFile != found.windowFile || shown.pageFile != found.pageFile ||
            shown.updatesDefaultPage != found.updatesDefaultPage)
        {
            return false;
        }
    }

    return true;
}

/**
 * @brief Compares what a global reticle rename review shows with the plan computed at the confirmation.
 * @param reviewed Plan displayed to the user.
 * @param fresh Plan computed when the user confirmed.
 * @return `true` when both plans refuse for the same reason, or both can execute with the same
 * references, the same files to modify and the same files to delete.
 * @note A refused plan lists whatever was found before the refusal, so only its refusal is compared.
 */
[[nodiscard]] inline bool IsSameReviewedPlan(const editor::RenameReticlePlan& reviewed,
                                             const editor::RenameReticlePlan& fresh)
{
    if (reviewed.canExecute != fresh.canExecute || reviewed.error != fresh.error)
    {
        return false;
    }
    if (!fresh.canExecute)
    {
        return true;
    }
    if (reviewed.filesToModify != fresh.filesToModify || reviewed.filesToDelete != fresh.filesToDelete ||
        reviewed.references.size() != fresh.references.size())
    {
        return false;
    }

    for (std::size_t index = 0U; index < fresh.references.size(); ++index)
    {
        const editor::RenameReticleReference& shown = reviewed.references[index];
        const editor::RenameReticleReference& found = fresh.references[index];
        if (shown.kind != found.kind || shown.pageFile != found.pageFile || shown.pageName != found.pageName ||
            shown.ownerReticleId != found.ownerReticleId)
        {
            return false;
        }
    }

    return true;
}

/**
 * @brief Compares what a page import review shows with the plan computed at the confirmation.
 * @param reviewed Plan displayed to the user.
 * @param fresh Plan computed when the user confirmed.
 * @return `true` when both plans refuse for the same reason, or both can execute and stage the same
 * page (name, file, policy), the same reticle templates and the same widget sources.
 */
[[nodiscard]] inline bool IsSameReviewedPlan(const editor::PageImportPlan& reviewed,
                                             const editor::PageImportPlan& fresh)
{
    if (reviewed.canExecute != fresh.canExecute || reviewed.error != fresh.error)
    {
        return false;
    }
    if (!fresh.canExecute)
    {
        return true;
    }
    if (reviewed.targetPageName != fresh.targetPageName || reviewed.targetPageFile != fresh.targetPageFile ||
        reviewed.pageDisposition != fresh.pageDisposition ||
        reviewed.widgetSourceSnapshot != fresh.widgetSourceSnapshot ||
        reviewed.reticles.size() != fresh.reticles.size())
    {
        return false;
    }

    for (std::size_t index = 0U; index < fresh.reticles.size(); ++index)
    {
        const editor::ReticleImportPlan& shown = reviewed.reticles[index];
        const editor::ReticleImportPlan& found = fresh.reticles[index];
        if (shown.sourceTemplateId != found.sourceTemplateId || shown.targetTemplateId != found.targetTemplateId ||
            shown.sourceFile != found.sourceFile || shown.targetFile != found.targetFile ||
            shown.disposition != found.disposition)
        {
            return false;
        }
    }

    return true;
}

/**
 * @brief Decides what a confirmation does once the plan has been computed again.
 * @param reviewedPlanAnswersRequest Whether the displayed plan was built for the confirmed request.
 * @param samePlan Result of @ref IsSameReviewedPlan on the displayed plan and the new one.
 * @return `Execute` only when the user is about to get exactly what the popup showed.
 */
[[nodiscard]] constexpr ReviewConfirmation ResolveReviewConfirmation(const bool reviewedPlanAnswersRequest,
                                                                     const bool samePlan) noexcept
{
    return reviewedPlanAnswersRequest && samePlan ? ReviewConfirmation::Execute : ReviewConfirmation::ReviewAgain;
}
} // namespace editor::app
