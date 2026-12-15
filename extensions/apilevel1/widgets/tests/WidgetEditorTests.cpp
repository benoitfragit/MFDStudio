#include "mfd/apilevel1/widgets/WidgetEditorModel.h"
#include "mfd/apilevel1/widgets/WidgetEditorAbi.h"
#include "mfd/apilevel1/widgets/WidgetAssetService.h"
#include "mfd/apilevel1/widgets/WidgetJson.h"
#include "mfd/apilevel1/ContainerEditorModel.h"
#include "mfd/apilevel1/ContainerLayoutEngine.h"
#include "WidgetEditorHostInternal.h"
#include "EditorPageImportService.h"
#include "mfd/model/RuntimeBudgets.h"
#include <gtest/gtest.h>
#include <imgui.h>
#include <nlohmann/json.hpp>
#include <chrono>
#include <fstream>
#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <limits>
#include <ostream>
#include <string>
#include <vector>
namespace
{
using json = nlohmann::json;
json Visual(const mfd::ReticleGroup& visual, const std::filesystem::path& base)
{ return json::parse(editor::SerializeReticleTemplateToJsonString(visual, base)); }
void Write(const std::filesystem::path& file, const std::string& bytes)
{
    std::filesystem::create_directories(file.parent_path());
    std::ofstream output(file, std::ios::binary); output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    if (!output) throw std::runtime_error("Fixture write failed.");
}
class WidgetFiles : public testing::Test
{
protected:
    std::filesystem::path root = std::filesystem::temp_directory_path() /
        ("mfd_widgets_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::path source = root / "source" / "assets";
    std::filesystem::path target = root / "target" / "assets";
    void SetUp() override
    {
        for (const auto& folder : {source, target})
        {
            std::filesystem::create_directories(folder / "reticles");
            Write(folder / "windows/window.json", R"({"title":"Widgets","apiLevel":1,"reticleLibraryFolder":"../reticles","pages":["../pages/Home.json"],"defaultPage":"Home"})");
            Write(folder / "pages/Home.json", R"({"name":"Home","layers":[{"id":"main"}],"title":"Home"})");
        }
        auto definition = mfd::api1::WidgetEditorModel::CreateDefinition(source / "widgets/Button.json", "Button", mfd::api1::WidgetType::Button);
        Write(definition->sourceFile, mfd::api1::SerializeWidgetDefinition(*definition, Visual).dump());
        Write(source / "pages/Home.json", R"({"name":"Home","layers":[{"id":"main"}],"widgets":[{"id":"A","definition":"../widgets/Button.json"},{"id":"B","definition":"../widgets/Button.json","overrides":{"text":"Independent"}}],"containers":[{"id":"Panel","children":[{"id":"A","kind":"widget"}]}]})");
    }
    void TearDown() override { std::error_code error; std::filesystem::remove_all(root, error); }
    mfd::LoadedWindowConfiguration Target() const
    { return mfd::JsonLoader {}.LoadWindowConfigurationForAuthoring(target / "windows/window.json"); }
    editor::EditorFileLayout Layout(const mfd::LoadedWindowConfiguration& loaded) const
    { editor::EditorFileLayout result; result.pageFiles = loaded.window.pageFiles; return result; }
    editor::PageImportRequest Request() const
    { return {source / "pages/Home.json", target / "pages", target / "reticles"}; }
    static bool Available(const std::filesystem::path&, std::string&) { return true; }
};
}
namespace
{
/** @brief Records every label the widget editor DLL asks the host to draw. */
class RecordingWidgetUi
{
public:
    std::vector<std::string> labels;
    std::vector<std::string> openedSections;
    std::vector<std::string> collapsedSections;
    std::string pressedButton;
    bool sectionsOpen = true;

    bool Drew(const std::string& label) const
    { return std::find(labels.begin(), labels.end(), label) != labels.end(); }

    static RecordingWidgetUi& From(void* context) { return *static_cast<RecordingWidgetUi*>(context); }
    static void MFD_WIDGET_EDITOR_CALL Text(void* context, const char* label) { From(context).labels.emplace_back(label); }
    static uint8_t MFD_WIDGET_EDITOR_CALL Input(void* context, const char* label, char*, size_t)
    { From(context).labels.emplace_back(label); return 0U; }
    static uint8_t MFD_WIDGET_EDITOR_CALL Checkbox(void* context, const char* label, uint8_t*)
    { From(context).labels.emplace_back(label); return 0U; }
    static uint8_t MFD_WIDGET_EDITOR_CALL Number(void* context, const char* label, double*, double, double)
    { From(context).labels.emplace_back(label); return 0U; }
    static uint8_t MFD_WIDGET_EDITOR_CALL Combo(void* context, const char* label, int32_t*, const char* const*, size_t)
    { From(context).labels.emplace_back(label); return 0U; }
    static uint8_t MFD_WIDGET_EDITOR_CALL Button(void* context, const char* label)
    {
        RecordingWidgetUi& ui = From(context);
        ui.labels.emplace_back(label);
        return ui.pressedButton == label ? 1U : 0U;
    }
    static uint8_t MFD_WIDGET_EDITOR_CALL Section(void* context, const char* id, const char*, uint8_t defaultOpen)
    {
        RecordingWidgetUi& ui = From(context);
        (defaultOpen ? ui.openedSections : ui.collapsedSections).emplace_back(id);
        return ui.sectionsOpen ? 1U : 0U;
    }
    static uint8_t MFD_WIDGET_EDITOR_CALL Parent(void* context, const char* label, char*, size_t)
    { From(context).labels.emplace_back(label); return 0U; }

