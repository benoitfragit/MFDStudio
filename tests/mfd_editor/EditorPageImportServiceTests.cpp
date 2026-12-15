/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */

/**
 * @file
 * @brief Unit tests covering the page-import planning service.
 */

#include "EditorPageImportService.h"
#include "internal/EditorAssetScanConsumers.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

namespace
{
using json = nlohmann::json;

class ScopedTempDir
{
public:
    ScopedTempDir()
    {
        const auto ticks = std::chrono::steady_clock::now().time_since_epoch().count();
        path_ = std::filesystem::temp_directory_path() /
                std::filesystem::path("mfd_page_import_tests_" + std::to_string(ticks));
        std::filesystem::create_directories(path_);
    }

    ~ScopedTempDir()
    {
        std::error_code error;
        std::filesystem::remove_all(path_, error);
    }

    [[nodiscard]] const std::filesystem::path& Path() const noexcept
    {
        return path_;
    }

private:
    std::filesystem::path path_;
};

void WriteTextFile(const std::filesystem::path& path, const std::string_view content)
{
    std::filesystem::create_directories(path.parent_path());
    std::ofstream stream(path, std::ios::binary);
    ASSERT_TRUE(stream.is_open()) << path.string();
    stream << content;
}

mfd::PageDefinition MakePage(const std::string& name, const bool defaultPage)
{
    mfd::PageDefinition page;
    page.name = name;
    page.normalizedName = mfd::NormalizePageName(name);
    page.title = name;
    page.defaultPage = defaultPage;
    page.layers.push_back(mfd::PageLayerDefinition {"layer"});
    page.editor.layers.push_back(mfd::EditorLayerDefinition {"layer", true});
    return page;
}

mfd::ReticleGroup MakeTextTemplate(const std::string& id, const std::string& text)
{
    mfd::ReticleGroup reticle;
    reticle.id = id;
    reticle.sourceTemplateId = id;

    mfd::Primitive primitive;
    primitive.id = "label";
    primitive.type = mfd::PrimitiveType::Text;
    primitive.geometry = mfd::TextGeometry {text, 0.04f};
    reticle.primitives.push_back(std::move(primitive));
    return reticle;
}

std::pair<mfd::LoadedWindowConfiguration, editor::EditorFileLayout> MakeCurrentWindowFixture(const std::filesystem::path& root)
{
    const std::filesystem::path assetsRoot = root / "current" / "assets";
    const std::filesystem::path windowFile = assetsRoot / "windows" / "current_window.json";
    const std::filesystem::path pageFile = assetsRoot / "pages" / "home.json";
    const std::filesystem::path reticleFolder = assetsRoot / "reticles";

    WriteTextFile(windowFile,
                  R"json({
  "title": "Current",
  "reticleLibraryFolder": "../reticles",
  "pages": [
    "../pages/home.json"
  ],
  "defaultPage": "Home"
})json");
    WriteTextFile(pageFile,
                  R"json({
  "name": "Home",
  "title": "Home",
  "layers": [
    { "id": "layer" }
  ],
  "staticReticles": []
})json");
    std::filesystem::create_directories(reticleFolder);

    mfd::LoadedWindowConfiguration loaded;
    loaded.window.sourceFile = windowFile;
    loaded.window.reticleLibraryFolder = reticleFolder;
    loaded.document.pages.push_back(MakePage("Home", true));

    editor::EditorFileLayout files;
    files.pageFiles.push_back(pageFile);
    loaded.window.pageFiles = files.pageFiles;
    return {loaded, files};
}

editor::PageImportRequest MakeImportRequest(const mfd::LoadedWindowConfiguration& loaded,
                                            const std::filesystem::path& sourcePageFile)
{
    return editor::PageImportRequest {
        sourcePageFile,
        loaded.window.sourceFile.parent_path().parent_path() / "pages",
        loaded.window.reticleLibraryFolder};
}
} // namespace

