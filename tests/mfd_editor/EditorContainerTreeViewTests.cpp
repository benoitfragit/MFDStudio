/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */

/**
 * @file
 * @brief Unit tests for the sidebar view of the container and widget hierarchy of one Page.
 */

#include "internal/application/EditorAuthoredRow.h"
#include "internal/application/EditorContainerTreeView.h"

#include <gtest/gtest.h>
#include <imgui.h>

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

TEST(EditorContainerTreeViewTests, MaximumDepthChainsAreShownCompletelyUnderFilter)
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

    // No timing assertion: the largest Page a document may hold is rebuilt, and every container is shown.
    const auto view = BuildView(page, "node");

    EXPECT_EQ(view.VisibleContainerCount(), kContainers);
    EXPECT_TRUE(view.ShowsContainer("node_0"));
    EXPECT_TRUE(view.ShowsContainer("node_" + std::to_string(kContainers - 1U)));
}
} // namespace

namespace
{
/** @brief Headless ImGui frames drawing sidebar rows named by authored container and widget text. */
class AuthoredRowFrames : public testing::Test
{
protected:
    void SetUp() override
    {
        context_ = ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.DisplaySize = ImVec2(800.0f, 600.0f);
        io.DeltaTime = 1.0f / 60.0f;
        unsigned char* pixels = nullptr;
        int width = 0;
        int height = 0;
        io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
        // ImGui hands its log of rendered text to the clipboard callback; keep it inside the test.
        ImGui::GetPlatformIO().Platform_SetClipboardTextFn = StoreRenderedText;
        ImGui::GetPlatformIO().Platform_ClipboardUserData = &renderedText_;
    }

    void TearDown() override
    {
        ImGui::DestroyContext(context_);
    }

    static void StoreRenderedText(ImGuiContext*, const char* text)
    {
        *static_cast<std::string*>(ImGui::GetPlatformIO().Platform_ClipboardUserData) = text;
    }

    /** @brief Draws one frame of rows the way the sidebar does; fills @ref open_ and @ref pressed_. */
    void DrawRows()
    {
        open_.assign(ids_.size(), false);
        pressed_.assign(ids_.size(), false);
        rowOrigins_.assign(ids_.size(), ImVec2 {});
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(400.0f, 300.0f));
        ImGui::Begin("Authored rows");
        // Depth 0: capture the rendered text without the automatic opening of tree nodes that logging does.
        ImGui::LogToClipboard(0);
        for (std::size_t index = 0U; index < ids_.size(); ++index)
        {
            const editor::app::AuthoredRowScope rowScope(ids_[index]);
            if (drawSelectables_)
            {
                pressed_[index] = editor::app::AuthoredSelectable(texts_[index], false, ImGuiSelectableFlags_None);
                // The text follows the selectable on the same line: the row starts where the line does.
                rowOrigins_[index] = ImVec2(ImGui::GetWindowPos().x + ImGui::GetStyle().WindowPadding.x,
                                            ImGui::GetItemRectMin().y);
                continue;
            }

            open_[index] = editor::app::AuthoredTreeNode(texts_[index], ImGuiTreeNodeFlags_SpanAvailWidth);
            rowOrigins_[index] = ImGui::GetItemRectMin();
            if (open_[index])
            {
                ImGui::TreePop();
            }
        }
        ImGui::LogFinish();
        ImGui::End();
        ImGui::Render();
    }

    /** @brief Presses and releases the left button on the text of one row, one input per frame. */
    void ClickRow(const std::size_t index)
    {
        DrawRows();
        ImGuiIO& io = ImGui::GetIO();
        // Right of the tree arrow, inside the first line of text.
        io.AddMousePosEvent(rowOrigins_[index].x + 40.0f, rowOrigins_[index].y + 4.0f);
        DrawRows();
        io.AddMouseButtonEvent(0, true);
        DrawRows();
        const std::vector<bool> pressedOnPress = pressed_;
        io.AddMouseButtonEvent(0, false);
        DrawRows();
        for (std::size_t row = 0U; row < pressed_.size(); ++row)
        {
            pressed_[row] = pressed_[row] || pressedOnPress[row];
        }
        const std::vector<bool> pressedByTheClick = pressed_;
        DrawRows();
        pressed_ = pressedByTheClick;
    }

    std::vector<std::string> ids_;
    std::vector<std::string> texts_;
    std::vector<bool> open_;
    std::vector<bool> pressed_;
    std::vector<ImVec2> rowOrigins_;
    std::string renderedText_;
    bool drawSelectables_ = false;
    ImGuiContext* context_ = nullptr;
};
} // namespace

TEST_F(AuthoredRowFrames, ContainerIdsSharingATripleHashSuffixAreOneItemForImGuiButTwoRows)
{
    // The hazard the helpers exist for: as ImGui string ids, these container ids are a single item.
    ImGui::NewFrame();
    ImGui::Begin("Hazard");
    EXPECT_EQ(ImGui::GetID("Left###Panel"), ImGui::GetID("Right###Panel"));
    ImGui::End();
    ImGui::Render();

    // Two containers may also carry the same name: only their ids tell the rows apart.
    ids_ = {"Left###Panel", "Right###Panel"};
    texts_ = {"Panel", "Panel"};
    ClickRow(1U);
    EXPECT_FALSE(open_[0]) << "a click on the second container toggled the first one";
    EXPECT_TRUE(open_[1]) << "the second container could not be opened";

    ClickRow(0U);
    EXPECT_TRUE(open_[0]);
    EXPECT_TRUE(open_[1]) << "each container keeps its own open state";
}

TEST_F(AuthoredRowFrames, ContainerNameIsShownWholeEvenAfterADoubleHash)
{
    // ImGui hides the label text after "##": as labels both nodes would read "Zone".
    ids_ = {"zone_a", "zone_b"};
    texts_ = {"Zone##A", "Zone###B"};
    DrawRows();
    EXPECT_NE(renderedText_.find("Zone##A"), std::string::npos) << renderedText_;
    EXPECT_NE(renderedText_.find("Zone###B"), std::string::npos) << renderedText_;
}

TEST_F(AuthoredRowFrames, WidgetRowsSharingATripleHashSuffixAreEachPressedAndShownWhole)
{
    drawSelectables_ = true;
    ids_ = {"Left###Gauge", "Right###Gauge"};
    texts_ = {"Left###Gauge (widget)", "Right###Gauge (widget)"};

    ClickRow(1U);
    EXPECT_FALSE(pressed_[0]) << "a click on the second widget selected the first one";
    EXPECT_TRUE(pressed_[1]) << "the second widget could not be selected";
    EXPECT_NE(renderedText_.find("Left###Gauge (widget)"), std::string::npos) << renderedText_;
    EXPECT_NE(renderedText_.find("Right###Gauge (widget)"), std::string::npos) << renderedText_;

    ClickRow(0U);
    EXPECT_TRUE(pressed_[0]);
    EXPECT_FALSE(pressed_[1]);
}
