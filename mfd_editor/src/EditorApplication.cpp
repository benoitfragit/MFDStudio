/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
#include "internal/application/EditorColorPicker.h"

#include "EditorApplication.h"
#include "mfd/apilevel1/ContainerLayoutEngine.h"
#include "mfd/apilevel1/widgets/WidgetVisuals.h"
#include "mfd/apilevel1/ContainerGizmoAdapter.h"
#include "internal/EditorAssetSurveillance.h"
#include "internal/EditorFileCommit.h"

/**
 * @file
 * @brief Main editor shell implementation (layout, interaction, preview and persistence wiring).
 */

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cmath>
#include <cstdio>
#include <exception>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <limits>
#include <numeric>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include <nlohmann/json.hpp>
#include <rlImGui.h>

#include "EditorTutorialController.h"
#include "EditorTutorialData.h"
#include "EditorUiStatePersistence.h"
#include "internal/application/EditorApplicationInternal.h"
#include "internal/application/EditorViewportGrid.h"
#include "internal/application/EditorViewportSnap.h"
#include "EditorFileDialogs.h"
#include "EditorReticleExtractionService.h"
#include "EditorReticleUsageHighlightService.h"
#include "EditorSnapping.h"
#include "EditorIcons.h"
#include "EditorUiTheme.h"
#include "EditorWorkspaceLayout.h"
#include "internal/application/EditorApplicationAuthoringSupport.h"
#include "internal/application/EditorFocusedStudio.h"
#include "internal/application/EditorLineEndpointMarkers.h"
#include "internal/application/EditorShortcutGate.h"
#include "mfd/model/Types.h"
#include "mfd/ipc/UdpLimits.h"
#include "mfd/model/RuntimeBudgets.h"
#include "mfd/model/internal/RuntimeModelValidation.h"
#include "Canvas2D.h"
#include "ContainerDecorationRenderer.h"
#include "RenderTextureUtils.h"
#include "mfd/render/WindowBranding.h"

namespace
{
using editor::ui::AccentButton;
using editor::ui::ApplyEditorTheme;
using editor::ui::BeginRowIconStrip;
using editor::ui::DisabledTextWrapped;
using editor::ui::DrawVerticalSplitter;
using editor::ui::EditorIcon;
using editor::ui::FormatViewportToolbarInfoLabel;
using editor::ui::IconButton;
using editor::ui::ShowItemTooltip;
using editor::detail::BootstrapEditorLayersForPage;
using editor::detail::ClampFeedbackFastIntervalSeconds;
using editor::detail::ClampFeedbackHeartbeatIntervalSeconds;
using editor::detail::CopyTextBuffer;
using editor::detail::DefaultPageIndex;
using editor::detail::kPrimitiveTypes;
using editor::detail::kTutorialAircraftTemplateId;
using editor::detail::kTutorialStrobeCursorTemplateId;
using editor::detail::ReticleHasFillCapablePrimitive;
using editor::detail::SeedPrimitiveFillColorIfNeeded;
using editor::detail::SeedReticleFillOverrideIfNeeded;
using editor::detail::SuggestReplacementPageIndex;
using editor::detail::ToColorRgba;
using editor::detail::VisibleFillColorFromStroke;
using editor::app::ClearBlinkReferencesForRemovedType;
using editor::app::ClearEditorLayerReferences;
using editor::app::CollectClipPrimitiveOptions;
using editor::app::CountBlinkReferences;
using editor::app::CountDynamicLayerBindings;
using editor::app::CountEditorLayerAssignments;
using editor::app::DefaultEditorLayerId;
using editor::app::EffectiveDefaultBlinkTypeIndex;
using editor::app::FindActivePageStrobeIndex;
using editor::app::FindBlinkTypeIndex;
using editor::app::FindEditorLayer;
using editor::app::IsPageStrobeIndexVisibleInEditor;
using editor::app::IsPageStrobeSelectableInEditor;
using editor::app::IsPageStrobeVisibleInEditor;
using editor::app::IsReticleVisibleInEditor;
using editor::app::LineStyleLabel;
using editor::app::MakeUniqueBlinkTypeName;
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
using json = nlohmann::json;

char LowerAscii(const char value) noexcept
{
    return (value >= 'A' && value <= 'Z') ? static_cast<char>(value - 'A' + 'a') : value;
}

mfd::Vec2 ApplyNudgeToPosition(mfd::Vec2 position, const mfd::Vec2 delta, const bool snap, const float gridStep)
{
    position.x = std::clamp(position.x + delta.x, -1.0f, 1.0f);
    position.y = std::clamp(position.y + delta.y, -1.0f, 1.0f);
    return snap ? editor::app::SnapToGrid(position, gridStep) : position;
}

float SharedGridStepLogical(const editor::PagePreviewViewOptions& viewOptions) noexcept
{
    return editor::app::SanitizeGridStepLogical(viewOptions.gridStepLogical);
}

mfd::Vec2 SnapToSharedGridIfEnabled(const mfd::Vec2 value, const editor::PagePreviewViewOptions& viewOptions) noexcept
{
    return viewOptions.snapToGrid ? editor::app::SnapToGrid(value, SharedGridStepLogical(viewOptions)) : value;
}

// Inter-layer render order of one page layer, matching the runtime order derived from page.layers.
std::size_t PageLayerRenderOrder(const mfd::PageDefinition& page, const std::string_view layerId)
{
    for (std::size_t index = 0; index < page.layers.size(); ++index)
    {
        if (mfd::PageNamesEqual(page.layers[index].id, layerId))
        {
            return index;
        }
    }

    return page.layers.size();
}

// Draws one shell side-panel visibility checkbox. The checkbox reflects the effective
// visibility, so when the responsive layout auto-collapses a wanted panel on a narrow
// window the entry is shown unchecked and disabled instead of falsely claiming a hidden
// panel is visible. Returns true when the user toggled the visibility preference.
bool DrawShellPanelVisibilityToggle(const char* label,
                                    bool& visiblePreference,
                                    const bool autoCollapsed,
                                    const char* tooltip)
{
    bool effectiveVisible = visiblePreference && !autoCollapsed;
    ImGui::BeginDisabled(autoCollapsed);
    const bool changed = ImGui::Checkbox(label, &effectiveVisible);
    ImGui::EndDisabled();
    if (changed)
    {
        visiblePreference = effectiveVisible;
    }
    ShowItemTooltip(autoCollapsed
                        ? "This panel is temporarily auto-hidden because the window is narrow. Widen the window to bring it back."
                        : tooltip);
    return changed;
}

editor::app::ViewportGridInput MakeViewportGridInput(const editor::app::ViewportState& viewport,
                                                     const editor::PagePreviewViewOptions& viewOptions) noexcept
{
    return editor::app::ViewportGridInput {
        static_cast<int>(viewport.size.x),
        static_cast<int>(viewport.size.y),
        viewport.view,
        SharedGridStepLogical(viewOptions)};
}

bool ContainsCaseInsensitive(const std::string_view haystack, const std::string_view needle) noexcept
{
    if (needle.empty())
    {
        return true;
    }

    if (needle.size() > haystack.size())
    {
        return false;
    }

    for (std::size_t offset = 0; offset + needle.size() <= haystack.size(); ++offset)
    {
        bool matched = true;
        for (std::size_t index = 0; index < needle.size(); ++index)
        {
            if (LowerAscii(haystack[offset + index]) != LowerAscii(needle[index]))
            {
                matched = false;
                break;
            }
        }

        if (matched)
        {
            return true;
        }
    }

    return false;
}

constexpr float kSidebarWidth = 320.0f;
constexpr float kInspectorWidth = 360.0f;
constexpr float kMinSidebarWidth = 220.0f;
constexpr float kMinInspectorWidth = 280.0f;
constexpr float kMinWorkspaceWidth = 420.0f;
constexpr float kLayerInspectorDockWidth = 248.0f;
constexpr float kLayerInspectorPreviewHeight = 84.0f;
constexpr float kPreviewProblemsDockHeight = 176.0f;
constexpr const char* kPagePreviewHelpPopupId = "PagePreviewHelpPopup";
constexpr const char* kLibraryPreviewHelpPopupId = "LibraryPreviewHelpPopup";
constexpr const char* kFocusedStudioHelpPopupId = "FocusedStudioHelpPopup";
constexpr const char* kUiStateFileName = "examples/demo/assets/.editor_ui_state.json";
constexpr const char* kRecoveryFileName = "examples/demo/assets/.editor_recovery.json";
constexpr const char* kRecentWindowsFileName = "examples/demo/assets/.editor_recent_windows.json";
// Each poll collects the previous background surveillance cycle and schedules the next one.
// Large collections and slow filesystem operations may take several polls.
constexpr float kAssetWatchPollSeconds = 1.0f;
/** @brief Refusal shown when a delete request targets a template primitive that no longer resolves. */
constexpr const char* kNoLibraryPrimitiveToDelete = "Select one primitive of the open reticle template to delete it.";

enum class DroppedJsonDocumentKind
{
    Unknown,
    Window,
    Page
};

const json* FindDroppedJsonField(const json& node, const std::initializer_list<const char*> fieldNames)
{
    if (!node.is_object())
    {
        return nullptr;
    }

    for (const char* fieldName : fieldNames)
    {
        const auto iterator = node.find(fieldName);
        if (iterator != node.end())
        {
            return &(*iterator);
        }
    }

    return nullptr;
}

bool IsDroppedPageFileList(const json& value)
{
    if (!value.is_array())
    {
        return false;
    }

    for (const auto& entry : value)
    {
        if (entry.is_string())
        {
            continue;
        }

        if (entry.is_object() && FindDroppedJsonField(entry, {"file", "path", "json"}) != nullptr)
        {
            continue;
        }

        return false;
    }

    return true;
}

DroppedJsonDocumentKind ClassifyDroppedJsonDocument(const std::filesystem::path& path, std::string* error)
{
    std::ifstream stream(path);
    if (!stream.is_open())
    {
        if (error != nullptr)
        {
            *error = "Unable to open dropped JSON file '" + path.string() + "'.";
        }
        return DroppedJsonDocumentKind::Unknown;
    }

    try
    {
        json document;
        stream >> document;

        if (const json* pages = FindDroppedJsonField(document, {"pageFiles", "pages", "pageJsons"});
            pages != nullptr && IsDroppedPageFileList(*pages))
        {
            return DroppedJsonDocumentKind::Window;
        }

        const json* pageNode = &document;
        if (const json* nestedPage = FindDroppedJsonField(document, {"page"});
            nestedPage != nullptr && nestedPage->is_object())
        {
            pageNode = nestedPage;
        }

        if (FindDroppedJsonField(*pageNode,
                                 {"name", "id", "staticReticles", "strobe", "blinkTypes", "defaultBlinkType", "backgroundColor", "bg"}) !=
            nullptr)
        {
            return DroppedJsonDocumentKind::Page;
        }
    }
    catch (const json::parse_error& exception)
    {
        if (error != nullptr)
        {
            *error = "Unable to parse dropped JSON file '" + path.string() + "' at byte " +
                     std::to_string(exception.byte) + ".";
        }
        return DroppedJsonDocumentKind::Unknown;
    }
    catch (const json::exception& exception)
    {
        if (error != nullptr)
        {
            *error = "Unable to inspect dropped JSON file '" + path.string() + "': " + exception.what();
        }
        return DroppedJsonDocumentKind::Unknown;
    }

    return DroppedJsonDocumentKind::Unknown;
}

std::size_t RemapStrobePrimitiveOverridesById(const mfd::ReticleGroup& previousReticle, mfd::ReticleGroup* nextReticle)
{
    if (nextReticle == nullptr)
    {
        return 0;
    }

    std::size_t unmappedEditablePrimitiveCount = 0;
    for (const mfd::Primitive& previousPrimitive : previousReticle.primitives)
    {
        if (previousPrimitive.id.empty())
        {
            continue;
        }

        mfd::Primitive* nextPrimitive = mfd::FindPrimitive(*nextReticle, previousPrimitive.id);
        if (nextPrimitive == nullptr || nextPrimitive->type != previousPrimitive.type)
        {
            if (std::holds_alternative<mfd::TextGeometry>(previousPrimitive.geometry) ||
                std::holds_alternative<mfd::TimeGeometry>(previousPrimitive.geometry))
            {
                ++unmappedEditablePrimitiveCount;
            }
            continue;
        }

        nextPrimitive->style = previousPrimitive.style;
        if (const auto* previousText = std::get_if<mfd::TextGeometry>(&previousPrimitive.geometry))
        {
            auto* nextText = std::get_if<mfd::TextGeometry>(&nextPrimitive->geometry);
            if (nextText == nullptr)
            {
                ++unmappedEditablePrimitiveCount;
                continue;
            }

            nextText->text = previousText->text;
            nextText->letterSpacing = previousText->letterSpacing;
            continue;
        }

        if (const auto* previousTime = std::get_if<mfd::TimeGeometry>(&previousPrimitive.geometry))
        {
            auto* nextTime = std::get_if<mfd::TimeGeometry>(&nextPrimitive->geometry);
            if (nextTime == nullptr)
            {
                ++unmappedEditablePrimitiveCount;
                continue;
            }

            nextTime->format = previousTime->format;
            nextTime->utc = previousTime->utc;
            nextTime->letterSpacing = previousTime->letterSpacing;
        }
    }

    return unmappedEditablePrimitiveCount;
}

std::string Lowercase(const std::string_view value)
{
    std::string lowered;
    lowered.reserve(value.size());

    for (const char character : value)
    {
        lowered.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(character))));
    }

    return lowered;
}

void TryApplyEditorWindowIcon()
{
    std::string error;
    const std::filesystem::path iconFile = mfd::ResolveWindowBrandingIconFile();
    mfd::ApplyWindowIconFile(iconFile, &error);
}

Color ToRayColor(const mfd::ColorRgba& color)
{
    return Color {color.r, color.g, color.b, color.a};
}

void ApplyPointFilterToFont(const Font font) noexcept
{
    if (font.texture.id != 0)
    {
        SetTextureFilter(font.texture, TEXTURE_FILTER_POINT);
    }
}

ImVec4 ToImGuiColor(const mfd::ColorRgba& color)
{
    return ImVec4(
        static_cast<float>(color.r) / 255.0f,
        static_cast<float>(color.g) / 255.0f,
        static_cast<float>(color.b) / 255.0f,
        static_cast<float>(color.a) / 255.0f);
}

void ShowHoveredRegionTooltip(const bool hovered, const char* text)
{
    if (!hovered || text == nullptr || text[0] == '\0')
    {
        return;
    }

    ImGui::BeginTooltip();
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 32.0f);
    ImGui::TextUnformatted(text);
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
}

bool HasSamePageTitleDisplay(const mfd::PageTitleDisplayDefinition& lhs,
                             const mfd::PageTitleDisplayDefinition& rhs) noexcept
{
    return lhs.visible == rhs.visible &&
           lhs.transform.position.x == rhs.transform.position.x &&
           lhs.transform.position.y == rhs.transform.position.y &&
           lhs.transform.rotationDegrees == rhs.transform.rotationDegrees &&
           lhs.transform.scale.x == rhs.transform.scale.x &&
           lhs.transform.scale.y == rhs.transform.scale.y &&
           lhs.color.r == rhs.color.r &&
           lhs.color.g == rhs.color.g &&
           lhs.color.b == rhs.color.b &&
           lhs.color.a == rhs.color.a &&
           lhs.lineWidth == rhs.lineWidth &&
           lhs.lineStyle == rhs.lineStyle &&
           lhs.decoration == rhs.decoration;
}

bool IsPointInsidePolygon(const std::vector<ImVec2>& polygon, const ImVec2 point) noexcept
{
    if (polygon.size() < 3)
    {
        return false;
    }

    bool inside = false;
    std::size_t previous = polygon.size() - 1U;
    for (std::size_t current = 0; current < polygon.size(); ++current)
    {
        const ImVec2& a = polygon[current];
        const ImVec2& b = polygon[previous];

        const bool intersects =
            ((a.y > point.y) != (b.y > point.y)) &&
            (point.x < (b.x - a.x) * (point.y - a.y) / ((b.y - a.y) + 0.00001f) + a.x);
        if (intersects)
        {
            inside = !inside;
        }

        previous = current;
    }

    return inside;
}

std::vector<mfd::Vec2> ApproximateEllipsePoints(const float width, const float height, const int segments = 48)
{
    const int segmentCount = std::max(12, segments);
    const float halfWidth = width * 0.5f;
    const float halfHeight = height * 0.5f;
    std::vector<mfd::Vec2> points;
    points.reserve(static_cast<std::size_t>(segmentCount));

    for (int index = 0; index < segmentCount; ++index)
    {
        const float angle = static_cast<float>(index) / static_cast<float>(segmentCount) * 2.0f * PI;
        points.push_back({std::cos(angle) * halfWidth, std::sin(angle) * halfHeight});
    }

    return points;
}

std::vector<mfd::Vec2> ApproximateArcPoints(const float radius,
                                            const float startAngleDegrees,
                                            const float endAngleDegrees,
                                            const int segments = 48)
{
    const int segmentCount = std::max(2, segments);
    const float safeRadius = std::max(0.0f, std::abs(radius));
    const float startRadians = startAngleDegrees * PI / 180.0f;
    const float sweepRadians = (endAngleDegrees - startAngleDegrees) * PI / 180.0f;
    std::vector<mfd::Vec2> points;
    points.reserve(static_cast<std::size_t>(segmentCount) + 1U);

    for (int index = 0; index <= segmentCount; ++index)
    {
        const float factor = static_cast<float>(index) / static_cast<float>(segmentCount);
        const float angle = startRadians + sweepRadians * factor;
        points.push_back({std::cos(angle) * safeRadius, std::sin(angle) * safeRadius});
    }

    return points;
}

template <typename TCallback>
void ForEachApproximateArcPoint(const float radius,
                                const float startAngleDegrees,
                                const float endAngleDegrees,
                                const int segments,
                                TCallback&& callback)
{
    editor::detail::ForEachPrimitiveArcPoint(radius, startAngleDegrees, endAngleDegrees, segments, callback);
}

mfd::Vec2 InverseTransformPoint(const mfd::Vec2& point, const mfd::Transform2D& transform)
{
    const mfd::Vec2 translated = point - transform.position;
    const mfd::Vec2 rotated = mfd::Rotate(translated, -transform.rotationDegrees);

    return {
        std::abs(transform.scale.x) <= 0.0001f ? 0.0f : rotated.x / transform.scale.x,
        std::abs(transform.scale.y) <= 0.0001f ? 0.0f : rotated.y / transform.scale.y};
}

mfd::Vec2 TransformPrimitiveWorldPoint(const mfd::ReticleGroup& reticle,
                                       const mfd::Primitive& primitive,
                                       const mfd::Vec2 localPoint)
{
    return mfd::ApplyPrimitiveWorldTransform(localPoint, primitive, reticle);
}

ImVec2 PrimitiveHandleScreenPoint(const editor::app::ViewportState& viewport,
                                  const mfd::ReticleGroup& reticle,
                                  const mfd::Primitive& primitive,
                                  const mfd::Vec2 localPoint)
{
    return viewport.ToScreen(TransformPrimitiveWorldPoint(reticle, primitive, localPoint));
}

void DrawSelectionHandle(ImDrawList* const drawList,
                         const ImVec2 point,
                         const ImU32 color,
                         const float radius = 6.0f)
{
    drawList->AddCircleFilled(point, radius, color, 16);
    drawList->AddCircle(point, radius, IM_COL32(10, 18, 24, 255), 16, 1.5f);
}

void DrawLineEndpointMarkers(ImDrawList& drawList, const editor::app::ViewportState& viewport,
                             ImVec2 start, ImVec2 end)
{
    const float radius = ImGui::GetFontSize() * 0.72f;
    const ImVec2 max(viewport.origin.x + viewport.size.x, viewport.origin.y + viewport.size.y);
    const auto pins = editor::app::PlaceLineEndpointMarkers(viewport.origin, max, start, end, radius);
    const std::array<ImVec2, 2> anchors {start, end};
    const std::array<ImU32, 2> colors {IM_COL32(124, 196, 255, 255), IM_COL32(255, 198, 95, 255)};
    const std::array<const char*, 2> labels {"1", "2"};
    for (std::size_t i = 0; i < pins.size(); ++i)
    {
        if (!pins[i]) continue;
        const ImVec2 center = *pins[i];
        drawList.AddLine(anchors[i], center, colors[i], 1.5f);
        DrawSelectionHandle(&drawList, center, colors[i], radius);
        const ImVec2 size = ImGui::CalcTextSize(labels[i]);
        drawList.AddText(ImVec2(center.x - size.x / 2, center.y - size.y / 2), IM_COL32(12, 20, 28, 255), labels[i]);
    }
}

mfd::Vec2 InversePrimitiveWorldPoint(const mfd::ReticleGroup& reticle,
                                     const mfd::Primitive& primitive,
                                     const mfd::Vec2 worldPoint)
{
    return InverseTransformPoint(worldPoint, mfd::ResolvePrimitiveWorldTransform(primitive, reticle));
}

float Distance(const ImVec2 lhs, const ImVec2 rhs)
{
    const float dx = lhs.x - rhs.x;
    const float dy = lhs.y - rhs.y;
    return std::sqrt(dx * dx + dy * dy);
}

bool ReticleIdExistsExact(const std::vector<mfd::ReticleGroup>& groups, const std::string_view id)
{
    return std::any_of(groups.begin(),
                       groups.end(),
                       [id](const mfd::ReticleGroup& reticle)
                       {
                           return reticle.id == id;
                       });
}

bool PageLayerIdExistsNormalized(const mfd::PageDefinition& page, const std::string_view id)
{
    const std::string normalizedId = mfd::NormalizePageName(id);
    return std::any_of(page.layers.begin(),
                       page.layers.end(),
                       [&normalizedId](const mfd::PageLayerDefinition& layer)
                       {
                           return mfd::NormalizePageName(layer.id) == normalizedId;
                       });
}

std::string NormalizeEditorIdentifier(const std::string_view value)
{
    return mfd::NormalizePageName(value);
}

std::string PageProblemId(const mfd::PageDefinition& page)
{
    return "page/" + NormalizeEditorIdentifier(page.normalizedName.empty() ? page.name : page.normalizedName);
}

std::string ReticleAssetProblemId(const std::string_view templateId)
{
    return "reticle/" + NormalizeEditorIdentifier(templateId);
}

std::string PageReticleProblemId(const mfd::PageDefinition& page, const mfd::ReticleGroup& reticle)
{
    return PageProblemId(page) + "/reticle/" + NormalizeEditorIdentifier(reticle.id);
}

void PushProblem(std::vector<editor::PagePreviewProblem>& problems,
                 const std::string_view entityId,
                 const std::string_view message)
{
    if (entityId.empty())
    {
        problems.push_back(editor::PagePreviewProblem {std::string(message), std::string {}});
        return;
    }

    problems.push_back(editor::PagePreviewProblem {
        std::string(entityId) + ": " + std::string(message),
        std::string(entityId)});
}

void AppendPrimitiveProblems(std::vector<editor::PagePreviewProblem>& messages,
                             const std::vector<mfd::Primitive>& primitives,
                             const std::string_view ownerId)
{
    std::unordered_set<std::string> primitiveIds;
    for (const mfd::Primitive& primitive : primitives)
    {
        if (!mfd::runtime_validation::IsValidPrimitiveForRuntime(primitive))
        {
            PushProblem(messages, ownerId, "Primitive values must stay finite and within runtime safety limits.");
        }

        if (primitive.id.empty())
        {
            continue;
        }

        if (!primitiveIds.insert(NormalizeEditorIdentifier(primitive.id)).second)
        {
            PushProblem(messages, ownerId, "Primitive ids must stay unique inside one reticle.");
        }
    }
}

struct LogicalBounds
{
    mfd::Vec2 min {};
    mfd::Vec2 max {};
    mfd::Vec2 center {};
    bool valid = false;
};

struct PageMinimapState
{
    ImVec2 frameMin {};
    ImVec2 frameMax {};
    ImVec2 contentMin {};
    ImVec2 contentMax {};
    ImVec2 contentCenter {};
    mfd::Vec2 logicalMin {};
    mfd::Vec2 logicalMax {};
    mfd::Vec2 logicalCenter {};
    float pixelsPerLogicalUnit = 1.0f;
    bool valid = false;
};

struct PageClipPrimitiveHit
{
    int reticleIndex = -1;
    int primitiveIndex = -1;
    float primitiveDistance = std::numeric_limits<float>::max();
    float reticleDistance = std::numeric_limits<float>::max();
};

constexpr float kPreviewTextMeasurementPixelsPerLogicalUnit = 1024.0f;

float SanitizePreviewLetterSpacing(const float letterSpacing) noexcept
{
    return std::isfinite(letterSpacing) ? letterSpacing : mfd::kDefaultTextLetterSpacing;
}

mfd::Vec2 FallbackPreviewTextSizeLogical(const mfd::TextGeometry& geometry) noexcept
{
    return {
        editor::detail::EstimatedPrimitiveTextWidth(editor::detail::EstimatePrimitiveTextHalfWidth(geometry)),
        editor::detail::EstimatePrimitiveTextHalfHeight(geometry) * 2.0f};
}

mfd::Vec2 FallbackPreviewTextSizeLogical(const mfd::TimeGeometry& geometry) noexcept
{
    return {
        editor::detail::EstimatedPrimitiveTextWidth(editor::detail::EstimatePrimitiveTextHalfWidth(geometry)),
        editor::detail::EstimatePrimitiveTextHalfHeight(geometry) * 2.0f};
}

Font ResolvePreviewMeasurementFont(const Font* const previewFont) noexcept
{
    return previewFont != nullptr ? *previewFont : GetFontDefault();
}

float EditorViewportZoom(const editor::app::ViewportState& viewport) noexcept
{
    return mfd::SanitizeZoom(viewport.view.zoom);
}

float ToEditorViewPixels(const editor::app::ViewportState& viewport, const float logicalValue) noexcept
{
    return logicalValue * viewport.LogicalScale() * EditorViewportZoom(viewport);
}

Vector2 RotateScreenOffset(const Vector2 offset, const float rotationDegrees) noexcept
{
    const float radians = rotationDegrees * PI / 180.0f;
    const float cosine = std::cos(radians);
    const float sine = std::sin(radians);

    return Vector2 {
        offset.x * cosine - offset.y * sine,
        offset.x * sine + offset.y * cosine};
}

void IncludeScreenPoint(editor::app::ReticleScreenBounds& bounds, const ImVec2 point) noexcept
{
    if (!std::isfinite(point.x) || !std::isfinite(point.y))
    {
        return;
    }

    if (!bounds.valid)
    {
        bounds.min = point;
        bounds.max = point;
        bounds.valid = true;
        return;
    }

    bounds.min.x = std::min(bounds.min.x, point.x);
    bounds.min.y = std::min(bounds.min.y, point.y);
    bounds.max.x = std::max(bounds.max.x, point.x);
    bounds.max.y = std::max(bounds.max.y, point.y);
}

class PrimitiveScreenBoundsAccumulator
{
public:
    PrimitiveScreenBoundsAccumulator(editor::app::ReticleScreenBounds& bounds,
                                     const editor::app::ViewportState& viewport,
                                     const mfd::ReticleGroup& reticle,
                                     const mfd::Primitive& primitive) noexcept
        : bounds_(bounds)
        , viewport_(viewport)
        , reticle_(reticle)
        , primitive_(primitive)
    {
    }

    void operator()(const mfd::Vec2 localPoint) const
    {
        IncludeScreenPoint(bounds_, viewport_.ToScreen(TransformPrimitiveWorldPoint(reticle_, primitive_, localPoint)));
    }

private:
    editor::app::ReticleScreenBounds& bounds_;
    const editor::app::ViewportState& viewport_;
    const mfd::ReticleGroup& reticle_;
    const mfd::Primitive& primitive_;
};

void IncludeAlignedTextLogicalBounds(editor::app::ReticleScreenBounds& bounds,
                                     const editor::app::ViewportState& viewport,
                                     const mfd::ReticleGroup& reticle,
                                     const mfd::Primitive& primitive,
                                     const float width,
                                     const float halfHeight,
                                     const mfd::Align align)
{
    const float originX = editor::detail::PrimitiveTextOriginX(width, align);
    const float left = -originX;
    const float right = width - originX;

    IncludeScreenPoint(bounds, viewport.ToScreen(TransformPrimitiveWorldPoint(reticle, primitive, {left, -halfHeight})));
    IncludeScreenPoint(bounds, viewport.ToScreen(TransformPrimitiveWorldPoint(reticle, primitive, {right, -halfHeight})));
    IncludeScreenPoint(bounds, viewport.ToScreen(TransformPrimitiveWorldPoint(reticle, primitive, {right, halfHeight})));
    IncludeScreenPoint(bounds, viewport.ToScreen(TransformPrimitiveWorldPoint(reticle, primitive, {left, halfHeight})));
}

bool IncludeTextLayoutScreenBounds(editor::app::ReticleScreenBounds& bounds,
                                   const editor::app::ViewportState& viewport,
                                   const mfd::ReticleGroup& reticle,
                                   const mfd::Primitive& primitive,
                                   const mfd::CachedTextLayout& layout)
{
    const mfd::Transform2D combinedTransform = mfd::ResolvePrimitiveWorldTransform(primitive, reticle);
    if (!std::isfinite(layout.size.x) || !std::isfinite(layout.size.y) ||
        !std::isfinite(layout.origin.x) || !std::isfinite(layout.origin.y) ||
        !std::isfinite(combinedTransform.rotationDegrees) ||
        layout.size.x <= 0.0f || layout.size.y <= 0.0f)
    {
        return false;
    }

    const float left = -layout.origin.x;
    const float right = layout.size.x - layout.origin.x;
    const float top = -layout.origin.y;
    const float bottom = layout.size.y - layout.origin.y;
    const ImVec2 anchor = viewport.ToScreen(TransformPrimitiveWorldPoint(reticle, primitive, {}));
    const float screenRotationDegrees = -combinedTransform.rotationDegrees;

    const std::array<Vector2, 4> offsets {{
        {left, top},
        {right, top},
        {right, bottom},
        {left, bottom}}};
    for (const Vector2 offset : offsets)
    {
        const Vector2 rotatedOffset = RotateScreenOffset(offset, screenRotationDegrees);
        IncludeScreenPoint(bounds, ImVec2(anchor.x + rotatedOffset.x, anchor.y + rotatedOffset.y));
    }

    return true;
}

bool IncludeMeasuredTextScreenBounds(editor::app::ReticleScreenBounds& bounds,
                                     const editor::app::ViewportState& viewport,
                                     const mfd::ReticleGroup& reticle,
                                     const mfd::Primitive& primitive,
                                     mfd::TextLayoutCache& textLayoutCache,
                                     const mfd::TextGeometry& text,
                                     const Font* const previewFont)
{
    const Font font = ResolvePreviewMeasurementFont(previewFont);
    const float textScale = mfd::PrimitiveAverageScale(primitive, reticle);
    const float fontSizePixels = std::max(1.0f, std::abs(ToEditorViewPixels(viewport, text.fontSize * textScale)));
    const float letterSpacingPixels = std::isfinite(text.letterSpacing)
                                          ? ToEditorViewPixels(viewport, text.letterSpacing * textScale)
                                          : ToEditorViewPixels(viewport, mfd::kDefaultTextLetterSpacing * textScale);
    const mfd::CachedTextLayout& layout =
        textLayoutCache.ResolveStaticText(text.text, font, fontSizePixels, letterSpacingPixels, text.align);

    return IncludeTextLayoutScreenBounds(bounds, viewport, reticle, primitive, layout);
}

bool IncludeMeasuredTimeScreenBounds(editor::app::ReticleScreenBounds& bounds,
                                     const editor::app::ViewportState& viewport,
                                     const mfd::ReticleGroup& reticle,
                                     const mfd::Primitive& primitive,
                                     mfd::TextLayoutCache& textLayoutCache,
                                     const mfd::TimeGeometry& time,
                                     const Font* const previewFont)
{
    const Font font = ResolvePreviewMeasurementFont(previewFont);
    const float textScale = mfd::PrimitiveAverageScale(primitive, reticle);
    const float fontSizePixels = std::max(1.0f, std::abs(ToEditorViewPixels(viewport, time.fontSize * textScale)));
    const float letterSpacingPixels = std::isfinite(time.letterSpacing)
                                          ? ToEditorViewPixels(viewport, time.letterSpacing * textScale)
                                          : ToEditorViewPixels(viewport, mfd::kDefaultTextLetterSpacing * textScale);
    const mfd::CachedTextLayout& layout = textLayoutCache.ResolveTimeText(time, font, fontSizePixels, letterSpacingPixels);

    return IncludeTextLayoutScreenBounds(bounds, viewport, reticle, primitive, layout);
}

void IncludeLogicalPoint(LogicalBounds& bounds, const mfd::Vec2 point)
{
    if (!bounds.valid)
    {
        bounds.min = point;
        bounds.max = point;
        bounds.valid = true;
        return;
    }

    bounds.min.x = std::min(bounds.min.x, point.x);
    bounds.min.y = std::min(bounds.min.y, point.y);
    bounds.max.x = std::max(bounds.max.x, point.x);
    bounds.max.y = std::max(bounds.max.y, point.y);
}

void FinalizeLogicalBounds(LogicalBounds& bounds)
{
    if (!bounds.valid)
    {
        return;
    }

    bounds.center = {
        (bounds.min.x + bounds.max.x) * 0.5f,
        (bounds.min.y + bounds.max.y) * 0.5f};
}

void IncludeLogicalBounds(LogicalBounds& bounds, const LogicalBounds& other)
{
    if (!other.valid)
    {
        return;
    }

    IncludeLogicalPoint(bounds, other.min);
    IncludeLogicalPoint(bounds, other.max);
}

LogicalBounds ComputePrimitiveLocalBounds(const mfd::Primitive& primitive)
{
    LogicalBounds bounds;
    editor::detail::ForEachPrimitiveBoundsLocalPoint(
        primitive,
        [&bounds, &primitive](const mfd::Vec2 localPoint)
        {
            IncludeLogicalPoint(bounds, mfd::ApplyTransform(localPoint, primitive.transform));
        });

    FinalizeLogicalBounds(bounds);
    return bounds;
}

LogicalBounds ComputeReticleLocalBounds(const mfd::ReticleGroup& reticle)
{
    LogicalBounds bounds;

    for (const auto& primitive : reticle.primitives)
    {
        const LogicalBounds primitiveBounds = ComputePrimitiveLocalBounds(primitive);
        if (!primitiveBounds.valid)
        {
            continue;
        }

        IncludeLogicalPoint(bounds, primitiveBounds.min);
        IncludeLogicalPoint(bounds, primitiveBounds.max);
    }

    FinalizeLogicalBounds(bounds);
    return bounds;
}

mfd::Vec2 ReticleVisualCenterLocal(const mfd::ReticleGroup& reticle)
{
    const LogicalBounds bounds = ComputeReticleLocalBounds(reticle);
    return bounds.valid ? bounds.center : mfd::Vec2 {};
}

LogicalBounds ComputeReticleWorldBounds(const mfd::ReticleGroup& reticle)
{
    LogicalBounds worldBounds;

    for (const auto& primitive : reticle.primitives)
    {
        editor::detail::ForEachPrimitiveBoundsLocalPoint(
            primitive,
            [&worldBounds, &reticle, &primitive](const mfd::Vec2 localPoint)
            {
                IncludeLogicalPoint(worldBounds, TransformPrimitiveWorldPoint(reticle, primitive, localPoint));
            });
    }

    FinalizeLogicalBounds(worldBounds);
    return worldBounds;
}

mfd::PageViewState MakeViewFittingBounds(const LogicalBounds& bounds,
                                         const int width,
                                         const int height,
                                         const float padding = 0.82f) noexcept
{
    mfd::PageViewState view {};
    if (!bounds.valid || width <= 0 || height <= 0)
    {
        return view;
    }

    const float minDimension = static_cast<float>(std::min(width, height));
    if (minDimension <= 0.0f)
    {
        return view;
    }

    const float visibleHalfWidth = static_cast<float>(width) / minDimension;
    const float visibleHalfHeight = static_cast<float>(height) / minDimension;
    const float halfExtentX = std::max(0.05f, (bounds.max.x - bounds.min.x) * 0.5f);
    const float halfExtentY = std::max(0.05f, (bounds.max.y - bounds.min.y) * 0.5f);
    const float fitZoom =
        std::min(visibleHalfWidth / halfExtentX, visibleHalfHeight / halfExtentY) * std::clamp(padding, 0.1f, 1.0f);

    view.center = bounds.center;
    view.zoom = std::clamp(fitZoom, 0.1f, 20.0f);
    return view;
}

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

template <typename ViewportStateT>
LogicalBounds ComputeViewportLogicalBounds(const ViewportStateT& viewport)
{
    LogicalBounds bounds;
    if (!viewport.valid)
    {
        return bounds;
    }

    const std::array<ImVec2, 4> corners {{
        viewport.origin,
        ImVec2(viewport.origin.x + viewport.size.x, viewport.origin.y),
        ImVec2(viewport.origin.x + viewport.size.x, viewport.origin.y + viewport.size.y),
        ImVec2(viewport.origin.x, viewport.origin.y + viewport.size.y),
    }};
    for (const ImVec2& corner : corners)
    {
        IncludeLogicalPoint(bounds, viewport.ToLogical(corner));
    }

    FinalizeLogicalBounds(bounds);
    return bounds;
}

template <typename ViewportStateT>
PageMinimapState ComputePageMinimapState(const mfd::PageDefinition& page, const ViewportStateT& viewport)
{
    PageMinimapState state;
    if (!viewport.valid)
    {
        return state;
    }

    LogicalBounds logicalBounds;
    for (const auto& reticle : page.staticReticles)
    {
        if (!IsReticleVisibleInEditor(page, reticle))
        {
            continue;
        }

        IncludeLogicalBounds(logicalBounds, ComputeReticleWorldBounds(reticle));
    }

    for (const auto& strobe : page.strobes)
    {
        if (IsPageStrobeVisibleInEditor(page, strobe))
        {
            IncludeLogicalBounds(logicalBounds, ComputeReticleWorldBounds(strobe.reticle));
        }
    }

    IncludeLogicalBounds(logicalBounds, ComputeViewportLogicalBounds(viewport));
    if (!logicalBounds.valid)
    {
        IncludeLogicalPoint(logicalBounds, mfd::Vec2 {-1.0f, -1.0f});
        IncludeLogicalPoint(logicalBounds, mfd::Vec2 {1.0f, 1.0f});
    }

    FinalizeLogicalBounds(logicalBounds);

    const float width = std::max(logicalBounds.max.x - logicalBounds.min.x, 0.001f);
    const float height = std::max(logicalBounds.max.y - logicalBounds.min.y, 0.001f);
    const float logicalPadding = std::max({0.20f, width * 0.12f, height * 0.12f});
    logicalBounds.min.x -= logicalPadding;
    logicalBounds.min.y -= logicalPadding;
    logicalBounds.max.x += logicalPadding;
    logicalBounds.max.y += logicalPadding;
    FinalizeLogicalBounds(logicalBounds);

    const float paddedWidth = std::max(logicalBounds.max.x - logicalBounds.min.x, 0.001f);
    const float paddedHeight = std::max(logicalBounds.max.y - logicalBounds.min.y, 0.001f);
    const ImVec2 frameSize(
        std::clamp(viewport.size.x * 0.24f, 150.0f, 240.0f),
        std::clamp(viewport.size.y * 0.24f, 120.0f, 210.0f));
    constexpr float kFrameMargin = 16.0f;
    constexpr float kInnerPadding = 12.0f;

    state.frameMin = ImVec2(
        viewport.origin.x + viewport.size.x - frameSize.x - kFrameMargin,
        viewport.origin.y + viewport.size.y - frameSize.y - kFrameMargin);
    state.frameMax = ImVec2(state.frameMin.x + frameSize.x, state.frameMin.y + frameSize.y);
    state.contentCenter = ImVec2(
        (state.frameMin.x + state.frameMax.x) * 0.5f,
        (state.frameMin.y + state.frameMax.y) * 0.5f);

    const float usableWidth = std::max(8.0f, frameSize.x - kInnerPadding * 2.0f);
    const float usableHeight = std::max(8.0f, frameSize.y - kInnerPadding * 2.0f);
    state.pixelsPerLogicalUnit = std::min(usableWidth / paddedWidth, usableHeight / paddedHeight);

    const ImVec2 contentSize(paddedWidth * state.pixelsPerLogicalUnit, paddedHeight * state.pixelsPerLogicalUnit);
    state.contentMin = ImVec2(
        state.contentCenter.x - contentSize.x * 0.5f,
        state.contentCenter.y - contentSize.y * 0.5f);
    state.contentMax = ImVec2(
        state.contentCenter.x + contentSize.x * 0.5f,
        state.contentCenter.y + contentSize.y * 0.5f);
    state.logicalMin = logicalBounds.min;
    state.logicalMax = logicalBounds.max;
    state.logicalCenter = logicalBounds.center;
    state.valid = true;
    return state;
}

bool IsPointInsideRect(const ImVec2 point, const ImVec2 min, const ImVec2 max)
{
    return point.x >= min.x && point.x <= max.x && point.y >= min.y && point.y <= max.y;
}

struct ViewportToolbarLayout
{
    ImVec2 toolbarMin {};
    ImVec2 toolbarMax {};
    ImVec2 leadingToolsPos {};
    ImVec2 helpButtonPos {};
    ImVec2 resetButtonPos {};
    ImVec2 buttonSize {};
    ImVec2 textPos {};
    std::array<char, 96> infoLabel {};
};

/** @brief One-shot page-preview tool a leading toolbar button requested this frame. */
enum class ViewportToolAction
{
    None,
    ZoomBox,
    SmartSelect,
    FitToPage,
    ToggleWidgetInteraction
};

constexpr int kPagePreviewLeadingToolCount = 4;

bool ScreenRectsOverlap(const ImVec2 aMin, const ImVec2 aMax, const ImVec2 bMin, const ImVec2 bMax) noexcept
{
    return aMin.x <= bMax.x && aMax.x >= bMin.x && aMin.y <= bMax.y && aMax.y >= bMin.y;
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

ViewportToolbarLayout ComputeViewportToolbarLayout(const ImVec2 viewportOrigin,
                                                   const float zoom,
                                                   const std::optional<mfd::Vec2>& mouseLogical,
                                                   const int leadingToolCount = 0)
{
    ViewportToolbarLayout layout;

    const ImGuiStyle& style = ImGui::GetStyle();
    const std::string infoLabel = FormatViewportToolbarInfoLabel(zoom, mouseLogical);
    std::snprintf(layout.infoLabel.data(), layout.infoLabel.size(), "%s", infoLabel.c_str());

    const ImVec2 textSize = ImGui::CalcTextSize(layout.infoLabel.data());
    // Square, frame-height buttons so the glyph toolbar aligns with the standard widgets.
    const float buttonExtent = ImGui::GetFrameHeight();
    layout.buttonSize = ImVec2(buttonExtent, buttonExtent);
    // Optional one-shot tool buttons occupy the leftmost slots, shifting the help/recenter pair
    // and the zoom label to their right so the new tools read "to the left of the ? button".
    layout.leadingToolsPos = ImVec2(viewportOrigin.x + 12.0f, viewportOrigin.y + 12.0f);
    const float leadingWidth =
        leadingToolCount > 0 ? static_cast<float>(leadingToolCount) * (layout.buttonSize.x + style.ItemSpacing.x) : 0.0f;
    layout.helpButtonPos = ImVec2(viewportOrigin.x + 12.0f + leadingWidth, viewportOrigin.y + 12.0f);
    layout.resetButtonPos = ImVec2(layout.helpButtonPos.x + layout.buttonSize.x + style.ItemSpacing.x,
                                   layout.helpButtonPos.y);
    layout.textPos = ImVec2(layout.resetButtonPos.x + layout.buttonSize.x + style.ItemSpacing.x,
                            layout.helpButtonPos.y + style.FramePadding.y);
    // The interaction guard includes the toolbar card padding so canvas drags never begin
    // inside the visual surface around the controls.
    layout.toolbarMin = ImVec2(layout.leadingToolsPos.x - 6.0f, layout.leadingToolsPos.y - 6.0f);
    layout.toolbarMax = ImVec2(
        layout.textPos.x + textSize.x + 8.0f,
        layout.helpButtonPos.y + std::max(layout.buttonSize.y, textSize.y + style.FramePadding.y * 2.0f) + 6.0f);
    return layout;
}

void DrawViewportToolbarSurface(const ViewportToolbarLayout& layout)
{
    ImDrawList* const drawList = ImGui::GetWindowDrawList();
    const ImVec4 panel = ImGui::GetStyleColorVec4(ImGuiCol_FrameBg);
    const float cornerRadius = (layout.toolbarMax.y - layout.toolbarMin.y) * 0.34f;
    drawList->AddRectFilled(ImVec2(layout.toolbarMin.x, layout.toolbarMin.y + 3.0f),
                            ImVec2(layout.toolbarMax.x, layout.toolbarMax.y + 3.0f),
                            IM_COL32(0, 0, 0, 72),
                            cornerRadius);
    drawList->AddRectFilled(layout.toolbarMin,
                            layout.toolbarMax,
                            ImGui::GetColorU32(ImVec4(panel.x, panel.y, panel.z, 0.96f)),
                            cornerRadius);
}

/**
 * @brief Draws page-preview tools for framing, selection, fitting and semantic widget interaction.
 * @return The tool the user clicked this frame, or ViewportToolAction::None.
 * @note Pure presentation: the caller owns arming, undo and the fit mutation.
 */
ViewportToolAction DrawViewportLeadingTools(const ViewportToolbarLayout& layout,
                                            const editor::app::PreviewTool armedTool,
                                            const bool widgetInteractionEnabled)
{
    DrawViewportToolbarSurface(layout);
    const float spacing = ImGui::GetStyle().ItemSpacing.x;
    const float stride = layout.buttonSize.x + spacing;
    ViewportToolAction action = ViewportToolAction::None;

    const ImVec2 zoomBoxPos = layout.leadingToolsPos;
    const ImVec2 smartSelectPos(zoomBoxPos.x + stride, zoomBoxPos.y);
    if (armedTool != editor::app::PreviewTool::None)
    {
        const ImVec2 armedPos = armedTool == editor::app::PreviewTool::ZoomBox ? zoomBoxPos : smartSelectPos;
        const ImVec4 accent = ImGui::GetStyleColorVec4(ImGuiCol_NavHighlight);
        ImGui::GetWindowDrawList()->AddCircleFilled(
            ImVec2(armedPos.x + layout.buttonSize.x * 0.5f, armedPos.y + layout.buttonSize.y * 0.5f),
            layout.buttonSize.x * 0.5f,
            ImGui::GetColorU32(ImVec4(accent.x, accent.y, accent.z, 0.28f)));
    }

    ImGui::SetCursorScreenPos(zoomBoxPos);
    if (IconButton("##PagePreviewZoomBox",
                   editor::ui::EditorIcon::ZoomBox,
                   "Zoom to a box: drag a rectangle over the preview to zoom the page view onto it."))
    {
        action = ViewportToolAction::ZoomBox;
    }

    ImGui::SetCursorScreenPos(smartSelectPos);
    if (IconButton("##PagePreviewSmartSelect",
                   editor::ui::EditorIcon::SmartSelect,
                   "Smart select: drag a rectangle to add the reticles inside it to the selection. "
                   "Restricted to the focused layer when one is focused in the layer inspector."))
    {
        action = ViewportToolAction::SmartSelect;
    }

    const ImVec2 fitPos(smartSelectPos.x + stride, zoomBoxPos.y);
    ImGui::SetCursorScreenPos(fitPos);
    if (IconButton("##PagePreviewFitToPage",
                   editor::ui::EditorIcon::FitToPage,
                   "Fit to page: scale and recenter the drawn reticles to fill the page border. Undoable with Ctrl+Z."))
    {
        action = ViewportToolAction::FitToPage;
    }

    const ImVec2 widgetInteractionPos(fitPos.x + stride, zoomBoxPos.y);
    if (widgetInteractionEnabled)
    {
        const ImVec4 accent = ImGui::GetStyleColorVec4(ImGuiCol_NavHighlight);
        ImGui::GetWindowDrawList()->AddCircleFilled(
            ImVec2(widgetInteractionPos.x + layout.buttonSize.x * 0.5f,
                   widgetInteractionPos.y + layout.buttonSize.y * 0.5f),
            layout.buttonSize.x * 0.5f,
            ImGui::GetColorU32(ImVec4(accent.x, accent.y, accent.z, 0.28f)));
    }
    ImGui::SetCursorScreenPos(widgetInteractionPos);
    if (IconButton("##PagePreviewWidgetInteraction",
                   editor::ui::EditorIcon::WidgetInteraction,
                   "Test widgets: use the mouse directly on buttons, toggles, sliders and knobs. "
                   "This session-only mode never modifies authored assets or undo history."))
    {
        action = ViewportToolAction::ToggleWidgetInteraction;
    }

    return action;
}

void DrawViewportHelpPopupContent(const bool libraryPreview)
{
    if (libraryPreview)
    {
        ImGui::TextDisabled("Reticle studio");
        ImGui::Separator();
        ImGui::BulletText("Toolbar recenter button: recenter the studio camera.");
        ImGui::BulletText("Mouse wheel: zoom the studio camera.");
        ImGui::BulletText("Right-drag: pan the studio camera.");
        ImGui::BulletText("Click a primitive: focus it in the studio and inspector.");
        ImGui::BulletText("Left-drag the handles: edit the selected primitive geometry.");
        ImGui::BulletText("View > Grid and Snap to grid: reuse the shared logical placement grid.");
    }
    else
    {
        ImGui::TextDisabled("Page preview");
        ImGui::Separator();
        ImGui::BulletText("Ctrl+click: add or remove one page reticle from the selection.");
        ImGui::BulletText("Click the page strobe to edit it like one regular reticle.");
        ImGui::BulletText("Esc: clear the current page-reticle or strobe selection.");
        ImGui::BulletText("Drag a selected reticle or strobe: move it directly in logical space.");
        ImGui::BulletText("Blue handle: rotate the selected reticle or strobe.");
        ImGui::BulletText("Corner handles: scale the selected reticle or strobe.");
        ImGui::BulletText("Toolbar recenter button: recenter the page camera.");
        ImGui::BulletText("Toolbar zoom-box: arm, then drag a rectangle to zoom the view onto it.");
        ImGui::BulletText("Toolbar smart-select: arm, then drag a rectangle to add the framed reticles to the selection.");
        ImGui::BulletText("Toolbar fit-to-page: scale and recenter the drawn reticles to the page border (Ctrl+Z to undo).");
        ImGui::BulletText("Toolbar test-widgets: interact with widget semantics without changing the authored document.");
        ImGui::BulletText("Esc: disarm the zoom-box or smart-select tool.");
        ImGui::BulletText("Mouse wheel: zoom the page camera.");
        ImGui::BulletText("Right-drag: pan the page camera.");
        ImGui::BulletText("Right-click: open selection and clipping actions.");
        ImGui::BulletText("Left-drag the minimap viewport: navigate the page.");
        ImGui::BulletText("View > Grid and Snap to grid: align the visible helper grid with reticle drags and nudges.");
    }

    ImGui::Separator();
    ImGui::TextDisabled("Global shortcuts");
    ImGui::BulletText("Save: Ctrl+S");
    ImGui::BulletText("Undo: Ctrl+Z");
    if (libraryPreview)
    {
        ImGui::BulletText("Copy / Paste focused primitive: Ctrl+C / Ctrl+V");
        ImGui::BulletText("Copy / Paste focused library reticle: Ctrl+C / Ctrl+V when no primitive is selected");
        ImGui::BulletText("Delete current library reticle: Del");
    }
    else
    {
        ImGui::BulletText("Copy / Cut / Paste selected page reticles: Ctrl+C / Ctrl+X / Ctrl+V");
        ImGui::BulletText("Delete current selection: Del");
    }
}

bool DrawViewportToolbar(const ImVec2 viewportOrigin,
                         const float zoom,
                         const std::optional<mfd::Vec2>& mouseLogical,
                         const char* helpButtonId,
                         const char* resetButtonId,
                         const char* popupId,
                         const bool libraryPreview,
                         const int leadingToolCount = 0)
{
    const ViewportToolbarLayout layout = ComputeViewportToolbarLayout(viewportOrigin, zoom, mouseLogical, leadingToolCount);
    bool resetRequested = false;

    if (leadingToolCount == 0)
    {
        DrawViewportToolbarSurface(layout);
    }

    ImGui::SetCursorScreenPos(layout.helpButtonPos);
    if (IconButton(helpButtonId, EditorIcon::Help, "Open a compact summary of the controls available in this view."))
    {
        ImGui::OpenPopup(popupId);
    }

    ImGui::SetCursorScreenPos(layout.resetButtonPos);
    resetRequested = IconButton(resetButtonId,
                                EditorIcon::Recenter,
                                libraryPreview ? "Recenter the reticle-studio camera on its neutral view."
                                               : "Recenter the page camera on the authored page view.");

    ImGui::SetCursorScreenPos(layout.textPos);
    ImGui::TextDisabled("%s", layout.infoLabel.data());

    ImGui::SetNextWindowPos(
        ImVec2(layout.helpButtonPos.x, layout.helpButtonPos.y + layout.buttonSize.y + 6.0f),
        ImGuiCond_Appearing);
    if (ImGui::BeginPopup(popupId))
    {
        DrawViewportHelpPopupContent(libraryPreview);
        ImGui::EndPopup();
    }

    return resetRequested;
}

void ApplyFocusedWidgetVisualState(mfd::api1::WidgetState& state, const int requestedState) noexcept
{
    const int visualState = std::clamp(requestedState, 0, 6);
    state.visible = true;
    state.hovered = visualState == static_cast<int>(mfd::api1::WidgetVisualState::Hover);
    state.pressed = visualState == static_cast<int>(mfd::api1::WidgetVisualState::Pressed);
    state.confirmed.checked = visualState == static_cast<int>(mfd::api1::WidgetVisualState::Checked);
    state.enabled = visualState != static_cast<int>(mfd::api1::WidgetVisualState::Disabled);
    state.confirmed.warning = visualState == static_cast<int>(mfd::api1::WidgetVisualState::Warning);
    state.pending = visualState == static_cast<int>(mfd::api1::WidgetVisualState::Pending);
}

/** @brief Resolves an authored container ID to its projected layout source index. */
std::optional<std::size_t> FindContainerSourceIndex(
    const mfd::PageDefinition& page,
    const std::string_view id) noexcept
{
    for (std::size_t index = 0; index < page.containers.size(); ++index)
    {
        if (page.containers[index].id == id)
        {
            return index;
        }
    }
    return std::nullopt;
}

/** @brief Resolves an authored widget ID to its projected layout source index. */
std::optional<std::size_t> FindWidgetSourceIndex(
    const mfd::PageDefinition& page,
    const std::string_view id) noexcept
{
    for (std::size_t index = 0; index < page.widgets.size(); ++index)
    {
        if (page.widgets[index].id == id)
        {
            return page.containers.size() + index;
        }
    }
    return std::nullopt;
}

/** @brief Maps a projected mixed-layout node back to its authored ID. */
std::string_view FocusedStudioLayoutId(
    const mfd::PageDefinition& page,
    const mfd::api1::ContainerLayoutNode& layout) noexcept
{
    if (layout.sourceIndex < page.containers.size())
    {
        return page.containers[layout.sourceIndex].id;
    }
    const std::size_t widgetIndex = layout.sourceIndex - page.containers.size();
    return widgetIndex < page.widgets.size() ? std::string_view(page.widgets[widgetIndex].id) : std::string_view {};
}

bool DrawFocusedStudioToolbar(const ImVec2 viewportOrigin,
                              const float zoom,
                              const std::optional<mfd::Vec2>& mouseLogical,
                              const bool widgetStudio)
{
    const ViewportToolbarLayout layout = ComputeViewportToolbarLayout(viewportOrigin, zoom, mouseLogical);
    DrawViewportToolbarSurface(layout);

    ImGui::SetCursorScreenPos(layout.helpButtonPos);
    if (IconButton("?##FocusedStudioHelp", EditorIcon::Help, "Show the focused-studio controls."))
    {
        ImGui::OpenPopup(kFocusedStudioHelpPopupId);
    }

    ImGui::SetCursorScreenPos(layout.resetButtonPos);
    const bool resetRequested = IconButton(
        "R##FocusedStudioRecenter", EditorIcon::Recenter, "Fit the selected asset in the focused studio.");

    ImGui::SetCursorScreenPos(layout.textPos);
    ImGui::TextDisabled("%s", layout.infoLabel.data());

    ImGui::SetNextWindowPos(
        ImVec2(layout.helpButtonPos.x, layout.helpButtonPos.y + layout.buttonSize.y + 6.0f),
        ImGuiCond_Appearing);
    if (ImGui::BeginPopup(kFocusedStudioHelpPopupId))
    {
        ImGui::TextDisabled(widgetStudio ? "Widget Studio" : "Container Studio");
        ImGui::Separator();
        ImGui::BulletText("Mouse wheel: zoom around the pointer.");
        ImGui::BulletText("Right-drag: pan the studio camera.");
        ImGui::BulletText("Recenter: fit the selected asset again.");
        ImGui::BulletText("Use the inspector for exact authored values.");
        if (widgetStudio)
        {
            ImGui::BulletText("Drag the widget body or corner handle to move or resize an instance.");
            ImGui::BulletText("Choose a visual state in the inspector; Edit visual opens Reticle Studio.");
        }
        else
        {
            ImGui::BulletText("Click a descendant to focus it without leaving the hierarchy.");
            ImGui::BulletText("Drag a corner handle to resize non-Fit content containers.");
        }
        ImGui::EndPopup();
    }
    return resetRequested;
}

void DrawFocusedStudioLabel(ImDrawList& drawList, const ImVec2 topLeft, const std::string_view label)
{
    if (label.empty())
    {
        return;
    }
    const ImVec2 textSize = ImGui::CalcTextSize(label.data(), label.data() + label.size());
    const ImVec2 labelMin(topLeft.x + 5.0f, topLeft.y + 5.0f);
    const ImVec2 labelMax(labelMin.x + textSize.x + 10.0f, labelMin.y + textSize.y + 5.0f);
    drawList.AddRectFilled(labelMin, labelMax, IM_COL32(22, 31, 40, 220), 3.0f);
    drawList.AddText(
        ImVec2(labelMin.x + 5.0f, labelMin.y + 2.0f),
        IM_COL32(225, 235, 242, 255),
        label.data(),
        label.data() + label.size());
}

bool FocusedStudioRectIntersectsViewport(const ImVec2 topLeft,
                                         const ImVec2 bottomRight,
                                         const editor::app::ViewportState& viewport) noexcept
{
    const ImVec2 viewportMax(viewport.origin.x + viewport.size.x, viewport.origin.y + viewport.size.y);
    return bottomRight.x >= viewport.origin.x && topLeft.x <= viewportMax.x &&
           bottomRight.y >= viewport.origin.y && topLeft.y <= viewportMax.y;
}

ImVec2 ToMinimapScreen(const PageMinimapState& minimap, const mfd::Vec2 logical)
{
    return ImVec2(
        minimap.contentCenter.x + (logical.x - minimap.logicalCenter.x) * minimap.pixelsPerLogicalUnit,
        minimap.contentCenter.y - (logical.y - minimap.logicalCenter.y) * minimap.pixelsPerLogicalUnit);
}

mfd::Vec2 ToMinimapLogical(const PageMinimapState& minimap, const ImVec2 screen)
{
    const float clampedX = std::clamp(screen.x, minimap.contentMin.x, minimap.contentMax.x);
    const float clampedY = std::clamp(screen.y, minimap.contentMin.y, minimap.contentMax.y);
    return {
        minimap.logicalCenter.x + (clampedX - minimap.contentCenter.x) / minimap.pixelsPerLogicalUnit,
        minimap.logicalCenter.y - (clampedY - minimap.contentCenter.y) / minimap.pixelsPerLogicalUnit};
}

bool IsRaylibControlChordPressed(const std::initializer_list<int> keys)
{
    const bool controlDown = IsKeyDown(KEY_LEFT_CONTROL) || IsKeyDown(KEY_RIGHT_CONTROL);
    if (!controlDown)
    {
        return false;
    }

    if (IsKeyDown(KEY_LEFT_ALT) || IsKeyDown(KEY_RIGHT_ALT) ||
        IsKeyDown(KEY_LEFT_SUPER) || IsKeyDown(KEY_RIGHT_SUPER))
    {
        return false;
    }

    for (const int key : keys)
    {
        if (IsKeyPressed(key))
        {
            return true;
        }
    }

    return false;
}
} // namespace

EditorApplication::EditorApplication(std::filesystem::path assetDirectory)
{
    documentState_.assetPaths = editor::EditorAssetPathService(std::move(assetDirectory));
    layoutState_.sidebarWidth = kSidebarWidth;
    layoutState_.inspectorWidth = kInspectorWidth;
    tutorial_ = std::make_unique<EditorTutorialController>(*this);
    CopyTextBuffer(workflowState_.newPageDraft.name, "NewPage");
    CopyTextBuffer(workflowState_.newPageDraft.title, "New Page");
    CopyTextBuffer(workflowState_.newPageDraft.fileName, documentState_.assetPaths.DefaultAssetPath("examples/demo/assets/pages/new_page.json").string());
    CopyTextBuffer(workflowState_.newWindowDraft.windowFile, documentState_.assetPaths.DefaultAssetPath("examples/demo/assets/windows/new_window.json").string());
    CopyTextBuffer(workflowState_.newWindowDraft.title, "New MFD Window");
    CopyTextBuffer(workflowState_.newWindowDraft.reticleLibraryFolder, documentState_.assetPaths.DefaultAssetPath("examples/demo/assets/reticles").string());
    CopyTextBuffer(workflowState_.newWindowDraft.commandAddress, "127.0.0.1");
    CopyTextBuffer(workflowState_.newWindowDraft.feedbackAddress, "127.0.0.1");
    CopyTextBuffer(workflowState_.newWindowDraft.firstPageName, "Page1");
    CopyTextBuffer(workflowState_.newWindowDraft.firstPageTitle, "Page 1");
    CopyTextBuffer(workflowState_.newWindowDraft.firstPageFile, documentState_.assetPaths.DefaultAssetPath("examples/demo/assets/pages/page1.json").string());
    CopyTextBuffer(workflowState_.newLibraryReticleDraft.id, "new_reticle");
    CopyTextBuffer(workflowState_.duplicateLibraryReticleDraft.id, "reticle_copy");
    ResetPagePreviewView();
    ResetLibraryPreviewView();
    RebuildStatus("Open one window asset or create assets to begin authoring.", false);

    recentWindows_.Load(documentState_.assetPaths.DefaultAssetPath(kRecentWindowsFileName));

    const editor::EditorUiPersistentState uiState =
        editor::LoadEditorUiState(documentState_.assetPaths.DefaultAssetPath(kUiStateFileName));
    if (uiState.sidebarWidth.has_value())
    {
        layoutState_.sidebarWidth = *uiState.sidebarWidth;
    }
    if (uiState.sidebarVisible.has_value())
    {
        layoutState_.sidebarVisible = *uiState.sidebarVisible;
    }
    if (uiState.inspectorWidth.has_value())
    {
        layoutState_.inspectorWidth = *uiState.inspectorWidth;
    }
    if (uiState.inspectorVisible.has_value())
    {
        layoutState_.inspectorVisible = *uiState.inspectorVisible;
    }
    if (uiState.showGrid.has_value())
    {
        layoutState_.pagePreviewViewOptions.showGrid = *uiState.showGrid;
    }
    if (uiState.showPageBorder.has_value())
    {
        layoutState_.pagePreviewViewOptions.showPageBorder = *uiState.showPageBorder;
    }
    if (uiState.snapToGrid.has_value())
    {
        layoutState_.pagePreviewViewOptions.snapToGrid = *uiState.snapToGrid;
    }
    if (uiState.gridStepLogical.has_value())
    {
        layoutState_.pagePreviewViewOptions.gridStepLogical = *uiState.gridStepLogical;
    }
    if (uiState.sidebarPagesSplitFraction.has_value())
    {
        layoutState_.sidebarPagesSplitFraction = std::clamp(*uiState.sidebarPagesSplitFraction, 0.0f, 1.0f);
    }
    if (uiState.sidebarWidgetsSplitFraction.has_value())
        layoutState_.sidebarWidgetsSplitFraction = *uiState.sidebarWidgetsSplitFraction;
    if (uiState.sidebarContainersHeightFraction.has_value())
    {
        layoutState_.sidebarContainersHeightFraction =
            std::clamp(*uiState.sidebarContainersHeightFraction, 0.0f, 1.0f);
    }
    layoutState_.inspectorSectionOpen = uiState.sectionOpen;
    editor::ui::SetInspectorSectionStateStore(&layoutState_.inspectorSectionOpen);

    std::error_code recoveryExistsError;
    if (std::filesystem::exists(documentState_.assetPaths.DefaultAssetPath(kRecoveryFileName), recoveryExistsError) &&
        !recoveryExistsError)
    {
        // A recovery snapshot left behind means the previous session did not exit cleanly.
        workflowState_.recoveryPromptPending = true;
    }

    tutorial_->LoadProgress();
}

EditorApplication::~EditorApplication()
{
    containerEditorHost_.Unload();
    editor::ui::SetInspectorSectionStateStore(nullptr);

    editor::EditorUiPersistentState uiState;
    uiState.sidebarWidth = layoutState_.sidebarWidth;
    uiState.sidebarVisible = layoutState_.sidebarVisible;
    uiState.inspectorWidth = layoutState_.inspectorWidth;
    uiState.inspectorVisible = layoutState_.inspectorVisible;
    uiState.showGrid = layoutState_.pagePreviewViewOptions.showGrid;
    uiState.showPageBorder = layoutState_.pagePreviewViewOptions.showPageBorder;
    uiState.snapToGrid = layoutState_.pagePreviewViewOptions.snapToGrid;
    uiState.gridStepLogical = SharedGridStepLogical(layoutState_.pagePreviewViewOptions);
    uiState.sidebarPagesSplitFraction = layoutState_.sidebarPagesSplitFraction;
    uiState.sidebarContainersHeightFraction = layoutState_.sidebarContainersHeightFraction;
    uiState.sidebarWidgetsSplitFraction = layoutState_.sidebarWidgetsSplitFraction;
    uiState.sectionOpen = layoutState_.inspectorSectionOpen;
    editor::SaveEditorUiState(documentState_.assetPaths.DefaultAssetPath(kUiStateFileName), uiState);

    ReleasePreviewGpuResources();
}

float editor::app::ViewportState::LogicalScale() const noexcept
{
    return 0.5f * std::min(size.x, size.y);
}

ImVec2 editor::app::ViewportState::ToScreen(const mfd::Vec2 logical) const noexcept
{
    const mfd::Vec2 viewed = mfd::ApplyPageView(logical, view);
    return ImVec2(
        origin.x + size.x * 0.5f + viewed.x * LogicalScale(),
        origin.y + size.y * 0.5f - viewed.y * LogicalScale());
}

mfd::Vec2 editor::app::ViewportState::ToLogical(const ImVec2 screen) const noexcept
{
    const float scale = LogicalScale();
    if (!valid || scale <= 0.0f)
    {
        return {};
    }

    const float viewedX = (screen.x - origin.x - size.x * 0.5f) / scale;
    const float viewedY = -(screen.y - origin.y - size.y * 0.5f) / scale;
    const float zoom = mfd::SanitizeZoom(view.zoom);

    return {
        viewedX / zoom + view.center.x,
        viewedY / zoom + view.center.y};
}

int EditorApplication::Run()
{
    SetConfigFlags(FLAG_MSAA_4X_HINT | FLAG_WINDOW_RESIZABLE | FLAG_VSYNC_HINT);
    InitWindow(1720, 980, "MFDStudio");
    SetExitKey(KEY_NULL);
    TryApplyEditorWindowIcon();
    // Keep only a sane technical floor: the responsive shell layout degrades panels
    // progressively, so the full three-column arrangement is no longer required to
    // allow the window to shrink.
    SetWindowMinSize(720, 480);
    SetTargetFPS(60);

    rlImGuiBeginInitImGui();
    ImGui::StyleColorsDark();
    editor::ui::ConfigureEditorFont(GetWindowScaleDPI().y);
    rlImGuiEndInitImGui();
    ApplyEditorTheme();

    while (true)
    {
        if (WindowShouldClose())
        {
            FinishWidgetTextEdit();
            FinishInspectorStringEdit();
            if (HasOpenWindow() && workflowState_.documentDirty)
            {
                // Defer the close so the unsaved-changes modal can offer to save first.
                workflowState_.unsavedExitRequested = true;
            }
            else
            {
                break;
            }
        }

        BeginDrawing();
        ClearBackground(Color {8, 13, 18, 255});

        bool imguiBegun = false;
        try
        {
            rlImGuiBegin();
            imguiBegun = true;
            if (pendingWidgetTextAction_ && widgetEditorHost_.LeavingTextField()) FinishWidgetTextEdit();
            FinishInspectorStringOnBlur();
            RescanReviewsWhenFocusReturns();
            HandleShortcuts();
            DrawMenuBar();
            DrawRootLayout();
            DrawPopups();
        }
        catch (const std::exception& exception)
        {
            workflowState_.lastRuntimeError = exception.what();
            RebuildStatus(workflowState_.lastRuntimeError, true);
        }
        catch (...)
        {
            workflowState_.lastRuntimeError = "Unknown exception inside mfd_editor";
            RebuildStatus(workflowState_.lastRuntimeError, true);
        }

        if (imguiBegun)
        {
            rlImGuiEnd();
        }

        EndDrawing();

        const float frameSeconds = GetFrameTime();
        autosave_.Advance(frameSeconds);
        if (HasOpenWindow() &&
            !workflowState_.recoveryPromptPending &&
            autosave_.DueForAutosave(editor::EditorAutosaveScheduler::kDefaultIntervalSeconds, workflowState_.documentDirty))
        {
            if (WriteRecoverySnapshot())
            {
                autosave_.MarkAutosaved();
            }
            else
            {
                autosave_.DeferRetry();
            }
        }

        assetWatchAccumulatorSeconds_ += frameSeconds;
        if (assetWatchAccumulatorSeconds_ >= kAssetWatchPollSeconds)
        {
            assetWatchAccumulatorSeconds_ = 0.0f;
            const bool anyPromptPending = workflowState_.recoveryPromptPending ||
                                          workflowState_.unsavedExitRequested ||
                                          workflowState_.reloadConfirmRequested ||
                                          workflowState_.externalReloadPromptPending;
            // Non-blocking: the watcher's worker thread owns every filesystem access.
            if (HasOpenWindow() && !anyPromptPending && assetWatcher_.DetectExternalChange())
            {
                ReportExternalAssetChange();
            }
        }

        if (workflowState_.exitConfirmed)
        {
            break;
        }
    }

    // A clean exit (saved, or an explicit quit-without-saving) must not look like a crash next launch.
    ClearRecoverySnapshot();
    rlImGuiShutdown();
    ReleasePreviewGpuResources();
    CloseWindow();
    return 0;
}

bool EditorApplication::LoadWindowConfiguration(const std::filesystem::path& path)
{
    try
    {
        mfd::AssetFileRevisions revisions;
        auto candidate = documentState_.loader.LoadWindowConfigurationForAuthoring(path, revisions);
        const bool requiresWidgets = std::any_of(candidate.document.pages.begin(), candidate.document.pages.end(),
            [](const mfd::PageDefinition& page) { return !page.widgets.empty(); });
        if (requiresWidgets && !widgetEditorHost_.EnsureLoaded(candidate.window.sourceFile))
            throw std::runtime_error(widgetEditorHost_.Diagnostic());
        pendingWidgetTextAction_ = 0;
        inspectorStringEdit_.reset();
        documentState_.pageDrafts = {};
        rejectedPrimitiveId_.reset();
        documentState_.widgetVisual = {};
        documentState_.loaded = std::move(candidate);
        for (auto& page : documentState_.loaded.document.pages)
        {
            BootstrapEditorLayersForPage(page);
        }
        documentState_.files.pageFiles = documentState_.loaded.window.pageFiles;
        documentState_.files.removedPageFiles.clear();
        documentState_.files.removedTemplateFiles.clear();
        std::string error;
        if (!editor::DiscoverReticleTemplateFiles(documentState_.loaded.window.reticleLibraryFolder, documentState_.files, &error))
        {
            throw std::runtime_error(error);
        }

        ApplyPreviewFontFile(documentState_.loaded.window.fontFile);
        documentState_.selection = {};
        layoutState_.layerFocusState = {};
        SelectPage(DefaultPageIndex(documentState_.loaded.document.pages));
        ResetLibraryPreviewView();
        documentState_.history.Clear();
        lastContainerInspectorGesture_ = 0U;
        InvalidateReticleUsageHighlightCache();
        InvalidateLayerPreviewThumbnails();
        documentState_.windowFile = path;
        workflowState_.documentDirty = false;
        autosave_.Reset();
        // Container ids are page-local and this is another document: no placement intent survives it.
        widgetInsertTarget_ = {};
        RearmAssetWatcher(std::move(revisions), true);
        recentWindows_.Remember(path);
        recentWindows_.Save(documentState_.assetPaths.DefaultAssetPath(kRecentWindowsFileName));
        workflowState_.lastRuntimeError.clear();
        RebuildStatus("Editor loaded '" + documentState_.loaded.window.title + "'.", false);
        // A freshly opened asset may carry validation problems the author must see right away.
        // Dock the Problems panel automatically instead of relying on the sidebar badge alone, so
        // opening an invalid asset never looks like a silent no-op.
        if (!BuildPagePreviewProblems().empty())
        {
            layoutState_.pagePreviewViewOptions.showProblemsPanel = true;
        }
        // Last, once the load cannot fail any more: a snapshot written before it holds changes the user
        // discarded or files replaced since, and must not be offered after an abnormal exit.
        ApplyRecoverySnapshotAction(
            editor::app::ResolveRecoverySnapshotAfterLoad(workflowState_.recoveryPromptPending));
        return true;
    }
    catch (const std::exception& exception)
    {
        RebuildStatus(exception.what(), true);
        return false;
    }
}

bool EditorApplication::SaveAll()
{
    FinishWidgetTextEdit();
    if (!FinishInspectorStringEdit()) return false;
    if (!HasOpenWindow())
    {
        RebuildStatus("No window asset is open yet. Create or open one before saving.", true);
        return false;
    }

    std::string error;
    mfd::AssetFileRevisions revisions;
    if (!editor::SaveEditorDocument(documentState_.loaded, documentState_.files, &error, &revisions))
    {
        // Keep the previous revisions: a failed transaction cannot establish a trusted new baseline.
        RebuildStatus("Save failed: " + error, true);
        return false;
    }

    workflowState_.documentDirty = false;
    autosave_.Reset();
    RearmAssetWatcher(std::move(revisions), false);
    ClearRecoverySnapshot();
    // The disk now holds the document: a kept "Save or reload first" refusal is stale.
    editor::app::RequestRescanOfKeptPlans(workflowState_);
    RebuildStatus("Window, pages and library saved.", false);
    return true;
}

bool EditorApplication::WriteRecoverySnapshot()
{
    if (!HasOpenWindow())
    {
        return false;
    }
    try
    {
        const std::string bundle =
            editor::SerializeRecoveryBundleToJsonString(documentState_.loaded, documentState_.files);
        editor::internal::WriteRecoveryFile(documentState_.assetPaths.DefaultAssetPath(kRecoveryFileName), bundle);
        return true;
    }
    catch (const std::exception& exception)
    {
        RebuildStatus(std::string("Recovery snapshot failed: ") + exception.what(), true);
        return false;
    }
}

void EditorApplication::ClearRecoverySnapshot()
{
    std::error_code removeError;
    std::filesystem::remove(documentState_.assetPaths.DefaultAssetPath(kRecoveryFileName), removeError);
}

void EditorApplication::ApplyRecoverySnapshotAction(editor::app::RecoverySnapshotAction action)
{
    if (action == editor::app::RecoverySnapshotAction::Rewrite)
    {
        const bool written = WriteRecoverySnapshot();
        if (written)
        {
            autosave_.MarkAutosaved();
        }
        action = editor::app::ResolveRecoverySnapshotAfterRewrite(written);
    }

    if (action == editor::app::RecoverySnapshotAction::Clear)
    {
        ClearRecoverySnapshot();
    }
}

void EditorApplication::RecoverPreviousSession()
{
    const std::filesystem::path path = documentState_.assetPaths.DefaultAssetPath(kRecoveryFileName);
    std::string bundle;
    try
    {
        std::ifstream stream(path, std::ios::binary);
        std::ostringstream buffer;
        buffer << stream.rdbuf();
        bundle = buffer.str();
    }
    catch (const std::exception&)
    {
        bundle.clear();
    }

    // The recovery file lives at the asset root, so its parent bounds every legitimate authored file.
    const std::filesystem::path assetRoot = path.parent_path();

    std::filesystem::path windowFile;
    std::string error;
    if (!bundle.empty() && editor::RestoreRecoveryBundle(bundle, assetRoot, windowFile, &error) &&
        LoadWindowConfiguration(windowFile))
    {
        RebuildStatus("Recovered unsaved work from the previous session.", false);
        // Only discard the snapshot once the restore and reload both succeeded.
        ClearRecoverySnapshot();
    }
    else if (!error.empty())
    {
        RebuildStatus("Recovery failed (snapshot kept): " + error, true);
    }
    else
    {
        RebuildStatus("Recovery snapshot could not be restored (snapshot kept).", true);
    }
}

std::vector<std::filesystem::path> EditorApplication::CollectWatchedAssetFiles() const
{
    std::vector<std::filesystem::path> files;
    if (!HasOpenWindow())
    {
        return files;
    }

    files.reserve(1U + documentState_.files.pageFiles.size() + documentState_.files.templateFiles.size());
    files.push_back(documentState_.loaded.window.sourceFile);
    for (const std::filesystem::path& pageFile : documentState_.files.pageFiles)
    {
        files.push_back(pageFile);
    }
    for (const auto& entry : documentState_.files.templateFiles)
    {
        files.push_back(entry.second);
    }

    for (const auto& definition : documentState_.loaded.document.widgetLibrary)
    {
        files.push_back(definition->sourceFile);
        for (const auto& visual : definition->visuals)
            for (const auto& primitive : visual.composition.primitives)
                if (const auto* image = std::get_if<mfd::ImageGeometry>(&primitive.geometry))
                    if (!image->file.empty()) files.push_back(image->file);
    }
    std::sort(files.begin(), files.end());
    files.erase(std::unique(files.begin(), files.end()), files.end());
    return files;
}

void EditorApplication::RearmAssetWatcher(mfd::AssetFileRevisions revisions, const bool replaceDocument)
{
    std::vector<std::filesystem::path> files = editor::internal::MergeWatchedAssetRevisions(
        assetRevisions_, std::move(revisions), CollectWatchedAssetFiles(), replaceDocument);
    assetWatcher_.Watch(std::move(files), assetRevisions_);
    assetWatchAccumulatorSeconds_ = 0.0f;
}

void EditorApplication::ReportExternalAssetChange()
{
    // Whatever the user answers, the revisions held so far no longer describe the disk.
    editor::internal::ForgetAssetRevisionsAfterReportedChange(assetRevisions_);
    workflowState_.externalReloadPromptPending = true;
}

void EditorApplication::RescanReviewsWhenFocusReturns()
{
    const bool focused = IsWindowFocused();
    if (editor::app::ApplicationRegainedFocus(applicationWindowFocused_, focused))
    {
        editor::app::RequestRescanOfKeptPlans(workflowState_);
    }
    applicationWindowFocused_ = focused;
}

void EditorApplication::Undo()
{
    if (!documentState_.history.CanUndo())
    {
        RebuildStatus("Nothing to undo.", true);
        return;
    }

    std::optional<UndoSnapshot> previous = documentState_.history.Undo(CaptureCurrentSnapshot());
    if (!previous.has_value())
    {
        RebuildStatus("Nothing to undo.", true);
        return;
    }

    RestoreSnapshot(std::move(*previous));
    RebuildStatus("Undo applied.", false);
}

void EditorApplication::Redo()
{
    if (!documentState_.history.CanRedo())
    {
        RebuildStatus("Nothing to redo.", true);
        return;
    }

    std::optional<UndoSnapshot> next = documentState_.history.Redo(CaptureCurrentSnapshot());
    if (!next.has_value())
    {
        RebuildStatus("Nothing to redo.", true);
        return;
    }

    RestoreSnapshot(std::move(*next));
    RebuildStatus("Redo applied.", false);
}

EditorApplication::UndoSnapshot EditorApplication::CaptureCurrentSnapshot() const
{
    return UndoSnapshot {
        documentState_.loaded,
        documentState_.files,
        documentState_.selection,
        layoutState_.pagePreviewView,
        layoutState_.libraryPreviewView,
        documentState_.widgetVisual};
}

void EditorApplication::RestoreSnapshot(UndoSnapshot snapshot)
{
    lastContainerInspectorGesture_ = 0U;
    pendingWidgetTextAction_ = 0;
    widgetDraft_.edit_definition = 0;
    inspectorStringEdit_.reset();
    documentState_.pageDrafts.RestoreFor(documentState_.loaded, snapshot.loaded);
    rejectedPrimitiveId_.reset();
    documentState_.widgetVisual = std::move(snapshot.widgetVisual);
    documentState_.loaded = std::move(snapshot.loaded);
    documentState_.files = std::move(snapshot.files);
    documentState_.selection = std::move(snapshot.selection);
    layoutState_.pagePreviewView = snapshot.pagePreviewView;
    layoutState_.pagePreviewView.zoom = mfd::SanitizeZoom(layoutState_.pagePreviewView.zoom);
    layoutState_.libraryPreviewView = snapshot.libraryPreviewView;
    layoutState_.libraryPreviewView.zoom = mfd::SanitizeZoom(layoutState_.libraryPreviewView.zoom);

    if (documentState_.selection.pageIndex >= static_cast<int>(documentState_.loaded.document.pages.size()))
    {
        SelectPage(documentState_.loaded.document.pages.empty() ? 0 : static_cast<int>(documentState_.loaded.document.pages.size()) - 1);
    }
    if (documentState_.selection.kind == SelectionKind::WidgetDefinition &&
        documentState_.selection.widgetDefinitionIndex >= documentState_.loaded.document.widgetLibrary.size())
    {
        SelectPage(documentState_.selection.pageIndex, false);
    }
    layoutState_.focusedStudioFitPending = true;

    SanitizeLayerFocusForActivePage();
    SanitizePageReticleSelectionForCurrentFocus();
    InvalidateFocusedLevel1StudioLayout();
    InvalidateReticleUsageHighlightCache();
    InvalidateLayerPreviewThumbnails();
    workflowState_.documentDirty = true;
    // Plans kept by the review popups were built on the document that was just replaced.
    editor::app::RequestRescanOfKeptPlans(workflowState_);
}

void EditorApplication::PushUndoSnapshot()
{
    PushUndoSnapshot(CaptureCurrentSnapshot());
}

void EditorApplication::PushUndoSnapshot(UndoSnapshot snapshot)
{
    lastContainerInspectorGesture_ = 0U;
    documentState_.history.Record(std::move(snapshot));
    workflowState_.documentDirty = true;
    InvalidateFocusedLevel1StudioLayout();
    InvalidateReticleUsageHighlightCache();
    InvalidateLayerPreviewThumbnails();
}

void EditorApplication::NudgeSelection(const mfd::Vec2 delta)
{
    if (delta.x == 0.0f && delta.y == 0.0f)
    {
        return;
    }

    const bool snap = layoutState_.pagePreviewViewOptions.snapToGrid;
    const float gridStep = SharedGridStepLogical(layoutState_.pagePreviewViewOptions);

    if (mfd::api1::ContainerDefinition* container = SelectedContainer(); container != nullptr)
    {
        PushUndoSnapshot();
        container->geometry.center = ApplyNudgeToPosition(container->geometry.center, delta, snap, gridStep);
        return;
    }

    if (IsPageTitleSelected())
    {
        if (mfd::PageTitleDisplayDefinition* title = SelectedPageTitleDisplay(); title != nullptr)
        {
            PushUndoSnapshot();
            title->transform.position = ApplyNudgeToPosition(title->transform.position, delta, snap, gridStep);
        }
        return;
    }

    mfd::PageDefinition* page = ActivePage();
    const std::vector<int> selectedReticles = SelectedPageReticleIndices();
    if (page != nullptr && !selectedReticles.empty())
    {
        PushUndoSnapshot();
        for (const int index : selectedReticles)
        {
            if (index >= 0 && index < static_cast<int>(page->staticReticles.size()))
            {
                mfd::Vec2& position = page->staticReticles[static_cast<std::size_t>(index)].transform.position;
                position = ApplyNudgeToPosition(position, delta, snap, gridStep);
            }
        }
        return;
    }

    if (mfd::ReticleGroup* editable = SelectedEditablePageReticle(); editable != nullptr)
    {
        PushUndoSnapshot();
        editable->transform.position = ApplyNudgeToPosition(editable->transform.position, delta, snap, gridStep);
    }
}

void EditorApplication::HandleShortcuts()
{
    HandleDroppedFiles();

    using editor::app::EditorShortcut;
    using editor::app::IsShortcutAllowed;

    const ImGuiIO& io = ImGui::GetIO();
    // A text field or an open popup owns the keyboard: the tested gate says which shortcut may still
    // act. It is read before any chord is evaluated, through ImGui or through raylib, so nothing edits
    // the document behind a dialog and the text field of a popup keeps its own editing keys.
    const editor::app::ShortcutContext shortcutContext {
        io.WantTextInput,
        ImGui::IsPopupOpen(static_cast<const char*>(nullptr), ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel)};
    const bool hasSelectedLibraryPrimitive =
        documentState_.selection.kind == SelectionKind::LibraryPrimitive && SelectedLibraryPrimitive() != nullptr;
    const bool hasFocusedLibraryReticle =
        (documentState_.selection.kind == SelectionKind::LibraryReticle || documentState_.selection.kind == SelectionKind::LibraryPrimitive) &&
        SelectedLibraryReticle() != nullptr;

    if (IsShortcutAllowed(EditorShortcut::ToggleFullscreenPreview, shortcutContext) &&
        CanToggleFullscreenPagePreview() && ImGui::IsKeyPressed(ImGuiKey_F11))
    {
        ToggleFullscreenPagePreview();
    }

    if (IsShortcutAllowed(EditorShortcut::Save, shortcutContext) &&
        (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_S, ImGuiInputFlags_RouteGlobal | ImGuiInputFlags_RouteOverActive) ||
         IsRaylibControlChordPressed({KEY_S})))
    {
        const bool saveSucceeded = SaveAll();
        if (editor::detail::ShouldAdvanceTutorialOnSuccessfulSave(
                saveSucceeded,
                tutorial_->IsStep(static_cast<int>(editor::tutorial::TutorialStepId::SaveTutorialAssets)),
                false))
        {
            tutorial_->CompleteStep();
        }
    }

    const bool undoShortcutTriggered =
        IsShortcutAllowed(EditorShortcut::Undo, shortcutContext) &&
        (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_Z, ImGuiInputFlags_RouteGlobal | ImGuiInputFlags_RouteOverActive) ||
         IsRaylibControlChordPressed({KEY_Z, KEY_W}));
    const bool redoShortcutTriggered =
        IsShortcutAllowed(EditorShortcut::Redo, shortcutContext) &&
        (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_Y, ImGuiInputFlags_RouteGlobal | ImGuiInputFlags_RouteOverActive) ||
         ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_Z, ImGuiInputFlags_RouteGlobal | ImGuiInputFlags_RouteOverActive) ||
         IsRaylibControlChordPressed({KEY_Y}));
    if (redoShortcutTriggered)
    {
        Redo();
    }
    else if (undoShortcutTriggered)
    {
        Undo();
    }

    if (IsShortcutAllowed(EditorShortcut::NudgeSelection, shortcutContext))
    {
        const float nudgeStep = layoutState_.pagePreviewViewOptions.snapToGrid
                                    ? SharedGridStepLogical(layoutState_.pagePreviewViewOptions)
                                    : (io.KeyShift ? 0.05f : 0.01f);
        const mfd::Vec2 nudge = editor::app::ArrowNudgeDelta(
            ImGui::IsKeyPressed(ImGuiKey_LeftArrow),
            ImGui::IsKeyPressed(ImGuiKey_RightArrow),
            ImGui::IsKeyPressed(ImGuiKey_UpArrow),
            ImGui::IsKeyPressed(ImGuiKey_DownArrow),
            nudgeStep);
        if (nudge.x != 0.0f || nudge.y != 0.0f)
        {
            NudgeSelection(nudge);
        }
    }

    if (IsShortcutAllowed(EditorShortcut::Copy, shortcutContext) &&
        (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_C, ImGuiInputFlags_RouteGlobal) ||
         IsRaylibControlChordPressed({KEY_C})))
    {
        if (hasSelectedLibraryPrimitive)
        {
            CopySelectedLibraryPrimitive();
        }
        else if (hasFocusedLibraryReticle)
        {
            CopySelectedLibraryReticle();
        }
        else
        {
            CopySelectedPageReticles();
        }
    }

    if (IsShortcutAllowed(EditorShortcut::Cut, shortcutContext) &&
        (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_X, ImGuiInputFlags_RouteGlobal) ||
         IsRaylibControlChordPressed({KEY_X})))
    {
        CutSelectedPageReticles();
    }

    if (IsShortcutAllowed(EditorShortcut::Paste, shortcutContext) &&
        (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_V, ImGuiInputFlags_RouteGlobal) ||
         IsRaylibControlChordPressed({KEY_V})))
    {
        if (hasSelectedLibraryPrimitive)
        {
            PasteCopiedLibraryPrimitive();
        }
        else if (hasFocusedLibraryReticle)
        {
            PasteCopiedLibraryReticle();
        }
        else
        {
            PasteCopiedPageReticles();
        }
    }

    if (IsShortcutAllowed(EditorShortcut::DeleteSelection, shortcutContext) && ImGui::IsKeyPressed(ImGuiKey_Delete))
    {
        DeleteSelection();
    }

    if (IsShortcutAllowed(EditorShortcut::LeaveMode, shortcutContext) && ImGui::IsKeyPressed(ImGuiKey_Escape))
    {
        if (services_.fullscreenPreview.IsActive())
        {
            ToggleFullscreenPagePreview();
            return;
        }

        if (IsFocusedLevel1StudioWorkspaceVisible())
        {
            CloseFocusedLevel1Studio();
            return;
        }

        if (const mfd::PageDefinition* page = ActivePage();
            page != nullptr && services_.layerFocus.IsFocusActive(*page, layoutState_.layerFocusState))
        {
            ClearLayerFocus(true);
            return;
        }

        if (documentState_.selection.kind == SelectionKind::PageReticle && !SelectedPageReticleIndices().empty())
        {
            SelectPage(documentState_.selection.pageIndex, false);
            RebuildStatus("Page reticle selection cleared.", false);
        }
        else if (documentState_.selection.kind == SelectionKind::PageTitle)
        {
            SelectPage(documentState_.selection.pageIndex, false);
            RebuildStatus("Page title selection cleared.", false);
        }
        else if (documentState_.selection.kind == SelectionKind::PageStrobe)
        {
            SelectPage(documentState_.selection.pageIndex, false);
            RebuildStatus("Page strobe selection cleared.", false);
        }
    }
}

void EditorApplication::DeleteSelection()
{
    if (documentState_.selection.kind == SelectionKind::Widget) { DeleteWidget(); return; }
    if (documentState_.selection.kind == SelectionKind::Page)
    {
        OpenPageManagementPopup(PageManagementAction::DeleteAsset, documentState_.selection.pageIndex);
        return;
    }

    if (documentState_.selection.kind == SelectionKind::PageReticle)
    {
        mfd::PageDefinition* page = ActivePage();
        const std::vector<int> selectedIndices = SelectedPageReticleIndices();
        if (page == nullptr || selectedIndices.empty())
        {
            RebuildStatus("No page reticle selected to delete.", true);
            return;
        }

        PushUndoSnapshot();
        std::vector<int> descendingIndices = selectedIndices;
        std::sort(descendingIndices.begin(), descendingIndices.end(), std::greater<int>());

        std::vector<std::string> removedReticleIds;
        removedReticleIds.reserve(descendingIndices.size());
        for (const int reticleIndex : descendingIndices)
        {
            if (reticleIndex < 0 || reticleIndex >= static_cast<int>(page->staticReticles.size()))
            {
                continue;
            }

            removedReticleIds.push_back(page->staticReticles[static_cast<std::size_t>(reticleIndex)].id);
            page->staticReticles.erase(page->staticReticles.begin() + reticleIndex);
        }

        SelectPage(documentState_.selection.pageIndex);

        if (removedReticleIds.size() == 1U)
        {
            RebuildStatus("Reticle '" + removedReticleIds.front() + "' removed from page '" + page->name + "'.", false);
        }
        else
        {
            RebuildStatus(
                std::to_string(removedReticleIds.size()) + " reticles removed from page '" + page->name + "'.",
                false);
        }
        return;
    }

    if (documentState_.selection.kind == SelectionKind::PageTitle)
    {
        RebuildStatus("The page title is part of the page chrome. Hide it instead of deleting it.", true);
        return;
    }

    if (documentState_.selection.kind == SelectionKind::Container)
    {
        mfd::PageDefinition* page = ActivePage();
        const std::string containerId = documentState_.selection.containerId;
        if (page == nullptr || SelectedContainer() == nullptr)
        {
            RebuildStatus("No container selected to delete.", true);
            return;
        }
        PushUndoSnapshot();
        std::string error;
        if (!mfd::api1::ContainerEditorModel::Delete(*page, containerId, error))
            RebuildStatus(error, true);
        else
        {
            SelectPage(documentState_.selection.pageIndex, false);
            RebuildStatus("Container '" + containerId + "' and its descendants were removed.", false);
        }
        return;
    }

    if (documentState_.selection.kind == SelectionKind::PageStrobe)
    {
        mfd::PageDefinition* page = ActivePage();
        mfd::PageStrobeDefinition* strobe = SelectedPageStrobe();
        if (page == nullptr || strobe == nullptr)
        {
            RebuildStatus("No page strobe selected to delete.", true);
            return;
        }

        PushUndoSnapshot();
        const std::string removedStrobeId = strobe->reticle.id;
        const std::string removedNormalizedName = strobe->normalizedName;
        page->strobes.erase(page->strobes.begin() + documentState_.selection.pageReticleIndex);
        if (page->strobes.empty())
        {
            page->activeStrobeName.clear();
            page->normalizedActiveStrobeName.clear();
        }
        else if (page->normalizedActiveStrobeName == removedNormalizedName)
        {
            page->activeStrobeName = page->strobes.front().name;
            page->normalizedActiveStrobeName = page->strobes.front().normalizedName;
        }
        SelectPage(documentState_.selection.pageIndex);
        RebuildStatus("Strobe '" + removedStrobeId + "' removed from page '" + page->name + "'.", false);
        return;
    }

    // Reticle Studio: the tested table alone decides between the focused primitive and its template.
    const bool hasSelectedLibraryPrimitive =
        SelectedLibraryReticle() != nullptr && SelectedLibraryPrimitive() != nullptr;
    switch (editor::app::ResolveLibraryDeleteTarget(documentState_.selection.kind, hasSelectedLibraryPrimitive))
    {
    case editor::app::LibraryDeleteTarget::Primitive:
        DeleteSelectedLibraryPrimitive();
        return;
    case editor::app::LibraryDeleteTarget::Reticle:
        DeleteSelectedLibraryReticle();
        return;
    case editor::app::LibraryDeleteTarget::None:
        break;
    }

    RebuildStatus(documentState_.selection.kind == SelectionKind::LibraryPrimitive
                      ? kNoLibraryPrimitiveToDelete
                      : "Select a page, container, page reticle, page strobe, library reticle, or primitive to delete it.",
                  true);
}

void EditorApplication::HandleDroppedFiles()
{
    if (!IsFileDropped())
    {
        return;
    }

    const FilePathList droppedFiles = LoadDroppedFiles();
    std::optional<std::filesystem::path> importedPageFile;
    for (unsigned int index = 0; index < droppedFiles.count; ++index)
    {
        const std::filesystem::path candidate = std::filesystem::path(droppedFiles.paths[index]).lexically_normal();
        if (Lowercase(candidate.extension().string()) == ".json")
        {
            importedPageFile = candidate;
            break;
        }
    }

    if (!importedPageFile.has_value())
    {
        RebuildStatus("Drop one page JSON file to open the import workflow.", true);
        UnloadDroppedFiles(droppedFiles);
        return;
    }

    if (!HasOpenWindow())
    {
        std::string inspectError;
        switch (ClassifyDroppedJsonDocument(*importedPageFile, &inspectError))
        {
        case DroppedJsonDocumentKind::Window:
            LoadWindowConfiguration(*importedPageFile);
            UnloadDroppedFiles(droppedFiles);
            return;
        case DroppedJsonDocumentKind::Page:
            RebuildStatus("Open or create one window before importing a page asset.", true);
            break;
        case DroppedJsonDocumentKind::Unknown:
        default:
            if (!inspectError.empty())
            {
                RebuildStatus(inspectError, true);
            }
            else
            {
                RebuildStatus("Drop one window JSON file or open a window before importing page assets.", true);
            }
            break;
        }

        UnloadDroppedFiles(droppedFiles);
        return;
    }

    OpenPageImportPopup(*importedPageFile);
    if (droppedFiles.count > 1U)
    {
        RebuildStatus("Opened the import workflow for the first dropped JSON file.", false);
    }
    UnloadDroppedFiles(droppedFiles);
}

mfd::ColorRgba ScaleAlpha(const mfd::ColorRgba color, const float factor)
{
    const float clampedFactor = std::clamp(factor, 0.0f, 1.0f);
    return mfd::ColorRgba {
        color.r,
        color.g,
        color.b,
        static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(static_cast<float>(color.a) * clampedFactor)),
                                             0,
                                             255))};
}

mfd::ReticleGroup MakeDimmedReticlePreviewCopy(const mfd::ReticleGroup& source, const float alphaFactor)
{
    mfd::ReticleGroup copy = source;
    if (copy.overrides.color.has_value())
    {
        copy.overrides.color = ScaleAlpha(*copy.overrides.color, alphaFactor);
    }
    if (copy.overrides.fillColor.has_value())
    {
        copy.overrides.fillColor = ScaleAlpha(*copy.overrides.fillColor, alphaFactor);
    }

    for (mfd::Primitive& primitive : copy.primitives)
    {
        primitive.style.color = ScaleAlpha(primitive.style.color, alphaFactor);
        primitive.style.fillColor = ScaleAlpha(primitive.style.fillColor, alphaFactor);
    }

    return copy;
}

void EditorApplication::DeleteSelectedLibraryPrimitive()
{
    mfd::ReticleGroup* reticle = SelectedLibraryReticle();
    const editor::app::LibraryDeleteTarget target = editor::app::ResolveLibraryDeleteTarget(
        documentState_.selection.kind, reticle != nullptr && SelectedLibraryPrimitive() != nullptr);
    if (target != editor::app::LibraryDeleteTarget::Primitive)
    {
        RebuildStatus(kNoLibraryPrimitiveToDelete, true);
        return;
    }

    RemoveLibraryPrimitive(*reticle, documentState_.selection.primitiveIndex);
}

void EditorApplication::DeleteSelectedLibraryReticle()
{
    mfd::ReticleGroup* reticle = SelectedLibraryReticle();
    if (reticle == nullptr)
    {
        RebuildStatus("No library reticle selected to delete.", true);
        return;
    }

    const std::string reticleId = reticle->id;
    for (const auto& page : documentState_.loaded.document.pages)
    {
        for (const auto& pageReticle : page.staticReticles)
        {
            if (pageReticle.sourceTemplateId == reticleId)
            {
                RebuildStatus("Cannot delete library reticle '" + reticleId +
                                  "' because page '" + page.name + "' still uses it.",
                              true);
                return;
            }
        }

        if (std::any_of(page.strobes.begin(),
                        page.strobes.end(),
                        [&reticleId](const mfd::PageStrobeDefinition& strobe)
                        {
                            return strobe.reticle.sourceTemplateId == reticleId;
                        }))
        {
            RebuildStatus("Cannot delete library reticle '" + reticleId +
                              "' because one strobe on page '" + page.name + "' still uses it.",
                          true);
            return;
        }

        if (std::any_of(page.dynamicReticleBindings.begin(),
                        page.dynamicReticleBindings.end(),
                        [&reticleId](const mfd::DynamicReticleLayerBinding& binding)
                        {
                            return mfd::PageNamesEqual(binding.templateId, reticleId);
                        }))
        {
            RebuildStatus("Cannot delete library reticle '" + reticleId +
                              "' because page '" + page.name +
                              "' exposes it as one generated dynamic template.",
                          true);
            return;
        }
    }

    PushUndoSnapshot();

    if (const auto fileIt = documentState_.files.templateFiles.find(reticleId); fileIt != documentState_.files.templateFiles.end())
    {
        documentState_.files.removedTemplateFiles.push_back(fileIt->second.lexically_normal());
        documentState_.files.templateFiles.erase(fileIt);
    }

    documentState_.loaded.document.reticleLibrary.erase(reticleId);

    if (documentState_.loaded.document.reticleLibrary.empty())
    {
        SelectPage(std::clamp(documentState_.selection.pageIndex,
                              0,
                              std::max(0, static_cast<int>(documentState_.loaded.document.pages.size()) - 1)));
        RebuildStatus("Library reticle '" + reticleId + "' deleted.", false);
        return;
    }

    std::vector<std::string> remainingTemplateIds;
    remainingTemplateIds.reserve(documentState_.loaded.document.reticleLibrary.size());
    for (const auto& entry : documentState_.loaded.document.reticleLibrary)
    {
        remainingTemplateIds.push_back(entry.first);
    }
    std::sort(remainingTemplateIds.begin(), remainingTemplateIds.end());
    SelectLibraryReticle(remainingTemplateIds.front());
    RebuildStatus("Library reticle '" + reticleId + "' deleted.", false);
}

editor::SidebarFilterQuery EditorApplication::ResolveSidebarFilter() const
{
    // The guided tutorial relies on every halo target staying visible, so the filter is neutralized
    // (and the input is disabled and cleared in the sidebar) while the coach is running.
    if (tutorial_->IsCoachVisible())
    {
        return {};
    }

    return editor::ParseSidebarFilter(std::string_view(layoutState_.sidebarFilter.data()));
}

std::vector<std::string> EditorApplication::CollectNormalizedPageIds() const
{
    std::vector<std::string> normalizedPageIds;
    normalizedPageIds.reserve(documentState_.loaded.document.pages.size());
    for (const mfd::PageDefinition& page : documentState_.loaded.document.pages)
    {
        normalizedPageIds.push_back(
            NormalizeEditorIdentifier(page.normalizedName.empty() ? page.name : page.normalizedName));
    }

    return normalizedPageIds;
}

bool EditorApplication::PageMatchesSidebarFilter(const int pageIndex,
                                                 const mfd::PageDefinition& page,
                                                 const editor::SidebarFilterQuery& filter,
                                                 const editor::SidebarProblemSummary& problems) const
{
    if (!editor::SidebarFilterShowsPages(filter.scope))
    {
        return false;
    }

    if (filter.scope == editor::SidebarFilterScope::Problems &&
        !editor::SidebarProblemSummaryHasPage(problems, pageIndex))
    {
        return false;
    }

    if (filter.text.empty())
    {
        return true;
    }

    return ContainsCaseInsensitive(page.name, filter.text) || ContainsCaseInsensitive(page.title, filter.text);
}

bool EditorApplication::LibraryReticleMatchesSidebarFilter(const std::string& templateId,
                                                           const editor::SidebarFilterQuery& filter,
                                                           const editor::SidebarProblemSummary& problems) const
{
    if (!editor::SidebarFilterShowsReticles(filter.scope))
    {
        return false;
    }

    if (filter.scope == editor::SidebarFilterScope::Problems &&
        !editor::SidebarProblemSummaryHasReticle(problems, NormalizeEditorIdentifier(templateId)))
    {
        return false;
    }

    if (filter.text.empty())
    {
        return true;
    }

    return ContainsCaseInsensitive(templateId, filter.text);
}

int EditorApplication::CountVisibleSidebarPages(const editor::SidebarFilterQuery& filter,
                                                const editor::SidebarProblemSummary& problems) const
{
    int visible = 0;
    for (int pageIndex = 0; pageIndex < static_cast<int>(documentState_.loaded.document.pages.size()); ++pageIndex)
    {
        const mfd::PageDefinition& page = documentState_.loaded.document.pages[static_cast<std::size_t>(pageIndex)];
        if (PageMatchesSidebarFilter(pageIndex, page, filter, problems))
        {
            ++visible;
        }
    }

    return visible;
}

int EditorApplication::CountVisibleSidebarReticles(const editor::SidebarFilterQuery& filter,
                                                   const editor::SidebarProblemSummary& problems) const
{
    int visible = 0;
    for (const auto& entry : documentState_.loaded.document.reticleLibrary)
    {
        if (LibraryReticleMatchesSidebarFilter(entry.first, filter, problems))
        {
            ++visible;
        }
    }

    return visible;
}

void EditorApplication::DrawPageTree(const editor::SidebarFilterQuery& filter,
                                     const editor::SidebarProblemSummary& problems)
{
    const editor::ReticleUsageHighlightResult* usageHighlight =
        layoutState_.pagePreviewViewOptions.highlightReticleUsages ? ResolveReticleUsageHighlight() : nullptr;

    const bool filterActive = editor::SidebarFilterIsActive(filter);
    bool openedFirstFilterMatch = false;

    for (int pageIndex = 0; pageIndex < static_cast<int>(documentState_.loaded.document.pages.size()); ++pageIndex)
    {
        const auto& page = documentState_.loaded.document.pages[static_cast<std::size_t>(pageIndex)];
        if (!PageMatchesSidebarFilter(pageIndex, page, filter, problems))
        {
            continue;
        }

        // Keep the branch that owns the current selection expanded so it never scrolls out of reach,
        // and open the first filtered match so search results surface without a manual click.
        const bool selectionInsidePage =
            documentState_.selection.pageIndex == pageIndex &&
            (documentState_.selection.kind == SelectionKind::PageReticle ||
             documentState_.selection.kind == SelectionKind::PageTitle ||
             documentState_.selection.kind == SelectionKind::PageStrobe);
        if (selectionInsidePage)
        {
            ImGui::SetNextItemOpen(true, ImGuiCond_Always);
        }
        else if (filterActive && !openedFirstFilterMatch)
        {
            ImGui::SetNextItemOpen(true, ImGuiCond_Always);
            openedFirstFilterMatch = true;
        }

        const bool pageHasProblems = editor::SidebarProblemSummaryHasPage(problems, pageIndex);

        ImGuiTreeNodeFlags flags =
            ImGuiTreeNodeFlags_OpenOnArrow |
            ImGuiTreeNodeFlags_OpenOnDoubleClick |
            ImGuiTreeNodeFlags_SpanAvailWidth |
            ImGuiTreeNodeFlags_AllowOverlap;

        if (documentState_.selection.kind == SelectionKind::Page && documentState_.selection.pageIndex == pageIndex)
        {
            flags |= ImGuiTreeNodeFlags_Selected;
        }

        const std::string pageLabel = page.title.empty() ? page.name : page.title;
        const bool pageUsesSelectedReticle =
            usageHighlight != nullptr &&
            std::any_of(usageHighlight->pages.begin(),
                        usageHighlight->pages.end(),
                        [pageIndex](const editor::ReticleUsageHighlightPage& usagePage)
                        {
                            return usagePage.currentPageIndex == pageIndex;
                        });
        if (pageUsesSelectedReticle)
        {
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.95f, 0.78f, 0.38f, 1.0f));
        }
        const bool open = ImGui::TreeNodeEx((pageLabel + "##page_" + std::to_string(pageIndex)).c_str(), flags);
        if (pageUsesSelectedReticle)
        {
            ImGui::PopStyleColor();
        }
        ShowItemTooltip("Click to focus the page inspector. Use the arrow or double-click to expand its reticles.");
        if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen())
        {
            SelectPage(pageIndex);
        }

        if (pageHasProblems)
        {
            ImGui::SameLine();
            ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.35f, 1.0f), "!");
            ShowItemTooltip("This page has validation problems. Open the Problems panel to review them.");
        }

        if (ImGui::BeginPopupContextItem(("PageContextMenu##" + std::to_string(pageIndex)).c_str()))
        {
            if (ImGui::MenuItem("Rename page globally..."))
            {
                SelectPage(pageIndex);
                OpenPageRenamePopup(pageIndex);
            }

            if (ImGui::MenuItem("Remove page from window"))
            {
                SelectPage(pageIndex);
                OpenPageManagementPopup(PageManagementAction::RemoveFromWindow, pageIndex);
            }

            if (ImGui::MenuItem("Delete page asset..."))
            {
                SelectPage(pageIndex);
                OpenPageManagementPopup(PageManagementAction::DeleteAsset, pageIndex);
            }

            ImGui::EndPopup();
        }

        // Page rename/remove/delete actions live on the Pages header toolbar (DrawPageActionToolbar),
        // next to the add-page glyph, so the rows stay uncluttered while a page is selected.
        if (open)
        {
            ImGui::TextDisabled("file: %s", pageIndex < static_cast<int>(documentState_.files.pageFiles.size())
                                              ? documentState_.files.pageFiles[static_cast<std::size_t>(pageIndex)].filename().string().c_str()
                                              : "<missing>");

            {
                ImGuiTreeNodeFlags leafFlags =
                    ImGuiTreeNodeFlags_Leaf |
                    ImGuiTreeNodeFlags_NoTreePushOnOpen |
                    ImGuiTreeNodeFlags_SpanAvailWidth;
                if (documentState_.selection.kind == SelectionKind::PageTitle && documentState_.selection.pageIndex == pageIndex)
                {
                    leafFlags |= ImGuiTreeNodeFlags_Selected;
                }

                const std::string titleLabel = "title chrome##title_" + std::to_string(pageIndex);
                ImGui::TreeNodeEx(titleLabel.c_str(), leafFlags);
                const mfd::ReticleGroup& titleReticle = BuildPageTitlePreviewReticle(page);
                DrawReticleHoverPreviewTooltip(titleReticle, "Page title", ToRayColor(page.backgroundColor));
                if (ImGui::IsItemClicked())
                {
                    SelectPageTitle(pageIndex);
                    if (page.name == "Page1" && tutorial_->MatchesTarget("page_select_title_chrome"))
                    {
                        tutorial_->CompleteStep();
                    }
                }

                ImGui::SameLine();
                ImGui::TextDisabled("[%s%s]",
                                    PageTitleDecorationLabel(page.titleDisplay.decoration),
                                    page.titleDisplay.visible ? "" : " hidden");
            }

            for (int reticleIndex = 0; reticleIndex < static_cast<int>(page.staticReticles.size()); ++reticleIndex)
            {
                const auto& reticle = page.staticReticles[static_cast<std::size_t>(reticleIndex)];
                const bool reticleSelectable = IsPageReticleSelectableInCurrentFocus(page, reticle);
                ImGuiTreeNodeFlags leafFlags =
                    ImGuiTreeNodeFlags_Leaf |
                    ImGuiTreeNodeFlags_NoTreePushOnOpen |
                    ImGuiTreeNodeFlags_SpanAvailWidth |
                    ImGuiTreeNodeFlags_AllowOverlap;
                if (HasSelectedPageReticle(pageIndex, reticleIndex))
                {
                    leafFlags |= ImGuiTreeNodeFlags_Selected;
                }

                const std::string reticleLabel =
                    (reticle.id.empty() ? "reticle" : reticle.id) + "##reticle_" +
                    std::to_string(pageIndex) + "_" + std::to_string(reticleIndex);
                ImGui::BeginDisabled(!reticleSelectable);
                ImGui::TreeNodeEx(reticleLabel.c_str(), leafFlags);
                const ImVec2 reticleRowMin = ImGui::GetItemRectMin();
                const ImVec2 reticleRowMax = ImGui::GetItemRectMax();
                DrawReticleHoverPreviewTooltip(
                    reticle,
                    std::string("Page reticle: ") + (reticle.id.empty() ? "reticle" : reticle.id),
                    ToRayColor(page.backgroundColor));
                if (reticleSelectable && ImGui::IsItemClicked())
                {
                    if (ImGui::GetIO().KeyCtrl)
                    {
                        TogglePageReticleSelection(pageIndex, reticleIndex);
                    }
                    else
                    {
                        SelectPageReticle(pageIndex, reticleIndex);
                    }
                }

                if (!reticle.layerId.empty())
                {
                    ImGui::SameLine();
                    const auto* layer = editor::app::FindEditorLayer(page, reticle.layerId);
                    const bool layerVisible = !layer || layer->visible;
                    ImGui::TextDisabled("[%s%s]",
                                        reticle.layerId.c_str(),
                                        layerVisible ? "" : " hidden");
                }
                ImGui::EndDisabled();

                if (reticleSelectable &&
                    (HasSelectedPageReticle(pageIndex, reticleIndex) ||
                     ImGui::IsMouseHoveringRect(reticleRowMin, reticleRowMax)))
                {
                    const std::string suffix =
                        "##page_reticle_row_" + std::to_string(pageIndex) + "_" + std::to_string(reticleIndex);
                    const float iconSize = BeginRowIconStrip(reticleRowMin, reticleRowMax, 2);
                    if (IconButton(("copy" + suffix).c_str(), EditorIcon::Copy, "Copy this page reticle.", true, iconSize))
                    {
                        SelectPageReticle(pageIndex, reticleIndex);
                        CopySelectedPageReticles();
                    }
                    ImGui::SameLine();
                    if (IconButton(("delete" + suffix).c_str(), EditorIcon::Delete, "Delete this reticle from the page.", true, iconSize))
                    {
                        SelectPageReticle(pageIndex, reticleIndex);
                        DeleteSelection();
                    }
                }
            }

            for (std::size_t strobeIndex = 0; strobeIndex < page.strobes.size(); ++strobeIndex)
            {
                const mfd::PageStrobeDefinition& strobe = page.strobes[strobeIndex];
                const mfd::ReticleGroup& strobeReticle = strobe.reticle;
                const bool strobeSelectable = true;
                ImGuiTreeNodeFlags leafFlags =
                    ImGuiTreeNodeFlags_Leaf |
                    ImGuiTreeNodeFlags_NoTreePushOnOpen |
                    ImGuiTreeNodeFlags_SpanAvailWidth;
                if (documentState_.selection.kind == SelectionKind::PageStrobe &&
                    documentState_.selection.pageIndex == pageIndex &&
                    documentState_.selection.pageReticleIndex == static_cast<int>(strobeIndex))
                {
                    leafFlags |= ImGuiTreeNodeFlags_Selected;
                }

                const std::string strobeLabel =
                    "strobe: " + PageStrobeDisplayLabel(page, strobe, strobeIndex) +
                    "##strobe_" + std::to_string(pageIndex) + "_" + std::to_string(strobeIndex);
                ImGui::BeginDisabled(!strobeSelectable);
                ImGui::TreeNodeEx(strobeLabel.c_str(), leafFlags);
                DrawReticleHoverPreviewTooltip(
                    strobeReticle,
                    std::string("Page strobe: ") + PageStrobeDisplayLabel(page, strobe, strobeIndex),
                    ToRayColor(page.backgroundColor));
                if (strobeSelectable && ImGui::IsItemClicked())
                {
                    SelectPageStrobe(pageIndex, static_cast<int>(strobeIndex));
                }
                ImGui::EndDisabled();
            }

            ImGui::TreePop();
        }
    }
}

void EditorApplication::DrawLibraryTree(const editor::SidebarFilterQuery& filter,
                                       const editor::SidebarProblemSummary& problems)
{
    const bool filterActive = editor::SidebarFilterIsActive(filter);

    std::vector<std::string> templateIds;
    templateIds.reserve(documentState_.loaded.document.reticleLibrary.size());
    for (const auto& entry : documentState_.loaded.document.reticleLibrary)
    {
        if (!LibraryReticleMatchesSidebarFilter(entry.first, filter, problems))
        {
            continue;
        }

        templateIds.push_back(entry.first);
    }
    std::sort(templateIds.begin(), templateIds.end());

    if (templateIds.empty())
    {
        ImGui::TextDisabled(filterActive ? "No reticle matches the filter." : "No library reticle yet.");
        return;
    }

    for (const auto& templateId : templateIds)
    {
        const bool selected =
            documentState_.selection.libraryBrowserReticleId == templateId ||
            (((documentState_.selection.kind == SelectionKind::LibraryReticle || documentState_.selection.kind == SelectionKind::LibraryPrimitive) &&
              documentState_.selection.libraryReticleId == templateId) &&
             documentState_.selection.libraryBrowserReticleId.empty());
        ImGuiTreeNodeFlags flags =
            ImGuiTreeNodeFlags_Leaf |
            ImGuiTreeNodeFlags_NoTreePushOnOpen |
            ImGuiTreeNodeFlags_SpanAvailWidth |
            ImGuiTreeNodeFlags_AllowOverlap;
        if (selected)
        {
            flags |= ImGuiTreeNodeFlags_Selected;
        }

        ImGui::TreeNodeEx((templateId + "##library").c_str(), flags);
        const auto libraryIt = documentState_.loaded.document.reticleLibrary.find(templateId);
        if (libraryIt != documentState_.loaded.document.reticleLibrary.end())
        {
            DrawReticleHoverPreviewTooltip(
                libraryIt->second,
                std::string("Library reticle: ") + templateId,
                Color {10, 18, 24, 255});
        }
        if (ImGui::IsItemClicked())
        {
            documentState_.selection.libraryBrowserReticleId = templateId;
            if (documentState_.selection.kind != SelectionKind::LibraryReticle && documentState_.selection.kind != SelectionKind::LibraryPrimitive)
            {
                documentState_.selection.libraryReticleId = templateId;
            }
            if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
            {
                SelectLibraryReticle(templateId);
            }
        }

        if (editor::SidebarProblemSummaryHasReticle(problems, NormalizeEditorIdentifier(templateId)))
        {
            ImGui::SameLine();
            ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.35f, 1.0f), "!");
            ShowItemTooltip("This library reticle has validation problems. Open the Problems panel to review them.");
        }

        if (ImGui::BeginDragDropSource())
        {
            ImGui::SetDragDropPayload("MFD_LIBRARY_RETICLE", templateId.c_str(), templateId.size() + 1);
            ImGui::Text("Drop '%s' on the page", templateId.c_str());
            ImGui::EndDragDropSource();
        }

        if (ImGui::BeginPopupContextItem(("LibraryReticleContextMenu##" + templateId).c_str()))
        {
            if (ImGui::MenuItem("Copy reticle", "Ctrl+C"))
            {
                SelectLibraryReticle(templateId);
                CopySelectedLibraryReticle();
            }

            if (ImGui::MenuItem("Paste copied reticle", "Ctrl+V", false, clipboardState_.libraryReticleClipboard.has_value()))
            {
                SelectLibraryReticle(templateId, false);
                PasteCopiedLibraryReticle();
            }

            ImGui::Separator();

            if (ImGui::MenuItem("Rename reticle globally..."))
            {
                SelectLibraryReticle(templateId);
                OpenReticleRenamePopup(templateId);
            }

            if (ImGui::MenuItem("Delete library reticle"))
            {
                SelectLibraryReticle(templateId);
                DeleteSelectedLibraryReticle();
            }

            ImGui::EndPopup();
        }

        // Template rename/duplicate/delete actions live on the Reticle-library header toolbar
        // (DrawLibraryActionToolbar), next to the add-reticle glyph, so the rows stay uncluttered.
    }
}

void EditorApplication::RebuildStatus(std::string message, const bool isError)
{
    workflowState_.statusMessage = std::move(message);
    workflowState_.statusIsError = isError;
}

void EditorApplication::EnsurePreviewTexture(const int width, const int height)
{
    if (previewState_.previewTextureReady &&
        previewState_.previewTexture.texture.width == width &&
        previewState_.previewTexture.texture.height == height)
    {
        return;
    }

    ReleasePreviewTexture();
    previewState_.previewTextureStencilReady = false;
    previewState_.previewTexture = mfd::LoadRenderTextureWithStencil(width, height, &previewState_.previewTextureStencilReady);
    previewState_.previewTextureReady = previewState_.previewTexture.texture.id != 0;
}

void EditorApplication::ReleasePreviewTexture()
{
    const bool windowReady = IsWindowReady();
    if (previewState_.previewTextureReady)
    {
        if (windowReady)
        {
            UnloadRenderTexture(previewState_.previewTexture);
        }
        previewState_.previewTexture = {};
    }

    previewState_.previewTextureReady = false;
    previewState_.previewTextureStencilReady = false;
}

void EditorApplication::EnsureTooltipPreviewTexture(const int width, const int height)
{
    if (previewState_.tooltipPreviewTextureReady &&
        previewState_.tooltipPreviewTexture.texture.width == width &&
        previewState_.tooltipPreviewTexture.texture.height == height)
    {
        return;
    }

    ReleaseTooltipPreviewTexture();
    previewState_.tooltipPreviewTextureStencilReady = false;
    previewState_.tooltipPreviewTexture =
        mfd::LoadRenderTextureWithStencil(width, height, &previewState_.tooltipPreviewTextureStencilReady);
    previewState_.tooltipPreviewTextureReady = previewState_.tooltipPreviewTexture.texture.id != 0;
}

void EditorApplication::ReleaseTooltipPreviewTexture()
{
    const bool windowReady = IsWindowReady();
    if (previewState_.tooltipPreviewTextureReady)
    {
        if (windowReady)
        {
            UnloadRenderTexture(previewState_.tooltipPreviewTexture);
        }
        previewState_.tooltipPreviewTexture = {};
    }

    previewState_.tooltipPreviewTextureReady = false;
    previewState_.tooltipPreviewTextureStencilReady = false;
}

void EditorApplication::ReleaseLayerPreviewTextures() noexcept
{
    const bool windowReady = IsWindowReady();
    for (LayerPreviewTextureSlot& slot : previewState_.layerPreviewTextures)
    {
        if (slot.ready)
        {
            if (windowReady)
            {
                UnloadRenderTexture(slot.texture);
            }
            slot.texture = {};
        }

        slot.ready = false;
        slot.stencilReady = false;
        slot.width = 0;
        slot.height = 0;
        slot.contentValid = false;
    }

    previewState_.layerPreviewTextures.clear();
}

void EditorApplication::InvalidateLayerPreviewThumbnails() noexcept
{
    ++previewState_.layerPreviewRevision;
    if (previewState_.layerPreviewRevision != 0U)
    {
        return;
    }

    // A wrap is practically unreachable, but resetting validity preserves the cache invariant.
    previewState_.layerPreviewRevision = 1U;
    for (LayerPreviewTextureSlot& slot : previewState_.layerPreviewTextures)
    {
        slot.contentValid = false;
    }
}

void AppendReticleRuntimeProblems(std::vector<editor::PagePreviewProblem>& messages,
                                  const mfd::ReticleGroup& reticle,
                                  const std::string_view ownerId)
{
    if (!mfd::runtime_validation::internal::IsValidTransform(reticle.transform))
    {
        PushProblem(messages, ownerId, "Reticle transform must stay finite and within runtime safety limits.");
    }
    if (!mfd::runtime_validation::internal::IsValidReticleOverrides(reticle.overrides))
    {
        PushProblem(messages, ownerId, "Reticle style overrides must stay within runtime safety limits.");
    }
    if (!mfd::runtime_validation::internal::IsValidReticleClipping(reticle.clipping))
    {
        PushProblem(messages, ownerId, "Reticle clipping id exceeds the runtime text budget.");
    }
    AppendPrimitiveProblems(messages, reticle.primitives, ownerId);
}

void EditorApplication::ReleasePreviewGpuResources() noexcept
{
    previewState_.previewBezierCache.Clear();
    previewState_.previewImageCache.Clear();
    previewState_.externalStreams.Clear();
    previewState_.previewTextLayoutCache.Clear();
    ReleaseLayerPreviewTextures();
    ReleaseTooltipPreviewTexture();
    ReleasePreviewTexture();
    ReleasePreviewFont();
}

const RenderTexture2D* EditorApplication::RenderLayerPreviewThumbnail(const std::size_t thumbnailIndex,
                                                                      const mfd::PageDefinition& page,
                                                                      const editor::LayerFocusStripEntry& entry,
                                                                      int width,
                                                                      int height)
{
    width = std::max(width, 1);
    height = std::max(height, 1);

    if (thumbnailIndex >= previewState_.layerPreviewTextures.size())
    {
        previewState_.layerPreviewTextures.resize(thumbnailIndex + 1U);
    }

    LayerPreviewTextureSlot& slot = previewState_.layerPreviewTextures[thumbnailIndex];
    if (!slot.ready || slot.width != width || slot.height != height)
    {
        if (slot.ready)
        {
            UnloadRenderTexture(slot.texture);
            slot.texture = {};
            slot.ready = false;
        }

        slot.stencilReady = false;
        slot.texture = mfd::LoadRenderTextureWithStencil(width, height, &slot.stencilReady);
        slot.ready = slot.texture.texture.id != 0;
        slot.width = width;
        slot.height = height;
        slot.contentValid = false;
    }

    if (!slot.ready)
    {
        return nullptr;
    }

    if (slot.Matches(page.name, entry, width, height, previewState_.layerPreviewRevision))
    {
        return &slot.texture;
    }

    LogicalBounds bounds;

    for (const mfd::ReticleGroup& reticle : page.staticReticles)
    {
        const bool matchesEntry = entry.fullView ? IsReticleVisibleInEditor(page, reticle) : (reticle.visible && reticle.layerId == entry.layerId);
        if (matchesEntry)
        {
            IncludeLogicalBounds(bounds, ComputeReticleWorldBounds(reticle));
        }
    }

    mfd::PageViewState previewView = bounds.valid ? MakeViewFittingBounds(bounds, width, height) : mfd::PageViewState {};
    previewView.zoom = mfd::SanitizeZoom(previewView.zoom);
    const Color background = ToRayColor(page.backgroundColor);
    const bool drawDimmedLayer = !entry.fullView && !entry.visible;

    std::vector<int> orderedIndices;
    services_.pagePreviewDrawOrder.CollectStaticReticleDrawOrder(page, orderedIndices);

    BeginTextureMode(slot.texture);
    ClearBackground(background);
    {
        EnsurePreviewFont();
        ApplyPointFilterToFont(PreviewTextFont() == nullptr ? GetFontDefault() : *PreviewTextFont());

        // Layer-local clipping in a thumbnail must keep lower layers visible just like the main
        // preview: the restore callback repaints the background, then the strictly earlier-layer
        // reticles shown in this thumbnail, without re-applying their own clipping.
        std::size_t restoreLayerOrder = 0;
        bool restoreEraseLayerOnly = false;
        mfd::Canvas2D* canvasForRestore = nullptr;
        const auto restoreThumbnailBackground =
            [this, &page, &entry, &orderedIndices, background, width, height, drawDimmedLayer,
             &restoreLayerOrder, &restoreEraseLayerOnly, &canvasForRestore]()
        {
            DrawRectangle(0, 0, width, height, background);
            if (restoreEraseLayerOnly && canvasForRestore != nullptr)
            {
                RedrawEarlierThumbnailReticles(
                    page, entry, orderedIndices, *canvasForRestore, restoreLayerOrder, drawDimmedLayer);
            }
        };

        mfd::Canvas2D canvas(width,
                             height,
                             previewView,
                             PreviewTextFont(),
                             background,
                             slot.stencilReady,
                             &previewState_.previewBezierCache,
                             &previewState_.previewImageCache,
                             &previewState_.previewTextLayoutCache,
                             restoreThumbnailBackground);
        canvasForRestore = &canvas;


        for (const int reticleIndex : orderedIndices)
        {
            const mfd::ReticleGroup& reticle = page.staticReticles[static_cast<std::size_t>(reticleIndex)];
            const bool matchesEntry = entry.fullView ? IsReticleVisibleInEditor(page, reticle) : (reticle.visible && reticle.layerId == entry.layerId);
            if (!matchesEntry)
            {
                continue;
            }

            restoreLayerOrder = PageLayerRenderOrder(page, reticle.layerId);
            restoreEraseLayerOnly = reticle.clipping.eraseLayerOnly;

            if (drawDimmedLayer)
            {
                canvas.DrawReticle(MakeDimmedReticlePreviewCopy(reticle, 0.38f));
            }
            else
            {
                canvas.DrawReticle(reticle);
            }
        }
    }
    EndTextureMode();
    slot.MarkRendered(page.name, entry, previewState_.layerPreviewRevision);

    return &slot.texture;
}

void EditorApplication::ApplyPreviewFontFile(std::filesystem::path fontFile)
{
    if (!fontFile.empty())
    {
        fontFile = fontFile.lexically_normal();
    }

    if (previewState_.previewFontFile == fontFile)
    {
        return;
    }

    previewState_.previewTextLayoutCache.Clear();
    InvalidateLayerPreviewThumbnails();
    ReleasePreviewFont();
    previewState_.previewFontFile = std::move(fontFile);
    previewState_.previewTextLayoutCache.SetOutlineFontSource(previewState_.previewFontFile);
    previewState_.previewFontLoadAttempted = false;
}

void EditorApplication::EnsurePreviewFont()
{
    if (previewState_.previewFontReady || previewState_.previewFontLoadAttempted || previewState_.previewFontFile.empty() || !IsWindowReady())
    {
        return;
    }

    previewState_.previewFontLoadAttempted = true;
    const std::string path = previewState_.previewFontFile.string();
    Font loadedFont = LoadFont(path.c_str());
    if (loadedFont.texture.id == 0)
    {
        return;
    }

    ApplyPointFilterToFont(loadedFont);
    previewState_.previewFont = loadedFont;
    previewState_.previewFontReady = true;
}

void EditorApplication::ReleasePreviewFont() noexcept
{
    const bool windowReady = IsWindowReady();
    if (previewState_.previewFontReady)
    {
        if (windowReady)
        {
            UnloadFont(previewState_.previewFont);
        }
        previewState_.previewFont = {};
        previewState_.previewFontReady = false;
    }
}

const Font* EditorApplication::PreviewTextFont() const noexcept
{
    return previewState_.previewFontReady ? &previewState_.previewFont : nullptr;
}

float EditorApplication::MeasurePreviewTextWidthLogical(const mfd::TextGeometry& geometry)
{
    const mfd::Vec2 fallback = FallbackPreviewTextSizeLogical(geometry);
    if (!IsWindowReady())
    {
        return fallback.x;
    }

    const float fontSizePixels = std::max(
        1.0f,
        std::abs(geometry.fontSize * kPreviewTextMeasurementPixelsPerLogicalUnit));
    const float letterSpacingPixels =
        SanitizePreviewLetterSpacing(geometry.letterSpacing) * kPreviewTextMeasurementPixelsPerLogicalUnit;
    const mfd::CachedTextLayout& layout = previewState_.previewTextLayoutCache.ResolveStaticText(
        geometry.text,
        ResolvePreviewMeasurementFont(PreviewTextFont()),
        fontSizePixels,
        letterSpacingPixels,
        geometry.align);
    if (!std::isfinite(layout.size.x) || !std::isfinite(layout.size.y) ||
        layout.size.x <= 0.0f || layout.size.y <= 0.0f)
    {
        return fallback.x;
    }

    return std::max(0.03f, layout.size.x / kPreviewTextMeasurementPixelsPerLogicalUnit);
}

float EditorApplication::MeasurePreviewTextWidthLogical(const mfd::TimeGeometry& geometry)
{
    const mfd::Vec2 fallback = FallbackPreviewTextSizeLogical(geometry);
    if (!IsWindowReady())
    {
        return fallback.x;
    }

    const float fontSizePixels = std::max(
        1.0f,
        std::abs(geometry.fontSize * kPreviewTextMeasurementPixelsPerLogicalUnit));
    const float letterSpacingPixels =
        SanitizePreviewLetterSpacing(geometry.letterSpacing) * kPreviewTextMeasurementPixelsPerLogicalUnit;
    const mfd::CachedTextLayout& layout = previewState_.previewTextLayoutCache.ResolveTimeText(
        geometry,
        ResolvePreviewMeasurementFont(PreviewTextFont()),
        fontSizePixels,
        letterSpacingPixels);
    if (!std::isfinite(layout.size.x) || !std::isfinite(layout.size.y) ||
        layout.size.x <= 0.0f || layout.size.y <= 0.0f)
    {
        return fallback.x;
    }

    return std::max(0.03f, layout.size.x / kPreviewTextMeasurementPixelsPerLogicalUnit);
}

void EditorApplication::ResetPagePreviewView() noexcept
{
    layoutState_.pagePreviewView = {};
    if (const mfd::PageDefinition* page = ActivePage(); page != nullptr)
    {
        layoutState_.pagePreviewView = page->view;
        layoutState_.pagePreviewView.zoom = mfd::SanitizeZoom(layoutState_.pagePreviewView.zoom);
    }
}

void EditorApplication::ResetLibraryPreviewView() noexcept
{
    layoutState_.libraryPreviewView = {};
    layoutState_.libraryPreviewView.zoom = 1.0f;
}

std::vector<editor::PagePreviewProblem> EditorApplication::BuildPagePreviewProblems() const
{
    std::vector<editor::PagePreviewProblem> messages;
    if (!HasOpenWindow())
    {
        return messages;
    }

    if (!mfd::runtime_validation::IsValidWindowExtent(documentState_.loaded.window.width) ||
        !mfd::runtime_validation::IsValidWindowExtent(documentState_.loaded.window.height))
    {
        PushProblem(messages, "window", "Window size must stay within the runtime range [1, 16384].");
    }
    if (documentState_.loaded.window.commandTransports.udp.has_value() &&
        !mfd::IsValidUdpPayloadSize(documentState_.loaded.window.commandTransports.udp->maxPacketSize))
    {
        PushProblem(messages, "window", "Command UDP packet size must stay within [64, 65507].");
    }
    if (documentState_.loaded.window.feedbackTransports.udp.has_value() &&
        !mfd::IsValidUdpPayloadSize(documentState_.loaded.window.feedbackTransports.udp->maxPacketSize))
    {
        PushProblem(messages, "window", "Feedback UDP packet size must stay within [64, 65507].");
    }

    if (!documentState_.loaded.document.pages.empty() && documentState_.files.pageFiles.size() != documentState_.loaded.document.pages.size())
    {
        PushProblem(messages, "window", "Page file layout count must match the number of authored pages.");
    }

    std::unordered_set<std::string> pageNames;
    for (const mfd::PageDefinition& page : documentState_.loaded.document.pages)
    {
        const std::string pageId = PageProblemId(page);
        const std::string normalizedPageId =
            page.normalizedName.empty() ? NormalizeEditorIdentifier(page.name) : page.normalizedName;

        if (page.name.empty())
        {
            PushProblem(messages, pageId, "Page name cannot be empty.");
        }

        if (!mfd::runtime_validation::internal::IsValidPageView(page.view))
        {
            PushProblem(messages, pageId, "Page view must stay finite and within runtime safety limits.");
        }

        if (!pageNames.insert(normalizedPageId).second)
        {
            PushProblem(messages, pageId, "Page ids must stay unique.");
        }

        std::unordered_set<std::string> runtimeLayerIds;
        for (const mfd::PageLayerDefinition& layer : page.layers)
        {
            if (layer.id.empty())
            {
                PushProblem(messages, pageId, "Page layer ids cannot be empty.");
                continue;
            }

            if (!runtimeLayerIds.insert(NormalizeEditorIdentifier(layer.id)).second)
            {
                PushProblem(messages, pageId, "Page layer ids must stay unique inside one page.");
            }
        }

        std::unordered_set<std::string> editorLayerIds;
        for (const mfd::EditorLayerDefinition& layer : page.editor.layers)
        {
            if (layer.id.empty())
            {
                PushProblem(messages, pageId, "Editor layer ids cannot be empty.");
                continue;
            }

            const std::string normalizedLayerId = NormalizeEditorIdentifier(layer.id);
            if (!editorLayerIds.insert(normalizedLayerId).second)
            {
                PushProblem(messages, pageId, "Editor layer ids must stay unique inside one page.");
            }

            if (runtimeLayerIds.find(normalizedLayerId) == runtimeLayerIds.end())
            {
                PushProblem(messages, pageId, "Editor layer state must reference one runtime page layer.");
            }
        }

        std::unordered_set<std::string> blinkTypeNames;
        for (const mfd::PageBlinkDefinition& blinkType : page.blinkTypes)
        {
            const std::string normalizedBlinkName =
                blinkType.normalizedName.empty() ? NormalizeEditorIdentifier(blinkType.name) : blinkType.normalizedName;
            if (normalizedBlinkName.empty())
            {
                PushProblem(messages, pageId, "Blink type names cannot be empty.");
                continue;
            }

            if (!blinkTypeNames.insert(normalizedBlinkName).second)
            {
                PushProblem(messages, pageId, "Blink type names must stay unique inside one page.");
            }
        }

        if (!page.defaultBlinkTypeName.empty() &&
            mfd::FindPageBlinkDefinition(page, page.defaultBlinkTypeName) == nullptr)
        {
            PushProblem(messages, pageId, "The page default blink type must resolve inside the page blink catalog.");
        }

        std::unordered_set<std::string> dynamicTemplateIds;
        std::unordered_map<std::string, std::unordered_set<int>> dynamicBindingOrdersByLayer;
        for (const mfd::DynamicReticleLayerBinding& binding : page.dynamicReticleBindings)
        {
            if (binding.templateId.empty())
            {
                PushProblem(messages, pageId, "Page dynamic reticle bindings must define a template id.");
                continue;
            }

            const std::string normalizedTemplateId = NormalizeEditorIdentifier(binding.templateId);
            if (!dynamicTemplateIds.insert(normalizedTemplateId).second)
            {
                PushProblem(messages, pageId, "Page dynamic reticle binding template ids must stay unique inside one page.");
            }

            if (documentState_.loaded.document.reticleLibrary.find(binding.templateId) == documentState_.loaded.document.reticleLibrary.end())
            {
                PushProblem(messages, pageId, "Page dynamic reticle binding template ids must resolve inside the loaded reticle library.");
            }

            const std::string normalizedLayerId = NormalizeEditorIdentifier(binding.layerId);
            if (normalizedLayerId.empty())
            {
                PushProblem(messages, pageId, "Page dynamic reticle bindings must define a layer id.");
            }
            else if (runtimeLayerIds.find(normalizedLayerId) == runtimeLayerIds.end())
            {
                PushProblem(messages, pageId, "Page dynamic reticle bindings must reference one runtime page layer.");
            }

            if (!dynamicBindingOrdersByLayer[normalizedLayerId].insert(binding.orderInLayer).second)
            {
                PushProblem(messages, pageId, "Page dynamic reticle binding orderInLayer values must stay unique inside one layer.");
            }
        }

        std::unordered_set<std::string> reticleIds;
        for (const mfd::ReticleGroup& reticle : page.staticReticles)
        {
            const std::string reticleId = PageReticleProblemId(page, reticle);
            if (reticle.id.empty())
            {
                PushProblem(messages, pageId, "Page reticle ids cannot be empty.");
            }

            if (!reticleIds.insert(NormalizeEditorIdentifier(reticle.id)).second)
            {
                PushProblem(messages, reticleId, "Page reticle ids must stay unique inside one page.");
            }

            if (!reticle.sourceTemplateId.empty() &&
                documentState_.loaded.document.reticleLibrary.find(reticle.sourceTemplateId) == documentState_.loaded.document.reticleLibrary.end())
            {
                PushProblem(messages, reticleId, "Page reticle source template must resolve inside the loaded reticle library.");
            }

            const std::string normalizedLayerId = NormalizeEditorIdentifier(reticle.layerId);
            if (normalizedLayerId.empty())
            {
                PushProblem(messages, reticleId, "Page reticles must define a runtime layer id.");
            }
            else if (runtimeLayerIds.find(normalizedLayerId) == runtimeLayerIds.end())
            {
                PushProblem(messages, reticleId, "Page reticles must reference an existing runtime page layer.");
            }

            AppendReticleRuntimeProblems(messages, reticle, reticleId);
            if (reticle.clipping.mode != mfd::ReticleClipMode::None && mfd::ResolveClipPrimitive(reticle) == nullptr)
            {
                PushProblem(messages, reticleId, "Reticle clipping must reference an existing supported primitive.");
            }

            if (reticle.blink.enabled &&
                !reticle.blink.typeName.empty() &&
                mfd::FindPageBlinkDefinition(page, reticle.blink.typeName) == nullptr)
            {
                PushProblem(messages, reticleId, "Page reticle blink bindings must reference one page-local blink type.");
            }
        }

        for (const auto& strobe : page.strobes)
        {
            const std::string strobeId = pageId + "/strobe/" + NormalizeEditorIdentifier(strobe.name);
            AppendReticleRuntimeProblems(messages, strobe.reticle, strobeId);
            if (!mfd::runtime_validation::internal::IsValidStrobeCapture(strobe.capture))
            {
                PushProblem(messages, strobeId, "Strobe capture values must stay within runtime safety limits.");
            }
            if (!mfd::runtime_validation::internal::IsValidStrobeMagnet(strobe.magnet))
            {
                PushProblem(messages, strobeId, "Strobe magnet values must stay within runtime safety limits.");
            }

            if (strobe.reticle.blink.enabled &&
                !strobe.reticle.blink.typeName.empty() &&
                mfd::FindPageBlinkDefinition(page, strobe.reticle.blink.typeName) == nullptr)
            {
                PushProblem(messages,
                            strobeId,
                            "Page strobe blink bindings must reference one page-local blink type.");
            }

            if (strobe.reticle.clipping.mode != mfd::ReticleClipMode::None &&
                mfd::ResolveClipPrimitive(strobe.reticle) == nullptr)
            {
                PushProblem(messages, strobeId, "Page strobe clipping must reference an existing supported primitive.");
            }
        }
    }

    for (const auto& [templateId, reticle] : documentState_.loaded.document.reticleLibrary)
    {
        const std::string reticleId = ReticleAssetProblemId(templateId);
        if (NormalizeEditorIdentifier(templateId) != NormalizeEditorIdentifier(reticle.id))
        {
            PushProblem(messages, reticleId, "Reticle-library map key and reticle id must stay aligned.");
        }

        if (documentState_.files.templateFiles.find(templateId) == documentState_.files.templateFiles.end())
        {
            PushProblem(messages, reticleId, "Missing template file path for reticle asset.");
        }

        AppendReticleRuntimeProblems(messages, reticle, reticleId);
        if (reticle.clipping.mode != mfd::ReticleClipMode::None && mfd::ResolveClipPrimitive(reticle) == nullptr)
        {
            PushProblem(messages, reticleId, "Reticle clipping must reference an existing supported primitive.");
        }
    }

    return messages;
}

void EditorApplication::DrawPagePreviewBackgroundGuides(const ViewportState& viewport, const mfd::PageDefinition& page)
{
    DrawRectangle(
        0,
        0,
        previewState_.previewTexture.texture.width,
        previewState_.previewTexture.texture.height,
        ToRayColor(page.backgroundColor));

    if (layoutState_.pagePreviewViewOptions.showGrid)
    {
        editor::app::DrawViewportGrid(
            MakeViewportGridInput(viewport, layoutState_.pagePreviewViewOptions),
            ToRayColor(page.backgroundColor));
    }

    if (layoutState_.pagePreviewViewOptions.showPageBorder)
    {
        editor::app::DrawViewportPageBorder(
            MakeViewportGridInput(viewport, layoutState_.pagePreviewViewOptions),
            editor::app::ComputePageBorderHalfExtent(
                documentState_.loaded.window.width, documentState_.loaded.window.height),
            ToRayColor(page.backgroundColor));
    }
}

void EditorApplication::RedrawEarlierLayerReticlesForClipRestore(const mfd::PageDefinition& page,
                                                                 mfd::Canvas2D& canvas,
                                                                 const std::size_t currentLayerOrder)
{
    for (const int reticleIndex : previewState_.orderedStaticReticleIndices)
    {
        const mfd::ReticleGroup& reticle = page.staticReticles[static_cast<std::size_t>(reticleIndex)];
        if (!IsReticleVisibleInEditor(page, reticle))
        {
            continue;
        }

        if (PageLayerRenderOrder(page, reticle.layerId) >= currentLayerOrder)
        {
            continue;
        }

        if (ShouldDimPageReticleInCurrentFocus(page, reticle))
        {
            canvas.DrawReticleWithoutClipping(MakeDimmedReticlePreviewCopy(reticle, 0.30f), true);
        }
        else
        {
            canvas.DrawReticleWithoutClipping(reticle, true);
        }
    }
}

void EditorApplication::RedrawEarlierThumbnailReticles(const mfd::PageDefinition& page,
                                                       const editor::LayerFocusStripEntry& entry,
                                                       const std::vector<int>& orderedIndices,
                                                       mfd::Canvas2D& canvas,
                                                       const std::size_t currentLayerOrder,
                                                       const bool dimmed)
{
    for (const int reticleIndex : orderedIndices)
    {
        const mfd::ReticleGroup& reticle = page.staticReticles[static_cast<std::size_t>(reticleIndex)];
        const bool matchesEntry =
            entry.fullView ? IsReticleVisibleInEditor(page, reticle) : (reticle.visible && reticle.layerId == entry.layerId);
        if (!matchesEntry || PageLayerRenderOrder(page, reticle.layerId) >= currentLayerOrder)
        {
            continue;
        }

        if (dimmed)
        {
            canvas.DrawReticleWithoutClipping(MakeDimmedReticlePreviewCopy(reticle, 0.38f), true);
        }
        else
        {
            canvas.DrawReticleWithoutClipping(reticle, true);
        }
    }
}

void EditorApplication::DrawPagePreview(const ViewportState& viewport)
{
    using editor::tutorial::TutorialStepId;

    const mfd::PageDefinition* page = ActivePage();
    if (page == nullptr)
    {
        return;
    }

    previewState_.widgetInteractionLayoutValid = false;
    previewState_.widgetInteractionLayouts.clear();

    EnsurePreviewTexture(static_cast<int>(viewport.size.x), static_cast<int>(viewport.size.y));
    if (!previewState_.previewTextureReady)
    {
        return;
    }

    for (const auto& resource : documentState_.files.stagedResources)
        previewState_.previewImageCache.Preload(resource.first, resource.second);
    previewState_.externalStreams.BeginFrame();
    for (const auto& reticle : page->staticReticles)
        previewState_.externalStreams.Observe(reticle, IsReticleVisibleInEditor(*page, reticle));
    for (const auto& strobe : page->strobes)
        previewState_.externalStreams.Observe(strobe.reticle, IsPageStrobeVisibleInEditor(*page, strobe));

    BeginTextureMode(previewState_.previewTexture);
    ClearBackground(ToRayColor(page->backgroundColor));

    {
        std::vector<mfd::api1::ContainerLayoutNode> containerLayouts;
        std::string containerLayoutError;
        bool widgetLayoutValid = false;
        auto previewNodes = page->containers;
        std::vector<mfd::ReticleGroup> widgetVisuals(page->widgets.size());
        if (page->widgets.empty())
        {
            if (!mfd::api1::ContainerLayoutEngine {}.Evaluate(page->containers, containerLayouts, containerLayoutError)) containerLayouts.clear();
        }
        else if (mfd::api1::EvaluateWidgetLayout(page->containers, page->widgets, containerLayouts, containerLayoutError))
        {
            widgetLayoutValid = true;
            previewNodes = mfd::api1::ProjectWidgetLayoutNodes(page->containers, page->widgets);
            widgetPreviewController_.Synchronize(page->widgets);
            for (const auto& layout : containerLayouts)
            {
                if (layout.sourceIndex < page->containers.size()) continue;
                const auto index = layout.sourceIndex - page->containers.size();
                auto state = widgetPreviewController_.PreviewState(
                    index, page->widgets[index], layout.effectiveVisible, layout.effectiveEnabled);
                if (!widgetPreviewController_.Enabled() &&
                    documentState_.selection.kind == SelectionKind::Widget &&
                    documentState_.selection.widgetId == page->widgets[index].id && widgetDraft_.edit_definition)
                {
                    state.hovered = widgetDraft_.visual_state == 1; state.pressed = widgetDraft_.visual_state == 2;
                    state.confirmed.checked = widgetDraft_.visual_state == 3; state.enabled = layout.effectiveEnabled && widgetDraft_.visual_state != 4;
                    state.confirmed.warning = widgetDraft_.visual_state == 5; state.pending = widgetDraft_.visual_state == 6;
                }
                widgetVisuals[index] = mfd::api1::BuildWidgetVisual(page->widgets[index], state, layout.bounds);
            }
        }
        for (const auto& visual : widgetVisuals) previewState_.externalStreams.Observe(visual, visual.visible);
        previewState_.externalStreams.Update();
        DrawPagePreviewBackgroundGuides(viewport, *page);

        EnsurePreviewFont();
        ApplyPointFilterToFont(PreviewTextFont() == nullptr ? GetFontDefault() : *PreviewTextFont());

        // Layer-local clipping needs a per-reticle restore: redraw the editor guides, then the
        // visible reticles of strictly earlier layers when the current layer erases its own content
        // only. The mutable values below are refreshed before each clipping draw call.
        std::size_t restoreLayerOrder = 0;
        bool restoreEraseLayerOnly = false;
        mfd::Canvas2D* canvasForRestore = nullptr;
        const auto drawWidgetLeaf = [&canvasForRestore, &widgetVisuals, first = page->containers.size()](const std::size_t source)
        {
            if (canvasForRestore && source >= first && source - first < widgetVisuals.size())
                canvasForRestore->DrawReticleWithoutClipping(widgetVisuals[source - first], widgetVisuals[source - first].visible);
        };
        const auto restoreClippedPreviewBackground =
            [this,
             page,
             &viewport,
             &containerLayouts,
             &previewNodes,
             &drawWidgetLeaf,
             &restoreLayerOrder,
             &restoreEraseLayerOnly,
             &canvasForRestore]()
        {
            DrawPagePreviewBackgroundGuides(viewport, *page);
            mfd::detail::DrawContainerDecorations(
                previewNodes, containerLayouts, viewport.view,
                previewState_.previewTexture.texture.width, previewState_.previewTexture.texture.height, {}, drawWidgetLeaf);
            if (restoreEraseLayerOnly && canvasForRestore != nullptr)
            {
                RedrawEarlierLayerReticlesForClipRestore(*page, *canvasForRestore, restoreLayerOrder);
            }
        };

        mfd::Canvas2D canvas(
            previewState_.previewTexture.texture.width,
            previewState_.previewTexture.texture.height,
            viewport.view,
            PreviewTextFont(),
            ToRayColor(page->backgroundColor),
            previewState_.previewTextureStencilReady,
            &previewState_.previewBezierCache,
            &previewState_.previewImageCache,
            &previewState_.previewTextLayoutCache,
            restoreClippedPreviewBackground, mfd::detail::kMaxCanvasDrawWorkUnits, &previewState_.externalStreams);
        canvasForRestore = &canvas;
        mfd::detail::DrawContainerDecorations(previewNodes, containerLayouts, viewport.view,
            previewState_.previewTexture.texture.width, previewState_.previewTexture.texture.height, {}, drawWidgetLeaf);
        services_.pagePreviewDrawOrder.CollectStaticReticleDrawOrder(*page, previewState_.orderedStaticReticleIndices);
        for (const int reticleIndex : previewState_.orderedStaticReticleIndices)
        {
            const mfd::ReticleGroup& reticle = page->staticReticles[static_cast<std::size_t>(reticleIndex)];
            if (!IsReticleVisibleInEditor(*page, reticle))
            {
                continue;
            }

            restoreLayerOrder = PageLayerRenderOrder(*page, reticle.layerId);
            restoreEraseLayerOnly = reticle.clipping.eraseLayerOnly;

            if (ShouldDimPageReticleInCurrentFocus(*page, reticle))
            {
                canvas.DrawReticle(MakeDimmedReticlePreviewCopy(reticle, 0.30f));
            }
            else
            {
                canvas.DrawReticle(reticle);
            }
        }

        // Strobes and the title chrome are not page layers: keep the historical guides-only restore.
        restoreEraseLayerOnly = false;
        for (const auto& strobe : page->strobes)
        {
            if (!IsPageStrobeVisibleInEditor(*page, strobe))
            {
                continue;
            }

            canvas.DrawReticle(strobe.reticle);
        }

        const mfd::ReticleGroup& titleReticle = BuildPageTitlePreviewReticle(*page);
        canvas.DrawReticle(titleReticle);
        if (widgetPreviewController_.Enabled() && widgetLayoutValid)
        {
            previewState_.widgetInteractionLayouts = std::move(containerLayouts);
            previewState_.widgetInteractionLayoutValid = true;
        }
    }
    EndTextureMode();
    previewState_.externalStreams.EndFrame();

    ImGui::Image(
        (ImTextureID)(uintptr_t)previewState_.previewTexture.texture.id,
        viewport.size,
        ImVec2(0.0f, 1.0f),
        ImVec2(1.0f, 0.0f));

    ImGui::SetCursorScreenPos(viewport.origin);
    ImGui::SetNextItemAllowOverlap();
    ImGui::InvisibleButton("PagePreviewInput", viewport.size);

    const ImVec2 mouse = ImGui::GetMousePos();
    const ImVec2 viewportMax(viewport.origin.x + viewport.size.x, viewport.origin.y + viewport.size.y);
    std::optional<mfd::Vec2> mouseLogical;
    if (IsPointInsideRect(mouse, viewport.origin, viewportMax))
    {
        mouseLogical = viewport.ToLogical(mouse);
    }

    tutorial_->DrawHalo(
        "page_preview_clip_source",
        "Right-click the circle reticle",
        "Open the clipping context menu on the tutorial mask so you can keep only the inside region.");

        if (ImGui::BeginDragDropTarget())
    {
        if (const ImGuiPayload* widgetPayload = ImGui::AcceptDragDropPayload("MFD_WIDGET_DEFINITION"))
        {
            if (widgetPayload->DataSize == sizeof(std::size_t))
            {
                // Same placement rule as reticle drops: logical pointer position, snapped when enabled.
                const ImVec2 dropMousePosition = ImGui::GetMousePos();
                std::optional<mfd::Vec2> dropPosition;
                if (IsPointInsideRect(dropMousePosition, viewport.origin, viewportMax))
                {
                    dropPosition = SnapToSharedGridIfEnabled(viewport.ToLogical(dropMousePosition),
                                                             layoutState_.pagePreviewViewOptions);
                }
                InsertWidgetDefinition(*static_cast<const std::size_t*>(widgetPayload->Data), dropPosition);
            }
        }
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("MFD_LIBRARY_RETICLE"))
        {
            const char* templateId = static_cast<const char*>(payload->Data);
            if (tutorial_->ShouldUseHighlightedAddToPageButton())
            {
                RebuildStatus("Tutorial: use the highlighted Add to active page button for this step.", true);
            }
            else
            {
                const ImVec2 dropMousePosition = ImGui::GetMousePos();
                const bool dropInsideViewport = IsPointInsideRect(dropMousePosition, viewport.origin, viewportMax);
                const mfd::Vec2 rawDropPosition =
                    dropInsideViewport ? viewport.ToLogical(dropMousePosition) : viewport.view.center;
                const mfd::Vec2 dropPosition =
                    SnapToSharedGridIfEnabled(rawDropPosition, layoutState_.pagePreviewViewOptions);
                if (CreatePageReticleInstanceFromTemplate(templateId, dropPosition) && !dropInsideViewport)
                {
                    RebuildStatus("Reticle '" + std::string(templateId) +
                                      "' was dropped outside the viewport and placed at the current page-view center.",
                                  false);
                }
            }
        }
        ImGui::EndDragDropTarget();
    }

    // Preview tools sit to the left of the help button; the toolbar reserves their leading slots
    // so the help/recenter pair and zoom label shift right to make room.
    const ViewportToolbarLayout toolLayout = ComputeViewportToolbarLayout(
        viewport.origin,
        mfd::SanitizeZoom(layoutState_.pagePreviewView.zoom),
        mouseLogical,
        kPagePreviewLeadingToolCount);
    switch (DrawViewportLeadingTools(
        toolLayout, layoutState_.armedPreviewTool, widgetPreviewController_.Enabled()))
    {
    case ViewportToolAction::ZoomBox:
        layoutState_.armedPreviewTool = layoutState_.armedPreviewTool == PreviewTool::ZoomBox
                                            ? PreviewTool::None
                                            : PreviewTool::ZoomBox;
        break;
    case ViewportToolAction::SmartSelect:
        layoutState_.armedPreviewTool = layoutState_.armedPreviewTool == PreviewTool::SmartSelect
                                            ? PreviewTool::None
                                            : PreviewTool::SmartSelect;
        break;
    case ViewportToolAction::FitToPage:
        FitActivePageContentToPageBorder();
        break;
    case ViewportToolAction::ToggleWidgetInteraction:
        layoutState_.armedPreviewTool = PreviewTool::None;
        widgetPreviewController_.SetEnabled(!widgetPreviewController_.Enabled());
        CancelPreviewInteraction();
        break;
    case ViewportToolAction::None:
        break;
    }

    if (DrawViewportToolbar(
        viewport.origin,
        mfd::SanitizeZoom(layoutState_.pagePreviewView.zoom),
        mouseLogical,
        "?##PagePreviewHelp",
        "R##PagePreviewRecenter",
        kPagePreviewHelpPopupId,
        false,
        kPagePreviewLeadingToolCount))
    {
        ResetPagePreviewView();
    }
}

void EditorApplication::DrawLibraryPreview(const ViewportState& viewport)
{
    const mfd::ReticleGroup* reticle = SelectedLibraryReticle();
    if (reticle == nullptr)
    {
        return;
    }

    EnsurePreviewTexture(static_cast<int>(viewport.size.x), static_cast<int>(viewport.size.y));
    if (!previewState_.previewTextureReady)
    {
        return;
    }

    const Color libraryPreviewBackground {10, 18, 24, 255};

    for (const auto& resource : documentState_.files.stagedResources)
        previewState_.previewImageCache.Preload(resource.first, resource.second);
    previewState_.externalStreams.BeginFrame();
    previewState_.externalStreams.Observe(*reticle, reticle->visible);
    previewState_.externalStreams.Update();

    BeginTextureMode(previewState_.previewTexture);
    ClearBackground(libraryPreviewBackground);

    // Same rationale as DrawPagePreview: keep the grid and page border visible even when a library
    // reticle clips part of the preview. Reused as the Canvas2D restore callback under an active stencil.
    const auto drawLibraryPreviewBackground = [this, &viewport, libraryPreviewBackground]()
    {
        DrawRectangle(
            0,
            0,
            previewState_.previewTexture.texture.width,
            previewState_.previewTexture.texture.height,
            libraryPreviewBackground);

        if (layoutState_.pagePreviewViewOptions.showGrid)
        {
            editor::app::DrawViewportGrid(
                MakeViewportGridInput(viewport, layoutState_.pagePreviewViewOptions),
                libraryPreviewBackground);
        }

        if (layoutState_.pagePreviewViewOptions.showPageBorder)
        {
            editor::app::DrawViewportPageBorder(
                MakeViewportGridInput(viewport, layoutState_.pagePreviewViewOptions),
                editor::app::ComputePageBorderHalfExtent(
                    documentState_.loaded.window.width, documentState_.loaded.window.height),
                libraryPreviewBackground);
        }
    };

    {
        drawLibraryPreviewBackground();

        EnsurePreviewFont();
        ApplyPointFilterToFont(PreviewTextFont() == nullptr ? GetFontDefault() : *PreviewTextFont());
        mfd::Canvas2D canvas(
            previewState_.previewTexture.texture.width,
            previewState_.previewTexture.texture.height,
            viewport.view,
            PreviewTextFont(),
            libraryPreviewBackground,
            previewState_.previewTextureStencilReady,
            &previewState_.previewBezierCache,
            &previewState_.previewImageCache,
            &previewState_.previewTextLayoutCache,
            drawLibraryPreviewBackground, mfd::detail::kMaxCanvasDrawWorkUnits, &previewState_.externalStreams);
        canvas.DrawReticle(*reticle);
    }
    EndTextureMode();
    previewState_.externalStreams.EndFrame();

    ImGui::Image(
        (ImTextureID)(uintptr_t)previewState_.previewTexture.texture.id,
        viewport.size,
        ImVec2(0.0f, 1.0f),
        ImVec2(1.0f, 0.0f));

    ImGui::SetCursorScreenPos(viewport.origin);
    ImGui::SetNextItemAllowOverlap();
    ImGui::InvisibleButton("LibraryPreviewInput", viewport.size);
    if (ImGui::IsItemHovered() && IsMouseButtonReleased(MOUSE_BUTTON_RIGHT))
    {
        if (layoutState_.suppressNextLibraryPreviewContextMenu)
        {
            layoutState_.suppressNextLibraryPreviewContextMenu = false;
        }
        else if (!ImGui::IsMouseDragging(ImGuiMouseButton_Right))
        {
            ImGui::OpenPopup("LibraryPreviewContextMenu");
        }
    }
    if (ImGui::BeginPopup("LibraryPreviewContextMenu"))
    {
        const bool hasSelectedPrimitive = documentState_.selection.kind == SelectionKind::LibraryPrimitive &&
                                          documentState_.selection.libraryReticleId == reticle->id &&
                                          SelectedLibraryPrimitive() != nullptr;
        if (ImGui::MenuItem(hasSelectedPrimitive ? "Copy primitive" : "Copy reticle", "Ctrl+C"))
        {
            if (hasSelectedPrimitive)
            {
                CopySelectedLibraryPrimitive();
            }
            else
            {
                CopySelectedLibraryReticle();
            }
        }
        ShowItemTooltip(
            hasSelectedPrimitive
                ? "Copy the focused primitive into the reticle-studio clipboard."
                : "Copy the current shared reticle template.");

        const bool canPasteCurrentSelection =
            hasSelectedPrimitive ? clipboardState_.libraryPrimitiveClipboard.has_value() : clipboardState_.libraryReticleClipboard.has_value();
        if (ImGui::MenuItem(hasSelectedPrimitive ? "Paste copied primitive" : "Paste copied reticle",
                            "Ctrl+V",
                            false,
                            canPasteCurrentSelection))
        {
            if (hasSelectedPrimitive)
            {
                PasteCopiedLibraryPrimitive();
            }
            else
            {
                PasteCopiedLibraryReticle();
            }
            ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
            return;
        }
        ShowItemTooltip(
            hasSelectedPrimitive
                ? "Paste the copied primitive into the current reticle template."
                : "Paste the copied shared reticle template as one new library entry.");

        ImGui::Separator();

        if (ImGui::MenuItem("Rename reticle globally..."))
        {
            OpenReticleRenamePopup(reticle->id);
        }

        if (hasSelectedPrimitive && ImGui::MenuItem("Delete primitive", "Del"))
        {
            DeleteSelectedLibraryPrimitive();
            ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
            return;
        }

        // Del targets the focused primitive, so the template entry only advertises it when no primitive is focused.
        if (ImGui::MenuItem("Delete library reticle", hasSelectedPrimitive ? nullptr : "Del"))
        {
            DeleteSelectedLibraryReticle();
            ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
            return;
        }

        ImGui::EndPopup();
    }

    const ImVec2 mouse = ImGui::GetMousePos();
    const ImVec2 viewportMax(viewport.origin.x + viewport.size.x, viewport.origin.y + viewport.size.y);
    std::optional<mfd::Vec2> mouseLogical;
    if (IsPointInsideRect(mouse, viewport.origin, viewportMax))
    {
        mouseLogical = viewport.ToLogical(mouse);
    }

    if (DrawViewportToolbar(
        viewport.origin,
        mfd::SanitizeZoom(layoutState_.libraryPreviewView.zoom),
        mouseLogical,
        "?##LibraryPreviewHelp",
        "R##LibraryPreviewRecenter",
        kLibraryPreviewHelpPopupId,
        true))
    {
        ResetLibraryPreviewView();
    }
}

void EditorApplication::ResetFocusedLevel1StudioView(const ViewportState& viewport) noexcept
{
    mfd::api1::ContainerRect bounds {{}, {0.5f, 0.5f}};
    bool hasBounds = false;

    if (documentState_.selection.kind == SelectionKind::WidgetDefinition)
    {
        const std::shared_ptr<const mfd::api1::WidgetDefinition> definition = SelectedWidgetDefinition(true);
        if (definition)
        {
            bounds.size = definition->preferredSize;
            hasBounds = true;
        }
    }
    else if (const mfd::PageDefinition* page = ActivePage(); page != nullptr)
    {
        if (ResolveFocusedLevel1StudioLayout(*page))
        {
            const auto& focusedLayouts = previewState_.focusedStudioLayoutCache.Layouts();
            if (!focusedLayouts.empty())
            {
                bounds = focusedLayouts.front().bounds;
                hasBounds = true;
            }
        }
    }

    layoutState_.focusedStudioView = hasBounds
                                         ? editor::app::ComputeFocusedStudioView(
                                               bounds, viewport.size.x, viewport.size.y, 0.72f)
                                         : mfd::PageViewState {};
    layoutState_.focusedStudioFitPending = false;
}

bool EditorApplication::ResolveFocusedLevel1StudioLayout(const mfd::PageDefinition& page)
{
    const bool containerStudio = documentState_.selection.kind == SelectionKind::Container;
    const std::optional<std::size_t> selectedSourceIndex = containerStudio
                                                               ? FindContainerSourceIndex(
                                                                     page, documentState_.selection.containerId)
                                                               : FindWidgetSourceIndex(
                                                                     page, documentState_.selection.widgetId);
    return selectedSourceIndex.has_value() &&
           previewState_.focusedStudioLayoutCache.Resolve(page, *selectedSourceIndex, containerStudio);
}

void EditorApplication::InvalidateFocusedLevel1StudioLayout() noexcept
{
    previewState_.focusedStudioLayoutCache.Invalidate();
}

void EditorApplication::DrawFocusedLevel1StudioPreview(const ViewportState& viewport)
{
    const mfd::PageDefinition* page = ActivePage();
    const bool definitionStudio = documentState_.selection.kind == SelectionKind::WidgetDefinition;
    if (page == nullptr && !definitionStudio)
    {
        return;
    }

    EnsurePreviewTexture(static_cast<int>(viewport.size.x), static_cast<int>(viewport.size.y));
    if (!previewState_.previewTextureReady)
    {
        return;
    }

    for (const auto& resource : documentState_.files.stagedResources)
    {
        previewState_.previewImageCache.Preload(resource.first, resource.second);
    }

    std::optional<mfd::ReticleGroup> isolatedWidgetVisual;
    const bool containerStudio = documentState_.selection.kind == SelectionKind::Container;

    if (containerStudio)
    {
        if (page == nullptr || !ResolveFocusedLevel1StudioLayout(*page))
        {
            return;
        }
    }
    else
    {
        mfd::api1::WidgetInstance previewWidget;
        mfd::api1::ContainerRect bounds;
        if (documentState_.selection.kind == SelectionKind::WidgetDefinition)
        {
            previewWidget.definition = SelectedWidgetDefinition(true);
            if (!previewWidget.definition)
            {
                return;
            }
            previewWidget.id = previewWidget.definition->id;
            bounds = {{}, previewWidget.definition->preferredSize};
        }
        else
        {
            if (page == nullptr)
            {
                return;
            }
            const mfd::api1::WidgetInstance* selectedWidget = SelectedWidget();
            if (selectedWidget == nullptr)
            {
                return;
            }
            previewWidget = *selectedWidget;
            if (!ResolveFocusedLevel1StudioLayout(*page))
            {
                return;
            }
            const auto& focusedLayouts = previewState_.focusedStudioLayoutCache.Layouts();
            if (focusedLayouts.empty())
            {
                return;
            }
            bounds = focusedLayouts.front().bounds;
        }

        mfd::api1::WidgetState state = mfd::api1::InitialWidgetState(previewWidget);
        ApplyFocusedWidgetVisualState(state, widgetDraft_.visual_state);
        isolatedWidgetVisual = mfd::api1::BuildWidgetVisual(previewWidget, state, bounds);
    }

    previewState_.externalStreams.BeginFrame();
    if (isolatedWidgetVisual)
    {
        previewState_.externalStreams.Observe(*isolatedWidgetVisual, isolatedWidgetVisual->visible);
    }
    if (containerStudio)
    {
        const auto& focusedCache = previewState_.focusedStudioLayoutCache;
        for (const mfd::api1::ContainerLayoutNode& layout : focusedCache.Layouts())
        {
            const mfd::ReticleGroup* visual = focusedCache.FindWidgetVisual(
                layout.sourceIndex, page->containers.size());
            if (visual != nullptr)
            {
                previewState_.externalStreams.Observe(*visual, visual->visible);
            }
        }
    }
    previewState_.externalStreams.Update();

    BeginTextureMode(previewState_.previewTexture);
    const Color backgroundColor = page == nullptr ? Color {10, 14, 22, 255} : ToRayColor(page->backgroundColor);
    ClearBackground(backgroundColor);
    if (page != nullptr)
    {
        DrawPagePreviewBackgroundGuides(viewport, *page);
    }
    EnsurePreviewFont();
    ApplyPointFilterToFont(PreviewTextFont() == nullptr ? GetFontDefault() : *PreviewTextFont());
    mfd::Canvas2D canvas(
        previewState_.previewTexture.texture.width,
        previewState_.previewTexture.texture.height,
        viewport.view,
        PreviewTextFont(),
        backgroundColor,
        previewState_.previewTextureStencilReady,
        &previewState_.previewBezierCache,
        &previewState_.previewImageCache,
        &previewState_.previewTextLayoutCache,
        {},
        mfd::detail::kMaxCanvasDrawWorkUnits,
        &previewState_.externalStreams);
    if (containerStudio)
    {
        const std::size_t firstWidgetIndex = page->containers.size();
        const auto& focusedCache = previewState_.focusedStudioLayoutCache;
        const auto drawWidgetLeaf =
            [&canvas, &focusedCache, firstWidgetIndex](const std::size_t sourceIndex)
        {
            const mfd::ReticleGroup* visual = focusedCache.FindWidgetVisual(sourceIndex, firstWidgetIndex);
            if (visual != nullptr)
            {
                canvas.DrawReticleWithoutClipping(*visual, visual->visible);
            }
        };
        mfd::detail::DrawContainerDecorations(
            focusedCache.ProjectedNodes(),
            focusedCache.Layouts(),
            viewport.view,
            previewState_.previewTexture.texture.width,
            previewState_.previewTexture.texture.height,
            {},
            drawWidgetLeaf);
    }
    else if (isolatedWidgetVisual)
    {
        canvas.DrawReticle(*isolatedWidgetVisual);
    }
    EndTextureMode();
    previewState_.externalStreams.EndFrame();

    ImGui::Image(
        (ImTextureID)(uintptr_t)previewState_.previewTexture.texture.id,
        viewport.size,
        ImVec2(0.0f, 1.0f),
        ImVec2(1.0f, 0.0f));
    ImGui::SetCursorScreenPos(viewport.origin);
    ImGui::SetNextItemAllowOverlap();
    ImGui::InvisibleButton("FocusedLevel1StudioInput", viewport.size);

    if (ImGui::IsItemHovered() && IsMouseButtonReleased(MOUSE_BUTTON_RIGHT))
    {
        if (layoutState_.suppressNextFocusedStudioContextMenu)
        {
            layoutState_.suppressNextFocusedStudioContextMenu = false;
        }
        else if (!ImGui::IsMouseDragging(ImGuiMouseButton_Right))
        {
            ImGui::OpenPopup("FocusedLevel1StudioContextMenu");
        }
    }
    DrawFocusedLevel1StudioContextMenu();

    const ImVec2 mouse = ImGui::GetMousePos();
    const ImVec2 viewportMax(viewport.origin.x + viewport.size.x, viewport.origin.y + viewport.size.y);
    const std::optional<mfd::Vec2> mouseLogical =
        IsPointInsideRect(mouse, viewport.origin, viewportMax)
            ? std::optional<mfd::Vec2> {viewport.ToLogical(mouse)}
            : std::nullopt;
    const bool widgetStudio = documentState_.selection.kind == SelectionKind::Widget ||
                              documentState_.selection.kind == SelectionKind::WidgetDefinition;
    if (DrawFocusedStudioToolbar(
            viewport.origin,
            mfd::SanitizeZoom(layoutState_.focusedStudioView.zoom),
            mouseLogical,
            widgetStudio))
    {
        ResetFocusedLevel1StudioView(viewport);
    }
}

void EditorApplication::DrawFocusedLevel1StudioContextMenu()
{
    if (!ImGui::BeginPopup("FocusedLevel1StudioContextMenu"))
    {
        return;
    }

    if (documentState_.selection.kind == SelectionKind::WidgetDefinition)
    {
        if (ImGui::MenuItem("Edit selected state visual in Reticle Studio"))
        {
            EditWidgetVisual(true);
        }
        if (ImGui::MenuItem("Place on Page"))
        {
            InsertWidgetDefinition(widgetLibrarySelected_);
        }
    }
    else if (documentState_.selection.kind == SelectionKind::Widget)
    {
        if (ImGui::MenuItem("Edit selected state visual in Reticle Studio"))
        {
            EditWidgetVisual(false);
        }
        if (ImGui::MenuItem("Duplicate widget"))
        {
            DuplicateWidget();
        }
        if (ImGui::MenuItem("Delete widget"))
        {
            DeleteWidget();
        }
    }
    else if (documentState_.selection.kind == SelectionKind::Container)
    {
        if (ImGui::BeginMenu("Add child container"))
        {
            if (const std::optional<mfd::api1::ContainerType> type = DrawContainerTypeMenuItems())
            {
                AddChildContainer(documentState_.selection.containerId, *type);
            }
            ImGui::EndMenu();
        }
        if (ImGui::MenuItem("Duplicate container hierarchy"))
        {
            DuplicateContainer(documentState_.selection.containerId);
        }
        if (ImGui::MenuItem("Delete container hierarchy"))
        {
            DeleteContainer(documentState_.selection.containerId);
        }
    }
    ImGui::Separator();
    if (ImGui::MenuItem("Return to Page preview", "Esc"))
    {
        CloseFocusedLevel1Studio();
    }
    ImGui::EndPopup();
}

void EditorApplication::DrawFocusedLevel1StudioOverlays(const ViewportState& viewport)
{
    if (documentState_.selection.kind == SelectionKind::WidgetDefinition)
    {
        const std::shared_ptr<const mfd::api1::WidgetDefinition> definition = SelectedWidgetDefinition(true);
        if (!definition)
        {
            return;
        }
        const mfd::api1::ContainerRect bounds {{}, definition->preferredSize};
        const ImVec2 topLeft = viewport.ToScreen(
            {bounds.center.x - bounds.size.x * 0.5f, bounds.center.y + bounds.size.y * 0.5f});
        const ImVec2 bottomRight = viewport.ToScreen(
            {bounds.center.x + bounds.size.x * 0.5f, bounds.center.y - bounds.size.y * 0.5f});
        if (!FocusedStudioRectIntersectsViewport(topLeft, bottomRight, viewport))
        {
            return;
        }
        ImDrawList* drawList = ImGui::GetWindowDrawList();
        if (layoutState_.focusedStudioShowGizmos)
        {
            drawList->AddRect(topLeft, bottomRight, IM_COL32(100, 220, 255, 255), 3.0f, 0, 2.0f);
        }
        if (layoutState_.focusedStudioShowLabels)
        {
            DrawFocusedStudioLabel(*drawList, topLeft, definition->id);
        }
        return;
    }

    const mfd::PageDefinition* page = ActivePage();
    if (page == nullptr)
    {
        return;
    }

    if (documentState_.selection.kind == SelectionKind::Widget)
    {
        const auto& focusedLayouts = previewState_.focusedStudioLayoutCache.Layouts();
        if (previewState_.focusedStudioLayoutCache.IsValid() && !focusedLayouts.empty())
        {
            const mfd::api1::ContainerRect& bounds = focusedLayouts.front().bounds;
            const ImVec2 topLeft = viewport.ToScreen(
                {bounds.center.x - bounds.size.x * 0.5f, bounds.center.y + bounds.size.y * 0.5f});
            const ImVec2 bottomRight = viewport.ToScreen(
                {bounds.center.x + bounds.size.x * 0.5f, bounds.center.y - bounds.size.y * 0.5f});
            if (!FocusedStudioRectIntersectsViewport(topLeft, bottomRight, viewport))
            {
                return;
            }
            ImDrawList* drawList = ImGui::GetWindowDrawList();
            if (layoutState_.focusedStudioShowGizmos)
            {
                drawList->AddRect(topLeft, bottomRight, IM_COL32(100, 220, 255, 255), 2.0f, 0, 2.0f);
                drawList->AddRectFilled(
                    ImVec2(bottomRight.x - 6.0f, bottomRight.y - 6.0f),
                    ImVec2(bottomRight.x + 6.0f, bottomRight.y + 6.0f),
                    IM_COL32(100, 220, 255, 255));
            }
            if (layoutState_.focusedStudioShowLabels)
            {
                DrawFocusedStudioLabel(*drawList, topLeft, documentState_.selection.widgetId);
            }
        }
        return;
    }

    if (documentState_.selection.kind != SelectionKind::Container)
    {
        return;
    }

    const auto& focusedLayouts = previewState_.focusedStudioLayoutCache.Layouts();
    if (!previewState_.focusedStudioLayoutCache.IsValid() || focusedLayouts.empty())
    {
        return;
    }
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    for (const mfd::api1::ContainerLayoutNode& layout : focusedLayouts)
    {
        const ImVec2 topLeft = viewport.ToScreen(
            {layout.bounds.center.x - layout.bounds.size.x * 0.5f,
             layout.bounds.center.y + layout.bounds.size.y * 0.5f});
        const ImVec2 bottomRight = viewport.ToScreen(
            {layout.bounds.center.x + layout.bounds.size.x * 0.5f,
             layout.bounds.center.y - layout.bounds.size.y * 0.5f});
        if (!FocusedStudioRectIntersectsViewport(topLeft, bottomRight, viewport))
        {
            continue;
        }
        const std::string_view authoredId = FocusedStudioLayoutId(*page, layout);
        const bool isSelected = layout.sourceIndex < page->containers.size() &&
                                authoredId == documentState_.selection.containerId;
        if (layoutState_.focusedStudioShowGizmos && !isSelected)
        {
            const ImU32 color = layout.sourceIndex < page->containers.size()
                                    ? IM_COL32(255, 193, 92, 130)
                                    : IM_COL32(100, 220, 255, 130);
            drawList->AddRect(topLeft, bottomRight, color, 3.0f, 0, 1.0f);
        }
        if (layoutState_.focusedStudioShowLabels && !authoredId.empty())
        {
            DrawFocusedStudioLabel(*drawList, topLeft, authoredId);
        }
    }
    if (layoutState_.focusedStudioShowGizmos)
    {
        const mfd::api1::ContainerRect& bounds = focusedLayouts.front().bounds;
        const ImVec2 topLeft = viewport.ToScreen(
            {bounds.center.x - bounds.size.x * 0.5f, bounds.center.y + bounds.size.y * 0.5f});
        const ImVec2 bottomRight = viewport.ToScreen(
            {bounds.center.x + bounds.size.x * 0.5f, bounds.center.y - bounds.size.y * 0.5f});
        const ImVec2 topRight(bottomRight.x, topLeft.y);
        const ImVec2 bottomLeft(topLeft.x, bottomRight.y);
        drawList->AddRect(topLeft, bottomRight, IM_COL32(255, 193, 92, 255), 3.0f, 0, 2.0f);
        const mfd::api1::ContainerDefinition* selectedContainer = SelectedContainer();
        if (selectedContainer != nullptr && selectedContainer->sizeMode != mfd::api1::ContainerSizeMode::FitContent)
        {
            for (const ImVec2 corner : std::array<ImVec2, 4U> {topLeft, topRight, bottomRight, bottomLeft})
            {
                drawList->AddRectFilled(
                    ImVec2(corner.x - 5.5f, corner.y - 5.5f),
                    ImVec2(corner.x + 5.5f, corner.y + 5.5f),
                    IM_COL32(255, 193, 92, 255),
                    2.0f);
            }
        }
    }
}

void EditorApplication::HandleFocusedLevel1StudioInteraction(const ViewportState& viewport)
{
    mfd::PageDefinition* page = ActivePage();
    if (page == nullptr && documentState_.selection.kind != SelectionKind::WidgetDefinition)
    {
        return;
    }

    const bool leftMouseDown = IsMouseButtonDown(MOUSE_BUTTON_LEFT);
    const bool rightMouseDown = IsMouseButtonDown(MOUSE_BUTTON_RIGHT);
    const ImVec2 mouse = ImGui::GetMousePos();
    const ImVec2 viewportMax(viewport.origin.x + viewport.size.x, viewport.origin.y + viewport.size.y);
    const bool mouseInsideViewport = IsPointInsideRect(mouse, viewport.origin, viewportMax);
    const std::optional<mfd::Vec2> mouseLogical = mouseInsideViewport
                                                     ? std::optional<mfd::Vec2> {viewport.ToLogical(mouse)}
                                                     : std::nullopt;
    const ViewportToolbarLayout toolbarLayout = ComputeViewportToolbarLayout(
        viewport.origin, mfd::SanitizeZoom(layoutState_.focusedStudioView.zoom), mouseLogical);
    const bool mouseInsideToolbar = IsPointInsideRect(mouse, toolbarLayout.toolbarMin, toolbarLayout.toolbarMax);
    const bool anyPopupOpen = ImGui::IsPopupOpen((const char*)nullptr, ImGuiPopupFlags_AnyPopupId);

    if (interactionState_.mode == InteractionMode::PanPage)
    {
        if (!rightMouseDown || anyPopupOpen)
        {
            interactionState_.mode = InteractionMode::None;
            if (!mouseInsideViewport || mouseInsideToolbar)
            {
                layoutState_.suppressNextFocusedStudioContextMenu = false;
            }
        }
        else
        {
            const float scale = viewport.LogicalScale();
            const float zoom = mfd::SanitizeZoom(layoutState_.focusedStudioView.zoom);
            if (scale > 0.0f)
            {
                const ImVec2 delta = ImGui::GetIO().MouseDelta;
                layoutState_.focusedStudioView.center.x -= delta.x / (scale * zoom);
                layoutState_.focusedStudioView.center.y += delta.y / (scale * zoom);
            }
        }
        return;
    }

    if (documentState_.selection.kind == SelectionKind::Widget && UpdateWidgetPreviewGesture(viewport))
    {
        return;
    }

    if (interactionState_.mode == InteractionMode::ResizeContainer)
    {
        ApplyMouseTransform(viewport);
        if (!leftMouseDown || anyPopupOpen)
        {
            CancelPreviewInteraction();
        }
        return;
    }

    if (!mouseInsideViewport || mouseInsideToolbar || anyPopupOpen)
    {
        return;
    }

    const float wheelDelta = ImGui::GetIO().MouseWheel;
    if (std::abs(wheelDelta) > 0.0001f)
    {
        constexpr float kMinimumZoom = 0.1f;
        constexpr float kMaximumZoom = 20.0f;
        constexpr float kWheelZoomStep = 1.12f;
        const float currentZoom =
            std::clamp(mfd::SanitizeZoom(layoutState_.focusedStudioView.zoom), kMinimumZoom, kMaximumZoom);
        const float nextZoom = std::clamp(
            currentZoom * std::pow(kWheelZoomStep, wheelDelta), kMinimumZoom, kMaximumZoom);
        if (std::abs(nextZoom - currentZoom) > 0.0001f)
        {
            const mfd::Vec2 pointerBeforeZoom = viewport.ToLogical(mouse);
            const mfd::Vec2 viewedOffset = pointerBeforeZoom - layoutState_.focusedStudioView.center;
            const float zoomRatio = currentZoom / nextZoom;
            layoutState_.focusedStudioView.zoom = nextZoom;
            layoutState_.focusedStudioView.center = {
                pointerBeforeZoom.x - viewedOffset.x * zoomRatio,
                pointerBeforeZoom.y - viewedOffset.y * zoomRatio};
        }
    }

    if (rightMouseDown && ImGui::IsMouseDragging(ImGuiMouseButton_Right))
    {
        interactionState_.mode = InteractionMode::PanPage;
        layoutState_.suppressNextFocusedStudioContextMenu = true;
        return;
    }
    if (!IsMouseButtonPressed(MOUSE_BUTTON_LEFT))
    {
        return;
    }

    if (documentState_.selection.kind == SelectionKind::Widget)
    {
        BeginWidgetPreviewGesture(viewport, mouse, true);
        return;
    }
    if (documentState_.selection.kind != SelectionKind::Container)
    {
        return;
    }

    const auto& focusedLayouts = previewState_.focusedStudioLayoutCache.Layouts();
    if (!previewState_.focusedStudioLayoutCache.IsValid() || focusedLayouts.empty())
    {
        return;
    }
    const mfd::api1::ContainerLayoutNode* selected = &focusedLayouts.front();

    if (layoutState_.focusedStudioShowGizmos)
    {
        const ImVec2 topLeft = viewport.ToScreen(
            {selected->bounds.center.x - selected->bounds.size.x * 0.5f,
             selected->bounds.center.y + selected->bounds.size.y * 0.5f});
        const ImVec2 bottomRight = viewport.ToScreen(
            {selected->bounds.center.x + selected->bounds.size.x * 0.5f,
             selected->bounds.center.y - selected->bounds.size.y * 0.5f});
        const ImVec2 center((topLeft.x + bottomRight.x) * 0.5f, (topLeft.y + bottomRight.y) * 0.5f);
        const std::array<ImVec2, 4U> corners {
            topLeft,
            ImVec2(bottomRight.x, topLeft.y),
            bottomRight,
            ImVec2(topLeft.x, bottomRight.y)};
        for (const ImVec2 corner : corners)
        {
            if (Distance(mouse, corner) > 16.0f)
            {
                continue;
            }
            mfd::api1::ContainerDefinition* container = SelectedContainer();
            if (container == nullptr || container->sizeMode == mfd::api1::ContainerSizeMode::FitContent)
            {
                break;
            }
            BeginContainerResize(*container, mouse, center);
            return;
        }
    }

    const mfd::Vec2 pointer = viewport.ToLogical(mouse);
    for (auto current = focusedLayouts.rbegin();
         current != focusedLayouts.rend();
         ++current)
    {
        const mfd::api1::ContainerRect& bounds = current->bounds;
        const bool inside = current->effectiveVisible &&
                            pointer.x >= bounds.center.x - bounds.size.x * 0.5f &&
                            pointer.x <= bounds.center.x + bounds.size.x * 0.5f &&
                            pointer.y >= bounds.center.y - bounds.size.y * 0.5f &&
                            pointer.y <= bounds.center.y + bounds.size.y * 0.5f;
        if (!inside)
        {
            continue;
        }
        if (current->sourceIndex < page->containers.size())
        {
            SelectContainer(documentState_.selection.pageIndex, page->containers[current->sourceIndex].id);
        }
        else
        {
            const std::size_t widgetIndex = current->sourceIndex - page->containers.size();
            if (widgetIndex < page->widgets.size())
            {
                SelectWidget(documentState_.selection.pageIndex, page->widgets[widgetIndex].id);
            }
        }
        return;
    }
}

void EditorApplication::DrawViewMenu()
{
    const bool hasOpenWindow = HasOpenWindow();
    // The label flags pending validation issues exactly like the former workspace View button.
    // The underlying count is computed by the workspace and stashed last frame, so the menu bar
    // (drawn before the workspace) can surface it without recomputing the diagnostics.
    const bool showProblemsIndicator =
        hasOpenWindow && layoutState_.pagePreviewHasProblems && !layoutState_.pagePreviewViewOptions.showProblemsPanel;
    const char* const menuLabel = showProblemsIndicator ? "View !" : "View";

    // The menu stays enabled at all times: even without an authored window the shell panels render,
    // so the sidebar and inspector visibility toggles must remain reachable.
    const bool viewMenuOpen = ImGui::BeginMenu(menuLabel);
    tutorial_->DrawHalo(
        "page_preview_view_menu",
        "Click View",
        "Open the View menu so the coach can walk through the editor-only overlays one by one.");
    if (ImGui::IsItemClicked() && tutorial_->MatchesTarget("page_preview_view_menu"))
    {
        tutorial_->AdvancePhase();
    }
    if (viewMenuOpen)
    {
        // The content adapts to the active workspace: without a window only the shell panels apply,
        // the reticle studio exposes its own display options, and every other workspace shares the
        // page-preview overlays and the fullscreen toggle.
        if (!hasOpenWindow)
        {
            if (!services_.fullscreenPreview.IsActive())
            {
                DrawShellPanelVisibilityMenuItems();
                ImGui::Separator();
            }
            DrawFullscreenPreviewMenuItem();
        }
        else if (IsLibraryStudioWorkspaceVisible())
        {
            DrawReticleStudioViewMenuItems();
        }
        else if (IsFocusedLevel1StudioWorkspaceVisible())
        {
            DrawFocusedLevel1StudioViewMenuItems();
        }
        else
        {
            DrawPagePreviewViewMenuItems(showProblemsIndicator);
        }
        ImGui::EndMenu();
    }
    else if (tutorial_->ShouldResetPagePreviewViewPhaseOnClose())
    {
        tutorial_->ResetPhase();
    }
}

void EditorApplication::DrawShellPanelVisibilityMenuItems()
{
    ImGui::TextDisabled("Panels");
    if (DrawShellPanelVisibilityToggle("Sidebar",
                                       layoutState_.sidebarVisible,
                                       layoutState_.sidebarAutoCollapsed,
                                       "Show or hide the left page and reticle selector sidebar.") &&
        tutorial_->MatchesTarget("page_preview_view_sidebar"))
    {
        tutorial_->CompleteStep();
    }
    tutorial_->DrawHalo(
        "page_preview_view_sidebar",
        "Toggle Sidebar",
        "Hide the left page and reticle selector to focus on the page preview. Re-open this menu to show it again.");

    DrawShellPanelVisibilityToggle("Inspector",
                                   layoutState_.inspectorVisible,
                                   layoutState_.inspectorAutoCollapsed,
                                   "Show or hide the right inspector panel.");
}

void EditorApplication::DrawPagePreviewViewMenuItems(const bool showProblemsIndicator)
{
    using editor::tutorial::TutorialStepId;

    // Shell side panels belong to the normal editor layout only, so the toggles are skipped while
    // fullscreen preview hides the shell.
    const bool fullscreenActive = services_.fullscreenPreview.IsActive();
    if (!fullscreenActive)
    {
        DrawShellPanelVisibilityMenuItems();
        ImGui::Separator();
    }

    const bool layerInspectorChanged = ImGui::Checkbox("Layer Inspector", &layoutState_.pagePreviewViewOptions.showLayerInspector);
    if (layerInspectorChanged && !layoutState_.pagePreviewViewOptions.showLayerInspector)
    {
        ClearLayerFocus(false);
        ReleaseLayerPreviewTextures();
    }
    if (layerInspectorChanged && layoutState_.pagePreviewViewOptions.showLayerInspector &&
        tutorial_->MatchesTarget("page_preview_view_layer_inspector"))
    {
        tutorial_->CompleteStep();
    }
    tutorial_->DrawHalo(
        "page_preview_view_layer_inspector",
        "Enable Layer Inspector",
        "Turn on the layer strip to inspect editor-only layers and their thumbnails.");

    const bool minimapChanged = ImGui::Checkbox("Minimap", &layoutState_.pagePreviewViewOptions.showMinimap);
    if (minimapChanged && layoutState_.pagePreviewViewOptions.showMinimap &&
        tutorial_->MatchesTarget("page_preview_view_minimap"))
    {
        tutorial_->CompleteStep();
    }
    tutorial_->DrawHalo(
        "page_preview_view_minimap",
        "Enable Minimap",
        "Turn on the minimap so page navigation stays readable while zooming and panning.");

    const bool problemsChanged = ImGui::Checkbox("Problems", &layoutState_.pagePreviewViewOptions.showProblemsPanel);
    if (problemsChanged && layoutState_.pagePreviewViewOptions.showProblemsPanel &&
        tutorial_->MatchesTarget("page_preview_view_problems"))
    {
        tutorial_->CompleteStep();
    }
    tutorial_->DrawHalo(
        "page_preview_view_problems",
        "Enable Problems",
        "Dock the validation panel under the preview so diagnostics stay visible while editing.");

    const bool highlightChanged = ImGui::Checkbox("Highlight reticle usages", &layoutState_.pagePreviewViewOptions.highlightReticleUsages);
    if (highlightChanged && layoutState_.pagePreviewViewOptions.highlightReticleUsages &&
        tutorial_->MatchesTarget("page_preview_view_highlight_usages"))
    {
        tutorial_->CompleteStep();
    }
    tutorial_->DrawHalo(
        "page_preview_view_highlight_usages",
        "Enable Highlight reticle usages",
        "Turn on template usage highlighting for the currently selected shared reticle.");
    ImGui::Separator();
    ImGui::Checkbox("Reticle names", &layoutState_.pagePreviewViewOptions.showReticleNames);
    ImGui::Checkbox("Gizmos", &layoutState_.pagePreviewViewOptions.showGizmos);
    ImGui::Checkbox("Grid", &layoutState_.pagePreviewViewOptions.showGrid);
    ShowItemTooltip("Draw a discreet editor-only grid matching the shared logical snapping step.");
    const bool pageBorderChanged = ImGui::Checkbox("Page border", &layoutState_.pagePreviewViewOptions.showPageBorder);
    ShowItemTooltip("Outline the authored window -1..1 bounds so you can see where a reticle sits "
                    "relative to the page edges. It is a square for a square window and a rectangle otherwise.");
    if (pageBorderChanged && layoutState_.pagePreviewViewOptions.showPageBorder &&
        tutorial_->MatchesTarget("page_preview_view_page_border"))
    {
        tutorial_->CompleteStep();
    }
    tutorial_->DrawHalo(
        "page_preview_view_page_border",
        "Enable Page border",
        "Outline the authored window -1..1 bounds so you can place reticles relative to the page edges.");
    ImGui::Checkbox("Snap to grid", &layoutState_.pagePreviewViewOptions.snapToGrid);
    ShowItemTooltip("Snap page-preview drags and nudges plus reticle-studio edits to the shared logical grid. "
                    "Arrow keys move the page selection; hold Shift for a larger step when snapping is off.");
    if (layoutState_.pagePreviewViewOptions.showGrid || layoutState_.pagePreviewViewOptions.snapToGrid)
    {
        ImGui::SetNextItemWidth(120.0f);
        ImGui::DragFloat("Grid step", &layoutState_.pagePreviewViewOptions.gridStepLogical, 0.005f, 0.01f, 0.5f, "%.3f");
        layoutState_.pagePreviewViewOptions.gridStepLogical =
            editor::app::SanitizeGridStepLogical(layoutState_.pagePreviewViewOptions.gridStepLogical);
        ShowItemTooltip("Shared logical spacing reused by the visible grid, page-preview snapping, and reticle-studio snapping.");
    }
    ImGui::Separator();
    DrawFullscreenPreviewMenuItem();

    if (showProblemsIndicator)
    {
        ImGui::Separator();
        DisabledTextWrapped("Validation issues are available. Enable Problems to inspect them below the preview.");
    }
}

void EditorApplication::DrawReticleStudioViewMenuItems()
{
    ImGui::Checkbox("Show primitive names", &layoutState_.libraryStudioShowPrimitiveLabels);
    ImGui::Checkbox("Show gizmos", &layoutState_.libraryStudioShowGizmos);
    ImGui::Separator();
    ImGui::Checkbox("Grid", &layoutState_.pagePreviewViewOptions.showGrid);
    ShowItemTooltip("Draw the shared editor-only placement grid behind the reticle-studio content.");
    ImGui::Checkbox("Page border", &layoutState_.pagePreviewViewOptions.showPageBorder);
    ShowItemTooltip("Outline the authored window -1..1 bounds behind the reticle-studio content.");
    ImGui::Checkbox("Snap to grid", &layoutState_.pagePreviewViewOptions.snapToGrid);
    ShowItemTooltip("Snap reticle-studio primitive moves and handle edits to the same logical grid used by the page preview.");
    if (layoutState_.pagePreviewViewOptions.showGrid || layoutState_.pagePreviewViewOptions.snapToGrid)
    {
        ImGui::SetNextItemWidth(120.0f);
        ImGui::DragFloat("Grid step", &layoutState_.pagePreviewViewOptions.gridStepLogical, 0.005f, 0.01f, 0.5f, "%.3f");
        layoutState_.pagePreviewViewOptions.gridStepLogical =
            editor::app::SanitizeGridStepLogical(layoutState_.pagePreviewViewOptions.gridStepLogical);
        ShowItemTooltip("Shared logical spacing reused by the visible grid and both editor snapping workflows.");
    }
    ImGui::Separator();
    DrawFullscreenPreviewMenuItem();
}

void EditorApplication::DrawFocusedLevel1StudioViewMenuItems()
{
    ImGui::Checkbox("Labels", &layoutState_.focusedStudioShowLabels);
    ImGui::Checkbox("Gizmos", &layoutState_.focusedStudioShowGizmos);
    ImGui::Separator();
    ImGui::Checkbox("Grid", &layoutState_.pagePreviewViewOptions.showGrid);
    ShowItemTooltip("Draw the shared logical placement grid behind the focused asset.");
    ImGui::Checkbox("Page border", &layoutState_.pagePreviewViewOptions.showPageBorder);
    ShowItemTooltip("Show the authored Page extent while editing the focused asset.");
    ImGui::Checkbox("Snap to grid", &layoutState_.pagePreviewViewOptions.snapToGrid);
    ShowItemTooltip("Reuse the shared logical grid for compatible direct-manipulation gestures.");
    if (layoutState_.pagePreviewViewOptions.showGrid || layoutState_.pagePreviewViewOptions.snapToGrid)
    {
        ImGui::SetNextItemWidth(120.0f);
        ImGui::DragFloat(
            "Grid step", &layoutState_.pagePreviewViewOptions.gridStepLogical, 0.005f, 0.01f, 0.5f, "%.3f");
        layoutState_.pagePreviewViewOptions.gridStepLogical =
            editor::app::SanitizeGridStepLogical(layoutState_.pagePreviewViewOptions.gridStepLogical);
    }
    ImGui::Separator();
    if (ImGui::MenuItem("Return to Page preview", "Esc"))
    {
        CloseFocusedLevel1Studio();
    }
    ImGui::Separator();
    DrawFullscreenPreviewMenuItem();
}

void EditorApplication::DrawFullscreenPreviewMenuItem()
{
    using editor::tutorial::TutorialStepId;

    // Fullscreen preview is a pure editor layout mode that depends on nothing in the document, so it
    // is offered in every View-menu context, including before a window is open. Rendered as a checkbox
    // so it reads exactly like the other View toggles; a checkbox also keeps the menu open after a
    // click, which lets the guided tutorial enter at phase 1 and leave at phase 2 without reopening it.
    const bool fullscreenActive = services_.fullscreenPreview.IsActive();
    bool fullscreenEnabled = fullscreenActive;
    if (ImGui::Checkbox("Fullscreen preview", &fullscreenEnabled))
    {
        ToggleFullscreenPagePreview();
        if (tutorial_->MatchesTarget("page_preview_fullscreen"))
        {
            if (tutorial_->IsStepPhase(static_cast<int>(TutorialStepId::ToggleFullscreenPreview), 1))
            {
                tutorial_->AdvancePhase();
            }
            else
            {
                tutorial_->CompleteStep();
            }
        }
    }
    ShowItemTooltip(fullscreenActive ? "Exit fullscreen preview (F11)" : "Fullscreen page preview (F11)");
    tutorial_->DrawHalo(
        "page_preview_fullscreen",
        "Toggle fullscreen preview",
        tutorial_->IsStepPhase(static_cast<int>(TutorialStepId::ToggleFullscreenPreview), 1)
            ? "Enter fullscreen preview to focus on the page canvas."
            : "Leave fullscreen preview to restore the normal editor layout.");
}

void EditorApplication::DrawLibraryPreviewOverlays(const ViewportState& viewport)
{
    const mfd::ReticleGroup* reticle = SelectedLibraryReticle();
    if (reticle == nullptr)
    {
        return;
    }

    ImDrawList* drawList = ImGui::GetWindowDrawList();
    const bool hasSelectedPrimitive = documentState_.selection.kind == SelectionKind::LibraryPrimitive &&
                                      documentState_.selection.libraryReticleId == reticle->id &&
                                      documentState_.selection.primitiveIndex >= 0 &&
                                      documentState_.selection.primitiveIndex < static_cast<int>(reticle->primitives.size());

    for (int primitiveIndex = 0; primitiveIndex < static_cast<int>(reticle->primitives.size()); ++primitiveIndex)
    {
        const mfd::Primitive& primitive = reticle->primitives[static_cast<std::size_t>(primitiveIndex)];
        const ReticleScreenBounds bounds = ComputePrimitiveScreenBounds(*reticle, primitive, viewport);
        if (!bounds.valid)
        {
            continue;
        }

        const bool selected = hasSelectedPrimitive && documentState_.selection.primitiveIndex == primitiveIndex;
        if (layoutState_.libraryStudioShowGizmos)
        {
            const ImU32 borderColor = selected ? IM_COL32(255, 212, 110, 255) : IM_COL32(104, 185, 205, 160);
            const ImU32 fillColor = selected ? IM_COL32(255, 212, 110, 32) : IM_COL32(104, 185, 205, 18);
            drawList->AddRectFilled(bounds.min, bounds.max, fillColor, 6.0f);
            drawList->AddRect(bounds.min, bounds.max, borderColor, 6.0f, 0, selected ? 2.2f : 1.3f);
        }

        if (layoutState_.libraryStudioShowPrimitiveLabels)
        {
            const std::string label =
                std::to_string(primitiveIndex + 1) + ". " +
                (primitive.id.empty() ? PrimitiveTypeLabel(primitive.type) : primitive.id);
            const ImVec2 textSize = ImGui::CalcTextSize(label.c_str());
            const ImVec2 tagMin(bounds.min.x + 6.0f, bounds.min.y + 6.0f);
            const ImVec2 tagMax(tagMin.x + textSize.x + 12.0f, tagMin.y + textSize.y + 6.0f);
            drawList->AddRectFilled(tagMin, tagMax, selected ? IM_COL32(255, 212, 110, 220) : IM_COL32(33, 49, 59, 210), 4.0f);
            drawList->AddText(ImVec2(tagMin.x + 6.0f, tagMin.y + 3.0f),
                              selected ? IM_COL32(12, 20, 26, 255) : IM_COL32(220, 235, 240, 255),
                              label.c_str());
        }

        if (!selected || !layoutState_.libraryStudioShowGizmos)
        {
            continue;
        }

        const ImVec2 primitiveCenter = PrimitiveHandleScreenPoint(viewport, *reticle, primitive, {});
        DrawSelectionHandle(drawList, primitiveCenter, IM_COL32(94, 224, 174, 255), 7.0f);

        if (const auto* line = std::get_if<mfd::LineGeometry>(&primitive.geometry))
        {
            const auto start = PrimitiveHandleScreenPoint(viewport, *reticle, primitive, line->start);
            const auto end = PrimitiveHandleScreenPoint(viewport, *reticle, primitive, line->end);
            DrawSelectionHandle(drawList, start, IM_COL32(255, 140, 92, 255));
            DrawSelectionHandle(drawList, end, IM_COL32(255, 140, 92, 255));
            if (layoutState_.showLineEndpointMarkers) DrawLineEndpointMarkers(*drawList, viewport, start, end);
            continue;
        }

        if (const auto* circle = std::get_if<mfd::CircleGeometry>(&primitive.geometry))
        {
            drawList->AddCircle(primitiveCenter,
                                std::max(8.0f, Distance(primitiveCenter, PrimitiveHandleScreenPoint(viewport, *reticle, primitive, {circle->radius, 0.0f}))),
                                IM_COL32(255, 212, 110, 140),
                                48,
                                1.2f);
            DrawSelectionHandle(drawList, PrimitiveHandleScreenPoint(viewport, *reticle, primitive, {circle->radius, 0.0f}), IM_COL32(110, 180, 250, 255), 7.0f);
            continue;
        }

        if (const auto* ring = std::get_if<mfd::RingGeometry>(&primitive.geometry))
        {
            drawList->AddCircle(primitiveCenter,
                                std::max(8.0f, Distance(primitiveCenter, PrimitiveHandleScreenPoint(viewport, *reticle, primitive, {ring->outerRadius, 0.0f}))),
                                IM_COL32(255, 212, 110, 140),
                                48,
                                1.2f);
            drawList->AddCircle(primitiveCenter,
                                std::max(4.0f, Distance(primitiveCenter, PrimitiveHandleScreenPoint(viewport, *reticle, primitive, {ring->innerRadius, 0.0f}))),
                                IM_COL32(255, 212, 110, 90),
                                48,
                                1.0f);
            DrawSelectionHandle(drawList, PrimitiveHandleScreenPoint(viewport, *reticle, primitive, {ring->innerRadius, 0.0f}), IM_COL32(110, 180, 250, 255), 7.0f);
            DrawSelectionHandle(drawList, PrimitiveHandleScreenPoint(viewport, *reticle, primitive, {ring->outerRadius, 0.0f}), IM_COL32(110, 180, 250, 255), 7.0f);
            continue;
        }

        if (const auto* rectangle = std::get_if<mfd::RectangleGeometry>(&primitive.geometry))
        {
            DrawSelectionHandle(drawList, PrimitiveHandleScreenPoint(viewport, *reticle, primitive, {-rectangle->width * 0.5f, -rectangle->height * 0.5f}), IM_COL32(255, 140, 92, 255));
            DrawSelectionHandle(drawList, PrimitiveHandleScreenPoint(viewport, *reticle, primitive, {rectangle->width * 0.5f, -rectangle->height * 0.5f}), IM_COL32(255, 140, 92, 255));
            DrawSelectionHandle(drawList, PrimitiveHandleScreenPoint(viewport, *reticle, primitive, {rectangle->width * 0.5f, rectangle->height * 0.5f}), IM_COL32(255, 140, 92, 255));
            DrawSelectionHandle(drawList, PrimitiveHandleScreenPoint(viewport, *reticle, primitive, {-rectangle->width * 0.5f, rectangle->height * 0.5f}), IM_COL32(255, 140, 92, 255));
            continue;
        }

        if (const auto* ellipse = std::get_if<mfd::EllipseGeometry>(&primitive.geometry))
        {
            drawList->AddCircle(primitiveCenter,
                                std::max(8.0f, Distance(primitiveCenter, PrimitiveHandleScreenPoint(viewport, *reticle, primitive, {ellipse->width * 0.5f, 0.0f}))),
                                IM_COL32(255, 212, 110, 90),
                                48,
                                1.0f);
            DrawSelectionHandle(drawList, PrimitiveHandleScreenPoint(viewport, *reticle, primitive, {ellipse->width * 0.5f, 0.0f}), IM_COL32(110, 180, 250, 255), 7.0f);
            DrawSelectionHandle(drawList, PrimitiveHandleScreenPoint(viewport, *reticle, primitive, {0.0f, ellipse->height * 0.5f}), IM_COL32(110, 180, 250, 255), 7.0f);
            continue;
        }

        if (const auto* square = std::get_if<mfd::SquareGeometry>(&primitive.geometry))
        {
            DrawSelectionHandle(drawList, PrimitiveHandleScreenPoint(viewport, *reticle, primitive, {-square->width * 0.5f, -square->height * 0.5f}), IM_COL32(255, 140, 92, 255));
            DrawSelectionHandle(drawList, PrimitiveHandleScreenPoint(viewport, *reticle, primitive, {square->width * 0.5f, -square->height * 0.5f}), IM_COL32(255, 140, 92, 255));
            DrawSelectionHandle(drawList, PrimitiveHandleScreenPoint(viewport, *reticle, primitive, {square->width * 0.5f, square->height * 0.5f}), IM_COL32(255, 140, 92, 255));
            DrawSelectionHandle(drawList, PrimitiveHandleScreenPoint(viewport, *reticle, primitive, {-square->width * 0.5f, square->height * 0.5f}), IM_COL32(255, 140, 92, 255));
            continue;
        }

        if (const auto* diamond = std::get_if<mfd::DiamondGeometry>(&primitive.geometry))
        {
            DrawSelectionHandle(drawList, PrimitiveHandleScreenPoint(viewport, *reticle, primitive, {0.0f, diamond->height * 0.5f}), IM_COL32(255, 140, 92, 255));
            DrawSelectionHandle(drawList, PrimitiveHandleScreenPoint(viewport, *reticle, primitive, {diamond->width * 0.5f, 0.0f}), IM_COL32(255, 140, 92, 255));
            DrawSelectionHandle(drawList, PrimitiveHandleScreenPoint(viewport, *reticle, primitive, {0.0f, -diamond->height * 0.5f}), IM_COL32(255, 140, 92, 255));
            DrawSelectionHandle(drawList, PrimitiveHandleScreenPoint(viewport, *reticle, primitive, {-diamond->width * 0.5f, 0.0f}), IM_COL32(255, 140, 92, 255));
            continue;
        }

        if (const auto* triangle = std::get_if<mfd::TriangleGeometry>(&primitive.geometry))
        {
            DrawSelectionHandle(drawList, PrimitiveHandleScreenPoint(viewport, *reticle, primitive, triangle->points[0]), IM_COL32(255, 140, 92, 255));
            DrawSelectionHandle(drawList, PrimitiveHandleScreenPoint(viewport, *reticle, primitive, triangle->points[1]), IM_COL32(255, 140, 92, 255));
            DrawSelectionHandle(drawList, PrimitiveHandleScreenPoint(viewport, *reticle, primitive, triangle->points[2]), IM_COL32(255, 140, 92, 255));
            continue;
        }

        if (const auto* polyline = std::get_if<mfd::PolylineGeometry>(&primitive.geometry))
        {
            for (const auto& point : polyline->points)
            {
                DrawSelectionHandle(drawList, PrimitiveHandleScreenPoint(viewport, *reticle, primitive, point), IM_COL32(255, 140, 92, 255));
            }
            continue;
        }

        if (const auto* bezier = std::get_if<mfd::BezierGeometry>(&primitive.geometry))
        {
            for (const auto& point : bezier->controlPoints)
            {
                DrawSelectionHandle(drawList, PrimitiveHandleScreenPoint(viewport, *reticle, primitive, point), IM_COL32(255, 140, 92, 255));
            }
            continue;
        }

        if (const auto* arc = std::get_if<mfd::ArcGeometry>(&primitive.geometry))
        {
            const std::vector<mfd::Vec2> arcPoints =
                ApproximateArcPoints(arc->radius, arc->startAngleDegrees, arc->endAngleDegrees, arc->segments);
            for (std::size_t index = 0; index + 1U < arcPoints.size(); ++index)
            {
                drawList->AddLine(PrimitiveHandleScreenPoint(viewport, *reticle, primitive, arcPoints[index]),
                                  PrimitiveHandleScreenPoint(viewport, *reticle, primitive, arcPoints[index + 1U]),
                                  IM_COL32(255, 212, 110, 110),
                                  1.5f);
            }

            const float middleAngleDegrees = (arc->startAngleDegrees + arc->endAngleDegrees) * 0.5f;
            const float middleAngleRadians = middleAngleDegrees * PI / 180.0f;
            const mfd::Vec2 middlePoint {
                std::cos(middleAngleRadians) * std::abs(arc->radius),
                std::sin(middleAngleRadians) * std::abs(arc->radius)};

            if (!arcPoints.empty())
            {
                DrawSelectionHandle(drawList, PrimitiveHandleScreenPoint(viewport, *reticle, primitive, arcPoints.front()), IM_COL32(255, 140, 92, 255));
                DrawSelectionHandle(drawList, PrimitiveHandleScreenPoint(viewport, *reticle, primitive, arcPoints.back()), IM_COL32(255, 140, 92, 255));
            }
            DrawSelectionHandle(drawList, PrimitiveHandleScreenPoint(viewport, *reticle, primitive, middlePoint), IM_COL32(110, 180, 250, 255), 7.0f);
        }
    }
}

void EditorApplication::DrawPreviewOverlays(const ViewportState& viewport)
{
    const mfd::PageDefinition* page = ActivePage();
    if (page == nullptr)
    {
        return;
    }

    if (layoutState_.pagePreviewViewOptions.showMinimap)
    {
        DrawPagePreviewMinimap(viewport, *page);
    }

    if (layoutState_.pagePreviewViewOptions.showReticleNames)
    {
        DrawPagePreviewReticleNames(viewport, *page);
    }

    if (layoutState_.pagePreviewViewOptions.highlightReticleUsages)
    {
        DrawReticleUsageHighlightPlaceholder(viewport);
    }

    if (layoutState_.pagePreviewViewOptions.showGizmos)
    {
        DrawPagePreviewGizmos(viewport, *page);
    }
}

void EditorApplication::DrawPagePreviewMinimap(const ViewportState& viewport, const mfd::PageDefinition& page)
{
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    const PageMinimapState minimap = ComputePageMinimapState(page, viewport);
    if (!minimap.valid)
    {
        return;
    }

    const ImVec2 mouse = ImGui::GetMousePos();
    const bool mouseInsideMinimap = IsPointInsideRect(mouse, minimap.contentMin, minimap.contentMax);

    drawList->AddRectFilled(minimap.frameMin, minimap.frameMax, IM_COL32(7, 15, 23, 224), 8.0f);
    drawList->AddRect(minimap.frameMin, minimap.frameMax, IM_COL32(68, 118, 152, 255), 8.0f, 0, 1.5f);
    drawList->AddRectFilled(minimap.contentMin, minimap.contentMax, IM_COL32(12, 24, 34, 220), 6.0f);

    if (minimap.logicalMin.x <= 0.0f && minimap.logicalMax.x >= 0.0f)
    {
        const ImVec2 axisBottom = ToMinimapScreen(minimap, mfd::Vec2 {0.0f, minimap.logicalMin.y});
        const ImVec2 axisTop = ToMinimapScreen(minimap, mfd::Vec2 {0.0f, minimap.logicalMax.y});
        drawList->AddLine(axisBottom, axisTop, IM_COL32(52, 79, 96, 255), 1.0f);
    }

    if (minimap.logicalMin.y <= 0.0f && minimap.logicalMax.y >= 0.0f)
    {
        const ImVec2 axisLeft = ToMinimapScreen(minimap, mfd::Vec2 {minimap.logicalMin.x, 0.0f});
        const ImVec2 axisRight = ToMinimapScreen(minimap, mfd::Vec2 {minimap.logicalMax.x, 0.0f});
        drawList->AddLine(axisLeft, axisRight, IM_COL32(52, 79, 96, 255), 1.0f);
    }

    const std::vector<int> selectedIndices = SelectedPageReticleIndices();
    for (int reticleIndex = 0; reticleIndex < static_cast<int>(page.staticReticles.size()); ++reticleIndex)
    {
        const mfd::ReticleGroup& reticle = page.staticReticles[static_cast<std::size_t>(reticleIndex)];
        if (!IsReticleVisibleInEditor(page, reticle))
        {
            continue;
        }

        const LogicalBounds worldBounds = ComputeReticleWorldBounds(reticle);
        if (!worldBounds.valid)
        {
            continue;
        }

        const ImVec2 rectPointA = ToMinimapScreen(minimap, worldBounds.min);
        const ImVec2 rectPointB = ToMinimapScreen(minimap, worldBounds.max);
        const ImVec2 rectMin(std::min(rectPointA.x, rectPointB.x), std::min(rectPointA.y, rectPointB.y));
        const ImVec2 rectMax(std::max(rectPointA.x, rectPointB.x), std::max(rectPointA.y, rectPointB.y));
        const bool selected = std::find(selectedIndices.begin(), selectedIndices.end(), reticleIndex) != selectedIndices.end();

        if (rectMax.x - rectMin.x < 4.0f || rectMax.y - rectMin.y < 4.0f)
        {
            const ImVec2 center = ToMinimapScreen(minimap, worldBounds.center);
            drawList->AddCircleFilled(center,
                                      selected ? 3.5f : 2.5f,
                                      selected ? IM_COL32(84, 219, 201, 255) : IM_COL32(174, 200, 214, 230),
                                      12);
            continue;
        }

        drawList->AddRectFilled(rectMin,
                                rectMax,
                                selected ? IM_COL32(84, 219, 201, 70) : IM_COL32(174, 200, 214, 34),
                                2.0f);
        drawList->AddRect(rectMin,
                          rectMax,
                          selected ? IM_COL32(84, 219, 201, 255) : IM_COL32(174, 200, 214, 190),
                          2.0f,
                          0,
                          selected ? 1.8f : 1.0f);
    }

    for (std::size_t strobeIndex = 0; strobeIndex < page.strobes.size(); ++strobeIndex)
    {
        const mfd::PageStrobeDefinition& strobe = page.strobes[strobeIndex];
        if (!IsPageStrobeVisibleInEditor(page, strobe))
        {
            continue;
        }

        const LogicalBounds worldBounds = ComputeReticleWorldBounds(strobe.reticle);
        if (worldBounds.valid)
        {
            const ImVec2 rectPointA = ToMinimapScreen(minimap, worldBounds.min);
            const ImVec2 rectPointB = ToMinimapScreen(minimap, worldBounds.max);
            const ImVec2 rectMin(std::min(rectPointA.x, rectPointB.x), std::min(rectPointA.y, rectPointB.y));
            const ImVec2 rectMax(std::max(rectPointA.x, rectPointB.x), std::max(rectPointA.y, rectPointB.y));
            const bool selected =
                documentState_.selection.kind == SelectionKind::PageStrobe &&
                SelectedPageStrobeReticle() == &strobe.reticle;

            if (rectMax.x - rectMin.x < 4.0f || rectMax.y - rectMin.y < 4.0f)
            {
                const ImVec2 center = ToMinimapScreen(minimap, worldBounds.center);
                drawList->AddCircleFilled(center,
                                          selected ? 3.5f : 2.5f,
                                          selected ? IM_COL32(84, 219, 201, 255) : IM_COL32(255, 224, 176, 235),
                                          12);
            }
            else
            {
                drawList->AddRectFilled(rectMin,
                                        rectMax,
                                        selected ? IM_COL32(84, 219, 201, 70) : IM_COL32(255, 224, 176, 34),
                                        2.0f);
                drawList->AddRect(rectMin,
                                  rectMax,
                                  selected ? IM_COL32(84, 219, 201, 255) : IM_COL32(255, 224, 176, 210),
                                  2.0f,
                                  0,
                                  selected ? 1.8f : 1.0f);
            }
        }
    }

    const LogicalBounds viewBounds = ComputeViewportLogicalBounds(viewport);
    if (viewBounds.valid)
    {
        const ImVec2 viewA = ToMinimapScreen(minimap, viewBounds.min);
        const ImVec2 viewB = ToMinimapScreen(minimap, viewBounds.max);
        const ImVec2 viewMin(std::min(viewA.x, viewB.x), std::min(viewA.y, viewB.y));
        const ImVec2 viewMax(std::max(viewA.x, viewB.x), std::max(viewA.y, viewB.y));
        drawList->AddRectFilled(viewMin, viewMax, IM_COL32(110, 180, 250, 38), 4.0f);
        drawList->AddRect(viewMin, viewMax, IM_COL32(110, 180, 250, 255), 4.0f, 0, 1.8f);
    }

    const char* minimapLabel = "Minimap";
    const ImVec2 textSize = ImGui::CalcTextSize(minimapLabel);
    drawList->AddText(ImVec2(minimap.frameMin.x + 10.0f, minimap.frameMin.y + 8.0f),
                      IM_COL32(216, 233, 246, 255),
                      minimapLabel);
    drawList->AddLine(ImVec2(minimap.frameMin.x + 10.0f, minimap.frameMin.y + textSize.y + 12.0f),
                      ImVec2(minimap.frameMax.x - 10.0f, minimap.frameMin.y + textSize.y + 12.0f),
                      IM_COL32(36, 63, 78, 255),
                      1.0f);

    ShowHoveredRegionTooltip(
        mouseInsideMinimap,
        "Minimap navigation for the editor camera.\n"
        "Drag the blue viewport rectangle to pan smoothly.\n"
        "Click elsewhere in the minimap to recenter the editor view.");
}

void EditorApplication::DrawPagePreviewReticleNames(const ViewportState& viewport, const mfd::PageDefinition& page)
{
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    for (int reticleIndex = 0; reticleIndex < static_cast<int>(page.staticReticles.size()); ++reticleIndex)
    {
        const mfd::ReticleGroup& reticle = page.staticReticles[static_cast<std::size_t>(reticleIndex)];
        if (!IsReticleVisibleInEditor(page, reticle))
        {
            continue;
        }

        const ReticleScreenBounds bounds = ComputeReticleScreenBounds(reticle, viewport);
        if (!bounds.valid)
        {
            continue;
        }

        const std::string label = reticle.id.empty() ? std::string {"reticle"} : reticle.id;
        const ImVec2 textSize = ImGui::CalcTextSize(label.c_str());
        const ImVec2 tagMin(bounds.min.x + 6.0f, bounds.min.y + 6.0f);
        const ImVec2 tagMax(tagMin.x + textSize.x + 12.0f, tagMin.y + textSize.y + 6.0f);
        const bool selected = HasSelectedPageReticle(documentState_.selection.pageIndex, reticleIndex);
        const bool dimmed = ShouldDimPageReticleInCurrentFocus(page, reticle);
        drawList->AddRectFilled(tagMin,
                                tagMax,
                                selected ? IM_COL32(84, 219, 201, 220)
                                         : (dimmed ? IM_COL32(24, 30, 36, 188) : IM_COL32(33, 49, 59, 210)),
                                4.0f);
        drawList->AddText(ImVec2(tagMin.x + 6.0f, tagMin.y + 3.0f),
                          selected ? IM_COL32(12, 20, 26, 255)
                                   : (dimmed ? IM_COL32(146, 160, 170, 220) : IM_COL32(220, 235, 240, 255)),
                          label.c_str());
    }

    for (std::size_t strobeIndex = 0; strobeIndex < page.strobes.size(); ++strobeIndex)
    {
        const mfd::PageStrobeDefinition& strobe = page.strobes[strobeIndex];
        const mfd::ReticleGroup& strobeReticle = strobe.reticle;
        if (!IsPageStrobeVisibleInEditor(page, strobe))
        {
            continue;
        }

        const ReticleScreenBounds bounds = ComputeReticleScreenBounds(strobeReticle, viewport);
        if (bounds.valid)
        {
            const std::string label = "strobe: " + PageStrobeDisplayLabel(page, strobe, strobeIndex);
            const ImVec2 textSize = ImGui::CalcTextSize(label.c_str());
            const ImVec2 tagMin(bounds.min.x + 6.0f, bounds.min.y + 6.0f);
            const ImVec2 tagMax(tagMin.x + textSize.x + 12.0f, tagMin.y + textSize.y + 6.0f);
            const bool selected =
                documentState_.selection.kind == SelectionKind::PageStrobe &&
                SelectedPageStrobeReticle() == &strobe.reticle;
            drawList->AddRectFilled(tagMin,
                                    tagMax,
                                    selected ? IM_COL32(84, 219, 201, 220)
                                             : IM_COL32(64, 58, 33, 210),
                                    4.0f);
            drawList->AddText(ImVec2(tagMin.x + 6.0f, tagMin.y + 3.0f),
                              selected ? IM_COL32(12, 20, 26, 255)
                                       : IM_COL32(255, 236, 196, 255),
                              label.c_str());
        }
    }

    const mfd::ReticleGroup& titleReticle = BuildPageTitlePreviewReticle(page);
    if (titleReticle.visible)
    {
        const ReticleScreenBounds bounds = ComputeReticleScreenBounds(titleReticle, viewport);
        if (bounds.valid)
        {
            const std::string label = "title";
            const ImVec2 textSize = ImGui::CalcTextSize(label.c_str());
            const ImVec2 tagMin(bounds.min.x + 6.0f, bounds.min.y + 6.0f);
            const ImVec2 tagMax(tagMin.x + textSize.x + 12.0f, tagMin.y + textSize.y + 6.0f);
            const bool selected = IsPageTitleSelected();
            drawList->AddRectFilled(tagMin,
                                    tagMax,
                                    selected ? IM_COL32(84, 219, 201, 220) : IM_COL32(62, 76, 96, 210),
                                    4.0f);
            drawList->AddText(ImVec2(tagMin.x + 6.0f, tagMin.y + 3.0f),
                              selected ? IM_COL32(12, 20, 26, 255) : IM_COL32(225, 233, 244, 255),
                              label.c_str());
        }
    }
}

void EditorApplication::ApplyLayerInspectorEntryFocus(mfd::PageDefinition& page,
                                                      const editor::LayerFocusStripEntry& entry)
{
    if (entry.fullView)
    {
        ClearLayerFocus(true);
        return;
    }

    layoutState_.layerFocusState = services_.layerFocus.MakeFocusedState(page, entry.layerId);
    SanitizePageReticleSelectionForCurrentFocus();
    RebuildStatus("Layer focus set to '" + entry.layerId + "' on page '" + page.name + "'.", false);
}

void EditorApplication::DrawLayerInspectorPanel(mfd::PageDefinition& page)
{
    const editor::LayerFocusStripModel model = services_.layerFocus.BuildStripModel(page, layoutState_.layerFocusState);
    ImGui::TextColored(ImVec4(0.85f, 0.91f, 0.96f, 1.0f), "Layer Inspector");
    ImGui::TextDisabled("Click a layer or its thumbnail to focus; use the up/down buttons to reorder.");
    ImGui::Separator();

    const float previewWidth = std::max(72.0f, ImGui::GetContentRegionAvail().x);
    const int previewWidthPixels = std::max(72, static_cast<int>(std::lround(previewWidth)));
    const int previewHeightPixels = static_cast<int>(kLayerInspectorPreviewHeight);

    for (std::size_t index = 0; index < model.entries.size(); ++index)
    {
        const editor::LayerFocusStripEntry& entry = model.entries[index];
        ImGui::PushID(static_cast<int>(index));

        int layerIndex = -1;
        if (!entry.fullView)
        {
            for (std::size_t candidate = 0; candidate < page.layers.size(); ++candidate)
            {
                if (page.layers[candidate].id == entry.layerId)
                {
                    layerIndex = static_cast<int>(candidate);
                    break;
                }
            }
        }

        // Title row: the label focuses the layer; reorder buttons sit on the same line.
        const float iconSize = ImGui::GetFrameHeight();
        const float spacing = ImGui::GetStyle().ItemSpacing.x;
        const float reservedWidth = layerIndex >= 0 ? 2.0f * iconSize + 2.0f * spacing : 0.0f;
        const float selectableWidth = std::max(1.0f, ImGui::GetContentRegionAvail().x - reservedWidth);
        if (ImGui::Selectable(entry.label.c_str(), entry.selected, 0, ImVec2(selectableWidth, 0.0f)))
        {
            ApplyLayerInspectorEntryFocus(page, entry);
        }

        bool reordered = false;
        if (layerIndex >= 0)
        {
            const bool isFirstLayer = layerIndex == 0;
            const bool isLastLayer = static_cast<std::size_t>(layerIndex) + 1U >= page.layers.size();
            ImGui::SameLine();
            if (IconButton("##strip_move_up", EditorIcon::MoveUp, "Move layer up", !isFirstLayer))
            {
                reordered = ReorderActivePageLayer(page, static_cast<std::size_t>(layerIndex), true);
            }
            ImGui::SameLine();
            if (!reordered &&
                IconButton("##strip_move_down", EditorIcon::MoveDown, "Move layer down", !isLastLayer))
            {
                reordered = ReorderActivePageLayer(page, static_cast<std::size_t>(layerIndex), false);
            }
        }

        if (reordered)
        {
            ImGui::PopID();
            break;
        }

        // The whole thumbnail is clickable and focuses the same layer entry.
        const ImVec2 thumbnailPos = ImGui::GetCursorScreenPos();
        if (const RenderTexture2D* previewTexture =
                RenderLayerPreviewThumbnail(index, page, entry, previewWidthPixels, previewHeightPixels);
            previewTexture != nullptr)
        {
            ImGui::Image((ImTextureID)(uintptr_t)previewTexture->texture.id,
                         ImVec2(previewWidth, kLayerInspectorPreviewHeight),
                         ImVec2(0.0f, 1.0f),
                         ImVec2(1.0f, 0.0f));
        }
        else
        {
            ImGui::Dummy(ImVec2(previewWidth, kLayerInspectorPreviewHeight));
        }

        ImGui::SetCursorScreenPos(thumbnailPos);
        if (ImGui::InvisibleButton("##thumb_focus", ImVec2(previewWidth, kLayerInspectorPreviewHeight)))
        {
            ApplyLayerInspectorEntryFocus(page, entry);
        }
        if (!entry.fullView && !entry.visible)
        {
            ShowItemTooltip("This editor layer is currently hidden in the page preview.");
        }

        if (entry.reticleCount == 0U)
        {
            DisabledTextWrapped("No page reticles currently target this layer.");
        }

        ImGui::PopID();

        if (index + 1U < model.entries.size())
        {
            ImGui::Spacing();
            ImGui::Separator();
        }
    }

    if (previewState_.layerPreviewTextures.size() > model.entries.size())
    {
        for (std::size_t slotIndex = model.entries.size(); slotIndex < previewState_.layerPreviewTextures.size(); ++slotIndex)
        {
            if (previewState_.layerPreviewTextures[slotIndex].ready)
            {
                UnloadRenderTexture(previewState_.layerPreviewTextures[slotIndex].texture);
            }
        }
        previewState_.layerPreviewTextures.resize(model.entries.size());
    }
}

void EditorApplication::NavigateToProblem(const std::string& contextId)
{
    if (contextId.empty() || !HasOpenWindow())
    {
        return;
    }

    if (contextId == "window")
    {
        SelectWindow();
        return;
    }

    const std::vector<std::string> normalizedPageIds = CollectNormalizedPageIds();
    if (const int pageIndex = editor::MatchProblemPageIndex(normalizedPageIds, contextId); pageIndex >= 0)
    {
        SelectPage(pageIndex);
        return;
    }

    if (contextId.rfind("reticle/", 0) == 0)
    {
        const std::string reticleSegment = contextId.substr(std::string_view("reticle/").size());
        for (const auto& entry : documentState_.loaded.document.reticleLibrary)
        {
            if (NormalizeEditorIdentifier(entry.first) == reticleSegment)
            {
                SelectLibraryReticle(entry.first);
                return;
            }
        }
    }
}

void EditorApplication::DrawProblemsPanel(const std::vector<editor::PagePreviewProblem>& problems)
{
    ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.67f, 1.0f), "Problems");
    if (!problems.empty())
    {
        ImGui::SameLine();
        ImGui::TextDisabled("(%zu)", problems.size());
    }
    DisabledTextWrapped("Validation diagnostics for the current editor state. Click a problem to select it.");
    ImGui::Separator();

    if (ImGui::BeginChild("PagePreviewProblemsScrollRegion", ImVec2(0.0f, 0.0f), false))
    {
        if (problems.empty())
        {
            ImGui::TextDisabled("No validation problems detected.");
        }
        else
        {
            for (std::size_t index = 0; index < problems.size(); ++index)
            {
                const editor::PagePreviewProblem& problem = problems[index];
                ImGui::PushID(static_cast<int>(index));
                ImGui::TextColored(ImVec4(1.0f, 0.72f, 0.44f, 1.0f), "%02zu.", index + 1U);
                ImGui::SameLine();
                const float wrapPos = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
                ImGui::PushTextWrapPos(wrapPos);
                ImGui::TextUnformatted(problem.message.c_str());
                ImGui::PopTextWrapPos();
                if (!problem.contextId.empty())
                {
                    if (ImGui::IsItemHovered())
                    {
                        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                    }
                    ShowItemTooltip("Click to select the entity this problem refers to.");
                    if (ImGui::IsItemClicked())
                    {
                        NavigateToProblem(problem.contextId);
                    }
                }
                if (index + 1U < problems.size())
                {
                    ImGui::Spacing();
                }
                ImGui::PopID();
            }
        }
    }
    ImGui::EndChild();
}

void EditorApplication::DrawReticleUsageHighlightPlaceholder(const ViewportState& viewport)
{
    const editor::ReticleUsageHighlightResult* usageHighlight = ResolveReticleUsageHighlight();
    if (usageHighlight == nullptr)
    {
        return;
    }

    ImDrawList* drawList = ImGui::GetWindowDrawList();
    const mfd::PageDefinition* page = ActivePage();
    const editor::ReticleUsageHighlightPage* currentPageHighlight = nullptr;
    if (page != nullptr)
    {
        const auto iterator = std::find_if(usageHighlight->pages.begin(),
                                           usageHighlight->pages.end(),
                                           [this](const editor::ReticleUsageHighlightPage& usagePage)
                                           {
                                               return usagePage.currentPageIndex == documentState_.selection.pageIndex;
                                           });
        if (iterator != usageHighlight->pages.end())
        {
            currentPageHighlight = &(*iterator);
        }
    }

    if (page != nullptr && currentPageHighlight != nullptr)
    {
        for (const int reticleIndex : currentPageHighlight->matchingReticleIndices)
        {
            if (reticleIndex < 0 || reticleIndex >= static_cast<int>(page->staticReticles.size()))
            {
                continue;
            }

            const auto& reticle = page->staticReticles[static_cast<std::size_t>(reticleIndex)];
            if (!IsReticleVisibleInEditor(*page, reticle)) continue;
            const ReticleScreenBounds bounds = ComputeReticleScreenBounds(reticle, viewport);
            if (!bounds.valid)
            {
                continue;
            }

            drawList->AddRectFilled(bounds.min, bounds.max, IM_COL32(255, 210, 102, 24), 5.0f);
            drawList->AddRect(bounds.min, bounds.max, IM_COL32(255, 210, 102, 255), 5.0f, 0, 2.2f);
        }

        if (currentPageHighlight->matchingStrobe)
        {
            for (const auto& strobe : page->strobes)
            {
                if (!IsPageStrobeVisibleInEditor(*page, strobe))
                {
                    continue;
                }

                const ReticleScreenBounds strobeBounds = ComputeReticleScreenBounds(strobe.reticle, viewport);
                if (!strobeBounds.valid)
                {
                    continue;
                }

                drawList->AddRectFilled(strobeBounds.min, strobeBounds.max, IM_COL32(255, 210, 102, 18), 5.0f);
                drawList->AddRect(strobeBounds.min, strobeBounds.max, IM_COL32(255, 210, 102, 220), 5.0f, 0, 2.0f);
            }
        }
    }

    const bool noUsage = !usageHighlight->hasUsage;
    const std::string header = editor::app::ReticleUsageHighlightHeadline(*usageHighlight);
    // Empty unless the asset scan was cut short: the list is then a lower bound and the panel says so.
    const std::string scanNotice = editor::app::ReticleUsageHighlightScanNotice(*usageHighlight);
    const float lineHeight = ImGui::GetTextLineHeightWithSpacing();
    const std::size_t shownPages = std::min<std::size_t>(4U, usageHighlight->pages.size());
    const float panelWidth = 320.0f;
    const float noticeWrapWidth = panelWidth - 24.0f;
    const float listHeight = 42.0f + lineHeight * static_cast<float>(shownPages) + (shownPages > 0U ? 6.0f : 0.0f);
    const float noticeHeight =
        scanNotice.empty() ? 0.0f : ImGui::CalcTextSize(scanNotice.c_str(), nullptr, false, noticeWrapWidth).y + 8.0f;
    const float panelHeight = listHeight + noticeHeight;
    const ImVec2 panelMin(viewport.origin.x + 12.0f, viewport.origin.y + viewport.size.y - panelHeight - 12.0f);
    const ImVec2 panelMax(panelMin.x + panelWidth, panelMin.y + panelHeight);
    drawList->AddRectFilled(panelMin, panelMax, IM_COL32(33, 49, 59, 220), 6.0f);
    drawList->AddRect(panelMin, panelMax, IM_COL32(255, 210, 102, noUsage ? 160 : 220), 6.0f, 0, 1.5f);
    drawList->AddText(ImVec2(panelMin.x + 10.0f, panelMin.y + 8.0f),
                      noUsage ? IM_COL32(220, 235, 240, 255) : IM_COL32(255, 224, 176, 255),
                      header.c_str());

    float currentY = panelMin.y + 8.0f + lineHeight;
    for (std::size_t index = 0; index < shownPages; ++index)
    {
        const editor::ReticleUsageHighlightPage& usagePage = usageHighlight->pages[index];
        const std::string label = std::string("- ") + usagePage.pageName;
        drawList->AddText(ImVec2(panelMin.x + 12.0f, currentY), IM_COL32(220, 235, 240, 255), label.c_str());
        currentY += lineHeight;
    }

    if (usageHighlight->pages.size() > shownPages)
    {
        const std::string more = "+" + std::to_string(usageHighlight->pages.size() - shownPages) + " more";
        drawList->AddText(ImVec2(panelMin.x + 12.0f, currentY), IM_COL32(170, 186, 198, 255), more.c_str());
    }

    if (!scanNotice.empty())
    {
        drawList->AddText(ImGui::GetFont(),
                          ImGui::GetFontSize(),
                          ImVec2(panelMin.x + 12.0f, panelMin.y + listHeight),
                          IM_COL32(255, 196, 120, 255),
                          scanNotice.c_str(),
                          nullptr,
                          noticeWrapWidth);
    }
}

const editor::ReticleUsageHighlightResult* EditorApplication::ResolveReticleUsageHighlight()
{
    const mfd::ReticleGroup* selectedReticle = SelectedLibraryReticle();
    if (!layoutState_.pagePreviewViewOptions.highlightReticleUsages || selectedReticle == nullptr)
    {
        return nullptr;
    }

    std::filesystem::path templateFile = documentState_.loaded.window.reticleLibraryFolder;
    if (const auto iterator = documentState_.files.templateFiles.find(documentState_.selection.libraryReticleId); iterator != documentState_.files.templateFiles.end())
    {
        templateFile = iterator->second;
    }

    const std::filesystem::path assetsRoot = documentState_.assetPaths.ResolveAssetRootForPath(templateFile);
    if (!previewState_.reticleUsageHighlightCache.dirty &&
        mfd::PageNamesEqual(previewState_.reticleUsageHighlightCache.templateId, selectedReticle->id) &&
        previewState_.reticleUsageHighlightCache.assetsRoot == assetsRoot)
    {
        return &previewState_.reticleUsageHighlightCache.result;
    }

    previewState_.reticleUsageHighlightCache.result = services_.reticleUsageHighlight.BuildHighlight(
        documentState_.loaded,
        documentState_.files,
        editor::ReticleUsageHighlightRequest {
            selectedReticle->id,
            assetsRoot});
    previewState_.reticleUsageHighlightCache.templateId = selectedReticle->id;
    previewState_.reticleUsageHighlightCache.assetsRoot = assetsRoot;
    previewState_.reticleUsageHighlightCache.dirty = false;
    return &previewState_.reticleUsageHighlightCache.result;
}

void EditorApplication::InvalidateReticleUsageHighlightCache() noexcept
{
    previewState_.reticleUsageHighlightCache.dirty = true;
}

void EditorApplication::ClearLayerFocus(const bool announceStatus)
{
    if (layoutState_.layerFocusState.focusedLayerId.empty())
    {
        return;
    }

    layoutState_.layerFocusState.focusedLayerId.clear();
    SanitizePageReticleSelectionForCurrentFocus();
    if (announceStatus)
    {
        if (const mfd::PageDefinition* page = ActivePage(); page != nullptr)
        {
            RebuildStatus("Layer focus cleared on page '" + page->name + "'.", false);
        }
        else
        {
            RebuildStatus("Layer focus cleared.", false);
        }
    }
}

void EditorApplication::SanitizeLayerFocusForActivePage()
{
    if (const mfd::PageDefinition* page = ActivePage(); page != nullptr)
    {
        services_.layerFocus.SanitizeFocusState(*page, layoutState_.layerFocusState);
    }
    else
    {
        layoutState_.layerFocusState = {};
    }
}

void EditorApplication::SanitizePageReticleSelectionForCurrentFocus()
{
    if (documentState_.selection.kind != SelectionKind::PageReticle &&
        documentState_.selection.kind != SelectionKind::PageTitle &&
        documentState_.selection.kind != SelectionKind::PageStrobe)
    {
        return;
    }

    mfd::PageDefinition* page = ActivePage();
    if (page == nullptr || documentState_.selection.pageIndex < 0 || documentState_.selection.pageIndex >= static_cast<int>(documentState_.loaded.document.pages.size()))
    {
        documentState_.selection.pageReticleIndex = -1;
        documentState_.selection.pageReticleIndices.clear();
        return;
    }

    if (documentState_.selection.kind == SelectionKind::PageTitle)
    {
        return;
    }

    if (documentState_.selection.kind == SelectionKind::PageStrobe)
    {
        mfd::PageStrobeDefinition* strobe = SelectedPageStrobe();
        if (strobe == nullptr)
        {
            SelectPage(documentState_.selection.pageIndex);
        }
        return;
    }

    const std::vector<int> filtered =
        services_.layerFocus.FilterSelectableReticleIndices(*page, documentState_.selection.pageReticleIndices, layoutState_.layerFocusState);
    if (filtered.empty())
    {
        SelectPage(documentState_.selection.pageIndex);
        return;
    }

    documentState_.selection.pageReticleIndices = filtered;
    if (std::find(filtered.begin(), filtered.end(), documentState_.selection.pageReticleIndex) == filtered.end())
    {
        documentState_.selection.pageReticleIndex = filtered.back();
    }
}

bool EditorApplication::IsPageReticleSelectableInCurrentFocus(const mfd::PageDefinition& page,
                                                              const mfd::ReticleGroup& reticle) const
{
    return services_.layerFocus.IsReticleSelectable(page, reticle, layoutState_.layerFocusState);
}

bool EditorApplication::ShouldDimPageReticleInCurrentFocus(const mfd::PageDefinition& page,
                                                           const mfd::ReticleGroup& reticle) const
{
    return services_.layerFocus.ShouldReticleBeDimmed(page, reticle, layoutState_.layerFocusState);
}

std::string EditorApplication::ActiveInsertionLayerId(const mfd::PageDefinition& page) const
{
    if (services_.layerFocus.IsFocusActive(page, layoutState_.layerFocusState))
    {
        return layoutState_.layerFocusState.focusedLayerId;
    }

    return DefaultEditorLayerId(page);
}

void EditorApplication::DrawPagePreviewGizmos(const ViewportState& viewport, const mfd::PageDefinition& page)
{
    if (documentState_.selection.kind == SelectionKind::Widget) { DrawWidgetPreviewGizmo(viewport, page); return; }
    if (documentState_.selection.kind == SelectionKind::Container)
    {
        std::vector<mfd::api1::ContainerLayoutNode> layouts;
        std::string layoutError;
        if (!mfd::api1::EvaluateContainersWithWidgets(page.containers, page.widgets, layouts, layoutError)) return;
        const auto selectedLayout = std::find_if(
            layouts.begin(),
            layouts.end(),
            [this](const mfd::api1::ContainerLayoutNode& node)
            {
                return node.id == documentState_.selection.containerId;
            });
        if (selectedLayout == layouts.end()) return;

        const mfd::api1::ContainerRect& bounds = selectedLayout->bounds;
        const ImVec2 topLeft = viewport.ToScreen(
            {bounds.center.x - bounds.size.x * 0.5f, bounds.center.y + bounds.size.y * 0.5f});
        const ImVec2 bottomRight = viewport.ToScreen(
            {bounds.center.x + bounds.size.x * 0.5f, bounds.center.y - bounds.size.y * 0.5f});
        const ImVec2 topRight(bottomRight.x, topLeft.y);
        const ImVec2 bottomLeft(topLeft.x, bottomRight.y);
        ImDrawList* drawList = ImGui::GetWindowDrawList();
        drawList->AddRect(topLeft, bottomRight, IM_COL32(255, 193, 92, 255), 3.0f, 0, 2.0f);
        const mfd::api1::ContainerDefinition* selected = SelectedContainer();
        if (selected == nullptr || selected->sizeMode == mfd::api1::ContainerSizeMode::FitContent) return;
        for (const ImVec2 corner : std::array<ImVec2, 4U> {topLeft, topRight, bottomRight, bottomLeft})
        {
            drawList->AddRectFilled(ImVec2(corner.x - 5.5f, corner.y - 5.5f),
                                    ImVec2(corner.x + 5.5f, corner.y + 5.5f),
                                    IM_COL32(255, 193, 92, 255),
                                    2.0f);
        }
        return;
    }

    const auto drawSingleSelectionHandles = [&viewport](const mfd::ReticleGroup& reticle, const ReticleScreenBounds& bounds)
    {
        const mfd::Vec2 visualCenterLogical = mfd::ApplyTransform(ReticleVisualCenterLocal(reticle), reticle.transform);
        const ImVec2 center = viewport.ToScreen(visualCenterLogical);
        const ImVec2 topLeft = bounds.min;
        const ImVec2 topRight(bounds.max.x, bounds.min.y);
        const ImVec2 bottomRight = bounds.max;
        const ImVec2 bottomLeft(bounds.min.x, bounds.max.y);
        const ImVec2 topCenter((bounds.min.x + bounds.max.x) * 0.5f, bounds.min.y);
        const ImVec2 rotateHandle(topCenter.x, topCenter.y - 26.0f);

        ImDrawList* drawList = ImGui::GetWindowDrawList();
        drawList->AddCircle(center, 5.0f, IM_COL32(84, 219, 201, 255), 18, 2.0f);
        drawList->AddLine(topCenter, rotateHandle, IM_COL32(110, 180, 250, 255), 1.5f);
        drawList->AddCircle(rotateHandle, 8.0f, IM_COL32(110, 180, 250, 255), 20, 2.0f);
        drawList->AddLine(ImVec2(rotateHandle.x + 5.0f, rotateHandle.y - 3.0f),
                          ImVec2(rotateHandle.x + 10.0f, rotateHandle.y - 7.0f),
                          IM_COL32(110, 180, 250, 255),
                          2.0f);
        drawList->AddLine(ImVec2(rotateHandle.x + 5.0f, rotateHandle.y - 3.0f),
                          ImVec2(rotateHandle.x + 10.0f, rotateHandle.y + 1.0f),
                          IM_COL32(110, 180, 250, 255),
                          2.0f);

        const auto drawCorner = [drawList](const ImVec2 corner)
        {
            drawList->AddRectFilled(ImVec2(corner.x - 5.5f, corner.y - 5.5f),
                                    ImVec2(corner.x + 5.5f, corner.y + 5.5f),
                                    IM_COL32(255, 193, 92, 255),
                                    2.0f);
        };

        drawCorner(topLeft);
        drawCorner(topRight);
        drawCorner(bottomRight);
        drawCorner(bottomLeft);
    };

    if (documentState_.selection.kind == SelectionKind::PageTitle)
    {
        const mfd::ReticleGroup& titleReticle = BuildPageTitlePreviewReticle(page);
        if (!titleReticle.visible)
        {
            return;
        }

        const ReticleScreenBounds bounds = ComputeReticleScreenBounds(titleReticle, viewport);
        if (!bounds.valid)
        {
            return;
        }

        ImGui::GetWindowDrawList()->AddRect(bounds.min, bounds.max, IM_COL32(84, 219, 201, 255), 4.0f, 0, 2.0f);
        drawSingleSelectionHandles(titleReticle, bounds);
        return;
    }

    if (documentState_.selection.kind == SelectionKind::PageStrobe)
    {
        const mfd::ReticleGroup* strobeReticle = SelectedPageStrobeReticle();
        if (strobeReticle == nullptr || !IsPageStrobeIndexVisibleInEditor(page, documentState_.selection.pageReticleIndex))
        {
            return;
        }

        const ReticleScreenBounds bounds = ComputeReticleScreenBounds(*strobeReticle, viewport);
        if (!bounds.valid)
        {
            return;
        }

        ImGui::GetWindowDrawList()->AddRect(bounds.min, bounds.max, IM_COL32(84, 219, 201, 255), 4.0f, 0, 2.0f);
        drawSingleSelectionHandles(*strobeReticle, bounds);
        return;
    }

    const std::vector<int> selectedIndices = SelectedPageReticleIndices();
    if (selectedIndices.empty() || documentState_.selection.kind != SelectionKind::PageReticle)
    {
        return;
    }

    ImDrawList* drawList = ImGui::GetWindowDrawList();
    ReticleScreenBounds selectionBounds;
    for (const int reticleIndex : selectedIndices)
    {
        const mfd::ReticleGroup& selectedReticle = page.staticReticles[static_cast<std::size_t>(reticleIndex)];
        if (!IsReticleVisibleInEditor(page, selectedReticle))
        {
            continue;
        }

        const ReticleScreenBounds bounds = ComputeReticleScreenBounds(selectedReticle, viewport);
        if (!bounds.valid)
        {
            continue;
        }

        const bool primarySelection = reticleIndex == documentState_.selection.pageReticleIndex;
        drawList->AddRect(bounds.min,
                          bounds.max,
                          primarySelection ? IM_COL32(84, 219, 201, 255) : IM_COL32(84, 219, 201, 150),
                          4.0f,
                          0,
                          primarySelection ? 2.0f : 1.2f);

        if (!selectionBounds.valid)
        {
            selectionBounds = bounds;
        }
        else
        {
            selectionBounds.min.x = std::min(selectionBounds.min.x, bounds.min.x);
            selectionBounds.min.y = std::min(selectionBounds.min.y, bounds.min.y);
            selectionBounds.max.x = std::max(selectionBounds.max.x, bounds.max.x);
            selectionBounds.max.y = std::max(selectionBounds.max.y, bounds.max.y);
        }
    }

    if (!selectionBounds.valid)
    {
        return;
    }

    selectionBounds.center = ImVec2((selectionBounds.min.x + selectionBounds.max.x) * 0.5f,
                                    (selectionBounds.min.y + selectionBounds.max.y) * 0.5f);

    if (selectedIndices.size() != 1U)
    {
        const std::string label = std::to_string(selectedIndices.size()) + " reticles selected";
        const ImVec2 textSize = ImGui::CalcTextSize(label.c_str());
        const ImVec2 tagMin(selectionBounds.min.x + 8.0f, selectionBounds.min.y + 8.0f);
        const ImVec2 tagMax(tagMin.x + textSize.x + 14.0f, tagMin.y + textSize.y + 8.0f);
        drawList->AddRectFilled(tagMin, tagMax, IM_COL32(7, 15, 23, 220), 5.0f);
        drawList->AddText(ImVec2(tagMin.x + 7.0f, tagMin.y + 4.0f), IM_COL32(216, 233, 246, 255), label.c_str());
        return;
    }

    const mfd::ReticleGroup* reticle = SelectedPageReticle();
    if (reticle == nullptr || !IsReticleVisibleInEditor(page, *reticle))
    {
        return;
    }

    const ReticleScreenBounds bounds = ComputeReticleScreenBounds(*reticle, viewport);
    if (!bounds.valid)
    {
        return;
    }

    const auto& overrideId = documentState_.selection.pageTextOverrideId;
    if (!overrideId.empty())
    {
        const int index = editor::app::FindPageTextOverride(*reticle, overrideId);
        if (index >= 0)
        {
            const auto field = ComputePrimitiveScreenBounds(*reticle, reticle->primitives[static_cast<std::size_t>(index)], viewport);
            if (field.valid) drawList->AddRect(field.min, field.max, IM_COL32(255, 209, 102, 255), 2.0f, 0, 2.0f);
        }
    }
    drawSingleSelectionHandles(*reticle, bounds);
}

void EditorApplication::CancelPreviewInteraction() noexcept
{
    interactionState_.mode = InteractionMode::None;
    interactionState_.reticleIndex = -1;
    interactionState_.reticleIndices.clear();
    interactionState_.startReticleTransforms.clear();
    interactionState_.containerId.clear();
}

bool EditorApplication::HandleArmedPreviewToolInteraction(const ViewportState& viewport, const ImVec2 mouse)
{
    const bool zoomDragging = interactionState_.mode == InteractionMode::ZoomBoxDrag;
    const bool selectDragging = interactionState_.mode == InteractionMode::SmartSelectDrag;
    if (!zoomDragging && !selectDragging && layoutState_.armedPreviewTool == PreviewTool::None)
    {
        return false;
    }

    // Esc disarms the tool or abandons an in-progress marquee without acting on it.
    if (ImGui::IsKeyPressed(ImGuiKey_Escape))
    {
        CancelPreviewInteraction();
        layoutState_.armedPreviewTool = PreviewTool::None;
        return true;
    }

    if (!zoomDragging && !selectDragging)
    {
        // Armed but idle: only consume the left press that starts the marquee, leaving wheel zoom,
        // panning and the context menu reachable while the user lines the drag up.
        if (!IsMouseButtonPressed(MOUSE_BUTTON_LEFT))
        {
            return false;
        }

        interactionState_.mode = layoutState_.armedPreviewTool == PreviewTool::ZoomBox
                                     ? InteractionMode::ZoomBoxDrag
                                     : InteractionMode::SmartSelectDrag;
        interactionState_.startCornerScreen = mouse;
        interactionState_.reticleIndex = -1;
        interactionState_.reticleIndices.clear();
        interactionState_.startReticleTransforms.clear();
        return true;
    }

    const ImVec2 start = interactionState_.startCornerScreen;
    const ImVec2 rectMin(std::min(start.x, mouse.x), std::min(start.y, mouse.y));
    const ImVec2 rectMax(std::max(start.x, mouse.x), std::max(start.y, mouse.y));

    ImDrawList* const drawList = ImGui::GetWindowDrawList();
    const ImU32 fillColor = zoomDragging ? IM_COL32(110, 180, 250, 36) : IM_COL32(84, 219, 201, 36);
    const ImU32 lineColor = zoomDragging ? IM_COL32(110, 180, 250, 230) : IM_COL32(84, 219, 201, 230);
    drawList->AddRectFilled(rectMin, rectMax, fillColor);
    drawList->AddRect(rectMin, rectMax, lineColor, 0.0f, 0, 1.5f);

    if (IsMouseButtonReleased(MOUSE_BUTTON_LEFT))
    {
        if (zoomDragging)
        {
            ZoomPagePreviewToScreenRect(viewport, rectMin, rectMax);
        }
        else
        {
            SmartSelectPageReticlesInScreenRect(viewport, rectMin, rectMax);
        }
        CancelPreviewInteraction();
        layoutState_.armedPreviewTool = PreviewTool::None; // one-shot: revert to normal selection.
    }
    return true;
}

void EditorApplication::ZoomPagePreviewToScreenRect(const ViewportState& viewport, const ImVec2 rectMin, const ImVec2 rectMax)
{
    const float pixelWidth = rectMax.x - rectMin.x;
    const float pixelHeight = rectMax.y - rectMin.y;
    if (pixelWidth < 4.0f || pixelHeight < 4.0f)
    {
        return; // ignore a stray click or a degenerate box.
    }

    const mfd::Vec2 cornerA = viewport.ToLogical(rectMin);
    const mfd::Vec2 cornerB = viewport.ToLogical(rectMax);

    constexpr float kMinPageZoom = 0.1f;
    constexpr float kMaxPageZoom = 20.0f;
    const float currentZoom = std::clamp(mfd::SanitizeZoom(layoutState_.pagePreviewView.zoom), kMinPageZoom, kMaxPageZoom);
    const float fitRatio = std::min(viewport.size.x / pixelWidth, viewport.size.y / pixelHeight);
    const float nextZoom = std::clamp(currentZoom * fitRatio, kMinPageZoom, kMaxPageZoom);

    layoutState_.pagePreviewView.center = {(cornerA.x + cornerB.x) * 0.5f, (cornerA.y + cornerB.y) * 0.5f};
    layoutState_.pagePreviewView.zoom = nextZoom;
}

void EditorApplication::SmartSelectPageReticlesInScreenRect(const ViewportState& viewport, const ImVec2 rectMin, const ImVec2 rectMax)
{
    mfd::PageDefinition* page = ActivePage();
    if (page == nullptr || (rectMax.x - rectMin.x < 3.0f && rectMax.y - rectMin.y < 3.0f))
    {
        return;
    }

    std::vector<int> hits;
    for (int reticleIndex = 0; reticleIndex < static_cast<int>(page->staticReticles.size()); ++reticleIndex)
    {
        const mfd::ReticleGroup& reticle = page->staticReticles[static_cast<std::size_t>(reticleIndex)];
        // Only visible, currently selectable reticles qualify: IsPageReticleSelectableInCurrentFocus
        // already restricts the picker to the focused layer, or to every layer in full view.
        if (!IsReticleVisibleInEditor(*page, reticle) || !IsPageReticleSelectableInCurrentFocus(*page, reticle))
        {
            continue;
        }

        const LogicalBounds bounds = ComputeReticleWorldBounds(reticle);
        if (!bounds.valid)
        {
            continue;
        }

        const ImVec2 cornerA = viewport.ToScreen(bounds.min);
        const ImVec2 cornerB = viewport.ToScreen(bounds.max);
        const ImVec2 reticleMin(std::min(cornerA.x, cornerB.x), std::min(cornerA.y, cornerB.y));
        const ImVec2 reticleMax(std::max(cornerA.x, cornerB.x), std::max(cornerA.y, cornerB.y));
        if (ScreenRectsOverlap(rectMin, rectMax, reticleMin, reticleMax))
        {
            hits.push_back(reticleIndex);
        }
    }

    if (hits.empty())
    {
        return;
    }

    AddPageReticlesToSelection(documentState_.selection.pageIndex, hits);
}

void EditorApplication::AddPageReticlesToSelection(const int pageIndex, const std::vector<int>& reticleIndices)
{
    if (pageIndex < 0 || pageIndex >= static_cast<int>(documentState_.loaded.document.pages.size()) || reticleIndices.empty())
    {
        return;
    }

    mfd::PageDefinition& page = documentState_.loaded.document.pages[static_cast<std::size_t>(pageIndex)];

    // Widen an existing page-reticle selection on the same page; any other selection kind (title,
    // strobe, library or a different page) is replaced by the marquee result.
    std::vector<int> indices;
    if (documentState_.selection.kind == SelectionKind::PageReticle && documentState_.selection.pageIndex == pageIndex)
    {
        indices = documentState_.selection.pageReticleIndices;
    }

    for (const int reticleIndex : reticleIndices)
    {
        if (reticleIndex < 0 || reticleIndex >= static_cast<int>(page.staticReticles.size()) ||
            !IsPageReticleSelectableInCurrentFocus(page, page.staticReticles[static_cast<std::size_t>(reticleIndex)]))
        {
            continue;
        }
        if (std::find(indices.begin(), indices.end(), reticleIndex) == indices.end())
        {
            indices.push_back(reticleIndex);
        }
    }

    if (indices.empty())
    {
        return;
    }

    std::sort(indices.begin(), indices.end());
    documentState_.selection.kind = SelectionKind::PageReticle;
    documentState_.selection.pageIndex = pageIndex;
    documentState_.selection.pageReticleIndices = indices;
    documentState_.selection.pageReticleIndex = indices.back();
    interactionState_.mode = InteractionMode::None;
    interactionState_.reticleIndex = -1;
    interactionState_.reticleIndices.clear();
    interactionState_.startReticleTransforms.clear();
    interactionState_.primitiveIndex = -1;
    interactionState_.handleIndex = -1;
    interactionState_.handleKind = PrimitiveHandleKind::None;
}

void EditorApplication::FitActivePageContentToPageBorder()
{
    mfd::PageDefinition* page = ActivePage();
    if (page == nullptr)
    {
        return;
    }

    // The "drawn content" is the set of visible static reticles; bound them in logical space.
    LogicalBounds content;
    std::vector<int> fitIndices;
    for (int reticleIndex = 0; reticleIndex < static_cast<int>(page->staticReticles.size()); ++reticleIndex)
    {
        const mfd::ReticleGroup& reticle = page->staticReticles[static_cast<std::size_t>(reticleIndex)];
        if (!IsReticleVisibleInEditor(*page, reticle))
        {
            continue;
        }

        const LogicalBounds bounds = ComputeReticleWorldBounds(reticle);
        if (!bounds.valid)
        {
            continue;
        }

        IncludeLogicalBounds(content, bounds);
        fitIndices.push_back(reticleIndex);
    }

    if (!content.valid || fitIndices.empty())
    {
        RebuildStatus("Fit to page: no visible page reticle to fit.", true);
        return;
    }

    const mfd::Vec2 border = editor::app::ComputePageBorderHalfExtent(
        documentState_.loaded.window.width, documentState_.loaded.window.height);
    const float contentHalfX = std::max(1e-4f, (content.max.x - content.min.x) * 0.5f);
    const float contentHalfY = std::max(1e-4f, (content.max.y - content.min.y) * 0.5f);

    // Leave a small breathing band inside the border so the content never kisses the edges.
    constexpr float kFitMargin = 0.92f;
    const float scale = std::min(border.x * kFitMargin / contentHalfX, border.y * kFitMargin / contentHalfY);
    if (!std::isfinite(scale) || scale <= 0.0f)
    {
        return;
    }

    const mfd::Vec2 contentCenter {(content.min.x + content.max.x) * 0.5f, (content.min.y + content.max.y) * 0.5f};

    // Snapshot before mutating so the whole fit is a single Ctrl+Z step.
    PushUndoSnapshot();
    for (const int reticleIndex : fitIndices)
    {
        mfd::Transform2D& transform = page->staticReticles[static_cast<std::size_t>(reticleIndex)].transform;
        transform.position = {(transform.position.x - contentCenter.x) * scale,
                              (transform.position.y - contentCenter.y) * scale};
        transform.scale = {transform.scale.x * scale, transform.scale.y * scale};
    }

    RebuildStatus("Fit to page: scaled and centered the page content inside the page border.", false);
}

void EditorApplication::BeginContainerResize(const mfd::api1::ContainerDefinition& container,
                                            const ImVec2 mouse, const ImVec2 center)
{
    interactionState_.containerId = container.id;
    interactionState_.startContainerGeometry = container.geometry;
    interactionState_.resizeGesture.Begin(mouse, center);
    interactionState_.transformUndoRecorded = false;
    interactionState_.mode = InteractionMode::ResizeContainer;
}

void EditorApplication::RecordTransformUndoOnce()
{
    if (!interactionState_.transformUndoRecorded)
    {
        PushUndoSnapshot();
        interactionState_.transformUndoRecorded = true;
    }
}

void EditorApplication::BeginReticleInteraction(const InteractionMode mode,
                                                const ViewportState& viewport,
                                                const ImVec2 mouse,
                                                const mfd::Transform2D& selectedTransform,
                                                const mfd::ReticleGroup& selectedPreviewReticle)
{
    interactionState_.reticleIndex =
        documentState_.selection.kind == SelectionKind::PageReticle ? documentState_.selection.pageReticleIndex : -1;
    interactionState_.reticleIndices.clear();
    interactionState_.startReticleTransforms.clear();
    if (documentState_.selection.kind == SelectionKind::PageReticle)
    {
        FocusPageTextAt(selectedPreviewReticle, viewport, mouse);
        interactionState_.reticleIndices = {documentState_.selection.pageReticleIndex};
        interactionState_.startReticleTransforms = {selectedTransform};
    }
    interactionState_.startTransform = selectedTransform;
    interactionState_.startReticleVisualCenterLocal = ReticleVisualCenterLocal(selectedPreviewReticle);
    interactionState_.startMouseLogical = viewport.ToLogical(mouse);
    const mfd::Vec2 interactionPivotLogical =
        mfd::ApplyTransform(interactionState_.startReticleVisualCenterLocal, interactionState_.startTransform);
    interactionState_.startAngleDegrees =
        std::atan2(interactionState_.startMouseLogical.y - interactionPivotLogical.y,
                   interactionState_.startMouseLogical.x - interactionPivotLogical.x) *
        180.0f / 3.14159265f;
    interactionState_.transformUndoRecorded = false;
    if (mode == InteractionMode::ScaleReticle)
        interactionState_.resizeGesture.Begin(mouse, viewport.ToScreen(interactionPivotLogical));
    interactionState_.mode = mode;
}

void EditorApplication::HandlePreviewInteraction(const ViewportState& viewport)
{
    using editor::tutorial::TutorialStepId;

    mfd::PageDefinition* page = ActivePage();
    if (page == nullptr)
    {
        return;
    }

    ViewportState interactiveViewport = viewport;
    interactiveViewport.view = layoutState_.pagePreviewView;

    const bool leftMouseDown = IsMouseButtonDown(MOUSE_BUTTON_LEFT);
    const bool rightMouseDown = IsMouseButtonDown(MOUSE_BUTTON_RIGHT);
    const ImVec2 mouse = ImGui::GetMousePos();
    const ImVec2 viewportMax(viewport.origin.x + viewport.size.x, viewport.origin.y + viewport.size.y);
    const std::optional<mfd::Vec2> mouseLogical =
        IsPointInsideRect(mouse, viewport.origin, viewportMax) ? std::optional<mfd::Vec2> {viewport.ToLogical(mouse)}
                                                               : std::nullopt;
    // Mirror the page-preview toolbar's leading tool slots so a drag never starts under a button.
    const ViewportToolbarLayout toolbarLayout =
        ComputeViewportToolbarLayout(viewport.origin,
                                     mfd::SanitizeZoom(layoutState_.pagePreviewView.zoom),
                                     mouseLogical,
                                     kPagePreviewLeadingToolCount);
    const bool mouseInsideViewport = IsPointInsideRect(mouse, viewport.origin, viewportMax);
    const bool mouseInsideToolbar = IsPointInsideRect(mouse, toolbarLayout.toolbarMin, toolbarLayout.toolbarMax);
    const bool anyPopupOpen = ImGui::IsPopupOpen((const char*)nullptr, ImGuiPopupFlags_AnyPopupId);
    if (!mouseInsideViewport || mouseInsideToolbar || anyPopupOpen)
    {
        if (widgetPreviewController_.Enabled())
        {
            widgetPreviewController_.CancelPointerInteraction();
        }
        if (interactionState_.mode != InteractionMode::None)
        {
            const bool interactionButtonReleased =
                interactionState_.mode == InteractionMode::PanPage ? !rightMouseDown : !leftMouseDown;
            if (anyPopupOpen || interactionButtonReleased)
            {
                if (interactionState_.mode == InteractionMode::PanPage)
                {
                    layoutState_.suppressNextPagePreviewContextMenu = false;
                }
                CancelPreviewInteraction();
            }
        }
        return;
    }

    // One-shot marquee tools (zoom-box / smart-select) take over the left button while armed or
    // while a marquee drag is already in progress, before any selection or move handling runs.
    if (HandleArmedPreviewToolInteraction(interactiveViewport, mouse))
    {
        return;
    }

    const float wheelDelta = ImGui::GetIO().MouseWheel;
    if (interactionState_.mode == InteractionMode::None && std::abs(wheelDelta) > 0.0001f)
    {
        constexpr float kMinPageZoom = 0.1f;
        constexpr float kMaxPageZoom = 20.0f;
        constexpr float kWheelZoomStep = 1.12f;

        const float currentZoom = std::clamp(mfd::SanitizeZoom(layoutState_.pagePreviewView.zoom), kMinPageZoom, kMaxPageZoom);
        const float nextZoom =
            std::clamp(currentZoom * std::pow(kWheelZoomStep, wheelDelta), kMinPageZoom, kMaxPageZoom);
        if (std::abs(nextZoom - currentZoom) > 0.0001f)
        {
            const mfd::Vec2 mouseLogicalBeforeZoom = interactiveViewport.ToLogical(mouse);
            const mfd::Vec2 viewedOffset = mouseLogicalBeforeZoom - layoutState_.pagePreviewView.center;
            const float zoomRatio = currentZoom / nextZoom;

            layoutState_.pagePreviewView.zoom = nextZoom;
            layoutState_.pagePreviewView.center = {
                mouseLogicalBeforeZoom.x - viewedOffset.x * zoomRatio,
                mouseLogicalBeforeZoom.y - viewedOffset.y * zoomRatio};
            interactiveViewport.view = layoutState_.pagePreviewView;
        }
    }

    if (widgetPreviewController_.Enabled())
    {
        if (interactionState_.mode == InteractionMode::None &&
            rightMouseDown && ImGui::IsMouseDragging(ImGuiMouseButton_Right))
        {
            interactionState_.mode = InteractionMode::PanPage;
            layoutState_.suppressNextPagePreviewContextMenu = true;
            interactionState_.reticleIndex = -1;
            interactionState_.reticleIndices.clear();
            interactionState_.startReticleTransforms.clear();
        }
        if (interactionState_.mode == InteractionMode::PanPage)
        {
            ApplyMouseTransform(interactiveViewport);
            if (!rightMouseDown)
            {
                CancelPreviewInteraction();
            }
            return;
        }

        const PageMinimapState previewMinimap = layoutState_.pagePreviewViewOptions.showMinimap
                                                    ? ComputePageMinimapState(*page, interactiveViewport)
                                                    : PageMinimapState {};
        const bool minimapBlocksPointer = previewMinimap.valid &&
                                          IsPointInsideRect(mouse, previewMinimap.contentMin, previewMinimap.contentMax);
        if (HandleWidgetPreviewTestInteraction(*page, interactiveViewport, mouse, minimapBlocksPointer))
        {
            return;
        }
    }

    const PageMinimapState minimap =
        layoutState_.pagePreviewViewOptions.showMinimap ? ComputePageMinimapState(*page, interactiveViewport) : PageMinimapState {};
    const bool mouseInsideMinimap =
        layoutState_.pagePreviewViewOptions.showMinimap && minimap.valid && IsPointInsideRect(mouse, minimap.contentMin, minimap.contentMax);
    if (interactionState_.mode == InteractionMode::None && mouseInsideMinimap && IsMouseButtonPressed(MOUSE_BUTTON_LEFT))
    {
        interactionState_.mode = InteractionMode::NavigateMinimap;
        interactionState_.reticleIndex = -1;

        const LogicalBounds viewBounds = ComputeViewportLogicalBounds(interactiveViewport);
        bool clickedInsideViewRect = false;
        if (viewBounds.valid)
        {
            const ImVec2 viewA = ToMinimapScreen(minimap, viewBounds.min);
            const ImVec2 viewB = ToMinimapScreen(minimap, viewBounds.max);
            const ImVec2 viewMin(std::min(viewA.x, viewB.x), std::min(viewA.y, viewB.y));
            const ImVec2 viewMax(std::max(viewA.x, viewB.x), std::max(viewA.y, viewB.y));
            clickedInsideViewRect = IsPointInsideRect(mouse, viewMin, viewMax);
        }

        const mfd::Vec2 clickedLogical = ToMinimapLogical(minimap, mouse);
        if (clickedInsideViewRect)
        {
            layoutState_.minimapDragOffsetLogical = {
                clickedLogical.x - layoutState_.pagePreviewView.center.x,
                clickedLogical.y - layoutState_.pagePreviewView.center.y};
        }
        else
        {
            layoutState_.pagePreviewView.center = clickedLogical;
            layoutState_.minimapDragOffsetLogical = {};
            interactiveViewport.view = layoutState_.pagePreviewView;
        }
    }

    if (interactionState_.mode == InteractionMode::NavigateMinimap)
    {
        if (!minimap.valid)
        {
            interactionState_.mode = InteractionMode::None;
            interactionState_.reticleIndices.clear();
            interactionState_.startReticleTransforms.clear();
            return;
        }

        const mfd::Vec2 draggedLogical = ToMinimapLogical(minimap, mouse);
        layoutState_.pagePreviewView.center = {
            draggedLogical.x - layoutState_.minimapDragOffsetLogical.x,
            draggedLogical.y - layoutState_.minimapDragOffsetLogical.y};
        if (!leftMouseDown)
        {
            interactionState_.mode = InteractionMode::None;
            interactionState_.reticleIndices.clear();
            interactionState_.startReticleTransforms.clear();
        }
        return;
    }

    if (interactionState_.mode == InteractionMode::None &&
        !mouseInsideMinimap &&
        IsMouseButtonReleased(MOUSE_BUTTON_RIGHT))
    {
        if (layoutState_.suppressNextPagePreviewContextMenu)
        {
            layoutState_.suppressNextPagePreviewContextMenu = false;
            return;
        }

        if (ImGui::IsMouseDragging(ImGuiMouseButton_Right))
        {
            return;
        }

        // Keep every hovered reticle reachable so overlapping masks can still be clipped intentionally.
        const std::vector<int> hoveredReticleIndices = CollectPageReticlesAt(interactiveViewport, mouse);
        const std::vector<PageClipTarget> hoveredClipTargets = CollectPageClipTargetsAt(interactiveViewport, mouse);
        if (!hoveredReticleIndices.empty())
        {
            if (tutorial_->IsStepPhase(static_cast<int>(TutorialStepId::ClipCircleOutside), 0))
            {
                const auto tutorialTarget = std::find_if(
                    hoveredClipTargets.begin(),
                    hoveredClipTargets.end(),
                    [page, this](const PageClipTarget& candidate)
                    {
                        const mfd::ReticleGroup& reticle =
                            page->staticReticles[static_cast<std::size_t>(candidate.reticleIndex)];
                        return tutorial_->TrackedReticleId().empty() || reticle.id == tutorial_->TrackedReticleId();
                    });
                if (tutorialTarget == hoveredClipTargets.end())
                {
                    RebuildStatus("Tutorial: right-click the circle reticle created in the previous step.", true);
                    return;
                }

                tutorial_->AdvancePhase();
            }

            if (hoveredReticleIndices.size() == 1U &&
                !HasSelectedPageReticle(documentState_.selection.pageIndex, hoveredReticleIndices.front()))
            {
                SelectPageReticle(documentState_.selection.pageIndex, hoveredReticleIndices.front());
            }

            layoutState_.pagePreviewContextReticleIndices = hoveredReticleIndices;
            layoutState_.pagePreviewContextTargets = hoveredClipTargets;
            ImGui::OpenPopup("PageReticleContextMenu");
            return;
        }
    }

    if (interactionState_.mode == InteractionMode::None && rightMouseDown && ImGui::IsMouseDragging(ImGuiMouseButton_Right))
    {
        interactionState_.mode = InteractionMode::PanPage;
        layoutState_.suppressNextPagePreviewContextMenu = true;
        interactionState_.reticleIndex = -1;
        interactionState_.reticleIndices.clear();
        interactionState_.startReticleTransforms.clear();
    }

    if (UpdateWidgetPreviewGesture(interactiveViewport)) return;
    if (interactionState_.mode != InteractionMode::None)
    {
        ApplyMouseTransform(interactiveViewport);
        const bool interactionButtonReleased =
            interactionState_.mode == InteractionMode::PanPage ? !rightMouseDown : !leftMouseDown;
        if (interactionButtonReleased)
        {
            CancelPreviewInteraction();
        }
        return;
    }

    if (!IsMouseButtonPressed(MOUSE_BUTTON_LEFT))
    {
        return;
    }

    const bool additiveSelection = ImGui::GetIO().KeyCtrl;
    const std::optional<int> clickedReticleIndex = FindNearestPageReticle(viewport, mouse);
    if (!additiveSelection && !clickedReticleIndex && BeginWidgetPreviewGesture(interactiveViewport, mouse)) return;
    if (!additiveSelection && layoutState_.pagePreviewViewOptions.showGizmos)
    {
        std::vector<mfd::api1::ContainerLayoutNode> containerLayouts;
        std::string layoutError;
        if (mfd::api1::EvaluateContainersWithWidgets(page->containers, page->widgets, containerLayouts, layoutError))
        {
            const mfd::api1::ContainerLayoutNode* selectedLayout = nullptr;
            if (documentState_.selection.kind == SelectionKind::Container)
            {
                for (const mfd::api1::ContainerLayoutNode& layout : containerLayouts)
                {
                    if (layout.id == documentState_.selection.containerId)
                    {
                        selectedLayout = &layout;
                        break;
                    }
                }
            }
            if (selectedLayout != nullptr)
            {
                const auto& bounds = selectedLayout->bounds;
                const ImVec2 topLeft = interactiveViewport.ToScreen(
                    {bounds.center.x - bounds.size.x * 0.5f, bounds.center.y + bounds.size.y * 0.5f});
                const ImVec2 bottomRight = interactiveViewport.ToScreen(
                    {bounds.center.x + bounds.size.x * 0.5f, bounds.center.y - bounds.size.y * 0.5f});
                const ImVec2 center((topLeft.x + bottomRight.x) * 0.5f,
                                    (topLeft.y + bottomRight.y) * 0.5f);
                const std::array<ImVec2, 4U> corners {
                    topLeft,
                    ImVec2(bottomRight.x, topLeft.y),
                    bottomRight,
                    ImVec2(topLeft.x, bottomRight.y)};
                for (const ImVec2 corner : corners)
                {
                    if (Distance(mouse, corner) > 16.0f) continue;
                    const mfd::api1::ContainerDefinition* selected = SelectedContainer();
                    if (selected == nullptr) return;
                    if (selected->sizeMode == mfd::api1::ContainerSizeMode::FitContent) break;
                    BeginContainerResize(*selected, mouse, center);
                    return;
                }
            }

            if (!clickedReticleIndex.has_value())
            {
                const mfd::Vec2 pointer = interactiveViewport.ToLogical(mouse);
                for (auto iterator = containerLayouts.rbegin(); iterator != containerLayouts.rend(); ++iterator)
                {
                    const auto& bounds = iterator->bounds;
                    const bool inside = iterator->effectiveVisible &&
                                        pointer.x >= bounds.center.x - bounds.size.x * 0.5f &&
                                        pointer.x <= bounds.center.x + bounds.size.x * 0.5f &&
                                        pointer.y >= bounds.center.y - bounds.size.y * 0.5f &&
                                        pointer.y <= bounds.center.y + bounds.size.y * 0.5f;
                    if (!inside) continue;
                    SelectContainer(documentState_.selection.pageIndex, iterator->id);
                    if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) OpenFocusedLevel1Studio();
                    return;
                }
            }
        }
    }
    const bool singleEditableSelection =
        (documentState_.selection.kind == SelectionKind::PageReticle && SelectedPageReticleCount() == 1) ||
        documentState_.selection.kind == SelectionKind::PageTitle ||
        documentState_.selection.kind == SelectionKind::PageStrobe;
    if (!additiveSelection && page != nullptr && singleEditableSelection)
    {
        const mfd::ReticleGroup* selectedPreviewReticle = nullptr;
        const mfd::Transform2D* selectedTransform = nullptr;
        if (documentState_.selection.kind == SelectionKind::PageTitle)
        {
            selectedPreviewReticle = &BuildPageTitlePreviewReticle(*page);
            if (const mfd::PageTitleDisplayDefinition* titleDisplay = SelectedPageTitleDisplay(); titleDisplay != nullptr)
            {
                selectedTransform = &titleDisplay->transform;
            }
        }
        else if (documentState_.selection.kind == SelectionKind::PageStrobe)
        {
            if (IsPageStrobeIndexVisibleInEditor(*page, documentState_.selection.pageReticleIndex))
            {
                if (const mfd::ReticleGroup* selectedReticle = SelectedPageStrobeReticle(); selectedReticle != nullptr)
                {
                    selectedPreviewReticle = selectedReticle;
                    selectedTransform = &selectedReticle->transform;
                }
            }
        }
        else if (mfd::ReticleGroup* selectedReticle = SelectedPageReticle(); selectedReticle != nullptr)
        {
            selectedPreviewReticle = selectedReticle;
            selectedTransform = &selectedReticle->transform;
        }

        if (selectedPreviewReticle != nullptr &&
            selectedTransform != nullptr &&
            (documentState_.selection.kind == SelectionKind::PageTitle || IsReticleVisibleInEditor(*page, *selectedPreviewReticle)) &&
            selectedPreviewReticle->visible)
        {
            const ReticleScreenBounds selectedBounds = ComputeReticleScreenBounds(*selectedPreviewReticle, viewport);
            if (selectedBounds.valid)
            {
                const std::array<ImVec2, 4> selectedCorners {
                    selectedBounds.min,
                    ImVec2(selectedBounds.max.x, selectedBounds.min.y),
                    selectedBounds.max,
                    ImVec2(selectedBounds.min.x, selectedBounds.max.y)};
                const ImVec2 selectedRotateHandle(
                    (selectedBounds.min.x + selectedBounds.max.x) * 0.5f,
                    selectedBounds.min.y - 26.0f);

                if (layoutState_.pagePreviewViewOptions.showGizmos)
                {
                    if (Distance(mouse, selectedRotateHandle) <= 16.0f)
                    {
                        BeginReticleInteraction(InteractionMode::RotateReticle,
                                                viewport,
                                                mouse,
                                                *selectedTransform,
                                                *selectedPreviewReticle);
                        return;
                    }

                    for (const ImVec2 corner : selectedCorners)
                    {
                        if (Distance(mouse, corner) <= 16.0f)
                        {
                            BeginReticleInteraction(InteractionMode::ScaleReticle,
                                                    viewport,
                                                    mouse,
                                                    *selectedTransform,
                                                    *selectedPreviewReticle);
                            return;
                        }
                    }
                }
            }
        }
    }

    if (!additiveSelection &&
        SelectedPageReticleCount() > 1 &&
        clickedReticleIndex.has_value() &&
        HasSelectedPageReticle(documentState_.selection.pageIndex, *clickedReticleIndex))
    {
        // Preserve the current multi-selection when dragging one of its members.
        const std::vector<int> selectedIndices = SelectedPageReticleIndices();
        interactionState_.reticleIndex = documentState_.selection.pageReticleIndex;
        interactionState_.reticleIndices = selectedIndices;
        interactionState_.startReticleTransforms.clear();
        interactionState_.startReticleTransforms.reserve(selectedIndices.size());
        for (const int reticleIndex : selectedIndices)
        {
            interactionState_.startReticleTransforms.push_back(
                page->staticReticles[static_cast<std::size_t>(reticleIndex)].transform);
        }
        interactionState_.startMouseLogical = viewport.ToLogical(mouse);
        interactionState_.transformUndoRecorded = false;
        interactionState_.mode = InteractionMode::MoveReticle;
        return;
    }

    UpdateReticleSelectionFromClick(viewport, additiveSelection);
    if (additiveSelection ||
        ((documentState_.selection.kind != SelectionKind::PageReticle || SelectedPageReticleCount() != 1) &&
         documentState_.selection.kind != SelectionKind::PageTitle &&
         documentState_.selection.kind != SelectionKind::PageStrobe))
    {
        return;
    }

    const mfd::ReticleGroup* selectedPreviewReticle = nullptr;
    const mfd::Transform2D* selectedTransform = nullptr;
    if (documentState_.selection.kind == SelectionKind::PageTitle)
    {
        selectedPreviewReticle = &BuildPageTitlePreviewReticle(*page);
        if (const mfd::PageTitleDisplayDefinition* titleDisplay = SelectedPageTitleDisplay(); titleDisplay != nullptr)
        {
            selectedTransform = &titleDisplay->transform;
        }
    }
    else if (documentState_.selection.kind == SelectionKind::PageStrobe)
    {
        if (IsPageStrobeIndexVisibleInEditor(*page, documentState_.selection.pageReticleIndex))
        {
            if (const mfd::ReticleGroup* reticle = SelectedPageStrobeReticle(); reticle != nullptr)
            {
                selectedPreviewReticle = reticle;
                selectedTransform = &reticle->transform;
            }
        }
    }
    else if (mfd::ReticleGroup* reticle = SelectedPageReticle(); reticle != nullptr)
    {
        selectedPreviewReticle = reticle;
        selectedTransform = &reticle->transform;
    }

    if (selectedPreviewReticle == nullptr || selectedTransform == nullptr || !selectedPreviewReticle->visible)
    {
        return;
    }

    const ReticleScreenBounds bounds = ComputeReticleScreenBounds(*selectedPreviewReticle, viewport);
    if (!bounds.valid)
    {
        return;
    }

    const std::array<ImVec2, 4> corners {
        bounds.min,
        ImVec2(bounds.max.x, bounds.min.y),
        bounds.max,
        ImVec2(bounds.min.x, bounds.max.y)};
    const ImVec2 rotateHandle((bounds.min.x + bounds.max.x) * 0.5f, bounds.min.y - 26.0f);

    if (layoutState_.pagePreviewViewOptions.showGizmos && Distance(mouse, rotateHandle) <= 16.0f)
    {
        BeginReticleInteraction(InteractionMode::RotateReticle, viewport, mouse,
                                *selectedTransform, *selectedPreviewReticle);
    }
    else if (mouse.x >= bounds.min.x - 8.0f && mouse.x <= bounds.max.x + 8.0f &&
             mouse.y >= bounds.min.y - 8.0f && mouse.y <= bounds.max.y + 8.0f)
    {
        if (layoutState_.pagePreviewViewOptions.showGizmos)
        {
            for (const ImVec2 corner : corners)
            {
                if (Distance(mouse, corner) <= 16.0f)
                {
                    BeginReticleInteraction(InteractionMode::ScaleReticle, viewport, mouse,
                                            *selectedTransform, *selectedPreviewReticle);
                    return;
                }
            }
        }

        BeginReticleInteraction(InteractionMode::MoveReticle, viewport, mouse,
                                *selectedTransform, *selectedPreviewReticle);
    }
    else
    {
        interactionState_.mode = InteractionMode::None;
        interactionState_.reticleIndex = -1;
        interactionState_.reticleIndices.clear();
        interactionState_.startReticleTransforms.clear();
    }
}

bool EditorApplication::ApplyPageReticleClipping(const int reticleIndex,
                                                 const mfd::ReticleClipMode mode,
                                                 std::string primitiveId)
{
    mfd::PageDefinition* page = ActivePage();
    if (page == nullptr ||
        reticleIndex < 0 ||
        reticleIndex >= static_cast<int>(page->staticReticles.size()))
    {
        return false;
    }

    mfd::ReticleGroup& reticle = page->staticReticles[static_cast<std::size_t>(reticleIndex)];
    if (primitiveId.empty())
    {
        primitiveId = reticle.clipping.primitiveId;
    }

    if (reticle.clipping.mode == mode && reticle.clipping.primitiveId == primitiveId)
    {
        return false;
    }

    PushUndoSnapshot();
    reticle.clipping.mode = mode;
    reticle.clipping.primitiveId = std::move(primitiveId);
    layoutState_.pagePreviewContextReticleIndices = {reticleIndex};
    layoutState_.pagePreviewContextTargets.clear();
    for (int primitiveIndex = 0; primitiveIndex < static_cast<int>(reticle.primitives.size()); ++primitiveIndex)
    {
        if (reticle.primitives[static_cast<std::size_t>(primitiveIndex)].id == reticle.clipping.primitiveId)
        {
            layoutState_.pagePreviewContextTargets.push_back(PageClipTarget {reticleIndex, primitiveIndex});
            break;
        }
    }
    SelectPageReticle(documentState_.selection.pageIndex, reticleIndex);

    if (mode == mfd::ReticleClipMode::None)
    {
        RebuildStatus("Clipping disabled for page reticle '" + reticle.id + "'.", false);
    }
    else
    {
        RebuildStatus(std::string(ReticleClipModeLabel(mode)) + " enabled on primitive '" + reticle.clipping.primitiveId +
                          "' for page reticle '" + reticle.id + "'.",
                      false);
    }

    return true;
}

bool EditorApplication::ApplyPageReticleClipEraseLayerOnly(const int reticleIndex, const bool eraseLayerOnly)
{
    mfd::PageDefinition* page = ActivePage();
    if (page == nullptr ||
        reticleIndex < 0 ||
        reticleIndex >= static_cast<int>(page->staticReticles.size()))
    {
        return false;
    }

    mfd::ReticleGroup& reticle = page->staticReticles[static_cast<std::size_t>(reticleIndex)];
    if (reticle.clipping.eraseLayerOnly == eraseLayerOnly)
    {
        return false;
    }

    PushUndoSnapshot();
    reticle.clipping.eraseLayerOnly = eraseLayerOnly;
    RebuildStatus(std::string(eraseLayerOnly ? "Layer-local clipping enabled" : "Layer-local clipping disabled") +
                      " for page reticle '" + reticle.id + "'.",
                  false);
    return true;
}

void EditorApplication::DrawReticleClipMenuItems(mfd::PageDefinition& page,
                                                 const int reticleIndex,
                                                 const int primitiveIndex)
{
    if (reticleIndex < 0 || reticleIndex >= static_cast<int>(page.staticReticles.size()))
    {
        ImGui::TextDisabled("Invalid reticle target.");
        return;
    }

    mfd::ReticleGroup& reticle = page.staticReticles[static_cast<std::size_t>(reticleIndex)];
    if (primitiveIndex < 0 || primitiveIndex >= static_cast<int>(reticle.primitives.size()))
    {
        ImGui::TextDisabled("Invalid primitive target.");
        return;
    }

    mfd::Primitive& primitive = reticle.primitives[static_cast<std::size_t>(primitiveIndex)];
    if (primitive.id.empty() || !mfd::SupportsReticleClipPrimitive(primitive))
    {
        DisabledTextWrapped("The selected primitive does not support clipping.");
        DisabledTextWrapped("Supported mask shapes: triangle, square, rectangle, circle, ellipse.");
        return;
    }

    ImGui::TextDisabled("%s", (primitive.id + " (" + PrimitiveTypeLabel(primitive.type) + ")").c_str());
    ImGui::Separator();

    if (ImGui::MenuItem("Clip inside",
                        nullptr,
                        reticle.clipping.mode == mfd::ReticleClipMode::Inner &&
                            reticle.clipping.primitiveId == primitive.id))
    {
        ApplyPageReticleClipping(reticleIndex, mfd::ReticleClipMode::Inner, primitive.id);
    }
    ShowItemTooltip("Erase the inside of this convex primitive toward the page background color.");

    if (ImGui::MenuItem("Clip outside",
                        nullptr,
                        reticle.clipping.mode == mfd::ReticleClipMode::Outer &&
                            reticle.clipping.primitiveId == primitive.id))
    {
        const bool tutorialClipMatched = tutorial_->MatchesTarget("context_clip_outer");
        if (ApplyPageReticleClipping(reticleIndex, mfd::ReticleClipMode::Outer, primitive.id) &&
            tutorialClipMatched &&
            (tutorial_->TrackedReticleId().empty() || reticle.id == tutorial_->TrackedReticleId()))
        {
            tutorial_->CompleteStep();
        }
    }
    ShowItemTooltip("Erase everything outside this convex primitive toward the page background color.");
    tutorial_->DrawHalo(
        "context_clip_outer",
        "Click Clip outside",
        "Keep only the inside of the tutorial circle so you can discover page-level masking.");

    if (ImGui::MenuItem("Disable clipping",
                        nullptr,
                        reticle.clipping.mode == mfd::ReticleClipMode::None))
    {
        ApplyPageReticleClipping(reticleIndex, mfd::ReticleClipMode::None, reticle.clipping.primitiveId);
    }
    ShowItemTooltip("Disable clipping for this page reticle.");
}

std::vector<EditorApplication::PageClipTarget> EditorApplication::CollectClipTargetsForReticle(
    const int reticleIndex) const
{
    std::vector<PageClipTarget> targets;
    for (const PageClipTarget& target : layoutState_.pagePreviewContextTargets)
    {
        if (target.reticleIndex == reticleIndex)
        {
            targets.push_back(target);
        }
    }
    return targets;
}

void EditorApplication::DrawReticleContextContent(mfd::PageDefinition& page, const int reticleIndex)
{
    if (reticleIndex < 0 || reticleIndex >= static_cast<int>(page.staticReticles.size()))
    {
        ImGui::TextDisabled("Invalid reticle target.");
        return;
    }

    mfd::ReticleGroup& reticle = page.staticReticles[static_cast<std::size_t>(reticleIndex)];
    const bool selected = HasSelectedPageReticle(documentState_.selection.pageIndex, reticleIndex);
    if (ImGui::MenuItem("Select only", nullptr, selected))
    {
        SelectPageReticle(documentState_.selection.pageIndex, reticleIndex);
    }
    ShowItemTooltip("Focus only this reticle in the inspector and preview.");

    const char* toggleLabel = selected ? "Remove from selection" : "Add to selection";
    if (ImGui::MenuItem(toggleLabel, "Ctrl+click"))
    {
        TogglePageReticleSelection(documentState_.selection.pageIndex, reticleIndex);
    }
    ShowItemTooltip("Add or remove this reticle from the current multi-selection.");

    const std::vector<PageClipTarget> reticleTargets = CollectClipTargetsForReticle(reticleIndex);
    ImGui::Separator();
    if (reticleTargets.empty())
    {
        DisabledTextWrapped("No convex primitive under the mouse for clipping.");
        DisabledTextWrapped("Supported mask shapes: triangle, square, rectangle, circle, ellipse.");
        return;
    }

    if (reticleTargets.size() == 1U)
    {
        DrawReticleClipMenuItems(page, reticleIndex, reticleTargets.front().primitiveIndex);
        return;
    }

    DisabledTextWrapped("Clip through one of the hovered primitives:");
    for (const PageClipTarget& target : reticleTargets)
    {
        const mfd::Primitive& primitive =
            reticle.primitives[static_cast<std::size_t>(target.primitiveIndex)];
        const std::string primitiveLabel =
            (primitive.id.empty() ? std::string {"primitive"} : primitive.id) +
            " (" + PrimitiveTypeLabel(primitive.type) + ")##context_primitive_" +
            std::to_string(reticleIndex) + "_" + std::to_string(target.primitiveIndex);
        if (ImGui::BeginMenu(primitiveLabel.c_str()))
        {
            DrawReticleClipMenuItems(page, reticleIndex, target.primitiveIndex);
            ImGui::EndMenu();
        }
    }
}

void EditorApplication::DrawPageReticleContextMenu()
{
    if (!ImGui::BeginPopup("PageReticleContextMenu"))
    {
        return;
    }

    mfd::PageDefinition* page = ActivePage();
    if (page == nullptr || layoutState_.pagePreviewContextReticleIndices.empty())
    {
        ImGui::TextDisabled("No page reticle is under the mouse.");
        ImGui::EndPopup();
        return;
    }

    const std::vector<int> selectedIndices = SelectedPageReticleIndices();
    const bool hasSelectedGroup = !selectedIndices.empty();
    const bool canPasteSelection = !clipboardState_.pageReticleClipboard.empty();
    if (hasSelectedGroup || canPasteSelection)
    {
        if (hasSelectedGroup)
        {
            ImGui::TextDisabled("%d selected reticle%s",
                                static_cast<int>(selectedIndices.size()),
                                selectedIndices.size() == 1U ? "" : "s");
        }
        else
        {
            ImGui::TextDisabled("Reticle clipboard");
        }

        if (ImGui::MenuItem("Copy selection", "Ctrl+C", false, hasSelectedGroup))
        {
            CopySelectedPageReticles();
        }
        ShowItemTooltip("Copy the currently selected page reticle group.");

        if (ImGui::MenuItem("Cut selection", "Ctrl+X", false, hasSelectedGroup))
        {
            CutSelectedPageReticles();
            ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
            return;
        }
        ShowItemTooltip("Copy the current selection to the clipboard, then remove it from the page.");

        if (ImGui::MenuItem("Paste copies", "Ctrl+V", false, canPasteSelection))
        {
            PasteCopiedPageReticles();
            ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
            return;
        }
        ShowItemTooltip("Paste the current reticle clipboard onto the active page.");

        if (ImGui::MenuItem("Extract as reticle...", nullptr, false, hasSelectedGroup))
        {
            OpenReticleExtractionPopup();
        }
        ShowItemTooltip("Replace the current page-reticle selection with one reusable library template while preserving the visual result.");

        if (ImGui::MenuItem("Delete selection", "Del", false, hasSelectedGroup))
        {
            DeleteSelection();
            ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
            return;
        }
        ShowItemTooltip("Delete the selected page reticle group.");
        ImGui::Separator();
    }

    if (layoutState_.pagePreviewContextReticleIndices.size() == 1U)
    {
        const int reticleIndex = layoutState_.pagePreviewContextReticleIndices.front();
        if (reticleIndex >= 0 && reticleIndex < static_cast<int>(page->staticReticles.size()))
        {
            const mfd::ReticleGroup& reticle = page->staticReticles[static_cast<std::size_t>(reticleIndex)];
            ImGui::TextUnformatted(reticle.id.c_str());
            ImGui::Separator();
            DrawReticleContextContent(*page, reticleIndex);
        }
    }
    else
    {
        ImGui::TextDisabled("Reticles under the mouse");
        for (const int reticleIndex : layoutState_.pagePreviewContextReticleIndices)
        {
            if (reticleIndex < 0 || reticleIndex >= static_cast<int>(page->staticReticles.size()))
            {
                continue;
            }

            const mfd::ReticleGroup& reticle = page->staticReticles[static_cast<std::size_t>(reticleIndex)];
            std::string label =
                (reticle.id.empty() ? std::string {"reticle"} : reticle.id) +
                "##context_reticle_" + std::to_string(reticleIndex);
            if (ImGui::BeginMenu(label.c_str()))
            {
                DrawReticleContextContent(*page, reticleIndex);
                ImGui::EndMenu();
            }
        }
    }

    ImGui::Separator();
    DisabledTextWrapped("Right-click lists every hovered reticle, then lets you target clipping per hovered primitive.");

    ImGui::EndPopup();
}

void EditorApplication::CancelLibraryPreviewInteraction() noexcept
{
    interactionState_.mode = InteractionMode::None;
    interactionState_.primitiveIndex = -1;
    interactionState_.handleKind = PrimitiveHandleKind::None;
    interactionState_.handleIndex = -1;
}

bool EditorApplication::HitLibraryHandle(const ViewportState& viewport, const ImVec2 mouse, const ImVec2 handle)
{
    if (Distance(handle, mouse) > 12.0f) return false;
    interactionState_.handleGrabOffset = viewport.ToLogical(handle) - viewport.ToLogical(mouse);
    return true;
}

void EditorApplication::HandleLibraryPreviewInteraction(const ViewportState& viewport)
{
    mfd::ReticleGroup* reticle = SelectedLibraryReticle();
    if (reticle == nullptr)
    {
        return;
    }

    if (ImGui::IsPopupOpen((const char*)nullptr, ImGuiPopupFlags_AnyPopupId))
    {
        layoutState_.suppressNextLibraryPreviewContextMenu = false;
        CancelLibraryPreviewInteraction();
        return;
    }

    const bool leftMouseDown = IsMouseButtonDown(MOUSE_BUTTON_LEFT);
    const bool rightMouseDown = IsMouseButtonDown(MOUSE_BUTTON_RIGHT);
    const ImVec2 mouse = ImGui::GetMousePos();
    const ImVec2 viewportMax(viewport.origin.x + viewport.size.x, viewport.origin.y + viewport.size.y);
    const std::optional<mfd::Vec2> mouseLogical =
        IsPointInsideRect(mouse, viewport.origin, viewportMax) ? std::optional<mfd::Vec2> {viewport.ToLogical(mouse)}
                                                               : std::nullopt;
    const ViewportToolbarLayout toolbarLayout =
        ComputeViewportToolbarLayout(viewport.origin, mfd::SanitizeZoom(layoutState_.libraryPreviewView.zoom), mouseLogical);
    const bool mouseInsideViewport = IsPointInsideRect(mouse, viewport.origin, viewportMax);
    const bool mouseInsideToolbar = IsPointInsideRect(mouse, toolbarLayout.toolbarMin, toolbarLayout.toolbarMax);
    if (interactionState_.mode == InteractionMode::PanPage)
    {
        if (!rightMouseDown)
        {
            if (!mouseInsideViewport || mouseInsideToolbar)
            {
                layoutState_.suppressNextLibraryPreviewContextMenu = false;
            }
            CancelLibraryPreviewInteraction();
        }
        else
        {
            ApplyMouseTransform(viewport);
        }
        return;
    }

    const bool hasActivePrimitiveInteraction =
        interactionState_.mode == InteractionMode::MovePrimitive || interactionState_.mode == InteractionMode::EditPrimitiveHandle;

    if (hasActivePrimitiveInteraction)
    {
        if (interactionState_.primitiveIndex < 0 || interactionState_.primitiveIndex >= static_cast<int>(reticle->primitives.size()))
        {
            CancelLibraryPreviewInteraction();
            return;
        }

        if (!interactionState_.transformUndoRecorded)
        {
            if (!leftMouseDown || !ImGui::IsMouseDragging(ImGuiMouseButton_Left))
            {
                if (!leftMouseDown) CancelLibraryPreviewInteraction();
                return;
            }
            PushUndoSnapshot();
            interactionState_.transformUndoRecorded = true;
        }

        mfd::Primitive& primitive = reticle->primitives[static_cast<std::size_t>(interactionState_.primitiveIndex)];
        const bool snapToGrid = layoutState_.pagePreviewViewOptions.snapToGrid;
        const float gridStep = SharedGridStepLogical(layoutState_.pagePreviewViewOptions);
        const mfd::Vec2 previewMouseLogical = viewport.ToLogical(ImGui::GetMousePos());

        if (interactionState_.mode == InteractionMode::MovePrimitive)
        {
            primitive.transform.position = editor::app::ResolvePrimitiveMovePosition(
                reticle->transform,
                interactionState_.startPrimitive,
                interactionState_.startMouseLogical,
                previewMouseLogical,
                snapToGrid,
                gridStep);
        }
        else if (interactionState_.mode == InteractionMode::EditPrimitiveHandle)
        {
            const mfd::Vec2 mousePrimitiveLocal = editor::app::ResolvePrimitiveHandleLocalPoint(
                *reticle,
                interactionState_.startPrimitive,
                previewMouseLogical + interactionState_.handleGrabOffset,
                snapToGrid,
                gridStep);

            if (auto* line = std::get_if<mfd::LineGeometry>(&primitive.geometry))
            {
                if (interactionState_.handleIndex == 0)
                {
                    line->start = mousePrimitiveLocal;
                }
                else if (interactionState_.handleIndex == 1)
                {
                    line->end = mousePrimitiveLocal;
                }
            }
            else if (auto* circle = std::get_if<mfd::CircleGeometry>(&primitive.geometry))
            {
                circle->radius = std::max(0.001f, std::sqrt(mousePrimitiveLocal.x * mousePrimitiveLocal.x +
                                                            mousePrimitiveLocal.y * mousePrimitiveLocal.y));
            }
            else if (auto* ring = std::get_if<mfd::RingGeometry>(&primitive.geometry))
            {
                const float radius = std::max(
                    0.001f,
                    std::sqrt(mousePrimitiveLocal.x * mousePrimitiveLocal.x + mousePrimitiveLocal.y * mousePrimitiveLocal.y));
                if (interactionState_.handleIndex == 0)
                {
                    ring->innerRadius = std::min(radius, std::max(0.001f, ring->outerRadius - 0.001f));
                }
                else if (interactionState_.handleIndex == 1)
                {
                    ring->outerRadius = std::max(radius, ring->innerRadius + 0.001f);
                }
            }
            else if (auto* rectangle = std::get_if<mfd::RectangleGeometry>(&primitive.geometry))
            {
                rectangle->width = std::max(0.001f, std::abs(mousePrimitiveLocal.x) * 2.0f);
                rectangle->height = std::max(0.001f, std::abs(mousePrimitiveLocal.y) * 2.0f);
            }
            else if (auto* ellipse = std::get_if<mfd::EllipseGeometry>(&primitive.geometry))
            {
                if (interactionState_.handleIndex == 0)
                {
                    ellipse->width = std::max(0.001f, std::abs(mousePrimitiveLocal.x) * 2.0f);
                }
                else
                {
                    ellipse->height = std::max(0.001f, std::abs(mousePrimitiveLocal.y) * 2.0f);
                }
            }
            else if (auto* square = std::get_if<mfd::SquareGeometry>(&primitive.geometry))
            {
                // Keep the square uniform: the dragged corner drives a single side
                // length applied to both width and height.
                const float side = std::max(0.001f,
                                            std::max(std::abs(mousePrimitiveLocal.x), std::abs(mousePrimitiveLocal.y)) * 2.0f);
                square->width = side;
                square->height = side;
            }
            else if (auto* diamond = std::get_if<mfd::DiamondGeometry>(&primitive.geometry))
            {
                if ((interactionState_.handleIndex % 2) == 0)
                {
                    diamond->height = std::max(0.001f, std::abs(mousePrimitiveLocal.y) * 2.0f);
                }
                else
                {
                    diamond->width = std::max(0.001f, std::abs(mousePrimitiveLocal.x) * 2.0f);
                }
            }
            else if (auto* triangle = std::get_if<mfd::TriangleGeometry>(&primitive.geometry))
            {
                if (interactionState_.handleIndex >= 0 && interactionState_.handleIndex < 3)
                {
                    triangle->points[static_cast<std::size_t>(interactionState_.handleIndex)] = mousePrimitiveLocal;
                }
            }
            else if (auto* polyline = std::get_if<mfd::PolylineGeometry>(&primitive.geometry))
            {
                if (interactionState_.handleIndex >= 0 &&
                    interactionState_.handleIndex < static_cast<int>(polyline->points.size()))
                {
                    polyline->points[static_cast<std::size_t>(interactionState_.handleIndex)] = mousePrimitiveLocal;
                }
            }
            else if (auto* bezier = std::get_if<mfd::BezierGeometry>(&primitive.geometry))
            {
                if (interactionState_.handleIndex >= 0 &&
                    interactionState_.handleIndex < static_cast<int>(bezier->controlPoints.size()))
                {
                    bezier->controlPoints[static_cast<std::size_t>(interactionState_.handleIndex)] = mousePrimitiveLocal;
                }
            }
            else if (auto* arc = std::get_if<mfd::ArcGeometry>(&primitive.geometry))
            {
                if (interactionState_.handleIndex == 2)
                {
                    arc->radius = std::max(
                        0.001f,
                        std::sqrt(mousePrimitiveLocal.x * mousePrimitiveLocal.x + mousePrimitiveLocal.y * mousePrimitiveLocal.y));
                }
                else
                {
                    const float angleDegrees = std::atan2(mousePrimitiveLocal.y, mousePrimitiveLocal.x) * 180.0f / PI;
                    if (interactionState_.handleIndex == 0)
                    {
                        arc->startAngleDegrees = angleDegrees;
                    }
                    else if (interactionState_.handleIndex == 1)
                    {
                        arc->endAngleDegrees = angleDegrees;
                    }
                }
            }
        }

        if (!leftMouseDown)
        {
            CancelLibraryPreviewInteraction();
        }
        return;
    }

    if (!mouseInsideViewport || mouseInsideToolbar)
    {
        return;
    }

    const float wheelDelta = ImGui::GetIO().MouseWheel;
    if (interactionState_.mode == InteractionMode::None && std::abs(wheelDelta) > 0.0001f)
    {
        constexpr float kMinStudioZoom = 0.1f;
        constexpr float kMaxStudioZoom = 20.0f;
        constexpr float kWheelZoomStep = 1.12f;

        const float currentZoom =
            std::clamp(mfd::SanitizeZoom(layoutState_.libraryPreviewView.zoom), kMinStudioZoom, kMaxStudioZoom);
        const float nextZoom =
            std::clamp(currentZoom * std::pow(kWheelZoomStep, wheelDelta), kMinStudioZoom, kMaxStudioZoom);
        if (std::abs(nextZoom - currentZoom) > 0.0001f)
        {
            const mfd::Vec2 mouseLogicalBeforeZoom = viewport.ToLogical(mouse);
            const mfd::Vec2 viewedOffset = mouseLogicalBeforeZoom - layoutState_.libraryPreviewView.center;
            const float zoomRatio = currentZoom / nextZoom;

            layoutState_.libraryPreviewView.zoom = nextZoom;
            layoutState_.libraryPreviewView.center = {
                mouseLogicalBeforeZoom.x - viewedOffset.x * zoomRatio,
                mouseLogicalBeforeZoom.y - viewedOffset.y * zoomRatio};
        }
    }

    if (interactionState_.mode == InteractionMode::None && rightMouseDown && ImGui::IsMouseDragging(ImGuiMouseButton_Right))
    {
        interactionState_.mode = InteractionMode::PanPage;
        layoutState_.suppressNextLibraryPreviewContextMenu = true;
        interactionState_.primitiveIndex = -1;
        interactionState_.handleKind = PrimitiveHandleKind::None;
        interactionState_.handleIndex = -1;
        ApplyMouseTransform(viewport);
        return;
    }

    if (!IsMouseButtonPressed(MOUSE_BUTTON_LEFT))
    {
        return;
    }

    std::optional<int> bestPrimitiveIndex = FindNearestLibraryPrimitive(viewport, mouse);
    if (!bestPrimitiveIndex.has_value())
    {
        SelectLibraryReticle(reticle->id, false);
        return;
    }

    SelectLibraryPrimitive(reticle->id, *bestPrimitiveIndex);
    mfd::Primitive& primitive = reticle->primitives[static_cast<std::size_t>(*bestPrimitiveIndex)];

    interactionState_.primitiveIndex = *bestPrimitiveIndex;
    interactionState_.startPrimitive = primitive;
    interactionState_.startMouseLogical = viewport.ToLogical(mouse);
    interactionState_.startMouseReticleLocal = InverseTransformPoint(interactionState_.startMouseLogical, reticle->transform);
    interactionState_.startMousePrimitiveLocal =
        InversePrimitiveWorldPoint(*reticle, primitive, interactionState_.startMouseLogical);
    interactionState_.handleKind = PrimitiveHandleKind::None;
    interactionState_.handleIndex = -1;

    interactionState_.transformUndoRecorded = false;

    if (const auto* line = std::get_if<mfd::LineGeometry>(&primitive.geometry))
    {
        const std::array<mfd::Vec2, 2> points {line->start, line->end};
        for (int index = 0; index < 2; ++index)
        {
            if (HitLibraryHandle(viewport, mouse, PrimitiveHandleScreenPoint(viewport, *reticle, primitive, points[static_cast<std::size_t>(index)])))
            {

                interactionState_.mode = InteractionMode::EditPrimitiveHandle;
                interactionState_.handleKind = PrimitiveHandleKind::Point;
                interactionState_.handleIndex = index;
                return;
            }
        }
    }
    else if (const auto* circle = std::get_if<mfd::CircleGeometry>(&primitive.geometry))
    {
        if (HitLibraryHandle(viewport, mouse, PrimitiveHandleScreenPoint(viewport, *reticle, primitive, {circle->radius, 0.0f})))
        {

            interactionState_.mode = InteractionMode::EditPrimitiveHandle;
            interactionState_.handleKind = PrimitiveHandleKind::Radius;
            interactionState_.handleIndex = 0;
            return;
        }
    }
    else if (const auto* ring = std::get_if<mfd::RingGeometry>(&primitive.geometry))
    {
        const std::array<mfd::Vec2, 2> handles {{
            {ring->innerRadius, 0.0f},
            {ring->outerRadius, 0.0f},
        }};
        for (int index = 0; index < 2; ++index)
        {
            if (HitLibraryHandle(viewport, mouse, PrimitiveHandleScreenPoint(viewport, *reticle, primitive, handles[static_cast<std::size_t>(index)])))
            {

                interactionState_.mode = InteractionMode::EditPrimitiveHandle;
                interactionState_.handleKind = PrimitiveHandleKind::Radius;
                interactionState_.handleIndex = index;
                return;
            }
        }
    }
    else if (const auto* rectangle = std::get_if<mfd::RectangleGeometry>(&primitive.geometry))
    {
        const std::array<mfd::Vec2, 4> corners {{
            {-rectangle->width * 0.5f, -rectangle->height * 0.5f},
            {rectangle->width * 0.5f, -rectangle->height * 0.5f},
            {rectangle->width * 0.5f, rectangle->height * 0.5f},
            {-rectangle->width * 0.5f, rectangle->height * 0.5f},
        }};
        for (int index = 0; index < 4; ++index)
        {
            if (HitLibraryHandle(viewport, mouse, PrimitiveHandleScreenPoint(viewport, *reticle, primitive, corners[static_cast<std::size_t>(index)])))
            {

                interactionState_.mode = InteractionMode::EditPrimitiveHandle;
                interactionState_.handleKind = PrimitiveHandleKind::RectangleCorner;
                interactionState_.handleIndex = index;
                return;
            }
        }
    }
    else if (const auto* ellipse = std::get_if<mfd::EllipseGeometry>(&primitive.geometry))
    {
        const std::array<mfd::Vec2, 2> handles {{
            {ellipse->width * 0.5f, 0.0f},
            {0.0f, ellipse->height * 0.5f},
        }};
        for (int index = 0; index < 2; ++index)
        {
            if (HitLibraryHandle(viewport, mouse, PrimitiveHandleScreenPoint(viewport, *reticle, primitive, handles[static_cast<std::size_t>(index)])))
            {

                interactionState_.mode = InteractionMode::EditPrimitiveHandle;
                interactionState_.handleKind = PrimitiveHandleKind::Radius;
                interactionState_.handleIndex = index;
                return;
            }
        }
    }
    else if (const auto* square = std::get_if<mfd::SquareGeometry>(&primitive.geometry))
    {
        const std::array<mfd::Vec2, 4> corners {{
            {-square->width * 0.5f, -square->height * 0.5f},
            {square->width * 0.5f, -square->height * 0.5f},
            {square->width * 0.5f, square->height * 0.5f},
            {-square->width * 0.5f, square->height * 0.5f},
        }};
        for (int index = 0; index < 4; ++index)
        {
            if (HitLibraryHandle(viewport, mouse, PrimitiveHandleScreenPoint(viewport, *reticle, primitive, corners[static_cast<std::size_t>(index)])))
            {

                interactionState_.mode = InteractionMode::EditPrimitiveHandle;
                interactionState_.handleKind = PrimitiveHandleKind::RectangleCorner;
                interactionState_.handleIndex = index;
                return;
            }
        }
    }
    else if (const auto* diamond = std::get_if<mfd::DiamondGeometry>(&primitive.geometry))
    {
        const std::array<mfd::Vec2, 4> handles {{
            {0.0f, diamond->height * 0.5f},
            {diamond->width * 0.5f, 0.0f},
            {0.0f, -diamond->height * 0.5f},
            {-diamond->width * 0.5f, 0.0f},
        }};
        for (int index = 0; index < 4; ++index)
        {
            if (HitLibraryHandle(viewport, mouse, PrimitiveHandleScreenPoint(viewport, *reticle, primitive, handles[static_cast<std::size_t>(index)])))
            {

                interactionState_.mode = InteractionMode::EditPrimitiveHandle;
                interactionState_.handleKind = PrimitiveHandleKind::DiamondAxis;
                interactionState_.handleIndex = index;
                return;
            }
        }
    }
    else if (const auto* triangle = std::get_if<mfd::TriangleGeometry>(&primitive.geometry))
    {
        for (int index = 0; index < 3; ++index)
        {
            if (HitLibraryHandle(viewport, mouse, PrimitiveHandleScreenPoint(viewport, *reticle, primitive, triangle->points[static_cast<std::size_t>(index)])))
            {

                interactionState_.mode = InteractionMode::EditPrimitiveHandle;
                interactionState_.handleKind = PrimitiveHandleKind::Point;
                interactionState_.handleIndex = index;
                return;
            }
        }
    }
    else if (const auto* polyline = std::get_if<mfd::PolylineGeometry>(&primitive.geometry))
    {
        for (int index = 0; index < static_cast<int>(polyline->points.size()); ++index)
        {
            if (HitLibraryHandle(viewport, mouse, PrimitiveHandleScreenPoint(viewport, *reticle, primitive, polyline->points[static_cast<std::size_t>(index)])))
            {

                interactionState_.mode = InteractionMode::EditPrimitiveHandle;
                interactionState_.handleKind = PrimitiveHandleKind::Point;
                interactionState_.handleIndex = index;
                return;
            }
        }
    }
    else if (const auto* bezier = std::get_if<mfd::BezierGeometry>(&primitive.geometry))
    {
        for (int index = 0; index < static_cast<int>(bezier->controlPoints.size()); ++index)
        {
            if (HitLibraryHandle(viewport, mouse, PrimitiveHandleScreenPoint(viewport, *reticle, primitive, bezier->controlPoints[static_cast<std::size_t>(index)])))
            {

                interactionState_.mode = InteractionMode::EditPrimitiveHandle;
                interactionState_.handleKind = PrimitiveHandleKind::Point;
                interactionState_.handleIndex = index;
                return;
            }
        }
    }
    else if (const auto* arc = std::get_if<mfd::ArcGeometry>(&primitive.geometry))
    {
        const std::vector<mfd::Vec2> arcPoints =
            ApproximateArcPoints(arc->radius, arc->startAngleDegrees, arc->endAngleDegrees, arc->segments);
        const float middleAngleDegrees = (arc->startAngleDegrees + arc->endAngleDegrees) * 0.5f;
        const float middleAngleRadians = middleAngleDegrees * PI / 180.0f;
        const mfd::Vec2 radiusHandle {
            std::cos(middleAngleRadians) * std::abs(arc->radius),
            std::sin(middleAngleRadians) * std::abs(arc->radius)};

        if (!arcPoints.empty() && HitLibraryHandle(viewport, mouse, PrimitiveHandleScreenPoint(viewport, *reticle, primitive, arcPoints.front())))
        {

            interactionState_.mode = InteractionMode::EditPrimitiveHandle;
            interactionState_.handleKind = PrimitiveHandleKind::Point;
            interactionState_.handleIndex = 0;
            return;
        }

        if (!arcPoints.empty() && HitLibraryHandle(viewport, mouse, PrimitiveHandleScreenPoint(viewport, *reticle, primitive, arcPoints.back())))
        {

            interactionState_.mode = InteractionMode::EditPrimitiveHandle;
            interactionState_.handleKind = PrimitiveHandleKind::Point;
            interactionState_.handleIndex = 1;
            return;
        }

        if (HitLibraryHandle(viewport, mouse, PrimitiveHandleScreenPoint(viewport, *reticle, primitive, radiusHandle)))
        {

            interactionState_.mode = InteractionMode::EditPrimitiveHandle;
            interactionState_.handleKind = PrimitiveHandleKind::Radius;
            interactionState_.handleIndex = 2;
            return;
        }
    }

    const ReticleScreenBounds bounds = ComputePrimitiveScreenBounds(*reticle, primitive, viewport);
    if (bounds.valid &&
        mouse.x >= bounds.min.x - 8.0f && mouse.x <= bounds.max.x + 8.0f &&
        mouse.y >= bounds.min.y - 8.0f && mouse.y <= bounds.max.y + 8.0f)
    {

        interactionState_.mode = InteractionMode::MovePrimitive;
        return;
    }

    interactionState_.primitiveIndex = -1;
}

void EditorApplication::SelectPage(const int pageIndex, const bool resetPreviewView)
{
    lastContainerInspectorGesture_ = 0U;
    const int previousPageIndex = documentState_.selection.pageIndex;
    documentState_.selection.kind = SelectionKind::Page;
    documentState_.selection.pageIndex = std::clamp(pageIndex, 0, std::max(0, static_cast<int>(documentState_.loaded.document.pages.size()) - 1));
    if (documentState_.selection.pageIndex != previousPageIndex)
    {
        layoutState_.layerFocusState = {};
    }
    if (mfd::PageDefinition* page = ActivePage(); page != nullptr)
    {
        BootstrapEditorLayersForPage(*page);
    }
    SanitizeLayerFocusForActivePage();
    documentState_.selection.pageReticleIndex = -1;
    documentState_.selection.pageReticleIndices.clear();
    interactionState_.mode = InteractionMode::None;
    interactionState_.primitiveIndex = -1;
    interactionState_.reticleIndex = -1;
    interactionState_.reticleIndices.clear();
    interactionState_.startReticleTransforms.clear();
    interactionState_.handleIndex = -1;
    interactionState_.handleKind = PrimitiveHandleKind::None;
    if (resetPreviewView)
    {
        ResetPagePreviewView();
    }
}

void EditorApplication::SelectWindow()
{
    documentState_.selection.kind = SelectionKind::Window;
    documentState_.selection.pageReticleIndex = -1;
    documentState_.selection.pageReticleIndices.clear();
    documentState_.selection.libraryReticleId.clear();
    documentState_.selection.libraryBrowserReticleId.clear();
    documentState_.selection.primitiveIndex = -1;
    interactionState_.mode = InteractionMode::None;
    interactionState_.primitiveIndex = -1;
    interactionState_.reticleIndex = -1;
    interactionState_.reticleIndices.clear();
    interactionState_.startReticleTransforms.clear();
    interactionState_.handleIndex = -1;
    interactionState_.handleKind = PrimitiveHandleKind::None;
}

void EditorApplication::SelectPageReticle(const int pageIndex, const int reticleIndex)
{
    if (pageIndex < 0 || pageIndex >= static_cast<int>(documentState_.loaded.document.pages.size()))
    {
        return;
    }

    mfd::PageDefinition& page = documentState_.loaded.document.pages[static_cast<std::size_t>(pageIndex)];
    if (reticleIndex < 0 || reticleIndex >= static_cast<int>(page.staticReticles.size()) ||
        !IsPageReticleSelectableInCurrentFocus(page, page.staticReticles[static_cast<std::size_t>(reticleIndex)]))
    {
        return;
    }

    if (documentState_.selection.kind != SelectionKind::PageReticle ||
        documentState_.selection.pageIndex != pageIndex || documentState_.selection.pageReticleIndex != reticleIndex)
    {
        documentState_.selection.pageTextOverrideId.clear();
        layoutState_.focusPageTextOverride = false;
    }
    documentState_.selection.kind = SelectionKind::PageReticle;
    documentState_.selection.pageIndex = pageIndex;
    documentState_.selection.pageReticleIndex = reticleIndex;
    documentState_.selection.pageReticleIndices = {reticleIndex};
    interactionState_.mode = InteractionMode::None;
    interactionState_.reticleIndex = -1;
    interactionState_.reticleIndices.clear();
    interactionState_.startReticleTransforms.clear();
    interactionState_.primitiveIndex = -1;
    interactionState_.handleIndex = -1;
    interactionState_.handleKind = PrimitiveHandleKind::None;
}

void EditorApplication::SelectPageTitle(const int pageIndex)
{
    if (pageIndex < 0 || pageIndex >= static_cast<int>(documentState_.loaded.document.pages.size()))
    {
        return;
    }

    documentState_.selection.kind = SelectionKind::PageTitle;
    documentState_.selection.pageIndex = pageIndex;
    documentState_.selection.pageReticleIndex = -1;
    documentState_.selection.pageReticleIndices.clear();
    interactionState_.mode = InteractionMode::None;
    interactionState_.reticleIndex = -1;
    interactionState_.reticleIndices.clear();
    interactionState_.startReticleTransforms.clear();
    interactionState_.primitiveIndex = -1;
    interactionState_.handleIndex = -1;
    interactionState_.handleKind = PrimitiveHandleKind::None;
}

void EditorApplication::SelectPageStrobe(const int pageIndex, const int strobeIndex)
{
    if (pageIndex < 0 || pageIndex >= static_cast<int>(documentState_.loaded.document.pages.size()))
    {
        return;
    }

    mfd::PageDefinition& page = documentState_.loaded.document.pages[static_cast<std::size_t>(pageIndex)];
    if (page.strobes.empty())
    {
        return;
    }

    int resolvedStrobeIndex = strobeIndex;
    if (resolvedStrobeIndex < 0 || resolvedStrobeIndex >= static_cast<int>(page.strobes.size()))
    {
        const mfd::PageStrobeDefinition* activeStrobe = mfd::FindActivePageStrobeDefinition(page);
        if (activeStrobe == nullptr)
        {
            return;
        }

        resolvedStrobeIndex = static_cast<int>(activeStrobe - page.strobes.data());
    }

    if (resolvedStrobeIndex < 0 || resolvedStrobeIndex >= static_cast<int>(page.strobes.size()))
    {
        return;
    }

    if (!IsPageStrobeSelectableInEditor(page, resolvedStrobeIndex))
    {
        return;
    }

    documentState_.selection.kind = SelectionKind::PageStrobe;
    documentState_.selection.pageIndex = pageIndex;
    documentState_.selection.pageReticleIndex = resolvedStrobeIndex;
    documentState_.selection.pageReticleIndices.clear();
    interactionState_.mode = InteractionMode::None;
    interactionState_.reticleIndex = -1;
    interactionState_.reticleIndices.clear();
    interactionState_.startReticleTransforms.clear();
    interactionState_.primitiveIndex = -1;
    interactionState_.handleIndex = -1;
    interactionState_.handleKind = PrimitiveHandleKind::None;
}

void EditorApplication::SelectContainer(const int pageIndex, std::string containerId)
{
    lastContainerInspectorGesture_ = 0U;
    if (pageIndex < 0 || pageIndex >= static_cast<int>(documentState_.loaded.document.pages.size())) return;
    mfd::PageDefinition& page = documentState_.loaded.document.pages[static_cast<std::size_t>(pageIndex)];
    if (mfd::api1::FindContainer(page.containers, containerId) == nullptr) return;
    const bool selectionChanged = documentState_.selection.kind != SelectionKind::Container ||
                                  documentState_.selection.pageIndex != pageIndex ||
                                  documentState_.selection.containerId != containerId;
    // Choosing a container is an explicit placement intent for the widget catalog; browsing definitions is not.
    widgetInsertTarget_ = {pageIndex, page.name, containerId};
    documentState_.selection.kind = SelectionKind::Container;
    documentState_.selection.pageIndex = pageIndex;
    documentState_.selection.containerId = std::move(containerId);
    documentState_.selection.pageReticleIndex = -1;
    documentState_.selection.pageReticleIndices.clear();
    interactionState_.mode = InteractionMode::None;
    layoutState_.focusedStudioFitPending = selectionChanged;
}

void EditorApplication::AddRootContainer(const mfd::api1::ContainerType type)
{
    mfd::PageDefinition* page = ActivePage();
    if (page == nullptr)
    {
        return;
    }

    const UndoSnapshot before = CaptureCurrentSnapshot();
    const std::string id =
        mfd::api1::ContainerEditorModel::AddRoot(*page, type);
    if (id.empty())
    {
        RebuildStatus("The Page has reached the container limit.", true);
        return;
    }
    PushUndoSnapshot(before);
    SelectContainer(documentState_.selection.pageIndex, id);
}

void EditorApplication::AddChildContainer(const std::string_view parentId, const mfd::api1::ContainerType type)
{
    mfd::PageDefinition* page = ActivePage();
    if (page == nullptr)
    {
        return;
    }

    const UndoSnapshot before = CaptureCurrentSnapshot();
    std::string error;
    const std::string id = mfd::api1::ContainerEditorModel::AddChild(*page, parentId, type, error);
    if (id.empty())
    {
        RebuildStatus(std::move(error), true);
        return;
    }
    PushUndoSnapshot(before);
    SelectContainer(documentState_.selection.pageIndex, id);
}

void EditorApplication::DuplicateContainer(const std::string_view containerId)
{
    mfd::PageDefinition* page = ActivePage();
    if (page == nullptr)
    {
        return;
    }

    const UndoSnapshot before = CaptureCurrentSnapshot();
    std::string error;
    const std::string id = mfd::api1::ContainerEditorModel::Duplicate(*page, containerId, error);
    if (id.empty())
    {
        RebuildStatus(std::move(error), true);
        return;
    }
    PushUndoSnapshot(before);
    SelectContainer(documentState_.selection.pageIndex, id);
}

void EditorApplication::DeleteContainer(const std::string_view containerId)
{
    mfd::PageDefinition* page = ActivePage();
    if (page == nullptr)
    {
        return;
    }

    const int pageIndex = documentState_.selection.pageIndex;
    const UndoSnapshot before = CaptureCurrentSnapshot();
    std::string error;
    if (!mfd::api1::ContainerEditorModel::Delete(*page, containerId, error))
    {
        RebuildStatus(std::move(error), true);
        return;
    }
    PushUndoSnapshot(before);
    SelectPage(pageIndex, false);
}

void EditorApplication::ReparentContainer(const std::string_view containerId,
                                          const std::string_view parentId)
{
    mfd::PageDefinition* page = ActivePage();
    if (page == nullptr)
    {
        return;
    }

    const std::string stableContainerId(containerId);
    const UndoSnapshot before = CaptureCurrentSnapshot();
    std::string error;
    if (!mfd::api1::ContainerEditorModel::Reparent(*page, containerId, parentId, error))
    {
        RebuildStatus(std::move(error), true);
        return;
    }
    PushUndoSnapshot(before);
    SelectContainer(documentState_.selection.pageIndex, stableContainerId);
}

void EditorApplication::DowngradeWindowToLegacyRemovingContainers()
{
    PushUndoSnapshot();
    for (mfd::PageDefinition& page : documentState_.loaded.document.pages)
    {
        page.containers.clear();
        page.widgets.clear();
    }
    documentState_.loaded.window.apiLevel = mfd::ApiLevel::Legacy;
    if (documentState_.selection.kind == SelectionKind::Container ||
        documentState_.selection.kind == SelectionKind::Widget ||
        documentState_.selection.kind == SelectionKind::WidgetDefinition)
    {
        SelectPage(documentState_.selection.pageIndex, false);
    }
    containerEditorHost_.Unload();
    widgetEditorHost_.Unload();
    RebuildStatus("Containers and widget instances were removed. Shared definitions are retained. Window is API LEVEL 0.", false);
}

void EditorApplication::TogglePageReticleSelection(const int pageIndex, const int reticleIndex)
{
    if (pageIndex < 0 || pageIndex >= static_cast<int>(documentState_.loaded.document.pages.size()))
    {
        return;
    }

    mfd::PageDefinition& page = documentState_.loaded.document.pages[static_cast<std::size_t>(pageIndex)];
    if (reticleIndex < 0 || reticleIndex >= static_cast<int>(page.staticReticles.size()) ||
        !IsPageReticleSelectableInCurrentFocus(page, page.staticReticles[static_cast<std::size_t>(reticleIndex)]))
    {
        return;
    }

    if (documentState_.selection.kind != SelectionKind::PageReticle || documentState_.selection.pageIndex != pageIndex)
    {
        SelectPageReticle(pageIndex, reticleIndex);
        return;
    }

    documentState_.selection.pageTextOverrideId.clear();
    layoutState_.focusPageTextOverride = false;
    auto& indices = documentState_.selection.pageReticleIndices;
    auto iterator = std::find(indices.begin(), indices.end(), reticleIndex);
    if (iterator == indices.end())
    {
        indices.push_back(reticleIndex);
        std::sort(indices.begin(), indices.end());
        documentState_.selection.pageReticleIndex = reticleIndex;
        return;
    }

    if (indices.size() == 1U)
    {
        SelectPage(pageIndex);
        return;
    }

    indices.erase(iterator);
    if (documentState_.selection.pageReticleIndex == reticleIndex)
    {
        documentState_.selection.pageReticleIndex = indices.back();
    }
}

void EditorApplication::SelectLibraryReticle(std::string templateId, const bool resetPreviewView)
{
    documentState_.selection.kind = SelectionKind::LibraryReticle;
    documentState_.selection.libraryReticleId = std::move(templateId);
    documentState_.selection.libraryBrowserReticleId = documentState_.selection.libraryReticleId;
    documentState_.selection.pageReticleIndex = -1;
    documentState_.selection.pageReticleIndices.clear();
    documentState_.selection.primitiveIndex = -1;
    interactionState_.mode = InteractionMode::None;
    interactionState_.reticleIndex = -1;
    interactionState_.reticleIndices.clear();
    interactionState_.startReticleTransforms.clear();
    interactionState_.primitiveIndex = -1;
    interactionState_.handleIndex = -1;
    interactionState_.handleKind = PrimitiveHandleKind::None;
    if (resetPreviewView)
    {
        ResetLibraryPreviewView();
    }
}

void EditorApplication::SelectLibraryPrimitive(std::string templateId, const int primitiveIndex)
{
    documentState_.selection.kind = SelectionKind::LibraryPrimitive;
    documentState_.selection.libraryReticleId = std::move(templateId);
    documentState_.selection.libraryBrowserReticleId = documentState_.selection.libraryReticleId;
    documentState_.selection.pageReticleIndex = -1;
    documentState_.selection.pageReticleIndices.clear();
    documentState_.selection.primitiveIndex = primitiveIndex;
    interactionState_.mode = InteractionMode::None;
    interactionState_.reticleIndex = -1;
    interactionState_.reticleIndices.clear();
    interactionState_.startReticleTransforms.clear();
    interactionState_.primitiveIndex = -1;
    interactionState_.handleIndex = -1;
    interactionState_.handleKind = PrimitiveHandleKind::None;
}

mfd::PageDefinition* EditorApplication::ActivePage() noexcept
{
    if (documentState_.selection.pageIndex < 0 || documentState_.selection.pageIndex >= static_cast<int>(documentState_.loaded.document.pages.size()))
    {
        return nullptr;
    }

    return &documentState_.loaded.document.pages[static_cast<std::size_t>(documentState_.selection.pageIndex)];
}

const mfd::PageDefinition* EditorApplication::ActivePage() const noexcept
{
    if (documentState_.selection.pageIndex < 0 || documentState_.selection.pageIndex >= static_cast<int>(documentState_.loaded.document.pages.size()))
    {
        return nullptr;
    }

    return &documentState_.loaded.document.pages[static_cast<std::size_t>(documentState_.selection.pageIndex)];
}

mfd::api1::ContainerDefinition* EditorApplication::SelectedContainer() noexcept
{
    mfd::PageDefinition* page = ActivePage();
    if (page == nullptr || documentState_.selection.kind != SelectionKind::Container) return nullptr;
    return mfd::api1::FindContainer(page->containers, documentState_.selection.containerId);
}

const mfd::api1::ContainerDefinition* EditorApplication::SelectedContainer() const noexcept
{
    const mfd::PageDefinition* page = ActivePage();
    if (page == nullptr || documentState_.selection.kind != SelectionKind::Container) return nullptr;
    return mfd::api1::FindContainer(page->containers, documentState_.selection.containerId);
}

mfd::ReticleGroup* EditorApplication::SelectedPageReticle() noexcept
{
    mfd::PageDefinition* page = ActivePage();
    if (page == nullptr ||
        documentState_.selection.pageReticleIndex < 0 ||
        documentState_.selection.pageReticleIndex >= static_cast<int>(page->staticReticles.size()))
    {
        return nullptr;
    }

    return &page->staticReticles[static_cast<std::size_t>(documentState_.selection.pageReticleIndex)];
}

const mfd::ReticleGroup* EditorApplication::SelectedPageReticle() const noexcept
{
    const mfd::PageDefinition* page = ActivePage();
    if (page == nullptr ||
        documentState_.selection.pageReticleIndex < 0 ||
        documentState_.selection.pageReticleIndex >= static_cast<int>(page->staticReticles.size()))
    {
        return nullptr;
    }

    return &page->staticReticles[static_cast<std::size_t>(documentState_.selection.pageReticleIndex)];
}

mfd::ReticleGroup* EditorApplication::SelectedPageStrobeReticle() noexcept
{
    mfd::PageStrobeDefinition* strobe = SelectedPageStrobe();
    if (strobe == nullptr)
    {
        return nullptr;
    }

    return &strobe->reticle;
}

const mfd::ReticleGroup* EditorApplication::SelectedPageStrobeReticle() const noexcept
{
    const mfd::PageStrobeDefinition* strobe = SelectedPageStrobe();
    if (strobe == nullptr)
    {
        return nullptr;
    }

    return &strobe->reticle;
}

mfd::PageStrobeDefinition* EditorApplication::SelectedPageStrobe() noexcept
{
    mfd::PageDefinition* page = ActivePage();
    if (documentState_.selection.kind != SelectionKind::PageStrobe ||
        page == nullptr ||
        documentState_.selection.pageReticleIndex < 0 ||
        documentState_.selection.pageReticleIndex >= static_cast<int>(page->strobes.size()))
    {
        return nullptr;
    }

    return &page->strobes[static_cast<std::size_t>(documentState_.selection.pageReticleIndex)];
}

const mfd::PageStrobeDefinition* EditorApplication::SelectedPageStrobe() const noexcept
{
    const mfd::PageDefinition* page = ActivePage();
    if (documentState_.selection.kind != SelectionKind::PageStrobe ||
        page == nullptr ||
        documentState_.selection.pageReticleIndex < 0 ||
        documentState_.selection.pageReticleIndex >= static_cast<int>(page->strobes.size()))
    {
        return nullptr;
    }

    return &page->strobes[static_cast<std::size_t>(documentState_.selection.pageReticleIndex)];
}

mfd::PageTitleDisplayDefinition* EditorApplication::SelectedPageTitleDisplay() noexcept
{
    mfd::PageDefinition* page = ActivePage();
    if (documentState_.selection.kind != SelectionKind::PageTitle || page == nullptr)
    {
        return nullptr;
    }

    return &page->titleDisplay;
}

const mfd::PageTitleDisplayDefinition* EditorApplication::SelectedPageTitleDisplay() const noexcept
{
    const mfd::PageDefinition* page = ActivePage();
    if (documentState_.selection.kind != SelectionKind::PageTitle || page == nullptr)
    {
        return nullptr;
    }

    return &page->titleDisplay;
}

mfd::ReticleGroup* EditorApplication::SelectedEditablePageReticle() noexcept
{
    return documentState_.selection.kind == SelectionKind::PageStrobe ? SelectedPageStrobeReticle() : SelectedPageReticle();
}

const mfd::ReticleGroup* EditorApplication::SelectedEditablePageReticle() const noexcept
{
    return documentState_.selection.kind == SelectionKind::PageStrobe ? SelectedPageStrobeReticle() : SelectedPageReticle();
}

bool EditorApplication::HasSelectedPageReticle(const int pageIndex, const int reticleIndex) const noexcept
{
    if (documentState_.selection.kind != SelectionKind::PageReticle || documentState_.selection.pageIndex != pageIndex)
    {
        return false;
    }

    const auto& indices = documentState_.selection.pageReticleIndices;
    if (indices.empty())
    {
        return documentState_.selection.pageReticleIndex == reticleIndex;
    }

    return std::find(indices.begin(), indices.end(), reticleIndex) != indices.end();
}

bool EditorApplication::IsPageStrobeSelected() const noexcept
{
    return documentState_.selection.kind == SelectionKind::PageStrobe && SelectedPageStrobeReticle() != nullptr;
}

bool EditorApplication::IsPageTitleSelected() const noexcept
{
    return documentState_.selection.kind == SelectionKind::PageTitle && SelectedPageTitleDisplay() != nullptr;
}

std::vector<int> EditorApplication::SelectedPageReticleIndices() const
{
    std::vector<int> indices;
    if (documentState_.selection.kind != SelectionKind::PageReticle)
    {
        return indices;
    }

    const mfd::PageDefinition* page = ActivePage();
    if (page == nullptr)
    {
        return indices;
    }

    if (!documentState_.selection.pageReticleIndices.empty())
    {
        indices = documentState_.selection.pageReticleIndices;
    }
    else if (documentState_.selection.pageReticleIndex >= 0)
    {
        indices.push_back(documentState_.selection.pageReticleIndex);
    }

    indices.erase(
        std::remove_if(indices.begin(),
                       indices.end(),
                       [page](const int index)
                       {
                           return index < 0 || index >= static_cast<int>(page->staticReticles.size());
                       }),
        indices.end());
    std::sort(indices.begin(), indices.end());
    indices.erase(std::unique(indices.begin(), indices.end()), indices.end());
    return indices;
}

int EditorApplication::SelectedPageReticleCount() const
{
    return static_cast<int>(SelectedPageReticleIndices().size());
}

bool EditorApplication::HasOpenWindow() const noexcept
{
    return !documentState_.loaded.window.sourceFile.empty();
}

void EditorApplication::CopySelectedPageReticles()
{
    mfd::PageDefinition* page = ActivePage();
    if (documentState_.selection.kind == SelectionKind::PageStrobe)
    {
        const mfd::PageStrobeDefinition* strobe = SelectedPageStrobe();
        if (page == nullptr || strobe == nullptr)
        {
            RebuildStatus("Select the page strobe to copy it.", true);
            return;
        }

        clipboardState_.pageReticleClipboard.clear();
        clipboardState_.pageReticleClipboard.push_back(strobe->reticle);
        clipboardState_.pageReticlePasteSerial = 0;
        RebuildStatus("Strobe '" + strobe->reticle.id + "' copied from page '" + page->name + "'.", false);
        return;
    }

    const std::vector<int> selectedIndices = SelectedPageReticleIndices();
    if (page == nullptr || selectedIndices.empty())
    {
        RebuildStatus("Select one or more page reticles to copy them.", true);
        return;
    }

    clipboardState_.pageReticleClipboard.clear();
    clipboardState_.pageReticleClipboard.reserve(selectedIndices.size());
    for (const int reticleIndex : selectedIndices)
    {
        clipboardState_.pageReticleClipboard.push_back(page->staticReticles[static_cast<std::size_t>(reticleIndex)]);
    }

    clipboardState_.pageReticlePasteSerial = 0;
    if (clipboardState_.pageReticleClipboard.size() == 1U)
    {
        RebuildStatus("Reticle '" + clipboardState_.pageReticleClipboard.front().id + "' copied from page '" + page->name + "'.", false);
    }
    else
    {
        RebuildStatus(
            std::to_string(clipboardState_.pageReticleClipboard.size()) + " reticles copied from page '" + page->name + "'.",
            false);
    }
}

void EditorApplication::CutSelectedPageReticles()
{
    mfd::PageDefinition* page = ActivePage();
    if (documentState_.selection.kind == SelectionKind::PageStrobe)
    {
        mfd::PageStrobeDefinition* strobe = SelectedPageStrobe();
        if (page == nullptr || strobe == nullptr)
        {
            RebuildStatus("Select the page strobe to cut it.", true);
            return;
        }

        clipboardState_.pageReticleClipboard.clear();
        clipboardState_.pageReticleClipboard.push_back(strobe->reticle);
        clipboardState_.pageReticlePasteSerial = 0;

        PushUndoSnapshot();
        const std::string strobeId = strobe->reticle.id;
        const std::string removedNormalizedName = strobe->normalizedName;
        page->strobes.erase(page->strobes.begin() + documentState_.selection.pageReticleIndex);
        if (page->strobes.empty())
        {
            page->activeStrobeName.clear();
            page->normalizedActiveStrobeName.clear();
        }
        else if (page->normalizedActiveStrobeName == removedNormalizedName)
        {
            page->activeStrobeName = page->strobes.front().name;
            page->normalizedActiveStrobeName = page->strobes.front().normalizedName;
        }
        SelectPage(documentState_.selection.pageIndex);
        RebuildStatus("Strobe '" + strobeId + "' cut from page '" + page->name + "'.", false);
        return;
    }

    const std::vector<int> selectedIndices = SelectedPageReticleIndices();
    if (page == nullptr || selectedIndices.empty())
    {
        RebuildStatus("Select one or more page reticles to cut them.", true);
        return;
    }

    clipboardState_.pageReticleClipboard.clear();
    clipboardState_.pageReticleClipboard.reserve(selectedIndices.size());
    for (const int reticleIndex : selectedIndices)
    {
        clipboardState_.pageReticleClipboard.push_back(page->staticReticles[static_cast<std::size_t>(reticleIndex)]);
    }
    clipboardState_.pageReticlePasteSerial = 0;

    PushUndoSnapshot();
    std::vector<int> descendingIndices = selectedIndices;
    std::sort(descendingIndices.begin(), descendingIndices.end(), std::greater<int>());
    for (const int reticleIndex : descendingIndices)
    {
        if (reticleIndex < 0 || reticleIndex >= static_cast<int>(page->staticReticles.size()))
        {
            continue;
        }

        page->staticReticles.erase(page->staticReticles.begin() + reticleIndex);
    }

    SelectPage(documentState_.selection.pageIndex);
    if (clipboardState_.pageReticleClipboard.size() == 1U)
    {
        RebuildStatus("Reticle '" + clipboardState_.pageReticleClipboard.front().id + "' cut from page '" + page->name + "'.", false);
    }
    else
    {
        RebuildStatus(
            std::to_string(clipboardState_.pageReticleClipboard.size()) + " reticles cut from page '" + page->name + "'.",
            false);
    }
}

void EditorApplication::PasteCopiedPageReticles()
{
    mfd::PageDefinition* page = ActivePage();
    if (page == nullptr)
    {
        RebuildStatus("Select a page before pasting copied reticles.", true);
        return;
    }

    if (clipboardState_.pageReticleClipboard.empty())
    {
        RebuildStatus("No copied page reticle is available yet.", true);
        return;
    }

    PushUndoSnapshot();

    ++clipboardState_.pageReticlePasteSerial;
    const float offset = 0.035f * static_cast<float>(clipboardState_.pageReticlePasteSerial);
    std::vector<int> pastedIndices;
    pastedIndices.reserve(clipboardState_.pageReticleClipboard.size());

    for (const auto& sourceReticle : clipboardState_.pageReticleClipboard)
    {
        mfd::ReticleGroup pastedReticle = sourceReticle;
        const std::string baseId = pastedReticle.id.empty() ? std::string {"reticle"} : pastedReticle.id;
        pastedReticle.id = MakeUniquePageReticleId(*page, baseId);
        pastedReticle.transform.position.x = std::clamp(pastedReticle.transform.position.x + offset, -1.0f, 1.0f);
        pastedReticle.transform.position.y = std::clamp(pastedReticle.transform.position.y - offset, -1.0f, 1.0f);
        if (!pastedReticle.layerId.empty() && FindEditorLayer(*page, pastedReticle.layerId) == nullptr)
        {
            pastedReticle.layerId = ActiveInsertionLayerId(*page);
        }
        else if (pastedReticle.layerId.empty())
        {
            pastedReticle.layerId = ActiveInsertionLayerId(*page);
        }

        page->staticReticles.push_back(std::move(pastedReticle));
        pastedIndices.push_back(static_cast<int>(page->staticReticles.size()) - 1);
    }

    RefreshPageBlinkStateForEditor(*page);
    documentState_.selection.kind = SelectionKind::PageReticle;
    documentState_.selection.pageReticleIndices = pastedIndices;
    documentState_.selection.pageReticleIndex = pastedIndices.empty() ? -1 : pastedIndices.back();
    SanitizePageReticleSelectionForCurrentFocus();

    if (pastedIndices.size() == 1U)
    {
        const mfd::ReticleGroup& pastedReticle = page->staticReticles[static_cast<std::size_t>(pastedIndices.front())];
        RebuildStatus("Reticle '" + pastedReticle.id + "' pasted on page '" + page->name + "'.", false);
    }
    else
    {
        RebuildStatus(
            std::to_string(pastedIndices.size()) + " reticles pasted on page '" + page->name + "'.",
            false);
    }
}

mfd::ReticleGroup* EditorApplication::SelectedLibraryReticle() noexcept
{
    const auto iterator = documentState_.loaded.document.reticleLibrary.find(documentState_.selection.libraryReticleId);
    return iterator == documentState_.loaded.document.reticleLibrary.end() ? nullptr : &iterator->second;
}

const mfd::ReticleGroup* EditorApplication::SelectedLibraryReticle() const noexcept
{
    const auto iterator = documentState_.loaded.document.reticleLibrary.find(documentState_.selection.libraryReticleId);
    return iterator == documentState_.loaded.document.reticleLibrary.end() ? nullptr : &iterator->second;
}

mfd::Primitive* EditorApplication::SelectedLibraryPrimitive() noexcept
{
    mfd::ReticleGroup* reticle = SelectedLibraryReticle();
    if (reticle == nullptr ||
        documentState_.selection.primitiveIndex < 0 ||
        documentState_.selection.primitiveIndex >= static_cast<int>(reticle->primitives.size()))
    {
        return nullptr;
    }

    return &reticle->primitives[static_cast<std::size_t>(documentState_.selection.primitiveIndex)];
}

const mfd::Primitive* EditorApplication::SelectedLibraryPrimitive() const noexcept
{
    const mfd::ReticleGroup* reticle = SelectedLibraryReticle();
    if (reticle == nullptr ||
        documentState_.selection.primitiveIndex < 0 ||
        documentState_.selection.primitiveIndex >= static_cast<int>(reticle->primitives.size()))
    {
        return nullptr;
    }

    return &reticle->primitives[static_cast<std::size_t>(documentState_.selection.primitiveIndex)];
}

void EditorApplication::DrawReticleHoverPreviewTooltip(const mfd::ReticleGroup& reticle,
                                                       const std::string_view label,
                                                       const Color backgroundColor)
{
    if (!ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort | ImGuiHoveredFlags_NoSharedDelay))
    {
        return;
    }

    constexpr int kTooltipPreviewWidth = 220;
    constexpr int kTooltipPreviewHeight = 180;

    EnsureTooltipPreviewTexture(kTooltipPreviewWidth, kTooltipPreviewHeight);
    if (!previewState_.tooltipPreviewTextureReady)
    {
        return;
    }

    mfd::ReticleGroup previewReticle = reticle;
    previewReticle.visible = true;
    const mfd::PageViewState previewView =
        MakeViewFittingBounds(ComputeReticleWorldBounds(previewReticle), kTooltipPreviewWidth, kTooltipPreviewHeight);

    BeginTextureMode(previewState_.tooltipPreviewTexture);
    ClearBackground(backgroundColor);
    {
        EnsurePreviewFont();
        ApplyPointFilterToFont(PreviewTextFont() == nullptr ? GetFontDefault() : *PreviewTextFont());
        mfd::Canvas2D canvas(kTooltipPreviewWidth,
                             kTooltipPreviewHeight,
                             previewView,
                             PreviewTextFont(),
                             backgroundColor,
                             previewState_.tooltipPreviewTextureStencilReady,
                             &previewState_.previewBezierCache,
                             &previewState_.previewImageCache,
                             &previewState_.previewTextLayoutCache);
        canvas.DrawReticle(previewReticle);
    }
    EndTextureMode();

    ImGui::BeginTooltip();
    if (!label.empty())
    {
        ImGui::TextUnformatted(label.data(), label.data() + label.size());
        ImGui::Separator();
    }
    ImGui::Image(
        (ImTextureID)(uintptr_t)previewState_.tooltipPreviewTexture.texture.id,
        ImVec2(static_cast<float>(kTooltipPreviewWidth), static_cast<float>(kTooltipPreviewHeight)),
        ImVec2(0.0f, 1.0f),
        ImVec2(1.0f, 0.0f));
    ImGui::TextDisabled("Hover preview");
    ImGui::EndTooltip();
}

void EditorApplication::DrawWidgetHoverPreviewTooltip(
    const mfd::api1::WidgetInstance& widget,
    const mfd::api1::ContainerRect& bounds,
    const std::string_view label,
    const Color backgroundColor)
{
    if (!ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort | ImGuiHoveredFlags_NoSharedDelay) ||
        widget.definition == nullptr)
    {
        return;
    }

    const mfd::api1::WidgetState state = mfd::api1::InitialWidgetState(widget);
    const mfd::ReticleGroup visual = mfd::api1::BuildWidgetVisual(widget, state, bounds);
    std::ostringstream heading;
    heading << label << "  |  " << bounds.size.x << " x " << bounds.size.y;
    DrawReticleHoverPreviewTooltip(visual, heading.str(), backgroundColor);
}

EditorApplication::ReticleScreenBounds EditorApplication::ComputePrimitiveScreenBounds(
    const mfd::ReticleGroup& reticle,
    const mfd::Primitive& primitive,
    const ViewportState& viewport) const
{
    ReticleScreenBounds bounds;
    if (!primitive.style.visible)
    {
        return bounds;
    }

    if (const auto* text = std::get_if<mfd::TextGeometry>(&primitive.geometry))
    {
        mfd::TextLayoutCache textLayoutCache;
        if (!IncludeMeasuredTextScreenBounds(
                bounds,
                viewport,
                reticle,
                primitive,
                textLayoutCache,
                *text,
                PreviewTextFont()))
        {
            const mfd::Vec2 size = FallbackPreviewTextSizeLogical(*text);
            IncludeAlignedTextLogicalBounds(bounds, viewport, reticle, primitive, size.x, size.y * 0.5f, text->align);
        }
    }
    else if (const auto* time = std::get_if<mfd::TimeGeometry>(&primitive.geometry))
    {
        mfd::TextLayoutCache textLayoutCache;
        if (!IncludeMeasuredTimeScreenBounds(
                bounds,
                viewport,
                reticle,
                primitive,
                textLayoutCache,
                *time,
                PreviewTextFont()))
        {
            const mfd::Vec2 size = FallbackPreviewTextSizeLogical(*time);
            IncludeAlignedTextLogicalBounds(bounds, viewport, reticle, primitive, size.x, size.y * 0.5f, time->align);
        }
    }
    else
    {
        const PrimitiveScreenBoundsAccumulator accumulator(bounds, viewport, reticle, primitive);
        editor::detail::ForEachPrimitiveBoundsLocalPoint(primitive, accumulator);
    }

    if (bounds.valid)
    {
        bounds.center = ImVec2((bounds.min.x + bounds.max.x) * 0.5f, (bounds.min.y + bounds.max.y) * 0.5f);
    }

    return bounds;
}

EditorApplication::ReticleScreenBounds EditorApplication::ComputeReticleScreenBounds(
    const mfd::ReticleGroup& reticle,
    const ViewportState& viewport) const
{
    ReticleScreenBounds bounds;

    for (const auto& primitive : reticle.primitives)
    {
        const ReticleScreenBounds primitiveBounds = ComputePrimitiveScreenBounds(reticle, primitive, viewport);
        if (!primitiveBounds.valid)
        {
            continue;
        }

        if (!bounds.valid)
        {
            bounds = primitiveBounds;
            continue;
        }

        bounds.min.x = std::min(bounds.min.x, primitiveBounds.min.x);
        bounds.min.y = std::min(bounds.min.y, primitiveBounds.min.y);
        bounds.max.x = std::max(bounds.max.x, primitiveBounds.max.x);
        bounds.max.y = std::max(bounds.max.y, primitiveBounds.max.y);
    }

    if (bounds.valid)
    {
        bounds.center = ImVec2((bounds.min.x + bounds.max.x) * 0.5f, (bounds.min.y + bounds.max.y) * 0.5f);
    }

    return bounds;
}

float EditorApplication::PrimitiveHitDistancePixels(const mfd::ReticleGroup& reticle,
                                                    const mfd::Primitive& primitive,
                                                    const ViewportState& viewport,
                                                    const ImVec2 mousePosition) const
{
    const ReticleScreenBounds bounds = ComputePrimitiveScreenBounds(reticle, primitive, viewport);
    if (!bounds.valid)
    {
        return std::numeric_limits<float>::max();
    }

    const auto distanceToPoint = [mousePosition](const ImVec2 point)
    {
        const float dx = point.x - mousePosition.x;
        const float dy = point.y - mousePosition.y;
        return std::sqrt(dx * dx + dy * dy);
    };

    auto distanceToSegment = [mousePosition](const ImVec2 a, const ImVec2 b)
    {
        const float abx = b.x - a.x;
        const float aby = b.y - a.y;
        const float apx = mousePosition.x - a.x;
        const float apy = mousePosition.y - a.y;
        const float lengthSquared = abx * abx + aby * aby;
        if (lengthSquared <= 0.0001f)
        {
            const float dx = a.x - mousePosition.x;
            const float dy = a.y - mousePosition.y;
            return std::sqrt(dx * dx + dy * dy);
        }

        const float factor = std::clamp((apx * abx + apy * aby) / lengthSquared, 0.0f, 1.0f);
        const ImVec2 projection(a.x + abx * factor, a.y + aby * factor);
        const float dx = projection.x - mousePosition.x;
        const float dy = projection.y - mousePosition.y;
        return std::sqrt(dx * dx + dy * dy);
    };

    float bestDistance = std::numeric_limits<float>::max();
    const bool filled = mfd::MergeStyle(primitive.style, reticle.overrides).filled;

    if (const auto* text = std::get_if<mfd::TextGeometry>(&primitive.geometry))
    {
        if (mousePosition.x >= bounds.min.x - 6.0f && mousePosition.x <= bounds.max.x + 6.0f &&
            mousePosition.y >= bounds.min.y - 6.0f && mousePosition.y <= bounds.max.y + 6.0f)
        {
            bestDistance = std::min(bestDistance, 2.0f);
        }
        return bestDistance;
    }

    if (const auto* time = std::get_if<mfd::TimeGeometry>(&primitive.geometry))
    {
        if (mousePosition.x >= bounds.min.x - 6.0f && mousePosition.x <= bounds.max.x + 6.0f &&
            mousePosition.y >= bounds.min.y - 6.0f && mousePosition.y <= bounds.max.y + 6.0f)
        {
            bestDistance = std::min(bestDistance, 2.0f);
        }
        return bestDistance;
    }

    if (const auto* line = std::get_if<mfd::LineGeometry>(&primitive.geometry))
    {
        return std::min(bestDistance, distanceToSegment(PrimitiveHandleScreenPoint(viewport, reticle, primitive, line->start), PrimitiveHandleScreenPoint(viewport, reticle, primitive, line->end)));
    }

    if (const auto* image = std::get_if<mfd::ImageGeometry>(&primitive.geometry))
    {
        const std::array<ImVec2, 4> imageCorners {
            PrimitiveHandleScreenPoint(viewport, reticle, primitive, {-image->width * 0.5f, -image->height * 0.5f}),
            PrimitiveHandleScreenPoint(viewport, reticle, primitive, {image->width * 0.5f, -image->height * 0.5f}),
            PrimitiveHandleScreenPoint(viewport, reticle, primitive, {image->width * 0.5f, image->height * 0.5f}),
            PrimitiveHandleScreenPoint(viewport, reticle, primitive, {-image->width * 0.5f, image->height * 0.5f})};
        std::vector<ImVec2> polygon(imageCorners.begin(), imageCorners.end());
        if (IsPointInsidePolygon(polygon, mousePosition))
        {
            return 1.0f;
        }

        for (std::size_t index = 0; index < imageCorners.size(); ++index)
        {
            const std::size_t nextIndex = (index + 1U) % imageCorners.size();
            bestDistance = std::min(bestDistance, distanceToSegment(imageCorners[index], imageCorners[nextIndex]));
        }

        return bestDistance;
    }
    else if (const auto* stream = std::get_if<mfd::ExternalStreamGeometry>(&primitive.geometry))
    {
        const std::array<ImVec2, 4> streamCorners {
            PrimitiveHandleScreenPoint(viewport, reticle, primitive, {-stream->width * 0.5f, -stream->height * 0.5f}),
            PrimitiveHandleScreenPoint(viewport, reticle, primitive, {stream->width * 0.5f, -stream->height * 0.5f}),
            PrimitiveHandleScreenPoint(viewport, reticle, primitive, {stream->width * 0.5f, stream->height * 0.5f}),
            PrimitiveHandleScreenPoint(viewport, reticle, primitive, {-stream->width * 0.5f, stream->height * 0.5f})};
        std::vector<ImVec2> polygon(streamCorners.begin(), streamCorners.end());
        if (IsPointInsidePolygon(polygon, mousePosition))
        {
            return 1.0f;
        }

        for (std::size_t index = 0; index < streamCorners.size(); ++index)
        {
            const std::size_t nextIndex = (index + 1U) % streamCorners.size();
            bestDistance = std::min(bestDistance, distanceToSegment(streamCorners[index], streamCorners[nextIndex]));
        }

        return bestDistance;
    }

    if (const auto* circle = std::get_if<mfd::CircleGeometry>(&primitive.geometry))
    {
        const ImVec2 center = PrimitiveHandleScreenPoint(viewport, reticle, primitive, {});
        const ImVec2 edge = PrimitiveHandleScreenPoint(viewport, reticle, primitive, {circle->radius, 0.0f});
        const float radiusPixels = std::max(1.0f, Distance(center, edge));
        const float centerDistance = distanceToPoint(center);
        bestDistance = std::min(bestDistance, std::abs(centerDistance - radiusPixels));
        if (filled && centerDistance <= radiusPixels + 6.0f)
        {
            bestDistance = std::min(bestDistance, 3.0f);
        }
        return bestDistance;
    }

    if (const auto* ring = std::get_if<mfd::RingGeometry>(&primitive.geometry))
    {
        const ImVec2 center = PrimitiveHandleScreenPoint(viewport, reticle, primitive, {});
        const ImVec2 innerEdge = PrimitiveHandleScreenPoint(viewport, reticle, primitive, {ring->innerRadius, 0.0f});
        const ImVec2 outerEdge = PrimitiveHandleScreenPoint(viewport, reticle, primitive, {ring->outerRadius, 0.0f});
        float innerRadiusPixels = Distance(center, innerEdge);
        float outerRadiusPixels = std::max(1.0f, Distance(center, outerEdge));
        if (innerRadiusPixels > outerRadiusPixels)
        {
            std::swap(innerRadiusPixels, outerRadiusPixels);
        }

        const float centerDistance = distanceToPoint(center);
        float ringDistance = 0.0f;
        if (centerDistance < innerRadiusPixels)
        {
            ringDistance = innerRadiusPixels - centerDistance;
        }
        else if (centerDistance > outerRadiusPixels)
        {
            ringDistance = centerDistance - outerRadiusPixels;
        }
        else
        {
            ringDistance = std::min(centerDistance - innerRadiusPixels, outerRadiusPixels - centerDistance);
        }

        if (filled && centerDistance >= innerRadiusPixels - 6.0f && centerDistance <= outerRadiusPixels + 6.0f)
        {
            ringDistance = std::min(ringDistance, 2.0f);
        }

        return ringDistance;
    }

    if (const auto* arc = std::get_if<mfd::ArcGeometry>(&primitive.geometry))
    {
        const std::vector<mfd::Vec2> logicalArcPoints =
            ApproximateArcPoints(arc->radius, arc->startAngleDegrees, arc->endAngleDegrees, arc->segments);
        std::vector<ImVec2> arcPoints;
        arcPoints.reserve(logicalArcPoints.size());
        for (const auto& point : logicalArcPoints)
        {
            arcPoints.push_back(PrimitiveHandleScreenPoint(viewport, reticle, primitive, point));
        }

        for (std::size_t index = 0; index + 1U < arcPoints.size(); ++index)
        {
            bestDistance = std::min(bestDistance, distanceToSegment(arcPoints[index], arcPoints[index + 1U]));
        }

        if (filled && arcPoints.size() >= 2U)
        {
            std::vector<ImVec2> sectorPoints;
            sectorPoints.reserve(arcPoints.size() + 1U);
            sectorPoints.push_back(PrimitiveHandleScreenPoint(viewport, reticle, primitive, {}));
            sectorPoints.insert(sectorPoints.end(), arcPoints.begin(), arcPoints.end());
            for (std::size_t index = 0; index + 1U < sectorPoints.size(); ++index)
            {
                bestDistance = std::min(bestDistance, distanceToSegment(sectorPoints[index], sectorPoints[index + 1U]));
            }
            bestDistance = std::min(bestDistance, distanceToSegment(sectorPoints.back(), sectorPoints.front()));
            if (IsPointInsidePolygon(sectorPoints, mousePosition))
            {
                bestDistance = std::min(bestDistance, 2.0f);
            }
        }

        return bestDistance;
    }

    std::vector<ImVec2> points;

    if (const auto* rectangle = std::get_if<mfd::RectangleGeometry>(&primitive.geometry))
    {
        points = {
            PrimitiveHandleScreenPoint(viewport, reticle, primitive, {-rectangle->width * 0.5f, -rectangle->height * 0.5f}),
            PrimitiveHandleScreenPoint(viewport, reticle, primitive, {rectangle->width * 0.5f, -rectangle->height * 0.5f}),
            PrimitiveHandleScreenPoint(viewport, reticle, primitive, {rectangle->width * 0.5f, rectangle->height * 0.5f}),
            PrimitiveHandleScreenPoint(viewport, reticle, primitive, {-rectangle->width * 0.5f, rectangle->height * 0.5f})};
    }
    else if (const auto* ellipse = std::get_if<mfd::EllipseGeometry>(&primitive.geometry))
    {
        for (const auto& point : ApproximateEllipsePoints(ellipse->width, ellipse->height))
        {
            points.push_back(PrimitiveHandleScreenPoint(viewport, reticle, primitive, point));
        }
    }
    else if (const auto* square = std::get_if<mfd::SquareGeometry>(&primitive.geometry))
    {
        points = {
            PrimitiveHandleScreenPoint(viewport, reticle, primitive, {-square->width * 0.5f, -square->height * 0.5f}),
            PrimitiveHandleScreenPoint(viewport, reticle, primitive, {square->width * 0.5f, -square->height * 0.5f}),
            PrimitiveHandleScreenPoint(viewport, reticle, primitive, {square->width * 0.5f, square->height * 0.5f}),
            PrimitiveHandleScreenPoint(viewport, reticle, primitive, {-square->width * 0.5f, square->height * 0.5f})};
    }
    else if (const auto* diamond = std::get_if<mfd::DiamondGeometry>(&primitive.geometry))
    {
        points = {
            PrimitiveHandleScreenPoint(viewport, reticle, primitive, {0.0f, diamond->height * 0.5f}),
            PrimitiveHandleScreenPoint(viewport, reticle, primitive, {diamond->width * 0.5f, 0.0f}),
            PrimitiveHandleScreenPoint(viewport, reticle, primitive, {0.0f, -diamond->height * 0.5f}),
            PrimitiveHandleScreenPoint(viewport, reticle, primitive, {-diamond->width * 0.5f, 0.0f})};
    }
    else if (const auto* triangle = std::get_if<mfd::TriangleGeometry>(&primitive.geometry))
    {
        points = {
            PrimitiveHandleScreenPoint(viewport, reticle, primitive, triangle->points[0]),
            PrimitiveHandleScreenPoint(viewport, reticle, primitive, triangle->points[1]),
            PrimitiveHandleScreenPoint(viewport, reticle, primitive, triangle->points[2])};
    }
    else if (const auto* polyline = std::get_if<mfd::PolylineGeometry>(&primitive.geometry))
    {
        for (const auto& point : polyline->points)
        {
            points.push_back(PrimitiveHandleScreenPoint(viewport, reticle, primitive, point));
        }

        for (std::size_t index = 0; index + 1 < points.size(); ++index)
        {
            bestDistance = std::min(bestDistance, distanceToSegment(points[index], points[index + 1]));
        }

        if (polyline->closed && points.size() > 2)
        {
            if (filled && IsPointInsidePolygon(points, mousePosition)) return 0.0f;
            bestDistance = std::min(bestDistance, distanceToSegment(points.back(), points.front()));
        }

        return bestDistance;
    }
    else if (const auto* bezier = std::get_if<mfd::BezierGeometry>(&primitive.geometry))
    {
        return editor::BezierStrokeHitDistance(previewState_.previewBezierCache, *bezier,
            [&](mfd::Vec2 point) { return PrimitiveHandleScreenPoint(viewport, reticle, primitive, point); },
            distanceToSegment);
    }
    else if (const auto* image = std::get_if<mfd::ImageGeometry>(&primitive.geometry))
    {
        points = {
            PrimitiveHandleScreenPoint(viewport, reticle, primitive, {-image->width * 0.5f, -image->height * 0.5f}),
            PrimitiveHandleScreenPoint(viewport, reticle, primitive, {image->width * 0.5f, -image->height * 0.5f}),
            PrimitiveHandleScreenPoint(viewport, reticle, primitive, {image->width * 0.5f, image->height * 0.5f}),
            PrimitiveHandleScreenPoint(viewport, reticle, primitive, {-image->width * 0.5f, image->height * 0.5f})};
    }
    else if (const auto* stream = std::get_if<mfd::ExternalStreamGeometry>(&primitive.geometry))
    {
        points = {
            PrimitiveHandleScreenPoint(viewport, reticle, primitive, {-stream->width * 0.5f, -stream->height * 0.5f}),
            PrimitiveHandleScreenPoint(viewport, reticle, primitive, {stream->width * 0.5f, -stream->height * 0.5f}),
            PrimitiveHandleScreenPoint(viewport, reticle, primitive, {stream->width * 0.5f, stream->height * 0.5f}),
            PrimitiveHandleScreenPoint(viewport, reticle, primitive, {-stream->width * 0.5f, stream->height * 0.5f})};
    }

    for (std::size_t index = 0; index < points.size(); ++index)
    {
        bestDistance = std::min(bestDistance, distanceToPoint(points[index]));
        if (index + 1 < points.size())
        {
            bestDistance = std::min(bestDistance, distanceToSegment(points[index], points[index + 1]));
        }
    }

    if (points.size() > 2)
    {
        bestDistance = std::min(bestDistance, distanceToSegment(points.back(), points.front()));
        if (filled && IsPointInsidePolygon(points, mousePosition))
        {
            bestDistance = std::min(bestDistance, 2.0f);
        }
    }

    return bestDistance;
}

float EditorApplication::ReticleHitDistancePixels(const mfd::ReticleGroup& reticle,
                                                  const ViewportState& viewport,
                                                  const ImVec2 mousePosition) const
{
    const ReticleScreenBounds bounds = ComputeReticleScreenBounds(reticle, viewport);
    if (!bounds.valid)
    {
        return std::numeric_limits<float>::max();
    }

    float bestDistance = std::numeric_limits<float>::max();
    for (const auto& primitive : reticle.primitives)
    {
        bestDistance = std::min(bestDistance, PrimitiveHitDistancePixels(reticle, primitive, viewport, mousePosition));
    }

    return bestDistance;
}

std::optional<EditorApplication::PageReticleHit> EditorApplication::BuildPageReticleHit(
    const mfd::PageDefinition& page,
    const ViewportState& viewport,
    const ImVec2 mousePosition,
    const editor::PagePreviewHitTarget target,
    const mfd::ReticleGroup& reticle,
    const editor::PagePreviewDrawOrderKey drawOrder) const
{
    const bool isPageTitle = target.kind == editor::PagePreviewHitKind::PageTitle;
    const bool isPageStrobe = target.kind == editor::PagePreviewHitKind::PageStrobe;
    if ((!isPageTitle && !IsReticleVisibleInEditor(page, reticle)) ||
        (!isPageTitle && !isPageStrobe && !IsPageReticleSelectableInCurrentFocus(page, reticle)) ||
        (isPageTitle && !reticle.visible))
    {
        return std::nullopt;
    }

    const ReticleScreenBounds bounds = ComputeReticleScreenBounds(reticle, viewport);
    if (!bounds.valid)
    {
        return std::nullopt;
    }

    float distance = ReticleHitDistancePixels(reticle, viewport, mousePosition);
    const bool mouseInsideBounds =
        mousePosition.x >= bounds.min.x - 8.0f && mousePosition.x <= bounds.max.x + 8.0f &&
        mousePosition.y >= bounds.min.y - 8.0f && mousePosition.y <= bounds.max.y + 8.0f;
    const bool directHit = distance <= 6.0f;
    if (mouseInsideBounds)
    {
        distance = std::min(distance, 4.0f);
    }

    if (!mouseInsideBounds && !directHit && distance > 36.0f)
    {
        return std::nullopt;
    }

    const float area = std::max(1.0f, (bounds.max.x - bounds.min.x) * (bounds.max.y - bounds.min.y));
    return PageReticleHit {target, distance, area, directHit, mouseInsideBounds, drawOrder};
}

bool EditorApplication::PreferPageReticleHit(const PageReticleHit& lhs, const PageReticleHit& rhs) noexcept
{
    if (lhs.directHit != rhs.directHit)
    {
        return lhs.directHit && !rhs.directHit;
    }
    if (lhs.drawOrder < rhs.drawOrder)
    {
        return false;
    }

    if (rhs.drawOrder < lhs.drawOrder)
    {
        return true;
    }
    if (lhs.boundsHit != rhs.boundsHit)
    {
        return lhs.boundsHit && !rhs.boundsHit;
    }
    if (std::abs(lhs.distance - rhs.distance) > 0.25f)
    {
        return lhs.distance < rhs.distance;
    }
    if (std::abs(lhs.area - rhs.area) > 0.5f)
    {
        return lhs.area < rhs.area;
    }

    if (lhs.target.kind != rhs.target.kind)
    {
        return static_cast<int>(lhs.target.kind) > static_cast<int>(rhs.target.kind);
    }

    return lhs.target.index > rhs.target.index;
}

const mfd::ReticleGroup& EditorApplication::BuildPageTitlePreviewReticle(const mfd::PageDefinition& page) const
{
    if (!previewState_.pageTitlePreviewReticleCache.valid ||
        previewState_.pageTitlePreviewReticleCache.pageName != page.name ||
        previewState_.pageTitlePreviewReticleCache.pageTitle != page.title ||
        !HasSamePageTitleDisplay(previewState_.pageTitlePreviewReticleCache.display, page.titleDisplay))
    {
        previewState_.pageTitlePreviewReticleCache.pageName = page.name;
        previewState_.pageTitlePreviewReticleCache.pageTitle = page.title;
        previewState_.pageTitlePreviewReticleCache.display = page.titleDisplay;
        previewState_.pageTitlePreviewReticleCache.reticle =
            mfd::BuildPageTitleDisplayReticle(page.name, page.title, page.titleDisplay);
        previewState_.pageTitlePreviewReticleCache.valid = true;
    }

    return previewState_.pageTitlePreviewReticleCache.reticle;
}

void EditorApplication::FocusPageTextAt(const mfd::ReticleGroup& reticle, const ViewportState& viewport, const ImVec2 mouse)
{
    // Later primitives paint over earlier ones.
    for (auto it = reticle.primitives.rbegin(); it != reticle.primitives.rend(); ++it)
    {
        if (!editor::app::IsPageTextOverride(*it)) continue;
        const auto bounds = ComputePrimitiveScreenBounds(reticle, *it, viewport);
        if (bounds.valid && IsPointInsideRect(mouse, bounds.min, bounds.max))
        {
            documentState_.selection.pageTextOverrideId = it->id;
            layoutState_.focusPageTextOverride = true;
            return;
        }
    }
}

void EditorApplication::UpdateReticleSelectionFromClick(const ViewportState& viewport, const bool additiveSelection)
{
    const mfd::PageDefinition* page = ActivePage();
    if (page == nullptr)
    {
        return;
    }

    const ImVec2 mousePosition = ImGui::GetMousePos();
    std::optional<PageReticleHit> bestHit;
    for (int reticleIndex = 0; reticleIndex < static_cast<int>(page->staticReticles.size()); ++reticleIndex)
    {
        const mfd::ReticleGroup& reticle = page->staticReticles[static_cast<std::size_t>(reticleIndex)];
        std::optional<PageReticleHit> candidate = BuildPageReticleHit(
            *page,
            viewport,
            mousePosition,
            editor::PagePreviewHitTarget::StaticReticle(reticleIndex),
            reticle,
            services_.pagePreviewDrawOrder.BuildStaticReticleDrawOrderKey(*page, reticleIndex));
        if (candidate.has_value() && (!bestHit.has_value() || PreferPageReticleHit(*candidate, *bestHit)))
        {
            bestHit = std::move(candidate);
        }
    }

    for (int strobeIndex = 0; strobeIndex < static_cast<int>(page->strobes.size()); ++strobeIndex)
    {
        if (!IsPageStrobeIndexVisibleInEditor(*page, strobeIndex))
        {
            continue;
        }

        std::optional<PageReticleHit> candidate = BuildPageReticleHit(
            *page,
            viewport,
            mousePosition,
            editor::PagePreviewHitTarget::PageStrobe(strobeIndex),
            page->strobes[static_cast<std::size_t>(strobeIndex)].reticle,
            services_.pagePreviewDrawOrder.BuildStrobeDrawOrderKey(static_cast<std::size_t>(strobeIndex)));
        if (candidate.has_value() && (!bestHit.has_value() || PreferPageReticleHit(*candidate, *bestHit)))
        {
            bestHit = std::move(candidate);
        }
    }

    const mfd::ReticleGroup& titleReticle = BuildPageTitlePreviewReticle(*page);
    if (titleReticle.visible)
    {
        std::optional<PageReticleHit> titleHit = BuildPageReticleHit(
            *page,
            viewport,
            mousePosition,
            editor::PagePreviewHitTarget::PageTitle(),
            titleReticle,
            services_.pagePreviewDrawOrder.BuildTitleDrawOrderKey());
        if (titleHit.has_value() && (!bestHit.has_value() || PreferPageReticleHit(*titleHit, *bestHit)))
        {
            bestHit = std::move(titleHit);
        }
    }

    if (!bestHit.has_value())
    {
        if (!additiveSelection)
        {
            SelectPage(documentState_.selection.pageIndex, false);
        }
        return;
    }

    if (bestHit->target.kind == editor::PagePreviewHitKind::PageTitle)
    {
        SelectPageTitle(documentState_.selection.pageIndex);
    }
    else if (bestHit->target.kind == editor::PagePreviewHitKind::PageStrobe)
    {
        SelectPageStrobe(documentState_.selection.pageIndex, bestHit->target.index);
    }
    else
    {
        if (additiveSelection)
        {
            TogglePageReticleSelection(documentState_.selection.pageIndex, bestHit->target.index);
        }
        else
        {
            SelectPageReticle(documentState_.selection.pageIndex, bestHit->target.index);
        }
    }
}

std::vector<int> EditorApplication::CollectPageReticlesAt(const ViewportState& viewport, const ImVec2 mousePosition) const
{
    const mfd::PageDefinition* page = ActivePage();
    if (page == nullptr)
    {
        return {};
    }

    std::vector<PageReticleHit> hits;
    for (int reticleIndex = 0; reticleIndex < static_cast<int>(page->staticReticles.size()); ++reticleIndex)
    {
        const auto& reticle = page->staticReticles[static_cast<std::size_t>(reticleIndex)];
        if (!IsReticleVisibleInEditor(*page, reticle) || !IsPageReticleSelectableInCurrentFocus(*page, reticle))
        {
            continue;
        }

        const ReticleScreenBounds bounds = ComputeReticleScreenBounds(reticle, viewport);
        if (!bounds.valid)
        {
            continue;
        }

        float distance = ReticleHitDistancePixels(reticle, viewport, mousePosition);
        const bool mouseInsideBounds =
            mousePosition.x >= bounds.min.x - 8.0f && mousePosition.x <= bounds.max.x + 8.0f &&
            mousePosition.y >= bounds.min.y - 8.0f && mousePosition.y <= bounds.max.y + 8.0f;
        const bool directHit = distance <= 6.0f;
        if (mouseInsideBounds)
        {
            distance = std::min(distance, 4.0f);
        }

        if (!mouseInsideBounds && !directHit && distance > 36.0f)
        {
            continue;
        }

        const float area = std::max(1.0f, (bounds.max.x - bounds.min.x) * (bounds.max.y - bounds.min.y));
        hits.push_back(PageReticleHit {
            editor::PagePreviewHitTarget::StaticReticle(reticleIndex),
            distance,
            area,
            directHit,
            mouseInsideBounds,
            services_.pagePreviewDrawOrder.BuildStaticReticleDrawOrderKey(*page, reticleIndex)});
    }

    std::sort(hits.begin(),
              hits.end(),
              PreferPageReticleHit);

    std::vector<int> reticleIndices;
    reticleIndices.reserve(hits.size());
    for (const PageReticleHit& hit : hits)
    {
        reticleIndices.push_back(hit.target.index);
    }
    return reticleIndices;
}

std::optional<int> EditorApplication::FindNearestPageReticle(const ViewportState& viewport, const ImVec2 mousePosition) const
{
    const std::vector<int> hits = CollectPageReticlesAt(viewport, mousePosition);
    return hits.empty() ? std::nullopt : std::optional<int> {hits.front()};
}

std::vector<EditorApplication::PageClipTarget> EditorApplication::CollectPageClipTargetsAt(
    const ViewportState& viewport,
    const ImVec2 mousePosition) const
{
    const mfd::PageDefinition* page = ActivePage();
    if (page == nullptr)
    {
        return {};
    }

    std::vector<PageClipPrimitiveHit> hits;
    for (int reticleIndex = 0; reticleIndex < static_cast<int>(page->staticReticles.size()); ++reticleIndex)
    {
        const auto& reticle = page->staticReticles[static_cast<std::size_t>(reticleIndex)];
        if (!IsReticleVisibleInEditor(*page, reticle))
        {
            continue;
        }

        const float reticleDistance = ReticleHitDistancePixels(reticle, viewport, mousePosition);
        for (int primitiveIndex = 0; primitiveIndex < static_cast<int>(reticle.primitives.size()); ++primitiveIndex)
        {
            const auto& primitive = reticle.primitives[static_cast<std::size_t>(primitiveIndex)];
            if (primitive.id.empty() || !mfd::SupportsReticleClipPrimitive(primitive) || !primitive.style.visible)
            {
                continue;
            }

            const ReticleScreenBounds bounds = ComputePrimitiveScreenBounds(reticle, primitive, viewport);
            if (!bounds.valid)
            {
                continue;
            }

            float primitiveDistance = PrimitiveHitDistancePixels(reticle, primitive, viewport, mousePosition);
            const bool mouseInsideBounds =
                mousePosition.x >= bounds.min.x - 8.0f && mousePosition.x <= bounds.max.x + 8.0f &&
                mousePosition.y >= bounds.min.y - 8.0f && mousePosition.y <= bounds.max.y + 8.0f;
            if (mouseInsideBounds)
            {
                primitiveDistance = std::min(primitiveDistance, 3.0f);
            }

            if (!mouseInsideBounds && primitiveDistance > 10.0f)
            {
                continue;
            }

            hits.push_back(PageClipPrimitiveHit {
                reticleIndex,
                primitiveIndex,
                primitiveDistance,
                reticleDistance});
        }
    }

    std::sort(hits.begin(),
              hits.end(),
              [](const PageClipPrimitiveHit& lhs, const PageClipPrimitiveHit& rhs)
              {
                  if (std::abs(lhs.primitiveDistance - rhs.primitiveDistance) > 0.25f)
                  {
                      return lhs.primitiveDistance < rhs.primitiveDistance;
                  }
                  if (std::abs(lhs.reticleDistance - rhs.reticleDistance) > 0.25f)
                  {
                      return lhs.reticleDistance < rhs.reticleDistance;
                  }
                  if (lhs.reticleIndex != rhs.reticleIndex)
                  {
                      return lhs.reticleIndex > rhs.reticleIndex;
                  }
                  return lhs.primitiveIndex > rhs.primitiveIndex;
              });

    std::vector<PageClipTarget> targets;
    targets.reserve(hits.size());
    for (const PageClipPrimitiveHit& hit : hits)
    {
        targets.push_back(PageClipTarget {hit.reticleIndex, hit.primitiveIndex});
    }
    return targets;
}

std::optional<EditorApplication::PageClipTarget> EditorApplication::FindNearestPageClipPrimitive(
    const ViewportState& viewport,
    const ImVec2 mousePosition) const
{
    const std::vector<PageClipTarget> targets = CollectPageClipTargetsAt(viewport, mousePosition);
    return targets.empty() ? std::nullopt : std::optional<PageClipTarget> {targets.front()};
}

std::optional<int> EditorApplication::FindNearestLibraryPrimitive(const ViewportState& viewport,
                                                                  const ImVec2 mousePosition) const
{
    const mfd::ReticleGroup* reticle = SelectedLibraryReticle();
    if (reticle == nullptr)
    {
        return std::nullopt;
    }

    float bestDistance = 32.0f;
    float bestArea = std::numeric_limits<float>::max();
    std::optional<int> bestIndex;

    for (int primitiveIndex = 0; primitiveIndex < static_cast<int>(reticle->primitives.size()); ++primitiveIndex)
    {
        const mfd::Primitive& primitive = reticle->primitives[static_cast<std::size_t>(primitiveIndex)];
        const ReticleScreenBounds bounds = ComputePrimitiveScreenBounds(*reticle, primitive, viewport);
        if (!bounds.valid)
        {
            continue;
        }

        float distance = PrimitiveHitDistancePixels(*reticle, primitive, viewport, mousePosition);
        if (mousePosition.x >= bounds.min.x - 8.0f && mousePosition.x <= bounds.max.x + 8.0f &&
            mousePosition.y >= bounds.min.y - 8.0f && mousePosition.y <= bounds.max.y + 8.0f)
        {
            distance = std::min(distance, 3.0f);
        }

        const float area = std::max(1.0f, (bounds.max.x - bounds.min.x) * (bounds.max.y - bounds.min.y));
        if (distance < bestDistance - 0.25f ||
            (std::abs(distance - bestDistance) <= 0.25f && area < bestArea))
        {
            bestDistance = distance;
            bestArea = area;
            bestIndex = primitiveIndex;
        }
    }

    return bestIndex;
}

void EditorApplication::ApplyMouseTransform(const ViewportState& viewport)
{
    mfd::PageDefinition* page = ActivePage();
    if (interactionState_.mode == InteractionMode::PanPage)
    {
        const float scale = viewport.LogicalScale();
        if (!viewport.valid || scale <= 0.0f)
        {
            interactionState_.mode = InteractionMode::None;
            interactionState_.reticleIndices.clear();
            interactionState_.startReticleTransforms.clear();
            return;
        }

        mfd::PageViewState* targetView = nullptr;
        if (documentState_.selection.kind == SelectionKind::LibraryReticle || documentState_.selection.kind == SelectionKind::LibraryPrimitive)
        {
            targetView = &layoutState_.libraryPreviewView;
        }
        else
        {
            targetView = &layoutState_.pagePreviewView;
        }

        const float zoom = mfd::SanitizeZoom(targetView->zoom);
        const ImVec2 mouseDelta = ImGui::GetIO().MouseDelta;
        targetView->center.x -= mouseDelta.x / (scale * zoom);
        targetView->center.y += mouseDelta.y / (scale * zoom);
        return;
    }

    if (interactionState_.mode == InteractionMode::ResizeContainer)
    {
        mfd::api1::ContainerDefinition* container =
            page == nullptr ? nullptr : mfd::api1::FindContainer(page->containers, interactionState_.containerId);
        if (container == nullptr)
        {
            CancelPreviewInteraction();
            return;
        }
        const auto factor = interactionState_.resizeGesture.ScaleAt(
            ImGui::GetMousePos(), ImGui::GetIO().MouseDragThreshold);
        if (!factor)
        {
            return;
        }
        const mfd::api1::ContainerGizmoAdapter gizmo;
        const mfd::api1::ContainerRect nextGeometry = gizmo.ResizeAroundCenter(
            interactionState_.startContainerGeometry, container->minimumSize, *factor, container->sizeMode);
        if (!editor::app::ContainerGeometryChanged(container->geometry, nextGeometry))
        {
            return;
        }
        RecordTransformUndoOnce();
        container->geometry = nextGeometry;
        InvalidateFocusedLevel1StudioLayout();
        return;
    }

    mfd::ReticleGroup* reticle = nullptr;
    mfd::Transform2D* reticleTransform = nullptr;
    if (documentState_.selection.kind == SelectionKind::PageTitle)
    {
        mfd::PageTitleDisplayDefinition* titleDisplay = SelectedPageTitleDisplay();
        if (titleDisplay == nullptr)
        {
            interactionState_.mode = InteractionMode::None;
            interactionState_.reticleIndex = -1;
            interactionState_.reticleIndices.clear();
            interactionState_.startReticleTransforms.clear();
            return;
        }

        reticleTransform = &titleDisplay->transform;
    }
    else if (documentState_.selection.kind == SelectionKind::PageStrobe)
    {
        if (page == nullptr)
        {
            interactionState_.mode = InteractionMode::None;
            interactionState_.reticleIndex = -1;
            interactionState_.reticleIndices.clear();
            interactionState_.startReticleTransforms.clear();
            return;
        }

        reticle = SelectedPageStrobeReticle();
        if (reticle == nullptr)
        {
            interactionState_.mode = InteractionMode::None;
            interactionState_.reticleIndex = -1;
            interactionState_.reticleIndices.clear();
            interactionState_.startReticleTransforms.clear();
            return;
        }
        reticleTransform = &reticle->transform;
    }
    else
    {
        if (interactionState_.reticleIndex < 0)
        {
            return;
        }

        if (page == nullptr || interactionState_.reticleIndex >= static_cast<int>(page->staticReticles.size()))
        {
            interactionState_.mode = InteractionMode::None;
            interactionState_.reticleIndex = -1;
            interactionState_.reticleIndices.clear();
            interactionState_.startReticleTransforms.clear();
            return;
        }

        reticle = &page->staticReticles[static_cast<std::size_t>(interactionState_.reticleIndex)];
        reticleTransform = &reticle->transform;
    }

    const mfd::Vec2 mouseLogical = viewport.ToLogical(ImGui::GetMousePos());
    bool previewContentChanged = false;

    switch (interactionState_.mode)
    {
    case InteractionMode::PanPage:
        break;

    case InteractionMode::MoveReticle:
    {
        const bool snapToGrid = layoutState_.pagePreviewViewOptions.snapToGrid;
        const float gridStep = SharedGridStepLogical(layoutState_.pagePreviewViewOptions);
        const mfd::Vec2 translationDelta = mouseLogical - interactionState_.startMouseLogical;
        if (!interactionState_.reticleIndices.empty() &&
            interactionState_.reticleIndices.size() == interactionState_.startReticleTransforms.size())
        {
            // Snap the shared delta so a multi-selection keeps its relative layout while moving in
            // grid increments.
            const mfd::Vec2 appliedDelta =
                snapToGrid ? editor::app::SnapToGrid(translationDelta, gridStep) : translationDelta;
            for (std::size_t index = 0; index < interactionState_.reticleIndices.size(); ++index)
            {
                const int movedReticleIndex = interactionState_.reticleIndices[index];
                if (movedReticleIndex < 0 || movedReticleIndex >= static_cast<int>(page->staticReticles.size()))
                {
                    continue;
                }

                auto& movedReticle = page->staticReticles[static_cast<std::size_t>(movedReticleIndex)];
                if (!IsReticleVisibleInEditor(*page, movedReticle)) continue;
                mfd::Transform2D nextTransform = interactionState_.startReticleTransforms[index];
                nextTransform.position = nextTransform.position + appliedDelta;
                mfd::Transform2D& currentTransform = movedReticle.transform;
                if (currentTransform.position.x == nextTransform.position.x &&
                    currentTransform.position.y == nextTransform.position.y) continue;
                RecordTransformUndoOnce();
                previewContentChanged = true;
                currentTransform = nextTransform;
            }
        }
        else
        {
            mfd::Vec2 nextPosition = interactionState_.startTransform.position + translationDelta;
            if (snapToGrid)
            {
                nextPosition = editor::app::SnapToGrid(nextPosition, gridStep);
            }
            previewContentChanged = reticleTransform->position.x != nextPosition.x ||
                                    reticleTransform->position.y != nextPosition.y;
            if (previewContentChanged) RecordTransformUndoOnce();
            reticleTransform->position = nextPosition;
        }
        break;
    }

    case InteractionMode::RotateReticle:
    {
        const mfd::Vec2 interactionPivotLogical =
            mfd::ApplyTransform(interactionState_.startReticleVisualCenterLocal, interactionState_.startTransform);
        const float currentAngle =
            std::atan2(mouseLogical.y - interactionPivotLogical.y,
                       mouseLogical.x - interactionPivotLogical.x) *
            180.0f / 3.14159265f;
        const float nextRotationDegrees =
            interactionState_.startTransform.rotationDegrees + (currentAngle - interactionState_.startAngleDegrees);
        const mfd::Transform2D nextTransform = BuildTransformKeepingLocalPointWorldPosition(
            interactionState_.startTransform,
            interactionState_.startReticleVisualCenterLocal,
            nextRotationDegrees,
            interactionState_.startTransform.scale);
        previewContentChanged = reticleTransform->position.x != nextTransform.position.x ||
                                reticleTransform->position.y != nextTransform.position.y ||
                                reticleTransform->rotationDegrees != nextTransform.rotationDegrees;
        if (previewContentChanged) RecordTransformUndoOnce();
        *reticleTransform = nextTransform;
        break;
    }

    case InteractionMode::ScaleReticle:
    {
        const auto factor = interactionState_.resizeGesture.ScaleAt(
            ImGui::GetMousePos(), ImGui::GetIO().MouseDragThreshold);
        if (!factor)
        {
            break;
        }
        const mfd::Transform2D& start = interactionState_.startTransform;
        mfd::Transform2D nextTransform = start;
        if (factor.value() != 1.0f)
        {
            const mfd::Vec2 scale {
                std::max(0.05f, start.scale.x * factor.value()),
                std::max(0.05f, start.scale.y * factor.value())};
            nextTransform = BuildTransformKeepingLocalPointWorldPosition(
                start, interactionState_.startReticleVisualCenterLocal, start.rotationDegrees, scale);
        }
        previewContentChanged = reticleTransform->position.x != nextTransform.position.x ||
                                reticleTransform->position.y != nextTransform.position.y ||
                                reticleTransform->scale.x != nextTransform.scale.x ||
                                reticleTransform->scale.y != nextTransform.scale.y;
        if (previewContentChanged)
        {
            RecordTransformUndoOnce();
            *reticleTransform = nextTransform;
        }
        break;
    }

    case InteractionMode::ResizeContainer:
        break;

    case InteractionMode::None:
        break;
    }

    if (documentState_.selection.kind == SelectionKind::PageReticle && previewContentChanged)
    {
        InvalidateLayerPreviewThumbnails();
    }
}

void EditorApplication::DrawPopups()
{
    using editor::tutorial::TutorialStepId;

    if (workflowState_.recoveryPromptPending && !ImGui::IsPopupOpen("Recover session##recovery"))
    {
        ImGui::OpenPopup("Recover session##recovery");
    }
    if (ImGui::BeginPopupModal("Recover session##recovery", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    {
        ImGui::TextUnformatted("Unsaved work from a previous session was found.");
        DisabledTextWrapped("Recover it, or discard the recovery snapshot.");
        ImGui::Separator();
        if (AccentButton("Recover"))
        {
            workflowState_.recoveryPromptPending = false;
            ImGui::CloseCurrentPopup();
            RecoverPreviousSession();
        }
        ImGui::SameLine();
        if (ImGui::Button("Discard"))
        {
            workflowState_.recoveryPromptPending = false;
            ClearRecoverySnapshot();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    if (workflowState_.unsavedExitRequested && !ImGui::IsPopupOpen("Unsaved changes##exit"))
    {
        ImGui::OpenPopup("Unsaved changes##exit");
    }
    if (ImGui::BeginPopupModal("Unsaved changes##exit", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    {
        ImGui::TextUnformatted("This window has unsaved changes.");
        DisabledTextWrapped("Save and quit, discard the changes, or cancel to continue editing.");
        ImGui::Separator();
        if (AccentButton("Save and quit"))
        {
            if (SaveAll())
            {
                workflowState_.unsavedExitRequested = false;
                workflowState_.exitConfirmed = true;
                ImGui::CloseCurrentPopup();
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Quit without saving"))
        {
            workflowState_.unsavedExitRequested = false;
            workflowState_.exitConfirmed = true;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
        {
            workflowState_.unsavedExitRequested = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    if (workflowState_.reloadConfirmRequested && !ImGui::IsPopupOpen("Unsaved changes##reload"))
    {
        ImGui::OpenPopup("Unsaved changes##reload");
    }
    if (ImGui::BeginPopupModal("Unsaved changes##reload", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    {
        ImGui::TextUnformatted("Reloading discards unsaved editor changes.");
        ImGui::Separator();
        if (AccentButton("Save and reload"))
        {
            const bool saved = SaveAll();
            workflowState_.reloadConfirmRequested = false;
            ImGui::CloseCurrentPopup();
            if (saved)
            {
                LoadWindowConfiguration(documentState_.windowFile);
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Discard and reload"))
        {
            workflowState_.reloadConfirmRequested = false;
            ImGui::CloseCurrentPopup();
            LoadWindowConfiguration(documentState_.windowFile);
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel"))
        {
            workflowState_.reloadConfirmRequested = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    if (workflowState_.externalReloadPromptPending && !ImGui::IsPopupOpen("Files changed##external"))
    {
        ImGui::OpenPopup("Files changed##external");
    }
    if (ImGui::BeginPopupModal("Files changed##external", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    {
        ImGui::TextUnformatted("Authored files were changed, removed, or renamed on disk outside the editor.");
        ImGui::TextDisabled(workflowState_.documentDirty
                                ? "Reloading discards your unsaved editor changes."
                                : "Reload to pick up the external changes.");
        ImGui::Separator();
        if (AccentButton("Reload from disk"))
        {
            workflowState_.externalReloadPromptPending = false;
            ImGui::CloseCurrentPopup();
            LoadWindowConfiguration(documentState_.windowFile);
        }
        ImGui::SameLine();
        if (ImGui::Button("Keep editing"))
        {
            workflowState_.externalReloadPromptPending = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    if (workflowState_.showNewPagePopup)
    {
        ImGui::OpenPopup("Create new page");
        workflowState_.showNewPagePopup = false;
    }
    if (workflowState_.showNewWindowPopup)
    {
        ImGui::OpenPopup("Create new window");
        workflowState_.showNewWindowPopup = false;
    }
    if (workflowState_.showNewLibraryReticlePopup)
    {
        ImGui::OpenPopup("Create new library reticle");
        workflowState_.showNewLibraryReticlePopup = false;
    }

    if (workflowState_.showDuplicateLibraryReticlePopup)
    {
        ImGui::OpenPopup("Duplicate library reticle");
        workflowState_.showDuplicateLibraryReticlePopup = false;
    }

    if (workflowState_.pageImportPopup.openRequested)
    {
        ImGui::OpenPopup("Import page");
        workflowState_.pageImportPopup.openRequested = false;
    }

    if (workflowState_.pageRenamePopup.openRequested)
    {
        ImGui::OpenPopup("Rename page globally");
        workflowState_.pageRenamePopup.openRequested = false;
    }

    if (workflowState_.reticleRenamePopup.openRequested)
    {
        ImGui::OpenPopup("Rename reticle globally");
        workflowState_.reticleRenamePopup.openRequested = false;
    }

    if (workflowState_.containerRenamePopup.openRequested)
    {
        ImGui::OpenPopup("Rename container");
        workflowState_.containerRenamePopup.openRequested = false;
    }

    if (workflowState_.reticleExtractionPopup.openRequested)
    {
        ImGui::OpenPopup("Extract as reticle");
        workflowState_.reticleExtractionPopup.openRequested = false;
    }

    if (workflowState_.designExportPopup.openRequested)
    {
        ImGui::OpenPopup("Export design");
        workflowState_.designExportPopup.openRequested = false;
    }

    if (workflowState_.pageManagementPopup.openRequested)
    {
        ImGui::OpenPopup("Manage page");
        workflowState_.pageManagementPopup.openRequested = false;
    }

    if (tutorial_->ConsumeResumePopupRequest())
    {
        ImGui::OpenPopup("Tutorial progress");
    }

    if (ImGui::BeginPopupModal("Tutorial progress", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    {
        ImGui::TextWrapped("A tutorial progress snapshot already exists. Continue where you stopped or restart from scratch?");
        if (AccentButton("Continue"))
        {
            tutorial_->ResumeFromSavedProgress();
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Restart from scratch"))
        {
            tutorial_->RestartFromScratch();
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel"))
        {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    if (ImGui::BeginPopupModal("Create new window", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    {
        ImGui::TextDisabled("Window file and runtime parameters");
        ImGui::InputText("Window file", workflowState_.newWindowDraft.windowFile.data(), workflowState_.newWindowDraft.windowFile.size());
        ImGui::SameLine();
        if (IconButton("##browse_new_window_file", EditorIcon::Search, "Choose the new window JSON path with the native Windows file picker."))
        {
            BrowseNewWindowFile();
        }
        ImGui::InputText("Window title", workflowState_.newWindowDraft.title.data(), workflowState_.newWindowDraft.title.size());
        const bool newLevel1 = workflowState_.newWindowDraft.apiLevel == mfd::ApiLevel::Level1;
        if (ImGui::BeginCombo("API LEVEL", newLevel1 ? u8"1 \u2014 Containers + Widgets" : u8"0 \u2014 Legacy"))
        {
            if (ImGui::Selectable(u8"0 \u2014 Legacy", !newLevel1))
            {
                workflowState_.newWindowDraft.apiLevel = mfd::ApiLevel::Legacy;
            }
            if (ImGui::Selectable(u8"1 \u2014 Containers + Widgets", newLevel1))
            {
                workflowState_.newWindowDraft.apiLevel = mfd::ApiLevel::Level1;
            }
            ImGui::EndCombo();
        }
        ShowItemTooltip("LEVEL 1 enables optional nested containers when both extension DLLs are available.");
        int windowSize[2] {workflowState_.newWindowDraft.width, workflowState_.newWindowDraft.height};
        if (ImGui::InputInt2("Size (px)", windowSize))
        {
            workflowState_.newWindowDraft.width =
                std::clamp(windowSize[0], 1, mfd::runtime_validation::kMaxWindowExtent);
            workflowState_.newWindowDraft.height =
                std::clamp(windowSize[1], 1, mfd::runtime_validation::kMaxWindowExtent);
        }
        int windowPosition[2] {workflowState_.newWindowDraft.positionX, workflowState_.newWindowDraft.positionY};
        if (ImGui::InputInt2("Position (px)", windowPosition))
        {
            workflowState_.newWindowDraft.positionX = windowPosition[0];
            workflowState_.newWindowDraft.positionY = windowPosition[1];
        }
        ImGui::InputText("Font file (optional)", workflowState_.newWindowDraft.fontFile.data(), workflowState_.newWindowDraft.fontFile.size());
        ImGui::SameLine();
        if (IconButton("##browse_new_window_font", EditorIcon::Search, "Choose an existing .ttf or .otf font file with the native Windows file picker."))
        {
            BrowseNewWindowFontFile();
        }
        ImGui::InputText("Reticle library folder", workflowState_.newWindowDraft.reticleLibraryFolder.data(), workflowState_.newWindowDraft.reticleLibraryFolder.size());
        ImGui::SameLine();
        if (IconButton("##browse_new_window_reticle_folder", EditorIcon::Search, "Choose where new reticle template JSON files should be saved with the native Windows folder picker."))
        {
            BrowseNewWindowReticleLibraryFolder();
        }

        ImGui::SeparatorText("Commands UDP (incoming)");
        ImGui::Checkbox("Expose command UDP", &workflowState_.newWindowDraft.commandUdpExposed);
        if (workflowState_.newWindowDraft.commandUdpExposed)
        {
            ImGui::Checkbox("Enable command UDP", &workflowState_.newWindowDraft.commandUdpEnabled);
            ImGui::InputText("Command address", workflowState_.newWindowDraft.commandAddress.data(), workflowState_.newWindowDraft.commandAddress.size());
            ImGui::InputInt("Command port", &workflowState_.newWindowDraft.commandPort);
            if (ImGui::InputInt("Command max packet", &workflowState_.newWindowDraft.commandMaxPacketSize))
            {
                workflowState_.newWindowDraft.commandMaxPacketSize = std::clamp(
                    workflowState_.newWindowDraft.commandMaxPacketSize,
                    static_cast<int>(mfd::kUdpMinPayloadBytes),
                    static_cast<int>(mfd::kUdpMaxPayloadBytes));
            }
        }

        ImGui::SeparatorText("Feedback UDP (outgoing)");
        ImGui::Checkbox("Expose feedback UDP", &workflowState_.newWindowDraft.feedbackUdpExposed);
        if (workflowState_.newWindowDraft.feedbackUdpExposed)
        {
            ImGui::Checkbox("Enable feedback UDP", &workflowState_.newWindowDraft.feedbackUdpEnabled);
            ImGui::InputText("Feedback address", workflowState_.newWindowDraft.feedbackAddress.data(), workflowState_.newWindowDraft.feedbackAddress.size());
            ImGui::InputInt("Feedback port", &workflowState_.newWindowDraft.feedbackPort);
            if (ImGui::InputInt("Feedback max packet", &workflowState_.newWindowDraft.feedbackMaxPacketSize))
            {
                workflowState_.newWindowDraft.feedbackMaxPacketSize = std::clamp(
                    workflowState_.newWindowDraft.feedbackMaxPacketSize,
                    static_cast<int>(mfd::kUdpMinPayloadBytes),
                    static_cast<int>(mfd::kUdpMaxPayloadBytes));
            }
            if (ImGui::DragFloat("Fast interval",
                                 &workflowState_.newWindowDraft.feedbackFastIntervalSeconds,
                                 0.001f,
                                 0.001f,
                                 10.0f,
                                 "%.3f s"))
            {
                workflowState_.newWindowDraft.feedbackFastIntervalSeconds =
                    ClampFeedbackFastIntervalSeconds(workflowState_.newWindowDraft.feedbackFastIntervalSeconds);
                workflowState_.newWindowDraft.feedbackHeartbeatIntervalSeconds =
                    ClampFeedbackHeartbeatIntervalSeconds(
                        workflowState_.newWindowDraft.feedbackHeartbeatIntervalSeconds,
                        workflowState_.newWindowDraft.feedbackFastIntervalSeconds);
            }
            ShowItemTooltip("Minimum cadence used when the active-page feedback state changes.");
            if (ImGui::DragFloat("Heartbeat interval",
                                 &workflowState_.newWindowDraft.feedbackHeartbeatIntervalSeconds,
                                 0.001f,
                                 workflowState_.newWindowDraft.feedbackFastIntervalSeconds,
                                 10.0f,
                                 "%.3f s"))
            {
                workflowState_.newWindowDraft.feedbackFastIntervalSeconds =
                    ClampFeedbackFastIntervalSeconds(workflowState_.newWindowDraft.feedbackFastIntervalSeconds);
                workflowState_.newWindowDraft.feedbackHeartbeatIntervalSeconds =
                    ClampFeedbackHeartbeatIntervalSeconds(
                        workflowState_.newWindowDraft.feedbackHeartbeatIntervalSeconds,
                        workflowState_.newWindowDraft.feedbackFastIntervalSeconds);
            }
            ShowItemTooltip("Minimum cadence used for unchanged active-page heartbeat snapshots.");
        }

        ImGui::SeparatorText("Initial content");
        ImGui::Checkbox("Create one initial page", &workflowState_.newWindowDraft.createInitialPage);
        if (workflowState_.newWindowDraft.createInitialPage)
        {
            ImGui::InputText("First page name", workflowState_.newWindowDraft.firstPageName.data(), workflowState_.newWindowDraft.firstPageName.size());
            ImGui::InputText("First page title", workflowState_.newWindowDraft.firstPageTitle.data(), workflowState_.newWindowDraft.firstPageTitle.size());
            ImGui::InputText("First page file", workflowState_.newWindowDraft.firstPageFile.data(), workflowState_.newWindowDraft.firstPageFile.size());
            ImGui::SameLine();
            if (IconButton("##browse_new_window_first_page", EditorIcon::Search, "Choose the first page JSON path with the native Windows file picker."))
            {
                BrowseNewWindowFirstPageFile();
            }
            editor::ui::DrawColorPicker("First page background", &workflowState_.newWindowDraft.firstPageBackground.x);
        }

        DisabledTextWrapped("Use the repo source assets folders, not the staged runtime copy under _Exec.");

        if (AccentButton("Create window"))
        {
            const bool tutorialCreateMatched = tutorial_->MatchesTarget("popup_window_create");
            if (CreateNewWindow())
            {
                if (tutorialCreateMatched)
                {
                    tutorial_->CompleteStep();
                }
                ImGui::CloseCurrentPopup();
            }
        }
        ShowItemTooltip("Build a new in-memory window definition, optionally with one page, then use Save to write JSON files.");
        tutorial_->DrawHalo(
            "popup_window_create",
            "Click Create window",
            "Commit the tutorial window using the prefilled authoring values shown in this dialog.");
        ImGui::SameLine();
        if (ImGui::Button("Cancel"))
        {
            if (tutorial_->IsStep(static_cast<int>(TutorialStepId::CreateWindow)))
            {
                tutorial_->ResetPhase();
            }
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    if (ImGui::BeginPopupModal("Create new page", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    {
        ImGui::InputText("Page name", workflowState_.newPageDraft.name.data(), workflowState_.newPageDraft.name.size());
        ShowItemTooltip("Internal page id used in JSON, generated file names and API references.");
        ImGui::InputText("Title", workflowState_.newPageDraft.title.data(), workflowState_.newPageDraft.title.size());
        ShowItemTooltip("Optional human-readable title shown in the editor and runtime UI.");
        ImGui::InputText("File", workflowState_.newPageDraft.fileName.data(), workflowState_.newPageDraft.fileName.size());
        ShowItemTooltip("JSON file path written for this page. The .json extension is added automatically when missing.");
        ImGui::SameLine();
        if (IconButton("##browse_new_page_file", EditorIcon::Search, "Choose the page JSON path with the native Windows file picker."))
        {
            BrowseNewPageFile();
        }
        editor::ui::DrawColorPicker("Background", &workflowState_.newPageDraft.background.x);
        ShowItemTooltip("Initial page background color.");
        DisabledTextWrapped("Use the repo source assets folders, not the staged runtime copy under _Exec.");

        if (AccentButton("Create page"))
        {
            const bool tutorialCreateMatched = tutorial_->MatchesTarget("popup_page_create");
            if (CreateNewPage())
            {
                if (tutorialCreateMatched)
                {
                    tutorial_->CompleteStep();
                }
                ImGui::CloseCurrentPopup();
            }
        }
        ShowItemTooltip("Create the new page and add it to the current window.");
        tutorial_->DrawHalo(
            "popup_page_create",
            "Click Create page",
            "Commit the tutorial page so the walkthrough can move to the next authoring action.");
        ImGui::SameLine();
        if (ImGui::Button("Cancel"))
        {
            if (tutorial_->IsStep(static_cast<int>(TutorialStepId::CreatePage1)) ||
                tutorial_->IsStep(static_cast<int>(TutorialStepId::CreatePage2)))
            {
                tutorial_->ResetPhase();
            }
            ImGui::CloseCurrentPopup();
        }
        ShowItemTooltip("Close this dialog without creating a page.");
        ImGui::EndPopup();
    }

    DrawPageImportPopup();
    DrawPageRenamePopup();
    DrawReticleRenamePopup();
    DrawContainerRenamePopup();
    DrawReticleExtractionPopup();
    DrawDesignExportPopup();
    DrawPageManagementPopup();

    if (ImGui::BeginPopupModal("Create new library reticle", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    {
        ImGui::InputText("Reticle id", workflowState_.newLibraryReticleDraft.id.data(), workflowState_.newLibraryReticleDraft.id.size());
        ShowItemTooltip("Template id used by the shared reticle library.");
        if (ImGui::BeginCombo("Primitive", PrimitiveTypeLabel(kPrimitiveTypes[static_cast<std::size_t>(workflowState_.newLibraryReticleDraft.primitiveTypeIndex)]).c_str()))
        {
            for (int index = 0; index < static_cast<int>(kPrimitiveTypes.size()); ++index)
            {
                const bool selected = workflowState_.newLibraryReticleDraft.primitiveTypeIndex == index;
                if (ImGui::Selectable(PrimitiveTypeLabel(kPrimitiveTypes[static_cast<std::size_t>(index)]).c_str(), selected))
                {
                    workflowState_.newLibraryReticleDraft.primitiveTypeIndex = index;
                }
            }
            ImGui::EndCombo();
        }
        ShowItemTooltip("Choose the first primitive that will seed the new reticle template.");

        if (AccentButton("Create reticle"))
        {
            const bool tutorialCreateMatched = tutorial_->MatchesTarget("popup_reticle_create");
            if (CreateNewLibraryReticleFromPrimitive())
            {
                if (tutorialCreateMatched)
                {
                    if (tutorial_->ShouldAdvanceReticleCreatePhase())
                    {
                        tutorial_->AdvancePhase();
                    }
                    else
                    {
                        tutorial_->CompleteStep();
                    }
                }
                ImGui::CloseCurrentPopup();
            }
        }
        ShowItemTooltip("Create the new library reticle and open it in the reticle studio.");
        tutorial_->DrawHalo(
            "popup_reticle_create",
            "Click Create reticle",
            "Create the tutorial template currently prepared in this dialog.");
        ImGui::SameLine();
        if (ImGui::Button("Cancel"))
        {
            if (tutorial_->ShouldResetReticleCreatePopupOnCancel())
            {
                tutorial_->ResetPhase();
            }
            ImGui::CloseCurrentPopup();
        }
        ShowItemTooltip("Close this dialog without creating a reticle.");
        ImGui::EndPopup();
    }

    if (ImGui::BeginPopupModal("Duplicate library reticle", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    {
        auto& draft = workflowState_.duplicateLibraryReticleDraft;
        if (draft.refocus)
        {
            ImGui::SetKeyboardFocusHere();
            draft.refocus = false;
        }
        if (ImGui::InputText("New reticle id", draft.id.data(), draft.id.size()))
        {
            draft.error.clear();
        }
        ShowItemTooltip("New template id for the duplicated library reticle.");
        if (AccentButton("Duplicate"))
        {
            if (DuplicateSelectedLibraryReticle())
            {
                ImGui::CloseCurrentPopup();
            }
            else
            {
                draft.error = workflowState_.statusMessage;
                draft.refocus = true;
            }
        }
        ShowItemTooltip("Create a full copy of the selected library reticle under the new id.");
        ImGui::SameLine();
        if (ImGui::Button("Cancel"))
        {
            ImGui::CloseCurrentPopup();
        }
        ShowItemTooltip("Close this dialog without duplicating the reticle.");
        if (!draft.error.empty())
        {
            ImGui::TextWrapped("%s", draft.error.c_str());
        }
        ImGui::EndPopup();
    }
}

void EditorApplication::SeedNewWindowAssetDraftPaths()
{
    workflowState_.newWindowDraft.apiLevel = mfd::ApiLevel::Legacy;

    const std::filesystem::path windowFile = std::filesystem::path(workflowState_.newWindowDraft.windowFile.data()).lexically_normal();
    if (windowFile.empty() || !windowFile.is_absolute() || editor::EditorAssetPathService::IsExecStagingPath(windowFile))
    {
        CopyTextBuffer(workflowState_.newWindowDraft.windowFile, documentState_.assetPaths.DefaultAssetPath("examples/demo/assets/windows/new_window.json").string());
    }

    const std::filesystem::path resolvedWindowFile = std::filesystem::path(workflowState_.newWindowDraft.windowFile.data()).lexically_normal();
    const std::filesystem::path reticleFolder = std::filesystem::path(workflowState_.newWindowDraft.reticleLibraryFolder.data()).lexically_normal();
    if (reticleFolder.empty() || !reticleFolder.is_absolute() || editor::EditorAssetPathService::IsExecStagingPath(reticleFolder))
    {
        CopyTextBuffer(workflowState_.newWindowDraft.reticleLibraryFolder, documentState_.assetPaths.DefaultSiblingAssetFile(resolvedWindowFile, "reticles", "").string());
    }

    const std::filesystem::path firstPageFile = std::filesystem::path(workflowState_.newWindowDraft.firstPageFile.data()).lexically_normal();
    if (firstPageFile.empty() || !firstPageFile.is_absolute() || editor::EditorAssetPathService::IsExecStagingPath(firstPageFile))
    {
        CopyTextBuffer(workflowState_.newWindowDraft.firstPageFile, documentState_.assetPaths.DefaultSiblingAssetFile(resolvedWindowFile, "pages", "page1.json").string());
    }
}

void EditorApplication::SeedNewPageAssetDraftPath()
{
    const std::filesystem::path pageFile = std::filesystem::path(workflowState_.newPageDraft.fileName.data()).lexically_normal();
    if (!pageFile.empty() && pageFile.is_absolute() && !editor::EditorAssetPathService::IsExecStagingPath(pageFile))
    {
        return;
    }

    const std::filesystem::path windowFile = documentState_.loaded.window.sourceFile.empty()
                                                 ? documentState_.assetPaths.DefaultAssetPath("examples/demo/assets/windows/new_window.json")
                                                 : documentState_.loaded.window.sourceFile;
    const std::filesystem::path defaultFileName =
        editor::EditorAssetPathService::JsonFileNameOrFallback(pageFile, "new_page.json");
    CopyTextBuffer(workflowState_.newPageDraft.fileName, documentState_.assetPaths.DefaultSiblingAssetFile(windowFile, "pages", defaultFileName.string()).string());
}

bool EditorApplication::CreatePageReticleInstanceFromTemplate(const std::string_view templateId, const mfd::Vec2 position)
{
    mfd::PageDefinition* page = ActivePage();
    if (page == nullptr)
    {
        RebuildStatus("Select a page before dropping a library reticle.", true);
        return false;
    }

    const auto iterator = documentState_.loaded.document.reticleLibrary.find(std::string(templateId));
    if (iterator == documentState_.loaded.document.reticleLibrary.end())
    {
        RebuildStatus("Unknown library reticle: " + std::string(templateId), true);
        return false;
    }

    PushUndoSnapshot();

    const std::string instanceId = MakeUniquePageReticleId(*page, templateId);
    mfd::ReticleGroup instance = mfd::InstantiateReticle(
        iterator->second,
        instanceId,
        mfd::Transform2D {position, 0.0f, {1.0f, 1.0f}},
        {});
    instance.visible = true;
    if (page->name == "Page1" && templateId == kTutorialAircraftTemplateId)
    {
        // Keep the tutorial ownship reference above the circle mask and tracks.
        instance.drawOnTop = true;
    }
    instance.layerId = ActiveInsertionLayerId(*page);

    const LogicalBounds localBounds = ComputeReticleLocalBounds(instance);
    if (localBounds.valid)
    {
        const float width = std::max(0.001f, localBounds.max.x - localBounds.min.x);
        const float height = std::max(0.001f, localBounds.max.y - localBounds.min.y);
        const float maxDimension = std::max(width * std::abs(instance.transform.scale.x),
                                            height * std::abs(instance.transform.scale.y));
        if (maxDimension < 0.12f)
        {
            const float scaleFactor = std::clamp(0.12f / std::max(0.001f, maxDimension), 1.0f, 6.0f);
            instance.transform.scale.x = std::max(0.05f, instance.transform.scale.x * scaleFactor);
            instance.transform.scale.y = std::max(0.05f, instance.transform.scale.y * scaleFactor);
        }

        instance.transform.position =
            position - mfd::Rotate(mfd::Scale(localBounds.center, instance.transform.scale), instance.transform.rotationDegrees);
    }

    page->staticReticles.push_back(std::move(instance));
    SelectPageReticle(documentState_.selection.pageIndex, static_cast<int>(page->staticReticles.size()) - 1);
    RebuildStatus("Reticle '" + std::string(templateId) + "' dropped on page '" + page->name + "'.", false);
    return true;
}

mfd::PageStrobeDefinition EditorApplication::MakePageStrobeFromTemplate(
    const mfd::PageDefinition& page,
    const mfd::ReticleGroup& templ,
    const std::optional<mfd::PageStrobeDefinition>& previousStrobe,
    std::size_t* unmappedPrimitiveOverrideCount)
{
    if (unmappedPrimitiveOverrideCount != nullptr)
    {
        *unmappedPrimitiveOverrideCount = 0;
    }

    const std::string baseId =
        previousStrobe.has_value() && !previousStrobe->reticle.id.empty()
            ? previousStrobe->reticle.id
            : (templ.id.empty() ? std::string {"strobe"} : templ.id + "_strobe");

    mfd::PageStrobeDefinition strobe;
    const std::string baseName =
        previousStrobe.has_value() && !previousStrobe->name.empty()
            ? previousStrobe->name
            : (templ.id.empty() ? std::string {"Strobe"} : templ.id);
    strobe.name = MakeUniqueStrobeName(
        page,
        baseName,
        previousStrobe.has_value() ? std::string_view {previousStrobe->name} : std::string_view {});
    strobe.normalizedName = mfd::NormalizePageName(strobe.name);
    strobe.reticle = mfd::InstantiateReticle(
        templ,
        MakeUniquePageReticleId(
            page,
            baseId,
            {},
            previousStrobe.has_value() ? std::string_view {previousStrobe->reticle.id} : std::string_view {}));
    strobe.reticle.visible = true;
    strobe.reticle.drawOnTop = true;

    if (previousStrobe.has_value())
    {
        strobe.name = previousStrobe->name;
        strobe.normalizedName = previousStrobe->normalizedName;
        strobe.reticle.visible = previousStrobe->reticle.visible;
        strobe.reticle.transform = previousStrobe->reticle.transform;
        strobe.reticle.overrides = previousStrobe->reticle.overrides;
        strobe.reticle.blink = previousStrobe->reticle.blink;
        strobe.reticle.clipping = previousStrobe->reticle.clipping;
        strobe.capture = previousStrobe->capture;
        strobe.magnet = previousStrobe->magnet;
        const std::size_t unmappedCount = RemapStrobePrimitiveOverridesById(previousStrobe->reticle, &strobe.reticle);
        if (unmappedPrimitiveOverrideCount != nullptr)
        {
            *unmappedPrimitiveOverrideCount = unmappedCount;
        }
    }

    strobe.reticle.drawOnTop = true;

    return strobe;
}

std::string EditorApplication::MakeUniqueReticleId(const std::vector<mfd::ReticleGroup>& groups, const std::string_view baseId)
{
    std::string candidate = std::string(baseId);
    int suffix = 1;

    while (ReticleIdExistsExact(groups, candidate))
    {
        candidate = std::string(baseId) + "_" + std::to_string(suffix++);
    }

    return candidate;
}

std::string EditorApplication::MakeUniquePageReticleId(const mfd::PageDefinition& page,
                                                       const std::string_view baseId,
                                                       const std::string_view excludedReticleId,
                                                       const std::string_view excludedStrobeId)
{
    return editor::detail::MakeUniquePageReticleInstanceId(page, baseId, excludedReticleId, excludedStrobeId);
}

std::string EditorApplication::MakeUniqueStrobeName(const mfd::PageDefinition& page,
                                                    const std::string_view baseName,
                                                    const std::string_view excludedStrobeName)
{
    const std::string stableBase =
        NormalizeEditorIdentifier(baseName).empty() ? std::string {"Strobe"} : std::string(baseName);
    std::string candidate = stableBase;
    int suffix = 2;
    const std::string excludedNormalizedName = NormalizeEditorIdentifier(excludedStrobeName);

    while (std::any_of(page.strobes.begin(),
                       page.strobes.end(),
                       [&candidate, &excludedNormalizedName](const mfd::PageStrobeDefinition& strobe)
                       {
                           const std::string normalizedStrobeName = NormalizeEditorIdentifier(strobe.name);
                           if (normalizedStrobeName.empty())
                           {
                               return false;
                           }

                           if (!excludedNormalizedName.empty() && normalizedStrobeName == excludedNormalizedName)
                           {
                               return false;
                           }

                           return normalizedStrobeName == NormalizeEditorIdentifier(candidate);
                       }))
    {
        candidate = stableBase + "_" + std::to_string(suffix++);
    }

    return candidate;
}

std::string EditorApplication::MakeUniqueLibraryReticleId(const std::string_view baseId) const
{
    return editor::detail::MakeUniqueLibraryReticleId(documentState_.loaded.document.reticleLibrary, baseId);
}

std::string EditorApplication::MakeUniqueLayerId(const mfd::PageDefinition& page, const std::string_view baseId)
{
    std::string candidate = baseId.empty() ? std::string {"layer"} : std::string(baseId);
    int suffix = 2;

    while (PageLayerIdExistsNormalized(page, candidate))
    {
        candidate = std::string(baseId.empty() ? "layer" : baseId) + "_" + std::to_string(suffix++);
    }

    return candidate;
}

