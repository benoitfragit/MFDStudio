#include "mfd/apilevel1/widgets/WidgetEditorModel.h"
#include "mfd/apilevel1/widgets/WidgetEditorAbi.h"
#include "mfd/apilevel1/widgets/WidgetAssetService.h"
#include "mfd/apilevel1/widgets/WidgetJson.h"
#include "mfd/apilevel1/ContainerEditorModel.h"
#include "mfd/apilevel1/ContainerLayoutEngine.h"
#include "EditorPageImportService.h"
#include "EditorUndoHistory.h"
#include "mfd/model/RuntimeBudgets.h"
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <chrono>
#include <fstream>
#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <limits>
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
    std::string error;
    EXPECT_TRUE(mfd::api1::WidgetEditorModel::Insert(
        page, definition, "../widgets/Button.json", "", mfd::Vec2 {nan, 0.0f}, error).empty());
    EXPECT_TRUE(mfd::api1::WidgetEditorModel::Insert(
        page, definition, "../widgets/Button.json", "RemovedPanel", mfd::Vec2 {}, error).empty());
    EXPECT_FALSE(error.empty());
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
TEST_F(WidgetFiles, PositionedInsertIsOneUndoStepAndARefusedOneRecordsNothing)
{
    auto loaded = mfd::JsonLoader {}.LoadWindowConfigurationForAuthoring(source / "windows/window.json");
    auto& page = loaded.document.pages.front();
    page.containers[0].type = mfd::api1::ContainerType::Canvas;
    page.containers[0].geometry = {{0.4f, -0.3f}, {1.0f, 0.8f}};
    page.containers[0].layoutReferenceSize = page.containers[0].geometry.size;
    const auto definition = page.widgets[0].definition;
    const std::string original = AuthoredShape(page);
    editor::UndoHistory<mfd::PageDefinition> history;
    std::string error;

    // Same protocol as the editor: capture, attempt, record only when the model reports success.
    mfd::PageDefinition snapshot = page;
    const auto refused = mfd::api1::WidgetEditorModel::Insert(
        page, definition, "../widgets/Button.json", "Panel", mfd::Vec2 {2.0f * mfd::runtime_validation::kMaxAbsCoordinate, 0.0f}, error);
    if (!refused.empty()) history.Record(std::move(snapshot));
    EXPECT_FALSE(history.CanUndo());
    EXPECT_EQ(AuthoredShape(page), original);

    snapshot = page;
    const auto id = mfd::api1::WidgetEditorModel::Insert(
        page, definition, "../widgets/Button.json", "Panel", mfd::Vec2 {0.55f, -0.2f}, error);
    ASSERT_FALSE(id.empty()) << error;
    history.Record(std::move(snapshot));
    const std::string inserted = AuthoredShape(page);

    auto undone = history.Undo(page);
    ASSERT_TRUE(undone.has_value());
    page = std::move(*undone);
    EXPECT_EQ(AuthoredShape(page), original);
    EXPECT_FALSE(history.CanUndo());

    auto redone = history.Redo(page);
    ASSERT_TRUE(redone.has_value());
    page = std::move(*redone);
    EXPECT_EQ(AuthoredShape(page), inserted);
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
    EXPECT_EQ(std::memcmp(&before, &draft, sizeof(draft)), 0);
    EXPECT_NE(std::find(ui.collapsedSections.begin(), ui.collapsedSections.end(), "api1_widget_shared_definition"),
              ui.collapsedSections.end());
}
