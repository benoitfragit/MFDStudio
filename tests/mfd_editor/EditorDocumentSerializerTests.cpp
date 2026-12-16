/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */

/**
 * @file
 * @brief Unit tests validating editor document serialization helpers.
 */

#include "EditorDocumentSerializer.h"
#include "internal/application/EditorApplicationAuthoringSupport.h"
#include "mfd/apilevel1/widgets/WidgetTypes.h"
#include "mfd/io/JsonLoader.h"
#include "mfd/ipc/UdpLimits.h"
#include "mfd/model/RuntimeBudgets.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

namespace
{
class ScopedTempDir
{
public:
    ScopedTempDir()
    {
        const auto ticks = std::chrono::steady_clock::now().time_since_epoch().count();
        path_ = std::filesystem::temp_directory_path() /
                std::filesystem::path("mfd_editor_tests_" + std::to_string(ticks));
        std::filesystem::create_directories(path_);
    }

    ~ScopedTempDir()
    {
        std::error_code error;
        std::filesystem::remove_all(path_, error);
    }

    [[nodiscard]] const std::filesystem::path& Path() const noexcept { return path_; }

private:
    std::filesystem::path path_;
};
} // namespace

TEST(EditorDocumentSerializerTests, DefaultPathsUseNormalizedPageName)
{
    const auto pagePath = editor::DefaultPageFilePath("/tmp/examples/demo/assets/windows/demo.json", "Page 01");
    const auto templatePath = editor::DefaultTemplateFilePath("/tmp/examples/demo/assets/reticles", "Radar Track");

    const auto expectedPage = std::filesystem::path("/tmp/examples/demo/assets/windows") /
                              std::filesystem::path(mfd::NormalizePageName("Page 01") + ".json");
    const auto expectedTemplate = std::filesystem::path("/tmp/examples/demo/assets/reticles") /
                                  std::filesystem::path(mfd::NormalizePageName("Radar Track") + ".json");

    EXPECT_EQ(pagePath.lexically_normal(), expectedPage.lexically_normal());
    EXPECT_EQ(templatePath.lexically_normal(), expectedTemplate.lexically_normal());
}

TEST(EditorDocumentSerializerTests, DiscoverReticleTemplateFilesLoadsValidJsonTemplates)
{
    ScopedTempDir tempDir;

    const auto validTemplate = tempDir.Path() / "track.json";
    const auto invalidTemplate = tempDir.Path() / "invalid.json";
    const auto nonJson = tempDir.Path() / "note.txt";

    {
        std::ofstream out(validTemplate);
        out << R"({"id":"radar_track","elements":[]})";
    }
    {
        std::ofstream out(invalidTemplate);
        out << R"({"name":"no_id"})";
    }
    {
        std::ofstream out(nonJson);
        out << "ignore";
    }

    editor::EditorFileLayout layout;
    std::string error;
    const bool ok = editor::DiscoverReticleTemplateFiles(tempDir.Path(), layout, &error);

    ASSERT_TRUE(ok);
    ASSERT_TRUE(error.empty());
    ASSERT_EQ(layout.templateFiles.size(), 1U);
    ASSERT_TRUE(layout.templateFiles.find("radar_track") != layout.templateFiles.end());
    EXPECT_EQ(layout.templateFiles.at("radar_track"), validTemplate.lexically_normal());
}

TEST(EditorDocumentSerializerTests, SerializationRejectsRuntimeBoundaryPlusOne)
{
    mfd::WindowAssetDefinition window;
    window.width = mfd::runtime_validation::kMaxWindowExtent;
    window.height = 600;
    editor::EditorFileLayout layout;
    EXPECT_NO_THROW(editor::SerializeWindowToJsonString(window, {}, layout));
    window.width = mfd::runtime_validation::kMaxWindowExtent + 1;
    EXPECT_THROW(editor::SerializeWindowToJsonString(window, {}, layout), std::runtime_error);

    window.width = 800;
    window.commandTransports.udp = mfd::WindowUdpCommandTransport {};
    window.commandTransports.udp->maxPacketSize = mfd::kUdpMaxPayloadBytes;
    EXPECT_NO_THROW(editor::SerializeWindowToJsonString(window, {}, layout));
    window.commandTransports.udp->maxPacketSize = mfd::kUdpMaxPayloadBytes + 1U;
    EXPECT_THROW(editor::SerializeWindowToJsonString(window, {}, layout), std::runtime_error);
}

TEST(EditorDocumentSerializerTests, PrimitiveSerializationRejectsOversizedAndNonFiniteGeometry)
{
    mfd::ReticleGroup reticle;
    reticle.id = "validated";
    mfd::Primitive primitive;
    primitive.id = "path";
    primitive.type = mfd::PrimitiveType::Polyline;
    primitive.geometry = mfd::PolylineGeometry {
        std::vector<mfd::Vec2>(mfd::runtime_validation::kMaxPrimitivePoints, mfd::Vec2 {}), false};
    reticle.primitives.push_back(primitive);
    EXPECT_NO_THROW(editor::SerializeReticleTemplateToJsonString(reticle));

    std::get<mfd::PolylineGeometry>(reticle.primitives.front().geometry).points.push_back({});
    EXPECT_THROW(editor::SerializeReticleTemplateToJsonString(reticle), std::runtime_error);

    reticle.primitives.front().type = mfd::PrimitiveType::Bezier;
    reticle.primitives.front().geometry = mfd::BezierGeometry {
        std::vector<mfd::Vec2>(mfd::runtime_validation::kMaxBezierControlPoints, mfd::Vec2 {}), 32};
    EXPECT_NO_THROW(editor::SerializeReticleTemplateToJsonString(reticle));
    std::get<mfd::BezierGeometry>(reticle.primitives.front().geometry).controlPoints.push_back({});
    EXPECT_THROW(editor::SerializeReticleTemplateToJsonString(reticle), std::runtime_error);

    reticle.primitives.front().geometry = mfd::BezierGeometry {{{0.0f, 0.0f}, {1.0f, 1.0f}}, 32};
    reticle.primitives.front().transform.rotationDegrees = std::numeric_limits<float>::infinity();
    EXPECT_THROW(editor::SerializeReticleTemplateToJsonString(reticle), std::runtime_error);
}

TEST(EditorDocumentSerializerTests, PrimitiveSerializationRejectsLossyModelInvariants)
{
    mfd::ReticleGroup reticle;
    reticle.id = "validated";
    reticle.primitives.emplace_back();
    mfd::Primitive& primitive = reticle.primitives.front();
    primitive.id = "shape";
    primitive.type = mfd::PrimitiveType::Circle;
    primitive.geometry = mfd::LineGeometry {};
    EXPECT_THROW(editor::SerializeReticleTemplateToJsonString(reticle), std::runtime_error);

    primitive.type = mfd::PrimitiveType::Square;
    primitive.geometry = mfd::SquareGeometry {1.0f, 2.0f};
    EXPECT_THROW(editor::SerializeReticleTemplateToJsonString(reticle), std::runtime_error);
}

TEST(EditorDocumentSerializerTests, PageSerializationRejectsInvalidReticleViewAndStrobeValues)
{
    editor::EditorFileLayout layout;
    mfd::PageDefinition page;
    page.name = "validated";

    page.view.center.x = std::numeric_limits<float>::infinity();
    EXPECT_THROW(editor::SerializePageToJsonString(page, {}, layout, 0U), std::runtime_error);
    page.view = {};

    page.staticReticles.emplace_back();
    page.staticReticles.front().overrides.thickness = 0.0f;
    EXPECT_THROW(editor::SerializePageToJsonString(page, {}, layout, 0U), std::runtime_error);
    page.staticReticles.clear();

    page.strobes.emplace_back();
    page.strobes.front().capture.radius = std::numeric_limits<float>::quiet_NaN();
    EXPECT_THROW(editor::SerializePageToJsonString(page, {}, layout, 0U), std::runtime_error);
    page.strobes.front().capture.radius = 0.1f;
    page.strobes.front().magnet.strength = 1.01f;
    EXPECT_THROW(editor::SerializePageToJsonString(page, {}, layout, 0U), std::runtime_error);
}

TEST(EditorDocumentSerializerTests, DiscoverReticleTemplateFilesRejectsCaseInsensitiveDuplicateIds)
{
    ScopedTempDir tempDir;
    const auto firstTemplate = tempDir.Path() / "a_first.json";
    const auto secondTemplate = tempDir.Path() / "z_second.json";
    {
        std::ofstream out(firstTemplate);
        out << R"({"id":"Radar_Track","elements":[]})";
    }
    {
        std::ofstream out(secondTemplate);
        out << R"({"id":"radar_track","elements":[]})";
    }

    editor::EditorFileLayout layout;
    layout.templateFiles.emplace("existing", tempDir.Path() / "existing.json");
    std::string error;
    const bool ok = editor::DiscoverReticleTemplateFiles(tempDir.Path(), layout, &error);

    EXPECT_FALSE(ok);
    EXPECT_NE(error.find("Duplicate reticle template id 'radar_track'"), std::string::npos);
    EXPECT_NE(error.find(firstTemplate.string()), std::string::npos);
    EXPECT_NE(error.find(secondTemplate.string()), std::string::npos);
    ASSERT_EQ(layout.templateFiles.size(), 1U);
    EXPECT_NE(layout.templateFiles.find("existing"), layout.templateFiles.end());

    {
        std::ofstream out(firstTemplate);
        out << R"({"id":"radar_track","elements":[]})";
    }
    {
        std::ofstream out(secondTemplate);
        out << R"({"id":"Radar_Track","elements":[]})";
    }
    error.clear();

    EXPECT_FALSE(editor::DiscoverReticleTemplateFiles(tempDir.Path(), layout, &error));
    EXPECT_NE(error.find("Duplicate reticle template id"), std::string::npos);
    EXPECT_NE(error.find(firstTemplate.string()), std::string::npos);
    EXPECT_NE(error.find(secondTemplate.string()), std::string::npos);
    ASSERT_EQ(layout.templateFiles.size(), 1U);
    EXPECT_NE(layout.templateFiles.find("existing"), layout.templateFiles.end());
}

TEST(EditorDocumentSerializerTests, DiscoverReticleTemplateFilesFailsWhenFolderIsMissing)
{
    editor::EditorFileLayout layout;
    std::string error;

    const bool ok = editor::DiscoverReticleTemplateFiles("/path/that/does/not/exist", layout, &error);

    ASSERT_FALSE(ok);
    ASSERT_FALSE(error.empty());
}

TEST(EditorDocumentSerializerTests, SaveEditorDocumentFailsWhenPageLayoutDoesNotMatchDocument)
{
    mfd::LoadedWindowConfiguration loaded;
    loaded.window.sourceFile = "window.json";
    loaded.window.reticleLibraryFolder = "reticles";
    loaded.document.pages.push_back(mfd::PageDefinition {});

    editor::EditorFileLayout layout;
    std::string error;

    const bool ok = editor::SaveEditorDocument(loaded, layout, &error);

    ASSERT_FALSE(ok);
    EXPECT_NE(error.find("Page file layout does not match"), std::string::npos);
}

TEST(EditorDocumentSerializerTests, SaveEditorDocumentFailsWhenPageHasNoRuntimeLayers)
{
    ScopedTempDir tempDir;

    mfd::LoadedWindowConfiguration loaded;
    loaded.window.sourceFile = tempDir.Path() / "window.json";
    loaded.window.reticleLibraryFolder = tempDir.Path() / "reticles";

    mfd::PageDefinition page;
    page.name = "Radar";
    page.title = "Radar";
    loaded.document.pages.push_back(std::move(page));

    editor::EditorFileLayout layout;
    layout.pageFiles.push_back(tempDir.Path() / "radar.json");

    std::string error;
    const bool ok = editor::SaveEditorDocument(loaded, layout, &error);

    ASSERT_FALSE(ok);
    EXPECT_NE(error.find("non-empty layers array"), std::string::npos);
    EXPECT_FALSE(std::filesystem::exists(loaded.window.sourceFile));
}

TEST(EditorDocumentSerializerTests, SaveEditorDocumentFailsWhenStaticReticleHasNoLayerId)
{
    ScopedTempDir tempDir;

    mfd::LoadedWindowConfiguration loaded;
    loaded.window.sourceFile = tempDir.Path() / "window.json";
    loaded.window.reticleLibraryFolder = tempDir.Path() / "reticles";

    mfd::PageDefinition page;
    page.name = "Radar";
    page.title = "Radar";
    page.layers.push_back(mfd::PageLayerDefinition {"default"});

    mfd::ReticleGroup reticle;
    reticle.id = "track_alpha";
    page.staticReticles.push_back(std::move(reticle));

    loaded.document.pages.push_back(std::move(page));

    editor::EditorFileLayout layout;
    layout.pageFiles.push_back(tempDir.Path() / "radar.json");

    std::string error;
    const bool ok = editor::SaveEditorDocument(loaded, layout, &error);

    ASSERT_FALSE(ok);
    EXPECT_NE(error.find("Static reticle 'track_alpha' must define layerId"), std::string::npos);
    EXPECT_FALSE(std::filesystem::exists(loaded.window.sourceFile));
}

TEST(EditorDocumentSerializerTests, SaveEditorDocumentFailsWhenDynamicBindingTemplateIdIsMissing)
{
    ScopedTempDir tempDir;

    mfd::LoadedWindowConfiguration loaded;
    loaded.window.sourceFile = tempDir.Path() / "window.json";
    loaded.window.reticleLibraryFolder = tempDir.Path() / "reticles";

    mfd::PageDefinition page;
    page.name = "Radar";
    page.title = "Radar";
    page.layers.push_back(mfd::PageLayerDefinition {"default"});
    page.dynamicReticleBindings.push_back(mfd::DynamicReticleLayerBinding {"", "default", 0});
    loaded.document.pages.push_back(std::move(page));

    editor::EditorFileLayout layout;
    layout.pageFiles.push_back(tempDir.Path() / "radar.json");

    std::string error;
    const bool ok = editor::SaveEditorDocument(loaded, layout, &error);

    ASSERT_FALSE(ok);
    EXPECT_NE(error.find("non-empty templateId"), std::string::npos);
    EXPECT_FALSE(std::filesystem::exists(loaded.window.sourceFile));
}

