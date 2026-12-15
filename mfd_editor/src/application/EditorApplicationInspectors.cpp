#include "internal/application/EditorColorPicker.h"

#include "internal/application/EditorExternalStreamInspector.h"
/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
#include "EditorApplication.h"

/**
 * @file
 * @brief Editor inspector implementation extracted from `EditorApplication`.
 */

#include <misc/cpp/imgui_stdlib.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <numeric>
#include <string_view>
#include <unordered_map>

#include "internal/application/EditorApplicationInternal.h"
#include "EditorTutorialController.h"
#include "EditorTutorialData.h"
#include "EditorIcons.h"
#include "EditorUiTheme.h"
#include "internal/application/EditorApplicationAuthoringSupport.h"
#include "internal/application/EditorInspectorStringEdit.h"
#include "internal/application/EditorPrimitiveInspectorScope.h"
#include "mfd/ipc/UdpLimits.h"
#include "mfd/model/RuntimeBudgets.h"
#include "mfd/apilevel1/ContainerLayoutEngine.h"
#include "TextDecorationGeometry.h"

namespace
{
using editor::ui::AccentButton;
using editor::ui::BeginInspectorField;
using editor::ui::BeginInspectorSection;
using editor::ui::DisabledTextWrapped;
using editor::ui::DrawInspectorHeading;
using editor::ui::EditorIcon;
using editor::ui::EndInspectorField;
using editor::ui::IconButton;
using editor::ui::InspectorHelpMarker;
using editor::ui::ShowItemTooltip;
using editor::detail::BootstrapEditorLayersForPage;
using editor::detail::MovePageLayer;
using editor::detail::PageLayerMoveDirection;
using editor::detail::ClampFeedbackFastIntervalSeconds;
using editor::detail::ClampFeedbackHeartbeatIntervalSeconds;
using editor::detail::CopyTextBuffer;
using editor::detail::kPrimitiveTypes;
using editor::detail::kTutorialAircraftTemplateId;
using editor::detail::kTutorialStrobeCursorTemplateId;
using editor::detail::kTutorialPage1OwnshipReticleId;
using editor::detail::ReticleHasFillCapablePrimitive;
using editor::detail::SeedPrimitiveFillColorIfNeeded;
using editor::detail::SeedReticleFillOverrideIfNeeded;
using editor::detail::ToColorRgba;
using editor::detail::VisibleFillColorFromStroke;
using editor::app::ClearBlinkReferencesForRemovedType;
using editor::app::ClearEditorLayerReferences;
using editor::app::CollectClipPrimitiveOptions;
using editor::app::CountBlinkReferences;
using editor::app::CountDynamicLayerBindings;
using editor::app::CountEditorLayerAssignments;
using editor::app::ClipPrimitiveOption;
using editor::app::EffectiveDefaultBlinkTypeIndex;
using editor::app::FindBlinkTypeIndex;
using editor::app::IsReticleVisibleInEditor;
using editor::app::kInvalidBlinkTypeIndex;
using editor::app::LineStyleLabel;
using editor::app::MakeUniqueBlinkTypeName;
using editor::app::NextPageDynamicOrderInLayer;
using editor::app::PageHasDynamicTemplateBinding;
using editor::app::PageLayerOrder;
using editor::app::PageStrobeDisplayLabel;
using editor::app::PageStrobeNameExistsExact;
using editor::app::PageTitleDecorationLabel;
using editor::app::PrimitiveTypeLabel;
using editor::app::RefreshBlinkBindingForEditor;
using editor::app::RefreshPageBlinkStateForEditor;
using editor::app::RenameBlinkReferences;
using editor::app::RenameEditorLayerReferences;
using editor::app::ReticleClipModeLabel;
using editor::app::SetActivePageStrobe;
using editor::app::SuggestPageStrobeDraftName;
using editor::app::SummarizeDynamicLayerBindings;
using editor::app::SupportsPrimitiveLineStyle;
using editor::app::UpdateDefaultBlinkAfterRemoval;
}

namespace
{
class ContainerInspectorRollback final
{
public:
    ContainerInspectorRollback(mfd::api1::ContainerDefinition& live,
                               mfd::api1::ContainerChildPlacement* placement,
                               mfd::api1::ContainerInspectorEdit& edit) noexcept
        : live_(live), placement_(placement), edit_(edit)
    {
        Swap();
    }
    ~ContainerInspectorRollback() { if (applied_ && !committed_) Swap(); }
    void RestoreOriginal() noexcept { Swap(); applied_ = false; }
    void ReapplyDraft() noexcept { Swap(); applied_ = true; }
    void Commit() noexcept { committed_ = true; }
    ContainerInspectorRollback(const ContainerInspectorRollback&) = delete;
    ContainerInspectorRollback& operator=(const ContainerInspectorRollback&) = delete;
private:
    void Swap() noexcept
    {
        std::swap(live_, edit_.container);
        if (placement_ != nullptr && edit_.placement.has_value()) std::swap(*placement_, *edit_.placement);
    }
    mfd::api1::ContainerDefinition& live_;
    mfd::api1::ContainerChildPlacement* placement_;
    mfd::api1::ContainerInspectorEdit& edit_;
    bool committed_ = false;
    bool applied_ = true;
};
}

void EditorApplication::ApplyContainerInspectorEdit(mfd::api1::ContainerInspectorEdit edit,
                                                    mfd::PageDefinition& page,
                                                    mfd::api1::ContainerDefinition& container,
                                                    mfd::api1::ContainerChildPlacement* placement)
{
    const bool firstChange = edit.gesture == 0U || edit.gesture != lastContainerInspectorGesture_;
    ContainerInspectorRollback rollback(container, placement, edit);
    std::string error;
    std::vector<mfd::api1::ContainerLayoutNode> layouts;
    if (!mfd::api1::EvaluateContainersWithWidgets(page.containers, page.widgets, layouts, error))
    {
        RebuildStatus(std::move(error), true);
        return;
    }
    if (firstChange)
    {
        rollback.RestoreOriginal();
        UndoSnapshot before = CaptureCurrentSnapshot();
        rollback.ReapplyDraft();
        PushUndoSnapshot(std::move(before));
    }
    lastContainerInspectorGesture_ = edit.gesture;
    workflowState_.documentDirty = true;
    InvalidateFocusedLevel1StudioLayout();
    InvalidateReticleUsageHighlightCache();
    InvalidateLayerPreviewThumbnails();
    rollback.Commit();
}

void EditorApplication::DrawContainerInspector()
{
    mfd::PageDefinition* page = ActivePage();
    mfd::api1::ContainerDefinition* container = SelectedContainer();
    if (page == nullptr || container == nullptr)
    {
        ImGui::TextDisabled("The selected container no longer exists.");
        return;
    }
    if (!containerEditorHost_.EnsureLoaded(documentState_.loaded.window.sourceFile))
    {
        ImGui::TextWrapped("LEVEL 1 container controls are unavailable.");
        ImGui::TextDisabled("%s", containerEditorHost_.Diagnostic().c_str());
        return;
    }

    DrawInspectorHeading("Container", "Arrange content with the API LEVEL 1 layout system.");
    BeginInspectorField("Identifier");
    ImGui::TextUnformatted(container->id.c_str());
    ImGui::SameLine();
    if (IconButton("##container_rename", EditorIcon::Rename, "Rename this container."))
    {
        OpenContainerRenamePopup(container->id);
    }
    EndInspectorField();

    std::string parentId;
    mfd::api1::ContainerDefinition* parentContainer = nullptr;
    mfd::api1::ContainerChildPlacement* parentPlacement = nullptr;
    for (mfd::api1::ContainerDefinition& candidate : page->containers)
    {
        const auto placement = std::find_if(candidate.children.begin(), candidate.children.end(),
                                            [container](const mfd::api1::ContainerChildPlacement& child)
                                            {
                                                return child.childId == container->id;
                                            });
        if (placement != candidate.children.end())
        {
            parentId = candidate.id;
            parentContainer = &candidate;
            parentPlacement = &*placement;
            break;
        }
    }
    const char* parentPreview = parentId.empty() ? "Root" : parentId.c_str();
    std::optional<std::string> requestedParentId;
    BeginInspectorField("Parent");
    if (ImGui::BeginCombo("##value", parentPreview))
    {
        if (ImGui::Selectable("Root", parentId.empty()) && !parentId.empty())
        {
            requestedParentId = std::string {};
        }
        for (const mfd::api1::ContainerDefinition& candidate : page->containers)
        {
            if (candidate.id == container->id) continue;
            if (ImGui::Selectable(candidate.id.c_str(), candidate.id == parentId))
            {
                requestedParentId = candidate.id;
            }
        }
        ImGui::EndCombo();
    }
    EndInspectorField();
    if (requestedParentId.has_value())
    {
        ReparentContainer(container->id, *requestedParentId);
        return;
    }

    auto edit = containerEditorHost_.DrawInspectorDraft(*container, parentPlacement, parentContainer);
    if (edit.has_value())
    {
        ApplyContainerInspectorEdit(std::move(*edit), *page, *container, parentPlacement);
    }
    ImGui::Separator();
    ImGui::TextDisabled("Child placement is parent-owned; drag tree entries to reparent them.");
}

namespace
{
ImVec4 ToImGuiColor(const mfd::ColorRgba& color)
{
    return ImVec4(
        static_cast<float>(color.r) / 255.0f,
        static_cast<float>(color.g) / 255.0f,
        static_cast<float>(color.b) / 255.0f,
        static_cast<float>(color.a) / 255.0f);
}

std::string NormalizeEditorIdentifier(const std::string_view value)
{
    return mfd::NormalizePageName(value);
}

int FindPageStrobeIndexByName(const mfd::PageDefinition& page, const std::string_view strobeName) noexcept
{
    const std::string normalizedTarget = NormalizeEditorIdentifier(strobeName);
    if (normalizedTarget.empty())
    {
        return -1;
    }

    for (std::size_t index = 0; index < page.strobes.size(); ++index)
    {
        const mfd::PageStrobeDefinition& strobe = page.strobes[index];
        const std::string normalizedName =
            strobe.normalizedName.empty() ? NormalizeEditorIdentifier(strobe.name) : strobe.normalizedName;
        if (normalizedName == normalizedTarget)
        {
            return static_cast<int>(index);
        }
    }

    return -1;
}

class ScopedImGuiId
{
public:
    explicit ScopedImGuiId(const char* id)
    {
        ImGui::PushID(id);
    }

    ~ScopedImGuiId()
    {
        ImGui::PopID();
    }
};

constexpr std::array<mfd::Align, 3> kSupportedTextAlignments {{
    mfd::Align::Left,
    mfd::Align::Center,
    mfd::Align::Right}};

const char* AlignLabel(const mfd::Align align) noexcept
{
    switch (align)
    {
    case mfd::Align::Left:
        return "Left";
    case mfd::Align::Right:
        return "Right";
    case mfd::Align::Center:
    default:
        return "Center";
    }
}

template <typename TGeometry>
void ApplyPrimitiveTextAlignmentChange(mfd::Primitive& primitive,
                                       TGeometry& geometry,
                                       const mfd::Align newAlign,
                                       const float width)
{
    if (geometry.align == newAlign)
    {
        return;
    }

    const float currentOriginX = editor::detail::PrimitiveTextOriginX(width, geometry.align);
    const float newOriginX = editor::detail::PrimitiveTextOriginX(width, newAlign);
    const mfd::Vec2 localDelta {newOriginX - currentOriginX, 0.0f};

    geometry.align = newAlign;
    primitive.transform.position =
        primitive.transform.position +
        mfd::Rotate(mfd::Scale(localDelta, primitive.transform.scale), primitive.transform.rotationDegrees);
}

/**
 * @brief Returns the local-space visual center of one reticle template or instance.
 */
mfd::Vec2 ReticleVisualCenterLocal(const mfd::ReticleGroup& reticle)
{
    bool hasBounds = false;
    mfd::Vec2 minPoint {};
    mfd::Vec2 maxPoint {};

    for (const auto& primitive : reticle.primitives)
    {
        editor::detail::ForEachPrimitiveBoundsLocalPoint(
            primitive,
            [&hasBounds, &minPoint, &maxPoint, &primitive](const mfd::Vec2 localPoint)
            {
                const mfd::Vec2 transformedPoint = mfd::ApplyTransform(localPoint, primitive.transform);
                if (!hasBounds)
                {
                    minPoint = transformedPoint;
                    maxPoint = transformedPoint;
                    hasBounds = true;
                    return;
                }

                minPoint.x = std::min(minPoint.x, transformedPoint.x);
                minPoint.y = std::min(minPoint.y, transformedPoint.y);
                maxPoint.x = std::max(maxPoint.x, transformedPoint.x);
                maxPoint.y = std::max(maxPoint.y, transformedPoint.y);
            });
    }

    if (!hasBounds)
    {
        return {};
    }

    return {
        (minPoint.x + maxPoint.x) * 0.5f,
        (minPoint.y + maxPoint.y) * 0.5f};
}

/**
 * @brief Rebuilds one transform while keeping the same local anchor at the same world position.
 */
mfd::Transform2D BuildTransformKeepingLocalPointWorldPosition(const mfd::Transform2D& startTransform,
                                                              const mfd::Vec2 localPoint,
                                                              const float rotationDegrees,
                                                              const mfd::Vec2 scale)
{
    const mfd::Vec2 worldPoint = mfd::ApplyTransform(localPoint, startTransform);
    const mfd::Vec2 offset = mfd::Rotate(mfd::Scale(localPoint, scale), rotationDegrees);

    return mfd::Transform2D {
        worldPoint - offset,
        rotationDegrees,
        scale};
}

struct TutorialDynamicTemplateInfo
{
    std::string_view templateId;
    std::string_view preferredLayerId;
    std::string_view targetId;
    const char* label;
    const char* reason;
};

std::string DescribeRequestedTimeFormat(const std::string_view format)
{
    return format.empty() ? std::string {"<empty>"} : std::string(format);
}

std::string InvalidTimeFormatMessage(const std::string_view format)
{
    return "Rejected invalid time format '" + DescribeRequestedTimeFormat(format) +
           "'. Use complete strftime directives such as %H:%M:%S.";
}
}

void EditorApplication::EditTextDecoration(mfd::ReticleGroup& source, const mfd::TextDecoration& decoration)
{
    // The two per-line tooltips quote the renderer's limit: a limit the author can hit is stated where
    // the feature is offered, and this assertion fails the build if the limit changes without them.
    static_assert(mfd::detail::kMaxDecoratedTextLines == 16U, "update the Underline and Strikethrough tooltips");
    mfd::TextDecoration requested = decoration;
    ImGui::TextDisabled("Decorations");
    ImGui::Checkbox("Box", &requested.boxed);
    ShowItemTooltip("Draw a rectangle around the whole text block, however many lines it has, "
                    "with the stroke color and thickness.");
    ImGui::SameLine();
    ImGui::Checkbox("Cross", &requested.crossed);
    ShowItemTooltip("Draw both diagonals of the rectangle surrounding the whole text block.");
    ImGui::Checkbox("Underline", &requested.underlined);
    ShowItemTooltip("Draw a line under each text line. Only the first 16 lines of a multi-line text are underlined.");
    ImGui::SameLine();
    ImGui::Checkbox("Strikethrough", &requested.struckThrough);
    ShowItemTooltip("Draw a line through the middle of each text line. Only the first 16 lines of a multi-line "
                    "text are struck through.");
    if (requested != decoration)
    {
        PushUndoSnapshot();
        editor::app::ApplyTemplateTextDecoration(
            documentState_.loaded.document, source,
            static_cast<std::size_t>(documentState_.selection.primitiveIndex), requested);
    }
}

void EditorApplication::EditGlyphStroke(mfd::ReticleGroup& source, const mfd::Primitive& primitive, bool enabled)
{
    const auto index = static_cast<std::size_t>(documentState_.selection.primitiveIndex);
    if (ImGui::Checkbox("Use stroke thickness", &enabled))
    {
        PushUndoSnapshot();
        editor::app::ApplyTemplateGlyphStroke(documentState_.loaded.document, source, index, enabled,
                                              primitive.style.thickness);
    }
    ShowItemTooltip("Draw this font along its centerlines with a width independent of Font size.");
    if (enabled)
    {
        EditTextStrokeThickness(source, primitive, true);
    }
}

void EditorApplication::EditTextStrokeThickness(mfd::ReticleGroup& source, const mfd::Primitive& primitive,
                                                const bool glyphStrokeEnabled)
{
    if (source.overrides.thickness)
    {
        ImGui::TextDisabled("Thickness %.4f (reticle default)", static_cast<double>(*source.overrides.thickness));
        ShowItemTooltip("Edit Default thickness on the template reticle to change this inherited width.");
        return;
    }

    float width = primitive.style.thickness;
    const auto index = static_cast<std::size_t>(documentState_.selection.primitiveIndex);
    const ImGuiID gesture = ImGui::GetID("GlyphThicknessUndo");
    ImGuiStorage* storage = ImGui::GetStateStorage();
    const bool changed = ImGui::DragFloat("Thickness", &width, 0.0001f, 0.0001f, 0.25f, "%.4f",
                                          ImGuiSliderFlags_AlwaysClamp);
    if (ImGui::IsItemActivated()) storage->SetBool(gesture, false);
    if (changed && std::isfinite(width) && width != primitive.style.thickness)
    {
        if (!storage->GetBool(gesture))
        {
            PushUndoSnapshot();
            storage->SetBool(gesture, true);
        }
        editor::app::ApplyTemplateGlyphStroke(documentState_.loaded.document, source, index, glyphStrokeEnabled, width);
    }
    ShowItemTooltip("Width of the glyph strokes and text decorations, in logical page units. Ctrl+click to enter a precise value.");
}

bool EditorApplication::FinishInspectorStringEdit()
{
    if (!inspectorStringEdit_) return true;
    auto edit = std::move(*inspectorStringEdit_);
    inspectorStringEdit_.reset();
    const auto& selected = documentState_.selection;
    if (selected.kind != edit.owner.kind || selected.pageIndex != edit.owner.pageIndex ||
        selected.pageReticleIndex != edit.owner.pageReticleIndex ||
        selected.libraryReticleId != edit.owner.libraryReticleId || selected.primitiveIndex != edit.owner.primitiveIndex)
        return true;

    if (edit.field == InspectorStringField::PrimitiveId)
    {
        const auto* source = SelectedLibraryReticle();
        const auto* primitive = SelectedLibraryPrimitive();
        if (!source || !primitive || primitive->id != edit.original) return true;
        if (!CommitLibraryPrimitiveId(*source, edit.requested))
        {
            rejectedPrimitiveId_ = RejectedPrimitiveId {edit.item, edit.original, edit.requested};
            return false;
        }
        rejectedPrimitiveId_.reset();
        return true;
    }
    if (edit.field == InspectorStringField::StrobeName)
    {
        auto* page = ActivePage();
        const auto index = static_cast<std::size_t>(edit.primitiveIndex);
        if (!page || index >= page->strobes.size() || page->strobes[index].name != edit.original) return true;
        return CommitStrobeName(*page, page->strobes[index], edit.requested);
    }
    std::string* target = nullptr;
    bool timeFormat = false;
    if (selected.kind == SelectionKind::Window)
    {
        target = &documentState_.loaded.window.title;
    }
    else if (selected.kind == SelectionKind::Page && ActivePage())
    {
        target = &ActivePage()->title;
    }
    else
    {
        auto* primitive = SelectedLibraryPrimitive();
        if (selected.kind == SelectionKind::PageReticle || selected.kind == SelectionKind::PageStrobe)
        {
            const auto index = static_cast<std::size_t>(edit.primitiveIndex);
            auto* reticle = selected.kind == SelectionKind::PageReticle ? SelectedPageReticle() : SelectedPageStrobeReticle();
            primitive = reticle && index < reticle->primitives.size() ? &reticle->primitives[index] : nullptr;
        }
        auto* time = primitive ? std::get_if<mfd::TimeGeometry>(&primitive->geometry) : nullptr;
        auto* text = primitive ? std::get_if<mfd::TextGeometry>(&primitive->geometry) : nullptr;
        timeFormat = time != nullptr;
        if (time) target = &time->format;
        else if (text) target = &text->text;
        else return true;
    }
    if (!mfd::runtime_validation::IsValidTextPayload(edit.requested))
    {
        RebuildStatus("Text exceeds the runtime UTF-8 byte limit.", true);
        return true;
    }
    const auto decision = editor::app::CheckInspectorStringEdit(*target, edit.original, edit.requested,
                                                                timeFormat);
    if (decision == editor::app::StringEditDecision::RejectFormat)
        RebuildStatus(InvalidTimeFormatMessage(edit.requested), true);
    if (decision != editor::app::StringEditDecision::Commit) return true;
    PushUndoSnapshot();
    *target = std::move(edit.requested);
    return true;
}

void EditorApplication::FinishInspectorStringOnBlur()
{
    if (!inspectorStringEdit_) return;
    const auto& edit = *inspectorStringEdit_;
    const bool outside = !ImGui::IsMouseHoveringRect(edit.fieldMin, edit.fieldMax, false);
    if (ImGui::GetIO().AppFocusLost ||
        (outside && (ImGui::IsMouseClicked(ImGuiMouseButton_Left) || ImGui::IsMouseClicked(ImGuiMouseButton_Right))))
        FinishInspectorStringEdit();
}

void EditorApplication::EditInspectorString(const char* label, std::string& value, const int primitiveIndex,
                                          const InspectorStringField field)
{
    std::string buffer = value;
    ImGui::PushID(&value);
    const bool entered = ImGui::InputText(label, &buffer, ImGuiInputTextFlags_EnterReturnsTrue);
    const bool finished = entered || ImGui::IsItemDeactivatedAfterEdit();
    if (ImGui::IsItemDeactivated() && ImGui::IsKeyPressed(ImGuiKey_Escape, false))
    {
        inspectorStringEdit_.reset();
    }
    else if (ImGui::IsItemEdited() || finished || (inspectorStringEdit_ && ImGui::IsItemActive()))
    {
        if (value != buffer)
        {
            inspectorStringEdit_ = InspectorStringEdit {documentState_.selection, primitiveIndex, value, buffer,
                                                        ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), field};
        }
        else
        {
            inspectorStringEdit_.reset();
        }
        if (finished) FinishInspectorStringEdit();
    }
    ImGui::PopID();
}

void EditorApplication::EditTimeFormatField(const std::string& label, const char* tooltip,
                                           mfd::TimeGeometry& geometry, const int index)
{
    EditInspectorString(label.c_str(), geometry.format, index);
    ShowItemTooltip(tooltip);
}

