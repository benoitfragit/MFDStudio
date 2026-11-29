/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */

/** @file @brief Editor DLL UI-facade handshake and lifecycle tests for API LEVEL 1. */

#include "mfd/apilevel1/ContainerEditorAbi.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace
{
struct FacadeState
{
    int calls = 0;
    int sectionCalls = 0;
};

void MFD_CONTAINER_EDITOR_CALL CountText(void* context, const char*)
{
    ++static_cast<FacadeState*>(context)->calls;
}

std::uint8_t MFD_CONTAINER_EDITOR_CALL CountSection(void* context, const char*, const char*, std::uint8_t)
{
    auto& state = *static_cast<FacadeState*>(context);
    ++state.calls;
    ++state.sectionCalls;
    return 1U;
}

std::uint8_t MFD_CONTAINER_EDITOR_CALL CountCheckbox(void* context, const char*, std::uint8_t*)
{
    ++static_cast<FacadeState*>(context)->calls;
    return 0U;
}

std::uint8_t MFD_CONTAINER_EDITOR_CALL CountDragFloat(void* context, const char*, float*, float, float, float)
{
    ++static_cast<FacadeState*>(context)->calls;
    return 0U;
}

std::uint8_t MFD_CONTAINER_EDITOR_CALL CountDragFloat2(void* context, const char*, float*, float, float, float)
{
    ++static_cast<FacadeState*>(context)->calls;
    return 0U;
}

std::uint8_t MFD_CONTAINER_EDITOR_CALL CountCombo(void* context, const char*, std::int32_t*, const char* const*, std::size_t)
{
    ++static_cast<FacadeState*>(context)->calls;
    return 0U;
}

std::uint8_t MFD_CONTAINER_EDITOR_CALL CountColor(void* context, const char*, float*)
{
    ++static_cast<FacadeState*>(context)->calls;
    return 0U;
}

/** @brief Records every caption the extension asks the host to draw. */
struct LabelRecorder
{
    std::vector<std::string> labels;

    [[nodiscard]] bool Contains(const std::string& label) const
    {
        return std::find(labels.begin(), labels.end(), label) != labels.end();
    }
};

void Record(void* context, const char* label)
{
    static_cast<LabelRecorder*>(context)->labels.emplace_back(label == nullptr ? "" : label);
}

void MFD_CONTAINER_EDITOR_CALL RecordText(void* context, const char* label) { Record(context, label); }

std::uint8_t MFD_CONTAINER_EDITOR_CALL RecordSection(void* context, const char*, const char* label, std::uint8_t)
{
    Record(context, label);
    return 1U;
}

std::uint8_t MFD_CONTAINER_EDITOR_CALL RecordCheckbox(void* context, const char* label, std::uint8_t*)
{
    Record(context, label);
    return 0U;
}

std::uint8_t MFD_CONTAINER_EDITOR_CALL RecordDragFloat(void* context, const char* label, float*, float, float, float)
{
    Record(context, label);
    return 0U;
}

std::uint8_t MFD_CONTAINER_EDITOR_CALL RecordDragFloat2(void* context, const char* label, float*, float, float, float)
{
    Record(context, label);
    return 0U;
}

std::uint8_t MFD_CONTAINER_EDITOR_CALL RecordCombo(void* context, const char* label, std::int32_t*, const char* const*,
                                                   std::size_t)
{
    Record(context, label);
    return 0U;
}

std::uint8_t MFD_CONTAINER_EDITOR_CALL RecordColor(void* context, const char* label, float*)
{
    Record(context, label);
    return 0U;
}
} // namespace