TEST(EditorDocumentSerializerTests, SaveEditorDocumentFailsWhenDynamicBindingLayerIdIsMissing)
{
    ScopedTempDir tempDir;

    mfd::LoadedWindowConfiguration loaded;
    loaded.window.sourceFile = tempDir.Path() / "window.json";
    loaded.window.reticleLibraryFolder = tempDir.Path() / "reticles";

    mfd::PageDefinition page;
    page.name = "Radar";
    page.title = "Radar";
    page.layers.push_back(mfd::PageLayerDefinition {"default"});
    loaded.document.reticleLibrary.emplace("track_template", mfd::ReticleGroup {"track_template"});
    page.dynamicReticleBindings.push_back(mfd::DynamicReticleLayerBinding {"track_template", "", 0});
    loaded.document.pages.push_back(std::move(page));

    editor::EditorFileLayout layout;
    layout.pageFiles.push_back(tempDir.Path() / "radar.json");

    std::string error;
    const bool ok = editor::SaveEditorDocument(loaded, layout, &error);

    ASSERT_FALSE(ok);
    EXPECT_NE(error.find("non-empty layerId"), std::string::npos);
    EXPECT_FALSE(std::filesystem::exists(loaded.window.sourceFile));
}

TEST(EditorDocumentSerializerTests, SaveEditorDocumentFailsWhenDynamicBindingReferencesUnknownLayer)
{
    ScopedTempDir tempDir;

    mfd::LoadedWindowConfiguration loaded;
    loaded.window.sourceFile = tempDir.Path() / "window.json";
    loaded.window.reticleLibraryFolder = tempDir.Path() / "reticles";

    mfd::PageDefinition page;
    page.name = "Radar";
    page.title = "Radar";
    page.layers.push_back(mfd::PageLayerDefinition {"default"});
    loaded.document.reticleLibrary.emplace("track_template", mfd::ReticleGroup {"track_template"});
    page.dynamicReticleBindings.push_back(mfd::DynamicReticleLayerBinding {"track_template", "overlay", 0});
    loaded.document.pages.push_back(std::move(page));

    editor::EditorFileLayout layout;
    layout.pageFiles.push_back(tempDir.Path() / "radar.json");

    std::string error;
    const bool ok = editor::SaveEditorDocument(loaded, layout, &error);

    ASSERT_FALSE(ok);
    EXPECT_NE(error.find("unknown runtime layer 'overlay'"), std::string::npos);
    EXPECT_FALSE(std::filesystem::exists(loaded.window.sourceFile));
}

TEST(EditorDocumentSerializerTests, SaveEditorDocumentFailsWhenPagesShareSameNormalizedName)
{
    ScopedTempDir tempDir;

    mfd::LoadedWindowConfiguration loaded;
    loaded.window.sourceFile = tempDir.Path() / "window.json";
    loaded.window.reticleLibraryFolder = tempDir.Path() / "reticles";

    mfd::PageDefinition pageA;
    pageA.name = "Page1";
    pageA.title = "Page 1";
    pageA.layers.push_back(mfd::PageLayerDefinition {"default"});
    loaded.document.pages.push_back(pageA);

    mfd::PageDefinition pageB;
    pageB.name = "page1";
    pageB.title = "Page 1 copy";
    pageB.layers.push_back(mfd::PageLayerDefinition {"default"});
    loaded.document.pages.push_back(pageB);

    editor::EditorFileLayout layout;
    layout.pageFiles.push_back(tempDir.Path() / "page1.json");
    layout.pageFiles.push_back(tempDir.Path() / "page1_copy.json");

    std::string error;
    const bool ok = editor::SaveEditorDocument(loaded, layout, &error);

    ASSERT_FALSE(ok);
    EXPECT_NE(error.find("Duplicate page name"), std::string::npos);
    EXPECT_FALSE(std::filesystem::exists(loaded.window.sourceFile));
}

TEST(EditorDocumentSerializerTests, SaveEditorDocumentFailsWhenDynamicBindingTemplateIsNotLoaded)
{
    ScopedTempDir tempDir;

    mfd::LoadedWindowConfiguration loaded;
    loaded.window.sourceFile = tempDir.Path() / "window.json";
    loaded.window.reticleLibraryFolder = tempDir.Path() / "reticles";

    mfd::PageDefinition page;
    page.name = "Radar";
    page.title = "Radar";
    page.layers.push_back(mfd::PageLayerDefinition {"default"});
    page.dynamicReticleBindings.push_back(mfd::DynamicReticleLayerBinding {"track_template", "default", 0});
    loaded.document.pages.push_back(std::move(page));

    editor::EditorFileLayout layout;
    layout.pageFiles.push_back(tempDir.Path() / "radar.json");

    std::string error;
    const bool ok = editor::SaveEditorDocument(loaded, layout, &error);

    ASSERT_FALSE(ok);
    EXPECT_NE(error.find("references one unloaded template"), std::string::npos);
    EXPECT_FALSE(std::filesystem::exists(loaded.window.sourceFile));
}

TEST(EditorDocumentSerializerTests, SaveEditorDocumentFailsWhenPageStrobeTemplateIsNotLoaded)
{
    ScopedTempDir tempDir;

    mfd::LoadedWindowConfiguration loaded;
    loaded.window.sourceFile = tempDir.Path() / "window.json";
    loaded.window.reticleLibraryFolder = tempDir.Path() / "reticles";

    mfd::PageDefinition page;
    page.name = "Radar";
    page.title = "Radar";
    page.layers.push_back(mfd::PageLayerDefinition {"default"});

    mfd::PageStrobeDefinition strobe;
    strobe.name = "Primary";
    strobe.normalizedName = mfd::NormalizePageName(strobe.name);
    strobe.reticle.id = "primary_strobe";
    strobe.reticle.sourceTemplateId = "missing_template";
    page.strobes.push_back(std::move(strobe));

    loaded.document.pages.push_back(std::move(page));

    editor::EditorFileLayout layout;
    layout.pageFiles.push_back(tempDir.Path() / "radar.json");

    std::string error;
    const bool ok = editor::SaveEditorDocument(loaded, layout, &error);

    ASSERT_FALSE(ok);
    EXPECT_NE(error.find("references unknown template"), std::string::npos);
    EXPECT_FALSE(std::filesystem::exists(loaded.window.sourceFile));
}

TEST(EditorDocumentSerializerTests, SaveEditorDocumentFailsWhenPageStrobeClippingIsInvalid)
{
    ScopedTempDir tempDir;

    mfd::LoadedWindowConfiguration loaded;
    loaded.window.sourceFile = tempDir.Path() / "window.json";
    loaded.window.reticleLibraryFolder = tempDir.Path() / "reticles";

    mfd::ReticleGroup strobeTemplate;
    strobeTemplate.id = "strobe_template";
    loaded.document.reticleLibrary.emplace(strobeTemplate.id, strobeTemplate);

    mfd::PageDefinition page;
    page.name = "Radar";
    page.title = "Radar";
    page.layers.push_back(mfd::PageLayerDefinition {"default"});

    mfd::PageStrobeDefinition strobe;
    strobe.name = "Primary";
    strobe.normalizedName = mfd::NormalizePageName(strobe.name);
    strobe.reticle.id = "primary_strobe";
    strobe.reticle.sourceTemplateId = "strobe_template";
    strobe.reticle.clipping.mode = mfd::ReticleClipMode::Inner;
    strobe.reticle.clipping.primitiveId = "missing_mask";
    page.strobes.push_back(std::move(strobe));

    loaded.document.pages.push_back(std::move(page));

    editor::EditorFileLayout layout;
    layout.pageFiles.push_back(tempDir.Path() / "radar.json");

    std::string error;
    const bool ok = editor::SaveEditorDocument(loaded, layout, &error);

    ASSERT_FALSE(ok);
    EXPECT_NE(error.find("invalid clipping primitive"), std::string::npos);
    EXPECT_FALSE(std::filesystem::exists(loaded.window.sourceFile));
}

TEST(EditorDocumentSerializerTests, SaveEditorDocumentFailsWhenPageReticleBlinkTypeIsUnknown)
{
    ScopedTempDir tempDir;

    mfd::LoadedWindowConfiguration loaded;
    loaded.window.sourceFile = tempDir.Path() / "window.json";
    loaded.window.reticleLibraryFolder = tempDir.Path() / "reticles";

    mfd::PageDefinition page;
    page.name = "Radar";
    page.title = "Radar";
    page.layers.push_back(mfd::PageLayerDefinition {"default"});

    mfd::ReticleGroup reticle;
    reticle.id = "track_alpha";
    reticle.layerId = "default";
    reticle.blink.enabled = true;
    reticle.blink.typeName = "missing_blink";
    reticle.blink.normalizedTypeName = mfd::NormalizePageName(reticle.blink.typeName);
    page.staticReticles.push_back(std::move(reticle));

    loaded.document.pages.push_back(std::move(page));

    editor::EditorFileLayout layout;
    layout.pageFiles.push_back(tempDir.Path() / "radar.json");

    std::string error;
    const bool ok = editor::SaveEditorDocument(loaded, layout, &error);

    ASSERT_FALSE(ok);
    EXPECT_NE(error.find("unknown blink type"), std::string::npos);
    EXPECT_FALSE(std::filesystem::exists(loaded.window.sourceFile));
}

mfd::ReticleGroup MakeClippingReticle(const bool eraseLayerOnly)
{
    mfd::ReticleGroup reticle;
    reticle.id = "masker";

    mfd::Primitive shape;
    shape.id = "shape";
    shape.type = mfd::PrimitiveType::Circle;
    shape.geometry = mfd::CircleGeometry {0.1f};
    reticle.primitives.push_back(std::move(shape));

    reticle.clipping.mode = mfd::ReticleClipMode::Inner;
    reticle.clipping.primitiveId = "shape";
    reticle.clipping.eraseLayerOnly = eraseLayerOnly;
    return reticle;
}

TEST(EditorDocumentSerializerTests, SerializeReticleWritesClipEraseLayerOnlyOnlyWhenEnabled)
{
    const nlohmann::json disabledNode =
        nlohmann::json::parse(editor::SerializeReticleTemplateToJsonString(MakeClippingReticle(false)));
    ASSERT_TRUE(disabledNode.contains("clipping"));
    // A disabled policy keeps a compact clipping object without the optional flag.
    EXPECT_FALSE(disabledNode.at("clipping").contains("eraseLayerOnly"));

    const nlohmann::json enabledNode =
        nlohmann::json::parse(editor::SerializeReticleTemplateToJsonString(MakeClippingReticle(true)));
    ASSERT_TRUE(enabledNode.contains("clipping"));
    ASSERT_TRUE(enabledNode.at("clipping").contains("eraseLayerOnly"));
    EXPECT_TRUE(enabledNode.at("clipping").at("eraseLayerOnly").get<bool>());
}

TEST(EditorDocumentSerializerTests, SerializeReticleTemplateIncludesTemplateId)
{
    mfd::ReticleGroup reticle;
    reticle.id = "demo_track";

    const std::string jsonText = editor::SerializeReticleTemplateToJsonString(reticle);
    const auto jsonNode = nlohmann::json::parse(jsonText);

    ASSERT_TRUE(jsonNode.contains("id"));
    EXPECT_EQ(jsonNode.at("id").get<std::string>(), "demo_track");
}

TEST(EditorDocumentSerializerTests, SerializeReticleTemplatePersistsPrimitiveReticleSensitivityFlags)
{
    mfd::ReticleGroup reticle;
    reticle.id = "demo_track";

    mfd::Primitive primitive;
    primitive.id = "caption";
    primitive.type = mfd::PrimitiveType::Text;
    primitive.geometry = mfd::TextGeometry {};
    primitive.reticleRotationSensitive = false;
    primitive.reticleScaleSensitive = false;
    reticle.primitives.push_back(std::move(primitive));

    const std::string jsonText = editor::SerializeReticleTemplateToJsonString(reticle);
    const auto jsonNode = nlohmann::json::parse(jsonText);

    ASSERT_TRUE(jsonNode.contains("elements"));
    ASSERT_EQ(jsonNode.at("elements").size(), 1U);
    const auto& element = jsonNode.at("elements").front();
    ASSERT_TRUE(element.contains("reticleRotationSensitive"));
    ASSERT_TRUE(element.contains("reticleScaleSensitive"));
    EXPECT_FALSE(element.at("reticleRotationSensitive").get<bool>());
    EXPECT_FALSE(element.at("reticleScaleSensitive").get<bool>());
}

TEST(EditorDocumentSerializerTests, SerializeReticleTemplateOmitsDefaultCenteredTextAlignment)
{
    mfd::ReticleGroup reticle;
    reticle.id = "text_defaults";

    mfd::Primitive primitive;
    primitive.id = "caption";
    primitive.type = mfd::PrimitiveType::Text;
    primitive.geometry = mfd::TextGeometry {"UTC", 0.04f, 0.002f, mfd::Align::Center};
    reticle.primitives.push_back(std::move(primitive));

    const std::string jsonText = editor::SerializeReticleTemplateToJsonString(reticle);
    const auto jsonNode = nlohmann::json::parse(jsonText);

    ASSERT_EQ(jsonNode.at("elements").size(), 1U);
    EXPECT_FALSE(jsonNode.at("elements").at(0).contains("align"));
}

TEST(EditorDocumentSerializerTests, SerializeReticleTemplateWritesExplicitTextAlignment)
{
    mfd::ReticleGroup reticle;
    reticle.id = "text_alignment";

    mfd::Primitive text;
    text.id = "left_caption";
    text.type = mfd::PrimitiveType::Text;
    text.geometry = mfd::TextGeometry {"UTC", 0.04f, 0.002f, mfd::Align::Left};
    reticle.primitives.push_back(text);

    mfd::Primitive time;
    time.id = "right_clock";
    time.type = mfd::PrimitiveType::Time;
    time.geometry = mfd::TimeGeometry {"%H:%M:%S", true, 0.04f, 0.002f, mfd::Align::Right};
    reticle.primitives.push_back(time);

    const std::string jsonText = editor::SerializeReticleTemplateToJsonString(reticle);
    const auto jsonNode = nlohmann::json::parse(jsonText);

    ASSERT_EQ(jsonNode.at("elements").size(), 2U);
    EXPECT_EQ(jsonNode.at("elements").at(0).at("align").get<std::string>(), "left");
    EXPECT_EQ(jsonNode.at("elements").at(1).at("align").get<std::string>(), "right");
}