TEST(PageImportServiceTests, ImportsSimplePageWithoutReticleDependency)
{
    ScopedTempDir tempDir;
    auto [loaded, files] = MakeCurrentWindowFixture(tempDir.Path());

    const std::filesystem::path sourcePageFile = tempDir.Path() / "source" / "assets" / "pages" / "support.json";
    WriteTextFile(sourcePageFile,
                  R"json({
  "name": "Support",
  "title": "Support",
  "layers": [
    { "id": "layer" }
  ],
  "staticReticles": []
})json");

    editor::PageImportService service;
    const editor::PageImportPlan plan = service.BuildPlan(loaded, files, MakeImportRequest(loaded, sourcePageFile));

    ASSERT_TRUE(plan.canExecute) << plan.error;
    EXPECT_EQ(plan.sourcePageName, "Support");
    EXPECT_EQ(plan.targetPageName, "Support");
    EXPECT_TRUE(plan.reticles.empty());

    editor::PageImportResult result;
    std::string error;
    ASSERT_TRUE(service.Execute(plan, loaded, files, &result, &error)) << error;
    ASSERT_EQ(loaded.document.pages.size(), 2U);
    EXPECT_EQ(loaded.document.pages.back().name, "Support");
    EXPECT_EQ(loaded.window.apiLevel, mfd::ApiLevel::Legacy);
    ASSERT_EQ(files.pageFiles.size(), 2U);
    EXPECT_EQ(result.importedPageIndex, 1);

    ASSERT_TRUE(editor::SaveEditorDocument(loaded, files, &error)) << error;
    EXPECT_TRUE(std::filesystem::exists(plan.targetPageFile));
}

TEST(PageImportServiceTests, ImportsLegacyPageIntoLevelOneDestination)
{
    ScopedTempDir tempDir;
    auto [loaded, files] = MakeCurrentWindowFixture(tempDir.Path());
    loaded.window.apiLevel = mfd::ApiLevel::Level1;

    const std::filesystem::path sourcePageFile =
        tempDir.Path() / "source" / "assets" / "pages" / "support.json";
    WriteTextFile(sourcePageFile,
                  R"json({
  "name": "Support",
  "layers": [{ "id": "layer" }],
  "staticReticles": []
})json");

    editor::PageImportService service;
    const editor::PageImportPlan plan =
        service.BuildPlan(loaded, files, MakeImportRequest(loaded, sourcePageFile));

    ASSERT_TRUE(plan.canExecute) << plan.error;
    EXPECT_EQ(plan.requiredApiLevel, mfd::ApiLevel::Legacy);
    std::string error;
    ASSERT_TRUE(service.Execute(plan, loaded, files, nullptr, &error)) << error;
    EXPECT_EQ(loaded.document.pages.size(), 2U);
    EXPECT_TRUE(loaded.document.pages.back().containers.empty());
}

TEST(PageImportServiceTests, RejectsLevelOnePageFromLegacyDestinationBeforeMutation)
{
    ScopedTempDir tempDir;
    auto [loaded, files] = MakeCurrentWindowFixture(tempDir.Path());

    const std::filesystem::path sourcePageFile =
        tempDir.Path() / "source" / "assets" / "pages" / "containers.json";
    WriteTextFile(sourcePageFile,
                  R"json({
  "name": "Containers",
  "layers": [{ "id": "layer" }],
  "staticReticles": [],
  "containers": [{ "id": "main", "type": "canvas" }]
})json");

    const std::size_t originalPageCount = loaded.document.pages.size();
    const std::size_t originalPageFileCount = files.pageFiles.size();
    editor::PageImportService service;
    const editor::PageImportPlan plan =
        service.BuildPlan(loaded, files, MakeImportRequest(loaded, sourcePageFile));

    EXPECT_FALSE(plan.canExecute);
    EXPECT_EQ(plan.requiredApiLevel, mfd::ApiLevel::Level1);
    EXPECT_NE(plan.error.find("LEVEL 1 containers"), std::string::npos);
    EXPECT_EQ(loaded.document.pages.size(), originalPageCount);
    EXPECT_EQ(files.pageFiles.size(), originalPageFileCount);

    editor::PageImportPlan forgedPlan;
    forgedPlan.canExecute = true;
    forgedPlan.requiredApiLevel = mfd::ApiLevel::Level1;
    std::string error;
    EXPECT_FALSE(service.Execute(forgedPlan, loaded, files, nullptr, &error));
    EXPECT_NE(error.find("LEVEL 1 containers"), std::string::npos);
    EXPECT_EQ(loaded.document.pages.size(), originalPageCount);
    EXPECT_EQ(files.pageFiles.size(), originalPageFileCount);
}