TEST(ContainerEditorExtensionTests, ValidatesAbiAndDrawsThroughHostOwnedFacade)
{
    MfdContainerEditorApiV1 api {};
    api.struct_size = sizeof(api) - 1U;
    EXPECT_NE(mfd_get_container_editor_api_v1(&api), 0U);
    api = {};
    api.struct_size = sizeof(api);
    ASSERT_EQ(mfd_get_container_editor_api_v1(&api), 0U);
    ASSERT_NE(api.draw_inspector, nullptr);

    FacadeState state;
    MfdContainerEditorUiFacadeV1 facade {
        sizeof(MfdContainerEditorUiFacadeV1), MFD_CONTAINER_EDITOR_UI_FACADE_VERSION, &state,
        &CountText, &CountCheckbox, &CountDragFloat, &CountDragFloat2, &CountCombo, &CountColor, &CountSection};
    std::uint32_t type = 0U;
    std::uint32_t sizeMode = 0U;
    std::uint32_t orientation = 0U;
    std::uint32_t alignment = 0U;
    std::uint32_t rows = 1U;
    std::uint32_t columns = 1U;
    std::uint32_t horizontalScroll = 0U;
    std::uint32_t verticalScroll = 0U;
    std::uint8_t visible = 1U;
    std::uint8_t enabled = 1U;
    std::uint8_t exposed = 0U;
    std::uint8_t clipContent = 1U;
    std::uint8_t backgroundVisible = 0U;
    std::uint8_t borderVisible = 0U;
    std::array<float, 2U> position {};
    std::array<float, 2U> size {0.5f, 0.5f};
    std::array<float, 2U> minimumSize {0.02f, 0.02f};
    std::array<float, 4U> padding {};
    std::array<float, 2U> scrollOffset {};
    std::array<float, 4U> background {};
    std::array<float, 4U> border {};
    std::array<float, 4U> track {};
    std::array<float, 4U> thumb {};
    std::array<float, 4U> hover {};
    std::array<float, 4U> active {};
    std::array<float, 4U> margins {};
    float spacing = 0.0f;
    float scrollbarThickness = 0.025f;
    float minimumThumb = 0.05f;
    float borderThickness = 0.0f;
    float cornerRadius = 0.0f;
    float scrollbarRadius = 0.0f;
    std::uint32_t childResizeMode = 1U;
    std::uint32_t childHorizontalAlignment = 0U;
    std::uint32_t childVerticalAlignment = 0U;
    std::uint32_t childRow = 0U;
    std::uint32_t childColumn = 0U;
    std::uint32_t childRowSpan = 1U;
    std::uint32_t childColumnSpan = 1U;
    std::int32_t childRenderOrder = 0;
    MfdContainerEditorSelectionV1 selection {
        sizeof(MfdContainerEditorSelectionV1), "main", &type, &sizeMode,
        position.data(), size.data(), minimumSize.data(),
        &visible, &enabled, &exposed, padding.data(), &spacing, &orientation, &alignment, &rows, &columns,
        &horizontalScroll, &verticalScroll, scrollOffset.data(), &scrollbarThickness, &minimumThumb, &clipContent,
        &backgroundVisible, &borderVisible, background.data(), border.data(), track.data(), thumb.data(),
        hover.data(), active.data(), &borderThickness, &cornerRadius, &scrollbarRadius, margins.data(),
        "parent", 1U, 0U, &childResizeMode, &childHorizontalAlignment, &childVerticalAlignment,
        &childRow, &childColumn, &childRowSpan, &childColumnSpan, &childRenderOrder};

    EXPECT_EQ(api.draw_inspector(&facade, &selection), 0U);
    EXPECT_GT(state.calls, 20);
    // Scrollbar style is hidden while no axis scrolls: General, Geometry, Placement, Scrolling, Appearance.
    EXPECT_GE(state.sectionCalls, 5);
    const int validCallCount = state.calls;
    facade.version = MFD_CONTAINER_EDITOR_UI_FACADE_VERSION + 1U;
    EXPECT_EQ(api.draw_inspector(&facade, &selection), 0U);
    EXPECT_EQ(state.calls, validCallCount);

    facade.version = MFD_CONTAINER_EDITOR_UI_FACADE_VERSION;
    facade.struct_size = offsetof(MfdContainerEditorUiFacadeV1, begin_section);
    facade.begin_section = nullptr;
    state = {};
    EXPECT_EQ(api.draw_inspector(&facade, &selection), 0U);
    EXPECT_GT(state.calls, 20);
    EXPECT_EQ(state.sectionCalls, 0);

    // Contextual fields: each one appears only while the option it depends on is enabled.
    facade.struct_size = sizeof(MfdContainerEditorUiFacadeV1);
    facade.begin_section = &RecordSection;
    facade.text = &RecordText;
    facade.checkbox = &RecordCheckbox;
    facade.drag_float = &RecordDragFloat;
    facade.drag_float2 = &RecordDragFloat2;
    facade.combo = &RecordCombo;
    facade.color_edit4 = &RecordColor;
    LabelRecorder recorder;
    facade.host_context = &recorder;

    EXPECT_EQ(api.draw_inspector(&facade, &selection), 0U);
    for (const char* hidden : {"Scroll offset", "Scrollbar thickness", "Minimum thumb size", "Scrollbar style",
                               "Track color", "Background color", "Border color", "Border thickness", "Corner radius"})
    {
        EXPECT_FALSE(recorder.Contains(hidden)) << hidden;
    }
    for (const char* shown : {"Horizontal scroll", "Vertical scroll", "Clip content", "Draw background", "Draw border",
                              "Scrolling (off)", "Appearance (none)"})
    {
        EXPECT_TRUE(recorder.Contains(shown)) << shown;
    }

    verticalScroll = 1U;
    backgroundVisible = 1U;
    recorder.labels.clear();
    EXPECT_EQ(api.draw_inspector(&facade, &selection), 0U);
    for (const char* shown : {"Scroll offset", "Scrollbar thickness", "Minimum thumb size", "Scrollbar style",
                              "Track color", "Background color", "Corner radius", "Scrolling (vertical)",
                              "Appearance (background)"})
    {
        EXPECT_TRUE(recorder.Contains(shown)) << shown;
    }
    EXPECT_FALSE(recorder.Contains("Border color"));
    EXPECT_FALSE(recorder.Contains("Border thickness"));

    borderVisible = 1U;
    horizontalScroll = 2U;
    recorder.labels.clear();
    EXPECT_EQ(api.draw_inspector(&facade, &selection), 0U);
    for (const char* shown : {"Border color", "Border thickness", "Scrolling (both axes)",
                              "Appearance (background, border)"})
    {
        EXPECT_TRUE(recorder.Contains(shown)) << shown;
    }

    // Hiding a field never rewrites the value stored behind it.
    scrollbarThickness = 0.031f;
    borderThickness = 0.007f;
    background = {0.1f, 0.2f, 0.3f, 0.4f};
    verticalScroll = 0U;
    horizontalScroll = 0U;
    backgroundVisible = 0U;
    borderVisible = 0U;
    EXPECT_EQ(api.draw_inspector(&facade, &selection), 0U);
    EXPECT_FLOAT_EQ(scrollbarThickness, 0.031f);
    EXPECT_FLOAT_EQ(borderThickness, 0.007f);
    EXPECT_FLOAT_EQ(background[2], 0.3f);
}
