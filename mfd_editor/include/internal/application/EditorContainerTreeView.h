/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
#pragma once

/**
 * @file
 * @brief Editor-only view of the container hierarchy of one Page, narrowed by the sidebar filter.
 */

#include <cstddef>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "EditorSidebarFilter.h"
#include "mfd/model/PageDefinition.h"

namespace editor::app
{
/**
 * @brief Resolves, once per sidebar draw, which containers and widgets of a Page are listed.
 *
 * @details The Page stores its hierarchy as ownership edges on each container. This view walks
 * those edges a single time to know which containers are roots and, when the sidebar filter
 * targets containers or widgets, which entries match. A matching container shows its whole
 * subtree; a matching widget shows the chain of containers that owns it. The Page is never
 * modified.
 *
 * @note The instance is meant to be kept and rebuilt: @ref Rebuild clears the member tables and fills
 * them again, which keeps their bucket arrays between frames but allocates every entry anew. A
 * filtered rebuild also builds temporary lookup tables, and each query copies the identifier it
 * receives into a string for the lookup.
 */
class ContainerTreeView
{
public:
    /**
     * @brief Recomputes ownership and filter visibility for one Page.
     * @param page Page whose containers and widgets are listed.
     * @param filter Parsed sidebar filter; only the All, Containers and Widgets scopes narrow the tree.
     */
    void Rebuild(const mfd::PageDefinition& page, const SidebarFilterQuery& filter);

    /** @brief Forgets the previous Page so nothing is reported as owned, matched or filtered. */
    void Clear() noexcept;

    /** @brief Returns whether the filter currently hides entries of the hierarchy. */
    [[nodiscard]] bool IsFiltering() const noexcept
    {
        return filtering_;
    }

    /** @brief Returns whether the container has no owner and therefore starts a tree. */
    [[nodiscard]] bool IsRootContainer(std::string_view containerId) const;

    /** @brief Returns whether the container must be listed under the current filter. */
    [[nodiscard]] bool ShowsContainer(std::string_view containerId) const;

    /** @brief Returns whether the widget must be listed under the current filter. */
    [[nodiscard]] bool ShowsWidget(std::string_view widgetId) const;

    /** @brief Returns the identifier of the container owning the widget, or an empty view for a root widget. */
    [[nodiscard]] std::string_view WidgetOwner(std::string_view widgetId) const;

    /** @brief Returns how many containers are listed under the current filter. */
    [[nodiscard]] std::size_t VisibleContainerCount() const noexcept
    {
        return filtering_ ? visibleContainers_.size() : containerCount_;
    }

private:
    void CollectOwnership(const mfd::PageDefinition& page);
    /** @brief Lists every container owning the given one, up to its root. */
    void ShowAncestors(const std::string& containerId);
    /** @brief Lists the matched containers with every container and widget below them. */
    void ShowSubtrees(const mfd::PageDefinition& page, const std::vector<std::size_t>& matchedIndices);

    bool filtering_ = false;
    std::size_t containerCount_ = 0U;
    std::unordered_map<std::string, std::string> containerOwners_;
    std::unordered_map<std::string, std::string> widgetOwners_;
    std::unordered_set<std::string> visibleContainers_;
    std::unordered_set<std::string> visibleWidgets_;
};
} // namespace editor::app
