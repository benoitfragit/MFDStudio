/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
#pragma once

/**
 * @file
 * @brief Decides which keyboard shortcut of the editor shell may act on one frame.
 */

namespace editor::app
{
/** @brief Keyboard shortcuts routed by `EditorApplication::HandleShortcuts`. */
enum class EditorShortcut
{
    /** @brief F11: toggles the fullscreen Page preview. Changes the layout only. */
    ToggleFullscreenPreview,
    /** @brief Ctrl+S: writes the window, its pages and its library to disk. */
    Save,
    /** @brief Ctrl+Z: restores the previous Undo snapshot. */
    Undo,
    /** @brief Ctrl+Y or Ctrl+Shift+Z: restores the next Redo snapshot. */
    Redo,
    /** @brief Arrow keys: move the selection. */
    NudgeSelection,
    /** @brief Ctrl+C: copies the selection into the editor clipboard. The document is not changed. */
    Copy,
    /** @brief Ctrl+X: removes the selected Page reticles after copying them. */
    Cut,
    /** @brief Ctrl+V: inserts the copied reticles or primitive. */
    Paste,
    /** @brief Del: deletes the selection. */
    DeleteSelection,
    /** @brief Esc: leaves the fullscreen preview, a focused studio, a layer focus or a selection. */
    LeaveMode
};

/** @brief Who else may own the keyboard on the frame a shortcut is evaluated. */
struct ShortcutContext
{
    /** @brief A text field has the keyboard (`ImGuiIO::WantTextInput`). */
    bool textInputActive = false;
    /**
     * @brief A popup is open at any level: a modal dialog, a menu, a context menu, a combo list or a
     * color picker.
     * @note ImGui has no public query for "a modal is open", so every popup counts: Del and Esc already
     * followed that rule.
     */
    bool popupOpen = false;
};

/**
 * @brief Tells whether one shell shortcut may act on this frame.
 * @param shortcut Shortcut about to be evaluated.
 * @param context Other keyboard owners of the frame.
 * @return `false` for every shortcut that changes the document, the files or the selection while a
 * popup is open, so nothing is edited behind a dialog the user is reviewing; and for every shortcut
 * but Save while a text field has the keyboard, so the field keeps its own editing keys.
 * @note Copy and the fullscreen toggle change neither the document nor the files: a popup does not
 * block them. Save commits the text field being edited, as it always did, but never under a popup.
 * @note The answer must be read before any `ImGui::Shortcut` call for the chord: a call that is not
 * made claims no route, so the text field of an open popup keeps Ctrl+Z, Ctrl+X, Ctrl+C and Ctrl+V.
 */
[[nodiscard]] constexpr bool IsShortcutAllowed(const EditorShortcut shortcut, const ShortcutContext& context) noexcept
{
    switch (shortcut)
    {
    case EditorShortcut::Save:
        return !context.popupOpen;
    case EditorShortcut::ToggleFullscreenPreview:
    case EditorShortcut::Copy:
        return !context.textInputActive;
    case EditorShortcut::Undo:
    case EditorShortcut::Redo:
    case EditorShortcut::NudgeSelection:
    case EditorShortcut::Cut:
    case EditorShortcut::Paste:
    case EditorShortcut::DeleteSelection:
    case EditorShortcut::LeaveMode:
        return !context.textInputActive && !context.popupOpen;
    }

    return false;
}
} // namespace editor::app