TEST(PageImportServiceTests, ImportsLevelOnePageIntoLevelOneDestination)
{
    ScopedTempDir tempDir;
    auto [loaded, files] = MakeCurrentWindowFixture(tempDir.Path());
    loaded.window.apiLevel = mfd::ApiLevel::Level1;

    const std::filesystem::path sourcePageFile =
        tempDir.Path() / "source" / "assets" / "pages" / "containers.json";
    WriteTextFile(sourcePageFile,
                  R"json({
  "name": "Containers",
  "layers": [{ "id": "layer" }],
  "staticReticles": [],
  "containers": [
    { "id": "main", "type": "linear", "children": [{ "id": "child" }] },
    { "id": "child", "type": "grid" }
  ]
})json");

    editor::PageImportService service;
    const editor::PageImportPlan plan =
        service.BuildPlan(loaded, files, MakeImportRequest(loaded, sourcePageFile));

    ASSERT_TRUE(plan.canExecute) << plan.error;
    EXPECT_EQ(plan.requiredApiLevel, mfd::ApiLevel::Level1);
    std::string error;
    ASSERT_TRUE(service.Execute(plan, loaded, files, nullptr, &error)) << error;
    ASSERT_EQ(loaded.document.pages.size(), 2U);
    EXPECT_EQ(loaded.document.pages.back().containers.size(), 2U);
}

TEST(PageImportServiceTests, ImportsPageWithReticleDependencyIntoCurrentLibrary)
{
    ScopedTempDir tempDir;
    auto [loaded, files] = MakeCurrentWindowFixture(tempDir.Path());

    const std::filesystem::path sourceRoot = tempDir.Path() / "source" / "assets";
    const std::filesystem::path sourcePageFile = sourceRoot / "pages" / "radar.json";
    const std::filesystem::path sourceTemplateFile = sourceRoot / "reticles" / "track_box.json";

    WriteTextFile(sourceTemplateFile,
                  R"json({
  "id": "track_box",
  "elements": [
    {
      "id": "label",
      "type": "text",
      "text": "TRK",
      "size": 0.04
    }
  ]
})json");
    WriteTextFile(sourcePageFile,
                  R"json({
  "name": "Radar",
  "layers": [
    { "id": "layer" }
  ],
  "staticReticles": [
    {
      "id": "track_1",
      "template": "track_box",
      "layerId": "layer"
    }
  ]
})json");

    editor::PageImportService service;
    const editor::PageImportPlan plan = service.BuildPlan(loaded, files, MakeImportRequest(loaded, sourcePageFile));

    ASSERT_TRUE(plan.canExecute) << plan.error;
    ASSERT_EQ(plan.reticles.size(), 1U);
    EXPECT_EQ(plan.reticles.front().sourceTemplateId, "track_box");
    EXPECT_EQ(plan.reticles.front().targetTemplateId, "track_box");
    EXPECT_EQ(plan.reticles.front().disposition, editor::ImportDisposition::CopyNew);

    editor::PageImportResult result;
    std::string error;
    ASSERT_TRUE(service.Execute(plan, loaded, files, &result, &error)) << error;
    ASSERT_EQ(loaded.document.pages.size(), 2U);
    ASSERT_EQ(loaded.document.pages.back().staticReticles.size(), 1U);
    EXPECT_EQ(loaded.document.pages.back().staticReticles.front().sourceTemplateId, "track_box");
    ASSERT_TRUE(loaded.document.reticleLibrary.find("track_box") != loaded.document.reticleLibrary.end());
    ASSERT_TRUE(files.templateFiles.find("track_box") != files.templateFiles.end());
}