TEST(EditorDocumentSerializerTests, SerializeReticleTemplateWritesRingAndArcGeometry)
{
    mfd::ReticleGroup reticle;
    reticle.id = "geometry_demo";

    mfd::Primitive ring;
    ring.id = "scope_ring";
    ring.type = mfd::PrimitiveType::Ring;
    ring.style.filled = true;
    ring.style.lineStyle = mfd::LineStyle::Dotted;
    ring.style.fillColor = mfd::ColorRgba {10, 20, 30, 40};
    ring.geometry = mfd::RingGeometry {0.12f, 0.20f, 48};
    reticle.primitives.push_back(ring);

    mfd::Primitive arc;
    arc.id = "scan_arc";
    arc.type = mfd::PrimitiveType::Arc;
    arc.style.color = mfd::ColorRgba {1, 2, 3, 255};
    arc.style.lineStyle = mfd::LineStyle::Dashed;
    arc.geometry = mfd::ArcGeometry {0.25f, -60.0f, 120.0f, 36};
    reticle.primitives.push_back(arc);

    const std::string jsonText = editor::SerializeReticleTemplateToJsonString(reticle);
    const auto jsonNode = nlohmann::json::parse(jsonText);

    ASSERT_EQ(jsonNode.at("elements").size(), 2U);

    const auto& ringNode = jsonNode.at("elements").at(0);
    EXPECT_EQ(ringNode.at("type").get<std::string>(), "ring");
    EXPECT_FLOAT_EQ(ringNode.at("innerRadius").get<float>(), 0.12f);
    EXPECT_FLOAT_EQ(ringNode.at("outerRadius").get<float>(), 0.20f);
    EXPECT_EQ(ringNode.at("segments").get<int>(), 48);
    EXPECT_TRUE(ringNode.at("filled").get<bool>());
    EXPECT_EQ(ringNode.at("fill").get<std::string>(), "#0A141E28");
    EXPECT_EQ(ringNode.at("lineStyle").get<std::string>(), "dotted");

    const auto& arcNode = jsonNode.at("elements").at(1);
    EXPECT_EQ(arcNode.at("type").get<std::string>(), "arc");
    EXPECT_FLOAT_EQ(arcNode.at("radius").get<float>(), 0.25f);
    EXPECT_FLOAT_EQ(arcNode.at("startAngleDegrees").get<float>(), -60.0f);
    EXPECT_FLOAT_EQ(arcNode.at("endAngleDegrees").get<float>(), 120.0f);
    EXPECT_EQ(arcNode.at("segments").get<int>(), 36);
    EXPECT_EQ(arcNode.at("stroke").get<std::string>(), "#010203FF");
    EXPECT_EQ(arcNode.at("lineStyle").get<std::string>(), "dashed");
}

TEST(EditorDocumentSerializerTests, SerializeReticleTemplateWritesExplicitFalseFilledFlagForFillCapablePrimitive)
{
    mfd::ReticleGroup reticle;
    reticle.id = "rectangle_demo";

    mfd::Primitive rectangle;
    rectangle.id = "box";
    rectangle.type = mfd::PrimitiveType::Rectangle;
    rectangle.style.fillColor = mfd::ColorRgba {0, 0, 0, 255};
    rectangle.style.filled = false;
    rectangle.geometry = mfd::RectangleGeometry {0.24f, 0.14f};
    reticle.primitives.push_back(std::move(rectangle));

    const std::string jsonText = editor::SerializeReticleTemplateToJsonString(reticle);
    const auto jsonNode = nlohmann::json::parse(jsonText);

    ASSERT_EQ(jsonNode.at("elements").size(), 1U);
    const auto& rectangleNode = jsonNode.at("elements").front();
    ASSERT_TRUE(rectangleNode.contains("filled"));
    EXPECT_FALSE(rectangleNode.at("filled").get<bool>());
    EXPECT_EQ(rectangleNode.at("fill").get<std::string>(), "#000000FF");
}

TEST(EditorDocumentSerializerTests, SerializeReticleTemplateWritesUniformSquareAsSingleSize)
{
    mfd::ReticleGroup reticle;
    reticle.id = "square_demo";

    mfd::Primitive square;
    square.id = "marker";
    square.type = mfd::PrimitiveType::Square;
    square.geometry = mfd::SquareGeometry {0.18f, 0.18f};
    reticle.primitives.push_back(std::move(square));

    const std::string jsonText = editor::SerializeReticleTemplateToJsonString(reticle);
    const auto jsonNode = nlohmann::json::parse(jsonText);

    ASSERT_EQ(jsonNode.at("elements").size(), 1U);
    const auto& squareNode = jsonNode.at("elements").front();
    // A square is uniform, so it always round-trips through a single side length
    // and never emits separate width/height keys that could deform it.
    ASSERT_TRUE(squareNode.contains("size"));
    EXPECT_FLOAT_EQ(squareNode.at("size").get<float>(), 0.18f);
    EXPECT_FALSE(squareNode.contains("width"));
    EXPECT_FALSE(squareNode.contains("height"));
}

TEST(EditorDocumentSerializerTests, SerializeReticleTemplateOmitsFilledFlagForNonFillCapablePrimitive)
{
    mfd::ReticleGroup reticle;
    reticle.id = "line_demo";

    mfd::Primitive line;
    line.id = "guide";
    line.type = mfd::PrimitiveType::Line;
    line.style.fillColor = mfd::ColorRgba {255, 0, 0, 255};
    line.style.filled = true;
    line.geometry = mfd::LineGeometry {};
    reticle.primitives.push_back(std::move(line));

    const std::string jsonText = editor::SerializeReticleTemplateToJsonString(reticle);
    const auto jsonNode = nlohmann::json::parse(jsonText);

    ASSERT_EQ(jsonNode.at("elements").size(), 1U);
    const auto& lineNode = jsonNode.at("elements").front();
    EXPECT_FALSE(lineNode.contains("fill"));
    EXPECT_FALSE(lineNode.contains("filled"));
}

TEST(EditorDocumentSerializerTests, SerializeReticleTemplateWritesReticleFillOverrides)
{
    mfd::ReticleGroup reticle;
    reticle.id = "adi_background";
    reticle.overrides.color = mfd::ColorRgba {40, 50, 60, 255};
    reticle.overrides.fillColor = mfd::ColorRgba {70, 80, 90, 200};
    reticle.overrides.filled = true;

    mfd::Primitive rectangle;
    rectangle.id = "background";
    rectangle.type = mfd::PrimitiveType::Rectangle;
    rectangle.geometry = mfd::RectangleGeometry {0.80f, 0.40f};
    reticle.primitives.push_back(std::move(rectangle));

    const std::string jsonText = editor::SerializeReticleTemplateToJsonString(reticle);
    const auto jsonNode = nlohmann::json::parse(jsonText);

    ASSERT_TRUE(jsonNode.contains("stroke"));
    ASSERT_TRUE(jsonNode.contains("fill"));
    ASSERT_TRUE(jsonNode.contains("filled"));
    EXPECT_EQ(jsonNode.at("stroke").get<std::string>(), "#28323CFF");
    EXPECT_EQ(jsonNode.at("fill").get<std::string>(), "#46505AC8");
    EXPECT_TRUE(jsonNode.at("filled").get<bool>());
}

TEST(EditorDocumentSerializerTests, SerializeReticleTemplateWritesImageGeometryAndDrawOnTop)
{
    mfd::ReticleGroup reticle;
    reticle.id = "image_demo";
    reticle.drawOnTop = true;

    mfd::Primitive primitive;
    primitive.id = "badge";
    primitive.type = mfd::PrimitiveType::Image;
    primitive.geometry = mfd::ImageGeometry {std::filesystem::path("/tmp/examples/demo/assets/picture/badge.png"), 0.28f, 0.16f};
    reticle.primitives.push_back(std::move(primitive));

    const std::string jsonText =
        editor::SerializeReticleTemplateToJsonString(reticle, std::filesystem::path("/tmp/examples/demo/assets/reticles"));
    const auto jsonNode = nlohmann::json::parse(jsonText);

    EXPECT_TRUE(jsonNode.at("drawOnTop").get<bool>());
    ASSERT_EQ(jsonNode.at("elements").size(), 1U);
    const auto& imageNode = jsonNode.at("elements").at(0);
    EXPECT_EQ(imageNode.at("type").get<std::string>(), "image");
    EXPECT_EQ(imageNode.at("file").get<std::string>(), "../picture/badge.png");
    EXPECT_FLOAT_EQ(imageNode.at("width").get<float>(), 0.28f);
    EXPECT_FLOAT_EQ(imageNode.at("height").get<float>(), 0.16f);
}

TEST(EditorDocumentSerializerTests, SerializeReticleTemplateWritesExposedPrimitiveFlag)
{
    mfd::ReticleGroup reticle;
    reticle.id = "progress_demo";

    mfd::Primitive primitive;
    primitive.id = "fill_bar";
    primitive.type = mfd::PrimitiveType::Rectangle;
    primitive.exposed = true;
    primitive.geometry = mfd::RectangleGeometry {0.20f, 0.06f};
    reticle.primitives.push_back(std::move(primitive));

    const std::string jsonText = editor::SerializeReticleTemplateToJsonString(reticle);
    const auto jsonNode = nlohmann::json::parse(jsonText);

    ASSERT_EQ(jsonNode.at("elements").size(), 1U);
    EXPECT_TRUE(jsonNode.at("elements").at(0).at("exposed").get<bool>());
}

TEST(EditorDocumentSerializerTests, SerializePageReticleIncludesTemplateOverridesBlinkAndClipReset)
{
    mfd::ReticleGroup templateReticle;
    templateReticle.id = "radar_track";
    templateReticle.clipping.mode = mfd::ReticleClipMode::Inner;
    templateReticle.clipping.primitiveId = "mask";

    mfd::ReticleLibrary library;
    library.emplace(templateReticle.id, templateReticle);

    mfd::ReticleGroup reticle;
    reticle.id = "track_alpha";
    reticle.sourceTemplateId = "radar_track";
    reticle.info.label = "Alpha";
    reticle.info.category = "friendly";
    reticle.visible = false;
    reticle.transform.position = {0.25f, -0.1f};
    reticle.overrides.color = mfd::ColorRgba {1, 2, 3, 255};
    reticle.overrides.thickness = 0.006f;
    reticle.layerId = "tracks";
    reticle.blink.enabled = false;
    reticle.blink.typeName = "slow";
    reticle.clipping.mode = mfd::ReticleClipMode::None;

    mfd::Primitive text;
    text.id = "track_label";
    text.type = mfd::PrimitiveType::Text;
    text.geometry = mfd::TextGeometry {"T42", 0.04f, 0.01f};
    reticle.primitives.push_back(std::move(text));

    const std::string jsonText = editor::SerializePageReticleToJsonString(reticle, library);
    const auto jsonNode = nlohmann::json::parse(jsonText);

    EXPECT_EQ(jsonNode.at("id").get<std::string>(), "track_alpha");
    EXPECT_EQ(jsonNode.at("template").get<std::string>(), "radar_track");
    EXPECT_EQ(jsonNode.at("label").get<std::string>(), "Alpha");
    EXPECT_EQ(jsonNode.at("category").get<std::string>(), "friendly");
    EXPECT_FALSE(jsonNode.at("visible").get<bool>());
    EXPECT_EQ(jsonNode.at("at"), nlohmann::json::array({0.25f, -0.1f}));
    EXPECT_EQ(jsonNode.at("stroke").get<std::string>(), "#010203FF");
    EXPECT_FLOAT_EQ(jsonNode.at("lineWidth").get<float>(), 0.006f);
    EXPECT_EQ(jsonNode.at("layerId").get<std::string>(), "tracks");
    EXPECT_FALSE(jsonNode.at("blink").at("enabled").get<bool>());
    EXPECT_EQ(jsonNode.at("blink").at("type").get<std::string>(), "slow");
    EXPECT_EQ(jsonNode.at("clipping").at("mode").get<std::string>(), "none");
    EXPECT_EQ(jsonNode.at("texts").at("track_label").get<std::string>(), "T42");
    EXPECT_FLOAT_EQ(jsonNode.at("letterSpacings").at("track_label").get<float>(), 0.01f);
}

TEST(EditorDocumentSerializerTests, ExternalStreamPersistsConfigurationWithoutLivePlaybackState)
{
    mfd::ReticleGroup reticle; reticle.id = "video";
    mfd::Primitive primitive; primitive.id = "surface"; primitive.type = mfd::PrimitiveType::ExternalStream;
    mfd::ExternalStreamGeometry geometry;
    geometry.streamId = "camera_a"; geometry.defaultPlayback = mfd::StreamPlayback::Stop;
    geometry.playback = mfd::StreamPlayback::Pause; geometry.stopRevision = 42;
    primitive.geometry = geometry; reticle.primitives.push_back(primitive);
    const auto node = nlohmann::json::parse(editor::SerializeReticleTemplateToJsonString(reticle));
    const auto& stream = node.at("elements").at(0);
    EXPECT_EQ(stream.at("type"), "externalStream"); EXPECT_EQ(stream.at("streamId"), "camera_a");
    EXPECT_EQ(stream.at("defaultPlayback"), "stop");
    EXPECT_FALSE(stream.contains("playback")); EXPECT_FALSE(stream.contains("stopRevision"));
}

TEST(EditorDocumentSerializerTests, TemplateInstanceTransformDoesNotDriftAcrossTenLoadSaveCycles)
{
    ScopedTempDir tempDir;
    const std::filesystem::path windowFile = tempDir.Path() / "window.json";
    const std::filesystem::path pageFile = tempDir.Path() / "page.json";
    const std::filesystem::path templateFolder = tempDir.Path() / "reticles";
    const std::filesystem::path templateFile = templateFolder / "marker.json";
    std::filesystem::create_directories(templateFolder);

    {
        std::ofstream stream(templateFile);
        stream << R"json({
  "id": "marker",
  "at": [0.1, -0.2],
  "angle": 15.0,
  "scale": [2.0, 0.5],
  "elements": []
})json";
    }
    {
        std::ofstream stream(pageFile);
        stream << R"json({
  "name": "Main",
  "title": "Main",
  "layers": [{"id": "default"}],
  "staticReticles": [{
    "id": "instance",
    "template": "marker",
    "layerId": "default",
    "at": [0.2, -0.3],
    "angle": 20.0,
    "scale": [0.5, 3.0]
  }]
})json";
    }
    {
        std::ofstream stream(windowFile);
        stream << R"json({
  "title": "Test",
  "size": [640, 480],
  "reticleLibraryFolder": "reticles",
  "defaultPage": "Main",
  "pages": ["page.json"]
})json";
    }

    editor::EditorFileLayout layout;
    layout.pageFiles.push_back(pageFile);
    layout.templateFiles.emplace("marker", templateFile);
    mfd::JsonLoader loader;
    mfd::LoadedWindowConfiguration loaded = loader.LoadWindowConfiguration(windowFile);
    const mfd::Transform2D expectedWorld = loaded.document.pages.front().staticReticles.front().transform;

    for (int cycle = 0; cycle < 10; ++cycle)
    {
        const std::string pageJson = editor::SerializePageToJsonString(loaded.document.pages.front(),
                                                                       loaded.document.reticleLibrary,
                                                                       layout,
                                                                       0U);
        std::ofstream stream(pageFile);
        ASSERT_TRUE(stream.is_open()) << "cycle " << cycle;
        stream << pageJson;
        stream.close();
        loaded = loader.LoadWindowConfiguration(windowFile);

        const mfd::Transform2D& world = loaded.document.pages.front().staticReticles.front().transform;
        EXPECT_NEAR(world.position.x, expectedWorld.position.x, 0.00001f);
        EXPECT_NEAR(world.position.y, expectedWorld.position.y, 0.00001f);
        EXPECT_NEAR(world.rotationDegrees, expectedWorld.rotationDegrees, 0.00001f);
        EXPECT_NEAR(world.scale.x, expectedWorld.scale.x, 0.00001f);
        EXPECT_NEAR(world.scale.y, expectedWorld.scale.y, 0.00001f);
    }

    std::ifstream pageStream(pageFile);
    const nlohmann::json pageJson = nlohmann::json::parse(pageStream);
    const nlohmann::json& transform = pageJson.at("staticReticles").front();
    EXPECT_NEAR(transform.at("at").at(0).get<float>(), 0.2f, 0.00001f);
    EXPECT_NEAR(transform.at("at").at(1).get<float>(), -0.3f, 0.00001f);
    EXPECT_NEAR(transform.at("angle").get<float>(), 20.0f, 0.00001f);
    EXPECT_NEAR(transform.at("scale").at(0).get<float>(), 0.5f, 0.00001f);
    EXPECT_NEAR(transform.at("scale").at(1).get<float>(), 3.0f, 0.00001f);
}

