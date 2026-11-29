/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
#include "internal/application/EditorContainerTreeView.h"

#include <cstddef>
#include <vector>

#include "mfd/apilevel1/ContainerTypes.h"
#include "mfd/model/PageName.h"

namespace editor::app
{
namespace
{
bool FilterNarrowsHierarchy(const SidebarFilterQuery& filter) noexcept
{
    return !filter.text.empty() && (filter.scope == SidebarFilterScope::All ||
                                    filter.scope == SidebarFilterScope::Containers ||
                                    filter.scope == SidebarFilterScope::Widgets);
}

bool MatchesNeedle(const std::string_view candidate, const std::string& normalizedNeedle)
{
    return mfd::NormalizePageName(candidate).find(normalizedNeedle) != std::string::npos;
}
} // namespace

void ContainerTreeView::Clear() noexcept
{
    filtering_ = false;
    containerCount_ = 0U;
    containerOwners_.clear();
    widgetOwners_.clear();
    visibleContainers_.clear();
    visibleWidgets_.clear();
}

void ContainerTreeView::CollectOwnership(const mfd::PageDefinition& page)
{
    for (const mfd::api1::ContainerDefinition& container : page.containers)
    {
        for (const mfd::api1::ContainerChildPlacement& child : container.children)
        {
            auto& owners = child.kind == mfd::api1::ContainerChildKind::Widget ? widgetOwners_ : containerOwners_;
            // The first owner wins: a corrupted document cannot make an entry jump between parents.
            owners.emplace(child.childId, container.id);
        }
    }
}

void ContainerTreeView::ShowAncestors(const std::string& containerId)
{
    const std::string* current = &containerId;
    // Ownership chains are bounded by the container depth limit; the cap also stops authored cycles.
    for (std::size_t step = 0U; step < mfd::api1::kMaximumContainerDepth; ++step)
    {
        const auto owner = containerOwners_.find(*current);
        if (owner == containerOwners_.end() || !visibleContainers_.insert(owner->second).second)
        {
            return;
        }
        current = &owner->second;
    }
}

void ContainerTreeView::ShowSubtrees(const mfd::PageDefinition& page, const std::vector<std::size_t>& matchedIndices)
{
    // One index and one visited set for every match keep the whole pass linear in the Page size.
    std::unordered_map<std::string_view, const mfd::api1::ContainerDefinition*> definitions;
    definitions.reserve(page.containers.size());
    for (const mfd::api1::ContainerDefinition& container : page.containers)
    {
        definitions.emplace(container.id, &container);
    }

    std::unordered_set<const mfd::api1::ContainerDefinition*> expanded;
    std::vector<const mfd::api1::ContainerDefinition*> pending;
    for (const std::size_t index : matchedIndices)
    {
        pending.push_back(&page.containers[index]);
    }
    while (!pending.empty())
    {
        const mfd::api1::ContainerDefinition* current = pending.back();
        pending.pop_back();
        if (!expanded.insert(current).second)
        {
            continue;
        }
        visibleContainers_.insert(current->id);
        for (const mfd::api1::ContainerChildPlacement& child : current->children)
        {
            if (child.kind == mfd::api1::ContainerChildKind::Widget)
            {
                visibleWidgets_.insert(child.childId);
                continue;
            }
            const auto definition = definitions.find(child.childId);
            if (definition != definitions.end())
            {
                pending.push_back(definition->second);
            }
        }
    }
}

void ContainerTreeView::Rebuild(const mfd::PageDefinition& page, const SidebarFilterQuery& filter)
{
    Clear();
    containerCount_ = page.containers.size();
    CollectOwnership(page);
    filtering_ = FilterNarrowsHierarchy(filter);
    if (!filtering_)
    {
        return;
    }

    const std::string needle = mfd::NormalizePageName(filter.text);
    if (filter.scope != SidebarFilterScope::Widgets)
    {
        std::vector<std::size_t> matchedIndices;
        for (std::size_t index = 0U; index < page.containers.size(); ++index)
        {
            const mfd::api1::ContainerDefinition& container = page.containers[index];
            if (MatchesNeedle(container.id, needle) || MatchesNeedle(container.name, needle))
            {
                matchedIndices.push_back(index);
            }
        }
        for (const std::size_t index : matchedIndices)
        {
            ShowAncestors(page.containers[index].id);
        }
        ShowSubtrees(page, matchedIndices);
    }
    if (filter.scope != SidebarFilterScope::Containers)
    {
        for (const auto& widget : page.widgets)
        {
            if (!MatchesNeedle(widget.id, needle))
            {
                continue;
            }
            visibleWidgets_.insert(widget.id);
            const auto owner = widgetOwners_.find(widget.id);
            if (owner != widgetOwners_.end())
            {
                visibleContainers_.insert(owner->second);
                ShowAncestors(owner->second);
            }
        }
    }
}

bool ContainerTreeView::IsRootContainer(const std::string_view containerId) const
{
    return containerOwners_.find(std::string(containerId)) == containerOwners_.end();
}

bool ContainerTreeView::ShowsContainer(const std::string_view containerId) const
{
    return !filtering_ || visibleContainers_.find(std::string(containerId)) != visibleContainers_.end();
}

bool ContainerTreeView::ShowsWidget(const std::string_view widgetId) const
{
    return !filtering_ || visibleWidgets_.find(std::string(widgetId)) != visibleWidgets_.end();
}

std::string_view ContainerTreeView::WidgetOwner(const std::string_view widgetId) const
{
    const auto owner = widgetOwners_.find(std::string(widgetId));
    return owner == widgetOwners_.end() ? std::string_view {} : std::string_view {owner->second};
}
} // namespace editor::app