TEST(PageImportServiceTests, RewritesRelativeImagePathsFromImportedReticleTemplates)
{
    ScopedTempDir tempDir;
    auto [loaded, files] = MakeCurrentWindowFixture(tempDir.Path());

    const std::filesystem::path sourceRoot = tempDir.Path() / "source" / "assets";
    const std::filesystem::path sourcePageFile = sourceRoot / "pages" / "picture.json";
    const std::filesystem::path sourceTemplateFile = sourceRoot / "reticles" / "badge.json";
    const std::filesystem::path sourceImageFile = sourceRoot / "picture" / "badge.png";

    WriteTextFile(sourceImageFile, "png");
    WriteTextFile(sourceTemplateFile,
                  R"json({
  "id": "badge",
  "elements": [
    {
      "id": "image_1",
      "type": "image",
      "file": "../picture/badge.png",
      "width": 0.25,
      "height": 0.12
    }
  ]
})json");
    WriteTextFile(sourcePageFile,
                  R"json({
  "name": "Picture",
  "layers": [
    { "id": "layer" }
  ],
  "staticReticles": [
    {
      "id": "badge_1",
      "template": "badge",
      "layerId": "layer"
    }
  ]
})json");

    editor::PageImportService service;
    const editor::PageImportPlan plan = service.BuildPlan(loaded, files, MakeImportRequest(loaded, sourcePageFile));
    ASSERT_TRUE(plan.canExecute) << plan.error;

    std::string error;
    ASSERT_TRUE(service.Execute(plan, loaded, files, nullptr, &error)) << error;
    ASSERT_TRUE(editor::SaveEditorDocument(loaded, files, &error)) << error;

    std::ifstream importedTemplateStream(plan.reticles.front().targetFile, std::ios::binary);
    ASSERT_TRUE(importedTemplateStream.is_open());
    const json importedTemplateJson = json::parse(importedTemplateStream);
    const std::string savedRelativeFile =
        importedTemplateJson.at("elements").at(0).at("file").get<std::string>();
    const std::string expectedRelativeFile =
        std::filesystem::relative(sourceImageFile, plan.reticles.front().targetFile.parent_path()).generic_string();
    EXPECT_EQ(savedRelativeFile, expectedRelativeFile);
}

TEST(PageImportServiceTests, RenamesImportedPageWhenNameAlreadyExistsInCurrentWindow)
{
    ScopedTempDir tempDir;
    auto [loaded, files] = MakeCurrentWindowFixture(tempDir.Path());

    const std::filesystem::path sourcePageFile = tempDir.Path() / "source" / "assets" / "pages" / "home.json";
    WriteTextFile(sourcePageFile,
                  R"json({
  "name": "Home",
  "title": "Imported Home",
  "layers": [
    { "id": "layer" }
  ],
  "staticReticles": []
})json");

    editor::PageImportService service;
    const editor::PageImportPlan plan = service.BuildPlan(loaded, files, MakeImportRequest(loaded, sourcePageFile));

    ASSERT_TRUE(plan.canExecute) << plan.error;
    EXPECT_EQ(plan.targetPageName, "Home_Imported");
    EXPECT_EQ(plan.pageDisposition, editor::ImportDisposition::RenameCopy);

    std::string error;
    ASSERT_TRUE(service.Execute(plan, loaded, files, nullptr, &error)) << error;
    EXPECT_EQ(loaded.document.pages.back().name, "Home_Imported");
}

TEST(PageImportServiceTests, KeepsExistingReticleTemplateWhenTheCurrentLibraryAlreadyMatches)
{
    ScopedTempDir tempDir;
    auto [loaded, files] = MakeCurrentWindowFixture(tempDir.Path());

    const std::filesystem::path sourceRoot = tempDir.Path() / "source" / "assets";
    const std::filesystem::path sourcePageFile = sourceRoot / "pages" / "radar.json";
    const std::filesystem::path sourceTemplateFile = sourceRoot / "reticles" / "track_box.json";
    const std::string templateJson = R"json({
  "id": "track_box",
  "elements": [
    {
      "id": "label",
      "type": "text",
      "text": "TRK",
      "size": 0.04
    }
  ]
})json";
    WriteTextFile(sourceTemplateFile, templateJson);
    WriteTextFile(sourcePageFile,
                  R"json({
  "name": "Radar",
  "layers": [
    { "id": "layer" }
  ],
  "staticReticles": [
    {
      "id": "track_1",
      "template": "track_box",
      "layerId": "layer"
    }
  ]
})json");

    const std::filesystem::path currentTemplateFile = loaded.window.reticleLibraryFolder / "track_box.json";
    WriteTextFile(currentTemplateFile, templateJson);

    mfd::JsonLoader loader;
    loaded = loader.LoadWindowConfiguration(loaded.window.sourceFile);
    files.pageFiles = loaded.window.pageFiles;
    files.templateFiles.clear();
    ASSERT_TRUE(editor::DiscoverReticleTemplateFiles(loaded.window.reticleLibraryFolder, files, nullptr));

    editor::PageImportService service;
    const editor::PageImportPlan plan = service.BuildPlan(loaded, files, MakeImportRequest(loaded, sourcePageFile));

    ASSERT_TRUE(plan.canExecute) << plan.error;
    ASSERT_EQ(plan.reticles.size(), 1U);
    EXPECT_EQ(plan.reticles.front().disposition, editor::ImportDisposition::KeepExisting);

    std::string error;
    ASSERT_TRUE(service.Execute(plan, loaded, files, nullptr, &error)) << error;
    EXPECT_EQ(loaded.document.pages.back().staticReticles.front().sourceTemplateId, "track_box");
    EXPECT_EQ(loaded.document.reticleLibrary.size(), 1U);
}