TEST(EditorDocumentSerializerTests, TemplateInstancePreservesAuthoredTransformWithNonInvertibleTemplateScale)
{
    mfd::ReticleGroup reticleTemplate;
    reticleTemplate.id = "marker";
    reticleTemplate.transform.scale = {0.0f, 2.0f};

    mfd::Transform2D authored;
    authored.position = {0.25f, -0.4f};
    authored.rotationDegrees = 12.0f;
    authored.scale = {3.0f, 0.5f};
    mfd::ReticleGroup instance = mfd::InstantiateReticle(reticleTemplate, "instance", authored);
    instance.layerId = "default";

    mfd::ReticleLibrary library;
    library.emplace(reticleTemplate.id, reticleTemplate);
    const nlohmann::json node =
        nlohmann::json::parse(editor::SerializePageReticleToJsonString(instance, library));

    EXPECT_NEAR(node.at("at").at(0).get<float>(), authored.position.x, 0.00001f);
    EXPECT_NEAR(node.at("at").at(1).get<float>(), authored.position.y, 0.00001f);
    EXPECT_NEAR(node.at("angle").get<float>(), authored.rotationDegrees, 0.00001f);
    EXPECT_NEAR(node.at("scale").at(0).get<float>(), authored.scale.x, 0.00001f);
    EXPECT_NEAR(node.at("scale").at(1).get<float>(), authored.scale.y, 0.00001f);
}

TEST(EditorDocumentSerializerTests, SerializeWindowFallsBackToAbsolutePathsWhenRelativePathsCannotBeComputed)
{
#ifndef _WIN32
    GTEST_SKIP() << "This regression targets Windows path roots";
#else
    mfd::WindowAssetDefinition window;
    window.sourceFile = std::filesystem::path("C:/workspace/window.json");
    window.title = "Demo";
    window.fontFile = std::filesystem::path("D:/assets/fonts/hud.ttf");
    window.reticleLibraryFolder = std::filesystem::path("D:/examples/demo/assets/reticles");

    mfd::PageDefinition page;
    page.name = "Radar";
    page.title = "Radar";
    page.defaultPage = true;

    mfd::MfdDocument document;
    document.pages.push_back(std::move(page));

    editor::EditorFileLayout layout;
    layout.pageFiles.push_back(std::filesystem::path("D:/examples/demo/assets/pages/radar.json"));

    const auto jsonNode = nlohmann::json::parse(editor::SerializeWindowToJsonString(window, document, layout));

    EXPECT_EQ(jsonNode.at("fontFile").get<std::string>(), "D:/assets/fonts/hud.ttf");
    EXPECT_EQ(jsonNode.at("reticleLibraryFolder").get<std::string>(), "D:/examples/demo/assets/reticles");
    ASSERT_EQ(jsonNode.at("pages").size(), 1U);
    EXPECT_EQ(jsonNode.at("pages").at(0).get<std::string>(), "D:/examples/demo/assets/pages/radar.json");
#endif
}

TEST(EditorDocumentSerializerTests, SerializeWindowWritesFeedbackCadenceFields)
{
    mfd::WindowAssetDefinition window;
    window.sourceFile = std::filesystem::path("C:/workspace/window.json");
    window.title = "Demo";
    window.reticleLibraryFolder = std::filesystem::path("reticles");
    window.feedbackFastIntervalSeconds = 0.025f;
    window.feedbackHeartbeatIntervalSeconds = 0.400f;

    mfd::WindowUdpFeedbackTransport feedbackUdp;
    feedbackUdp.enabled = true;
    feedbackUdp.address = "127.0.0.1";
    feedbackUdp.port = 47221;
    feedbackUdp.maxPacketSize = 4096;
    window.feedbackTransports.udp = feedbackUdp;

    mfd::PageDefinition page;
    page.name = "Radar";
    page.title = "Radar";

    mfd::MfdDocument document;
    document.pages.push_back(std::move(page));

    editor::EditorFileLayout layout;
    layout.pageFiles.push_back(std::filesystem::path("C:/workspace/pages/radar.json"));

    const auto jsonNode = nlohmann::json::parse(editor::SerializeWindowToJsonString(window, document, layout));
    ASSERT_TRUE(jsonNode.contains("feedback"));
    const auto& feedbackNode = jsonNode.at("feedback");
    EXPECT_EQ(feedbackNode.at("fastIntervalMs").get<int>(), 25);
    EXPECT_EQ(feedbackNode.at("heartbeatIntervalMs").get<int>(), 400);
    EXPECT_FALSE(feedbackNode.contains("fastIntervalSeconds"));
    EXPECT_FALSE(feedbackNode.contains("heartbeatIntervalSeconds"));
}

TEST(EditorDocumentSerializerTests, SaveEditorDocumentWritesCurrentFilesAndRemovesObsoleteOnes)
{
    ScopedTempDir tempDir;

    const auto windowFile = tempDir.Path() / "demo_window.json";
    const auto pageFile = tempDir.Path() / "radar_page.json";
    const auto stalePageFile = tempDir.Path() / "obsolete_page.json";
    const auto reticleLibraryFolder = tempDir.Path() / "reticles";
    const auto templateFile = reticleLibraryFolder / "radar_track.json";
    const auto staleTemplateFile = reticleLibraryFolder / "obsolete_track.json";

    std::filesystem::create_directories(reticleLibraryFolder);
    {
        std::ofstream stalePage(stalePageFile);
        stalePage << "{}";
    }
    {
        std::ofstream staleTemplate(staleTemplateFile);
        staleTemplate << "{}";
    }

    mfd::LoadedWindowConfiguration loaded;
    loaded.window.sourceFile = windowFile;
    loaded.window.title = "Demo";
    loaded.window.width = 800;
    loaded.window.height = 600;
    loaded.window.positionX = 10;
    loaded.window.positionY = 20;
    loaded.window.targetFps = 75;
    loaded.window.reticleLibraryFolder = reticleLibraryFolder;

    mfd::PageDefinition page;
    page.name = "Radar";
    page.title = "Radar Page";
    page.defaultPage = true;
    page.backgroundColor = mfd::ColorRgba {10, 20, 30, 255};
    page.layers.push_back(mfd::PageLayerDefinition {"default"});
    page.dynamicReticleBindings.push_back(mfd::DynamicReticleLayerBinding {"radar_track", "default", 0});

    mfd::PageStrobeDefinition strobe;
    strobe.name = "Default";
    strobe.normalizedName = mfd::NormalizePageName(strobe.name);
    strobe.reticle.id = "strobe";
    strobe.reticle.sourceTemplateId = "strobe_cursor";
    strobe.capture.shape = mfd::StrobeCaptureShape::Circle;
    strobe.capture.radius = 0.12f;
    strobe.reticle.visible = false;
    strobe.magnet.enabled = true;
    strobe.magnet.radius = 0.2f;
    strobe.magnet.strength = 0.5f;
    strobe.magnet.visualShapeEnabled = true;
    strobe.magnet.visualShape = mfd::StrobeMagnetVisualShape::Square;
    strobe.magnet.visualShapeSize = 0.18f;
    page.strobes.push_back(strobe);
    page.activeStrobeName = strobe.name;
    page.normalizedActiveStrobeName = strobe.normalizedName;

    mfd::ReticleGroup pageReticle;
    pageReticle.id = "page1_ownship";
    pageReticle.sourceTemplateId = "radar_track";
    pageReticle.transform.position = {0.1f, 0.2f};
    pageReticle.layerId = "default";
    page.staticReticles.push_back(std::move(pageReticle));

    loaded.document.pages.push_back(std::move(page));

    mfd::ReticleGroup templateReticle;
    templateReticle.id = "radar_track";
    mfd::Primitive primitive;
    primitive.id = "track_label";
    primitive.type = mfd::PrimitiveType::Text;
    primitive.geometry = mfd::TextGeometry {"INIT", 0.04f, 0.002f};
    templateReticle.primitives.push_back(std::move(primitive));
    loaded.document.reticleLibrary.emplace("radar_track", std::move(templateReticle));
    loaded.document.reticleLibrary.emplace("strobe_cursor", mfd::ReticleGroup {"strobe_cursor"});

    editor::EditorFileLayout layout;
    layout.pageFiles.push_back(pageFile);
    layout.templateFiles.emplace("radar_track", templateFile);
    layout.templateFiles.emplace("strobe_cursor", tempDir.Path() / "reticles" / "strobe_cursor.json");
    layout.removedPageFiles.push_back(stalePageFile);
    layout.removedTemplateFiles.push_back(staleTemplateFile);

    std::string error;
    ASSERT_TRUE(editor::SaveEditorDocument(loaded, layout, &error)) << error;
    EXPECT_TRUE(error.empty());
    EXPECT_TRUE(std::filesystem::exists(windowFile));
    EXPECT_TRUE(std::filesystem::exists(pageFile));
    EXPECT_TRUE(std::filesystem::exists(templateFile));
    EXPECT_FALSE(std::filesystem::exists(stalePageFile));
    EXPECT_FALSE(std::filesystem::exists(staleTemplateFile));

    std::ifstream windowStream(windowFile);
    ASSERT_TRUE(windowStream.is_open());
    const auto windowJson = nlohmann::json::parse(windowStream);
    EXPECT_EQ(windowJson.at("apiLevel").get<std::uint32_t>(), 0U);
    EXPECT_EQ(windowJson.at("title").get<std::string>(), "Demo");
    EXPECT_EQ(windowJson.at("pages").at(0).get<std::string>(), "radar_page.json");
    EXPECT_EQ(windowJson.at("defaultPage").get<std::string>(), "Radar");
    EXPECT_EQ(windowJson.at("reticleLibraryFolder").get<std::string>(), "reticles");

    std::ifstream pageStream(pageFile);
    ASSERT_TRUE(pageStream.is_open());
    const auto pageJson = nlohmann::json::parse(pageStream);
    EXPECT_EQ(pageJson.at("name").get<std::string>(), "Radar");
    EXPECT_EQ(pageJson.at("title").get<std::string>(), "Radar Page");
    EXPECT_EQ(pageJson.at("bg").get<std::string>(), "#0A141EFF");
    ASSERT_TRUE(pageJson.contains("strobes"));
    ASSERT_TRUE(pageJson.at("strobes").is_array());
    ASSERT_EQ(pageJson.at("strobes").size(), 1U);
    EXPECT_EQ(pageJson.at("activeStrobe").get<std::string>(), "Default");
    EXPECT_EQ(pageJson.at("strobes").at(0).at("name").get<std::string>(), "Default");
    EXPECT_EQ(pageJson.at("strobes").at(0).at("template").get<std::string>(), "strobe_cursor");
    EXPECT_FALSE(pageJson.at("strobes").at(0).at("visible").get<bool>());
    EXPECT_TRUE(pageJson.at("strobes").at(0).at("magnet").at("enabled").get<bool>());
    ASSERT_TRUE(pageJson.at("strobes").at(0).at("magnet").contains("visual"));
    EXPECT_TRUE(pageJson.at("strobes").at(0).at("magnet").at("visual").at("enabled").get<bool>());
    EXPECT_EQ(pageJson.at("strobes").at(0).at("magnet").at("visual").at("shape").get<std::string>(), "square");
    EXPECT_FLOAT_EQ(pageJson.at("strobes").at(0).at("magnet").at("visual").at("size").get<float>(), 0.18f);
    ASSERT_TRUE(pageJson.contains("layers"));
    ASSERT_EQ(pageJson.at("layers").size(), 1U);
    EXPECT_EQ(pageJson.at("layers").at(0).at("id").get<std::string>(), "default");
    ASSERT_TRUE(pageJson.contains("dynamicReticleBindings"));
    ASSERT_EQ(pageJson.at("dynamicReticleBindings").size(), 1U);
    EXPECT_EQ(pageJson.at("dynamicReticleBindings").at(0).at("templateId").get<std::string>(), "radar_track");
    EXPECT_EQ(pageJson.at("dynamicReticleBindings").at(0).at("layerId").get<std::string>(), "default");
    EXPECT_EQ(pageJson.at("dynamicReticleBindings").at(0).at("orderInLayer").get<int>(), 0);
    ASSERT_EQ(pageJson.at("staticReticles").size(), 1U);
    EXPECT_EQ(pageJson.at("staticReticles").at(0).at("id").get<std::string>(), "page1_ownship");
    EXPECT_EQ(pageJson.at("staticReticles").at(0).at("template").get<std::string>(), "radar_track");
    EXPECT_EQ(pageJson.at("staticReticles").at(0).at("layerId").get<std::string>(), "default");

    std::ifstream templateStream(templateFile);
    ASSERT_TRUE(templateStream.is_open());
    const auto templateJson = nlohmann::json::parse(templateStream);
    EXPECT_EQ(templateJson.at("id").get<std::string>(), "radar_track");
    ASSERT_EQ(templateJson.at("elements").size(), 1U);

    mfd::JsonLoader loader;
    const mfd::LoadedWindowConfiguration reloaded = loader.LoadWindowConfiguration(windowFile);
    EXPECT_EQ(reloaded.window.apiLevel, mfd::ApiLevel::Legacy);
}

