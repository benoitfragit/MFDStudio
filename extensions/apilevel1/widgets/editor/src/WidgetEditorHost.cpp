#include "mfd/apilevel1/widgets/WidgetEditorHost.h"
#include "EditorUiTheme.h"
#include "WidgetEditorHostInternal.h"
#include <imgui.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <string_view>
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#endif
namespace mfd::api1
{
namespace internal
{
namespace
{
bool HasNullTerminator(const char* value, const std::size_t capacity) noexcept
{
    return std::memchr(value, '\0', capacity) != nullptr;
}
} // namespace

bool IsWidgetEditorDraftValidAfterDraw(const MfdWidgetEditorDraftV1& draft) noexcept
{
    return draft.struct_size == sizeof(MfdWidgetEditorDraftV1) &&
           HasNullTerminator(draft.id, sizeof(draft.id)) &&
           HasNullTerminator(draft.parent, sizeof(draft.parent)) &&
           HasNullTerminator(draft.text, sizeof(draft.text)) &&
           HasNullTerminator(draft.definition_id, sizeof(draft.definition_id)) &&
           HasNullTerminator(draft.default_text, sizeof(draft.default_text)) &&
           HasNullTerminator(draft.binding_primitive, sizeof(draft.binding_primitive));
}
bool CopyWidgetParentChoice(const std::string_view choice, char* parent, const std::size_t capacity) noexcept
{
    if (parent == nullptr || capacity == 0U || choice.size() >= capacity) return false;
    std::memcpy(parent, choice.data(), choice.size());
    parent[choice.size()] = '\0';
    return true;
}

bool DrawWidgetParentChoice(const std::size_t index, const std::string& containerId, const bool selected)
{
    // The id is never an ImGui label: the row is identified by its index and its text is drawn verbatim.
    ImGui::PushID(static_cast<int>(index));
    const bool picked = ImGui::Selectable("##choice", selected);
    ImGui::SameLine(0.0f, 0.0f);
    ImGui::TextUnformatted(containerId.c_str());
    ImGui::PopID();
    return picked;
}

bool BeginComboWithVerbatimPreview(const char* comboId, const std::string_view preview)
{
    // Everything is read before BeginCombo: it consumes the pending item width and, once its popup is
    // open, makes the popup the current window.
    ImDrawList* const drawList = ImGui::GetWindowDrawList();
    ImFont* const font = ImGui::GetFont();
    const float fontSize = ImGui::GetFontSize();
    const ImU32 textColor = ImGui::GetColorU32(ImGuiCol_Text);
    const ImVec2 padding = ImGui::GetStyle().FramePadding;
    const ImVec2 frameMin = ImGui::GetCursorScreenPos();
    const float frameHeight = ImGui::GetFrameHeight();
    // The arrow button takes one frame height at the right end of the combo; the rest is the preview area.
    const ImVec2 previewMax {frameMin.x + std::max(0.0f, ImGui::CalcItemWidth() - frameHeight), frameMin.y + frameHeight};
    const ImVec2 textMin {frameMin.x + padding.x, frameMin.y + padding.y};
    const ImVec4 clip {textMin.x, textMin.y, previewMax.x, previewMax.y};
    // A collapsed window skips its items but still renders its draw list: draw nothing there either.
    const bool previewVisible =
        !preview.empty() && !ImGui::IsWindowCollapsed() && ImGui::IsRectVisible(frameMin, previewMax);

    // No preview argument: ImGui would cut the text at "##". ImGui::Combo also passes null for "no preview".
    const bool open = ImGui::BeginCombo(comboId, nullptr);
    if (previewVisible)
    {
        const char* const textEnd = preview.data() + preview.size();
        drawList->AddText(font, fontSize, textMin, textColor, preview.data(), textEnd, 0.0f, &clip);
        // ImGui hands the preview it draws itself to its text log, in braces; keep this one in the log too.
        const std::size_t loggableLength = static_cast<std::size_t>(std::numeric_limits<int>::max());
        const int loggedLength = static_cast<int>(std::min(preview.size(), loggableLength));
        ImGui::LogText("{ %.*s }", loggedLength, preview.data());
    }
    return open;
}

bool DrawWidgetTextField(TextFieldBounds& bounds, const char* label, char* value, std::size_t capacity)
{
    if (!value || capacity == 0 || capacity > 4097) return 0;
    editor::ui::BeginInspectorField(label);
    std::array<char, 4097> original;
    std::memcpy(original.data(), value, capacity);
    const bool entered = ImGui::InputText("##value", value, capacity, ImGuiInputTextFlags_EnterReturnsTrue);
    const bool cancelled = ImGui::IsItemDeactivated() && ImGui::IsKeyPressed(ImGuiKey_Escape, false);
    if (cancelled) std::memcpy(value, original.data(), capacity);
    const bool changed = !cancelled && (entered || ImGui::IsItemDeactivatedAfterEdit()) &&
                         std::strncmp(original.data(), value, capacity) != 0;
    if (ImGui::IsItemActive())
    {
        bounds = {ImGui::GetItemRectMin(), ImGui::GetItemRectMax()};
    }
    editor::ui::EndInspectorField();
    return changed;
}
} // namespace internal

namespace
{
void MFD_WIDGET_EDITOR_CALL Text(void*, const char* label) { ImGui::TextWrapped("%s", label); }
std::uint8_t MFD_WIDGET_EDITOR_CALL Input(void* context, const char* label, char* value, std::size_t capacity)
{
    return internal::DrawWidgetTextField(
        *static_cast<internal::WidgetEditorDrawContext*>(context)->textBounds, label, value, capacity);
}
std::uint8_t MFD_WIDGET_EDITOR_CALL BeginSection(void*, const char* sectionId, const char* label, std::uint8_t defaultOpen)
{
    if (sectionId == nullptr || label == nullptr) return 0U;
    return editor::ui::BeginInspectorSection(sectionId, label, defaultOpen != 0U, false) ? 1U : 0U;
}
std::uint8_t MFD_WIDGET_EDITOR_CALL ParentPicker(void* context, const char* label, char* parent, std::size_t capacity)
{
    const auto* drawContext = static_cast<internal::WidgetEditorDrawContext*>(context);
    if (label == nullptr || parent == nullptr || capacity == 0U || std::memchr(parent, '\0', capacity) == nullptr) return 0U;
    const std::string current(parent);
    bool changed = false;
    editor::ui::BeginInspectorField(label);
    if (internal::BeginComboWithVerbatimPreview("##value", current.empty() ? std::string_view("Page (root)") : current))
    {
        if (ImGui::Selectable("Page (root)", current.empty()))
            changed = internal::CopyWidgetParentChoice({}, parent, capacity) && !current.empty();
        if (drawContext->parentChoices != nullptr)
        {
            const std::vector<std::string>& choices = *drawContext->parentChoices;
            for (std::size_t index = 0; index < choices.size(); ++index)
            {
                const std::string& choice = choices[index];
                if (internal::DrawWidgetParentChoice(index, choice, choice == current) && choice != current)
                    changed = internal::CopyWidgetParentChoice(choice, parent, capacity);
            }
        }
        ImGui::EndCombo();
    }
    editor::ui::EndInspectorField();
    return changed ? 1U : 0U;
}
std::uint8_t MFD_WIDGET_EDITOR_CALL Checkbox(void*, const char* label, std::uint8_t* value)
{
    bool checked = *value != 0;
    editor::ui::BeginInspectorField(label);
    const bool changed = ImGui::Checkbox("##value", &checked);
    editor::ui::EndInspectorField();
    *value = checked;
    return changed;
}
std::uint8_t MFD_WIDGET_EDITOR_CALL Number(void*, const char* label, double* value, double minimum, double maximum)
{
    editor::ui::BeginInspectorField(label);
    const bool changed = ImGui::InputDouble("##value", value, 0, 0, "%.6g");
    editor::ui::EndInspectorField();
    if (changed && std::isfinite(*value) && minimum <= maximum) *value = std::clamp(*value, minimum, maximum);
    return changed;
}
std::uint8_t MFD_WIDGET_EDITOR_CALL Combo(void*, const char* label, std::int32_t* value, const char* const* labels, std::size_t count)
{
    if (!count || count > 64) return 0;
    const auto previous = *value;
    editor::ui::BeginInspectorField(label);
    if (ImGui::BeginCombo("##value", labels[std::clamp<std::int32_t>(*value, 0, static_cast<std::int32_t>(count - 1))]))
    {
        for (std::size_t index = 0; index < count; ++index)
            if (ImGui::Selectable(labels[index], *value == static_cast<std::int32_t>(index))) *value = static_cast<std::int32_t>(index);
        ImGui::EndCombo();
    }
    editor::ui::EndInspectorField();
    return previous != *value;
}
std::uint8_t MFD_WIDGET_EDITOR_CALL Button(void*, const char* label) { return ImGui::Button(label); }
}
class WidgetEditorHost::Impl
{
public:
#if defined(_WIN32)
    HMODULE module = nullptr;
#endif
    internal::TextFieldBounds textBounds {};
    MfdWidgetEditorApiV1 api {};
};
WidgetEditorHost::WidgetEditorHost() : impl_(std::make_unique<Impl>()) {}
WidgetEditorHost::~WidgetEditorHost() { Unload(); }
void WidgetEditorHost::Unload() noexcept
{
    impl_->api = {};
#if defined(_WIN32)
    if (impl_->module) { FreeLibrary(impl_->module); impl_->module = nullptr; }
#endif
}
bool WidgetEditorHost::IsLoaded() const noexcept { return impl_->api.draw != nullptr; }
const std::string& WidgetEditorHost::Diagnostic() const noexcept { return diagnostic_; }
bool WidgetEditorHost::Load(const std::filesystem::path& file)
{
    Unload();
#if defined(_WIN32)
    impl_->module = LoadLibraryW(file.c_str());
    if (impl_->module)
    {
        // Win32 resolves an untyped symbol; convert only to this exact C ABI query signature.
        const auto query = reinterpret_cast<uint32_t(MFD_WIDGET_EDITOR_CALL*)(MfdWidgetEditorApiV1*)>(
            GetProcAddress(impl_->module, "mfd_get_widgets_editor_api_v1"));
        impl_->api.struct_size = sizeof(impl_->api);
        if (query && query(&impl_->api) == 0U && impl_->api.struct_size >= sizeof(impl_->api) &&
            impl_->api.abi_version == 1U && (impl_->api.capabilities & 1U) != 0 && impl_->api.draw)
        { diagnostic_.clear(); return true; }
    }
#endif
    diagnostic_ = "Missing/incompatible API LEVEL 1 Widgets editor: " + file.string();
    Unload();
    return false;
}
bool WidgetEditorHost::EnsureLoaded(const std::filesystem::path& windowFile)
{
    if (IsLoaded()) return true;
#if defined(_WIN32)
    std::array<wchar_t, 32768> path {};
    const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (length && length < path.size() && Load(std::filesystem::path(std::wstring(path.data(), length)).parent_path() /
                                             "mfd_editor_widgets_api1.dll")) return true;
#endif
    return Load(windowFile.parent_path() / "mfd_editor_widgets_api1.dll");
}
bool WidgetEditorHost::LeavingTextField() const noexcept
{
    const auto& bounds = impl_->textBounds;
    const ImVec2 mouse = ImGui::GetMousePos();
    const bool outside = mouse.x < bounds.min.x || mouse.x >= bounds.max.x ||
                         mouse.y < bounds.min.y || mouse.y >= bounds.max.y;
    return ImGui::GetIO().AppFocusLost ||
           (outside && (ImGui::IsMouseClicked(ImGuiMouseButton_Left) || ImGui::IsMouseClicked(ImGuiMouseButton_Right)));
}

std::uint32_t WidgetEditorHost::Draw(MfdWidgetEditorDraftV1& draft, const std::vector<std::string>& parentChoices) const
{
    if (!IsLoaded()) return 0;
    internal::WidgetEditorDrawContext context {&impl_->textBounds, &parentChoices};
    const MfdWidgetEditorUiV1 ui {
        sizeof(ui), 1U, &context, Text, Input, Checkbox, Number, Combo, Button, BeginSection, ParentPicker};
    const std::uint32_t actions = impl_->api.draw(&ui, &draft);
    return internal::IsWidgetEditorDraftValidAfterDraw(draft) ? actions & 127U : 0U;
}
}
