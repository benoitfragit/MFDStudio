/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
#pragma once

/**
 * @file
 * @brief ImGui rows named by authored text (container ids and names, widget ids).
 *
 * @details An authored string is never an ImGui label nor an ImGui string id. In a label ImGui hides
 * what follows `##`; for an id it restarts its hash at each `###`, so `Left###Panel` and
 * `Right###Panel` are one item: one of the two rows cannot be clicked, and a context menu opened on
 * one acts on the other. The helpers below scope a row by a hash of their own and draw the text
 * through a channel ImGui does not parse.
 */

#include <cstdint>
#include <string>
#include <string_view>

#include <imgui.h>

namespace editor::app
{
/**
 * @brief Value identifying one authored row for `ImGui::PushID(int)`.
 * @param identifier Authored identifier of the row; any byte is allowed.
 * @return A non-negative value that depends on every byte of @p identifier (FNV-1a, 31 bits kept).
 * @note Two identifiers collide as two ImGui string ids do, by hash value only: no character
 * sequence resets or truncates the hash.
 */
[[nodiscard]] constexpr int AuthoredRowId(const std::string_view identifier) noexcept
{
    std::uint32_t hash = 2166136261U;
    for (const char character : identifier)
    {
        hash ^= static_cast<unsigned char>(character);
        hash *= 16777619U;
    }
    return static_cast<int>(hash & 0x7FFFFFFFU);
}

/**
 * @brief ImGui id scope of one authored row, closed when the object leaves its block.
 * @note The scope must outlive the `ImGui::TreePop` of a node opened inside it; declaring it before
 * the node guarantees that order on every return path.
 */
class AuthoredRowScope
{
public:
    /** @param identifier Authored identifier of the row, unique among its sibling rows. */
    explicit AuthoredRowScope(const std::string_view identifier)
    {
        ImGui::PushID(AuthoredRowId(identifier));
    }

    ~AuthoredRowScope()
    {
        ImGui::PopID();
    }

    AuthoredRowScope(const AuthoredRowScope&) = delete;
    AuthoredRowScope& operator=(const AuthoredRowScope&) = delete;
};

/**
 * @brief Tree node whose visible label is an authored text, shown whole.
 * @param text Authored name or identifier.
 * @param flags ImGui tree node flags.
 * @return Whether the node is open; `ImGui::TreePop` is then due as for any tree node.
 * @pre Called inside the @ref AuthoredRowScope of the row.
 * @note The node is the last ImGui item on return, so hover, click, drag and context menu queries
 * refer to it as they do after `ImGui::TreeNodeEx`.
 */
[[nodiscard]] inline bool AuthoredTreeNode(const std::string& text, const ImGuiTreeNodeFlags flags)
{
    // The text is a format argument: ImGui renders it as it is and takes the id from the first argument.
    return ImGui::TreeNodeEx("##authored_node", flags, "%s", text.c_str());
}

/**
 * @brief Selectable row whose visible text is an authored text, shown whole.
 * @param text Authored name or identifier.
 * @param selected Whether the row is drawn as selected.
 * @param flags ImGui selectable flags.
 * @return `true` when the row was pressed on this frame.
 * @pre Called inside the @ref AuthoredRowScope of the row.
 * @note The text is the last ImGui item on return, not the selectable.
 */
[[nodiscard]] inline bool AuthoredSelectable(const std::string& text, const bool selected,
                                             const ImGuiSelectableFlags flags)
{
    const bool pressed = ImGui::Selectable("##authored_row", selected, flags);
    ImGui::SameLine(0.0f, 0.0f);
    ImGui::TextUnformatted(text.data(), text.data() + text.size());
    return pressed;
}
} // namespace editor::app