TEST(EditorDocumentSerializerTests, SerializeWindowRejectsUnsupportedApiLevel)
{
    mfd::WindowAssetDefinition window;
    window.apiLevel = static_cast<mfd::ApiLevel>(2U);

    EXPECT_THROW(editor::SerializeWindowToJsonString(window, {}, {}), std::runtime_error);
}

TEST(EditorDocumentSerializerTests, SaveEditorDocumentSerializesPageTitleDisplayChrome)
{
    ScopedTempDir tempDir;

    const auto windowFile = tempDir.Path() / "window.json";
    const auto pageFile = tempDir.Path() / "page.json";

    mfd::LoadedWindowConfiguration loaded;
    loaded.window.sourceFile = windowFile;
    loaded.window.title = "Demo";
    loaded.window.reticleLibraryFolder = tempDir.Path() / "reticles";

    mfd::PageDefinition page;
    page.name = "Radar";
    page.title = "Radar Page";
    page.layers.push_back(mfd::PageLayerDefinition {"default"});
    page.titleDisplay.visible = false;
    page.titleDisplay.transform.position = {-1.15f, 0.84f};
    page.titleDisplay.transform.scale = {1.20f, 0.95f};
    page.titleDisplay.color = mfd::ColorRgba {255, 200, 64, 255};
    page.titleDisplay.lineWidth = 0.0080f;
    page.titleDisplay.lineStyle = mfd::LineStyle::Dotted;
    page.titleDisplay.decoration = mfd::PageTitleDecoration::Frame;
    loaded.document.pages.push_back(std::move(page));

    editor::EditorFileLayout layout;
    layout.pageFiles.push_back(pageFile);

    std::string error;
    ASSERT_TRUE(editor::SaveEditorDocument(loaded, layout, &error)) << error;

    std::ifstream pageStream(pageFile);
    ASSERT_TRUE(pageStream.is_open());
    const auto pageJson = nlohmann::json::parse(pageStream);

    ASSERT_TRUE(pageJson.contains("titleDisplay"));
    const auto& titleDisplayJson = pageJson.at("titleDisplay");
    EXPECT_FALSE(titleDisplayJson.at("visible").get<bool>());
    EXPECT_EQ(titleDisplayJson.at("decoration").get<std::string>(), "frame");
    EXPECT_EQ(titleDisplayJson.at("lineStyle").get<std::string>(), "dotted");
    EXPECT_EQ(titleDisplayJson.at("stroke").get<std::string>(), "#FFC840FF");
    EXPECT_FLOAT_EQ(titleDisplayJson.at("lineWidth").get<float>(), 0.0080f);
    ASSERT_TRUE(titleDisplayJson.contains("at"));
    EXPECT_FLOAT_EQ(titleDisplayJson.at("at").at(0).get<float>(), -1.15f);
    EXPECT_FLOAT_EQ(titleDisplayJson.at("at").at(1).get<float>(), 0.84f);
    ASSERT_TRUE(titleDisplayJson.contains("scale"));
    EXPECT_FLOAT_EQ(titleDisplayJson.at("scale").at(0).get<float>(), 1.20f);
    EXPECT_FLOAT_EQ(titleDisplayJson.at("scale").at(1).get<float>(), 0.95f);
}

TEST(EditorDocumentSerializerTests, PageTitleDisplayDefaultsStartInsideVisiblePage)
{
    const mfd::PageTitleDisplayDefinition defaults {};

    EXPECT_FLOAT_EQ(defaults.transform.position.x, -0.95f);
    EXPECT_FLOAT_EQ(defaults.transform.position.y, 0.925f);
    EXPECT_FLOAT_EQ(defaults.transform.rotationDegrees, 0.0f);
    EXPECT_FLOAT_EQ(defaults.transform.scale.x, 1.0f);
    EXPECT_FLOAT_EQ(defaults.transform.scale.y, 1.0f);
}

TEST(EditorDocumentSerializerTests, SaveEditorDocumentOmitsDefaultPageTitleTransformWhenOnlyDecorationChanges)
{
    ScopedTempDir tempDir;

    const auto windowFile = tempDir.Path() / "window.json";
    const auto pageFile = tempDir.Path() / "page.json";

    mfd::LoadedWindowConfiguration loaded;
    loaded.window.sourceFile = windowFile;
    loaded.window.title = "Demo";
    loaded.window.reticleLibraryFolder = tempDir.Path() / "reticles";

    mfd::PageDefinition page;
    page.name = "Radar";
    page.title = "Radar Page";
    page.layers.push_back(mfd::PageLayerDefinition {"default"});
    page.titleDisplay.decoration = mfd::PageTitleDecoration::Frame;
    loaded.document.pages.push_back(std::move(page));

    editor::EditorFileLayout layout;
    layout.pageFiles.push_back(pageFile);

    std::string error;
    ASSERT_TRUE(editor::SaveEditorDocument(loaded, layout, &error)) << error;

    std::ifstream pageStream(pageFile);
    ASSERT_TRUE(pageStream.is_open());
    const auto pageJson = nlohmann::json::parse(pageStream);

    ASSERT_TRUE(pageJson.contains("titleDisplay"));
    const auto& titleDisplayJson = pageJson.at("titleDisplay");
    EXPECT_EQ(titleDisplayJson.at("decoration").get<std::string>(), "frame");
    EXPECT_FALSE(titleDisplayJson.contains("at"));
}

TEST(EditorDocumentSerializerTests, RecoveryBundleRoundTripsAllAuthoredFiles)
{
    ScopedTempDir tempDir;

    const auto windowFile = tempDir.Path() / "demo_window.json";
    const auto pageFile = tempDir.Path() / "radar_page.json";
    const auto reticleLibraryFolder = tempDir.Path() / "reticles";
    const auto templateFile = reticleLibraryFolder / "radar_track.json";

    mfd::LoadedWindowConfiguration loaded;
    loaded.window.sourceFile = windowFile;
    loaded.window.title = "Demo";
    loaded.window.width = 800;
    loaded.window.height = 600;
    loaded.window.reticleLibraryFolder = reticleLibraryFolder;

    mfd::PageDefinition page;
    page.name = "Radar";
    page.title = "Radar Page";
    page.defaultPage = true;
    page.layers.push_back(mfd::PageLayerDefinition {"default"});

    mfd::ReticleGroup pageReticle;
    pageReticle.id = "page1_ownship";
    pageReticle.sourceTemplateId = "radar_track";
    pageReticle.layerId = "default";
    page.staticReticles.push_back(std::move(pageReticle));
    loaded.document.pages.push_back(std::move(page));

    mfd::ReticleGroup templateReticle;
    templateReticle.id = "radar_track";
    mfd::Primitive primitive;
    primitive.id = "track_label";
    primitive.type = mfd::PrimitiveType::Text;
    primitive.geometry = mfd::TextGeometry {"INIT", 0.04f, 0.002f};
    templateReticle.primitives.push_back(std::move(primitive));
    loaded.document.reticleLibrary.emplace("radar_track", std::move(templateReticle));

    editor::EditorFileLayout layout;
    layout.pageFiles.push_back(pageFile);
    layout.templateFiles.emplace("radar_track", templateFile);

    const std::string bundle = editor::SerializeRecoveryBundleToJsonString(loaded, layout);
    ASSERT_FALSE(bundle.empty());

    // Nothing is on disk yet: the recovery path must materialize every authored file.
    ASSERT_FALSE(std::filesystem::exists(windowFile));

    std::filesystem::path recoveredWindowFile;
    std::string error;
    ASSERT_TRUE(editor::RestoreRecoveryBundle(bundle, tempDir.Path(), recoveredWindowFile, &error)) << error;
    EXPECT_TRUE(error.empty());
    EXPECT_EQ(recoveredWindowFile, windowFile);
    EXPECT_TRUE(std::filesystem::exists(windowFile));
    EXPECT_TRUE(std::filesystem::exists(pageFile));
    EXPECT_TRUE(std::filesystem::exists(templateFile));
    // No staging artifact must be left behind on success.
    EXPECT_FALSE(std::filesystem::exists(std::filesystem::path(windowFile).concat(".recovery_tmp")));

    // The restored tree must reload cleanly through the runtime loader.
    mfd::JsonLoader loader;
    EXPECT_NO_THROW(loader.LoadWindowConfiguration(recoveredWindowFile));
}

TEST(EditorDocumentSerializerTests, RestoreRecoveryBundleRejectsMalformedJson)
{
    std::filesystem::path windowFile;
    std::string error;
    EXPECT_FALSE(editor::RestoreRecoveryBundle("{ not valid json", std::filesystem::temp_directory_path(),
                                               windowFile, &error));
    EXPECT_FALSE(error.empty());
}

TEST(EditorDocumentSerializerTests, RestoreRecoveryBundleRejectsPathOutsideAssetRoot)
{
    ScopedTempDir assetRoot;
    ScopedTempDir outside;

    const auto windowInside = assetRoot.Path() / "window.json";
    const auto escapingFile = outside.Path() / "stolen.json";

    nlohmann::json bundle = nlohmann::json::object();
    bundle["schemaVersion"] = 1;
    bundle["windowFile"] = windowInside.generic_string();
    nlohmann::json files = nlohmann::json::array();
    nlohmann::json entry = nlohmann::json::object();
    entry["path"] = escapingFile.generic_string();
    entry["document"] = nlohmann::json::object();
    files.push_back(std::move(entry));
    bundle["files"] = std::move(files);

    std::filesystem::path recoveredWindowFile;
    std::string error;
    EXPECT_FALSE(
        editor::RestoreRecoveryBundle(bundle.dump(), assetRoot.Path(), recoveredWindowFile, &error));
    EXPECT_FALSE(error.empty());
    // Nothing outside the asset root may be written, and no staging artifact may leak.
    EXPECT_FALSE(std::filesystem::exists(escapingFile));
    EXPECT_FALSE(std::filesystem::exists(std::filesystem::path(escapingFile).concat(".recovery_tmp")));
}

TEST(EditorDocumentSerializerTests, RestoreRecoveryBundleLeavesAuthoredFilesIntactWhenAnEntryEscapes)
{
    ScopedTempDir assetRoot;
    ScopedTempDir outside;

    const auto windowInside = assetRoot.Path() / "window.json";
    const auto validPage = assetRoot.Path() / "pages" / "radar.json";
    const auto escapingFile = outside.Path() / "stolen.json";

    // Seed an existing authored file so we can assert it is never overwritten.
    std::filesystem::create_directories(validPage.parent_path());
    {
        std::ofstream seed(validPage, std::ios::binary | std::ios::trunc);
        seed << "{\"original\":true}\n";
    }

    nlohmann::json bundle = nlohmann::json::object();
    bundle["schemaVersion"] = 1;
    bundle["windowFile"] = windowInside.generic_string();
    nlohmann::json files = nlohmann::json::array();

    nlohmann::json validEntry = nlohmann::json::object();
    validEntry["path"] = validPage.generic_string();
    validEntry["document"] = nlohmann::json {{"replaced", true}};
    files.push_back(std::move(validEntry));

    nlohmann::json escapingEntry = nlohmann::json::object();
    escapingEntry["path"] = escapingFile.generic_string();
    escapingEntry["document"] = nlohmann::json::object();
    files.push_back(std::move(escapingEntry));

    bundle["files"] = std::move(files);

    std::filesystem::path recoveredWindowFile;
    std::string error;
    EXPECT_FALSE(
        editor::RestoreRecoveryBundle(bundle.dump(), assetRoot.Path(), recoveredWindowFile, &error));

    // The escaping entry is rejected during validation, before any write, so the pre-existing authored
    // file keeps its original content and no staging artifact remains.
    std::ifstream check(validPage, std::ios::binary);
    const std::string content((std::istreambuf_iterator<char>(check)), std::istreambuf_iterator<char>());
    EXPECT_NE(content.find("\"original\""), std::string::npos);
    EXPECT_FALSE(std::filesystem::exists(std::filesystem::path(validPage).concat(".recovery_tmp")));
}