TEST(PageImportServiceTests, RenamesImportedReticleTemplateWhenTheCurrentLibraryDiffers)
{
    ScopedTempDir tempDir;
    auto [loaded, files] = MakeCurrentWindowFixture(tempDir.Path());

    loaded.document.reticleLibrary.emplace("track_box", MakeTextTemplate("track_box", "LOCAL"));
    files.templateFiles.emplace("track_box", loaded.window.reticleLibraryFolder / "track_box.json");

    const std::filesystem::path sourceRoot = tempDir.Path() / "source" / "assets";
    const std::filesystem::path sourcePageFile = sourceRoot / "pages" / "radar.json";
    const std::filesystem::path sourceTemplateFile = sourceRoot / "reticles" / "track_box.json";
    WriteTextFile(sourceTemplateFile,
                  R"json({
  "id": "track_box",
  "elements": [
    {
      "id": "label",
      "type": "text",
      "text": "REMOTE",
      "size": 0.04
    }
  ]
})json");
    WriteTextFile(sourcePageFile,
                  R"json({
  "name": "Radar",
  "layers": [
    { "id": "layer" }
  ],
  "staticReticles": [
    {
      "id": "track_1",
      "template": "track_box",
      "layerId": "layer"
    }
  ]
})json");

    editor::PageImportService service;
    const editor::PageImportPlan plan = service.BuildPlan(loaded, files, MakeImportRequest(loaded, sourcePageFile));

    ASSERT_TRUE(plan.canExecute) << plan.error;
    ASSERT_EQ(plan.reticles.size(), 1U);
    EXPECT_EQ(plan.reticles.front().disposition, editor::ImportDisposition::RenameCopy);
    EXPECT_EQ(plan.reticles.front().targetTemplateId, "track_box_Imported");

    std::string error;
    ASSERT_TRUE(service.Execute(plan, loaded, files, nullptr, &error)) << error;
    ASSERT_TRUE(loaded.document.reticleLibrary.find("track_box") != loaded.document.reticleLibrary.end());
    ASSERT_TRUE(loaded.document.reticleLibrary.find("track_box_Imported") != loaded.document.reticleLibrary.end());
    EXPECT_EQ(loaded.document.pages.back().staticReticles.front().sourceTemplateId, "track_box_Imported");
}

TEST(PageImportServiceTests, ReportsMissingReticleDependencyClearly)
{
    ScopedTempDir tempDir;
    auto [loaded, files] = MakeCurrentWindowFixture(tempDir.Path());

    const std::filesystem::path sourcePageFile = tempDir.Path() / "source" / "assets" / "pages" / "radar.json";
    WriteTextFile(sourcePageFile,
                  R"json({
  "name": "Radar",
  "layers": [
    { "id": "layer" }
  ],
  "staticReticles": [
    {
      "id": "track_1",
      "template": "missing_box",
      "layerId": "layer"
    }
  ]
})json");

    editor::PageImportService service;
    const editor::PageImportPlan plan = service.BuildPlan(loaded, files, MakeImportRequest(loaded, sourcePageFile));

    EXPECT_FALSE(plan.canExecute);
    EXPECT_NE(plan.error.find("missing_box"), std::string::npos);
}