    MfdWidgetEditorUiV1 Table()
    { return {sizeof(MfdWidgetEditorUiV1), 1U, this, Text, Input, Checkbox, Number, Combo, Button, Section, Parent}; }
};

MfdWidgetEditorDraftV1 InstanceDraft(const char* parent, const int32_t parentType)
{
    MfdWidgetEditorDraftV1 draft {};
    draft.struct_size = sizeof(draft);
    std::snprintf(draft.parent, sizeof(draft.parent), "%s", parent);
    std::snprintf(draft.default_text, sizeof(draft.default_text), "%s", "OK");
    draft.parent_type = parentType;
    return draft;
}

uint32_t DrawWidgetInspector(const MfdWidgetEditorUiV1& ui, MfdWidgetEditorDraftV1& draft)
{
    MfdWidgetEditorApiV1 api {};
    api.struct_size = sizeof(api);
    EXPECT_EQ(mfd_get_widgets_editor_api_v1(&api), 0U);
    return api.draw(&ui, &draft);
}

bool SameBuffer(const char* first, const char* second, const std::size_t capacity)
{
    return std::memcmp(first, second, capacity) == 0;
}

/**
 * @brief Name of the first field that differs between two drafts, or an empty string when none does.
 * @note Compared member by member: the structure has padding whose bytes a copy need not preserve.
 */
std::string FirstDraftDifference(const MfdWidgetEditorDraftV1& first, const MfdWidgetEditorDraftV1& second)
{
    if (first.struct_size != second.struct_size) return "struct_size";
    if (!SameBuffer(first.id, second.id, sizeof(first.id))) return "id";
    if (!SameBuffer(first.parent, second.parent, sizeof(first.parent))) return "parent";
    if (!SameBuffer(first.text, second.text, sizeof(first.text))) return "text";
    if (first.visible != second.visible || first.enabled != second.enabled || first.exposed != second.exposed)
        return "visible, enabled or exposed";
    if (first.checked != second.checked || first.warning != second.warning) return "checked or warning";
    if (first.override_size != second.override_size || first.override_checked != second.override_checked ||
        first.override_warning != second.override_warning || first.override_value != second.override_value ||
        first.override_text != second.override_text)
        return "an override flag";
    if (first.x != second.x || first.y != second.y || first.width != second.width || first.height != second.height)
        return "position or size";
    if (first.value != second.value) return "value";
    if (first.resize_mode != second.resize_mode || first.horizontal_alignment != second.horizontal_alignment ||
        first.vertical_alignment != second.vertical_alignment || first.row != second.row ||
        first.column != second.column || first.row_span != second.row_span ||
        first.column_span != second.column_span || first.render_order != second.render_order)
        return "placement";
    if (first.edit_definition != second.edit_definition) return "edit_definition";
    if (first.definition_only != second.definition_only) return "definition_only";
    if (!SameBuffer(first.definition_id, second.definition_id, sizeof(first.definition_id))) return "definition_id";
    if (first.type != second.type || first.visual_state != second.visual_state) return "type or visual_state";
    if (first.minimum != second.minimum || first.maximum != second.maximum || first.step != second.step ||
        first.decimals != second.decimals)
        return "range";
    if (first.hit_x != second.hit_x || first.hit_y != second.hit_y || first.hit_width != second.hit_width ||
        first.hit_height != second.hit_height)
        return "hit region";
    if (first.preferred_width != second.preferred_width || first.preferred_height != second.preferred_height)
        return "preferred size";
    if (first.default_value != second.default_value || first.default_checked != second.default_checked ||
        first.default_warning != second.default_warning)
        return "a default value";
    if (!SameBuffer(first.default_text, second.default_text, sizeof(first.default_text))) return "default_text";
    if (!SameBuffer(first.binding_primitive, second.binding_primitive, sizeof(first.binding_primitive)))
        return "binding_primitive";
    if (first.binding_target != second.binding_target || first.binding_from != second.binding_from ||
        first.binding_to != second.binding_to)
        return "binding";
    if (first.parent_type != second.parent_type) return "parent_type";
    return {};
}
}
TEST(WidgetEditorAbi, RejectsShortTablesAndNeverCallsMissingCallbacks)
{
    MfdWidgetEditorApiV1 api {}; api.struct_size = sizeof(api) - 1;
    EXPECT_NE(mfd_get_widgets_editor_api_v1(&api), 0U);
    api.struct_size = sizeof(api);
    ASSERT_EQ(mfd_get_widgets_editor_api_v1(&api), 0U);
    EXPECT_EQ(api.abi_version, 1U);
    MfdWidgetEditorUiV1 ui {}; ui.struct_size = sizeof(ui); ui.version = 1;
    MfdWidgetEditorDraftV1 draft {}; draft.struct_size = sizeof(draft);
    EXPECT_EQ(api.draw(&ui, &draft), 0U);
}
TEST_F(WidgetFiles, AuthoringRevisionCapturesSharedWidgetDefinitionOnce)
{
    mfd::AssetFileRevisions revisions;
    const auto loaded = mfd::JsonLoader {}.LoadWindowConfigurationForAuthoring(
        source / "windows/window.json", revisions);
    ASSERT_EQ(loaded.document.pages.front().widgets.size(), 2U);
    EXPECT_EQ(loaded.document.pages.front().widgets[0].definition,
              loaded.document.pages.front().widgets[1].definition);
    ASSERT_EQ(revisions.size(), 3U);
    const auto file = loaded.document.pages.front().widgets[0].definition->sourceFile.lexically_normal();
    const auto expected = mfd::MakeAssetFileRevision(editor::WidgetAssetService::ReadBounded(file),
        std::filesystem::last_write_time(file));
    ASSERT_EQ(revisions.count(file), 1U);
    EXPECT_EQ(revisions.at(file).size, expected.size);
    EXPECT_EQ(revisions.at(file).fingerprint, expected.fingerprint);
}

TEST_F(WidgetFiles, MixedContainerDuplicateAndDeletePreserveIndependentLeaves)
{
    auto loaded = mfd::JsonLoader {}.LoadWindowConfigurationForAuthoring(source / "windows/window.json");
    auto& page = loaded.document.pages.front();
    std::string error;
    const auto id = mfd::api1::ContainerEditorModel::Duplicate(page, "Panel", error);
    ASSERT_FALSE(id.empty()) << error;
    ASSERT_EQ(page.widgets.size(), 3U);
    EXPECT_EQ(page.widgets[0].definition, page.widgets[2].definition);
    page.widgets[2].overrides.text = "Copy";
    EXPECT_NE(mfd::api1::InitialWidgetState(page.widgets[0]).confirmed.text,
              mfd::api1::InitialWidgetState(page.widgets[2]).confirmed.text);
    ASSERT_TRUE(mfd::api1::ContainerEditorModel::Delete(page, id, error));
    EXPECT_EQ(page.widgets.size(), 2U);
    EXPECT_FALSE(loaded.document.widgetLibrary.empty());
}
TEST_F(WidgetFiles, InvalidRenameAndDefinitionEditLeaveDocumentUntouched)
{
    auto loaded = mfd::JsonLoader {}.LoadWindowConfigurationForAuthoring(source / "windows/window.json");
    auto& page = loaded.document.pages.front();
    auto replacement = page.widgets[0]; replacement.id = "panel";
    std::string error;
    EXPECT_FALSE(mfd::api1::WidgetEditorModel::Replace(page, "A", replacement, "", nullptr, error));
    EXPECT_EQ(page.widgets[0].id, "A");
    auto definition = std::make_shared<mfd::api1::WidgetDefinition>(*page.widgets[0].definition);
    definition->range.minimum = 4;
    EXPECT_FALSE(mfd::api1::WidgetEditorModel::ReplaceDefinition(loaded.document, definition, error));
    EXPECT_EQ(page.widgets[0].definition->range.minimum, 0);
}
TEST_F(WidgetFiles, ReparentPreservesOverridesAndTypedOwnership)
{
    auto loaded = mfd::JsonLoader {}.LoadWindowConfigurationForAuthoring(source / "windows/window.json");
    auto& page = loaded.document.pages.front();
    auto widget = page.widgets[1]; std::string error;
    ASSERT_TRUE(mfd::api1::WidgetEditorModel::Replace(page, "B", widget, "Panel", nullptr, error)) << error;
    EXPECT_EQ(page.containers.front().children.back().kind, mfd::api1::ContainerChildKind::Widget);
    EXPECT_EQ(*page.widgets[1].overrides.text, "Independent");
    ASSERT_TRUE(mfd::api1::WidgetEditorModel::Replace(page, "B", widget, "", nullptr, error));
    EXPECT_EQ(page.containers.front().children.size(), 1U);
}
TEST_F(WidgetFiles, WidgetOnlyLevelZeroAndMissingEditorAreRejected)
{
    auto loaded = Target(); auto files = Layout(loaded);
    loaded.window.apiLevel = mfd::ApiLevel::Legacy;
    const editor::PageImportService supported(Available);
    EXPECT_FALSE(supported.BuildPlan(loaded, files, Request()).canExecute);
    loaded.window.apiLevel = mfd::ApiLevel::Level1;
    const editor::PageImportService unavailable([](const std::filesystem::path&, std::string& error)
        { error = "missing Widgets editor"; return false; });
    const auto plan = unavailable.BuildPlan(loaded, files, Request());
    EXPECT_FALSE(plan.canExecute);
    EXPECT_NE(plan.error.find("Widgets"), std::string::npos);
}
TEST_F(WidgetFiles, ImportRemapsDefinitionsAndPreservesTypedChildrenWithoutWriting)
{
    auto loaded = Target(); auto files = Layout(loaded); const editor::PageImportService service(Available);
    const auto plan = service.BuildPlan(loaded, files, Request());
    ASSERT_TRUE(plan.canExecute) << plan.error;
    std::string error;
    ASSERT_TRUE(service.Execute(plan, loaded, files, nullptr, &error)) << error;
    const auto& page = loaded.document.pages.back();
    ASSERT_EQ(page.widgets.size(), 2U);
    EXPECT_EQ(page.widgets[0].definition, page.widgets[1].definition);
    EXPECT_EQ(page.containers.front().children.front().childId, "A");
    EXPECT_NE(page.widgets[0].definition->sourceFile.generic_string().find("target"), std::string::npos);
    EXPECT_FALSE(std::filesystem::exists(page.widgets[0].definition->sourceFile));
    ASSERT_TRUE(editor::SaveEditorDocument(loaded, files, &error)) << error;
    const auto reloaded = mfd::JsonLoader {}.LoadWindowConfigurationForAuthoring(loaded.window.sourceFile);
    EXPECT_EQ(reloaded.document.pages.back().widgets.size(), 2U);
}
TEST_F(WidgetFiles, StaleDefinitionOrCapabilityRejectsImportWithoutMutation)
{
    auto loaded = Target(); auto files = Layout(loaded); bool capability = true;
    const editor::PageImportService service([&capability](const std::filesystem::path&, std::string& error)
        { error = capability ? "" : "Widgets unavailable"; return capability; });
    const auto plan = service.BuildPlan(loaded, files, Request()); ASSERT_TRUE(plan.canExecute) << plan.error;
    capability = false; std::string error;
    EXPECT_FALSE(service.Execute(plan, loaded, files, nullptr, &error));
    capability = true;
    auto bytes = editor::WidgetAssetService::ReadBounded(source / "widgets/Button.json"); bytes += "\n";
    Write(source / "widgets/Button.json", bytes);
    EXPECT_FALSE(service.Execute(plan, loaded, files, nullptr, &error));
    EXPECT_EQ(loaded.document.pages.size(), 1U);
    EXPECT_TRUE(loaded.document.widgetLibrary.empty());
    EXPECT_TRUE(files.stagedResources.empty());
}
TEST_F(WidgetFiles, DefinitionCollisionDeduplicatesIdenticalContentAndRenamesDifferentContent)
{
    auto loaded = Target(); auto files = Layout(loaded);
    auto definition = mfd::JsonLoader {}.LoadWidgetAsset(source / "widgets/Button.json", source, {});
    const auto first = editor::WidgetAssetService::Stage(*definition, source, target, loaded.document, files);
    const auto second = editor::WidgetAssetService::Stage(*definition, source, target, loaded.document, files);
    EXPECT_EQ(first, second);
    auto changed = *definition; changed.defaults.text = "Different";
    const auto third = editor::WidgetAssetService::Stage(changed, source, target, loaded.document, files);
    EXPECT_NE(first->id, third->id);
    EXPECT_NE(first->sourceFile, third->sourceFile);
}
TEST_F(WidgetFiles, ResourceAndDefinitionRecoveryIsLosslessAndConflictFailsBeforePromotion)
{
    auto loaded = Target(); auto files = Layout(loaded);
    auto definition = mfd::api1::WidgetEditorModel::CreateDefinition(source / "widgets/Image.json", "Image", mfd::api1::WidgetType::Label);
    auto imageDefinition = *definition;
    mfd::Primitive image; image.id = "Raster"; image.type = mfd::PrimitiveType::Image;
    image.geometry = mfd::ImageGeometry {source / "images/image.png", 0.1f, 0.1f};
    imageDefinition.visuals[0].composition.primitives.push_back(image);
    const std::string bytes("PNG\0\xff", 5);
    Write(source / "images/image.png", bytes);
    const auto staged = editor::WidgetAssetService::Stage(imageDefinition, source, target, loaded.document, files);
    ASSERT_EQ(files.stagedResources.size(), 1U);
    const auto resource = files.stagedResources.begin()->first;
    EXPECT_FALSE(std::filesystem::exists(resource));
    const auto bundle = editor::SerializeRecoveryBundleToJsonString(loaded, files);
    std::filesystem::path restored; std::string error;
    ASSERT_TRUE(editor::RestoreRecoveryBundle(bundle, target, restored, &error)) << error;
    EXPECT_EQ(editor::WidgetAssetService::ReadBounded(resource), bytes);
    EXPECT_TRUE(std::filesystem::exists(staged->sourceFile));
    Write(resource, "conflict");
    const auto windowBefore = editor::WidgetAssetService::ReadBounded(loaded.window.sourceFile);
    loaded.window.title = "Must not persist";
    EXPECT_FALSE(editor::SaveEditorDocument(loaded, files, &error));
    EXPECT_EQ(editor::WidgetAssetService::ReadBounded(loaded.window.sourceFile), windowBefore);
}

TEST_F(WidgetFiles, DefinitionRenameCannotCollideWithAnUnusedLibraryDefinition)
{
    auto loaded = mfd::JsonLoader {}.LoadWindowConfigurationForAuthoring(source / "windows/window.json");
    loaded.document.widgetLibrary.push_back(mfd::api1::WidgetEditorModel::CreateDefinition(
        source / "widgets/Other.json", "Other", mfd::api1::WidgetType::Button));
    const auto original = loaded.document.pages.front().widgets.front().definition;
    auto renamed = std::make_shared<mfd::api1::WidgetDefinition>(*original);
    renamed->id = "other";
    std::string error;
    EXPECT_FALSE(mfd::api1::WidgetEditorModel::ReplaceDefinition(loaded.document, renamed, error));
    EXPECT_EQ(loaded.document.pages.front().widgets.front().definition, original);
    EXPECT_EQ(loaded.document.widgetLibrary.size(),2U);
}

TEST_F(WidgetFiles, ProportionalGestureFollowsPageSpaceAndKeepsSharedDefinition)
{
    auto loaded = mfd::JsonLoader {}.LoadWindowConfigurationForAuthoring(source / "windows/window.json");
    auto& page = loaded.document.pages.front();
    page.containers[0].geometry.size = {2.0f,1.0f};
    page.containers[0].layoutReferenceSize = {1.0f,1.0f};
    page.containers[0].children[0].resizeMode = mfd::api1::ChildResizeMode::Proportional;
    const auto initial = page.widgets[0];
    std::string error;
    std::vector<mfd::api1::ContainerLayoutNode> before, after;
    ASSERT_TRUE(mfd::api1::EvaluateWidgetLayout(page.containers,page.widgets,before,error));
    ASSERT_TRUE(mfd::api1::WidgetEditorModel::ApplyGesture(page,initial,{0.2f,0.1f},false,error)) << error;
    ASSERT_TRUE(mfd::api1::EvaluateWidgetLayout(page.containers,page.widgets,after,error));
    EXPECT_NEAR(after[1].bounds.center.x-before[1].bounds.center.x,0.2f,0.00001f);
    EXPECT_NEAR(after[1].bounds.center.y-before[1].bounds.center.y,0.1f,0.00001f);
    ASSERT_TRUE(mfd::api1::WidgetEditorModel::ApplyGesture(page,initial,{0.2f,-0.1f},true,error)) << error;
    ASSERT_TRUE(mfd::api1::EvaluateWidgetLayout(page.containers,page.widgets,after,error));
    EXPECT_NEAR(after[1].bounds.size.x-before[1].bounds.size.x,0.4f,0.00001f);
    EXPECT_NEAR(after[1].bounds.size.y-before[1].bounds.size.y,0.2f,0.00001f);
    EXPECT_EQ(page.widgets[0].definition,initial.definition);
    EXPECT_FALSE(page.widgets[1].size.has_value());
    ASSERT_TRUE(mfd::api1::WidgetEditorModel::ApplyGesture(page,initial,{},true,error));
    EXPECT_FALSE(page.widgets[0].size.has_value());
    EXPECT_FLOAT_EQ(page.widgets[0].position.x,initial.position.x);
}
TEST_F(WidgetFiles, ParentControlledGestureDoesNotRecordInvisibleGeometryChanges)
{
    auto loaded = mfd::JsonLoader {}.LoadWindowConfigurationForAuthoring(source / "windows/window.json");
    auto& page = loaded.document.pages.front();
    const auto initial = page.widgets[0];
    std::string error;
    page.containers[0].type = mfd::api1::ContainerType::Grid;
    EXPECT_FALSE(mfd::api1::WidgetEditorModel::ApplyGesture(page,initial,{0.2f,0.1f},false,error));
    EXPECT_EQ(page.widgets[0].position.x,initial.position.x);
    page.containers[0].children[0].horizontalAlignment = mfd::api1::ContainerAlignment::Stretch;
    ASSERT_TRUE(mfd::api1::WidgetEditorModel::ApplyGesture(page,initial,{0.2f,-0.1f},true,error)) << error;
    EXPECT_FLOAT_EQ(page.widgets[0].size->x,initial.definition->preferredSize.x);
    EXPECT_GT(page.widgets[0].size->y,initial.definition->preferredSize.y);
    const auto size = page.widgets[0].size;
    EXPECT_FALSE(mfd::api1::WidgetEditorModel::ApplyGesture(page,initial,
        {std::numeric_limits<float>::quiet_NaN(),0.0f},true,error));
    EXPECT_EQ(page.widgets[0].size->x,size->x);
    EXPECT_EQ(page.widgets[0].size->y,size->y);
}
TEST_F(WidgetFiles, InsertAtDropPositionKeepsChosenTargetContainer)
{
    auto loaded = mfd::JsonLoader {}.LoadWindowConfigurationForAuthoring(source / "windows/window.json");
    auto& page = loaded.document.pages.front();
    const auto definition = page.widgets[0].definition;
    std::string error;
    const auto rootId = mfd::api1::WidgetEditorModel::Insert(
        page, definition, "../widgets/Button.json", "", mfd::Vec2 {0.25f, -0.125f}, error);
    ASSERT_FALSE(rootId.empty()) << error;
    const auto* root = mfd::api1::WidgetEditorModel::Find(page, rootId);
    ASSERT_NE(root, nullptr);
    EXPECT_FLOAT_EQ(root->position.x, 0.25f);
    EXPECT_FLOAT_EQ(root->position.y, -0.125f);
    const auto childId = mfd::api1::WidgetEditorModel::Insert(page, definition, "../widgets/Button.json", "Panel", error);
    ASSERT_FALSE(childId.empty()) << error;
    EXPECT_EQ(page.containers.front().children.back().childId, childId);
}
TEST_F(WidgetFiles, InsertAtDropPositionLandsUnderThePointerInsideAnOffCenterCanvas)
{
    auto loaded = mfd::JsonLoader {}.LoadWindowConfigurationForAuthoring(source / "windows/window.json");
    auto& page = loaded.document.pages.front();
    page.containers[0].type = mfd::api1::ContainerType::Canvas;
    page.containers[0].geometry = {{0.4f, -0.3f}, {1.0f, 0.8f}};
    page.containers[0].layoutReferenceSize = page.containers[0].geometry.size;
    const auto definition = page.widgets[0].definition;
    const mfd::Vec2 drop {0.55f, -0.2f};
    std::string error;
    const auto id = mfd::api1::WidgetEditorModel::Insert(page, definition, "../widgets/Button.json", "Panel", drop, error);
    ASSERT_FALSE(id.empty()) << error;
    EXPECT_EQ(page.containers[0].children.back().childId, id);

    // The authored position is relative to the parent; the resolved layout is what the author sees.
    std::vector<mfd::api1::ContainerLayoutNode> layouts;
    ASSERT_TRUE(mfd::api1::EvaluateWidgetLayout(page.containers, page.widgets, layouts, error)) << error;
    const std::size_t sourceIndex = page.containers.size() + page.widgets.size() - 1U;
    const auto layout = std::find_if(layouts.begin(), layouts.end(),
        [sourceIndex](const mfd::api1::ContainerLayoutNode& node) { return node.sourceIndex == sourceIndex; });
    ASSERT_NE(layout, layouts.end());
    EXPECT_NEAR(layout->bounds.center.x, drop.x, 0.00001f);
    EXPECT_NEAR(layout->bounds.center.y, drop.y, 0.00001f);
    EXPECT_NEAR(page.widgets.back().position.x, 0.15f, 0.00001f);
    EXPECT_NEAR(page.widgets.back().position.y, 0.10f, 0.00001f);
}
TEST_F(WidgetFiles, InsertAtDropPositionLeavesPlacementToALinearParent)
{
    auto loaded = mfd::JsonLoader {}.LoadWindowConfigurationForAuthoring(source / "windows/window.json");
    auto& page = loaded.document.pages.front();
    page.containers[0].type = mfd::api1::ContainerType::Linear;
    const auto definition = page.widgets[0].definition;
    const std::size_t count = page.widgets.size();
    std::string error;
    const auto id = mfd::api1::WidgetEditorModel::Insert(
        page, definition, "../widgets/Button.json", "Panel", mfd::Vec2 {0.9f, 0.9f}, error);
    ASSERT_FALSE(id.empty()) << error;
    ASSERT_EQ(page.widgets.size(), count + 1U);
    EXPECT_EQ(page.containers[0].children.back().childId, id);
    const mfd::Vec2 authored = mfd::api1::WidgetInstance {}.position;
    EXPECT_FLOAT_EQ(page.widgets.back().position.x, authored.x);
    EXPECT_FLOAT_EQ(page.widgets.back().position.y, authored.y);
}
TEST_F(WidgetFiles, InsertRejectsNonFinitePositionAndMissingTargetWithoutMutation)
{
    auto loaded = mfd::JsonLoader {}.LoadWindowConfigurationForAuthoring(source / "windows/window.json");
    auto& page = loaded.document.pages.front();
    const auto before = page.widgets.size();
    const auto definition = page.widgets[0].definition;
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float infinity = std::numeric_limits<float>::infinity();
    for (const mfd::Vec2 point : {mfd::Vec2 {nan, 0.0f}, mfd::Vec2 {0.0f, nan}, mfd::Vec2 {infinity, 0.0f}, mfd::Vec2 {0.0f, -infinity}})
    {
        std::string nonFiniteError;
        EXPECT_TRUE(mfd::api1::WidgetEditorModel::Insert(
            page, definition, "../widgets/Button.json", "", point, nonFiniteError).empty());
        EXPECT_EQ(nonFiniteError, "The widget position must be finite.");
    }
    std::string missingTargetError;
    EXPECT_TRUE(mfd::api1::WidgetEditorModel::Insert(
        page, definition, "../widgets/Button.json", "RemovedPanel", mfd::Vec2 {}, missingTargetError).empty());
    EXPECT_EQ(missingTargetError, "Unknown widget parent container.");
    EXPECT_EQ(page.widgets.size(), before);
    EXPECT_EQ(page.containers.front().children.size(), 1U);
}
namespace
{
/** @brief Resolved page-space center of one widget; fails the test when the layout cannot be evaluated. */
mfd::Vec2 ResolvedCenter(const mfd::PageDefinition& page, const std::string& id)
{
    std::vector<mfd::api1::ContainerLayoutNode> layouts;
    std::string error;
    EXPECT_TRUE(mfd::api1::EvaluateWidgetLayout(page.containers, page.widgets, layouts, error)) << error;
    for (std::size_t index = 0; index < page.widgets.size(); ++index)
    {
        if (page.widgets[index].id != id) continue;
        const std::size_t sourceIndex = page.containers.size() + index;
        for (const auto& node : layouts)
            if (node.sourceIndex == sourceIndex) return node.bounds.center;
    }
    ADD_FAILURE() << "No layout node for widget " << id;
    return {};
}
/** @brief Everything a widget insertion may change: instances, their geometry and the ownership edges. */
std::string AuthoredShape(const mfd::PageDefinition& page)
{
    std::string shape;
    for (const auto& widget : page.widgets)
    {
        shape += "widget " + widget.id + " " + std::to_string(widget.position.x) + "," + std::to_string(widget.position.y);
        shape += widget.size ? " " + std::to_string(widget.size->x) + "x" + std::to_string(widget.size->y) + "\n" : " auto\n";
    }
    for (const auto& container : page.containers)
    {
        shape += "container " + container.id + ":";
        for (const auto& child : container.children) shape += " " + child.childId;
        shape += "\n";
    }
    return shape;
}
/** @brief Appends one Canvas owned by @p parent, with its center offset from the parent content center. */
void AddCanvas(mfd::PageDefinition& page, const std::string& id, const std::string& parent,
               const mfd::api1::ContainerRect& geometry, const mfd::api1::ChildResizeMode resizeMode)
{
    mfd::api1::ContainerDefinition canvas;
    canvas.id = id;
    canvas.name = id;
    canvas.type = mfd::api1::ContainerType::Canvas;
    canvas.geometry = geometry;
    canvas.layoutReferenceSize = geometry.size;
    page.containers.push_back(canvas);
    mfd::api1::ContainerChildPlacement edge;
    edge.childId = id;
    edge.kind = mfd::api1::ContainerChildKind::Container;
    edge.resizeMode = resizeMode;
    mfd::api1::FindContainer(page.containers, parent)->children.push_back(edge);
}
}
TEST_F(WidgetFiles, InsertWhosePlacementIsRefusedAtTheRootLeavesThePageUntouched)
{
    auto loaded = mfd::JsonLoader {}.LoadWindowConfigurationForAuthoring(source / "windows/window.json");
    auto& page = loaded.document.pages.front();
    const auto definition = page.widgets[0].definition;
    const std::string before = AuthoredShape(page);
    // Finite, so it passes the argument check, yet beyond the authored coordinate range.
    const mfd::Vec2 unreachable {2.0f * mfd::runtime_validation::kMaxAbsCoordinate, 0.0f};
    std::string error;
    const auto id = mfd::api1::WidgetEditorModel::Insert(page, definition, "../widgets/Button.json", "", unreachable, error);
    EXPECT_TRUE(id.empty());
    EXPECT_FALSE(error.empty());
    EXPECT_EQ(AuthoredShape(page), before);
}
TEST_F(WidgetFiles, InsertWhosePlacementIsRefusedInsideACanvasLeavesNoInstanceAndNoEdge)
{
    auto loaded = mfd::JsonLoader {}.LoadWindowConfigurationForAuthoring(source / "windows/window.json");
    auto& page = loaded.document.pages.front();
    page.containers[0].type = mfd::api1::ContainerType::Canvas;
    page.containers[0].geometry = {{0.4f, -0.3f}, {1.0f, 0.8f}};
    page.containers[0].layoutReferenceSize = page.containers[0].geometry.size;
    const auto definition = page.widgets[0].definition;
    const std::string before = AuthoredShape(page);
    std::string error;
    const auto id = mfd::api1::WidgetEditorModel::Insert(
        page, definition, "../widgets/Button.json", "Panel", mfd::Vec2 {0.0f, -2.0f * mfd::runtime_validation::kMaxAbsCoordinate}, error);
    EXPECT_TRUE(id.empty());
    EXPECT_FALSE(error.empty());
    EXPECT_EQ(AuthoredShape(page), before);

    // The same insertion with a reachable point still works afterwards.
    const mfd::Vec2 drop {0.5f, -0.25f};
    const auto placed = mfd::api1::WidgetEditorModel::Insert(page, definition, "../widgets/Button.json", "Panel", drop, error);
    ASSERT_FALSE(placed.empty()) << error;
    const mfd::Vec2 center = ResolvedCenter(page, placed);
    EXPECT_NEAR(center.x, drop.x, 0.00001f);
    EXPECT_NEAR(center.y, drop.y, 0.00001f);
}
TEST_F(WidgetFiles, InsertAtThePointTheInstanceAlreadyOccupiesIsASuccess)
{
    auto loaded = mfd::JsonLoader {}.LoadWindowConfigurationForAuthoring(source / "windows/window.json");
    auto& page = loaded.document.pages.front();
    page.containers[0].type = mfd::api1::ContainerType::Canvas;
    page.containers[0].geometry = {{0.4f, -0.3f}, {1.0f, 0.8f}};
    page.containers[0].layoutReferenceSize = page.containers[0].geometry.size;
    const auto definition = page.widgets[0].definition;
    std::string error;
    // A new root instance is authored at the page origin: asking for the origin moves nothing.
    const auto rootId = mfd::api1::WidgetEditorModel::Insert(page, definition, "../widgets/Button.json", "", mfd::Vec2 {}, error);
    ASSERT_FALSE(rootId.empty()) << error;
    EXPECT_FLOAT_EQ(mfd::api1::WidgetEditorModel::Find(page, rootId)->position.x, 0.0f);
    EXPECT_FLOAT_EQ(mfd::api1::WidgetEditorModel::Find(page, rootId)->position.y, 0.0f);
    // A new child sits on its parent content center: asking for that point moves nothing either.
    const auto childId = mfd::api1::WidgetEditorModel::Insert(
        page, definition, "../widgets/Button.json", "Panel", mfd::Vec2 {0.4f, -0.3f}, error);
    ASSERT_FALSE(childId.empty()) << error;
    EXPECT_EQ(page.containers[0].children.back().childId, childId);
    EXPECT_FLOAT_EQ(mfd::api1::WidgetEditorModel::Find(page, childId)->position.x, 0.0f);
    EXPECT_FLOAT_EQ(mfd::api1::WidgetEditorModel::Find(page, childId)->position.y, 0.0f);
}
TEST_F(WidgetFiles, InsertLandsUnderThePointerInsideNestedAndScaledCanvases)
{
    auto loaded = mfd::JsonLoader {}.LoadWindowConfigurationForAuthoring(source / "windows/window.json");
    auto& page = loaded.document.pages.front();
    page.containers[0].type = mfd::api1::ContainerType::Canvas;
    page.containers[0].geometry = {{0.3f, 0.2f}, {2.0f, 1.0f}};
    page.containers[0].layoutReferenceSize = {1.0f, 1.0f};
    AddCanvas(page, "Fixed", "Panel", {{-0.2f, 0.1f}, {0.6f, 0.4f}}, mfd::api1::ChildResizeMode::Fixed);
    AddCanvas(page, "Scaled", "Panel", {{0.15f, -0.1f}, {0.4f, 0.3f}}, mfd::api1::ChildResizeMode::Proportional);
    AddCanvas(page, "Deep", "Scaled", {{0.05f, 0.02f}, {0.2f, 0.1f}}, mfd::api1::ChildResizeMode::Proportional);
    const auto definition = page.widgets[0].definition;
    const mfd::Vec2 drop {0.37f, -0.21f};
    for (const char* parent : {"Fixed", "Scaled", "Deep"})
    {
        std::string error;
        const auto id = mfd::api1::WidgetEditorModel::Insert(page, definition, "../widgets/Button.json", parent, drop, error);
        ASSERT_FALSE(id.empty()) << parent << ": " << error;
        EXPECT_EQ(mfd::api1::FindContainer(page.containers, parent)->children.back().childId, id) << parent;
        const mfd::Vec2 center = ResolvedCenter(page, id);
        EXPECT_NEAR(center.x, drop.x, 0.00001f) << parent;
        EXPECT_NEAR(center.y, drop.y, 0.00001f) << parent;
    }
}
TEST_F(WidgetFiles, InsertFollowsEachParentLayoutKind)
{
    const mfd::Vec2 drop {0.31f, -0.17f};
    for (const auto type : {mfd::api1::ContainerType::Canvas, mfd::api1::ContainerType::Overlay,
                            mfd::api1::ContainerType::Linear, mfd::api1::ContainerType::Grid})
    {
        auto loaded = mfd::JsonLoader {}.LoadWindowConfigurationForAuthoring(source / "windows/window.json");
        auto& page = loaded.document.pages.front();
        page.containers[0].type = type;
        page.containers[0].geometry = {{0.2f, 0.1f}, {1.0f, 0.8f}};
        page.containers[0].layoutReferenceSize = page.containers[0].geometry.size;
        const auto definition = page.widgets[0].definition;
        const auto typeIndex = static_cast<int>(type);
        std::string error;
        const auto id = mfd::api1::WidgetEditorModel::Insert(page, definition, "../widgets/Button.json", "Panel", drop, error);
        ASSERT_FALSE(id.empty()) << "type " << typeIndex << ": " << error;
        EXPECT_TRUE(error.empty()) << "type " << typeIndex << ": " << error;
        EXPECT_EQ(page.containers[0].children.back().childId, id) << "type " << typeIndex;
        const bool positioned = type == mfd::api1::ContainerType::Canvas || type == mfd::api1::ContainerType::Overlay;
        if (positioned)
        {
            const mfd::Vec2 center = ResolvedCenter(page, id);
            EXPECT_NEAR(center.x, drop.x, 0.00001f) << "type " << typeIndex;
            EXPECT_NEAR(center.y, drop.y, 0.00001f) << "type " << typeIndex;
        }
        else
        {
            // The layout owns the position: the authored one stays neutral.
            EXPECT_FLOAT_EQ(page.widgets.back().position.x, 0.0f) << "type " << typeIndex;
            EXPECT_FLOAT_EQ(page.widgets.back().position.y, 0.0f) << "type " << typeIndex;
        }
    }
}
namespace
{
/**
 * @brief Makes "Panel" a container of @p panelType that places one fit-content Canvas named "Fit".
 * @param alignment Cross-axis alignment of a Linear "Panel" and alignment of "Fit" in its Grid cell,
 *        on both axes. A Canvas or Overlay "Panel" does not use it.
 * @note "Fit" grows around its content. Wherever "Panel" holds it by an edge and not by its center,
 *       "Fit" moves when a child moves inside it: the parent geometry depends on the child being placed.
 */
void PlaceFitContentCanvasIn(mfd::PageDefinition& page, const mfd::api1::ContainerType panelType,
                             const mfd::api1::ContainerAlignment alignment)
{
    page.containers[0].type = panelType;
    page.containers[0].orientation = mfd::api1::LinearOrientation::Horizontal;
    page.containers[0].alignment = alignment;
    page.containers[0].geometry = {{0.1f, 0.05f}, {2.0f, 1.0f}};
    page.containers[0].layoutReferenceSize = page.containers[0].geometry.size;
    AddCanvas(page, "Fit", "Panel", {{0.0f, 0.0f}, {0.4f, 0.3f}}, mfd::api1::ChildResizeMode::Fixed);
    mfd::api1::FindContainer(page.containers, "Fit")->sizeMode = mfd::api1::ContainerSizeMode::FitContent;
    mfd::api1::ContainerChildPlacement& edge = page.containers[0].children.back();
    edge.horizontalAlignment = alignment;
    edge.verticalAlignment = alignment;
}
/** @brief Makes "Panel" place the fit-content Canvas "Fit" at the start of its row or cell. */
void PlaceFitContentCanvasAtTheStartOf(mfd::PageDefinition& page, const mfd::api1::ContainerType panelType)
{
    PlaceFitContentCanvasIn(page, panelType, mfd::api1::ContainerAlignment::Start);
}
/** @brief Center a new instance of @p definition gets inside @p parent before any drop point is applied. */
mfd::Vec2 CenterOfAnUnpositionedInsert(mfd::PageDefinition page,
                                       const std::shared_ptr<const mfd::api1::WidgetDefinition>& definition,
                                       const std::string& parent)
{
    std::string error;
    const auto id = mfd::api1::WidgetEditorModel::Insert(page, definition, "../widgets/Button.json", parent, error);
    EXPECT_FALSE(id.empty()) << error;
    return ResolvedCenter(page, id);
}
/** @brief The positioned-insert contract: the instance is on the drop point, or the page is as it was. */
void ExpectOnThePointOrRefused(const mfd::PageDefinition& page, const std::string& shapeBefore,
                               const std::string& id, const mfd::Vec2 drop, const std::string& error)
{
    if (id.empty())
    {
        EXPECT_FALSE(error.empty());
        EXPECT_EQ(AuthoredShape(page), shapeBefore);
        return;
    }
    const mfd::Vec2 center = ResolvedCenter(page, id);
    EXPECT_NEAR(center.x, drop.x, 0.00001f);
    EXPECT_NEAR(center.y, drop.y, 0.00001f);
}
}
TEST_F(WidgetFiles, PositionedInsertUnderAParentThatFollowsItsContentLandsOnThePointOrIsRefused)
{
    const mfd::Vec2 offsets[] = {{0.1f, -0.05f}, {-0.1f, 0.05f}, {0.1f, 0.05f}, {-0.1f, -0.05f}};
    for (const auto panelType : {mfd::api1::ContainerType::Linear, mfd::api1::ContainerType::Grid})
    {
        auto loaded = mfd::JsonLoader {}.LoadWindowConfigurationForAuthoring(source / "windows/window.json");
        auto& authored = loaded.document.pages.front();
        PlaceFitContentCanvasAtTheStartOf(authored, panelType);
        const auto definition = authored.widgets[0].definition;
        const mfd::Vec2 start = CenterOfAnUnpositionedInsert(authored, definition, "Fit");
        for (const mfd::Vec2 offset : offsets)
        {
            mfd::PageDefinition page = authored;
            const std::string before = AuthoredShape(page);
            const mfd::Vec2 drop {start.x + offset.x, start.y + offset.y};
            std::string error;
            const auto id = mfd::api1::WidgetEditorModel::Insert(page, definition, "../widgets/Button.json", "Fit", drop, error);
            SCOPED_TRACE("panel type " + std::to_string(static_cast<int>(panelType)) + ", offset " +
                         std::to_string(offset.x) + "," + std::to_string(offset.y));
            ExpectOnThePointOrRefused(page, before, id, drop, error);
        }
    }
}
namespace
{
/** @brief One cell of the handbook table "drop into a fit-content Canvas". */
struct FitContentDropCase
{
    const char* name;
    mfd::api1::ContainerType panelType;
    mfd::api1::ContainerAlignment alignment;
    /** @brief True when "Fit" already holds content larger than any drop of the test. */
    bool alreadyLarger;
    bool placed;
};
void PrintTo(const FitContentDropCase& dropCase, std::ostream* out) { *out << dropCase.name; }
std::string FitContentDropCaseName(const testing::TestParamInfo<FitContentDropCase>& info) { return info.param.name; }
/**
 * @brief Drops one instance into "Fit" at @p offset from the center of an unpositioned insert.
 * @param placed Expected outcome: on the drop point, or refused with the page left as it was.
 */
void ExpectFitContentDrop(const mfd::PageDefinition& authored, const mfd::Vec2 offset, const bool placed)
{
    SCOPED_TRACE("offset " + std::to_string(offset.x) + "," + std::to_string(offset.y));
    const auto definition = authored.widgets[0].definition;
    const mfd::Vec2 start = CenterOfAnUnpositionedInsert(authored, definition, "Fit");
    const mfd::Vec2 drop {start.x + offset.x, start.y + offset.y};
    mfd::PageDefinition page = authored;
    const std::string before = AuthoredShape(page);
    std::string error;
    const auto id = mfd::api1::WidgetEditorModel::Insert(page, definition, "../widgets/Button.json", "Fit", drop, error);
    if (!placed)
    {
        EXPECT_TRUE(id.empty());
        EXPECT_NE(error.find("requested position"), std::string::npos) << error;
        EXPECT_EQ(AuthoredShape(page), before);
        return;
    }
    ASSERT_FALSE(id.empty()) << error;
    const mfd::Vec2 center = ResolvedCenter(page, id);
    EXPECT_NEAR(center.x, drop.x, 0.00001f);
    EXPECT_NEAR(center.y, drop.y, 0.00001f);
}
/** @brief Runs one test for every parent and content of the handbook table. */
class FitContentCanvasDrops : public WidgetFiles, public testing::WithParamInterface<FitContentDropCase>
{
};
using PanelType = mfd::api1::ContainerType;
using PanelAlignment = mfd::api1::ContainerAlignment;
}
TEST_P(FitContentCanvasDrops, DropThatMovesTheWidgetOnBothAxesIsPlacedOrRefusedAsTheHandbookSays)
{
    const FitContentDropCase& dropCase = GetParam();
    auto loaded = mfd::JsonLoader {}.LoadWindowConfigurationForAuthoring(source / "windows/window.json");
    auto& authored = loaded.document.pages.front();
    PlaceFitContentCanvasIn(authored, dropCase.panelType, dropCase.alignment);
    // The widget is 0.3 x 0.12 and no drop is farther than 0.15 from the Canvas center on either axis:
    // this child keeps the content of "Fit" larger than the dropped widget wherever it lands.
    if (dropCase.alreadyLarger) AddCanvas(authored, "Filler", "Fit", {{0.0f, 0.0f}, {1.2f, 0.9f}}, mfd::api1::ChildResizeMode::Fixed);
    for (const mfd::Vec2 offset : {mfd::Vec2 {0.1f, 0.05f}, mfd::Vec2 {-0.1f, 0.05f}, mfd::Vec2 {0.1f, -0.05f},
                                   mfd::Vec2 {-0.1f, -0.05f}, mfd::Vec2 {0.03f, 0.14f}, mfd::Vec2 {-0.14f, -0.03f}})
        ExpectFitContentDrop(authored, offset, dropCase.placed);
}
INSTANTIATE_TEST_SUITE_P(
    EveryParentAndContent, FitContentCanvasDrops,
    testing::Values(
        FitContentDropCase {"LinearStartEmptyCanvasRefused", PanelType::Linear, PanelAlignment::Start, false, false},
        FitContentDropCase {"LinearStartLargerCanvasPlaced", PanelType::Linear, PanelAlignment::Start, true, true},
        FitContentDropCase {"LinearCenterEmptyCanvasRefused", PanelType::Linear, PanelAlignment::Center, false, false},
        FitContentDropCase {"LinearCenterLargerCanvasPlaced", PanelType::Linear, PanelAlignment::Center, true, true},
        FitContentDropCase {"LinearEndEmptyCanvasRefused", PanelType::Linear, PanelAlignment::End, false, false},
        FitContentDropCase {"LinearEndLargerCanvasPlaced", PanelType::Linear, PanelAlignment::End, true, true},
        FitContentDropCase {"LinearStretchEmptyCanvasRefused", PanelType::Linear, PanelAlignment::Stretch, false, false},
        FitContentDropCase {"LinearStretchLargerCanvasPlaced", PanelType::Linear, PanelAlignment::Stretch, true, true},
        FitContentDropCase {"GridStartEmptyCanvasRefused", PanelType::Grid, PanelAlignment::Start, false, false},
        FitContentDropCase {"GridStartLargerCanvasPlaced", PanelType::Grid, PanelAlignment::Start, true, true},
        FitContentDropCase {"GridEndEmptyCanvasRefused", PanelType::Grid, PanelAlignment::End, false, false},
        FitContentDropCase {"GridEndLargerCanvasPlaced", PanelType::Grid, PanelAlignment::End, true, true},
        FitContentDropCase {"GridCenterEmptyCanvasPlaced", PanelType::Grid, PanelAlignment::Center, false, true},
        FitContentDropCase {"GridCenterLargerCanvasPlaced", PanelType::Grid, PanelAlignment::Center, true, true},
        FitContentDropCase {"GridStretchEmptyCanvasPlaced", PanelType::Grid, PanelAlignment::Stretch, false, true},
        FitContentDropCase {"GridStretchLargerCanvasPlaced", PanelType::Grid, PanelAlignment::Stretch, true, true},
        FitContentDropCase {"CanvasEmptyCanvasPlaced", PanelType::Canvas, PanelAlignment::Center, false, true},
        FitContentDropCase {"CanvasLargerCanvasPlaced", PanelType::Canvas, PanelAlignment::Center, true, true},
        FitContentDropCase {"OverlayEmptyCanvasPlaced", PanelType::Overlay, PanelAlignment::Center, false, true},
        FitContentDropCase {"OverlayLargerCanvasPlaced", PanelType::Overlay, PanelAlignment::Center, true, true}),
    FitContentDropCaseName);
TEST_F(WidgetFiles, DropIntoAFitContentCanvasIsPlacedAlongACenteredAxisAndRefusedAlongAnAnchoredOne)
{
    // The rule of the table holds for each axis on its own. A Linear row anchors "Fit" by its start
    // along the row whatever its alignment; Center decides the other axis only.
    auto linear = mfd::JsonLoader {}.LoadWindowConfigurationForAuthoring(source / "windows/window.json");
    auto& linearPage = linear.document.pages.front();
    PlaceFitContentCanvasIn(linearPage, PanelType::Linear, PanelAlignment::Center);
    ExpectFitContentDrop(linearPage, {0.0f, 0.1f}, true);
    ExpectFitContentDrop(linearPage, {0.0f, -0.1f}, true);
    ExpectFitContentDrop(linearPage, {0.1f, 0.0f}, false);
    ExpectFitContentDrop(linearPage, {-0.1f, 0.0f}, false);

    // Stretch fixes the size of "Fit" across the row, which holds it in place on that axis too.
    auto stretched = mfd::JsonLoader {}.LoadWindowConfigurationForAuthoring(source / "windows/window.json");
    auto& stretchedPage = stretched.document.pages.front();
    PlaceFitContentCanvasIn(stretchedPage, PanelType::Linear, PanelAlignment::Stretch);
    ExpectFitContentDrop(stretchedPage, {0.0f, 0.1f}, true);
    ExpectFitContentDrop(stretchedPage, {0.1f, 0.0f}, false);

    // A Grid cell aligns each axis separately: Start horizontally, Center vertically.
    auto grid = mfd::JsonLoader {}.LoadWindowConfigurationForAuthoring(source / "windows/window.json");
    auto& gridPage = grid.document.pages.front();
    PlaceFitContentCanvasIn(gridPage, PanelType::Grid, PanelAlignment::Start);
    gridPage.containers[0].children.back().verticalAlignment = PanelAlignment::Center;
    ExpectFitContentDrop(gridPage, {0.0f, 0.1f}, true);
    ExpectFitContentDrop(gridPage, {0.0f, -0.1f}, true);
    ExpectFitContentDrop(gridPage, {0.1f, 0.0f}, false);
    ExpectFitContentDrop(gridPage, {-0.1f, 0.0f}, false);
}
TEST_F(WidgetFiles, DropIntoAnEmptyFitContentCanvasIsPlacedWhenItsMinimumSizeAlreadyHoldsTheWidget)
{
    // "The dropped widget would set the Canvas extents" is about the current bounds of the Canvas,
    // not about its content: an empty Canvas kept large by its minimum size does not move either.
    auto loaded = mfd::JsonLoader {}.LoadWindowConfigurationForAuthoring(source / "windows/window.json");
    auto& page = loaded.document.pages.front();
    PlaceFitContentCanvasIn(page, PanelType::Linear, PanelAlignment::Start);
    mfd::api1::FindContainer(page.containers, "Fit")->minimumSize = {1.2f, 0.9f};
    for (const mfd::Vec2 offset : {mfd::Vec2 {0.1f, 0.05f}, mfd::Vec2 {-0.14f, -0.03f}})
        ExpectFitContentDrop(page, offset, true);
}
TEST_F(WidgetFiles, PositionedInsertThatSucceedsClearsAnErrorLeftByAnEarlierCall)
{
    const mfd::Vec2 drop {0.31f, -0.17f};
    for (const auto type : {mfd::api1::ContainerType::Canvas, mfd::api1::ContainerType::Overlay,
                            mfd::api1::ContainerType::Linear, mfd::api1::ContainerType::Grid})
    {
        for (const char* parent : {"", "Panel"})
        {
            SCOPED_TRACE("type " + std::to_string(static_cast<int>(type)) + ", parent '" + parent + "'");
            auto loaded = mfd::JsonLoader {}.LoadWindowConfigurationForAuthoring(source / "windows/window.json");
            auto& page = loaded.document.pages.front();
            page.containers[0].type = type;
            page.containers[0].geometry = {{0.2f, 0.1f}, {1.0f, 0.8f}};
            page.containers[0].layoutReferenceSize = page.containers[0].geometry.size;
            std::string error = "left by an earlier call";
            const auto id = mfd::api1::WidgetEditorModel::Insert(
                page, page.widgets[0].definition, "../widgets/Button.json", parent, drop, error);
            ASSERT_FALSE(id.empty()) << error;
            EXPECT_EQ(error, "");
        }
    }
}
TEST_F(WidgetFiles, PositionedInsertCorrectsAScrollOffsetThatFollowsTheContent)
{
    auto loaded = mfd::JsonLoader {}.LoadWindowConfigurationForAuthoring(source / "windows/window.json");
    auto& page = loaded.document.pages.front();
    page.containers[0].type = mfd::api1::ContainerType::Canvas;
    page.containers[0].geometry = {{0.0f, 0.0f}, {1.0f, 0.8f}};
    page.containers[0].layoutReferenceSize = page.containers[0].geometry.size;
    // Authored beyond what the content allows today: the effective offset grows with the content.
    page.containers[0].scrolling.horizontal = mfd::api1::ScrollMode::Automatic;
    page.containers[0].scrolling.offset = {0.5f, 0.0f};
    const auto definition = page.widgets[0].definition;
    const mfd::Vec2 drop {0.6f, -0.1f};
    std::string error;
    const auto id = mfd::api1::WidgetEditorModel::Insert(page, definition, "../widgets/Button.json", "Panel", drop, error);
    ASSERT_FALSE(id.empty()) << error;
    EXPECT_TRUE(error.empty()) << error;
    const mfd::Vec2 center = ResolvedCenter(page, id);
    EXPECT_NEAR(center.x, drop.x, 0.00001f);
    EXPECT_NEAR(center.y, drop.y, 0.00001f);
    // The first move alone stops 0.25 short: the widening content released that much of the scroll offset.
    EXPECT_GT(mfd::api1::WidgetEditorModel::Find(page, id)->position.x, drop.x);
}
TEST_F(WidgetFiles, PositionedInsertAtAPointTheParentKeepsOutOfReachLeavesThePageUntouched)
{
    auto loaded = mfd::JsonLoader {}.LoadWindowConfigurationForAuthoring(source / "windows/window.json");
    auto& page = loaded.document.pages.front();
    PlaceFitContentCanvasAtTheStartOf(page, mfd::api1::ContainerType::Linear);
    const auto definition = page.widgets[0].definition;
    const mfd::Vec2 start = CenterOfAnUnpositionedInsert(page, definition, "Fit");
    const std::string before = AuthoredShape(page);
    // "Fit" grows leftwards as much as the instance moves left, so the resolved center never leaves `start`.
    const mfd::Vec2 unreachable {start.x - 0.1f, start.y};
    std::string error;
    const auto id = mfd::api1::WidgetEditorModel::Insert(page, definition, "../widgets/Button.json", "Fit", unreachable, error);
    EXPECT_TRUE(id.empty());
    EXPECT_NE(error.find("requested position"), std::string::npos) << error;
    EXPECT_EQ(AuthoredShape(page), before);
    EXPECT_TRUE(mfd::api1::FindContainer(page.containers, "Fit")->children.empty());

    // The refusal is not sticky: the same target still accepts an instance without a drop point.
    const auto placed = mfd::api1::WidgetEditorModel::Insert(page, definition, "../widgets/Button.json", "Fit", error);
    EXPECT_FALSE(placed.empty()) << error;
}
TEST_F(WidgetFiles, PositionedInsertFarAwayOnOneAxisStillRefusesAMissOnTheOtherAxis)
{
    const auto loaded = mfd::JsonLoader {}.LoadWindowConfigurationForAuthoring(source / "windows/window.json");
    const auto definition = loaded.document.pages.front().widgets[0].definition;
    // "Fit" grows upwards as much as the instance moves up, so a drop 0.05 above `start` is never
    // honoured on Y. The row is near the origin, then 10000 units to the right: the rounding allowed
    // for a far X must not make the same 0.05 miss on Y acceptable.
    for (const float panelX : {0.1f, 10000.0f})
    {
        SCOPED_TRACE("panel x " + std::to_string(panelX));
        mfd::PageDefinition page = loaded.document.pages.front();
        PlaceFitContentCanvasAtTheStartOf(page, mfd::api1::ContainerType::Linear);
        page.containers[0].geometry.center.x = panelX;
        const mfd::Vec2 start = CenterOfAnUnpositionedInsert(page, definition, "Fit");
        const std::string before = AuthoredShape(page);
        std::string error;
        const auto id = mfd::api1::WidgetEditorModel::Insert(
            page, definition, "../widgets/Button.json", "Fit", mfd::Vec2 {start.x, start.y + 0.05f}, error);
        EXPECT_TRUE(id.empty()) << "accepted at " << ResolvedCenter(page, id).y << " for " << start.y + 0.05f;
        EXPECT_NE(error.find("requested position"), std::string::npos) << error;
        EXPECT_EQ(AuthoredShape(page), before);
    }
}
TEST_F(WidgetFiles, PositionedInsertFarAwayOnOneAxisLandsOnThePointOnBothAxes)
{
    const auto loaded = mfd::JsonLoader {}.LoadWindowConfigurationForAuthoring(source / "windows/window.json");
    const auto definition = loaded.document.pages.front().widgets[0].definition;
    // Guard of the per-axis tolerance: the far axis keeps the rounding allowance of its own magnitude,
    // the near axis is placed within 0.00001, through a proportional chain that rounds on both axes.
    const mfd::Vec2 offset {0.13f, -0.07f};
    for (const float far : {100.0f, 10000.0f, 100000.0f, 990000.0f})
    {
        for (const bool farOnX : {true, false})
        {
            SCOPED_TRACE(std::string(farOnX ? "far x " : "far y ") + std::to_string(far));
            mfd::PageDefinition page = loaded.document.pages.front();
            page.containers[0].type = mfd::api1::ContainerType::Canvas;
            page.containers[0].geometry = {farOnX ? mfd::Vec2 {far, 0.3f} : mfd::Vec2 {0.3f, far}, {2.0f, 1.0f}};
            page.containers[0].layoutReferenceSize = {1.0f, 1.0f};
            AddCanvas(page, "Scaled", "Panel", {{0.15f, -0.1f}, {0.4f, 0.3f}}, mfd::api1::ChildResizeMode::Proportional);
            const mfd::Vec2 start = CenterOfAnUnpositionedInsert(page, definition, "Scaled");
            const mfd::Vec2 drop {start.x + offset.x, start.y + offset.y};
            std::string error;
            const auto id = mfd::api1::WidgetEditorModel::Insert(page, definition, "../widgets/Button.json", "Scaled", drop, error);
            ASSERT_FALSE(id.empty()) << error;
            const mfd::Vec2 center = ResolvedCenter(page, id);
            EXPECT_NEAR(center.x, drop.x, farOnX ? 0.00001f * far : 0.00001f);
            EXPECT_NEAR(center.y, drop.y, farOnX ? 0.00001f : 0.00001f * far);
        }
    }
}
TEST_F(WidgetFiles, PositionedInsertTerminatesOnGeometriesThatNeverConverge)
{
    const auto loaded = mfd::JsonLoader {}.LoadWindowConfigurationForAuthoring(source / "windows/window.json");
    const auto definition = loaded.document.pages.front().widgets[0].definition;
    std::string error;

    // To the right "Fit" moves as far as its child does: every corrective move overshoots by the same
    // distance, back and forth, with finite non-zero steps. Only the iteration guard ends that sequence.
    mfd::PageDefinition overshooting = loaded.document.pages.front();
    PlaceFitContentCanvasAtTheStartOf(overshooting, mfd::api1::ContainerType::Linear);
    const mfd::Vec2 start = CenterOfAnUnpositionedInsert(overshooting, definition, "Fit");
    const std::string overshootingBefore = AuthoredShape(overshooting);
    const auto overshootingId = mfd::api1::WidgetEditorModel::Insert(
        overshooting, definition, "../widgets/Button.json", "Fit", mfd::Vec2 {start.x + 0.1f, start.y}, error);
    EXPECT_TRUE(overshootingId.empty());
    EXPECT_FALSE(error.empty());
    EXPECT_EQ(AuthoredShape(overshooting), overshootingBefore);

    // A scroll offset authored far beyond the content pins the instance to the viewport edge: every
    // corrective move is as long as the previous one and the resolved center never follows.
    mfd::PageDefinition pinned = loaded.document.pages.front();
    pinned.containers[0].type = mfd::api1::ContainerType::Canvas;
    pinned.containers[0].geometry = {{0.0f, 0.0f}, {1.0f, 0.8f}};
    pinned.containers[0].layoutReferenceSize = pinned.containers[0].geometry.size;
    pinned.containers[0].scrolling.horizontal = mfd::api1::ScrollMode::Automatic;
    pinned.containers[0].scrolling.offset = {1000.0f, 0.0f};
    const std::string pinnedBefore = AuthoredShape(pinned);
    error.clear();
    const auto pinnedId = mfd::api1::WidgetEditorModel::Insert(
        pinned, definition, "../widgets/Button.json", "Panel", mfd::Vec2 {0.6f, 0.0f}, error);
    EXPECT_TRUE(pinnedId.empty());
    EXPECT_FALSE(error.empty());
    EXPECT_EQ(AuthoredShape(pinned), pinnedBefore);
}
TEST_F(WidgetFiles, PositionedInsertReportsARefusalByAnEmptyIdAndAPlacementByTheNewId)
{
    auto loaded = mfd::JsonLoader {}.LoadWindowConfigurationForAuthoring(source / "windows/window.json");
    auto& page = loaded.document.pages.front();
    page.containers[0].type = mfd::api1::ContainerType::Canvas;
    page.containers[0].geometry = {{0.4f, -0.3f}, {1.0f, 0.8f}};
    page.containers[0].layoutReferenceSize = page.containers[0].geometry.size;
    const auto definition = page.widgets[0].definition;
    const std::string original = AuthoredShape(page);
    std::string error;

    // The returned id is the only signal the editor has: it records its Undo snapshot, selects and
    // reports "placed" for a non-empty id only (EditorApplication::InsertWidgetDefinition). That handler
    // has no unit harness, so this test pins the model half of the protocol, not the Undo step itself.
    const auto refused = mfd::api1::WidgetEditorModel::Insert(
        page, definition, "../widgets/Button.json", "Panel", mfd::Vec2 {2.0f * mfd::runtime_validation::kMaxAbsCoordinate, 0.0f}, error);
    EXPECT_TRUE(refused.empty());
    EXPECT_FALSE(error.empty());
    EXPECT_EQ(AuthoredShape(page), original);

    const auto id = mfd::api1::WidgetEditorModel::Insert(
        page, definition, "../widgets/Button.json", "Panel", mfd::Vec2 {0.55f, -0.2f}, error);
    ASSERT_FALSE(id.empty()) << error;
    EXPECT_NE(mfd::api1::WidgetEditorModel::Find(page, id), nullptr);
    EXPECT_NE(AuthoredShape(page), original);
    const mfd::Vec2 center = ResolvedCenter(page, id);
    EXPECT_NEAR(center.x, 0.55f, 0.00001f);
    EXPECT_NEAR(center.y, -0.2f, 0.00001f);
}
TEST_F(WidgetFiles, PositionedInsertSurvivesSaveAndReload)
{
    auto loaded = mfd::JsonLoader {}.LoadWindowConfigurationForAuthoring(source / "windows/window.json");
    auto& page = loaded.document.pages.front();
    page.containers[0].type = mfd::api1::ContainerType::Canvas;
    page.containers[0].geometry = {{0.4f, -0.3f}, {1.0f, 0.8f}};
    page.containers[0].layoutReferenceSize = page.containers[0].geometry.size;
    const auto definition = page.widgets[0].definition;
    const mfd::Vec2 drop {0.55f, -0.2f};
    std::string error;
    const auto id = mfd::api1::WidgetEditorModel::Insert(page, definition, "../widgets/Button.json", "Panel", drop, error);
    ASSERT_FALSE(id.empty()) << error;

    Write(source / "pages/Home.json",
          editor::SerializePageToJsonString(page, loaded.document.reticleLibrary, Layout(loaded), 0U));
    const auto reloaded = mfd::JsonLoader {}.LoadWindowConfigurationForAuthoring(source / "windows/window.json");
    const auto& reloadedPage = reloaded.document.pages.front();
    const auto* widget = mfd::api1::WidgetEditorModel::Find(reloadedPage, id);
    ASSERT_NE(widget, nullptr);
    EXPECT_NEAR(widget->position.x, 0.15f, 0.00001f);
    EXPECT_NEAR(widget->position.y, 0.10f, 0.00001f);
    const mfd::Vec2 center = ResolvedCenter(reloadedPage, id);
    EXPECT_NEAR(center.x, drop.x, 0.00001f);
    EXPECT_NEAR(center.y, drop.y, 0.00001f);
}
TEST(WidgetEditorAbi, PlacementFieldsFollowTheParentContainerType)
{
    RecordingWidgetUi grid;
    auto gridDraft = InstanceDraft("Panel", 2);
    const auto gridTable = grid.Table();
    DrawWidgetInspector(gridTable, gridDraft);
    EXPECT_TRUE(grid.Drew("Grid row"));
    EXPECT_FALSE(grid.Drew("Resize"));
    EXPECT_FALSE(grid.Drew("Position X"));
    EXPECT_FALSE(grid.Drew("Render order"));

    RecordingWidgetUi canvas;
    auto canvasDraft = InstanceDraft("Panel", 0);
    const auto canvasTable = canvas.Table();
    DrawWidgetInspector(canvasTable, canvasDraft);
    EXPECT_TRUE(canvas.Drew("Resize"));
    EXPECT_TRUE(canvas.Drew("Position X"));
    EXPECT_FALSE(canvas.Drew("Grid row"));

    RecordingWidgetUi root;
    auto rootDraft = InstanceDraft("", 0);
    const auto rootTable = root.Table();
    DrawWidgetInspector(rootTable, rootDraft);
    EXPECT_TRUE(root.Drew("Position X"));
    EXPECT_FALSE(root.Drew("Resize"));
    EXPECT_FALSE(root.Drew("Grid row"));
}
TEST(WidgetEditorAbi, ParentIsPickedFromContainersAndLegacyHostsKeepTextEntry)
{
    RecordingWidgetUi current;
    auto draft = InstanceDraft("", 0);
    const auto table = current.Table();
    DrawWidgetInspector(table, draft);
    EXPECT_TRUE(current.Drew("Parent"));
    EXPECT_FALSE(current.Drew("Parent (empty = root)"));

    RecordingWidgetUi legacy;
    auto legacyTable = legacy.Table();
    legacyTable.struct_size = offsetof(MfdWidgetEditorUiV1, begin_section);
    auto legacyDraft = InstanceDraft("Panel", MFD_WIDGET_EDITOR_PARENT_TYPE_UNKNOWN);
    DrawWidgetInspector(legacyTable, legacyDraft);
    EXPECT_TRUE(legacy.Drew("Parent (empty = root)"));
    EXPECT_TRUE(legacy.Drew("Resize"));
    EXPECT_TRUE(legacy.Drew("Grid row"));
    EXPECT_TRUE(legacy.openedSections.empty());
}
TEST(WidgetEditorAbi, UiTableShorterThanItsFirstVersionIsRejectedWithoutCallingAnything)
{
    // One byte short of the table the first hosts shipped: no callback may be read, so none is called,
    // although every callback of the table records its call and one button would report an edit.
    RecordingWidgetUi ui;
    ui.pressedButton = "Override text locally";
    auto table = ui.Table();
    table.struct_size = offsetof(MfdWidgetEditorUiV1, begin_section) - 1U;
    auto draft = InstanceDraft("Panel", 0);
    const auto untouched = draft;
    EXPECT_EQ(DrawWidgetInspector(table, draft), 0U);
    EXPECT_TRUE(ui.labels.empty());
    EXPECT_TRUE(ui.openedSections.empty());
    EXPECT_TRUE(ui.collapsedSections.empty());
    EXPECT_EQ(FirstDraftDifference(untouched, draft), "");

    // Control: one byte more is the first table layout, which draws and reports the pressed button.
    table.struct_size = offsetof(MfdWidgetEditorUiV1, begin_section);
    EXPECT_EQ(DrawWidgetInspector(table, draft) & 1U, 1U);
    EXPECT_FALSE(ui.labels.empty());
}
TEST(WidgetEditorAbi, UiTableThatEndsBeforeTheParentPickerUsesSectionsAndNeverCallsThePicker)
{
    // A host built with sections but before the parent picker passes a table that ends where
    // `parent_picker` now starts. The pointer behind it is not part of that table: it is a callback
    // that records the label "Parent", which proves the editor never calls it.
    RecordingWidgetUi ui;
    auto table = ui.Table();
    table.struct_size = offsetof(MfdWidgetEditorUiV1, parent_picker);
    auto draft = InstanceDraft("Panel", 0);
    DrawWidgetInspector(table, draft);
    EXPECT_NE(std::find(ui.openedSections.begin(), ui.openedSections.end(), "api1_widget_instance"),
              ui.openedSections.end()) << "the section callback is used";
    EXPECT_FALSE(ui.Drew("Instance")) << "a section caption is not drawn as plain text";
    EXPECT_TRUE(ui.Drew("Parent (empty = root)"));
    EXPECT_FALSE(ui.Drew("Parent"));

    // A table that stops inside the picker pointer does not have a picker either.
    RecordingWidgetUi truncated;
    auto truncatedTable = truncated.Table();
    truncatedTable.struct_size = sizeof(MfdWidgetEditorUiV1) - 1U;
    auto truncatedDraft = InstanceDraft("Panel", 0);
    DrawWidgetInspector(truncatedTable, truncatedDraft);
    EXPECT_FALSE(truncated.openedSections.empty());
    EXPECT_TRUE(truncated.Drew("Parent (empty = root)"));
    EXPECT_FALSE(truncated.Drew("Parent"));

    // One byte below the picker tail is not a rejected table: it is the layout before sections.
    RecordingWidgetUi previous;
    auto previousTable = previous.Table();
    previousTable.struct_size = offsetof(MfdWidgetEditorUiV1, parent_picker) - 1U;
    auto previousDraft = InstanceDraft("Panel", 0);
    DrawWidgetInspector(previousTable, previousDraft);
    EXPECT_TRUE(previous.openedSections.empty());
    EXPECT_TRUE(previous.collapsedSections.empty());
    EXPECT_TRUE(previous.Drew("Instance")) << "the section caption is drawn as plain text";
    EXPECT_TRUE(previous.Drew("Parent (empty = root)"));
    EXPECT_FALSE(previous.Drew("Parent"));
}
TEST(WidgetEditorAbi, DraftBuiltBeforeTheParentTypeTailIsReadAsAnUnknownParentType)
{
    // A host built before `parent_type` existed passes a draft that ends where the field now starts.
    // The bytes behind it are not part of its draft: a value that would hide every field proves that
    // the editor does not read them.
    RecordingWidgetUi ui;
    auto draft = InstanceDraft("Panel", 1);
    draft.struct_size = offsetof(MfdWidgetEditorDraftV1, parent_type);
    const auto table = ui.Table();
    EXPECT_EQ(DrawWidgetInspector(table, draft), 0U);
    EXPECT_TRUE(ui.Drew("Resize"));
    EXPECT_TRUE(ui.Drew("Position X"));
    EXPECT_TRUE(ui.Drew("Grid row"));
    EXPECT_TRUE(ui.Drew("Render order"));
    EXPECT_FALSE(ui.Drew("The Linear parent places children in sibling order; there is nothing to set here."));
    EXPECT_EQ(draft.parent_type, 1);

    // The same bytes inside a full-size draft are the parent type and are honoured.
    RecordingWidgetUi current;
    draft.struct_size = sizeof(draft);
    const auto currentTable = current.Table();
    EXPECT_EQ(DrawWidgetInspector(currentTable, draft), 0U);
    EXPECT_FALSE(current.Drew("Resize"));
    EXPECT_FALSE(current.Drew("Position X"));
}
TEST(WidgetEditorAbi, DraftShorterThanItsFirstVersionIsRejectedWithoutDrawing)
{
    RecordingWidgetUi ui;
    ui.pressedButton = "Override text locally";
    auto draft = InstanceDraft("Panel", 0);
    const auto untouched = draft;
    const auto table = ui.Table();
    ASSERT_EQ(DrawWidgetInspector(table, draft) & 1U, 1U);
    ASSERT_EQ(draft.override_text, 1U);

    // One byte short of the structure the first hosts shipped: nothing may be read or written.
    RecordingWidgetUi rejecting;
    rejecting.pressedButton = "Override text locally";
    draft = untouched;
    draft.struct_size = offsetof(MfdWidgetEditorDraftV1, parent_type) - 1U;
    const auto expected = draft;
    const auto rejectingTable = rejecting.Table();
    EXPECT_EQ(DrawWidgetInspector(rejectingTable, draft), 0U);
    EXPECT_TRUE(rejecting.labels.empty());
    EXPECT_TRUE(rejecting.openedSections.empty());
    EXPECT_TRUE(rejecting.collapsedSections.empty());
    EXPECT_EQ(FirstDraftDifference(expected, draft), "");
}
TEST(WidgetEditorAbi, InheritedTextIsShownAndOverrideIsAnExplicitInstanceEdit)
{
    RecordingWidgetUi ui;
    auto draft = InstanceDraft("", 0);
    const auto table = ui.Table();
    EXPECT_EQ(DrawWidgetInspector(table, draft), 0U);
    EXPECT_TRUE(ui.Drew("Text: inherited from the shared definition"));
    EXPECT_TRUE(ui.Drew("OK"));
    EXPECT_FALSE(ui.Drew("Text"));

    RecordingWidgetUi pressing;
    pressing.pressedButton = "Override text locally";
    const auto pressingTable = pressing.Table();
    EXPECT_EQ(DrawWidgetInspector(pressingTable, draft) & 1U, 1U);
    EXPECT_EQ(draft.override_text, 1U);

    RecordingWidgetUi resetting;
    resetting.pressedButton = "Reset text to inherited";
    const auto resettingTable = resetting.Table();
    EXPECT_EQ(DrawWidgetInspector(resettingTable, draft) & 1U, 1U);
    EXPECT_EQ(draft.override_text, 0U);
}
TEST(WidgetEditorAbi, CollapsedSectionsDrawNoFieldAndSharedDefinitionStartsClosed)
{
    RecordingWidgetUi ui;
    ui.sectionsOpen = false;
    auto draft = InstanceDraft("Panel", 2);
    const auto before = draft;
    const auto table = ui.Table();
    EXPECT_EQ(DrawWidgetInspector(table, draft), 0U);
    EXPECT_TRUE(ui.labels.empty());
    EXPECT_EQ(FirstDraftDifference(before, draft), "");
    EXPECT_NE(std::find(ui.collapsedSections.begin(), ui.collapsedSections.end(), "api1_widget_shared_definition"),
              ui.collapsedSections.end());
}
TEST(WidgetEditorDraftPlacement, RootWidgetNeverKeepsThePlacementOfTheWidgetInspectedBefore)
{
    mfd::api1::ContainerDefinition overlay;
    overlay.id = "Overlay";
    overlay.type = mfd::api1::ContainerType::Overlay;
    mfd::api1::ContainerChildPlacement owned;
    owned.childId = "Owned";
    owned.kind = mfd::api1::ContainerChildKind::Widget;
    owned.resizeMode = mfd::api1::ChildResizeMode::Stretch;
    owned.horizontalAlignment = mfd::api1::ContainerAlignment::End;
    owned.verticalAlignment = mfd::api1::ContainerAlignment::Stretch;
    owned.row = 2U;
    owned.column = 3U;
    owned.rowSpan = 4U;
    owned.columnSpan = 5U;
    owned.renderOrder = 6;
    overlay.children.push_back(owned);
    const std::vector<mfd::api1::ContainerDefinition> containers {overlay};

    // The editor keeps one draft across selections: inspect the owned widget first, then a root one.
    MfdWidgetEditorDraftV1 draft {};
    draft.x = 0.25;
    mfd::api1::internal::FillWidgetDraftPlacement(draft, containers, "Owned");
    EXPECT_EQ(draft.resize_mode, static_cast<int32_t>(mfd::api1::ChildResizeMode::Stretch));
    EXPECT_EQ(draft.horizontal_alignment, static_cast<int32_t>(mfd::api1::ContainerAlignment::End));
    EXPECT_EQ(draft.vertical_alignment, static_cast<int32_t>(mfd::api1::ContainerAlignment::Stretch));
    EXPECT_EQ(draft.row, 2.0);
    EXPECT_EQ(draft.column, 3.0);
    EXPECT_EQ(draft.row_span, 4.0);
    EXPECT_EQ(draft.column_span, 5.0);
    EXPECT_EQ(draft.render_order, 6.0);

    mfd::api1::internal::FillWidgetDraftPlacement(draft, containers, "Root");
    const mfd::api1::ContainerChildPlacement defaults {};
    EXPECT_EQ(draft.resize_mode, static_cast<int32_t>(defaults.resizeMode));
    EXPECT_EQ(draft.horizontal_alignment, static_cast<int32_t>(defaults.horizontalAlignment));
    EXPECT_EQ(draft.vertical_alignment, static_cast<int32_t>(defaults.verticalAlignment));
    EXPECT_EQ(draft.row, 0.0);
    EXPECT_EQ(draft.column, 0.0);
    EXPECT_EQ(draft.row_span, 1.0);
    EXPECT_EQ(draft.column_span, 1.0);
    EXPECT_EQ(draft.render_order, 0.0);
    // Only the placement is rewritten.
    EXPECT_EQ(draft.x, 0.25);
}
namespace
{
/** @brief Headless ImGui frames drawing the container rows and the closed preview of the widget parent picker. */
class WidgetParentChoiceRows : public testing::Test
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
    void TearDown() override { ImGui::DestroyContext(context_); }

