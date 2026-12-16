/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
#pragma once

/** @file @brief Internal rules on authored page names and template ids, shared by Save, the library and the global renames. */

#include <string>
#include <string_view>

#include "mfd/model/PageName.h"
#include "mfd/model/Reticle.h"

namespace editor::internal
{
/**
 * @brief Tells whether a page name or a template id can be saved on every supported platform.
 * @param identifier Name exactly as it would be written.
 * @return `false` for an empty name, `.` or `..`, a name ending with a space or a dot, a control
 * character, one of `< > : " / \ | ? *`, and a Windows device name (`con`, `nul`, `com1`, ...) with or
 * without an extension.
 * @note Single definition of the rule: Save refuses a document that breaks it, and the global renames
 * refuse to write a name that Save would then refuse.
 */
[[nodiscard]] bool IsPortableAssetIdentifier(std::string_view identifier);

/**
 * @brief Refusal given for a page name that breaks @ref IsPortableAssetIdentifier.
 * @param pageName Refused page name.
 * @return The sentence Save reports; the page rename appends @ref PortableAssetIdentifierRule to it.
 */
[[nodiscard]] std::string NonPortablePageNameMessage(std::string_view pageName);

/**
 * @brief Refusal given for a template id that breaks @ref IsPortableAssetIdentifier.
 * @param templateId Refused template id.
 * @return The sentence Save reports; the reticle rename appends @ref PortableAssetIdentifierRule to it.
 */
[[nodiscard]] std::string NonPortableTemplateIdMessage(std::string_view templateId);

/**
 * @brief States @ref IsPortableAssetIdentifier for the user.
 * @return A parenthesized clause, starting with a space, to append to a refusal.
 */
[[nodiscard]] std::string PortableAssetIdentifierRule();

/**
 * @brief Returns whether one reticle-library id already exists after normalization.
 * @param library Reticle library to inspect.
 * @param id Candidate authored template id.
 * @return `true` when the candidate collides with an existing key or reticle id after normalization.
 * @note Single lookup for "is this template id taken in the open document": creating, duplicating and
 * globally renaming a library reticle all refuse on it.
 */
[[nodiscard]] inline bool ReticleLibraryIdExistsNormalized(const mfd::ReticleLibrary& library,
                                                           const std::string_view id) noexcept
{
    const std::string normalizedId = mfd::NormalizePageName(id);
    if (normalizedId.empty())
    {
        return false;
    }

    for (const auto& entry : library)
    {
        if (mfd::NormalizePageName(entry.first) == normalizedId ||
            mfd::NormalizePageName(entry.second.id) == normalizedId)
        {
            return true;
        }
    }

    return false;
}
} // namespace editor::internal
