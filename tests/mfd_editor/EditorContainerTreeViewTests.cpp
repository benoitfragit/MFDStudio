/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */

/**
 * @file
 * @brief Unit tests for the sidebar view of the container and widget hierarchy of one Page.
 */

#include "internal/application/EditorContainerTreeView.h"

#include <gtest/gtest.h>

#include <chrono>
#include <cstddef>
#include <string>
#include <vector>

namespace
{
void AddContainer(mfd::PageDefinition& page, const std::string& id, const std::string& name = {})
{
    mfd::api1::ContainerDefinition container;
    container.id = id;
    container.name = name;
    page.containers.push_back(container);
}

void Own(mfd::PageDefinition& page, const std::string& ownerId, const std::string& childId,
         const mfd::api1::ContainerChildKind kind)
{
    for (mfd::api1::ContainerDefinition& container : page.containers)
    {
        if (container.id == ownerId)
        {
            mfd::api1::ContainerChildPlacement placement;
            placement.childId = childId;
            placement.kind = kind;
            container.children.push_back(placement);
            return;
        }
    }
    FAIL() << "unknown owner " << ownerId;
}

void AddWidget(mfd::PageDefinition& page, const std::string& id, const std::string& ownerId = {})
{
    mfd::api1::WidgetInstance widget;
    widget.id = id;
    page.widgets.push_back(widget);
    if (!ownerId.empty())
    {
        Own(page, ownerId, id, mfd::api1::ContainerChildKind::Widget);
    }
}

/** @brief cockpit > (engine > (gauges > rpm_dial, fuel_bar), radio > volume_knob), overlay ; root widget clock. */
mfd::PageDefinition MakeNestedPage()
{
    mfd::PageDefinition page;
    AddContainer(page, "cockpit", "Cockpit");
    AddContainer(page, "engine", "Engine panel");
    AddContainer(page, "gauges");
    AddContainer(page, "radio");
    AddContainer(page, "overlay");
    Own(page, "cockpit", "engine", mfd::api1::ContainerChildKind::Container);
    Own(page, "engine", "gauges", mfd::api1::ContainerChildKind::Container);
    Own(page, "cockpit", "radio", mfd::api1::ContainerChildKind::Container);
    AddWidget(page, "rpm_dial", "gauges");
    AddWidget(page, "fuel_bar", "engine");
    AddWidget(page, "volume_knob", "radio");
    AddWidget(page, "clock");
    return page;
}

editor::app::ContainerTreeView BuildView(const mfd::PageDefinition& page, const char* filter)
{
    editor::app::ContainerTreeView view;
    view.Rebuild(page, editor::ParseSidebarFilter(filter));
    return view;
}

TEST(EditorContainerTreeViewTests, WithoutFilterEverythingIsListedAndRootsFollowOwnership)
{
    const mfd::PageDefinition page = MakeNestedPage();
    const auto view = BuildView(page, "");

    EXPECT_FALSE(view.IsFiltering());
    EXPECT_EQ(view.VisibleContainerCount(), 5U);
    EXPECT_TRUE(view.IsRootContainer("cockpit"));
    EXPECT_TRUE(view.IsRootContainer("overlay"));
    for (const char* owned : {"engine", "gauges", "radio"})
    {
        EXPECT_FALSE(view.IsRootContainer(owned)) << owned;
    }
    for (const auto& container : page.containers)
    {
        EXPECT_TRUE(view.ShowsContainer(container.id));
    }
    for (const auto& widget : page.widgets)
    {
        EXPECT_TRUE(view.ShowsWidget(widget.id));
    }
    EXPECT_EQ(view.WidgetOwner("rpm_dial"), "gauges");
    EXPECT_EQ(view.WidgetOwner("fuel_bar"), "engine");
    EXPECT_TRUE(view.WidgetOwner("clock").empty());
    EXPECT_TRUE(view.WidgetOwner("unknown").empty());
}

TEST(EditorContainerTreeViewTests, MatchingWidgetShowsTheChainOfContainersThatOwnsIt)
{
    const mfd::PageDefinition page = MakeNestedPage();
    const auto view = BuildView(page, "RPM");

    ASSERT_TRUE(view.IsFiltering());
    EXPECT_TRUE(view.ShowsWidget("rpm_dial"));
    for (const char* ancestor : {"gauges", "engine", "cockpit"})
    {
        EXPECT_TRUE(view.ShowsContainer(ancestor)) << ancestor;
    }
    EXPECT_FALSE(view.ShowsContainer("radio"));
    EXPECT_FALSE(view.ShowsContainer("overlay"));
    EXPECT_FALSE(view.ShowsWidget("fuel_bar"));
    EXPECT_FALSE(view.ShowsWidget("volume_knob"));
    EXPECT_FALSE(view.ShowsWidget("clock"));
    EXPECT_EQ(view.VisibleContainerCount(), 3U);
}

TEST(EditorContainerTreeViewTests, MatchingContainerShowsItsAncestorsAndItsWholeContent)
{
    const mfd::PageDefinition page = MakeNestedPage();
    // The match is on the authored name, not the identifier.
    const auto view = BuildView(page, "engine panel");

    ASSERT_TRUE(view.IsFiltering());
    for (const char* shown : {"cockpit", "engine", "gauges"})
    {
        EXPECT_TRUE(view.ShowsContainer(shown)) << shown;
    }
    EXPECT_TRUE(view.ShowsWidget("fuel_bar"));
    EXPECT_TRUE(view.ShowsWidget("rpm_dial")) << "widgets of nested containers are part of the content";
    EXPECT_FALSE(view.ShowsContainer("radio"));
    EXPECT_FALSE(view.ShowsWidget("volume_knob"));
    EXPECT_FALSE(view.ShowsWidget("clock"));
}

TEST(EditorContainerTreeViewTests, ScopePrefixesAimTheFilterAtContainersOrWidgets)
{
    mfd::PageDefinition page = MakeNestedPage();
    AddWidget(page, "radio_led", "overlay");

    const auto containersOnly = BuildView(page, "container: radio");
    EXPECT_TRUE(containersOnly.ShowsContainer("radio"));
    EXPECT_TRUE(containersOnly.ShowsContainer("cockpit"));
    EXPECT_TRUE(containersOnly.ShowsWidget("volume_knob"));
    EXPECT_FALSE(containersOnly.ShowsContainer("overlay")) << "a widget name does not match a container: filter";
    EXPECT_FALSE(containersOnly.ShowsWidget("radio_led"));

    const auto widgetsOnly = BuildView(page, "WIDGET:radio");
    EXPECT_TRUE(widgetsOnly.ShowsWidget("radio_led"));
    EXPECT_TRUE(widgetsOnly.ShowsContainer("overlay"));
    EXPECT_FALSE(widgetsOnly.ShowsContainer("radio")) << "a container name does not match a widget: filter";
    EXPECT_FALSE(widgetsOnly.ShowsWidget("volume_knob"));

    const auto both = BuildView(page, "radio");
    EXPECT_TRUE(both.ShowsContainer("radio"));
    EXPECT_TRUE(both.ShowsContainer("overlay"));
    EXPECT_TRUE(both.ShowsWidget("radio_led"));
    EXPECT_TRUE(both.ShowsWidget("volume_knob"));
}

TEST(EditorContainerTreeViewTests, HistoricalScopesAndEmptyQueriesLeaveTheHierarchyUnfiltered)
{
    const mfd::PageDefinition page = MakeNestedPage();
    for (const char* filter : {"page: rpm", "reticle: rpm", "problem: rpm", "container:", "widget:   "})
    {
        const auto view = BuildView(page, filter);
        EXPECT_FALSE(view.IsFiltering()) << filter;
        EXPECT_TRUE(view.ShowsContainer("overlay")) << filter;
        EXPECT_TRUE(view.ShowsWidget("clock")) << filter;
    }
}

TEST(EditorContainerTreeViewTests, RootWidgetMatchesWithoutListingAnyContainer)
{
    const mfd::PageDefinition page = MakeNestedPage();
    const auto view = BuildView(page, "clock");

    EXPECT_TRUE(view.ShowsWidget("clock"));
    EXPECT_EQ(view.VisibleContainerCount(), 0U);
    EXPECT_FALSE(view.ShowsContainer("cockpit"));
}

TEST(EditorContainerTreeViewTests, RebuildingNeverModifiesThePageAndForgetsThePreviousFilter)
{
    const mfd::PageDefinition page = MakeNestedPage();
    editor::app::ContainerTreeView view;
    view.Rebuild(page, editor::ParseSidebarFilter("rpm"));
    ASSERT_FALSE(view.ShowsContainer("radio"));

    view.Rebuild(page, editor::ParseSidebarFilter(""));
    EXPECT_TRUE(view.ShowsContainer("radio"));
    EXPECT_EQ(page.containers.size(), 5U);
    EXPECT_EQ(page.containers.front().children.size(), 2U);

    view.Clear();
    EXPECT_FALSE(view.IsFiltering());
    EXPECT_EQ(view.VisibleContainerCount(), 0U);
    EXPECT_TRUE(view.WidgetOwner("rpm_dial").empty());
}

TEST(EditorContainerTreeViewTests, OwnershipCycleFromACorruptedDocumentTerminates)
{
    mfd::PageDefinition page;
    AddContainer(page, "a");
    AddContainer(page, "b");
    Own(page, "a", "b", mfd::api1::ContainerChildKind::Container);
    Own(page, "b", "a", mfd::api1::ContainerChildKind::Container);
    AddWidget(page, "needle", "b");

    const auto byWidget = BuildView(page, "needle");
    EXPECT_TRUE(byWidget.ShowsContainer("a"));
    EXPECT_TRUE(byWidget.ShowsContainer("b"));

    const auto byContainer = BuildView(page, "container:a");
    EXPECT_TRUE(byContainer.ShowsContainer("a"));
    EXPECT_TRUE(byContainer.ShowsContainer("b"));
    EXPECT_TRUE(byContainer.ShowsWidget("needle"));
}

TEST(EditorContainerTreeViewTests, MaximumDepthChainStaysFastUnderFilter)
{
    mfd::PageDefinition page;
    constexpr std::size_t kContainers = mfd::api1::kMaximumContainerCount;
    for (std::size_t index = 0U; index < kContainers; ++index)
    {
        AddContainer(page, "node_" + std::to_string(index));
    }
    // 64 chains of 64 nested containers: every container matches the filter below.
    for (std::size_t index = 1U; index < kContainers; ++index)
    {
        if (index % mfd::api1::kMaximumContainerDepth != 0U)
        {
            mfd::api1::ContainerChildPlacement placement;
            placement.childId = page.containers[index].id;
            placement.kind = mfd::api1::ContainerChildKind::Container;
            page.containers[index - 1U].children.push_back(placement);
        }
    }

    const auto start = std::chrono::steady_clock::now();
    const auto view = BuildView(page, "node");
    const auto elapsed = std::chrono::steady_clock::now() - start;

    EXPECT_EQ(view.VisibleContainerCount(), kContainers);
    EXPECT_LT(std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count(), 1000)
        << "one rebuild must stay linear in the Page size";
}
} // namespace