TEST(PageImportServiceTests, ScanCutShortRefusesAPageWithTemplatesForItsTrueReason)
{
    ScopedTempDir tempDir;
    auto [loaded, files] = MakeCurrentWindowFixture(tempDir.Path());

    const std::filesystem::path sourceRoot = tempDir.Path() / "source" / "assets";
    const std::filesystem::path sourcePageFile = sourceRoot / "pages" / "radar.json";
    // The template exists: only a scan that does not reach it can fail to resolve it.
    WriteTextFile(sourceRoot / "reticles" / "track_box.json",
                  R"json({"id":"track_box","elements":[{"id":"label","type":"text","text":"TRK","size":0.04}]})json");
    WriteTextFile(sourcePageFile,
                  R"json({
  "name": "Radar",
  "layers": [
    { "id": "layer" }
  ],
  "staticReticles": [
    {
      "id": "track_1",
      "template": "track_box",
      "layerId": "layer"
    }
  ]
})json");
    const editor::PageImportRequest request = MakeImportRequest(loaded, sourcePageFile);

    // A budget of no entry stops the scan before any file, whatever order the directory is listed in.
    editor::internal::AssetTreeScanBudget stoppedAtOnce;
    stoppedAtOnce.maxEntries = 0U;
    const editor::PageImportPlan refused =
        editor::internal::BuildPageImportPlan(loaded, files, request, editor::WidgetCapabilityProbe {}, stoppedAtOnce);

    EXPECT_FALSE(refused.canExecute);
    EXPECT_NE(refused.error.find(editor::internal::StoppedScanMessage(stoppedAtOnce)), std::string::npos)
        << "the refusal must carry the scan error: " << refused.error;
    EXPECT_NE(refused.error.find(sourceRoot.string()), std::string::npos)
        << "the refusal must name the folder that was scanned: " << refused.error;
    EXPECT_EQ(refused.error.find("Unable to resolve reticle template"), std::string::npos)
        << "the template exists; it was not reached: " << refused.error;
    EXPECT_EQ(refused.error.find("missing reticle template"), std::string::npos) << refused.error;

    // Same files, default budget: the import is possible, so the refusal above is about the scan only.
    const editor::PageImportPlan complete = editor::internal::BuildPageImportPlan(
        loaded, files, request, editor::WidgetCapabilityProbe {}, editor::internal::AssetTreeScanBudget {});
    EXPECT_TRUE(complete.canExecute) << complete.error;
}

TEST(PageImportServiceTests, ScanCutShortDoesNotRefuseAPageWithoutTemplateDependency)
{
    ScopedTempDir tempDir;
    auto [loaded, files] = MakeCurrentWindowFixture(tempDir.Path());
    const std::filesystem::path sourcePageFile = tempDir.Path() / "source" / "assets" / "pages" / "support.json";
    WriteTextFile(sourcePageFile,
                  R"json({"name":"Support","title":"Support","layers":[{"id":"layer"}],"staticReticles":[]})json");
    editor::internal::AssetTreeScanBudget stoppedAtOnce;
    stoppedAtOnce.maxEntries = 0U;

    const editor::PageImportPlan plan = editor::internal::BuildPageImportPlan(
        loaded, files, MakeImportRequest(loaded, sourcePageFile), editor::WidgetCapabilityProbe {}, stoppedAtOnce);

    // Nothing of this plan is read from the index: a large source folder is no reason to refuse it.
    EXPECT_TRUE(plan.canExecute) << plan.error;
    EXPECT_TRUE(plan.reticles.empty());
}

TEST(PageImportServiceTests, ReportsInvalidPageJsonClearly)
{
    ScopedTempDir tempDir;
    auto [loaded, files] = MakeCurrentWindowFixture(tempDir.Path());

    const std::filesystem::path sourcePageFile = tempDir.Path() / "source" / "assets" / "pages" / "broken.json";
    WriteTextFile(sourcePageFile, "{ invalid");

    editor::PageImportService service;
    const editor::PageImportPlan plan = service.BuildPlan(loaded, files, MakeImportRequest(loaded, sourcePageFile));

    EXPECT_FALSE(plan.canExecute);
    EXPECT_FALSE(plan.error.empty());
}

TEST(PageImportServiceTests, DroppedPageJsonCanReuseTheSameImportPlanningPath)
{
    ScopedTempDir tempDir;
    auto [loaded, files] = MakeCurrentWindowFixture(tempDir.Path());

    const std::filesystem::path sourcePageFile = tempDir.Path() / "source" / "assets" / "pages" / "dropped.json";
    WriteTextFile(sourcePageFile,
                  R"json({
  "page": {
    "id": "DroppedPage",
    "layers": [
      { "id": "layer" }
    ],
    "staticReticles": []
  }
})json");

    editor::PageImportService service;
    const editor::PageImportPlan plan = service.BuildPlan(loaded, files, MakeImportRequest(loaded, sourcePageFile));

    ASSERT_TRUE(plan.canExecute) << plan.error;
    EXPECT_TRUE(plan.sourceUsesPageWrapper);
    EXPECT_EQ(plan.sourcePageName, "DroppedPage");
}
