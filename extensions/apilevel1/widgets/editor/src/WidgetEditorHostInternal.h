/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
#pragma once

/**
 * @file
 * @brief Internal validation helpers for the widget-editor DLL boundary.
 */

#include "mfd/apilevel1/ContainerTypes.h"
#include "mfd/apilevel1/widgets/WidgetEditorAbi.h"

#include <imgui.h>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace mfd::api1::internal
{
struct TextFieldBounds
{
    ImVec2 min {};
    ImVec2 max {};
};

/** @brief Host-only state behind the opaque DLL callback context. */
struct WidgetEditorDrawContext
{
    TextFieldBounds* textBounds = nullptr;
    const std::vector<std::string>* parentChoices = nullptr;
};

/**
 * @brief Writes one parent choice into a DLL-owned buffer.
 * @param choice Container id, or empty for the Page root.
 * @return `false` and leaves @p parent untouched when the id does not fit with its terminator.
 */
[[nodiscard]] bool CopyWidgetParentChoice(std::string_view choice, char* parent, std::size_t capacity) noexcept;

/**
 * @brief Draws one row of the parent picker for a container id.
 * @param index Position of the row among the choices; it scopes the ImGui id of the row.
 * @param containerId Container id, shown verbatim.
 * @param selected Whether the row is the current parent.
 * @return `true` when the user picked the row.
 * @note A container id may contain `##` or `###`. As an ImGui label it would lose the text after `##`
 *       and take its item id from the text after `###` alone, so two containers could read the same
 *       or share one item that cannot be picked. The row therefore never uses the id as a label.
 */
bool DrawWidgetParentChoice(std::size_t index, const std::string& containerId, bool selected);

/**
 * @brief Opens a combo whose closed frame shows @p preview verbatim.
 * @param comboId ImGui label of the combo: a literal of the caller such as `"##value"`, never user text.
 * @param preview Text shown while the combo is closed, for example a container id.
 * @return What `ImGui::BeginCombo` returns; the caller calls `ImGui::EndCombo` when it is `true`.
 * @note As the preview argument of `ImGui::BeginCombo` a container id would lose the text after `##`.
 *       The combo is therefore opened without a preview and the text is drawn over the preview area
 *       of its frame, clipped to that area. The combo stays the last ImGui item.
 */
bool BeginComboWithVerbatimPreview(const char* comboId, std::string_view preview);

/**
 * @brief Fills the placement fields of the inspector draft from the ownership edge of one widget.
 * @param draft Host-owned draft kept between frames; only its eight placement fields are written.
 * @param containers Containers of the Page that holds the widget.
 * @param widgetId Exact widget instance id.
 * @note A root widget has no ownership edge: the fields then take the defaults of
 *       `ContainerChildPlacement`. The draft outlives the selection, so without that reset the first
 *       parent given to a root widget would inherit the placement of the widget inspected before.
 */
inline void FillWidgetDraftPlacement(MfdWidgetEditorDraftV1& draft, const std::vector<ContainerDefinition>& containers,
                                     const std::string_view widgetId)
{
    const ContainerChildPlacement rootPlacement {};
    const ContainerChildPlacement* placement = &rootPlacement;
    for (const ContainerDefinition& container : containers)
    {
        for (const ContainerChildPlacement& edge : container.children)
        {
            if (edge.kind == ContainerChildKind::Widget && edge.childId == widgetId) placement = &edge;
        }
    }
    draft.resize_mode = static_cast<int32_t>(placement->resizeMode);
    draft.horizontal_alignment = static_cast<int32_t>(placement->horizontalAlignment);
    draft.vertical_alignment = static_cast<int32_t>(placement->verticalAlignment);
    draft.row = placement->row;
    draft.column = placement->column;
    draft.row_span = placement->rowSpan;
    draft.column_span = placement->columnSpan;
    draft.render_order = placement->renderOrder;
}

/** @brief Draw the host text field and report a changed value only when the user commits. */
bool DrawWidgetTextField(TextFieldBounds& bounds, const char* label, char* value, std::size_t capacity);

/** @brief Identify the owner of a changed text field in a validated DLL draft. */
inline uint32_t WidgetTextAction(const MfdWidgetEditorDraftV1& draft,
                                      std::string_view instanceId, std::string_view parent, std::string_view text,
                                      std::string_view definitionId, std::string_view defaultText) noexcept
{
    if (!draft.definition_only && (instanceId != draft.id || parent != draft.parent || text != draft.text)) return 1U;
    if (definitionId != draft.definition_id || defaultText != draft.default_text) return 2U;
    return 0U;
}

/**
 * @brief Validates every host-owned invariant after an external editor draw call.
 * @param draft Draft potentially mutated by the editor DLL.
 * @return `true` only when the structure size is unchanged and every fixed buffer is null-terminated.
 */
[[nodiscard]] bool IsWidgetEditorDraftValidAfterDraw(const MfdWidgetEditorDraftV1& draft) noexcept;
} // namespace mfd::api1::internal