void EditorApplication::DrawWindowInspector()
{
    if (!HasOpenWindow())
    {
        ImGui::TextDisabled("No window selected.");
        return;
    }

    DrawInspectorHeading("Window", "Tune the root asset, transports and runtime feedback cadence.");
    ImGui::TextDisabled("Source file: %s", documentState_.loaded.window.sourceFile.string().c_str());
    ImGui::TextDisabled("Loaded pages: %d", static_cast<int>(documentState_.loaded.document.pages.size()));

    std::array<char, kPathTextCapacity> fontFile {};
    std::array<char, kPathTextCapacity> reticleLibraryFolder {};
    CopyTextBuffer(fontFile, documentState_.loaded.window.fontFile.string());
    CopyTextBuffer(reticleLibraryFolder, documentState_.loaded.window.reticleLibraryFolder.string());

    BeginInspectorField("Window title");
    EditInspectorString("##value", documentState_.loaded.window.title, -1);
    EndInspectorField();
    ShowItemTooltip("Human-readable title stored in the root window JSON.");

    const bool level1Selected = documentState_.loaded.window.apiLevel == mfd::ApiLevel::Level1;
    const char* apiLevelPreview = level1Selected ? u8"1 \u2014 Containers + Widgets" : u8"0 \u2014 Legacy";
    bool requestDowngradeConfirmation = false;
    BeginInspectorField("API LEVEL");
    if (ImGui::BeginCombo("##value", apiLevelPreview))
    {
        if (ImGui::Selectable(u8"0 \u2014 Legacy", !level1Selected) &&
            documentState_.loaded.window.apiLevel != mfd::ApiLevel::Legacy)
        {
            const bool hasContainers = std::any_of(
                documentState_.loaded.document.pages.begin(), documentState_.loaded.document.pages.end(),
                [](const mfd::PageDefinition& page) { return !page.containers.empty() || !page.widgets.empty(); });
            if (hasContainers)
                requestDowngradeConfirmation = true;
            else
            {
                PushUndoSnapshot();
                documentState_.loaded.window.apiLevel = mfd::ApiLevel::Legacy;
                containerEditorHost_.Unload();
            }
        }
        if (ImGui::Selectable(u8"1 \u2014 Containers + Widgets", level1Selected) && !level1Selected)
        {
            if (containerEditorHost_.EnsureLoaded(documentState_.loaded.window.sourceFile))
            {
                PushUndoSnapshot();
                documentState_.loaded.window.apiLevel = mfd::ApiLevel::Level1;
                RebuildStatus("Window upgraded transactionally to API LEVEL 1 (Containers).", false);
            }
            else
            {
                RebuildStatus(containerEditorHost_.Diagnostic(), true);
            }
        }
        ImGui::EndCombo();
    }
    EndInspectorField();
    ShowItemTooltip("The Window level is a capability ceiling. LEVEL 1 requires compatible runtime and editor extensions.");
    if (requestDowngradeConfirmation)
    {
        ImGui::OpenPopup("Downgrade to API LEVEL 0##confirm");
    }
    if (ImGui::BeginPopupModal("Downgrade to API LEVEL 0##confirm", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    {
        ImGui::TextUnformatted("This Window contains API LEVEL 1 containers and/or widgets.");
        ImGui::TextWrapped("Downgrading removes all containers, widget instances, ownership edges and their page visuals. Shared definition files are retained. "
                           "The operation is recorded as one undo step.");
        for (const auto& page : documentState_.loaded.document.pages)
        {
            std::size_t edges = 0;
            for (const auto& container : page.containers) edges += container.children.size();
            if (!page.containers.empty() || !page.widgets.empty())
                ImGui::BulletText("%s: %zu containers, %zu widget instances, %zu child edges",
                    page.name.c_str(), page.containers.size(), page.widgets.size(), edges);
        }
        ImGui::Spacing();
        if (ImGui::Button("Cancel"))
        {
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Delete instances and downgrade"))
        {
            DowngradeWindowToLegacyRemovingContainers();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    int windowSize[2] {documentState_.loaded.window.width, documentState_.loaded.window.height};
    BeginInspectorField("Size (px)");
    const bool sizeChanged = ImGui::InputInt2("##value", windowSize);
    EndInspectorField();
    ShowItemTooltip("Initial native window size in pixels.");
    if (ImGui::IsItemActivated())
    {
        PushUndoSnapshot();
    }
    if (sizeChanged)
    {
        documentState_.loaded.window.width =
            std::clamp(windowSize[0], 1, mfd::runtime_validation::kMaxWindowExtent);
        documentState_.loaded.window.height =
            std::clamp(windowSize[1], 1, mfd::runtime_validation::kMaxWindowExtent);
    }

    int windowPosition[2] {documentState_.loaded.window.positionX, documentState_.loaded.window.positionY};
    BeginInspectorField("Position (px)");
    const bool positionChanged = ImGui::InputInt2("##value", windowPosition);
    EndInspectorField();
    ShowItemTooltip("Initial native window position in pixels.");
    if (ImGui::IsItemActivated())
    {
        PushUndoSnapshot();
    }
    if (positionChanged)
    {
        documentState_.loaded.window.positionX = windowPosition[0];
        documentState_.loaded.window.positionY = windowPosition[1];
    }

    int targetFps = documentState_.loaded.window.targetFps;
    BeginInspectorField("Target FPS");
    const bool targetFpsChanged = ImGui::InputInt("##value", &targetFps);
    EndInspectorField();
    ShowItemTooltip("Requested runtime cadence for the host window loop.");
    if (ImGui::IsItemActivated())
    {
        PushUndoSnapshot();
    }
    if (targetFpsChanged)
    {
        documentState_.loaded.window.targetFps = std::max(1, targetFps);
    }

    BeginInspectorField("Font file");
    ImGui::SetNextItemWidth(-ImGui::GetFrameHeight() - ImGui::GetStyle().ItemInnerSpacing.x);
    const bool fontChanged = ImGui::InputText("##value", fontFile.data(), fontFile.size());
    ShowItemTooltip("Optional font file resolved from the window JSON.");
    if (ImGui::IsItemActivated())
    {
        PushUndoSnapshot();
    }
    if (fontChanged)
    {
        documentState_.loaded.window.fontFile = std::filesystem::path(fontFile.data()).lexically_normal();
        ApplyPreviewFontFile(documentState_.loaded.window.fontFile);
    }
    ImGui::SameLine();
    if (IconButton("##browse_font_file", EditorIcon::Search, "Pick the window font through the native file explorer."))
    {
        BrowseWindowFontFile();
    }
    EndInspectorField();

    BeginInspectorField("Reticle folder");
    ImGui::SetNextItemWidth(-ImGui::GetFrameHeight() - ImGui::GetStyle().ItemInnerSpacing.x);
    const bool reticleFolderChanged =
        ImGui::InputText("##value", reticleLibraryFolder.data(), reticleLibraryFolder.size());
    ShowItemTooltip("Folder containing the reusable reticle JSON templates referenced by this window.");
    if (ImGui::IsItemActivated())
    {
        PushUndoSnapshot();
    }
    if (reticleFolderChanged)
    {
        documentState_.loaded.window.reticleLibraryFolder = std::filesystem::path(reticleLibraryFolder.data()).lexically_normal();
    }
    ImGui::SameLine();
    if (IconButton("##browse_reticle_folder", EditorIcon::Search, "Pick the reticle library folder through the native folder picker."))
    {
        BrowseWindowReticleLibraryFolder();
    }
    EndInspectorField();

    ImGui::Spacing();
    const bool sectionForceOpen = tutorial_->IsCoachVisible();

    if (BeginInspectorSection("section_window_commands_udp", "Commands UDP", true, sectionForceOpen))
    {
    bool hasCommandUdp = documentState_.loaded.window.commandTransports.udp.has_value();
    if (ImGui::Checkbox("Expose command UDP", &hasCommandUdp))
    {
        PushUndoSnapshot();
        if (hasCommandUdp)
        {
            documentState_.loaded.window.commandTransports.udp = documentState_.loaded.window.commandTransports.udp.value_or(mfd::WindowUdpCommandTransport {});
        }
        else
        {
            documentState_.loaded.window.commandTransports.udp.reset();
        }
    }
    ShowItemTooltip("Persist one optional UDP command endpoint in the root window JSON.");

    if (documentState_.loaded.window.commandTransports.udp.has_value())
    {
        auto& commandUdp = *documentState_.loaded.window.commandTransports.udp;
        bool enabled = commandUdp.enabled;
        if (ImGui::Checkbox("Enable command UDP", &enabled))
        {
            PushUndoSnapshot();
            commandUdp.enabled = enabled;
        }
        ShowItemTooltip("Enable or disable the runtime command UDP endpoint.");

        std::array<char, 64> commandAddress {};
        CopyTextBuffer(commandAddress, commandUdp.address);
        const bool commandAddressChanged =
            ImGui::InputText("Command address", commandAddress.data(), commandAddress.size());
        ShowItemTooltip("Numeric IPv4 bind address for incoming command packets.");
        if (ImGui::IsItemActivated())
        {
            PushUndoSnapshot();
        }
        if (commandAddressChanged)
        {
            commandUdp.address = commandAddress.data();
        }

        int commandPort = static_cast<int>(commandUdp.port);
        const bool commandPortChanged = ImGui::InputInt("Command port", &commandPort);
        ShowItemTooltip("UDP port used by the command listener.");
        if (ImGui::IsItemActivated())
        {
            PushUndoSnapshot();
        }
        if (commandPortChanged)
        {
            commandUdp.port = static_cast<std::uint16_t>(
                std::clamp(commandPort, 0, static_cast<int>(std::numeric_limits<std::uint16_t>::max())));
        }

        int commandMaxPacketSize = commandUdp.maxPacketSize;
        const bool commandMaxPacketChanged = ImGui::InputInt("Command max packet", &commandMaxPacketSize);
        ShowItemTooltip("Maximum protobuf UDP payload accepted by the command endpoint.");
        if (ImGui::IsItemActivated())
        {
            PushUndoSnapshot();
        }
        if (commandMaxPacketChanged)
        {
            commandUdp.maxPacketSize = static_cast<std::size_t>(std::clamp(
                commandMaxPacketSize,
                static_cast<int>(mfd::kUdpMinPayloadBytes),
                static_cast<int>(mfd::kUdpMaxPayloadBytes)));
        }
    }

    }

    ImGui::Spacing();
    if (BeginInspectorSection("section_window_feedback_udp", "Feedback UDP", true, sectionForceOpen))
    {
    bool hasFeedbackUdp = documentState_.loaded.window.feedbackTransports.udp.has_value();
    if (ImGui::Checkbox("Expose feedback UDP", &hasFeedbackUdp))
    {
        PushUndoSnapshot();
        if (hasFeedbackUdp)
        {
            documentState_.loaded.window.feedbackTransports.udp = documentState_.loaded.window.feedbackTransports.udp.value_or(mfd::WindowUdpFeedbackTransport {});
        }
        else
        {
            documentState_.loaded.window.feedbackTransports.udp.reset();
        }
    }
    ShowItemTooltip("Persist one optional UDP runtime-feedback endpoint in the root window JSON.");

    if (documentState_.loaded.window.feedbackTransports.udp.has_value())
    {
        auto& feedbackUdp = *documentState_.loaded.window.feedbackTransports.udp;
        bool enabled = feedbackUdp.enabled;
        if (ImGui::Checkbox("Enable feedback UDP", &enabled))
        {
            PushUndoSnapshot();
            feedbackUdp.enabled = enabled;
        }
        ShowItemTooltip("Enable or disable the runtime feedback UDP endpoint.");

        std::array<char, 64> feedbackAddress {};
        CopyTextBuffer(feedbackAddress, feedbackUdp.address);
        const bool feedbackAddressChanged =
            ImGui::InputText("Feedback address", feedbackAddress.data(), feedbackAddress.size());
        ShowItemTooltip("Numeric IPv4 destination used by the runtime feedback stream.");
        if (ImGui::IsItemActivated())
        {
            PushUndoSnapshot();
        }
        if (feedbackAddressChanged)
        {
            feedbackUdp.address = feedbackAddress.data();
        }

        int feedbackPort = static_cast<int>(feedbackUdp.port);
        const bool feedbackPortChanged = ImGui::InputInt("Feedback port", &feedbackPort);
        ShowItemTooltip("UDP port used by the runtime feedback stream.");
        if (ImGui::IsItemActivated())
        {
            PushUndoSnapshot();
        }
        if (feedbackPortChanged)
        {
            feedbackUdp.port = static_cast<std::uint16_t>(
                std::clamp(feedbackPort, 0, static_cast<int>(std::numeric_limits<std::uint16_t>::max())));
        }

        int feedbackMaxPacketSize = feedbackUdp.maxPacketSize;
        const bool feedbackMaxPacketChanged = ImGui::InputInt("Feedback max packet", &feedbackMaxPacketSize);
        ShowItemTooltip("Maximum protobuf UDP payload emitted by the feedback endpoint.");
        if (ImGui::IsItemActivated())
        {
            PushUndoSnapshot();
        }
        if (feedbackMaxPacketChanged)
        {
            feedbackUdp.maxPacketSize = static_cast<std::size_t>(std::clamp(
                feedbackMaxPacketSize,
                static_cast<int>(mfd::kUdpMinPayloadBytes),
                static_cast<int>(mfd::kUdpMaxPayloadBytes)));
        }

        const bool fastIntervalChanged =
            DragInspectorFloat("Fast interval", documentState_.loaded.window.feedbackFastIntervalSeconds, 0.001f, 0.001f, 10.0f, "%.3f s");
        ShowItemTooltip("Minimum cadence used when the active-page feedback state changes.");
        if (fastIntervalChanged)
        {
            documentState_.loaded.window.feedbackFastIntervalSeconds =
                ClampFeedbackFastIntervalSeconds(documentState_.loaded.window.feedbackFastIntervalSeconds);
            documentState_.loaded.window.feedbackHeartbeatIntervalSeconds =
                ClampFeedbackHeartbeatIntervalSeconds(
                    documentState_.loaded.window.feedbackHeartbeatIntervalSeconds,
                    documentState_.loaded.window.feedbackFastIntervalSeconds);
        }

        const bool heartbeatIntervalChanged =
            DragInspectorFloat("Heartbeat interval", documentState_.loaded.window.feedbackHeartbeatIntervalSeconds,
                             0.001f,
                             documentState_.loaded.window.feedbackFastIntervalSeconds,
                             10.0f,
                             "%.3f s");
        ShowItemTooltip("Minimum cadence used for unchanged active-page heartbeat snapshots.");
        if (heartbeatIntervalChanged)
        {
            documentState_.loaded.window.feedbackFastIntervalSeconds =
                ClampFeedbackFastIntervalSeconds(documentState_.loaded.window.feedbackFastIntervalSeconds);
            documentState_.loaded.window.feedbackHeartbeatIntervalSeconds =
                ClampFeedbackHeartbeatIntervalSeconds(
                    documentState_.loaded.window.feedbackHeartbeatIntervalSeconds,
                    documentState_.loaded.window.feedbackFastIntervalSeconds);
        }

        ImGui::TextDisabled("Fast: %.0f ms", documentState_.loaded.window.feedbackFastIntervalSeconds * 1000.0f);
        ImGui::TextDisabled("Heartbeat: %.0f ms", documentState_.loaded.window.feedbackHeartbeatIntervalSeconds * 1000.0f);
    }
    }
}


void EditorApplication::DrawPageInspector()
{
    mfd::PageDefinition* page = ActivePage();
    if (page == nullptr)
    {
        if (HasOpenWindow() && documentState_.loaded.document.pages.empty())
        {
            ImGui::TextDisabled("No page yet.");
            ImGui::TextWrapped("This window is open, but it does not contain any page yet.");
            if (AccentButton("Create first page##inspector"))
            {
                OpenNewPagePopup();
            }
            ShowItemTooltip("Open the page-creation workflow for this window.");
        }
        else
        {
            ImGui::TextDisabled("No page selected.");
        }
        return;
    }

    DrawInspectorHeading("Page", "Edit the page and work directly in the preview.");

    const bool sectionForceOpen = tutorial_->IsCoachVisible();

    // Page-asset actions share one inline icon bar so the same rename/remove/delete/paste
    // language appears here, on the page tree row, and in the top menu.
    const int activePageIndex = documentState_.selection.pageIndex;
    const bool canPasteReticles = !clipboardState_.pageReticleClipboard.empty();

    if (IconButton("##page_rename", EditorIcon::Rename, "Rename this page globally across the asset tree."))
    {
        OpenPageRenamePopup(activePageIndex);
        return;
    }
    ImGui::SameLine();
    if (IconButton("##page_remove", EditorIcon::RemoveFromWindow, "Remove this page from the window without deleting its asset."))
    {
        OpenPageManagementPopup(PageManagementAction::RemoveFromWindow, activePageIndex);
        return;
    }
    ImGui::SameLine();
    if (IconButton("##page_delete", EditorIcon::Delete, "Delete this page asset from disk."))
    {
        OpenPageManagementPopup(PageManagementAction::DeleteAsset, activePageIndex);
        return;
    }
    ImGui::SameLine();
    if (IconButton("##page_paste", EditorIcon::Paste, "Paste copied page reticles onto this page (Ctrl+V).", canPasteReticles))
    {
        PasteCopiedPageReticles();
        return;
    }
    InspectorHelpMarker(
        "Pencil renames the page globally, eject removes it from the window, trash deletes the asset, clipboard pastes copied reticles (Ctrl+V).");

    const std::filesystem::path pageFile =
        activePageIndex >= 0 && activePageIndex < static_cast<int>(documentState_.files.pageFiles.size())
            ? documentState_.files.pageFiles[static_cast<std::size_t>(activePageIndex)]
            : std::filesystem::path {};
    editor::app::PageNameDraftState& pageNameDraft = workflowState_.pageNameDraft;
    if (pageNameDraft.pageIndex != activePageIndex ||
        pageNameDraft.pageFile != pageFile ||
        pageNameDraft.originalName != page->name)
    {
        pageNameDraft.pageIndex = activePageIndex;
        pageNameDraft.pageFile = pageFile;
        pageNameDraft.originalName = page->name;
        CopyTextBuffer(pageNameDraft.newName, page->name);
    }

    ImVec4 background = ToImGuiColor(page->backgroundColor);

    if (BeginInspectorSection("section_page_settings", "Page settings", true, sectionForceOpen))
    {
        BeginInspectorField("Name");
        const bool renameFromEnter =
            ImGui::InputText("##value",
                             pageNameDraft.newName.data(),
                             pageNameDraft.newName.size(),
                             ImGuiInputTextFlags_EnterReturnsTrue);
        EndInspectorField();
        ShowItemTooltip("Page identifier used by JSON and the generated client API. Press Enter to review a global rename.");
        const bool pageNameChanged = !mfd::PageNamesEqual(pageNameDraft.newName.data(), page->name);
        ImGui::BeginDisabled(!pageNameChanged);
        const bool renameFromButton = ImGui::SmallButton("Review rename...##page_name_review");
        ImGui::EndDisabled();
        ShowItemTooltip("Review affected assets and confirm a safe global page rename.");
        if ((renameFromEnter || renameFromButton) && pageNameChanged)
        {
            OpenPageRenamePopup(activePageIndex);
            return;
        }

        BeginInspectorField("Title");
        EditInspectorString("##value", page->title, -1);
        EndInspectorField();
        ShowItemTooltip("Human-readable title shown in the editor and optionally in the runtime page chrome.");
        if (ImGui::Button("Select title chrome"))
        {
            SelectPageTitle(documentState_.selection.pageIndex);
            if (page->name == "Page1" && tutorial_->MatchesTarget("page_select_title_chrome"))
            {
                tutorial_->CompleteStep();
            }
            return;
        }
        ShowItemTooltip("Edit the page title position, scale, visibility and decoration in its dedicated inspector.");
        tutorial_->DrawHalo(
            "page_select_title_chrome",
            "Select the Page1 title chrome",
            "Open the dedicated title inspector. It exposes move, scale, visibility, color, line style, and decoration controls for the generated page title.");

        BeginInspectorField("Background");
        const auto backgroundInteraction = editor::ui::DrawColorPicker("##value", &background.x);
        EndInspectorField();
        const bool bgChanged = backgroundInteraction.changed;
        ShowItemTooltip("Preview and runtime background color for this page.");
        if (bgChanged)
        {
            ApplyAuthoredColor(page->backgroundColor, background, backgroundInteraction.beganEdit);
        }

        BeginInspectorField("View center");
        const bool centerChanged =
            DragInspectorPair("##value", page->view.center.x, page->view.center.y, 0.01f, -1.0f, 1.0f, "%.3f");
        EndInspectorField();
        ShowItemTooltip(
            "Authored page camera center stored in the JSON.\n"
            "This is different from the temporary mouse-wheel zoom and pan used only by the editor preview.");
        if (centerChanged)
        {
            page->view.center.x = std::clamp(page->view.center.x, -1.0f, 1.0f);
            page->view.center.y = std::clamp(page->view.center.y, -1.0f, 1.0f);
            layoutState_.pagePreviewView = page->view;
            layoutState_.pagePreviewView.zoom = mfd::SanitizeZoom(layoutState_.pagePreviewView.zoom);
        }

        BeginInspectorField("Zoom");
        const bool zoomChanged = DragInspectorFloat("##value", page->view.zoom, 0.02f, 0.1f, 20.0f, "%.3f");
        EndInspectorField();
        ShowItemTooltip(
            "Authored default page zoom stored in the JSON.\n"
            "Mouse-wheel zoom in the preview does not change this value.");
        if (zoomChanged)
        {
            page->view.zoom = mfd::SanitizeZoom(page->view.zoom);
            layoutState_.pagePreviewView = page->view;
        }

        bool defaultPage = page->defaultPage;
        BeginInspectorField("Default page");
        const bool defaultPageChanged = ImGui::Checkbox("##value", &defaultPage);
        EndInspectorField();
        if (defaultPageChanged)
        {
            PushUndoSnapshot();
            if (defaultPage)
            {
                for (auto& candidate : documentState_.loaded.document.pages)
                {
                    candidate.defaultPage = false;
                }
            }

            page->defaultPage = defaultPage;
        }
        ShowItemTooltip("Mark this page as the default page opened by the runtime for this window.");

        DisabledTextWrapped("If no page is marked default, the runtime opens the first page in the window JSON.");
    }

    if (BeginInspectorSection("section_page_blink", "Blink types", false, sectionForceOpen))
    {
        DrawPageBlinkInspector(*page);
    }
    if (BeginInspectorSection("section_page_layers", "Editor layers", false, sectionForceOpen || layoutState_.focusPageLayers))
    {
        if (layoutState_.focusPageLayers)
        {
            ImGui::SetScrollHereY(0.15f);
            layoutState_.focusPageLayers = false;
        }
        DrawPageLayerInspector(*page);
    }
    if (BeginInspectorSection("section_page_dynamic", "Dynamic reticles", false, sectionForceOpen))
    {
        DrawPageDynamicTemplateInspector(*page);
    }
    if (BeginInspectorSection("section_page_strobe", "Strobe", false, sectionForceOpen))
    {
        DrawPageStrobeInspector(*page);
    }

    ImGui::Spacing();
    ImGui::TextDisabled("Static reticles: %d", static_cast<int>(page->staticReticles.size()));
    const int editorVisibleReticleCount = static_cast<int>(std::count_if(
        page->staticReticles.begin(),
        page->staticReticles.end(),
        [page](const mfd::ReticleGroup& reticle)
        {
            return IsReticleVisibleInEditor(*page, reticle);
        }));
    ImGui::TextDisabled("Visible in editor: %d", editorVisibleReticleCount);
}

void EditorApplication::DrawPageDynamicTemplateInspector(mfd::PageDefinition& page)
{
    constexpr std::array<TutorialDynamicTemplateInfo, 1> kTutorialDynamicTemplates {{
        {"mfd_tutorial_radar_track",
         "RadarTrackLayer",
         "page_dynamic_template_mfd_tutorial_radar_track",
         "Add mfd_tutorial_radar_track",
         "Bind the tutorial radar-track template to RadarTrackLayer on Page1 without touching the existing steering cue."},
    }};

    BootstrapEditorLayersForPage(page);

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::TextColored(ImVec4(0.72f, 0.86f, 0.95f, 1.0f), "Dynamic reticles");
    DisabledTextWrapped("Choose one reticle template, choose one page layer, then click Add.");
    DisabledTextWrapped("These entries are runtime-only bindings. They do not create authored static reticles on the page canvas.");

    std::vector<std::string> templateIds;
    templateIds.reserve(documentState_.loaded.document.reticleLibrary.size());
    for (const auto& entry : documentState_.loaded.document.reticleLibrary)
    {
        templateIds.push_back(entry.first);
    }
    std::sort(templateIds.begin(), templateIds.end());
    templateIds.erase(std::unique(templateIds.begin(), templateIds.end()), templateIds.end());

    auto& draft = documentState_.pageDrafts.bindings[page.normalizedName];
    if ((draft.layerId.empty() || mfd::FindPageLayerDefinition(page, draft.layerId) == nullptr) && !page.layers.empty())
    {
        draft.layerId = page.layers.front().id;
    }

    const TutorialDynamicTemplateInfo* activeTutorialTemplate = nullptr;
    for (const TutorialDynamicTemplateInfo& tutorialTemplate : kTutorialDynamicTemplates)
    {
        if (tutorial_->MatchesTarget(tutorialTemplate.targetId))
        {
            activeTutorialTemplate = &tutorialTemplate;
            break;
        }
    }

    std::vector<std::string> availableTemplateIds;
    availableTemplateIds.reserve(templateIds.size());
    for (const std::string& templateId : templateIds)
    {
        if (!PageHasDynamicTemplateBinding(page, templateId))
        {
            availableTemplateIds.push_back(templateId);
        }
    }

    if (activeTutorialTemplate != nullptr &&
        std::any_of(availableTemplateIds.begin(),
                    availableTemplateIds.end(),
                    [activeTutorialTemplate](const std::string& candidate)
                    {
                        return mfd::PageNamesEqual(candidate, activeTutorialTemplate->templateId);
                    }))
    {
        draft.templateId = std::string(activeTutorialTemplate->templateId);
    }
    else if (!availableTemplateIds.empty() &&
             !std::any_of(availableTemplateIds.begin(),
                          availableTemplateIds.end(),
                          [&draft](const std::string& candidate)
                          {
                              return candidate == draft.templateId;
                          }))
    {
        draft.templateId = availableTemplateIds.front();
    }
    else if (availableTemplateIds.empty())
    {
        draft.templateId.clear();
    }

    if (activeTutorialTemplate != nullptr &&
        mfd::FindPageLayerDefinition(page, activeTutorialTemplate->preferredLayerId) != nullptr)
    {
        draft.layerId = std::string(activeTutorialTemplate->preferredLayerId);
    }

    ImGui::TextDisabled("Configured on this page: %d", static_cast<int>(page.dynamicReticleBindings.size()));
    DisabledTextWrapped("Each reticle template can appear at most once in this dynamic list.");

    if (templateIds.empty())
    {
        DisabledTextWrapped("No library reticle is available yet. Create one first.");
        return;
    }

    if (page.layers.empty())
    {
        DisabledTextWrapped("No page layer is available yet. Add one in Page layers first.");
        return;
    }

    const bool canAddBinding = !draft.templateId.empty() && !draft.layerId.empty() &&
                               mfd::FindPageLayerDefinition(page, draft.layerId) != nullptr;

    if (ImGui::BeginCombo("Reticle template", draft.templateId.empty() ? "<none>" : draft.templateId.c_str()))
    {
        if (availableTemplateIds.empty())
        {
            DisabledTextWrapped("All library templates are already bound on this page.");
        }
        else
        {
            for (const std::string& templateId : availableTemplateIds)
            {
                const bool selected = draft.templateId == templateId;
                if (ImGui::Selectable(templateId.c_str(), selected))
                {
                    draft.templateId = templateId;
                }
                if (selected)
                {
                    ImGui::SetItemDefaultFocus();
                }
            }
        }
        ImGui::EndCombo();
    }
    ShowItemTooltip("Choose one unbound library reticle template to expose as one page-scoped dynamic reticle type.");

    if (ImGui::BeginCombo("Layer", draft.layerId.empty() ? "<none>" : draft.layerId.c_str()))
    {
        for (const mfd::PageLayerDefinition& layer : page.layers)
        {
            const bool selected = draft.layerId == layer.id;
            if (ImGui::Selectable(layer.id.c_str(), selected))
            {
                draft.layerId = layer.id;
            }
            if (selected)
            {
                ImGui::SetItemDefaultFocus();
            }
        }
        ImGui::EndCombo();
    }
    ShowItemTooltip("Choose which page layer will own runtime instances created from this dynamic reticle type.");

    ImGui::BeginDisabled(!canAddBinding);
    if (AccentButton("Add"))
    {
        if (activeTutorialTemplate != nullptr &&
            !mfd::PageNamesEqual(draft.templateId, activeTutorialTemplate->templateId))
        {
            RebuildStatus("Tutorial: choose '" + std::string(activeTutorialTemplate->templateId) + "' before clicking Add.", true);
        }
        else
        {
            PushUndoSnapshot();
            page.dynamicReticleBindings.push_back(mfd::DynamicReticleLayerBinding {
                draft.templateId,
                draft.layerId,
                NextPageDynamicOrderInLayer(page, draft.layerId)});

            if (activeTutorialTemplate != nullptr)
            {
                tutorial_->CompleteStep();
            }

            RebuildStatus("Dynamic reticle '" + draft.templateId + "' added on layer '" + draft.layerId +
                              "' for page '" + page.name + "'.",
                          false);
        }
    }
    ImGui::EndDisabled();
    ShowItemTooltip("Add the selected reticle template to the page dynamic-reticle list with the chosen layer.");

    if (activeTutorialTemplate != nullptr &&
        mfd::PageNamesEqual(draft.templateId, activeTutorialTemplate->templateId))
    {
        tutorial_->DrawHalo(
            activeTutorialTemplate->targetId,
            activeTutorialTemplate->label,
            activeTutorialTemplate->reason);
    }

    if (page.dynamicReticleBindings.empty())
    {
        DisabledTextWrapped("No dynamic reticle is configured on this page yet.");
        return;
    }

    ImGui::Spacing();
    ImGui::TextDisabled("Dynamic reticles on this page:");

    std::vector<std::size_t> sortedBindingIndexes(page.dynamicReticleBindings.size());
    std::iota(sortedBindingIndexes.begin(), sortedBindingIndexes.end(), 0U);
    std::sort(sortedBindingIndexes.begin(),
              sortedBindingIndexes.end(),
              [&page](const std::size_t lhsIndex, const std::size_t rhsIndex)
              {
                  const auto& lhs = page.dynamicReticleBindings[lhsIndex];
                  const auto& rhs = page.dynamicReticleBindings[rhsIndex];
                  if (PageLayerOrder(page, lhs.layerId) != PageLayerOrder(page, rhs.layerId))
                  {
                      return PageLayerOrder(page, lhs.layerId) < PageLayerOrder(page, rhs.layerId);
                  }
                  if (lhs.orderInLayer != rhs.orderInLayer)
                  {
                      return lhs.orderInLayer < rhs.orderInLayer;
                  }
                  return lhs.templateId < rhs.templateId;
              });

    for (std::size_t displayIndex = 0; displayIndex < sortedBindingIndexes.size(); ++displayIndex)
    {
        const std::size_t bindingIndex = sortedBindingIndexes[displayIndex];
        mfd::DynamicReticleLayerBinding& binding = page.dynamicReticleBindings[bindingIndex];

        ImGui::PushID(static_cast<int>(bindingIndex));
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Text("%s", binding.templateId.c_str());
        ImGui::TextDisabled("orderInLayer %d", binding.orderInLayer);

        if (ImGui::BeginCombo("Layer", binding.layerId.c_str()))
        {
            for (const mfd::PageLayerDefinition& layer : page.layers)
            {
                const bool selected = binding.layerId == layer.id;
                if (ImGui::Selectable(layer.id.c_str(), selected) && !selected)
                {
                    PushUndoSnapshot();
                    binding.layerId = layer.id;
                    binding.orderInLayer =
                        NextPageDynamicOrderInLayer(page, binding.layerId, static_cast<int>(bindingIndex));
                }
                if (selected)
                {
                    ImGui::SetItemDefaultFocus();
                }
            }
            ImGui::EndCombo();
        }
        ShowItemTooltip("Choose which page layer owns runtime instances of this dynamic reticle type.");

        ImGui::SameLine();
        if (IconButton("##dyn_remove", EditorIcon::Delete, "Remove this dynamic reticle type from the page."))
        {
            PushUndoSnapshot();
            const std::string removedTemplateId = binding.templateId;
            page.dynamicReticleBindings.erase(page.dynamicReticleBindings.begin() + static_cast<std::ptrdiff_t>(bindingIndex));
            RebuildStatus("Dynamic reticle '" + removedTemplateId + "' removed from page '" + page.name + "'.", false);
            ImGui::PopID();
            break;
        }

        std::vector<std::size_t> siblingIndexes;
        for (std::size_t siblingIndex : sortedBindingIndexes)
        {
            if (mfd::PageNamesEqual(page.dynamicReticleBindings[siblingIndex].layerId, binding.layerId))
            {
                siblingIndexes.push_back(siblingIndex);
            }
        }

        const auto siblingIterator = std::find(siblingIndexes.begin(), siblingIndexes.end(), bindingIndex);
        const bool hasPreviousSibling = siblingIterator != siblingIndexes.begin() && siblingIterator != siblingIndexes.end();
        const bool hasNextSibling = siblingIterator != siblingIndexes.end() && std::next(siblingIterator) != siblingIndexes.end();

        ImGui::BeginDisabled(!hasPreviousSibling);
        if (ImGui::Button("Move earlier"))
        {
            PushUndoSnapshot();
            mfd::DynamicReticleLayerBinding& previous = page.dynamicReticleBindings[*std::prev(siblingIterator)];
            std::swap(binding.orderInLayer, previous.orderInLayer);
        }
        ImGui::EndDisabled();
        ShowItemTooltip("Swap orderInLayer with the previous dynamic binding on the same runtime layer.");

        ImGui::SameLine();
        ImGui::BeginDisabled(!hasNextSibling);
        if (ImGui::Button("Move later"))
        {
            PushUndoSnapshot();
            mfd::DynamicReticleLayerBinding& next = page.dynamicReticleBindings[*std::next(siblingIterator)];
            std::swap(binding.orderInLayer, next.orderInLayer);
        }
        ImGui::EndDisabled();
        ShowItemTooltip("Swap orderInLayer with the next dynamic binding on the same runtime layer.");

        ImGui::PopID();
    }

}

bool EditorApplication::CommitStrobeName(mfd::PageDefinition& page, mfd::PageStrobeDefinition& strobe,
                                       const std::string& requested)
{
    if (requested == strobe.name) return true;
    if (mfd::PageNameIsBlank(requested) || !mfd::runtime_validation::IsValidTextPayload(requested))
    {
        RebuildStatus("Enter a non-empty strobe name within the runtime byte limit.", true);
        return false;
    }
    const std::string name = MakeUniqueStrobeName(page, requested, strobe.name);
    if (name == strobe.name) return true;
    if (!mfd::runtime_validation::IsValidTextPayload(name))
    {
        RebuildStatus("The unique strobe name exceeds the runtime byte limit.", true);
        return false;
    }
    const bool active = page.normalizedActiveStrobeName == strobe.normalizedName;
    PushUndoSnapshot();
    strobe.name = name;
    strobe.normalizedName = mfd::NormalizePageName(name);
    if (active) SetActivePageStrobe(page, strobe);
    return true;
}

void EditorApplication::DrawPageStrobeInspector(mfd::PageDefinition& page)
{
    using editor::tutorial::TutorialStepId;

    constexpr std::string_view kTutorialDefaultStrobeNameTargetId = "page_strobe_default_name";
    constexpr std::string_view kTutorialDefaultStrobeTemplateTargetId = "page_strobe_default";
    constexpr std::string_view kTutorialDefaultStrobeAddTargetId = "page_strobe_default_add";
    constexpr std::string_view kTutorialAlternativeStrobeNameTargetId = "page_strobe_alternative_name";
    constexpr std::string_view kTutorialAlternativeStrobeTemplateTargetId = "page_strobe_alternative";
    constexpr std::string_view kTutorialAlternativeStrobeAddTargetId = "page_strobe_alternative_add";

    const bool isDefaultStrobeTutorialStep = tutorial_->IsStep(static_cast<int>(TutorialStepId::AddPage1DefaultStrobe));
    const bool isAlternativeStrobeTutorialStep =
        tutorial_->IsStep(static_cast<int>(TutorialStepId::AddPage1AlternativeStrobe));

    std::string_view tutorialExpectedStrobeName {};
    if (page.name == "Page1")
    {
        if (isDefaultStrobeTutorialStep)
        {
            tutorialExpectedStrobeName = "Default";
        }
        else if (isAlternativeStrobeTutorialStep)
        {
            tutorialExpectedStrobeName = "Strobe1";
        }
    }

    const std::string_view tutorialTemplateTargetId =
        isDefaultStrobeTutorialStep
            ? kTutorialDefaultStrobeTemplateTargetId
            : (isAlternativeStrobeTutorialStep ? kTutorialAlternativeStrobeTemplateTargetId : std::string_view {});
    const std::string_view tutorialExpectedTemplateId =
        isDefaultStrobeTutorialStep
            ? kTutorialStrobeCursorTemplateId
            : (isAlternativeStrobeTutorialStep ? kTutorialAircraftTemplateId : std::string_view {});
    const std::string_view tutorialAddTargetId =
        isDefaultStrobeTutorialStep
            ? kTutorialDefaultStrobeAddTargetId
            : (isAlternativeStrobeTutorialStep ? kTutorialAlternativeStrobeAddTargetId : std::string_view {});
    const std::string_view tutorialNameTargetId =
        isDefaultStrobeTutorialStep
            ? kTutorialDefaultStrobeNameTargetId
            : (isAlternativeStrobeTutorialStep ? kTutorialAlternativeStrobeNameTargetId : std::string_view {});
    const char* const tutorialTemplateReason =
        isAlternativeStrobeTutorialStep
            ? "Choose the triangle-based aircraft template so Page1 exposes one second strobe that is visibly distinct from Default."
            : "Choose the tutorial cursor template so Page1 gets one first authored strobe with capture and feedback.";
    const char* const tutorialAddReason =
        isAlternativeStrobeTutorialStep
            ? "Commit the second authored strobe so Page1 keeps Default plus one runtime-selectable aircraft-shaped alternative."
            : "Commit the first authored strobe so Page1 has one default strobe before the runtime alternative is added.";

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::TextColored(ImVec4(0.72f, 0.86f, 0.95f, 1.0f), "Strobe");
    DisabledTextWrapped("Each page exposes a list of named strobes, but only one is active at runtime.");
    DisabledTextWrapped("Add alternative strobes here, choose the default one, then click a strobe's edit icon to unfold its settings below.");

    std::vector<std::string> templateIds;
    templateIds.reserve(documentState_.loaded.document.reticleLibrary.size());
    for (const auto& entry : documentState_.loaded.document.reticleLibrary)
    {
        templateIds.push_back(entry.first);
    }
    std::sort(templateIds.begin(), templateIds.end());

    auto& draft = documentState_.pageDrafts.strobes[page.normalizedName.empty() ? page.name : page.normalizedName];
    if (draft.name.empty())
    {
        draft.name = SuggestPageStrobeDraftName(page);
    }
    if (!tutorialExpectedStrobeName.empty())
    {
        draft.name = std::string(tutorialExpectedStrobeName);
    }
    if (!templateIds.empty() &&
        std::find(templateIds.begin(), templateIds.end(), draft.templateId) == templateIds.end())
    {
        draft.templateId = templateIds.front();
    }

    std::array<char, 128> draftNameBuffer {};
    CopyTextBuffer(draftNameBuffer, draft.name);
    if (ImGui::InputText("New strobe name##strobe_draft_name", draftNameBuffer.data(), draftNameBuffer.size()))
    {
        draft.name = draftNameBuffer.data();
    }
    ShowItemTooltip("Name used by the editor, runtime selection, and generated client API.");
    tutorial_->DrawHalo(
        tutorialNameTargetId,
        "Keep the guided strobe name",
        isAlternativeStrobeTutorialStep
            ? "Keep `Strobe1` so the generated client exposes one clear runtime alternative next to Default."
            : "Keep `Default` so the generated client exposes one stable default Page1 strobe.");
    if (tutorial_->MatchesTarget(tutorialNameTargetId) && draft.name == tutorialExpectedStrobeName)
    {
        tutorial_->AdvancePhase();
    }

    if (ImGui::BeginCombo("Reticle template##strobe_draft_template",
                          draft.templateId.empty() ? "<none>" : draft.templateId.c_str()))
    {
        if (templateIds.empty())
        {
            ImGui::TextDisabled("No library reticle is available yet.");
        }
        else
        {
            for (const std::string& templateId : templateIds)
            {
                const bool selected = draft.templateId == templateId;
                if (ImGui::Selectable(templateId.c_str(), selected))
                {
                    draft.templateId = templateId;
                }
                if (selected)
                {
                    ImGui::SetItemDefaultFocus();
                }
            }
        }

        ImGui::EndCombo();
    }
    ShowItemTooltip("Choose which shared reticle template will be instantiated for the next strobe you add.");
    tutorial_->DrawHalo(
        tutorialTemplateTargetId,
        isAlternativeStrobeTutorialStep ? "Choose mfd_tutorial_aircraft" : "Choose mfd_tutorial_strobe_cursor",
        tutorialTemplateReason);
    if (tutorial_->MatchesTarget(tutorialTemplateTargetId) && draft.templateId == tutorialExpectedTemplateId)
    {
        tutorial_->AdvancePhase();
    }

    const bool canAddStrobe = !draft.name.empty() && !draft.templateId.empty();
    ImGui::BeginDisabled(!canAddStrobe);
    if (AccentButton("Add strobe##page_strobe_add"))
    {
        if (tutorial_->MatchesTarget(tutorialAddTargetId) &&
            draft.name != tutorialExpectedStrobeName)
        {
            RebuildStatus("Tutorial: keep the suggested Page1 strobe name before adding it.", true);
        }
        else if (tutorial_->MatchesTarget(tutorialAddTargetId) && draft.templateId != tutorialExpectedTemplateId)
        {
            RebuildStatus("Tutorial: choose the guided Page1 strobe template before adding it.", true);
        }
        else if (const auto iterator = documentState_.loaded.document.reticleLibrary.find(draft.templateId);
                 iterator != documentState_.loaded.document.reticleLibrary.end())
        {
            PushUndoSnapshot();
            if (tutorial_->MatchesTarget(tutorialAddTargetId) && draft.templateId == kTutorialStrobeCursorTemplateId)
            {
                tutorial_->ConfigureTutorialDefaultStrobeTemplate(iterator->second);
            }

            const bool guidedAdd =
                tutorial_->MatchesTarget(tutorialAddTargetId) && !tutorialExpectedStrobeName.empty();
            const int guidedStrobeIndex =
                guidedAdd ? FindPageStrobeIndexByName(page, tutorialExpectedStrobeName) : -1;

            if (guidedStrobeIndex >= 0)
            {
                mfd::PageStrobeDefinition updatedStrobe = MakePageStrobeFromTemplate(
                    page,
                    iterator->second,
                    page.strobes[static_cast<std::size_t>(guidedStrobeIndex)]);
                updatedStrobe.name = std::string(tutorialExpectedStrobeName);
                updatedStrobe.normalizedName = mfd::NormalizePageName(updatedStrobe.name);
                RefreshBlinkBindingForEditor(page, updatedStrobe.reticle.blink);
                page.strobes[static_cast<std::size_t>(guidedStrobeIndex)] = std::move(updatedStrobe);
                SelectPageStrobe(documentState_.selection.pageIndex, guidedStrobeIndex);
                RebuildStatus("Strobe '" + page.strobes[static_cast<std::size_t>(guidedStrobeIndex)].name +
                                  "' updated on page '" + page.name + "'.",
                              false);
            }
            else
            {
                mfd::PageStrobeDefinition strobe = MakePageStrobeFromTemplate(page, iterator->second, std::nullopt);
                strobe.name = MakeUniqueStrobeName(page, draft.name.empty() ? SuggestPageStrobeDraftName(page) : draft.name);
                strobe.normalizedName = mfd::NormalizePageName(strobe.name);
                RefreshBlinkBindingForEditor(page, strobe.reticle.blink);
                page.strobes.push_back(std::move(strobe));
                if (page.strobes.size() == 1U || page.normalizedActiveStrobeName.empty())
                {
                    SetActivePageStrobe(page, page.strobes.back());
                }

                const int newIndex = static_cast<int>(page.strobes.size()) - 1;
                SelectPageStrobe(documentState_.selection.pageIndex, newIndex);
                RebuildStatus("Strobe '" + page.strobes.back().name + "' added to page '" + page.name + "'.", false);
            }

            draft.name = SuggestPageStrobeDraftName(page);
            if (tutorial_->MatchesTarget(tutorialAddTargetId))
            {
                tutorial_->CompleteStep();
            }
        }
    }
    ImGui::EndDisabled();
    ShowItemTooltip("Instantiate one new strobe from the chosen library template and add it to this page.");
    tutorial_->DrawHalo(
        tutorialAddTargetId,
        "Add the guided strobe",
        tutorialAddReason);

    if (templateIds.empty())
    {
        DisabledTextWrapped("No library reticle is available yet. Create one first.");
        return;
    }

    ImGui::Spacing();
    ImGui::TextDisabled("Configured strobes: %d", static_cast<int>(page.strobes.size()));
    DisabledTextWrapped("Exactly one strobe is active at runtime. The default choice is stored on the page.");

    bool removedStrobe = false;
    for (std::size_t strobeIndex = 0; strobeIndex < page.strobes.size(); ++strobeIndex)
    {
        mfd::PageStrobeDefinition& strobe = page.strobes[strobeIndex];
        const std::string strobeDisplayLabel = PageStrobeDisplayLabel(page, strobe, strobeIndex);
        const bool selected =
            documentState_.selection.kind == SelectionKind::PageStrobe &&
            documentState_.selection.pageReticleIndex == static_cast<int>(strobeIndex);
        const bool active = page.normalizedActiveStrobeName == strobe.normalizedName ||
                            (page.normalizedActiveStrobeName.empty() && strobeIndex == 0U);

        ImGui::PushID(static_cast<int>(strobeIndex));
        if (selected)
        {
            ImGui::TextColored(ImVec4(0.33f, 0.86f, 0.78f, 1.0f), "%s", strobeDisplayLabel.c_str());
        }
        else
        {
            ImGui::TextUnformatted(strobeDisplayLabel.c_str());
        }

        if (ImGui::RadioButton("Active by default##strobe_default", active) && !active)
        {
            PushUndoSnapshot();
            SetActivePageStrobe(page, strobe);
            SelectPageStrobe(documentState_.selection.pageIndex, static_cast<int>(strobeIndex));
        }
        ShowItemTooltip("Choose which authored strobe becomes active by default when the page loads.");

        EditInspectorString("Name##strobe_name", strobe.name, static_cast<int>(strobeIndex),
                            InspectorStringField::StrobeName);
        ShowItemTooltip("Rename this strobe. Names stay unique within the page.");

        ImGui::TextDisabled("Template: %s",
                            strobe.reticle.sourceTemplateId.empty() ? "<custom strobe>" : strobe.reticle.sourceTemplateId.c_str());

        if (IconButton("##strobe_edit",
                       EditorIcon::Rename,
                       "Edit this strobe: unfold its capture and magnet settings below."))
        {
            SelectPageStrobe(documentState_.selection.pageIndex, static_cast<int>(strobeIndex));
        }
        ImGui::SameLine();
        if (IconButton("##strobe_remove", EditorIcon::Delete, "Remove this authored strobe from the page list."))
        {
            PushUndoSnapshot();
            const std::string removedName = strobe.name;
            const std::string removedNormalizedName = strobe.normalizedName;
            page.strobes.erase(page.strobes.begin() + static_cast<std::ptrdiff_t>(strobeIndex));
            if (page.strobes.empty())
            {
                page.activeStrobeName.clear();
                page.normalizedActiveStrobeName.clear();
                SelectPage(documentState_.selection.pageIndex, false);
            }
            else
            {
                if (page.normalizedActiveStrobeName == removedNormalizedName)
                {
                    SetActivePageStrobe(page, page.strobes.front());
                }
                SelectPageStrobe(documentState_.selection.pageIndex,
                                 std::min<int>(static_cast<int>(strobeIndex), static_cast<int>(page.strobes.size()) - 1));
            }
            RebuildStatus("Strobe '" + removedName + "' removed from page '" + page.name + "'.", false);
            removedStrobe = true;
            ImGui::PopID();
            break;
        }

        ImGui::Separator();
        ImGui::PopID();
    }

    if (removedStrobe)
    {
        return;
    }

    if (page.strobes.empty())
    {
        ImGui::TextDisabled("No strobe assigned to this page.");
        return;
    }

    if (documentState_.selection.kind != SelectionKind::PageStrobe ||
        documentState_.selection.pageReticleIndex < 0 ||
        documentState_.selection.pageReticleIndex >= static_cast<int>(page.strobes.size()))
    {
        DisabledTextWrapped("Click a strobe's edit icon above to unfold its capture and magnet settings.");
        return;
    }

    const int editedStrobeIndex = documentState_.selection.pageReticleIndex;
    mfd::PageStrobeDefinition& editedStrobe = page.strobes[static_cast<std::size_t>(editedStrobeIndex)];
    const std::string currentTemplateId = editedStrobe.reticle.sourceTemplateId;

    ImGui::TextDisabled("Editing strobe: %s", editedStrobe.name.c_str());
    if (ImGui::BeginCombo("Strobe template##page_strobe_template",
                          currentTemplateId.empty() ? "<custom strobe>" : currentTemplateId.c_str()))
    {
        for (const std::string& templateId : templateIds)
        {
            const bool selected = currentTemplateId == templateId;
            if (ImGui::Selectable(templateId.c_str(), selected) && !selected)
            {
                if ((tutorial_->MatchesTarget(kTutorialDefaultStrobeTemplateTargetId) ||
                     tutorial_->MatchesTarget(kTutorialAlternativeStrobeTemplateTargetId)) &&
                    templateId != tutorialExpectedTemplateId)
                {
                    RebuildStatus("Tutorial: choose the guided Page1 strobe template.", true);
                    continue;
                }

                const auto iterator = documentState_.loaded.document.reticleLibrary.find(templateId);
                if (iterator != documentState_.loaded.document.reticleLibrary.end())
                {
                    PushUndoSnapshot();
                    const std::optional<mfd::PageStrobeDefinition> previousStrobe = editedStrobe;
                    std::size_t unmappedPrimitiveOverrideCount = 0;
                    editedStrobe = MakePageStrobeFromTemplate(
                        page,
                        iterator->second,
                        previousStrobe,
                        &unmappedPrimitiveOverrideCount);
                    RefreshBlinkBindingForEditor(page, editedStrobe.reticle.blink);
                    if (unmappedPrimitiveOverrideCount > 0)
                    {
                        RebuildStatus("Changed the strobe template, but " +
                                          std::to_string(unmappedPrimitiveOverrideCount) +
                                          " named text/time primitive override(s) could not be remapped.",
                                      true);
                    }
                }
            }
            if (selected)
            {
                ImGui::SetItemDefaultFocus();
            }
        }
        ImGui::EndCombo();
    }
    ShowItemTooltip("Replace the selected strobe instance with another shared reticle template while keeping its authored runtime settings.");

    ImGui::TextDisabled("Strobe id: %s", editedStrobe.reticle.id.c_str());
    if (!currentTemplateId.empty())
    {
        ImGui::TextDisabled("Source template: %s", currentTemplateId.c_str());
    }

    const char* captureShapeLabel =
        editedStrobe.capture.shape == mfd::StrobeCaptureShape::Circle ? "Circle" : "Rectangle";
    if (ImGui::BeginCombo("Capture shape", captureShapeLabel))
    {
        const bool circleSelected = editedStrobe.capture.shape == mfd::StrobeCaptureShape::Circle;
        if (ImGui::Selectable("Circle", circleSelected) && !circleSelected)
        {
            PushUndoSnapshot();
            editedStrobe.capture.shape = mfd::StrobeCaptureShape::Circle;
        }
        if (circleSelected)
        {
            ImGui::SetItemDefaultFocus();
        }

        const bool rectangleSelected = editedStrobe.capture.shape == mfd::StrobeCaptureShape::Rectangle;
        if (ImGui::Selectable("Rectangle", rectangleSelected) && !rectangleSelected)
        {
            PushUndoSnapshot();
            editedStrobe.capture.shape = mfd::StrobeCaptureShape::Rectangle;
        }
        if (rectangleSelected)
        {
            ImGui::SetItemDefaultFocus();
        }

        ImGui::EndCombo();
    }
    ShowItemTooltip("Choose the capture area shape used by the page strobe.");

    if (editedStrobe.capture.shape == mfd::StrobeCaptureShape::Circle)
    {
        if (DragInspectorFloat("Capture radius", editedStrobe.capture.radius, 0.002f, 0.001f, 1.0f, "%.4f"))
        {
            editedStrobe.capture.radius = std::max(0.001f, editedStrobe.capture.radius);
        }
        ShowItemTooltip("Radius of the circular capture area around the strobe.");
    }
    else
    {
        if (DragInspectorPair("Capture size", editedStrobe.capture.size.x, editedStrobe.capture.size.y, 0.002f, 0.001f, 2.0f, "%.4f"))
        {
            editedStrobe.capture.size.x = std::max(0.001f, editedStrobe.capture.size.x);
            editedStrobe.capture.size.y = std::max(0.001f, editedStrobe.capture.size.y);
        }
        ShowItemTooltip("Width and height of the rectangular capture area around the strobe.");
    }

    bool magnetEnabled = editedStrobe.magnet.enabled;
    if (ImGui::Checkbox("Magnet enabled", &magnetEnabled))
    {
        PushUndoSnapshot();
        editedStrobe.magnet.enabled = magnetEnabled;
    }
    ShowItemTooltip("Enable attraction toward nearby dynamic reticles when the strobe moves.");

    if (editedStrobe.magnet.enabled)
    {
        if (DragInspectorFloat("Magnet radius", editedStrobe.magnet.radius, 0.002f, 0.001f, 1.0f, "%.4f"))
        {
            editedStrobe.magnet.radius = std::max(0.001f, editedStrobe.magnet.radius);
        }
        ShowItemTooltip("Maximum distance used to snap the strobe toward nearby targets.");

        if (DragInspectorFloat("Magnet strength", editedStrobe.magnet.strength, 0.01f, 0.0f, 1.0f, "%.2f"))
        {
            editedStrobe.magnet.strength = std::clamp(editedStrobe.magnet.strength, 0.0f, 1.0f);
        }
        ShowItemTooltip("Blend factor applied when the strobe is attracted toward one target.");

        bool visualShapeEnabled = editedStrobe.magnet.visualShapeEnabled;
        if (ImGui::Checkbox("Change visual shape while magnetized", &visualShapeEnabled))
        {
            PushUndoSnapshot();
            editedStrobe.magnet.visualShapeEnabled = visualShapeEnabled;
        }
        ShowItemTooltip("Optional visual cue only: the authored strobe reticle is kept unless this is enabled.");

        ImGui::BeginDisabled(!editedStrobe.magnet.visualShapeEnabled);
        const char* visualShapeLabel =
            editedStrobe.magnet.visualShape == mfd::StrobeMagnetVisualShape::Circle ? "Circle" : "Square";
        if (ImGui::BeginCombo("Magnetized visual shape", visualShapeLabel))
        {
            const bool circleSelected = editedStrobe.magnet.visualShape == mfd::StrobeMagnetVisualShape::Circle;
            if (ImGui::Selectable("Circle", circleSelected) && !circleSelected)
            {
                PushUndoSnapshot();
                editedStrobe.magnet.visualShape = mfd::StrobeMagnetVisualShape::Circle;
            }
            if (circleSelected)
            {
                ImGui::SetItemDefaultFocus();
            }

            const bool squareSelected = editedStrobe.magnet.visualShape == mfd::StrobeMagnetVisualShape::Square;
            if (ImGui::Selectable("Square", squareSelected) && !squareSelected)
            {
                PushUndoSnapshot();
                editedStrobe.magnet.visualShape = mfd::StrobeMagnetVisualShape::Square;
            }
            if (squareSelected)
            {
                ImGui::SetItemDefaultFocus();
            }

            ImGui::EndCombo();
        }
        ShowItemTooltip("Shape used only while the runtime reports this strobe as magnetized.");

        if (DragInspectorFloat("Magnetized visual size", editedStrobe.magnet.visualShapeSize,
                             0.002f,
                             0.001f,
                             1.0f,
                             "%.4f"))
        {
            editedStrobe.magnet.visualShapeSize = std::max(0.001f, editedStrobe.magnet.visualShapeSize);
        }
        ShowItemTooltip("Logical diameter/side length of the optional magnetized visual cue.");
        ImGui::EndDisabled();
    }
}

bool EditorApplication::ReorderActivePageLayer(mfd::PageDefinition& page, const std::size_t layerIndex, const bool moveUp)
{
    UndoSnapshot beforeMove = CaptureCurrentSnapshot();
    const PageLayerMoveDirection direction = moveUp ? PageLayerMoveDirection::Up : PageLayerMoveDirection::Down;
    if (!MovePageLayer(page, layerIndex, direction))
    {
        return false;
    }

    PushUndoSnapshot(std::move(beforeMove));
    ReleaseLayerPreviewTextures();
    RebuildStatus("Runtime layer order updated on page '" + page.name + "'.", false);
    return true;
}

void EditorApplication::DrawPageLayerInspector(mfd::PageDefinition& page)
{
    BootstrapEditorLayersForPage(page);

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::TextColored(ImVec4(0.82f, 0.73f, 0.94f, 1.0f), "Page layers");
    DisabledTextWrapped("Page layers drive runtime draw order. Use the up/down buttons to reorder them. "
                        "Visibility below only affects the editor preview.");

    if (AccentButton("Add layer"))
    {
        const bool tutorialRadarTrackLayerMatched = tutorial_->MatchesTarget("inspector_add_radar_track_layer");
        const bool tutorialAddLayerMatched = tutorial_->MatchesTarget("inspector_add_layer");
        if (tutorialRadarTrackLayerMatched && mfd::FindPageLayerDefinition(page, "RadarTrackLayer") != nullptr)
        {
            tutorial_->CompleteStep();
            RebuildStatus("RadarTrackLayer is already present on page '" + page.name + "'.", false);
            return;
        }

        PushUndoSnapshot();
        const std::string newLayerId = tutorialRadarTrackLayerMatched ? std::string {"RadarTrackLayer"}
                                                                      : MakeUniqueLayerId(page, "layer");
        page.layers.push_back(mfd::PageLayerDefinition {newLayerId});
        page.editor.layers.push_back(mfd::EditorLayerDefinition {newLayerId, true});
        if (tutorialRadarTrackLayerMatched)
        {
            tutorial_->CompleteStep();
        }
        else if (tutorialAddLayerMatched)
        {
            tutorial_->SetFocusLayerId(page.layers.back().id);
            tutorial_->AdvancePhase();
        }
        RebuildStatus("Runtime layer added to page '" + page.name + "'.", false);
    }
    ShowItemTooltip("Create one new runtime page layer. The editor also tracks its temporary visibility state.");
    tutorial_->DrawHalo(
        "inspector_add_radar_track_layer",
        "Create RadarTrackLayer",
        "Create one dedicated runtime layer for Page1 radar tracks. The existing steering cue already stays on its own layer.");
    tutorial_->DrawHalo(
        "inspector_add_layer",
        "Click Add layer",
        "Create one extra page layer so the tutorial can show how layer-based authoring visibility works.");

    if (page.layers.empty())
    {
        DisabledTextWrapped("No runtime layer exists on this page yet.");
        return;
    }

    for (std::size_t index = 0; index < page.layers.size(); ++index)
    {
        mfd::PageLayerDefinition& layer = page.layers[index];
        mfd::EditorLayerDefinition& editorLayer = page.editor.layers[index];
        const std::size_t assignedReticles = CountEditorLayerAssignments(page, layer.id);
        const std::size_t assignedBindings = CountDynamicLayerBindings(page, layer.id);
        const std::string dynamicBindingSummary = SummarizeDynamicLayerBindings(page, layer.id);

        ImGui::PushID(static_cast<int>(index));
        ImGui::Spacing();
        ImGui::Separator();

        bool visible = editorLayer.visible;
        if (ImGui::Checkbox("Visible", &visible))
        {
            PushUndoSnapshot();
            editorLayer.visible = visible;
            SanitizePageReticleSelectionForCurrentFocus();
            if (tutorial_->MatchesTarget("inspector_layer_visibility") &&
                layer.id == tutorial_->FocusLayerId() &&
                !editorLayer.visible)
            {
                tutorial_->CompleteStep();
            }
        }
        ShowItemTooltip("Show or hide this layer in the editor preview only.");
        if (layer.id == tutorial_->FocusLayerId())
        {
            tutorial_->DrawHalo(
                "inspector_layer_visibility",
                "Click Visible",
                "Hide the layer you just created to confirm that editor visibility stays separate from runtime layer order.");
        }

        ImGui::SameLine();
        ImGui::TextDisabled("%zu reticle%s | %zu dynamic binding%s",
                            assignedReticles,
                            assignedReticles == 1U ? "" : "s",
                            assignedBindings,
                            assignedBindings == 1U ? "" : "s");

        if (!dynamicBindingSummary.empty())
        {
            ImGui::TextDisabled("Dynamic reticles: %s", dynamicBindingSummary.c_str());
        }

        std::array<char, 128> layerName {};
        CopyTextBuffer(layerName, layer.id);
        const bool nameChanged = ImGui::InputText("Layer id", layerName.data(), layerName.size());
        ShowItemTooltip("Unique layer identifier used by page reticles on this page.");
        if (ImGui::IsItemActivated())
        {
            PushUndoSnapshot();
        }
        if (nameChanged)
        {
            const std::string nextId = layerName.data();
            const std::string normalizedNextId = NormalizeEditorIdentifier(nextId);
            const bool duplicateId = std::any_of(
                page.layers.begin(),
                page.layers.end(),
                [&layer, &normalizedNextId](const mfd::PageLayerDefinition& candidate)
                {
                    return &candidate != &layer && NormalizeEditorIdentifier(candidate.id) == normalizedNextId;
                });

            if (nextId.empty())
            {
                RebuildStatus("Layer id cannot be empty.", true);
            }
            else if (duplicateId)
            {
                RebuildStatus("Layer ids must stay unique inside one page.", true);
            }
            else if (nextId != layer.id)
            {
                const std::string previousId = layer.id;
                layer.id = nextId;
                editorLayer.id = nextId;
                RenameEditorLayerReferences(page, previousId, layer.id);
                if (layoutState_.layerFocusState.focusedLayerId == previousId)
                {
                    layoutState_.layerFocusState.focusedLayerId = layer.id;
                }
                SanitizePageReticleSelectionForCurrentFocus();
            }
        }

        const bool isFirstLayer = index == 0U;
        const bool isLastLayer = index + 1U >= page.layers.size();
        if (IconButton("##layer_move_up", EditorIcon::MoveUp, "Move layer up", !isFirstLayer))
        {
            if (ReorderActivePageLayer(page, index, true))
            {
                ImGui::PopID();
                break;
            }
        }
        ImGui::SameLine();
        if (IconButton("##layer_move_down", EditorIcon::MoveDown, "Move layer down", !isLastLayer))
        {
            if (ReorderActivePageLayer(page, index, false))
            {
                ImGui::PopID();
                break;
            }
        }
        ImGui::SameLine();

        const bool canRemoveLayer = page.layers.size() > 1U && assignedReticles == 0U && assignedBindings == 0U;
        if (IconButton("##layer_remove",
                       EditorIcon::Delete,
                       "Delete one unused runtime layer. A layer cannot be removed while reticles or dynamic bindings still reference it.",
                       canRemoveLayer))
        {
            const std::string removedLayerId = layer.id;
            PushUndoSnapshot();
            page.layers.erase(page.layers.begin() + static_cast<std::ptrdiff_t>(index));
            page.editor.layers.erase(page.editor.layers.begin() + static_cast<std::ptrdiff_t>(index));
            SanitizeLayerFocusForActivePage();
            SanitizePageReticleSelectionForCurrentFocus();
            RebuildStatus("Runtime layer '" + removedLayerId + "' removed from page '" + page.name + "'.", false);

            ImGui::PopID();
            break;
        }

        ImGui::PopID();
    }
}

void EditorApplication::DrawPageBlinkInspector(mfd::PageDefinition& page)
{
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::TextColored(ImVec4(0.96f, 0.81f, 0.52f, 1.0f), "Blink types");
    DisabledTextWrapped("Blink names are page-local. Same effective duration means same phase.");

    if (AccentButton("Add blink type"))
    {
        PushUndoSnapshot();

        mfd::PageBlinkDefinition blinkType;
        blinkType.name = MakeUniqueBlinkTypeName(page, "blink");
        blinkType.normalizedName = mfd::NormalizePageName(blinkType.name);
        blinkType.durationMs = 1000;
        page.blinkTypes.push_back(std::move(blinkType));

        if (page.blinkTypes.size() == 1)
        {
            page.defaultBlinkTypeName = page.blinkTypes.front().name;
            page.normalizedDefaultBlinkTypeName = page.blinkTypes.front().normalizedName;
        }

        RefreshPageBlinkStateForEditor(page);
        RebuildStatus("Blink type added to page '" + page.name + "'.", false);
    }
    ShowItemTooltip("Create a named blink rhythm that page reticles can reference.");

    if (page.blinkTypes.empty())
    {
        ImGui::TextDisabled("No blink type defined on this page yet.");
        return;
    }

    const std::size_t effectiveDefaultIndex = EffectiveDefaultBlinkTypeIndex(page);
    const std::string defaultBlinkPreview =
        effectiveDefaultIndex == kInvalidBlinkTypeIndex ? std::string {"<none>"} : page.blinkTypes[effectiveDefaultIndex].name;

    if (ImGui::BeginCombo("Default blink", defaultBlinkPreview.c_str()))
    {
        for (std::size_t index = 0; index < page.blinkTypes.size(); ++index)
        {
            const bool selected = index == effectiveDefaultIndex;
            if (ImGui::Selectable(page.blinkTypes[index].name.c_str(), selected) && !selected)
            {
                PushUndoSnapshot();
                page.defaultBlinkTypeName = page.blinkTypes[index].name;
                page.normalizedDefaultBlinkTypeName = page.blinkTypes[index].normalizedName;
                RefreshPageBlinkStateForEditor(page);
            }

            if (selected)
            {
                ImGui::SetItemDefaultFocus();
            }
        }

        ImGui::EndCombo();
    }
    ShowItemTooltip("Fallback blink used when a reticle enables blink without choosing a named type.");

    DisabledTextWrapped("Used when a reticle enables blink without choosing an explicit type.");

    for (std::size_t index = 0; index < page.blinkTypes.size(); ++index)
    {
        auto& blinkType = page.blinkTypes[index];

        ImGui::PushID(static_cast<int>(index));
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Text("Blink %d", static_cast<int>(index) + 1);
        if (index == effectiveDefaultIndex)
        {
            ImGui::SameLine();
            ImGui::TextDisabled("(default)");
        }

        std::array<char, 128> blinkName {};
        CopyTextBuffer(blinkName, blinkType.name);
        const bool nameChanged = ImGui::InputText("Name", blinkName.data(), blinkName.size());
        ShowItemTooltip("Display name stored in the page JSON for this blink definition.");
        if (ImGui::IsItemActivated())
        {
            PushUndoSnapshot();
        }
        if (nameChanged)
        {
            const std::string nextName = blinkName.data();
            const std::string nextNormalizedName = mfd::NormalizePageName(nextName);
            if (nextNormalizedName.empty())
            {
                RebuildStatus("Blink type name cannot be empty.", true);
            }
            else if (const std::size_t existingIndex = FindBlinkTypeIndex(page, nextNormalizedName);
                     existingIndex != kInvalidBlinkTypeIndex && existingIndex != index)
            {
                RebuildStatus("Blink type names must be unique inside one page.", true);
            }
            else if (nextName != blinkType.name)
            {
                const std::string previousNormalizedName = blinkType.normalizedName;
                blinkType.name = nextName;
                blinkType.normalizedName = nextNormalizedName;
                RenameBlinkReferences(page, previousNormalizedName, blinkType.name);
                RefreshPageBlinkStateForEditor(page);
            }
        }

        int durationMs = static_cast<int>(blinkType.durationMs);
        const bool durationChanged = ImGui::DragInt("Duration (ms)", &durationMs, 10.0f, 1, 60000);
        ShowItemTooltip("Blink cycle duration in milliseconds.");
        if (ImGui::IsItemActivated())
        {
            PushUndoSnapshot();
        }
        if (durationChanged)
        {
            blinkType.durationMs = static_cast<std::uint32_t>(std::max(1, durationMs));
            RefreshPageBlinkStateForEditor(page);
        }

        if (IconButton("##blink_remove", EditorIcon::Delete, "Delete this blink definition and clear page reticles that referenced it."))
        {
            const std::string removedName = blinkType.name;
            const std::string removedNormalizedName = blinkType.normalizedName;
            const std::size_t clearedBindingCount = CountBlinkReferences(page, removedNormalizedName);
            PushUndoSnapshot();
            page.blinkTypes.erase(page.blinkTypes.begin() + static_cast<std::ptrdiff_t>(index));
            ClearBlinkReferencesForRemovedType(page, removedNormalizedName);

            UpdateDefaultBlinkAfterRemoval(page, removedNormalizedName);
            RefreshPageBlinkStateForEditor(page);

            std::string status = "Blink type '" + removedName + "' removed from page '" + page.name + "'.";
            if (clearedBindingCount > 0)
            {
                status += " Cleared " + std::to_string(clearedBindingCount) + " explicit binding(s).";
            }
            RebuildStatus(status, false);

            ImGui::PopID();
            break;
        }

        ImGui::PopID();
    }
}

void EditorApplication::MoveSelectedPageReticleToIndex(mfd::PageDefinition& page,
                                                       mfd::ReticleGroup& reticle,
                                                       const int targetIndex,
                                                       const char* const action)
{
    const int reticleIndex = documentState_.selection.pageReticleIndex;
    if (reticleIndex < 0 ||
        reticleIndex >= static_cast<int>(page.staticReticles.size()) ||
        targetIndex < 0 ||
        targetIndex >= static_cast<int>(page.staticReticles.size()) ||
        targetIndex == reticleIndex)
    {
        return;
    }

    PushUndoSnapshot();
    const std::string movedReticleId = reticle.id;

    auto movedReticle =
        std::move(page.staticReticles[static_cast<std::size_t>(reticleIndex)]);
    page.staticReticles.erase(page.staticReticles.begin() + reticleIndex);

    const int insertionIndex =
        std::clamp(targetIndex, 0, static_cast<int>(page.staticReticles.size()));

    page.staticReticles.insert(page.staticReticles.begin() + insertionIndex, std::move(movedReticle));
    SelectPageReticle(documentState_.selection.pageIndex, insertionIndex);
    RebuildStatus("Reticle '" + movedReticleId + "' moved " + action + " on page '" + page.name + "'.", false);
}

void EditorApplication::ApplyPageReticleIdEdit(mfd::PageDefinition& page,
                                               mfd::ReticleGroup& reticle,
                                               const std::string_view requestedId)
{
    const std::string previousId = reticle.id;
    reticle.id = MakeUniquePageReticleId(page, requestedId, previousId);

    if (tutorial_->TrackedReticleId() == previousId)
    {
        tutorial_->SetTrackedReticleId(reticle.id);
    }
}

void EditorApplication::DrawPageReticleInspector()
{
    mfd::PageDefinition* page = ActivePage();
    const std::vector<int> selectedIndices = SelectedPageReticleIndices();
    if (page == nullptr || selectedIndices.empty())
    {
        ImGui::TextDisabled("No page reticle selected.");
        return;
    }

    if (selectedIndices.size() > 1U)
    {
        DrawInspectorHeading("Page reticles", "Apply one action to the current multi-selection.");
        ImGui::Text("Page: %s", page->name.c_str());
        ImGui::Text("%d reticles selected", static_cast<int>(selectedIndices.size()));
        DisabledTextWrapped("Ctrl+click in the page or in the tree to add or remove reticles from the selection.");
        ImGui::Separator();

        // Full-width stacked actions so the labels never overflow the inspector panel.
        const ImVec2 actionSize(-1.0f, 0.0f);

        if (ImGui::Button("Copy selection", actionSize))
        {
            CopySelectedPageReticles();
        }
        ShowItemTooltip("Copy all selected page reticle instances.");

        if (ImGui::Button("Cut selection", actionSize))
        {
            CutSelectedPageReticles();
            return;
        }
        ShowItemTooltip("Copy all selected page reticle instances, then remove them from the page.");

        if (ImGui::Button("Delete from page", actionSize))
        {
            DeleteSelection();
            return;
        }
        ShowItemTooltip("Delete all selected reticles from the active page.");

        ImGui::BeginDisabled(clipboardState_.pageReticleClipboard.empty());
        if (ImGui::Button("Paste copies", actionSize))
        {
            PasteCopiedPageReticles();
            ImGui::EndDisabled();
            return;
        }
        ShowItemTooltip("Paste copied page reticles onto the active page.");
        ImGui::EndDisabled();

        if (ImGui::Button("Extract as reticle...", actionSize))
        {
            if (tutorial_->MatchesTarget("page_reticle_extract"))
            {
                tutorial_->AdvancePhase();
            }
            OpenReticleExtractionPopup();
            return;
        }
        ShowItemTooltip("Replace the current selection with one reusable reticle template staged in the shared library.");
        tutorial_->DrawHalo(
            "page_reticle_extract",
            "Click Extract as reticle...",
            "Open the extraction workflow to review how page content can become one reusable library template.");

        ImGui::Spacing();
        ImGui::TextDisabled("Tips (?)");
        ShowItemTooltip(
            "Shortcuts: Ctrl+C / Ctrl+X / Ctrl+V / Del / Esc.\n"
            "Drag one selected reticle in the preview to move the whole group.\n"
            "Direct property editing stays available when a single reticle is selected.");
        return;
    }

    mfd::ReticleGroup* reticle = SelectedPageReticle();
    if (reticle == nullptr)
    {
        ImGui::TextDisabled("No page reticle selected.");
        return;
    }

    DrawInspectorHeading("Page reticle", "Edit this page-local instance without changing its shared template.");
    ImGui::Text("Page: %s", page->name.c_str());
    std::array<char, 128> reticleId {};
    CopyTextBuffer(reticleId, reticle->id);
    const bool reticleIdChanged = ImGui::InputText("Reticle id", reticleId.data(), reticleId.size());
    ShowItemTooltip("Unique page-local reticle instance id stored in the page JSON. The shared template id stays unchanged.");
    tutorial_->DrawHalo(
        "page_reticle_id",
        "Rename this page reticle",
        "Rename the Page1 ownship instance to `page1_ownship` without changing the shared template id `mfd_tutorial_aircraft`.");
    if (ImGui::IsItemActivated())
    {
        PushUndoSnapshot();
    }
    if (reticleIdChanged)
    {
        ApplyPageReticleIdEdit(*page, *reticle, reticleId.data());
    }
    if (tutorial_->MatchesTarget("page_reticle_id") &&
        page->name == "Page1" &&
        reticle->id == kTutorialPage1OwnshipReticleId)
    {
        tutorial_->CompleteStep();
        return;
    }
    if (!reticle->sourceTemplateId.empty())
    {
        ImGui::TextDisabled("Template: %s", reticle->sourceTemplateId.c_str());
    }
    DisabledTextWrapped("Move inside the frame, rotate with the blue handle, scale with the corner handles.");
    ImGui::Separator();

    const int reticleIndex = documentState_.selection.pageReticleIndex;
    const int lastReticleIndex = static_cast<int>(page->staticReticles.size()) - 1;
    const bool sectionForceOpen = tutorial_->IsCoachVisible();

    // Clipboard and delete actions share the inline icon language; Extract stays a labeled
    // button because the guided tutorial highlights it, and the rare "edit source" jump moves
    // into the overflow menu so the action bar stays compact.
    if (IconButton("##pret_delete", EditorIcon::Delete, "Delete this reticle instance from the active page (Del)."))
    {
        DeleteSelection();
        return;
    }
    ImGui::SameLine();
    if (IconButton("##pret_copy", EditorIcon::Copy, "Copy this page reticle (Ctrl+C)."))
    {
        CopySelectedPageReticles();
    }
    ImGui::SameLine();
    if (IconButton("##pret_cut", EditorIcon::Cut, "Cut this page reticle (Ctrl+X)."))
    {
        CutSelectedPageReticles();
        return;
    }
    ImGui::SameLine();
    if (IconButton("##pret_paste", EditorIcon::Paste, "Paste copied page reticles (Ctrl+V).", !clipboardState_.pageReticleClipboard.empty()))
    {
        PasteCopiedPageReticles();
        return;
    }

    ImGui::SameLine();
    if (ImGui::Button("Extract as reticle..."))
    {
        if (tutorial_->MatchesTarget("page_reticle_extract"))
        {
            tutorial_->AdvancePhase();
        }
        OpenReticleExtractionPopup();
        return;
    }
    ShowItemTooltip("Extract this page reticle as a reusable library template, then replace it with one template instance.");
    tutorial_->DrawHalo(
        "page_reticle_extract",
        "Click Extract as reticle...",
        "Open the extraction workflow to review how one page reticle can be promoted into the shared library.");

    const bool hasSourceTemplate =
        !reticle->sourceTemplateId.empty() &&
        documentState_.loaded.document.reticleLibrary.find(reticle->sourceTemplateId) !=
            documentState_.loaded.document.reticleLibrary.end();

    ImGui::SameLine();
    if (IconButton("##pret_overflow", EditorIcon::Overflow, "More page-reticle actions."))
    {
        ImGui::OpenPopup("PageReticleActionsMenu");
    }
    if (ImGui::BeginPopup("PageReticleActionsMenu"))
    {
        if (ImGui::MenuItem("Edit source template", nullptr, false, hasSourceTemplate))
        {
            SelectLibraryReticle(reticle->sourceTemplateId);
            RebuildStatus("Editing template '" + reticle->sourceTemplateId + "' in the reticle studio.", false);
            ImGui::EndPopup();
            return;
        }
        ImGui::EndPopup();
    }
    InspectorHelpMarker(
        "Trash removes the reticle (Del), then copy / cut / paste (Ctrl+C / Ctrl+X / Ctrl+V). The overflow menu jumps to the source template.");

    if (BeginInspectorSection("section_page_reticle_placement", "Placement & draw order", true, sectionForceOpen))
    {
        ImGui::TextDisabled("Draw order: %d / %d", reticleIndex + 1, std::max(1, static_cast<int>(page->staticReticles.size())));

        const std::string currentLayerLabel = reticle->layerId.empty() ? std::string {"<missing>"} : reticle->layerId;
        if (ImGui::BeginCombo("Editor layer", currentLayerLabel.c_str()))
        {
            for (const auto& layer : page->editor.layers)
            {
                const bool selected = reticle->layerId == layer.id;
                const std::string label = layer.id + (layer.visible ? "" : " (hidden)");
                if (ImGui::Selectable(label.c_str(), selected) && !selected)
                {
                    PushUndoSnapshot();
                    reticle->layerId = layer.id;
                }
                if (selected)
                {
                    ImGui::SetItemDefaultFocus();
                }
            }

            ImGui::EndCombo();
        }
        ShowItemTooltip("Assign this page reticle to an editor-only layer.");
        ImGui::SameLine();
        if (ImGui::Button("Page layers..."))
        {
            SelectPage(documentState_.selection.pageIndex, false);
            layoutState_.focusPageLayers = true;
            RebuildStatus("Layer editor opened for page '" + page->name + "'.", false);
            return;
        }
        ShowItemTooltip("Open the page inspector to edit the available editor-only layers.");
        InspectorHelpMarker("Hidden layers stay editable in the inspector but are not rendered in the editor preview.");

        const bool canMoveBackward = reticleIndex > 0;
        const bool canMoveForward = reticleIndex >= 0 && reticleIndex < lastReticleIndex;

        ImGui::BeginDisabled(!canMoveBackward);
        if (ImGui::Button("<<##reticle_send_to_back"))
        {
            MoveSelectedPageReticleToIndex(*page, *reticle, 0, "to the back");
            ImGui::EndDisabled();
            return;
        }
        ShowItemTooltip("Send to back (first draw-order slot).");
        ImGui::EndDisabled();

        ImGui::SameLine();
        ImGui::BeginDisabled(!canMoveBackward);
        if (ImGui::Button("<##reticle_step_back"))
        {
            MoveSelectedPageReticleToIndex(*page, *reticle, reticleIndex - 1, "backward");
            ImGui::EndDisabled();
            return;
        }
        ShowItemTooltip("Step one slot earlier in the draw order.");
        ImGui::EndDisabled();

        ImGui::SameLine();
        ImGui::BeginDisabled(!canMoveForward);
        if (ImGui::Button(">##reticle_step_forward"))
        {
            MoveSelectedPageReticleToIndex(*page, *reticle, reticleIndex + 1, "forward");
            ImGui::EndDisabled();
            return;
        }
        ShowItemTooltip("Step one slot later in the draw order.");
        ImGui::EndDisabled();

        ImGui::SameLine();
        ImGui::BeginDisabled(!canMoveForward);
        if (ImGui::Button(">>##reticle_bring_to_front"))
        {
            MoveSelectedPageReticleToIndex(*page, *reticle, lastReticleIndex, "to the front");
            ImGui::EndDisabled();
            return;
        }
        ShowItemTooltip("Bring to front (last draw-order slot).");
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::TextDisabled("Order");
    }

    if (BeginInspectorSection("section_page_reticle_display", "Display & blink", true, sectionForceOpen))
    {
        bool visible = reticle->visible;
        if (ImGui::Checkbox("Visible", &visible))
        {
            PushUndoSnapshot();
            reticle->visible = visible;
        }
        ShowItemTooltip("Toggle whether this page reticle instance is rendered.");

        bool drawOnTop = reticle->drawOnTop;
        if (ImGui::Checkbox("Draw on top", &drawOnTop))
        {
            PushUndoSnapshot();
            reticle->drawOnTop = drawOnTop;
        }
        ShowItemTooltip("Render this page reticle after regular page reticles while keeping the strobe on top.");

        DrawPageReticleBlinkInspector(*page, *reticle);
    }

    if (BeginInspectorSection("section_page_reticle_clipping", "Clipping", false, sectionForceOpen))
    {
    const std::vector<ClipPrimitiveOption> clipOptions = CollectClipPrimitiveOptions(*reticle);
    if (clipOptions.empty())
    {
        DisabledTextWrapped("No supported convex primitive with an id is available for clipping.");
        DisabledTextWrapped("Supported mask shapes: triangle, square, rectangle, circle, ellipse.");
    }
    else
    {
        std::string currentClipPrimitiveLabel = reticle->clipping.primitiveId.empty()
                                                    ? std::string {"<select primitive>"}
                                                    : std::string {"<missing primitive>"};
        for (const auto& option : clipOptions)
        {
            if (option.primitiveId == reticle->clipping.primitiveId)
            {
                currentClipPrimitiveLabel = option.label;
                break;
            }
        }

        if (ImGui::BeginCombo("Clip primitive", currentClipPrimitiveLabel.c_str()))
        {
            for (const auto& option : clipOptions)
            {
                const bool selected = option.primitiveId == reticle->clipping.primitiveId;
                if (ImGui::Selectable(option.label.c_str(), selected))
                {
                    ApplyPageReticleClipping(documentState_.selection.pageReticleIndex, reticle->clipping.mode, option.primitiveId);
                }
                if (selected)
                {
                    ImGui::SetItemDefaultFocus();
                }
            }

            ImGui::EndCombo();
        }
        ShowItemTooltip("Choose which convex primitive erases the inside or the outside toward the page background.");

        const char* currentModeLabel = ReticleClipModeLabel(reticle->clipping.mode);
        if (ImGui::BeginCombo("Clip mode", currentModeLabel))
        {
            const std::array modes {
                mfd::ReticleClipMode::None,
                mfd::ReticleClipMode::Inner,
                mfd::ReticleClipMode::Outer};

            for (const mfd::ReticleClipMode mode : modes)
            {
                const bool selected = reticle->clipping.mode == mode;
                if (ImGui::Selectable(ReticleClipModeLabel(mode), selected))
                {
                    const std::string primitiveId =
                        reticle->clipping.primitiveId.empty() ? clipOptions.front().primitiveId : reticle->clipping.primitiveId;
                    ApplyPageReticleClipping(documentState_.selection.pageReticleIndex, mode, primitiveId);
                }
                if (selected)
                {
                    ImGui::SetItemDefaultFocus();
                }
            }

            ImGui::EndCombo();
        }
        ShowItemTooltip(
            "Inner clipping erases the inside of the selected shape. Outer clipping erases everything outside it.");

        if (reticle->clipping.mode != mfd::ReticleClipMode::None)
        {
            bool eraseLayerOnly = reticle->clipping.eraseLayerOnly;
            if (ImGui::Checkbox("Erase layer only", &eraseLayerOnly))
            {
                ApplyPageReticleClipEraseLayerOnly(documentState_.selection.pageReticleIndex, eraseLayerOnly);
            }
            ShowItemTooltip("When enabled, this reticle's clipping only erases content already drawn "
                            "inside its own layer. Lower layers stay intact.");
        }

        if (reticle->clipping.mode != mfd::ReticleClipMode::None && mfd::ResolveClipPrimitive(*reticle) == nullptr)
        {
            ImGui::TextColored(ImVec4(1.0f, 0.72f, 0.42f, 1.0f), "The current clip primitive is missing or unsupported.");
        }

        DisabledTextWrapped("The selected primitive erases toward the page background when this reticle is drawn.");
    }
    }

    if (BeginInspectorSection("section_page_reticle_transform", "Transform & style", true, sectionForceOpen))
    {
    const bool positionChanged = DragInspectorPair("Position", reticle->transform.position.x, reticle->transform.position.y, 0.01f, -1.0f, 1.0f, "%.3f");
    ShowItemTooltip("Logical position of this page reticle on the active page.");
    if (positionChanged)
    {
        reticle->transform.position.x = std::clamp(reticle->transform.position.x, -1.0f, 1.0f);
        reticle->transform.position.y = std::clamp(reticle->transform.position.y, -1.0f, 1.0f);
    }

    const mfd::Transform2D rotationStartTransform = reticle->transform;
    if (DragInspectorFloat("Rotation", reticle->transform.rotationDegrees, 0.25f, -360.0f, 360.0f, "%.2f"))
    {
        reticle->transform = BuildTransformKeepingLocalPointWorldPosition(
            rotationStartTransform,
            ReticleVisualCenterLocal(*reticle),
            reticle->transform.rotationDegrees,
            rotationStartTransform.scale);
    }
    ShowItemTooltip("Rotation in degrees around the reticle visual center.");

    const mfd::Transform2D scaleStartTransform = reticle->transform;
    if (DragInspectorPair("Scale", reticle->transform.scale.x, reticle->transform.scale.y, 0.01f, 0.05f, 10.0f, "%.3f"))
    {
        reticle->transform.scale.x = std::max(0.05f, reticle->transform.scale.x);
        reticle->transform.scale.y = std::max(0.05f, reticle->transform.scale.y);
        reticle->transform = BuildTransformKeepingLocalPointWorldPosition(
            scaleStartTransform,
            ReticleVisualCenterLocal(*reticle),
            scaleStartTransform.rotationDegrees,
            reticle->transform.scale);
    }
    ShowItemTooltip("Per-axis scale applied to this page reticle instance.");

    ImVec4 stroke = ToImGuiColor(reticle->overrides.color.value_or(mfd::ColorRgba {0, 255, 102, 255}));
    const auto colorInteraction = editor::ui::DrawColorPicker("Stroke", &stroke.x);
    if (colorInteraction.changed)
    {
        ApplyAuthoredColor(reticle->overrides.color, stroke, colorInteraction.beganEdit);
    }
    ShowItemTooltip("Override the template stroke color for this page reticle instance.");

    float thickness = reticle->overrides.thickness.value_or(0.0042f);
    if (DragInspectorFloat("Thickness", thickness, 0.0002f, 0.0005f, 0.05f, "%.4f"))
    {
        reticle->overrides.thickness = std::max(0.0005f, thickness);
    }
    ShowItemTooltip("Override the template stroke thickness for this page reticle instance.");
    }

    if (BeginInspectorSection("section_page_reticle_text", "Text & time overrides", true,
                              sectionForceOpen || layoutState_.focusPageTextOverride))
    {
        DrawPageTextOverrides(*reticle);
    }
}

void EditorApplication::DrawPageTextOverrides(mfd::ReticleGroup& reticle)
{
    auto& selectedId = documentState_.selection.pageTextOverrideId;
    int index = editor::app::FindPageTextOverride(reticle, selectedId);
    if (index < 0) index = editor::app::FindPageTextOverride(reticle, {});
    if (index < 0)
    {
        layoutState_.focusPageTextOverride = false;
        ImGui::TextDisabled("No named text or time primitives.");
        return;
    }
    if (ImGui::BeginCombo("Primitive", reticle.primitives[static_cast<std::size_t>(index)].id.c_str()))
    {
        auto& filter = layoutState_.pageTextOverrideFilter;
        if (ImGui::IsWindowAppearing()) filter.Clear();
        filter.Draw("Search");
        for (std::size_t candidate = 0; candidate < reticle.primitives.size(); ++candidate)
        {
            const auto& primitive = reticle.primitives[candidate];
            if (!editor::app::IsPageTextOverride(primitive) || !filter.PassFilter(primitive.id.c_str())) continue;
            if (ImGui::Selectable(primitive.id.c_str(), candidate == static_cast<std::size_t>(index)))
            {
                index = static_cast<int>(candidate);
                selectedId = primitive.id;
                layoutState_.focusPageTextOverride = true;
            }
        }
        ImGui::EndCombo();
    }
    auto& primitive = reticle.primitives[static_cast<std::size_t>(index)];
    auto* text = std::get_if<mfd::TextGeometry>(&primitive.geometry);
    auto* time = std::get_if<mfd::TimeGeometry>(&primitive.geometry);
    if (layoutState_.focusPageTextOverride)
    {
        ImGui::SetScrollHereY(0.35f);
        ImGui::SetKeyboardFocusHere();
        layoutState_.focusPageTextOverride = false;
    }
    if (text != nullptr)
    {
        const std::string label = "Text##" + primitive.id;
        EditInspectorString(label.c_str(), text->text, index);
        ShowItemTooltip("Override the literal text for this text primitive on the page instance.");
        const std::string alignLabel = "Alignment##" + primitive.id;
        if (ImGui::BeginCombo(alignLabel.c_str(), AlignLabel(text->align)))
        {
            for (const mfd::Align candidate : kSupportedTextAlignments)
            {
                const bool selected = text->align == candidate;
                if (ImGui::Selectable(AlignLabel(candidate), selected) && !selected)
                {
                    PushUndoSnapshot();
                    ApplyPrimitiveTextAlignmentChange(
                        primitive,
                        *text,
                        candidate,
                        MeasurePreviewTextWidthLogical(*text));
                }
                if (selected)
                {
                    ImGui::SetItemDefaultFocus();
                }
            }

            ImGui::EndCombo();
        }
        ShowItemTooltip("Choose whether this text grows left, right, or stays centered around its current anchor.");

        float letterSpacing = text->letterSpacing;
        const std::string spacingLabel = "Letter spacing##" + primitive.id;
        const bool spacingChanged =
            DragInspectorFloat(spacingLabel.c_str(), letterSpacing, 0.0005f, -0.05f, 0.10f, "%.4f");
        ShowItemTooltip("Override the letter spacing for this text primitive on the page instance.");
        if (spacingChanged)
        {
            text->letterSpacing = letterSpacing;
        }
        return;
    }

    if (time != nullptr)
    {
        const std::string formatLabel = "Time format##" + primitive.id;
        EditTimeFormatField(formatLabel,
                            "Override the strftime-style format used by this time primitive. "
                            "Changes apply when the field loses focus and invalid directives are rejected.",
                            *time, index);

        const std::string alignLabel = "Alignment##" + primitive.id;
        if (ImGui::BeginCombo(alignLabel.c_str(), AlignLabel(time->align)))
        {
            for (const mfd::Align candidate : kSupportedTextAlignments)
            {
                const bool selected = time->align == candidate;
                if (ImGui::Selectable(AlignLabel(candidate), selected) && !selected)
                {
                    PushUndoSnapshot();
                    ApplyPrimitiveTextAlignmentChange(
                        primitive,
                        *time,
                        candidate,
                        MeasurePreviewTextWidthLogical(*time));
                }
                if (selected)
                {
                    ImGui::SetItemDefaultFocus();
                }
            }

            ImGui::EndCombo();
        }
        ShowItemTooltip("Choose whether this time display grows left, right, or stays centered around its current anchor.");

        bool utc = time->utc;
        const std::string utcLabel = "UTC##" + primitive.id;
        if (ImGui::Checkbox(utcLabel.c_str(), &utc))
        {
            PushUndoSnapshot();
            time->utc = utc;
        }
        ShowItemTooltip("Render this time primitive in UTC instead of local time.");

        float letterSpacing = time->letterSpacing;
        const std::string spacingLabel = "Letter spacing##" + primitive.id;
        const bool spacingChanged =
            DragInspectorFloat(spacingLabel.c_str(), letterSpacing, 0.0005f, -0.05f, 0.10f, "%.4f");
        ShowItemTooltip("Override the character spacing for this time primitive on the page instance.");
        if (spacingChanged)
        {
            time->letterSpacing = letterSpacing;
        }
    }
}

mfd::Vec2 EditorApplication::PageTitleVisualCenterLocal(const mfd::PageDefinition& page) const
{
    return ReticleVisualCenterLocal(BuildPageTitlePreviewReticle(page));
}

void EditorApplication::DrawSelectedPageTitleInspector()
{
    mfd::PageDefinition* page = ActivePage();
    mfd::PageTitleDisplayDefinition* titleDisplay = SelectedPageTitleDisplay();
    if (page == nullptr || titleDisplay == nullptr)
    {
        ImGui::TextDisabled("No page title selected.");
        return;
    }

    const std::string displayedTitle = mfd::ResolvePageDisplayTitleText(page->name, page->title);
    DrawInspectorHeading("Page title", "Frame and style the generated title chrome.");
    InspectorHelpMarker(
        "Move inside the frame, rotate with the blue handle, scale with the corner handles.\n"
        "Edit the title text from the page inspector.");
    ImGui::Text("Page: %s", page->name.c_str());
    ImGui::TextWrapped("Displayed text: %s", displayedTitle.c_str());
    ImGui::Separator();

    const bool sectionForceOpen = tutorial_->IsCoachVisible();

    bool visible = titleDisplay->visible;
    if (ImGui::Checkbox("Visible", &visible))
    {
        PushUndoSnapshot();
        titleDisplay->visible = visible;
    }
    ShowItemTooltip("Show or hide both the title text and its decoration.");

    if (ImGui::Button("Edit page properties"))
    {
        SelectPage(documentState_.selection.pageIndex, false);
        return;
    }
    ShowItemTooltip("Return to the page inspector to edit the page name and title text.");

    if (BeginInspectorSection("section_title_appearance", "Decoration & color", true, sectionForceOpen))
    {
    const char* currentDecoration = PageTitleDecorationLabel(titleDisplay->decoration);
    const bool decorationComboOpen = ImGui::BeginCombo("Decoration", currentDecoration);
    if (ImGui::IsItemClicked() && tutorial_->MatchesTarget("page_title_decoration"))
    {
        tutorial_->AdvancePhase();
    }
    tutorial_->DrawHalo(
        "page_title_decoration",
        "Open Decoration",
        "Open the title decoration chooser. This inspector is the dedicated place to frame, move, scale, hide, or recolor the Page1 title.");
    if (decorationComboOpen)
    {
        const std::array decorations {
            mfd::PageTitleDecoration::Underline,
            mfd::PageTitleDecoration::Frame,
            mfd::PageTitleDecoration::None};

        for (const mfd::PageTitleDecoration decoration : decorations)
        {
            const bool selected = titleDisplay->decoration == decoration;
            if (ImGui::Selectable(PageTitleDecorationLabel(decoration), selected) && !selected)
            {
                PushUndoSnapshot();
                titleDisplay->decoration = decoration;
                if (page->name == "Page1" &&
                    decoration == mfd::PageTitleDecoration::Frame &&
                    tutorial_->MatchesTarget("page_title_decoration_frame"))
                {
                    tutorial_->CompleteStep();
                }
            }
            if (selected)
            {
                ImGui::SetItemDefaultFocus();
            }
            if (decoration == mfd::PageTitleDecoration::Frame)
            {
                tutorial_->DrawHalo(
                    "page_title_decoration_frame",
                    "Choose Frame",
                    "Frame the Page1 title so the generated chrome becomes a boxed heading. You can still tune its color, line style, and transform afterwards.");
                if (selected &&
                    page->name == "Page1" &&
                    tutorial_->MatchesTarget("page_title_decoration_frame"))
                {
                    tutorial_->CompleteStep();
                }
            }
        }

        ImGui::EndCombo();
    }
    ShowItemTooltip("Choose whether the title is underlined, boxed, or rendered without decoration.");

    ImVec4 color = ToImGuiColor(titleDisplay->color);
    const auto colorInteraction = editor::ui::DrawColorPicker("Color", &color.x);
    if (colorInteraction.changed)
    {
        ApplyAuthoredColor(titleDisplay->color, color, colorInteraction.beganEdit);
    }
    ShowItemTooltip("Shared color applied to the title text and its decoration.");

    ImGui::BeginDisabled(titleDisplay->decoration == mfd::PageTitleDecoration::None);
    const char* currentLineStyle = LineStyleLabel(titleDisplay->lineStyle);
    if (ImGui::BeginCombo("Line style", currentLineStyle))
    {
        const std::array lineStyles {
            mfd::LineStyle::Solid,
            mfd::LineStyle::Dotted,
            mfd::LineStyle::Dashed};

        for (const mfd::LineStyle lineStyle : lineStyles)
        {
            const bool selected = titleDisplay->lineStyle == lineStyle;
            if (ImGui::Selectable(LineStyleLabel(lineStyle), selected) && !selected)
            {
                PushUndoSnapshot();
                titleDisplay->lineStyle = lineStyle;
            }
            if (selected)
            {
                ImGui::SetItemDefaultFocus();
            }
        }

        ImGui::EndCombo();
    }
    ShowItemTooltip("Outline pattern used by the underline or frame.");

    float lineWidth = titleDisplay->lineWidth;
    if (DragInspectorFloat("Line width", lineWidth, 0.0002f, 0.0005f, 0.05f, "%.4f"))
    {
        titleDisplay->lineWidth = std::max(0.0005f, lineWidth);
    }
    ShowItemTooltip("Stroke thickness used by the underline or the frame.");
    ImGui::EndDisabled();
    }

    if (BeginInspectorSection("section_title_transform", "Transform", true, sectionForceOpen))
    {
    const bool positionChanged =
        DragInspectorPair("Position", titleDisplay->transform.position.x, titleDisplay->transform.position.y, 0.01f, -4.0f, 4.0f, "%.3f");
    ShowItemTooltip("Logical page-space anchor of the title chrome.");
    if (positionChanged)
    {
        if (!std::isfinite(titleDisplay->transform.position.x))
        {
            titleDisplay->transform.position.x = 0.0f;
        }
        if (!std::isfinite(titleDisplay->transform.position.y))
        {
            titleDisplay->transform.position.y = 0.0f;
        }
    }

    const mfd::Transform2D rotationStartTransform = titleDisplay->transform;
    if (DragInspectorFloat("Rotation", titleDisplay->transform.rotationDegrees, 0.25f, -360.0f, 360.0f, "%.2f"))
    {
        titleDisplay->transform = BuildTransformKeepingLocalPointWorldPosition(
            rotationStartTransform,
            PageTitleVisualCenterLocal(*page),
            titleDisplay->transform.rotationDegrees,
            rotationStartTransform.scale);
    }
    ShowItemTooltip("Rotation in degrees around the title chrome visual center.");

    const mfd::Transform2D scaleStartTransform = titleDisplay->transform;
    if (DragInspectorPair("Scale", titleDisplay->transform.scale.x, titleDisplay->transform.scale.y, 0.01f, 0.05f, 10.0f, "%.3f"))
    {
        titleDisplay->transform.scale.x = std::max(0.05f, std::abs(titleDisplay->transform.scale.x));
        titleDisplay->transform.scale.y = std::max(0.05f, std::abs(titleDisplay->transform.scale.y));
        titleDisplay->transform = BuildTransformKeepingLocalPointWorldPosition(
            scaleStartTransform,
            PageTitleVisualCenterLocal(*page),
            scaleStartTransform.rotationDegrees,
            titleDisplay->transform.scale);
    }
    ShowItemTooltip("Per-axis scale applied to the generated title chrome.");
    }
}

void EditorApplication::ApplySelectedPageStrobeClipping(mfd::ReticleGroup& reticle,
                                                        const mfd::ReticleClipMode mode,
                                                        std::string primitiveId)
{
    if (primitiveId.empty())
    {
        primitiveId = reticle.clipping.primitiveId;
    }

    if (reticle.clipping.mode == mode && reticle.clipping.primitiveId == primitiveId)
    {
        return;
    }

    PushUndoSnapshot();
    reticle.clipping.mode = mode;
    reticle.clipping.primitiveId = std::move(primitiveId);
    if (mode == mfd::ReticleClipMode::None)
    {
        RebuildStatus("Clipping disabled for page strobe '" + reticle.id + "'.", false);
    }
    else
    {
        RebuildStatus(std::string(ReticleClipModeLabel(mode)) + " enabled on primitive '" +
                          reticle.clipping.primitiveId + "' for page strobe '" + reticle.id + "'.",
                      false);
    }
}

void EditorApplication::DrawSelectedPageStrobeInspector()
{
    mfd::PageDefinition* page = ActivePage();
    mfd::ReticleGroup* reticle = SelectedPageStrobeReticle();
    const mfd::PageStrobeDefinition* strobe = SelectedPageStrobe();
    if (page == nullptr || reticle == nullptr || strobe == nullptr)
    {
        ImGui::TextDisabled("No page strobe selected.");
        return;
    }

    DrawInspectorHeading("Page strobe", "Edit this page-local strobe instance and its display behavior.");
    ImGui::Text("Page: %s", page->name.c_str());
    ImGui::Text("Name: %s", strobe->name.c_str());
    ImGui::Text("Strobe id: %s", reticle->id.c_str());
    if (!reticle->sourceTemplateId.empty())
    {
        ImGui::TextDisabled("Template: %s", reticle->sourceTemplateId.c_str());
    }
    InspectorHelpMarker(
        "Move inside the frame, rotate with the blue handle, scale with the corner handles.\n"
        "Del removes the page strobe, Esc clears the selection. The strobe renders after regular page reticles.");
    ImGui::Separator();

    const bool sectionForceOpen = tutorial_->IsCoachVisible();

    if (!reticle->sourceTemplateId.empty() &&
        documentState_.loaded.document.reticleLibrary.find(reticle->sourceTemplateId) != documentState_.loaded.document.reticleLibrary.end() &&
        ImGui::Button("Edit source template"))
    {
        SelectLibraryReticle(reticle->sourceTemplateId);
        RebuildStatus("Editing template '" + reticle->sourceTemplateId + "' in the reticle studio.", false);
        return;
    }
    if (!reticle->sourceTemplateId.empty() &&
        documentState_.loaded.document.reticleLibrary.find(reticle->sourceTemplateId) != documentState_.loaded.document.reticleLibrary.end())
    {
        ShowItemTooltip("Open the shared template that this page strobe instance was created from.");
        ImGui::SameLine();
    }

    if (BeginInspectorSection("section_strobe_display", "Display & blink", true, sectionForceOpen))
    {
        bool visible = reticle->visible;
        if (ImGui::Checkbox("Visible", &visible))
        {
            PushUndoSnapshot();
            reticle->visible = visible;
        }
        ShowItemTooltip("Toggle whether this page strobe instance is rendered.");

        DrawPageReticleBlinkInspector(*page, *reticle);
    }

    if (BeginInspectorSection("section_strobe_clipping", "Clipping", false, sectionForceOpen))
    {
    const std::vector<ClipPrimitiveOption> clipOptions = CollectClipPrimitiveOptions(*reticle);

    if (clipOptions.empty())
    {
        DisabledTextWrapped("No supported convex primitive with an id is available for clipping.");
        DisabledTextWrapped("Supported mask shapes: triangle, square, rectangle, circle, ellipse.");
    }
    else
    {
        std::string currentClipPrimitiveLabel = reticle->clipping.primitiveId.empty()
                                                    ? std::string {"<select primitive>"}
                                                    : std::string {"<missing primitive>"};
        for (const auto& option : clipOptions)
        {
            if (option.primitiveId == reticle->clipping.primitiveId)
            {
                currentClipPrimitiveLabel = option.label;
                break;
            }
        }

        if (ImGui::BeginCombo("Clip primitive", currentClipPrimitiveLabel.c_str()))
        {
            for (const auto& option : clipOptions)
            {
                const bool selected = option.primitiveId == reticle->clipping.primitiveId;
                if (ImGui::Selectable(option.label.c_str(), selected))
                {
                    ApplySelectedPageStrobeClipping(*reticle, reticle->clipping.mode, option.primitiveId);
                }
                if (selected)
                {
                    ImGui::SetItemDefaultFocus();
                }
            }

            ImGui::EndCombo();
        }
        ShowItemTooltip("Choose which convex primitive erases the inside or the outside toward the page background.");

        const char* currentModeLabel = ReticleClipModeLabel(reticle->clipping.mode);
        if (ImGui::BeginCombo("Clip mode", currentModeLabel))
        {
            const std::array modes {
                mfd::ReticleClipMode::None,
                mfd::ReticleClipMode::Inner,
                mfd::ReticleClipMode::Outer};

            for (const mfd::ReticleClipMode mode : modes)
            {
                const bool selected = reticle->clipping.mode == mode;
                if (ImGui::Selectable(ReticleClipModeLabel(mode), selected))
                {
                    const std::string primitiveId =
                        reticle->clipping.primitiveId.empty() ? clipOptions.front().primitiveId : reticle->clipping.primitiveId;
                    ApplySelectedPageStrobeClipping(*reticle, mode, primitiveId);
                }
                if (selected)
                {
                    ImGui::SetItemDefaultFocus();
                }
            }

            ImGui::EndCombo();
        }
        ShowItemTooltip(
            "Inner clipping erases the inside of the selected shape. Outer clipping erases everything outside it.");

        if (reticle->clipping.mode != mfd::ReticleClipMode::None && mfd::ResolveClipPrimitive(*reticle) == nullptr)
        {
            ImGui::TextColored(ImVec4(1.0f, 0.72f, 0.42f, 1.0f), "The current clip primitive is missing or unsupported.");
        }

        DisabledTextWrapped("The selected primitive erases toward the page background when this strobe is drawn.");
    }
    }

    if (BeginInspectorSection("section_strobe_transform", "Transform & style", true, sectionForceOpen))
    {
    const bool positionChanged = DragInspectorPair("Position", reticle->transform.position.x, reticle->transform.position.y, 0.01f, -1.0f, 1.0f, "%.3f");
    ShowItemTooltip("Logical position of this page strobe on the active page.");
    if (positionChanged)
    {
        reticle->transform.position.x = std::clamp(reticle->transform.position.x, -1.0f, 1.0f);
        reticle->transform.position.y = std::clamp(reticle->transform.position.y, -1.0f, 1.0f);
    }

    const mfd::Transform2D rotationStartTransform = reticle->transform;
    if (DragInspectorFloat("Rotation", reticle->transform.rotationDegrees, 0.25f, -360.0f, 360.0f, "%.2f"))
    {
        reticle->transform = BuildTransformKeepingLocalPointWorldPosition(
            rotationStartTransform,
            ReticleVisualCenterLocal(*reticle),
            reticle->transform.rotationDegrees,
            rotationStartTransform.scale);
    }
    ShowItemTooltip("Rotation in degrees around the strobe visual center.");

    const mfd::Transform2D scaleStartTransform = reticle->transform;
    if (DragInspectorPair("Scale", reticle->transform.scale.x, reticle->transform.scale.y, 0.01f, 0.05f, 10.0f, "%.3f"))
    {
        reticle->transform.scale.x = std::max(0.05f, reticle->transform.scale.x);
        reticle->transform.scale.y = std::max(0.05f, reticle->transform.scale.y);
        reticle->transform = BuildTransformKeepingLocalPointWorldPosition(
            scaleStartTransform,
            ReticleVisualCenterLocal(*reticle),
            scaleStartTransform.rotationDegrees,
            reticle->transform.scale);
    }
    ShowItemTooltip("Per-axis scale applied to this page strobe instance.");

    ImVec4 stroke = ToImGuiColor(reticle->overrides.color.value_or(mfd::ColorRgba {0, 255, 102, 255}));
    const auto colorInteraction = editor::ui::DrawColorPicker("Stroke", &stroke.x);
    if (colorInteraction.changed)
    {
        ApplyAuthoredColor(reticle->overrides.color, stroke, colorInteraction.beganEdit);
    }
    ShowItemTooltip("Override the template stroke color for this page strobe instance.");

    float thickness = reticle->overrides.thickness.value_or(0.0042f);
    if (DragInspectorFloat("Thickness", thickness, 0.0002f, 0.0005f, 0.05f, "%.4f"))
    {
        reticle->overrides.thickness = std::max(0.0005f, thickness);
    }
    ShowItemTooltip("Override the template stroke thickness for this page strobe instance.");
    }

    if (BeginInspectorSection("section_strobe_text", "Text & time overrides", true, sectionForceOpen))
    {
    int unnamedTextPrimitiveIndex = 0;
    int unnamedTimePrimitiveIndex = 0;
    for (int primitiveIndex = 0; primitiveIndex < static_cast<int>(reticle->primitives.size()); ++primitiveIndex)
    {
        auto& primitive = reticle->primitives[static_cast<std::size_t>(primitiveIndex)];
        auto* text = std::get_if<mfd::TextGeometry>(&primitive.geometry);
        auto* time = std::get_if<mfd::TimeGeometry>(&primitive.geometry);
        if (text == nullptr && time == nullptr)
        {
            continue;
        }

        if (text != nullptr)
        {
            const bool hasPrimitiveId = !primitive.id.empty();
            const int fallbackIndex = unnamedTextPrimitiveIndex++;
            const std::string label = hasPrimitiveId ? "Text##strobe_" + primitive.id
                                                     : "Text #" + std::to_string(fallbackIndex) + "##strobe_text_" +
                                                           std::to_string(primitiveIndex);
            EditInspectorString(label.c_str(), text->text, static_cast<int>(primitiveIndex));
            ShowItemTooltip("Override the literal text for this text primitive on the page strobe instance.");

            const std::string alignLabel = hasPrimitiveId ? "Alignment##strobe_" + primitive.id
                                                          : "Alignment #" + std::to_string(fallbackIndex) +
                                                                "##strobe_text_align_" + std::to_string(primitiveIndex);
            if (ImGui::BeginCombo(alignLabel.c_str(), AlignLabel(text->align)))
            {
                for (const mfd::Align candidate : kSupportedTextAlignments)
                {
                    const bool selected = text->align == candidate;
                    if (ImGui::Selectable(AlignLabel(candidate), selected) && !selected)
                    {
                        PushUndoSnapshot();
                        ApplyPrimitiveTextAlignmentChange(
                            primitive,
                            *text,
                            candidate,
                            MeasurePreviewTextWidthLogical(*text));
                    }
                    if (selected)
                    {
                        ImGui::SetItemDefaultFocus();
                    }
                }

                ImGui::EndCombo();
            }
            ShowItemTooltip("Choose whether this text grows left, right, or stays centered around its current anchor.");

            float letterSpacing = text->letterSpacing;
            const std::string spacingLabel = hasPrimitiveId ? "Letter spacing##strobe_" + primitive.id
                                                            : "Letter spacing #" + std::to_string(fallbackIndex) +
                                                                  "##strobe_text_spacing_" + std::to_string(primitiveIndex);
            const bool spacingChanged =
                DragInspectorFloat(spacingLabel.c_str(), letterSpacing, 0.0005f, -0.05f, 0.10f, "%.4f");
            ShowItemTooltip("Override the letter spacing for this text primitive on the page strobe instance.");
            if (spacingChanged)
            {
                text->letterSpacing = letterSpacing;
            }
            continue;
        }

        if (time != nullptr)
        {
            const bool hasPrimitiveId = !primitive.id.empty();
            const int fallbackIndex = unnamedTimePrimitiveIndex++;
            const std::string formatLabel = hasPrimitiveId ? "Time format##strobe_" + primitive.id
                                                           : "Time format #" + std::to_string(fallbackIndex) +
                                                                 "##strobe_time_" + std::to_string(primitiveIndex);
            EditTimeFormatField(formatLabel,
                                "Override the strftime-style format used by this time primitive on the page strobe. "
                                "Changes apply when the field loses focus and invalid directives are rejected.",
                                *time, primitiveIndex);

            const std::string alignLabel = hasPrimitiveId ? "Alignment##strobe_" + primitive.id
                                                          : "Alignment #" + std::to_string(fallbackIndex) +
                                                                "##strobe_time_align_" + std::to_string(primitiveIndex);
            if (ImGui::BeginCombo(alignLabel.c_str(), AlignLabel(time->align)))
            {
                for (const mfd::Align candidate : kSupportedTextAlignments)
                {
                    const bool selected = time->align == candidate;
                    if (ImGui::Selectable(AlignLabel(candidate), selected) && !selected)
                    {
                        PushUndoSnapshot();
                        ApplyPrimitiveTextAlignmentChange(
                            primitive,
                            *time,
                            candidate,
                            MeasurePreviewTextWidthLogical(*time));
                    }
                    if (selected)
                    {
                        ImGui::SetItemDefaultFocus();
                    }
                }

                ImGui::EndCombo();
            }
            ShowItemTooltip("Choose whether this time display grows left, right, or stays centered around its current anchor.");

            bool utc = time->utc;
            const std::string utcLabel = hasPrimitiveId ? "UTC##strobe_" + primitive.id
                                                        : "UTC #" + std::to_string(fallbackIndex) + "##strobe_time_utc_" +
                                                              std::to_string(primitiveIndex);
            if (ImGui::Checkbox(utcLabel.c_str(), &utc))
            {
                PushUndoSnapshot();
                time->utc = utc;
            }
            ShowItemTooltip("Render this time primitive in UTC instead of local time.");

            float letterSpacing = time->letterSpacing;
            const std::string spacingLabel = hasPrimitiveId ? "Letter spacing##strobe_" + primitive.id
                                                            : "Letter spacing #" + std::to_string(fallbackIndex) +
                                                                  "##strobe_time_spacing_" +
                                                                  std::to_string(primitiveIndex);
            const bool spacingChanged =
                DragInspectorFloat(spacingLabel.c_str(), letterSpacing, 0.0005f, -0.05f, 0.10f, "%.4f");
            ShowItemTooltip("Override the character spacing for this time primitive on the page strobe instance.");
            if (spacingChanged)
            {
                time->letterSpacing = letterSpacing;
            }
        }
    }
    }

    if (BeginInspectorSection("section_strobe_behaviour", "Strobe behaviour", true, sectionForceOpen))
    {
        DrawPageStrobeInspector(*page);
    }
}

void EditorApplication::DrawPageReticleBlinkInspector(mfd::PageDefinition& page, mfd::ReticleGroup& reticle)
{
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::TextColored(ImVec4(0.96f, 0.81f, 0.52f, 1.0f), "Blink");
    DisabledTextWrapped("Blink is managed by the page, not by the reticle template.");

    if (page.blinkTypes.empty())
    {
        DisabledTextWrapped("This page has no blink type yet. Add one in the page inspector.");
        return;
    }

    bool blinkEnabled = reticle.blink.enabled;
    if (ImGui::Checkbox("Blink enabled", &blinkEnabled))
    {
        PushUndoSnapshot();
        if (!blinkEnabled)
        {
            reticle.blink = {};
        }
        else
        {
            reticle.blink.enabled = true;
        }

        RefreshPageBlinkStateForEditor(page);
    }
    ShowItemTooltip("Enable or disable blinking for this page reticle instance.");

    if (!reticle.blink.enabled)
    {
        DisabledTextWrapped("Enable blink to use the page default or pick a named page type.");
        return;
    }

    const std::size_t effectiveDefaultIndex = EffectiveDefaultBlinkTypeIndex(page);
    const std::string defaultBlinkName =
        effectiveDefaultIndex == kInvalidBlinkTypeIndex ? std::string {"<none>"} : page.blinkTypes[effectiveDefaultIndex].name;
    const std::string currentSelection =
        reticle.blink.typeName.empty() ? "<page default: " + defaultBlinkName + ">" : reticle.blink.typeName;

    if (ImGui::BeginCombo("Blink type", currentSelection.c_str()))
    {
        const std::string defaultItem = "<page default> - " + defaultBlinkName;
        const bool defaultSelected = reticle.blink.typeName.empty();
        if (ImGui::Selectable(defaultItem.c_str(), defaultSelected) && (!defaultSelected || !reticle.blink.enabled))
        {
            PushUndoSnapshot();
            reticle.blink.enabled = true;
            reticle.blink.typeName.clear();
            reticle.blink.normalizedTypeName.clear();
            RefreshPageBlinkStateForEditor(page);
        }
        if (defaultSelected)
        {
            ImGui::SetItemDefaultFocus();
        }

        for (const auto& blinkType : page.blinkTypes)
        {
            const bool selected = reticle.blink.normalizedTypeName == blinkType.normalizedName;
            const std::string label =
                blinkType.name + " - " + std::to_string(blinkType.durationMs) + " ms";
            if (ImGui::Selectable(label.c_str(), selected) && (!selected || !reticle.blink.enabled))
            {
                PushUndoSnapshot();
                reticle.blink.enabled = true;
                reticle.blink.typeName = blinkType.name;
                reticle.blink.normalizedTypeName = blinkType.normalizedName;
                RefreshPageBlinkStateForEditor(page);
            }
        }

        ImGui::EndCombo();
    }
    ShowItemTooltip("Choose a page-local blink type, or keep using the page default blink.");

    ImGui::TextDisabled("Current effective duration: %u ms", reticle.blink.durationMs);
}

bool EditorApplication::CommitLibraryPrimitiveId(const mfd::ReticleGroup& source, const std::string& requested)
{
    const auto index = static_cast<std::size_t>(documentState_.selection.primitiveIndex);
    if (index >= source.primitives.size()) return false;
    if (requested == source.primitives[index].id) return true;
    auto candidate = documentState_.loaded.document;
    if (!editor::app::RenamePrimitiveInCandidate(candidate, source.id, index, requested))
    {
        RebuildStatus("Primitive ID must be non-empty, unique and within the runtime byte limit.", true);
        return false;
    }

    PushUndoSnapshot();
    if (source.id == documentState_.widgetVisual.templateId && !source.primitives[index].id.empty())
    {
        documentState_.widgetVisual.renames.push_back({source.id, source.primitives[index].id, requested});
    }
    documentState_.loaded.document = std::move(candidate);
    return true;
}

void EditorApplication::RemoveLibraryPrimitive(mfd::ReticleGroup& reticle, const int index)
{
    if (index < 0 || static_cast<std::size_t>(index) >= reticle.primitives.size())
    {
        return;
    }

    if (inspectorStringEdit_ && inspectorStringEdit_->field == InspectorStringField::PrimitiveId)
        inspectorStringEdit_.reset();
    else
        FinishInspectorStringEdit();
    rejectedPrimitiveId_.reset();
    PushUndoSnapshot();
    const int selected = editor::app::EraseTemplatePrimitive(
        documentState_.loaded.document, reticle, index, documentState_.selection.primitiveIndex);
    if (selected >= 0)
    {
        SelectLibraryPrimitive(reticle.id, selected);
    }
    else
    {
        SelectLibraryReticle(reticle.id, false);
    }
}

void EditorApplication::DrawLibraryReticleInspector()
{
    mfd::ReticleGroup* reticle = SelectedLibraryReticle();
    if (reticle == nullptr)
    {
        ImGui::TextDisabled("Select a library reticle.");
        return;
    }

    const ScopedImGuiId scopedId("LibraryReticleInspector");

    DrawInspectorHeading("Library reticle", "Edit a reusable template shared by page instances.");
    const std::string& templateId = reticle->id;
    const auto fileIt = documentState_.files.templateFiles.find(templateId);
    const std::filesystem::path templateFile =
        fileIt == documentState_.files.templateFiles.end() ? std::filesystem::path {} : fileIt->second;
    editor::app::ReticleNameDraftState& nameDraft = workflowState_.reticleNameDraft;
    if (nameDraft.templateId != templateId || nameDraft.templateFile != templateFile)
    {
        nameDraft.templateId = templateId;
        nameDraft.templateFile = templateFile;
        CopyTextBuffer(nameDraft.newId, templateId);
    }

    ImGui::TextDisabled("Template id");
    const bool renameFromEnter =
        ImGui::InputText("##library_template_id",
                        nameDraft.newId.data(),
                        nameDraft.newId.size(),
                        ImGuiInputTextFlags_EnterReturnsTrue);
    ShowItemTooltip("Internal template id used by page references. Press Enter to review a safe global rename.");
    const bool templateIdChanged = !mfd::PageNamesEqual(nameDraft.newId.data(), templateId);
    ImGui::BeginDisabled(!templateIdChanged);
    const bool renameFromButton = ImGui::SmallButton("Review rename...##reticle_template_name_review");
    ImGui::EndDisabled();
    ShowItemTooltip("Review referenced pages, template file changes, and possible collisions.");
    if ((renameFromEnter || renameFromButton) && templateIdChanged)
    {
        OpenReticleRenamePopup(templateId);
        return;
    }
    if (fileIt != documentState_.files.templateFiles.end())
    {
        ImGui::TextDisabled("File: %s", fileIt->second.filename().string().c_str());
    }
    InspectorHelpMarker(
        "Drag this reticle from the library tree to the page preview, or edit it directly in the reticle studio.\n"
        "Ctrl+C / Ctrl+V copies and pastes the template while it stays focused.");

    const bool sectionForceOpen = tutorial_->IsCoachVisible();

    const bool canAddToPage = ActivePage() != nullptr;
    ImGui::BeginDisabled(!canAddToPage);
    if (AccentButton("Add to active page"))
    {
        const bool tutorialAddMatched = tutorial_->MatchesTarget("library_add_to_page");
        const mfd::PageDefinition* page = ActivePage();
        const mfd::Vec2 dropPosition = page == nullptr ? mfd::Vec2 {} : layoutState_.pagePreviewView.center;
        std::string tutorialError;
        if (tutorialAddMatched && !tutorial_->ValidateAddToPage(page, *reticle, tutorialError))
        {
            RebuildStatus(tutorialError, true);
            ImGui::EndDisabled();
            return;
        }
        if (CreatePageReticleInstanceFromTemplate(reticle->id, dropPosition) && tutorialAddMatched)
        {
            if (const mfd::ReticleGroup* createdReticle = SelectedPageReticle(); createdReticle != nullptr)
            {
                tutorial_->SetTrackedReticleId(createdReticle->id);
            }
            tutorial_->CompleteStep();
        }
    }
    ImGui::EndDisabled();
    ShowItemTooltip("Instantiate this template on the active page at the current editor camera center.");
    tutorial_->DrawHalo(
        "library_add_to_page",
        "Click Add to active page",
        tutorial_->LibraryAddToPageHaloReason());

    // Shared-template actions use the same inline icon language as the library tree row.
    ImGui::SameLine();
    if (IconButton("##lib_copy", EditorIcon::Copy, "Copy this shared reticle template (Ctrl+C)."))
    {
        CopySelectedLibraryReticle();
    }
    ImGui::SameLine();
    if (IconButton("##lib_paste", EditorIcon::Paste, "Paste the copied template as one new library entry (Ctrl+V).", clipboardState_.libraryReticleClipboard.has_value()))
    {
        PasteCopiedLibraryReticle();
        return;
    }
    ImGui::SameLine();
    if (IconButton("##lib_rename", EditorIcon::Rename, "Rename this template globally across the asset tree and every page."))
    {
        OpenReticleRenamePopup(reticle->id);
        return;
    }
    ImGui::SameLine();
    if (IconButton("##lib_duplicate", EditorIcon::Duplicate, "Duplicate this template under a new id."))
    {
        OpenDuplicateLibraryReticlePopup();
        return;
    }
    ImGui::SameLine();
    if (IconButton("##lib_delete", EditorIcon::Delete, "Delete this template from the shared library."))
    {
        DeleteSelectedLibraryReticle();
        return;
    }
    InspectorHelpMarker(
        "Copy / paste (Ctrl+C / Ctrl+V), pencil renames globally, duplicate clones under a new id, trash deletes from the library.");

    if (BeginInspectorSection("section_library_reticle_defaults", "Default appearance", true, sectionForceOpen))
    {
    {
        bool visible = reticle->visible;
        if (ImGui::Checkbox("Visible", &visible))
        {
            PushUndoSnapshot();
            reticle->visible = visible;
        }
        ShowItemTooltip("Toggle whether this template is visible by default.");
    }

    {
        bool drawOnTop = reticle->drawOnTop;
        if (ImGui::Checkbox("Draw on top", &drawOnTop))
        {
            PushUndoSnapshot();
            reticle->drawOnTop = drawOnTop;
        }
        ShowItemTooltip("Default draw tier used when this template is instantiated on a page.");
    }

    DragInspectorPair("Position", reticle->transform.position.x, reticle->transform.position.y, 0.01f, -1.0f, 1.0f, "%.3f");
    ShowItemTooltip("Default logical position inside the reticle template.");

    DragInspectorFloat("Rotation", reticle->transform.rotationDegrees, 0.25f, -360.0f, 360.0f, "%.2f");
    ShowItemTooltip("Default template rotation in degrees.");

    if (DragInspectorPair("Scale", reticle->transform.scale.x, reticle->transform.scale.y, 0.01f, 0.05f, 10.0f, "%.3f"))
    {
        reticle->transform.scale.x = std::max(0.05f, reticle->transform.scale.x);
        reticle->transform.scale.y = std::max(0.05f, reticle->transform.scale.y);
    }
    ShowItemTooltip("Default per-axis scale applied to this template.");

    ImVec4 stroke = ToImGuiColor(reticle->overrides.color.value_or(mfd::ColorRgba {0, 255, 102, 255}));
    const auto colorInteraction = editor::ui::DrawColorPicker("Default stroke", &stroke.x);
    if (colorInteraction.changed)
    {
        ApplyAuthoredColor(reticle->overrides.color, stroke, colorInteraction.beganEdit);
    }
    ShowItemTooltip("Default stroke color inherited by page instances unless they override it.");

    float thickness = reticle->overrides.thickness.value_or(0.0042f);
    if (DragInspectorFloat("Default thickness", thickness, 0.0002f, 0.0005f, 0.05f, "%.4f"))
    {
        reticle->overrides.thickness = std::max(0.0005f, thickness);
    }
    ShowItemTooltip("Default stroke thickness inherited by page instances unless they override it.");

    if (ReticleHasFillCapablePrimitive(*reticle))
    {
        const mfd::ColorRgba fallbackFillColor =
            VisibleFillColorFromStroke(reticle->overrides.color.value_or(mfd::PrimitiveStyle {}.color));
        ImVec4 fill = ToImGuiColor(reticle->overrides.fillColor.value_or(fallbackFillColor));
        const auto fillInteraction = editor::ui::DrawColorPicker("Default fill", &fill.x);
        if (fillInteraction.changed)
        {
            ApplyAuthoredColor(reticle->overrides.fillColor, fill, fillInteraction.beganEdit);
        }
        ShowItemTooltip("Default fill color inherited by fill-capable primitives unless they override it locally.");

        bool filled = reticle->overrides.filled.value_or(false);
        if (ImGui::Checkbox("Default filled", &filled))
        {
            PushUndoSnapshot();
            reticle->overrides.filled = filled;
            SeedReticleFillOverrideIfNeeded(
                reticle->overrides,
                reticle->overrides.color.value_or(mfd::PrimitiveStyle {}.color));
        }
        ShowItemTooltip("Default filled state inherited by fill-capable primitives unless they override it locally.");
    }

    }

    if (BeginInspectorSection("section_library_reticle_primitives", "Primitives", true, sectionForceOpen))
    {
    InspectorHelpMarker("Click a primitive below or directly in the studio preview to focus and edit it.");

    ImGui::BeginChild("PrimitiveCatalog", ImVec2(0.0f, 210.0f), true);
    std::optional<int> removeIndex;
    if (ImGui::BeginTable("##primitive_rows", 2, ImGuiTableFlags_SizingStretchProp))
    {
        ImGui::TableSetupColumn("Primitive", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Delete", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFrameHeight());
        for (int index = 0; index < static_cast<int>(reticle->primitives.size()); ++index)
        {
            const auto& primitive = reticle->primitives[static_cast<std::size_t>(index)];
            const bool selected = documentState_.selection.kind == SelectionKind::LibraryPrimitive &&
                                  documentState_.selection.primitiveIndex == index;
            const auto type = PrimitiveTypeLabel(primitive.type);
            const std::string name = primitive.id.empty() ? type : primitive.id;
            const std::string header = std::to_string(index + 1) + ". " + name + " [" + type + "]";
            ImGui::PushID(index);
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            if (ImGui::Selectable(header.c_str(), selected, 0, ImVec2(0, ImGui::GetFrameHeight())))
            {
                SelectLibraryPrimitive(reticle->id, index);
            }
            ShowItemTooltip("Click to focus this primitive in the inspector and the reticle studio.");
            ImGui::TableSetColumnIndex(1);
            const std::string tooltip = "Delete " + name + " from this reticle.";
            if (IconButton("##delete_primitive", EditorIcon::Delete, tooltip.c_str()))
            {
                removeIndex = index;
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    ImGui::EndChild();
    if (removeIndex)
    {
        RemoveLibraryPrimitive(*reticle, *removeIndex);
    }

    const bool hasSelectedPrimitive = documentState_.selection.kind == SelectionKind::LibraryPrimitive &&
                                      documentState_.selection.libraryReticleId == reticle->id &&
                                      SelectedLibraryPrimitive() != nullptr;
    ImGui::BeginDisabled(!hasSelectedPrimitive);
    if (AccentButton("Copy selected primitive"))
    {
        CopySelectedLibraryPrimitive();
    }
    ShowItemTooltip("Copy the focused primitive into the reticle-studio clipboard.");
    ImGui::EndDisabled();

    ImGui::SameLine();
    ImGui::BeginDisabled(!clipboardState_.libraryPrimitiveClipboard.has_value());
    if (ImGui::Button("Paste copied primitive"))
    {
        PasteCopiedLibraryPrimitive();
    }
    ShowItemTooltip("Paste the copied primitive into this reticle template.");
    ImGui::EndDisabled();

    if (hasSelectedPrimitive || clipboardState_.libraryPrimitiveClipboard.has_value())
    {
        ImGui::TextDisabled("Primitive shortcuts: Ctrl+C / Ctrl+V");
    }

    if (ImGui::BeginCombo("Add primitive", PrimitiveTypeLabel(kPrimitiveTypes[static_cast<std::size_t>(workflowState_.newLibraryReticleDraft.primitiveTypeIndex)]).c_str()))
    {
        for (int index = 0; index < static_cast<int>(kPrimitiveTypes.size()); ++index)
        {
            if (ImGui::Selectable(PrimitiveTypeLabel(kPrimitiveTypes[static_cast<std::size_t>(index)]).c_str(),
                                  workflowState_.newLibraryReticleDraft.primitiveTypeIndex == index))
            {
                workflowState_.newLibraryReticleDraft.primitiveTypeIndex = index;
            }
        }
        ImGui::EndCombo();
    }
    ShowItemTooltip("Choose the primitive type that will be appended to this reticle.");

    if (AccentButton("Append primitive"))
    {
        const bool tutorialAppendMatched = tutorial_->MatchesTarget("library_append_primitive");
        const mfd::PrimitiveType primitiveType =
            kPrimitiveTypes[static_cast<std::size_t>(workflowState_.newLibraryReticleDraft.primitiveTypeIndex)];
        if (tutorialAppendMatched)
        {
            std::string tutorialError;
            if (!tutorial_->ValidateAppendPrimitive(*reticle, primitiveType, tutorialError))
            {
                RebuildStatus(tutorialError, true);
                return;
            }
        }

        PushUndoSnapshot();
        mfd::ReticleGroup seed = MakePrimitiveReticle("seed", primitiveType);
        mfd::Primitive primitive = seed.primitives.front();
        primitive.id = editor::app::NextLibraryPrimitiveId(*reticle);
        editor::app::InitializeExternalStreamIdentifier(primitive, reticle->id);
        if (tutorialAppendMatched)
        {
            tutorial_->ConfigureAppendedPrimitive(primitive);
        }
        reticle->primitives.push_back(std::move(primitive));
        SelectLibraryPrimitive(reticle->id, static_cast<int>(reticle->primitives.size()) - 1);
        if (tutorialAppendMatched)
        {
            tutorial_->CompleteStep();
        }
    }
    ShowItemTooltip("Append a new primitive of the selected type to this reticle.");
    tutorial_->DrawHalo(
        "library_append_primitive",
        "Click Append primitive",
        tutorial_->LibraryAppendPrimitiveHaloReason());

    }
}

void EditorApplication::RecordInspectorDrag(const char* label, bool changed)
{
    ImGui::PushID(label);
    const ImGuiID key = ImGui::GetID("##undo_recorded");
    ImGui::PopID();
    ImGuiStorage* storage = ImGui::GetStateStorage();
    if (ImGui::IsItemActivated()) storage->SetBool(key, false);
    if (changed && !storage->GetBool(key))
    {
        PushUndoSnapshot();
        storage->SetBool(key, true);
    }
    if (!ImGui::IsItemActive()) storage->SetBool(key, false);
}

bool EditorApplication::DragInspectorFloat(const char* label, float& value, float speed,
                                          float minimum, float maximum, const char* format)
{
    float next = value;
    const bool changed = ImGui::DragFloat(label, &next, speed, minimum, maximum, format) && next != value;
    RecordInspectorDrag(label, changed);
    if (changed) value = next;
    return changed;
}

bool EditorApplication::DragInspectorPair(const char* label, float& x, float& y, float speed,
                                         float minimum, float maximum, const char* format)
{
    float next[] = {x, y};
    const bool changed = ImGui::DragFloat2(label, next, speed, minimum, maximum, format) &&
                         (x != next[0] || y != next[1]);
    RecordInspectorDrag(label, changed);
    if (changed)
    {
        x = next[0];
        y = next[1];
    }
    return changed;
}

void EditorApplication::EditPointArrayField(const char* const label, mfd::Vec2& value)
{
    DragInspectorPair(label, value.x, value.y, 0.01f, -1.0f, 1.0f, "%.3f");
}

void EditorApplication::DrawLibraryPrimitiveInspector()
{
    mfd::ReticleGroup* reticle = SelectedLibraryReticle();
    mfd::Primitive* primitive = SelectedLibraryPrimitive();
    if (reticle == nullptr || primitive == nullptr)
    {
        DisabledTextWrapped("Select a primitive inside a library reticle.");
        return;
    }

    const editor::app::PrimitiveInspectorScope scope(documentState_.windowFile, reticle->id,
                                                    documentState_.selection.primitiveIndex);
    const bool tutorialExposedPrimitiveSelected =
        tutorial_->IsExposedPrimitiveTutorialSelection(documentState_.selection.libraryReticleId, primitive->id);
    const bool tutorialAlternativeStrobeLabelSelected =
        tutorial_->IsAlternativeStrobeLabelSelection(documentState_.selection.libraryReticleId, primitive->id);

    const bool sectionForceOpen = tutorial_->IsCoachVisible();

    DrawInspectorHeading("Primitive", "Edit the selected shape in the reticle studio.");
    if (AccentButton("Copy primitive"))
    {
        CopySelectedLibraryPrimitive();
    }
    ShowItemTooltip("Copy this primitive into the reticle-studio clipboard.");

    ImGui::SameLine();
    ImGui::BeginDisabled(!clipboardState_.libraryPrimitiveClipboard.has_value());
    if (ImGui::Button("Paste copied primitive"))
    {
        PasteCopiedLibraryPrimitive();
        ImGui::EndDisabled();
        return;
    }
    ShowItemTooltip("Paste the copied primitive into the current reticle template.");
    ImGui::EndDisabled();
    InspectorHelpMarker(
        "Ctrl+C / Ctrl+V copies and pastes this primitive.\n"
        "In the studio: the green handle moves the primitive, the orange handles edit its geometry.");

    const ImGuiID field = ImGui::GetID("Primitive id");
    if (rejectedPrimitiveId_ && (rejectedPrimitiveId_->field != field || rejectedPrimitiveId_->original != primitive->id))
    {
        rejectedPrimitiveId_.reset();
    }
    std::string requestedId = rejectedPrimitiveId_ ? rejectedPrimitiveId_->requested : primitive->id;
    const bool enteredId = ImGui::InputText("Primitive id", &requestedId, ImGuiInputTextFlags_EnterReturnsTrue);
    const bool cancelled = ImGui::IsItemDeactivated() && ImGui::IsKeyPressed(ImGuiKey_Escape, false);
    if (cancelled)
    {
        rejectedPrimitiveId_.reset();
        inspectorStringEdit_.reset();
    }
    else if (ImGui::IsItemEdited() || ImGui::IsItemActive() || enteredId || ImGui::IsItemDeactivatedAfterEdit())
    {
        if (requestedId != primitive->id)
        {
            inspectorStringEdit_ = InspectorStringEdit {documentState_.selection, documentState_.selection.primitiveIndex,
                primitive->id, requestedId, ImGui::GetItemRectMin(), ImGui::GetItemRectMax(),
                InspectorStringField::PrimitiveId, field};
            if ((enteredId || ImGui::IsItemDeactivatedAfterEdit()) && FinishInspectorStringEdit()) return;
        }
        else if (inspectorStringEdit_ && inspectorStringEdit_->item == field)
        {
            inspectorStringEdit_.reset();
        }
    }
    ShowItemTooltip("Enter a unique primitive identifier. Press Enter or leave the field to apply.");
    if (rejectedPrimitiveId_)
    {
        ImGui::TextWrapped("Enter a unique, non-empty primitive ID within the runtime byte limit.");
    }

    ImGui::TextDisabled("Type: %s", PrimitiveTypeLabel(primitive->type).c_str());

    if (BeginInspectorSection("section_primitive_behaviour", "Visibility & generated API", true, sectionForceOpen))
    {
    {
        bool visible = primitive->style.visible;
        if (ImGui::Checkbox("Visible", &visible))
        {
            PushUndoSnapshot();
            primitive->style.visible = visible;
        }
        ShowItemTooltip("Toggle whether this primitive is rendered inside the template.");
    }

    {
        bool exposed = primitive->exposed;
        if (ImGui::Checkbox("Exposed", &exposed))
        {
            PushUndoSnapshot();
            primitive->exposed = exposed;

            if (exposed && tutorial_->MatchesTarget("primitive_exposed_checkbox") && tutorialExposedPrimitiveSelected)
            {
                tutorial_->OnPrimitiveExposed();
            }
        }
        ShowItemTooltip("Expose this primitive through the generated client API so runtime code can drive it directly.");
        if (tutorialExposedPrimitiveSelected)
        {
            tutorial_->DrawHalo(
                "primitive_exposed_checkbox",
                "Enable Exposed",
                tutorialAlternativeStrobeLabelSelected
                    ? "Expose the aircraft label so the generated API can mutate one primitive on the active Page1 strobe."
                    : "Expose the fill rectangle so the generated API can animate the progress bar without raw ids.");
        }
    }

    {
        bool rotationSensitive = primitive->reticleRotationSensitive;
        if (ImGui::Checkbox("Affected by reticle rotation", &rotationSensitive))
        {
            PushUndoSnapshot();
            primitive->reticleRotationSensitive = rotationSensitive;

            if (!rotationSensitive &&
                tutorial_->MatchesTarget("primitive_reticle_rotation_checkbox") &&
                tutorial_->IsAlternativeStrobeLabelSelection(documentState_.selection.libraryReticleId, primitive->id))
            {
                tutorial_->AdvancePhase();
            }
        }
        ShowItemTooltip(
            "When disabled, parent page-reticle or strobe rotation no longer rotates this primitive. "
            "Explicit primitive rotation still applies.");
        if (tutorial_->IsAlternativeStrobeLabelSelection(documentState_.selection.libraryReticleId, primitive->id))
        {
            tutorial_->DrawHalo(
                "primitive_reticle_rotation_checkbox",
                "Disable reticle rotation inheritance",
                "Keep the aircraft label upright even when the alternative Page1 strobe rotates.");
        }
    }

    {
        bool scaleSensitive = primitive->reticleScaleSensitive;
        if (ImGui::Checkbox("Affected by reticle scale", &scaleSensitive))
        {
            PushUndoSnapshot();
            primitive->reticleScaleSensitive = scaleSensitive;

            if (!scaleSensitive &&
                tutorial_->MatchesTarget("primitive_reticle_scale_checkbox") &&
                tutorial_->IsAlternativeStrobeLabelSelection(documentState_.selection.libraryReticleId, primitive->id))
            {
                tutorial_->CompleteStep();
            }
        }
        ShowItemTooltip(
            "When disabled, parent page-reticle or strobe scaling no longer scales this primitive. "
            "Explicit primitive scale still applies.");
        if (tutorial_->IsAlternativeStrobeLabelSelection(documentState_.selection.libraryReticleId, primitive->id))
        {
            tutorial_->DrawHalo(
                "primitive_reticle_scale_checkbox",
                "Disable reticle scale inheritance",
                "Keep the aircraft label size stable even when the alternative Page1 strobe scales.");
        }
    }
    }

    if (BeginInspectorSection("section_primitive_transform", "Transform", true, sectionForceOpen))
    {
    DragInspectorPair("Position", primitive->transform.position.x, primitive->transform.position.y, 0.01f, -1.0f, 1.0f, "%.3f");
    ShowItemTooltip("Logical position of this primitive inside the reticle template.");

    DragInspectorFloat("Rotation", primitive->transform.rotationDegrees, 0.25f, -360.0f, 360.0f, "%.2f");
    ShowItemTooltip("Primitive rotation in degrees.");

    if (DragInspectorPair("Scale", primitive->transform.scale.x, primitive->transform.scale.y, 0.01f, 0.05f, 10.0f, "%.3f"))
    {
        primitive->transform.scale.x = std::max(0.05f, primitive->transform.scale.x);
        primitive->transform.scale.y = std::max(0.05f, primitive->transform.scale.y);
    }
    ShowItemTooltip("Per-axis scale applied to this primitive.");
    }

    if (BeginInspectorSection("section_primitive_appearance", "Stroke & fill", true, sectionForceOpen))
    {
    ImVec4 stroke = ToImGuiColor(primitive->style.color);
    const auto colorInteraction = editor::ui::DrawColorPicker("Stroke", &stroke.x);
    if (colorInteraction.changed)
    {
        ApplyAuthoredColor(primitive->style.color, stroke, colorInteraction.beganEdit);
    }
    ShowItemTooltip("Stroke color used to render this primitive.");

    // One thickness editor per primitive: the decorations stay inside the glyph-stroke branch so a time
    // primitive never reaches the generic field below.
    if (const bool* glyphStroke = editor::app::FindGlyphStrokeFlag(*primitive))
    {
        EditGlyphStroke(*reticle, *primitive, *glyphStroke);
        if (const auto* textStyle = std::get_if<mfd::TextGeometry>(&primitive->geometry))
        {
            EditTextDecoration(*reticle, textStyle->decoration);
            if (!textStyle->useStrokeThickness && mfd::HasTextDecoration(textStyle->decoration))
            {
                EditTextStrokeThickness(*reticle, *primitive, false);
            }
        }
    }
    else
    {
        if (DragInspectorFloat("Thickness", primitive->style.thickness, 0.0002f, 0.0005f, 0.05f, "%.4f"))
        {
            primitive->style.thickness = std::max(0.0005f, primitive->style.thickness);
        }
        ShowItemTooltip("Stroke thickness used by this primitive.");
    }

    if (SupportsPrimitiveLineStyle(primitive->type))
    {
        if (ImGui::BeginCombo("Line style", LineStyleLabel(primitive->style.lineStyle)))
        {
            constexpr std::array<mfd::LineStyle, 3> kLineStyles {{
                mfd::LineStyle::Solid,
                mfd::LineStyle::Dotted,
                mfd::LineStyle::Dashed}};
            for (const mfd::LineStyle candidate : kLineStyles)
            {
                const bool selected = primitive->style.lineStyle == candidate;
                if (ImGui::Selectable(LineStyleLabel(candidate), selected) && !selected)
                {
                    PushUndoSnapshot();
                    primitive->style.lineStyle = candidate;
                }
                if (selected)
                {
                    ImGui::SetItemDefaultFocus();
                }
            }
            ImGui::EndCombo();
        }
        ShowItemTooltip("Choose whether this primitive outline is solid, dotted, or dashed.");
    }

    if (mfd::SupportsFilledPrimitive(*primitive))
    {
        const bool fillColorOverridden = reticle->overrides.fillColor.has_value();
        const bool filledStateOverridden = reticle->overrides.filled.has_value();
        if (fillColorOverridden || filledStateOverridden)
        {
            const mfd::PrimitiveStyle effectiveStyle = mfd::MergeStyle(primitive->style, reticle->overrides);
            ImGui::Spacing();
            ImGui::TextDisabled("Effective fill preview");
            if (fillColorOverridden)
            {
                char fillColorCaption[80] {};
                std::snprintf(fillColorCaption,
                              sizeof(fillColorCaption),
                              "Fill color comes from the reticle default: #%02X%02X%02X%02X",
                              effectiveStyle.fillColor.r,
                              effectiveStyle.fillColor.g,
                              effectiveStyle.fillColor.b,
                              effectiveStyle.fillColor.a);
                DisabledTextWrapped(fillColorCaption);
            }
            if (filledStateOverridden)
            {
                char filledStateCaption[80] {};
                std::snprintf(filledStateCaption,
                              sizeof(filledStateCaption),
                              "Filled state comes from the reticle default: %s",
                              effectiveStyle.filled ? "enabled" : "disabled");
                DisabledTextWrapped(filledStateCaption);
            }
            DisabledTextWrapped("Edit the reticle Default fill / Default filled controls to change this preview.");
        }

        ImGui::BeginDisabled(fillColorOverridden);
        ImVec4 fill = ToImGuiColor(primitive->style.fillColor);
        const auto fillInteraction = editor::ui::DrawColorPicker(fillColorOverridden ? "Local fill" : "Fill", &fill.x);
        if (fillInteraction.changed)
        {
            ApplyAuthoredColor(primitive->style.fillColor, fill, fillInteraction.beganEdit);
        }
        if (tutorialExposedPrimitiveSelected && !fillColorOverridden)
        {
            tutorial_->OnFillColorInteraction(primitive->exposed, fillInteraction.selected,
                                               fillInteraction.popupOpened, fillInteraction.popupVisible);
            tutorial_->DrawHalo("primitive_fill_color", "Choose a fill color",
                                "Open the current fill color button, choose Yellow on the right, explore RGBA and alpha, then click outside to close. Changes apply immediately.");
        }
        ImGui::EndDisabled();
        ShowItemTooltip(fillColorOverridden
                            ? "This primitive fill color is masked by the reticle default fill color."
                            : "Fill color used when this primitive supports filled rendering.");

        ImGui::BeginDisabled(filledStateOverridden);
        bool filled = primitive->style.filled;
        if (ImGui::Checkbox(filledStateOverridden ? "Local filled" : "Filled", &filled))
        {
            PushUndoSnapshot();
            primitive->style.filled = filled;
            SeedPrimitiveFillColorIfNeeded(primitive->style);
        }
        ImGui::EndDisabled();
        ShowItemTooltip(filledStateOverridden
                            ? "This primitive filled state is masked by the reticle default filled state."
                            : "Toggle filled rendering for primitives that support it.");
    }
    }

    if (BeginInspectorSection("section_primitive_geometry", "Geometry", true, sectionForceOpen))
    {
    if (auto* text = std::get_if<mfd::TextGeometry>(&primitive->geometry))
    {
        EditInspectorString("Text", text->text, documentState_.selection.primitiveIndex);
        ShowItemTooltip("Literal text displayed by this text primitive.");

        const bool alignmentComboOpen = ImGui::BeginCombo("Alignment", AlignLabel(text->align));
        if (ImGui::IsItemClicked() && tutorial_->MatchesTarget("primitive_alignment"))
        {
            tutorial_->AdvancePhase();
        }
        if (alignmentComboOpen)
        {
            for (const mfd::Align candidate : kSupportedTextAlignments)
            {
                const bool selected = text->align == candidate;
                if (ImGui::Selectable(AlignLabel(candidate), selected))
                {
                    if (!selected)
                    {
                        PushUndoSnapshot();
                        ApplyPrimitiveTextAlignmentChange(
                            *primitive,
                            *text,
                            candidate,
                            MeasurePreviewTextWidthLogical(*text));
                    }

                    if (candidate == mfd::Align::Right &&
                        tutorial_->MatchesTarget("primitive_alignment_right") &&
                        tutorialAlternativeStrobeLabelSelected)
                    {
                        tutorial_->CompleteStep();
                    }
                }
                if (selected)
                {
                    ImGui::SetItemDefaultFocus();
                }
                if (candidate == mfd::Align::Right && tutorialAlternativeStrobeLabelSelected)
                {
                    tutorial_->DrawHalo(
                        "primitive_alignment_right",
                        "Choose Right",
                        "Keep the aircraft label anchored near the triangle while longer captions grow to the left.");
                }
            }
            ImGui::EndCombo();
        }
        ShowItemTooltip("Choose whether this text grows left, right, or stays centered around its current anchor.");
        if (tutorialAlternativeStrobeLabelSelected)
        {
            tutorial_->DrawHalo(
                "primitive_alignment",
                "Open Alignment",
                "Choose the aircraft label alignment before the next transform-related tutorial steps.");
        }

        DragInspectorFloat("Font size", text->fontSize, 0.002f, 0.01f, 0.25f, "%.4f");
        ShowItemTooltip("Logical font size used for this text primitive.");
        DragInspectorFloat("Letter spacing", text->letterSpacing, 0.0005f, -0.05f, 0.10f, "%.4f");
        ShowItemTooltip("Additional spacing inserted between letters.");
        return;
    }

    if (auto* time = std::get_if<mfd::TimeGeometry>(&primitive->geometry))
    {
        EditTimeFormatField("Format",
                            "strftime-style format string used by this time primitive. "
                            "Changes apply when the field loses focus and invalid directives are rejected.",
                            *time, documentState_.selection.primitiveIndex);

        if (ImGui::BeginCombo("Alignment", AlignLabel(time->align)))
        {
            for (const mfd::Align candidate : kSupportedTextAlignments)
            {
                const bool selected = time->align == candidate;
                if (ImGui::Selectable(AlignLabel(candidate), selected) && !selected)
                {
                    PushUndoSnapshot();
                    ApplyPrimitiveTextAlignmentChange(
                        *primitive,
                        *time,
                        candidate,
                        MeasurePreviewTextWidthLogical(*time));
                }
                if (selected)
                {
                    ImGui::SetItemDefaultFocus();
                }
            }
            ImGui::EndCombo();
        }
        ShowItemTooltip("Choose whether this time display grows left, right, or stays centered around its current anchor.");

        bool utc = time->utc;
        if (ImGui::Checkbox("UTC", &utc))
        {
            PushUndoSnapshot();
            time->utc = utc;
        }
        ShowItemTooltip("Render the time in UTC instead of local time.");

        DragInspectorFloat("Font size", time->fontSize, 0.002f, 0.01f, 0.25f, "%.4f");
        ShowItemTooltip("Logical font size used for this time primitive.");
        DragInspectorFloat("Letter spacing", time->letterSpacing, 0.0005f, -0.05f, 0.10f, "%.4f");
        ShowItemTooltip("Additional spacing inserted between characters.");
        return;
    }

    if (auto* line = std::get_if<mfd::LineGeometry>(&primitive->geometry))
    {
        ImGui::Checkbox("Show endpoint markers", &layoutState_.showLineEndpointMarkers);
        ShowItemTooltip("Show 1 = Start and 2 = End on the selected line when gizmos are visible.");
        EditPointArrayField("1 - Start", line->start);
        EditPointArrayField("2 - End", line->end);
        return;
    }

    if (auto* circle = std::get_if<mfd::CircleGeometry>(&primitive->geometry))
    {
        if (DragInspectorFloat("Radius", circle->radius, 0.002f, 0.001f, 1.0f, "%.4f"))
        {
            circle->radius = std::max(0.001f, circle->radius);
        }
        ShowItemTooltip("Circle radius in logical units.");
        return;
    }

    if (auto* ring = std::get_if<mfd::RingGeometry>(&primitive->geometry))
    {
        if (DragInspectorFloat("Inner radius", ring->innerRadius, 0.002f, 0.001f, 1.0f, "%.4f"))
        {
            ring->innerRadius = std::clamp(ring->innerRadius, 0.001f, std::max(0.001f, ring->outerRadius - 0.001f));
        }
        ShowItemTooltip("Inner radius of the ring in logical units.");

        if (DragInspectorFloat("Outer radius", ring->outerRadius, 0.002f, 0.001f, 1.0f, "%.4f"))
        {
            ring->outerRadius = std::max(ring->innerRadius + 0.001f, ring->outerRadius);
        }
        ShowItemTooltip("Outer radius of the ring in logical units.");

        if (ImGui::DragInt("Segments", &ring->segments, 1.0f, 8, 256))
        {
            if (ImGui::IsItemActivated())
            {
                PushUndoSnapshot();
            }
            ring->segments = std::clamp(ring->segments, 8, 256);
        }
        ShowItemTooltip("Number of segments used to approximate the ring circles.");
        return;
    }

    if (auto* rectangle = std::get_if<mfd::RectangleGeometry>(&primitive->geometry))
    {
        if (DragInspectorPair("Size", rectangle->width, rectangle->height, 0.002f, 0.001f, 1.0f, "%.4f"))
        {
            rectangle->width = std::max(0.001f, rectangle->width);
            rectangle->height = std::max(0.001f, rectangle->height);
        }
        ShowItemTooltip("Rectangle width and height in logical units.");
        return;
    }

    if (auto* ellipse = std::get_if<mfd::EllipseGeometry>(&primitive->geometry))
    {
        if (DragInspectorPair("Size", ellipse->width, ellipse->height, 0.002f, 0.001f, 1.0f, "%.4f"))
        {
            ellipse->width = std::max(0.001f, ellipse->width);
            ellipse->height = std::max(0.001f, ellipse->height);
        }
        ShowItemTooltip("Ellipse width and height in logical units.");
        return;
    }

    if (auto* square = std::get_if<mfd::SquareGeometry>(&primitive->geometry))
    {
        // A square is uniform: a single side dimension drives both width and height
        // so the shape can never be deformed into a rectangle.
        float side = std::max(square->width, square->height);
        if (DragInspectorFloat("Size", side, 0.002f, 0.001f, 1.0f, "%.4f"))
        {
            side = std::max(0.001f, side);
            square->width = side;
            square->height = side;
        }
        ShowItemTooltip("Square side length in logical units (width and height stay equal).");
        return;
    }

    if (auto* diamond = std::get_if<mfd::DiamondGeometry>(&primitive->geometry))
    {
        if (DragInspectorPair("Size", diamond->width, diamond->height, 0.002f, 0.001f, 1.0f, "%.4f"))
        {
            diamond->width = std::max(0.001f, diamond->width);
            diamond->height = std::max(0.001f, diamond->height);
        }
        ShowItemTooltip("Diamond width and height in logical units.");
        return;
    }

    if (auto* triangle = std::get_if<mfd::TriangleGeometry>(&primitive->geometry))
    {
        EditPointArrayField("Point A", triangle->points[0]);
        EditPointArrayField("Point B", triangle->points[1]);
        EditPointArrayField("Point C", triangle->points[2]);
        return;
    }

    if (auto* polyline = std::get_if<mfd::PolylineGeometry>(&primitive->geometry))
    {
        bool closed = polyline->closed;
        if (ImGui::Checkbox("Closed", &closed))
        {
            PushUndoSnapshot();
            polyline->closed = closed;
            if (!polyline->closed)
            {
                primitive->style.filled = false;
            }
        }
        ShowItemTooltip("Close the polyline by linking the last point back to the first.");

        std::optional<std::size_t> removeIndex;
        for (std::size_t index = 0; index < polyline->points.size(); ++index)
        {
            const std::string label = "Point " + std::to_string(index + 1);
            ImGui::PushID(static_cast<int>(index));
            const float reserved = ImGui::CalcTextSize(label.c_str()).x + ImGui::GetFrameHeight() +
                                   ImGui::GetStyle().ItemInnerSpacing.x + ImGui::GetStyle().ItemSpacing.x;
            ImGui::SetNextItemWidth(std::max(1.0f, ImGui::GetContentRegionAvail().x - reserved));
            EditPointArrayField(label.c_str(), polyline->points[index]);
            ImGui::SameLine();
            const bool canRemove = polyline->points.size() > 2U;
            const std::string tooltip = canRemove ? "Delete point " + std::to_string(index + 1) + " from this polyline"
                                                  : "A polyline needs at least two points.";
            if (IconButton("##delete_point", EditorIcon::Delete, tooltip.c_str(), canRemove))
                removeIndex = index;
            ImGui::PopID();
        }
        if (removeIndex)
        {
            auto before = CaptureCurrentSnapshot();
            if (editor::app::RemovePolylinePoint(*polyline, *removeIndex)) PushUndoSnapshot(std::move(before));
        }

        const std::size_t maximumPointCount = polyline->closed
                                                  ? mfd::runtime_validation::kMaxFilledPolygonPoints
                                                  : mfd::runtime_validation::kMaxPrimitivePoints;
        ImGui::BeginDisabled(polyline->points.size() >= maximumPointCount);
        if (ImGui::Button("Add point"))
        {
            PushUndoSnapshot();
            polyline->points.push_back({});
        }
        ImGui::EndDisabled();
        ShowItemTooltip("Append one new point to the end of the polyline.");
        return;
    }

    if (auto* bezier = std::get_if<mfd::BezierGeometry>(&primitive->geometry))
    {
        for (int index = 0; index < static_cast<int>(bezier->controlPoints.size()); ++index)
        {
            const std::string label = "Control " + std::to_string(index + 1);
            EditPointArrayField(label.c_str(), bezier->controlPoints[static_cast<std::size_t>(index)]);
        }

        ImGui::BeginDisabled(bezier->controlPoints.size() >= mfd::runtime_validation::kMaxBezierControlPoints);
        if (ImGui::Button("Add control point"))
        {
            PushUndoSnapshot();
            bezier->controlPoints.push_back({});
        }
        ImGui::EndDisabled();
        ShowItemTooltip("Append one new control point to this bezier curve.");
        ImGui::SameLine();
        const bool canRemove = editor::app::CanRemoveBezierControl(*bezier);
        ImGui::BeginDisabled(!canRemove);
        if (ImGui::Button("Remove last control point") && canRemove)
        {
            PushUndoSnapshot();
            bezier->controlPoints.pop_back();
        }
        ImGui::EndDisabled();
        ShowItemTooltip("Remove the last control point from this bezier curve.");

        if (ImGui::DragInt(
                "Segments", &bezier->segments, 1.0f, 2, mfd::runtime_validation::kMaxPrimitiveSegments))
        {
            if (ImGui::IsItemActivated())
            {
                PushUndoSnapshot();
            }
            bezier->segments =
                std::clamp(bezier->segments, 2, mfd::runtime_validation::kMaxPrimitiveSegments);
        }
        ShowItemTooltip("Number of line segments used to approximate the bezier curve.");
        return;
    }

    if (auto* arc = std::get_if<mfd::ArcGeometry>(&primitive->geometry))
    {
        if (DragInspectorFloat("Radius", arc->radius, 0.002f, 0.001f, 1.0f, "%.4f"))
        {
            arc->radius = std::max(0.001f, arc->radius);
        }
        ShowItemTooltip("Arc radius in logical units.");

        DragInspectorFloat("Start angle", arc->startAngleDegrees, 0.5f, -720.0f, 720.0f, "%.1f deg");
        ShowItemTooltip("Arc start angle in degrees.");

        DragInspectorFloat("End angle", arc->endAngleDegrees, 0.5f, -720.0f, 720.0f, "%.1f deg");
        ShowItemTooltip("Arc end angle in degrees.");

        if (ImGui::DragInt("Segments", &arc->segments, 1.0f, 2, 256))
        {
            if (ImGui::IsItemActivated())
            {
                PushUndoSnapshot();
            }
            arc->segments = std::clamp(arc->segments, 2, 256);
        }
        ShowItemTooltip("Number of line segments used to approximate the arc.");
        return;
    }

    if (const auto* stream = std::get_if<mfd::ExternalStreamGeometry>(&primitive->geometry))
    {
        bool beganEdit = false;
        const auto edit = editor::app::DrawExternalStreamInspector(*stream, previewState_.externalStreams, beganEdit);
        if (edit)
        {
            if (beganEdit)
            {
                PushUndoSnapshot();
            }
            editor::app::ApplyExternalStreamEdit(*primitive, *edit);
        }
    }

    if (auto* image = std::get_if<mfd::ImageGeometry>(&primitive->geometry))
    {
        std::array<char, kPathTextCapacity> imagePath {};
        CopyTextBuffer(imagePath, image->file.string());
        const bool pathChanged = ImGui::InputText("Image file", imagePath.data(), imagePath.size());
        ShowItemTooltip("Path to the raster image displayed by this primitive.");
        if (ImGui::IsItemActivated())
        {
            PushUndoSnapshot();
        }
        if (pathChanged)
        {
            image->file = std::filesystem::path(imagePath.data()).lexically_normal();
        }
        ImGui::SameLine();
        if (IconButton("##browse_image_file", EditorIcon::Search, "Pick the raster image through the native file explorer."))
        {
            BrowseSelectedPrimitiveImageFile();
        }

        if (DragInspectorPair("Size", image->width, image->height, 0.002f, 0.001f, 2.0f, "%.4f"))
        {
            image->width = std::max(0.001f, image->width);
            image->height = std::max(0.001f, image->height);
        }
        ShowItemTooltip("Logical size of the image before the primitive scale is applied.");
    }
    }
}

void EditorApplication::ApplyAuthoredColor(mfd::ColorRgba& destination, const ImVec4& color, const bool beganEdit)
{
    if (beganEdit)
    {
        PushUndoSnapshot();
    }
    destination = ToColorRgba(color);
}

void EditorApplication::ApplyAuthoredColor(std::optional<mfd::ColorRgba>& destination, const ImVec4& color, const bool beganEdit)
{
    if (beganEdit)
    {
        PushUndoSnapshot();
    }
    destination = ToColorRgba(color);
}