    static void StoreRenderedText(ImGuiContext*, const char* text)
    {
        *static_cast<std::string*>(ImGui::GetPlatformIO().Platform_ClipboardUserData) = text;
    }

    /** @brief Draws one frame of rows and returns the index of the row picked in it, or the row count. */
    std::size_t DrawRows()
    {
        std::size_t picked = choices_.size();
        rowOrigins_.assign(choices_.size(), ImVec2 {});
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(400.0f, 300.0f));
        ImGui::Begin("Parent choices");
        ImGui::LogToClipboard();
        for (std::size_t index = 0; index < choices_.size(); ++index)
        {
            if (mfd::api1::internal::DrawWidgetParentChoice(index, choices_[index], false)) picked = index;
            rowOrigins_[index] = ImGui::GetItemRectMin();
        }
        ImGui::LogFinish();
        ImGui::End();
        ImGui::Render();
        return picked;
    }

    /** @brief Presses and releases the left button on one row; returns the row the picker reports. */
    std::size_t ClickRow(const std::size_t index)
    {
        DrawRows();
        ImGuiIO& io = ImGui::GetIO();
        io.AddMousePosEvent(rowOrigins_[index].x + 4.0f, rowOrigins_[index].y + 4.0f);
        io.AddMouseButtonEvent(0, true);
        const std::size_t pickedOnPress = DrawRows();
        io.AddMouseButtonEvent(0, false);
        const std::size_t pickedOnRelease = DrawRows();
        return pickedOnPress < choices_.size() ? pickedOnPress : pickedOnRelease;
    }