TEST(EditorDocumentSerializerTests, SaveRejectsUnsafePageIdentifiersBeforeWriting)
{
    ScopedTempDir assetRoot;
    ScopedTempDir outside;
    const std::filesystem::path sentinel = outside.Path() / "sentinel.json";
    {
        std::ofstream stream(sentinel, std::ios::binary | std::ios::trunc);
        stream << "unchanged\n";
    }

    const std::vector<std::string> unsafeNames = {"../x", "..\\x", "C:\\x", "CON", "a/b", "a\\b"};
    for (const std::string& unsafeName : unsafeNames)
    {
        mfd::LoadedWindowConfiguration loaded;
        loaded.window.sourceFile = assetRoot.Path() / "windows" / "demo.json";
        loaded.window.reticleLibraryFolder = assetRoot.Path() / "reticles";
        mfd::PageDefinition page;
        page.name = unsafeName;
        page.title = "Unsafe";
        page.layers.push_back(mfd::PageLayerDefinition {"default"});
        loaded.document.pages.push_back(std::move(page));

        editor::EditorFileLayout layout;
        layout.pageFiles.push_back(assetRoot.Path() / "pages" / "page.json");
        std::string error;
        EXPECT_FALSE(editor::SaveEditorDocument(loaded, layout, &error)) << unsafeName;
        EXPECT_FALSE(error.empty()) << unsafeName;
        EXPECT_FALSE(std::filesystem::exists(loaded.window.sourceFile));
    }

    std::ifstream stream(sentinel, std::ios::binary);
    const std::string sentinelContent((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
    EXPECT_EQ(sentinelContent, "unchanged\n");
}

TEST(EditorDocumentSerializerTests, SaveRejectsTargetOutsideAssetRootBeforeWriting)
{
    ScopedTempDir assetRoot;
    ScopedTempDir outside;

    mfd::LoadedWindowConfiguration loaded;
    loaded.window.sourceFile = assetRoot.Path() / "windows" / "demo.json";
    loaded.window.reticleLibraryFolder = assetRoot.Path() / "reticles";
    mfd::PageDefinition page;
    page.name = "Radar";
    page.title = "Radar";
    page.layers.push_back(mfd::PageLayerDefinition {"default"});
    loaded.document.pages.push_back(std::move(page));

    const std::filesystem::path escapingPage = outside.Path() / "radar.json";
    editor::EditorFileLayout layout;
    layout.pageFiles.push_back(escapingPage);
    std::string error;
    EXPECT_FALSE(editor::SaveEditorDocument(loaded, layout, &error));
    EXPECT_FALSE(error.empty());
    EXPECT_FALSE(std::filesystem::exists(escapingPage));
    EXPECT_FALSE(std::filesystem::exists(loaded.window.sourceFile));
}

TEST(EditorDocumentSerializerTests, SaveStagingFailurePreservesEveryOriginalFile)
{
    ScopedTempDir assetRoot;
    const std::filesystem::path windowFile = assetRoot.Path() / "windows" / "demo.json";
    const std::filesystem::path blockedPageFolder = assetRoot.Path() / "pages";
    std::filesystem::create_directories(windowFile.parent_path());
    {
        std::ofstream stream(windowFile, std::ios::binary | std::ios::trunc);
        stream << "{\"original\":true}\n";
    }
    {
        std::ofstream stream(blockedPageFolder, std::ios::binary | std::ios::trunc);
        stream << "folder blocker\n";
    }

    mfd::LoadedWindowConfiguration loaded;
    loaded.window.sourceFile = windowFile;
    loaded.window.reticleLibraryFolder = assetRoot.Path() / "reticles";
    mfd::PageDefinition page;
    page.name = "Radar";
    page.title = "Radar";
    page.layers.push_back(mfd::PageLayerDefinition {"default"});
    loaded.document.pages.push_back(std::move(page));

    editor::EditorFileLayout layout;
    layout.pageFiles.push_back(blockedPageFolder / "radar.json");
    std::string error;
    EXPECT_FALSE(editor::SaveEditorDocument(loaded, layout, &error));
    EXPECT_FALSE(error.empty());

    std::ifstream windowStream(windowFile, std::ios::binary);
    const std::string windowContent((std::istreambuf_iterator<char>(windowStream)), std::istreambuf_iterator<char>());
    EXPECT_EQ(windowContent, "{\"original\":true}\n");
    EXPECT_FALSE(std::filesystem::exists(std::filesystem::path(windowFile).concat(".mfd_save_tmp_0")));
    EXPECT_FALSE(std::filesystem::exists(std::filesystem::path(windowFile).concat(".mfd_save_backup_0")));
}

TEST(EditorDocumentSerializerTests, PaletteAndCustomAlphaSurviveJsonRoundTrip)
{
    ScopedTempDir tempDir;
    mfd::PageDefinition page;
    page.name = "Palette";
    page.title = "Palette";
    page.layers.push_back(mfd::PageLayerDefinition {"default"});
    mfd::ReticleGroup reticle;
    reticle.id = "area";
    reticle.layerId = "default";
    mfd::Primitive primitive;
    primitive.id = "box";
    primitive.type = mfd::PrimitiveType::Rectangle;
    primitive.geometry = mfd::RectangleGeometry {0.2f, 0.1f};
    primitive.style.color = *mfd::TryColorPreset(mfd::ColorPreset::Blue);
    primitive.style.fillColor = {80, 160, 255, 180};
    primitive.style.filled = true;
    reticle.primitives.push_back(primitive);
    page.staticReticles.push_back(reticle);
    page.backgroundColor = *mfd::TryColorPreset(mfd::ColorPreset::Black);
    editor::EditorFileLayout layout;
    const auto file = tempDir.Path() / "page.json";
    std::filesystem::create_directory(tempDir.Path() / "reticles");
    layout.pageFiles.push_back(file);
    {
        std::ofstream stream(file);
        const auto pageNode = nlohmann::json::parse(editor::SerializePageToJsonString(page, {}, layout, 0));
        stream << nlohmann::json {{"reticleLibraryFolder", "reticles"}, {"pages", nlohmann::json::array({pageNode})}};
    }
    const auto document = mfd::JsonLoader {}.LoadDocument(file);
    ASSERT_EQ(document.pages.size(), 1U);
    ASSERT_EQ(document.pages.front().staticReticles.size(), 1U);
    const auto& restored = document.pages.front().staticReticles.front();
    EXPECT_FALSE(restored.overrides.color);
    ASSERT_EQ(restored.primitives.size(), 1U);
    const auto& style = restored.primitives.front().style;
    EXPECT_EQ(style.color.g, 120);
    EXPECT_EQ(style.color.b, 255);
    EXPECT_EQ(style.fillColor.r, 80);
    EXPECT_EQ(style.fillColor.g, 160);
    EXPECT_EQ(style.fillColor.b, 255);
    EXPECT_EQ(style.fillColor.a, 180);
}

TEST(EditorDocumentSerializerTests, TextAndClockStrokeWidthsRoundTripAndInheritFromTemplate)
{
    ScopedTempDir folder;
    const auto file = folder.Path() / "caption.json";
    {
        std::ofstream output(file);
        output << R"({"id":"caption","elements":[{"type":"text","text":"UTC"},{"type":"time"}]})";
    }
    const mfd::JsonLoader loader;
    auto reticle = loader.LoadReticleAssets(folder.Path()).at("caption");
    ASSERT_EQ(reticle.primitives.size(), 2U);
    auto& text = std::get<mfd::TextGeometry>(reticle.primitives[0].geometry);
    auto& clock = std::get<mfd::TimeGeometry>(reticle.primitives[1].geometry);
    EXPECT_FALSE(text.useStrokeThickness);
    EXPECT_FALSE(clock.useStrokeThickness);
    const auto legacy = nlohmann::json::parse(editor::SerializeReticleTemplateToJsonString(reticle));
    for (const auto& element : legacy.at("elements"))
    {
        EXPECT_FALSE(element.contains("useStrokeThickness"));
    }

    text.useStrokeThickness = true;
    reticle.primitives[0].style.thickness = 0.007f;
    clock.useStrokeThickness = true;
    reticle.primitives[1].style.thickness = 0.003f;
    {
        std::ofstream output(file);
        output << editor::SerializeReticleTemplateToJsonString(reticle);
    }
    const auto reloaded = loader.LoadReticleAssets(folder.Path()).at("caption");
    const auto instance = mfd::InstantiateReticle(reloaded, "instance", {}, {});
    EXPECT_TRUE(std::get<mfd::TextGeometry>(instance.primitives[0].geometry).useStrokeThickness);
    EXPECT_FLOAT_EQ(instance.primitives[0].style.thickness, 0.007f);
    EXPECT_TRUE(std::get<mfd::TimeGeometry>(instance.primitives[1].geometry).useStrokeThickness);
    EXPECT_FLOAT_EQ(instance.primitives[1].style.thickness, 0.003f);
}

TEST(EditorDocumentSerializerTests, RejectsInvalidAuthoredStrokeWidthsOnBothPrimitiveTypes)
{
    ScopedTempDir folder;
    const auto file = folder.Path() / "invalid.json";
    for (const char* type : {"text", "time"})
    {
        for (const nlohmann::json& invalid : nlohmann::json::array({0, 1, 0.5, "true", nullptr}))
        {
            const nlohmann::json element {{"type", type}, {"useStrokeThickness", invalid}};
            const nlohmann::json asset {{"id", "invalid"}, {"elements", nlohmann::json::array({element})}};
            {
                std::ofstream output(file);
                output << asset;
            }
            EXPECT_THROW(mfd::JsonLoader().LoadReticleAssets(folder.Path()), std::runtime_error)
                << type << " useStrokeThickness " << invalid;
        }
    }
}

TEST(EditorDocumentSerializerTests, RemovingTemplateMaskSurvivesPageAndStrobeReloadAndResave)
{
    ScopedTempDir temp;
    const auto templates = temp.Path() / "reticles";
    std::filesystem::create_directory(templates);
    mfd::MfdDocument document;
    auto& source = document.reticleLibrary["cursor"];
    source.id = "cursor";
    mfd::Primitive circle;
    circle.id = "mask";
    circle.type = mfd::PrimitiveType::Circle;
    circle.geometry = mfd::CircleGeometry {};
    source.primitives.push_back(circle);

    auto& page = document.pages.emplace_back();
    page.name = "Radar";
    page.normalizedName = "radar";
    page.layers.push_back(mfd::PageLayerDefinition {"default"});
    auto& instance = page.staticReticles.emplace_back(mfd::InstantiateReticle(source, "scope"));
    instance.clipping = {mfd::ReticleClipMode::Inner, "mask"};
    instance.layerId = "default";
    auto& strobe = page.strobes.emplace_back();
    strobe.name = "Normal";
    strobe.normalizedName = "normal";
    strobe.reticle = instance;
    strobe.reticle.id = "cursor_strobe";
    editor::app::EraseTemplatePrimitive(document, source, 0, 0);
    EXPECT_TRUE(instance.primitives.empty());
    EXPECT_EQ(strobe.reticle.clipping.mode, mfd::ReticleClipMode::None);

    editor::EditorFileLayout layout;
    const auto path = temp.Path() / "page.json";
    layout.pageFiles.push_back(path);
    std::ofstream(templates / "cursor.json") << editor::SerializeReticleTemplateToJsonString(source);
    std::ofstream(path) << editor::SerializePageToJsonString(page, document.reticleLibrary, layout, 0);
    auto loaded = mfd::JsonLoader{}.LoadPageAsset(path, temp.Path(), templates);
    ASSERT_EQ(loaded.pages.size(), 1U);
    EXPECT_NO_THROW(editor::SerializePageToJsonString(loaded.pages.front(), loaded.reticleLibrary, layout, 0));
}

TEST(EditorDocumentSerializerTests, TextDecorationsRoundTripAndStayAbsentFromUndecoratedText)
{
    ScopedTempDir folder;
    const auto file = folder.Path() / "caption.json";
    {
        std::ofstream output(file);
        output << R"({"id":"caption","elements":[{"type":"text","text":"UTC"},
                     {"type":"text","text":"LOCK","boxed":true,"struckThrough":true}]})";
    }
    const mfd::JsonLoader loader;
    auto reticle = loader.LoadReticleAssets(folder.Path()).at("caption");
    ASSERT_EQ(reticle.primitives.size(), 2U);
    auto& plain = std::get<mfd::TextGeometry>(reticle.primitives[0].geometry);
    const auto& decorated = std::get<mfd::TextGeometry>(reticle.primitives[1].geometry);
    EXPECT_FALSE(mfd::HasTextDecoration(plain.decoration));
    EXPECT_TRUE(decorated.decoration.boxed);
    EXPECT_FALSE(decorated.decoration.crossed);
    EXPECT_FALSE(decorated.decoration.underlined);
    EXPECT_TRUE(decorated.decoration.struckThrough);

    const auto saved = nlohmann::json::parse(editor::SerializeReticleTemplateToJsonString(reticle));
    for (const char* key : {"boxed", "crossed", "underlined", "struckThrough"})
    {
        EXPECT_FALSE(saved.at("elements")[0].contains(key)) << key;
    }
    EXPECT_EQ(saved.at("elements")[1].at("boxed"), true);
    EXPECT_EQ(saved.at("elements")[1].at("struckThrough"), true);
    EXPECT_FALSE(saved.at("elements")[1].contains("crossed"));
    EXPECT_FALSE(saved.at("elements")[1].contains("underlined"));

    plain.decoration.crossed = true;
    plain.decoration.underlined = true;
    {
        std::ofstream output(file);
        output << editor::SerializeReticleTemplateToJsonString(reticle);
    }
    const auto reloaded = loader.LoadReticleAssets(folder.Path()).at("caption");
    const auto instance = mfd::InstantiateReticle(reloaded, "instance", {}, {});
    const mfd::TextDecoration expected {false, true, true, false};
    EXPECT_EQ(std::get<mfd::TextGeometry>(instance.primitives[0].geometry).decoration, expected);
    EXPECT_EQ(std::get<mfd::TextGeometry>(instance.primitives[1].geometry).decoration, decorated.decoration);
}

TEST(EditorDocumentSerializerTests, RejectsTextDecorationFlagsThatAreNotBooleans)
{
    ScopedTempDir folder;
    const auto file = folder.Path() / "invalid.json";
    for (const char* key : {"boxed", "crossed", "underlined", "struckThrough"})
    {
        for (const nlohmann::json& invalid : nlohmann::json::array({0, 1, 0.5, "true", nullptr}))
        {
            const nlohmann::json element {{"type", "text"}, {key, invalid}};
            const nlohmann::json asset {{"id", "invalid"}, {"elements", nlohmann::json::array({element})}};
            {
                std::ofstream output(file);
                output << asset;
            }
            EXPECT_THROW(mfd::JsonLoader().LoadReticleAssets(folder.Path()), std::runtime_error)
                << key << " " << invalid;
        }
    }
}

// F03 (PR #161): Save goes through the asset commit, which never replaces a symbolic link with a regular file.

TEST(EditorDocumentSerializerTests, SaveRefusesAPageFileThatIsALinkAndKeepsTheLinkAndItsTarget)
{
    ScopedTempDir tempDir;
    const auto windowFile = tempDir.Path() / "window.json";
    const auto pageFile = tempDir.Path() / "page.json";
    const auto sharedPage = tempDir.Path() / "shared" / "page.json";
    std::filesystem::create_directories(sharedPage.parent_path());
    {
        std::ofstream stream(sharedPage, std::ios::binary);
        stream << R"json({"name":"Radar"})json";
    }
    std::error_code linkError;
    std::filesystem::create_symlink(sharedPage, pageFile, linkError);
    if (linkError)
    {
        GTEST_SKIP() << "symbolic links cannot be created here";
    }

    mfd::LoadedWindowConfiguration loaded;
    loaded.window.sourceFile = windowFile;
    loaded.window.title = "Demo";
    loaded.window.reticleLibraryFolder = tempDir.Path() / "reticles";
    mfd::PageDefinition page;
    page.name = "Radar";
    page.title = "Radar Page";
    page.layers.push_back(mfd::PageLayerDefinition {"default"});
    loaded.document.pages.push_back(std::move(page));
    editor::EditorFileLayout layout;
    layout.pageFiles.push_back(pageFile);

    std::string error;
    EXPECT_FALSE(editor::SaveEditorDocument(loaded, layout, &error));

    EXPECT_NE(error.find("'" + pageFile.string() + "' is a symbolic link to '" + sharedPage.string() + "'"),
              std::string::npos)
        << error;
    EXPECT_TRUE(std::filesystem::is_symlink(std::filesystem::symlink_status(pageFile)));
    EXPECT_EQ(std::filesystem::read_symlink(pageFile, linkError), sharedPage) << linkError.message();
    std::ifstream sharedStream(sharedPage, std::ios::binary);
    EXPECT_EQ(std::string(std::istreambuf_iterator<char>(sharedStream), std::istreambuf_iterator<char>()),
              R"json({"name":"Radar"})json");
    EXPECT_FALSE(std::filesystem::exists(windowFile)) << "a refused transaction writes no file";
}

// R4C-04 (PR #161): Save writes every file of the window, but only a file whose bytes change goes through the
// transaction. An unchanged file behind a link no longer blocks Save; an edited one is still refused.

