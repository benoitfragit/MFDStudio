/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
#pragma once

/**
 * @file
 * @brief Placement intent of the widget catalogue ("Place in") and its validation against the active Page.
 */

#include <string>
#include <string_view>

#include "mfd/apilevel1/ContainerLayoutEngine.h"
#include "mfd/model/PageDefinition.h"

namespace editor::app
{
/**
 * @brief Container chosen as the parent of the next widget placed from the catalogue.
 * @note Container ids are unique inside one Page only, so the Page is part of the intent: an id alone
 * would designate the container of the same id on every other Page.
 */
struct WidgetInsertTarget
{
    /** @brief Index of the Page the container was chosen on; meaningless while @ref containerId is empty. */
    int pageIndex = -1;
    /** @brief Name of that Page, so a Page that took the same index after a removal is not mistaken for it. */
    std::string pageName {};
    /** @brief Target container id, or empty for the Page root. */
    std::string containerId {};
};

/** @brief Where one new widget goes on the active Page. */
enum class WidgetInsertPlacement
{
    /** @brief No container is chosen for this Page: the widget goes to the Page root. */
    PageRoot,
    /** @brief The chosen container exists on this Page. */
    Container,
    /** @brief A container was chosen on this Page and has been deleted or renamed since. */
    MissingContainer
};

/**
 * @brief Resolves the remembered placement intent against the Page that is active now.
 * @param target Remembered intent.
 * @param activePageIndex Index of the active Page.
 * @param activePage Active Page.
 * @return `Container` only when the intent was recorded on this very Page (same index and same name)
 * and the container still exists there. An intent recorded on another Page is `PageRoot`, never the
 * container of the same id on the active Page.
 * @note A Page renamed since the choice also resolves to `PageRoot`: the selector then shows the root
 * again, which is the safe direction.
 */
[[nodiscard]] inline WidgetInsertPlacement ResolveWidgetInsertPlacement(const WidgetInsertTarget& target,
                                                                      const int activePageIndex,
                                                                      const mfd::PageDefinition& activePage) noexcept
{
    if (target.containerId.empty() || target.pageIndex != activePageIndex || target.pageName != activePage.name)
    {
        return WidgetInsertPlacement::PageRoot;
    }

    return mfd::api1::FindContainer(activePage.containers, target.containerId) != nullptr
               ? WidgetInsertPlacement::Container
               : WidgetInsertPlacement::MissingContainer;
}
} // namespace editor::app