    /**
     * @brief Draws one frame holding a closed picker combo of a fixed width that previews @p preview.
     * @return Number of vertices of the frame; every drawn glyph adds four.
     */
    int DrawClosedPicker(const std::string& preview)
    {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(400.0f, 300.0f));
        ImGui::Begin("Parent picker");
        ImGui::LogToClipboard();
        ImGui::SetNextItemWidth(kPickerWidth);
        if (mfd::api1::internal::BeginComboWithVerbatimPreview("##value", preview)) ImGui::EndCombo();
        pickerMin_ = ImGui::GetItemRectMin();
        pickerMax_ = ImGui::GetItemRectMax();
        ImGui::LogFinish();
        ImGui::End();
        ImGui::Render();
        return ImGui::GetDrawData()->TotalVtxCount;
    }

    /** @brief Vertices of the last frame that lie on the picker row, right of its preview area. */
    int CountRowVerticesRightOfThePreview() const
    {
        // The arrow button takes one frame height at the right end of the combo.
        const float previewRight = pickerMax_.x - (pickerMax_.y - pickerMin_.y);
        int count = 0;
        for (const ImDrawList* list : ImGui::GetDrawData()->CmdLists)
        {
            for (const ImDrawVert& vertex : list->VtxBuffer)
            {
                const bool onTheRow = vertex.pos.y > pickerMin_.y && vertex.pos.y < pickerMax_.y;
                if (onTheRow && vertex.pos.x > previewRight + 0.5f) ++count;
            }
        }
        return count;
    }

    static constexpr float kPickerWidth = 120.0f;
    std::vector<std::string> choices_;
    std::vector<ImVec2> rowOrigins_;
    std::string renderedText_;
    ImVec2 pickerMin_ {};
    ImVec2 pickerMax_ {};
    ImGuiContext* context_ = nullptr;
};
}
TEST_F(WidgetParentChoiceRows, ContainerIdsSharingATripleHashSuffixAreEachPickable)
{
    // ImGui derives an item id from the text after "###" alone: as labels these ids would be one item.
    choices_ = {"Left###Panel", "Right###Panel"};
    EXPECT_EQ(ClickRow(1U), 1U);
    EXPECT_EQ(ClickRow(0U), 0U);
}
TEST_F(WidgetParentChoiceRows, ContainerIdIsShownWholeEvenAfterADoubleHash)
{
    // ImGui hides the label text after "##": as labels both rows would read "Zone".
    choices_ = {"Zone##A", "Zone##B"};
    DrawRows();
    EXPECT_NE(renderedText_.find("Zone##A"), std::string::npos) << renderedText_;
    EXPECT_NE(renderedText_.find("Zone##B"), std::string::npos) << renderedText_;
}
TEST_F(WidgetParentChoiceRows, ClosedPickerShowsTheContainerIdWholeEvenAfterADoubleHash)
{
    // As the preview argument of ImGui::BeginCombo the id would read "Zone": four glyphs instead of seven.
    DrawClosedPicker("");  // The first frame of a window draws less window chrome than the following ones.
    const int emptyFrame = DrawClosedPicker("");
    const int idFrame = DrawClosedPicker("Zone##A");
    EXPECT_NE(renderedText_.find("Zone##A"), std::string::npos) << renderedText_;
    EXPECT_EQ(idFrame - emptyFrame, 4 * 7) << "one quad for each of the seven characters of the id";
    EXPECT_FLOAT_EQ(pickerMax_.x - pickerMin_.x, kPickerWidth) << "the combo itself is still the last item";

    const int tripleHashFrame = DrawClosedPicker("Left###Panel");
    EXPECT_NE(renderedText_.find("Left###Panel"), std::string::npos) << renderedText_;
    EXPECT_EQ(tripleHashFrame - emptyFrame, 4 * 12);
}
TEST_F(WidgetParentChoiceRows, ClosedPickerClipsALongContainerIdToItsPreviewArea)
{
    DrawClosedPicker("");  // The first frame of a window draws less window chrome than the following ones.
    const int emptyFrame = DrawClosedPicker("");
    const int arrowVertices = CountRowVerticesRightOfThePreview();
    ASSERT_GT(arrowVertices, 0) << "the arrow button is the only thing drawn right of the preview area";

    // 64 wide glyphs need several times the width of the combo.
    const std::string longId(64U, 'W');
    const int longFrame = DrawClosedPicker(longId);
    EXPECT_GT(longFrame - emptyFrame, 0) << "the start of the id is drawn";
    EXPECT_LT(longFrame - emptyFrame, 4 * 64) << "the glyphs beyond the preview area are not drawn";
    EXPECT_EQ(CountRowVerticesRightOfThePreview(), arrowVertices) << "nothing of the id leaves the preview area";
}