namespace
{
/** @brief Reads one file as bytes; empty when it cannot be opened. */
std::string ReadBytes(const std::filesystem::path& file)
{
    std::ifstream stream(file, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
}

/** @brief Writes one file as bytes, creating its folder. */
void WriteBytes(const std::filesystem::path& file, const std::string& bytes)
{
    std::filesystem::create_directories(file.parent_path());
    std::ofstream stream(file, std::ios::binary | std::ios::trunc);
    stream << bytes;
}

/**
 * @brief Moves @p file to @p sharedFile and leaves a symbolic link to it in its place.
 * @return `false` when the platform refuses the link (the caller skips).
 */
bool ReplaceWithLinkTo(const std::filesystem::path& file, const std::filesystem::path& sharedFile)
{
    std::filesystem::create_directories(sharedFile.parent_path());
    std::filesystem::rename(file, sharedFile);
    std::error_code error;
    std::filesystem::create_symlink(sharedFile, file, error);
    if (error)
    {
        std::filesystem::rename(sharedFile, file);
    }
    return !error;
}

/** @brief Tells whether @p path is still a symbolic link that leads to @p target. */
bool IsLinkTo(const std::filesystem::path& path, const std::filesystem::path& target)
{
    std::error_code error;
    return std::filesystem::is_symlink(std::filesystem::symlink_status(path, error)) &&
           std::filesystem::read_symlink(path, error) == target && !error;
}
} // namespace

TEST(EditorDocumentSerializerTests, SaveSkipsAnUnchangedLinkedTemplateAndRefusesItOnceEdited)
{
    ScopedTempDir tempDir;
    const auto windowFile = tempDir.Path() / "window.json";
    const auto pageFile = tempDir.Path() / "page.json";
    const auto templateFile = tempDir.Path() / "reticles" / "radar_track.json";
    const auto sharedTemplate = tempDir.Path() / "shared" / "radar_track.json";

    mfd::LoadedWindowConfiguration loaded;
    loaded.window.sourceFile = windowFile;
    loaded.window.title = "Demo";
    loaded.window.reticleLibraryFolder = templateFile.parent_path();
    mfd::PageDefinition page;
    page.name = "Radar";
    page.title = "Radar Page";
    page.layers.push_back(mfd::PageLayerDefinition {"default"});
    loaded.document.pages.push_back(std::move(page));
    mfd::ReticleGroup templateReticle;
    templateReticle.id = "radar_track";
    mfd::Primitive primitive;
    primitive.id = "track_label";
    primitive.type = mfd::PrimitiveType::Text;
    primitive.geometry = mfd::TextGeometry {"INIT", 0.04f, 0.002f};
    templateReticle.primitives.push_back(std::move(primitive));
    loaded.document.reticleLibrary.emplace("radar_track", std::move(templateReticle));
    editor::EditorFileLayout layout;
    layout.pageFiles.push_back(pageFile);
    layout.templateFiles.emplace("radar_track", templateFile);
    std::string error;
    ASSERT_TRUE(editor::SaveEditorDocument(loaded, layout, &error)) << error;
    if (!ReplaceWithLinkTo(templateFile, sharedTemplate))
    {
        GTEST_SKIP() << "symbolic links cannot be created here";
    }
    const std::string sharedBefore = ReadBytes(sharedTemplate);

    // Another page of the window is edited: the linked template is serialized again, byte for byte.
    loaded.document.pages.front().title = "Edited title";
    EXPECT_TRUE(editor::SaveEditorDocument(loaded, layout, &error)) << error;
    EXPECT_TRUE(IsLinkTo(templateFile, sharedTemplate));
    EXPECT_EQ(ReadBytes(sharedTemplate), sharedBefore);
    EXPECT_NE(ReadBytes(pageFile).find("Edited title"), std::string::npos);

    // The template itself is edited: writing it would replace the link, so nothing is written.
    const std::string pageBefore = ReadBytes(pageFile);
    loaded.document.pages.front().title = "Unsaved title";
    std::get<mfd::TextGeometry>(loaded.document.reticleLibrary.at("radar_track").primitives.front().geometry).text = "EDIT";
    EXPECT_FALSE(editor::SaveEditorDocument(loaded, layout, &error));
    EXPECT_NE(error.find("'" + templateFile.string() + "' is a symbolic link to '" + sharedTemplate.string() + "'"),
              std::string::npos)
        << error;
    EXPECT_TRUE(IsLinkTo(templateFile, sharedTemplate));
    EXPECT_EQ(ReadBytes(sharedTemplate), sharedBefore);
    EXPECT_EQ(ReadBytes(pageFile), pageBefore) << "a refused Save writes no file";
}

TEST(EditorDocumentSerializerTests, SaveTreatsAWidgetDefinitionBehindALinkLikeAPageOrATemplate)
{
    // Widget definitions used to be written at the file the link leads to; they now follow the rule of the others.
    ScopedTempDir tempDir;
    const auto assets = tempDir.Path() / "assets";
    const auto windowFile = assets / "windows" / "window.json";
    const auto definitionFile = assets / "widgets" / "lamp.json";
    const auto sharedDefinition = assets / "shared" / "lamp.json";
    WriteBytes(windowFile, R"json({"title":"Widgets","apiLevel":1,"reticleLibraryFolder":"../reticles",)json"
                           R"json("pages":["../pages/Home.json"],"defaultPage":"Home"})json");
    WriteBytes(assets / "pages" / "Home.json",
               R"json({"name":"Home","layers":[{"id":"main"}],"widgets":[{"id":"Lamp","definition":"../widgets/lamp.json"}]})json");
    WriteBytes(definitionFile,
               R"json({"schemaVersion":1,"id":"lamp","type":"indicator","preferredSize":[0.28,0.1],)json"
               R"json("hitRegion":{"position":[0,0],"size":[0.28,0.1]},"defaults":{"text":"FUEL OK"},)json"
               R"json("visuals":[{"state":"normal","reticle":{"id":"lampVisual","elements":[)json"
               R"json({"id":"Text","type":"text","text":"FUEL","height":0.03}]}}]})json");
    std::filesystem::create_directories(assets / "reticles");
    mfd::LoadedWindowConfiguration loaded;
    ASSERT_NO_THROW(loaded = mfd::JsonLoader {}.LoadWindowConfigurationForAuthoring(windowFile));
    editor::EditorFileLayout layout;
    layout.pageFiles = loaded.window.pageFiles;
    std::string error;
    ASSERT_TRUE(editor::SaveEditorDocument(loaded, layout, &error)) << error;
    if (!ReplaceWithLinkTo(definitionFile, sharedDefinition))
    {
        GTEST_SKIP() << "symbolic links cannot be created here";
    }
    ASSERT_NO_THROW(loaded = mfd::JsonLoader {}.LoadWindowConfigurationForAuthoring(windowFile));
    layout.pageFiles = loaded.window.pageFiles;
    const std::string sharedBefore = ReadBytes(sharedDefinition);

    EXPECT_TRUE(editor::SaveEditorDocument(loaded, layout, &error)) << "an unchanged definition is not written: " << error;
    EXPECT_TRUE(IsLinkTo(definitionFile, sharedDefinition));
    EXPECT_EQ(ReadBytes(sharedDefinition), sharedBefore);

    ASSERT_FALSE(loaded.document.widgetLibrary.empty());
    const auto edited = std::make_shared<mfd::api1::WidgetDefinition>(*loaded.document.widgetLibrary.front());
    edited->defaults.text = "FUEL LOW";
    loaded.document.widgetLibrary.front() = edited;
    loaded.document.pages.front().widgets.front().definition = edited;
    EXPECT_FALSE(editor::SaveEditorDocument(loaded, layout, &error));
    EXPECT_NE(error.find("'" + definitionFile.string() + "' is a symbolic link to '" + sharedDefinition.string() + "'"),
              std::string::npos)
        << error;
    EXPECT_TRUE(IsLinkTo(definitionFile, sharedDefinition));
    EXPECT_EQ(ReadBytes(sharedDefinition), sharedBefore);
}

// R4F-01, R4F-05 (PR #161): Save never writes a file other than the one the document names, checks every folder
// between the asset root and each file it writes, and treats every widget definition alike, used or not.

namespace
{
/**
 * @brief Reads every regular file below one folder, and where every symbolic link below it leads.
 * @return Contents keyed by path and link targets keyed by link path followed by " ->": two equal snapshots
 * prove that no file was written, created or removed and that no link changed.
 */
std::map<std::string, std::string> SnapshotTreeAndLinks(const std::filesystem::path& root)
{
    std::map<std::string, std::string> snapshot;
    for (const std::filesystem::directory_entry& entry : std::filesystem::recursive_directory_iterator(root))
    {
        if (entry.is_symlink())
        {
            snapshot.emplace(entry.path().generic_string() + " ->",
                             std::filesystem::read_symlink(entry.path()).generic_string());
        }
        if (entry.is_regular_file())
        {
            snapshot.emplace(entry.path().generic_string(), ReadBytes(entry.path()));
        }
    }
    return snapshot;
}

/**
 * @brief Tells whether this system resolves @p named, which holds `..` after a folder link, to @p followed.
 * @note POSIX follows the link first, so `link/..` is the parent of the folder the link leads to. Windows folds
 * `..` lexically before it resolves anything, so the folded file is the file every program opens and there is
 * no other file to protect. Tests of the POSIX case skip there with this reason.
 */
bool FollowsLinksBeforeParentReferences(const std::filesystem::path& named, const std::filesystem::path& followed)
{
    std::error_code error;
    return std::filesystem::equivalent(named, followed, error) && !error;
}

/** @brief Skip reason of the tests that need @ref FollowsLinksBeforeParentReferences. */
constexpr const char* kParentReferencesFoldedFirst =
    "this system folds `..` before it follows links (Windows): the folded file is the file every program opens";

/** @brief A widget definition file of one lamp whose default text is @p text. */
std::string LampDefinition(const std::string& text)
{
    return R"json({"schemaVersion":1,"id":"lamp","type":"indicator","preferredSize":[0.28,0.1],)json"
           R"json("hitRegion":{"position":[0,0],"size":[0.28,0.1]},"defaults":{"text":")json" +
           text +
           R"json("},"visuals":[{"state":"normal","reticle":{"id":"lampVisual","elements":[)json"
           R"json({"id":"Text","type":"text","text":"FUEL","height":0.03}]}}]})json";
}

/** @brief Replaces the definition of the first library entry, and of the instances using it, by an edited copy. */
void EditFirstWidgetDefinition(mfd::LoadedWindowConfiguration& loaded, const std::string& text)
{
    const auto edited = std::make_shared<mfd::api1::WidgetDefinition>(*loaded.document.widgetLibrary.front());
    edited->defaults.text = text;
    for (mfd::PageDefinition& page : loaded.document.pages)
    {
        for (mfd::api1::WidgetInstance& widget : page.widgets)
        {
            if (widget.definition == loaded.document.widgetLibrary.front())
            {
                widget.definition = edited;
            }
        }
    }
    loaded.document.widgetLibrary.front() = edited;
}
} // namespace

TEST(EditorDocumentSerializerTests, SaveNeverWritesAWidgetDefinitionIntoAnotherFileBehindALinkedPageFolder)
{
    // The reviewer's scenario: `assets/pages` leads to `assets/variant/pages`, and the page names
    // `../widgets/lamp.json`, which is `assets/variant/widgets/lamp.json` on POSIX. `assets/widgets/lamp.json` is
    // another file. Windows folds `..` first and loads that other file; the page behind the link is refused alike.
    ScopedTempDir tempDir;
    const auto assets = tempDir.Path() / "assets";
    const auto windowFile = assets / "windows" / "window.json";
    const auto realPages = assets / "variant" / "pages";
    const auto loadedDefinition = assets / "variant" / "widgets" / "lamp.json";
    const auto otherDefinition = assets / "widgets" / "lamp.json";
    WriteBytes(windowFile, R"json({"title":"Widgets","apiLevel":1,"reticleLibraryFolder":"../reticles",)json"
                           R"json("pages":["../pages/Home.json"],"defaultPage":"Home"})json");
    WriteBytes(realPages / "Home.json",
               R"json({"name":"Home","layers":[{"id":"main"}],"widgets":[{"id":"Lamp","definition":"../widgets/lamp.json"}]})json");
    WriteBytes(loadedDefinition, LampDefinition("VARIANT"));
    WriteBytes(otherDefinition, LampDefinition("MAINLINE"));
    std::filesystem::create_directories(assets / "reticles");
    std::error_code linkError;
    std::filesystem::create_directory_symlink(realPages, assets / "pages", linkError);
    if (linkError)
    {
        GTEST_SKIP() << "symbolic links to folders cannot be created here";
    }
    mfd::LoadedWindowConfiguration loaded;
    ASSERT_NO_THROW(loaded = mfd::JsonLoader {}.LoadWindowConfigurationForAuthoring(windowFile));
    ASSERT_FALSE(loaded.document.widgetLibrary.empty());
    editor::EditorFileLayout layout;
    layout.pageFiles = loaded.window.pageFiles;
    const std::map<std::string, std::string> before = SnapshotTreeAndLinks(tempDir.Path());
    std::string error;

    // Without an edit: Save normalizes the hand-written page, which lies behind the linked folder.
    EXPECT_FALSE(editor::SaveEditorDocument(loaded, layout, &error));
    EXPECT_NE(error.find("on the path of"), std::string::npos) << error;
    EXPECT_EQ(SnapshotTreeAndLinks(tempDir.Path()), before);

    // With an edited definition.
    EditFirstWidgetDefinition(loaded, "EDITED");
    EXPECT_FALSE(editor::SaveEditorDocument(loaded, layout, &error));
    EXPECT_NE(error.find("The folder '" + (assets / "pages").string() + "' on the path of"), std::string::npos) << error;
    EXPECT_EQ(SnapshotTreeAndLinks(tempDir.Path()), before) << "no file was written, and the other definition kept its bytes";
}

TEST(EditorDocumentSerializerTests, SaveRefusesALibraryOnlyWidgetDefinitionBehindALink)
{
    ScopedTempDir tempDir;
    const auto assets = tempDir.Path() / "assets";
    const auto windowFile = assets / "windows" / "window.json";
    const auto definitionFile = assets / "widgets" / "lamp.json";
    const auto sharedDefinition = assets / "shared" / "lamp.json";
    WriteBytes(windowFile, R"json({"title":"Widgets","apiLevel":1,"reticleLibraryFolder":"../reticles",)json"
                           R"json("pages":["../pages/Home.json"],"defaultPage":"Home"})json");
    WriteBytes(assets / "pages" / "Home.json",
               R"json({"name":"Home","layers":[{"id":"main"}],"widgets":[{"id":"Lamp","definition":"../widgets/lamp.json"}]})json");
    WriteBytes(definitionFile, LampDefinition("FUEL OK"));
    std::filesystem::create_directories(assets / "reticles");
    mfd::LoadedWindowConfiguration loaded;
    ASSERT_NO_THROW(loaded = mfd::JsonLoader {}.LoadWindowConfigurationForAuthoring(windowFile));
    editor::EditorFileLayout layout;
    layout.pageFiles = loaded.window.pageFiles;
    std::string error;
    ASSERT_TRUE(editor::SaveEditorDocument(loaded, layout, &error)) << error;
    if (!ReplaceWithLinkTo(definitionFile, sharedDefinition))
    {
        GTEST_SKIP() << "symbolic links cannot be created here";
    }
    ASSERT_NO_THROW(loaded = mfd::JsonLoader {}.LoadWindowConfigurationForAuthoring(windowFile));
    layout.pageFiles = loaded.window.pageFiles;
    const std::map<std::string, std::string> before = SnapshotTreeAndLinks(tempDir.Path());

    // The last instance is deleted in the editor, then the definition is edited.
    loaded.document.pages.front().widgets.clear();
    EditFirstWidgetDefinition(loaded, "FUEL LOW");
    EXPECT_FALSE(editor::SaveEditorDocument(loaded, layout, &error)) << "the definition was written through the link";
    EXPECT_NE(error.find("'" + definitionFile.string() + "' is a symbolic link to '" + sharedDefinition.string() + "'"),
              std::string::npos)
        << error;
    EXPECT_EQ(SnapshotTreeAndLinks(tempDir.Path()), before);
}

TEST(EditorDocumentSerializerTests, SaveChecksTheFoldersBetweenTheAssetRootAndEveryFileItWrites)
{
    ScopedTempDir tempDir;
    const auto assets = tempDir.Path() / "assets";
    const auto windowFile = assets / "windows" / "window.json";
    const auto pageFile = assets / "pages" / "radar.json";
    const auto movedPages = assets / "shared" / "pages";
    mfd::LoadedWindowConfiguration loaded;
    loaded.window.sourceFile = windowFile;
    loaded.window.title = "Demo";
    loaded.window.reticleLibraryFolder = assets / "reticles";
    mfd::PageDefinition page;
    page.name = "Radar";
    page.title = "Radar Page";
    page.layers.push_back(mfd::PageLayerDefinition {"default"});
    loaded.document.pages.push_back(std::move(page));
    editor::EditorFileLayout layout;
    layout.pageFiles.push_back(pageFile);
    std::string error;
    ASSERT_TRUE(editor::SaveEditorDocument(loaded, layout, &error)) << error;
    std::filesystem::create_directories(movedPages.parent_path());
    std::filesystem::rename(pageFile.parent_path(), movedPages);
    std::error_code linkError;
    std::filesystem::create_directory_symlink(movedPages, pageFile.parent_path(), linkError);
    if (linkError)
    {
        GTEST_SKIP() << "symbolic links to folders cannot be created here";
    }

    // The page behind the linked folder keeps its bytes: only the window is written.
    loaded.window.title = "Edited window";
    EXPECT_TRUE(editor::SaveEditorDocument(loaded, layout, &error)) << error;
    EXPECT_NE(ReadBytes(windowFile).find("Edited window"), std::string::npos);

    // The page is edited: writing it through the linked folder is refused, and nothing is written.
    const std::map<std::string, std::string> before = SnapshotTreeAndLinks(tempDir.Path());
    loaded.window.title = "Unsaved window";
    loaded.document.pages.front().title = "Edited page";
    EXPECT_FALSE(editor::SaveEditorDocument(loaded, layout, &error));
    EXPECT_NE(error.find("The folder '" + pageFile.parent_path().string() + "' on the path of '" + pageFile.string() +
                         "' is a symbolic link to '" + movedPages.string() + "'"),
              std::string::npos)
        << error;
    EXPECT_EQ(SnapshotTreeAndLinks(tempDir.Path()), before);
}

TEST(EditorDocumentSerializerTests, SaveWritesAnUnchangedPageBehindALinkedFolderNowhereAndRefusesItsEditedDefinition)
{
    // The page keeps its bytes, so only the widget definition decides: its named path `pages/../widgets/lamp.json`
    // folds lexically into `assets/widgets/lamp.json`, another file, while the system opens the variant file.
    ScopedTempDir tempDir;
    const auto assets = tempDir.Path() / "assets";
    const auto windowFile = assets / "windows" / "window.json";
    const auto realPages = assets / "variant" / "pages";
    const auto loadedDefinition = assets / "variant" / "widgets" / "lamp.json";
    const auto otherDefinition = assets / "widgets" / "lamp.json";
    WriteBytes(windowFile, R"json({"title":"Widgets","apiLevel":1,"reticleLibraryFolder":"../reticles",)json"
                           R"json("pages":["../variant/pages/Home.json"],"defaultPage":"Home"})json");
    WriteBytes(realPages / "Home.json",
               R"json({"name":"Home","layers":[{"id":"main"}],"widgets":[{"id":"Lamp","definition":"../widgets/lamp.json"}]})json");
    WriteBytes(loadedDefinition, LampDefinition("VARIANT"));
    std::filesystem::create_directories(assets / "reticles");
    mfd::LoadedWindowConfiguration loaded;
    ASSERT_NO_THROW(loaded = mfd::JsonLoader {}.LoadWindowConfigurationForAuthoring(windowFile));
    editor::EditorFileLayout layout;
    layout.pageFiles = loaded.window.pageFiles;
    std::string error;
    ASSERT_TRUE(editor::SaveEditorDocument(loaded, layout, &error)) << error;
    std::error_code linkError;
    std::filesystem::create_directory_symlink(realPages, assets / "pages", linkError);
    if (linkError)
    {
        GTEST_SKIP() << "symbolic links to folders cannot be created here";
    }
    WriteBytes(windowFile, R"json({"title":"Widgets","apiLevel":1,"reticleLibraryFolder":"../reticles",)json"
                           R"json("pages":["../pages/Home.json"],"defaultPage":"Home"})json");
    WriteBytes(otherDefinition, LampDefinition("MAINLINE"));
    if (!FollowsLinksBeforeParentReferences(assets / "pages" / ".." / "widgets" / "lamp.json", loadedDefinition))
    {
        GTEST_SKIP() << kParentReferencesFoldedFirst;
    }
    ASSERT_NO_THROW(loaded = mfd::JsonLoader {}.LoadWindowConfigurationForAuthoring(windowFile));
    layout.pageFiles = loaded.window.pageFiles;
    const std::string loadedBefore = ReadBytes(loadedDefinition);
    const std::string otherBefore = ReadBytes(otherDefinition);

    // Nothing edited: the page and the definition keep their bytes and are not written.
    EXPECT_TRUE(editor::SaveEditorDocument(loaded, layout, &error)) << error;
    EXPECT_EQ(ReadBytes(loadedDefinition), loadedBefore);
    EXPECT_EQ(ReadBytes(otherDefinition), otherBefore);

    // The definition is edited: it would be written through the linked folder, so nothing is written.
    const std::map<std::string, std::string> before = SnapshotTreeAndLinks(tempDir.Path());
    EditFirstWidgetDefinition(loaded, "EDITED");
    EXPECT_FALSE(editor::SaveEditorDocument(loaded, layout, &error));
    EXPECT_NE(error.find("The folder '" + (assets / "pages").string() + "' on the path of"), std::string::npos) << error;
    EXPECT_EQ(SnapshotTreeAndLinks(tempDir.Path()), before) << "no file was written, and the other definition kept its bytes";
}

// R4V3-N3, N4, N5 (PR #161): a definition read through a link serializes its images against the folder of the
// file read; Recover checks folders as Save does; and no spelling of the root skips that check.

namespace
{
/** @brief A lamp definition whose visual draws `img/lamp.png`, relative to the folder of the definition file. */
std::string LampDefinitionWithImage(const std::string& text)
{
    return R"json({"schemaVersion":1,"id":"lamp","type":"indicator","preferredSize":[0.28,0.1],)json"
           R"json("hitRegion":{"position":[0,0],"size":[0.28,0.1]},"defaults":{"text":")json" +
           text +
           R"json("},"visuals":[{"state":"normal","reticle":{"id":"lampVisual","elements":[)json"
           R"json({"id":"Text","type":"text","text":"FUEL","height":0.03},)json"
           R"json({"id":"Icon","type":"image","file":"img/lamp.png","size":0.05}]}}]})json";
}

/** @brief Keys of @p after whose value differs from @p before, added or removed keys included. */
std::vector<std::string> ChangedEntries(const std::map<std::string, std::string>& before,
                                        const std::map<std::string, std::string>& after)
{
    std::vector<std::string> changed;
    for (const auto& entry : after)
    {
        const auto previous = before.find(entry.first);
        if (previous == before.end() || previous->second != entry.second)
        {
            changed.push_back(entry.first);
        }
    }
    for (const auto& entry : before)
    {
        if (after.find(entry.first) == after.end())
        {
            changed.push_back(entry.first);
        }
    }
    return changed;
}
} // namespace

TEST(EditorDocumentSerializerTests, SaveSkipsAnUnchangedLinkedDefinitionWithARelativeImage)
{
    ScopedTempDir tempDir;
    const auto assets = tempDir.Path() / "assets";
    const auto windowFile = assets / "windows" / "window.json";
    const auto pageFile = assets / "pages" / "Home.json";
    const auto sharedDefinition = assets / "shared" / "lamp.json";
    WriteBytes(windowFile, R"json({"title":"Widgets","apiLevel":1,"reticleLibraryFolder":"../reticles",)json"
                           R"json("pages":["../pages/Home.json"],"defaultPage":"Home"})json");
    WriteBytes(pageFile,
               R"json({"name":"Home","layers":[{"id":"main"}],"widgets":[{"id":"Lamp","definition":"../shared/lamp.json"}]})json");
    WriteBytes(sharedDefinition, LampDefinitionWithImage("FUEL OK"));
    WriteBytes(assets / "shared" / "img" / "lamp.png", "PNG");
    std::filesystem::create_directories(assets / "reticles");
    mfd::LoadedWindowConfiguration loaded;
    ASSERT_NO_THROW(loaded = mfd::JsonLoader {}.LoadWindowConfigurationForAuthoring(windowFile));
    editor::EditorFileLayout layout;
    layout.pageFiles = loaded.window.pageFiles;
    std::string error;
    ASSERT_TRUE(editor::SaveEditorDocument(loaded, layout, &error)) << error;

    // The page now names the definition through a file link in another folder than the definition's own.
    std::error_code linkError;
    std::filesystem::create_directories(assets / "widgets");
    std::filesystem::create_symlink(sharedDefinition, assets / "widgets" / "lamp.json", linkError);
    if (linkError)
    {
        GTEST_SKIP() << "symbolic links cannot be created here";
    }
    std::string page = ReadBytes(pageFile);
    page.replace(page.find("../shared/lamp.json"), std::string("../shared/lamp.json").size(), "../widgets/lamp.json");
    WriteBytes(pageFile, page);
    ASSERT_NO_THROW(loaded = mfd::JsonLoader {}.LoadWindowConfigurationForAuthoring(windowFile));
    layout.pageFiles = loaded.window.pageFiles;
    const std::map<std::string, std::string> before = SnapshotTreeAndLinks(tempDir.Path());

    // Only the window is edited: the definition serializes to the bytes it holds, image path included.
    loaded.window.title = "Edited window";
    EXPECT_TRUE(editor::SaveEditorDocument(loaded, layout, &error)) << error;
    EXPECT_EQ(ChangedEntries(before, SnapshotTreeAndLinks(tempDir.Path())),
              std::vector<std::string> {windowFile.generic_string()});
}

TEST(EditorDocumentSerializerTests, RecoverChecksTheFoldersBetweenTheAssetRootAndEveryFileItWrites)
{
    // `assets/pages` leads to `assets/variant`; a bundled page in it would be written through the link.
    ScopedTempDir tempDir;
    const auto assets = tempDir.Path() / "assets";
    const auto variant = assets / "variant";
    std::filesystem::create_directories(variant);
    WriteBytes(assets / "windows" / "w.json", R"json({"title":"W"})json");
    std::error_code linkError;
    std::filesystem::create_directory_symlink(variant, assets / "pages", linkError);
    if (linkError)
    {
        GTEST_SKIP() << "symbolic links to folders cannot be created here";
    }
    const std::map<std::string, std::string> before = SnapshotTreeAndLinks(tempDir.Path());
    const std::string bundle =
        R"json({"windowFile":"windows/w.json","files":[{"path":"pages/p.json","document":{"page":1}}]})json";

    // R4V3-N5: the same root spelled three ways; none may skip the check.
    for (const std::filesystem::path& root :
         {assets, tempDir.Path() / "." / "assets", assets / "windows" / ".."})
    {
        std::filesystem::path windowFile;
        std::string error;
        EXPECT_FALSE(editor::RestoreRecoveryBundle(bundle, root, windowFile, &error)) << root.string();
        EXPECT_NE(error.find("on the path of"), std::string::npos) << root.string() << ": " << error;
        EXPECT_EQ(SnapshotTreeAndLinks(tempDir.Path()), before) << root.string();
    }
}

TEST(EditorDocumentSerializerTests, RecoverRefusesAParentReferenceAfterALinkedFolder)
{
    // `assets/lnk/../x.json` is `outside/x.json` on POSIX: Recover would write outside the asset root.
    ScopedTempDir tempDir;
    const auto assets = tempDir.Path() / "assets";
    const auto outside = tempDir.Path() / "outside";
    std::filesystem::create_directories(outside / "deep");
    WriteBytes(assets / "windows" / "w.json", R"json({"title":"W"})json");
    WriteBytes(outside / "x.json", R"json({"keep":true})json");
    std::error_code linkError;
    std::filesystem::create_directory_symlink(outside / "deep", assets / "lnk", linkError);
    if (linkError)
    {
        GTEST_SKIP() << "symbolic links to folders cannot be created here";
    }
    if (!FollowsLinksBeforeParentReferences(assets / "lnk" / ".." / "x.json", outside / "x.json"))
    {
        GTEST_SKIP() << kParentReferencesFoldedFirst;
    }
    const std::map<std::string, std::string> before = SnapshotTreeAndLinks(tempDir.Path());
    const std::string bundle =
        R"json({"windowFile":"windows/w.json","files":[{"path":"lnk/../x.json","document":{"evil":1}}]})json";
    std::filesystem::path windowFile;
    std::string error;

    EXPECT_FALSE(editor::RestoreRecoveryBundle(bundle, assets, windowFile, &error));

    EXPECT_NE(error.find("The folder '" + (assets / "lnk").string() + "' on the path of"), std::string::npos) << error;
    EXPECT_EQ(SnapshotTreeAndLinks(tempDir.Path()), before);
}
