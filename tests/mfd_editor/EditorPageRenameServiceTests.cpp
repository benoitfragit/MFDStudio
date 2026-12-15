/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */

/**
 * @file
 * @brief Unit tests covering the global page-rename planning service.
 */

#include "EditorAssetPathService.h"
#include "EditorDocumentSerializer.h"
#include "EditorPageRenameService.h"
#include "internal/EditorAssetTreeScanBudget.h"
#include "mfd/io/JsonLoader.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <tuple>
#include <unordered_map>
#include <vector>

#include <gtest/gtest.h>

#include <algorithm>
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
                std::filesystem::path("mfd_page_rename_tests_" + std::to_string(ticks));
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
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    ASSERT_TRUE(stream.is_open()) << path.string();
    stream << content;
}

std::string ReadTextFile(const std::filesystem::path& path)
{
    std::ifstream stream(path, std::ios::binary);
    EXPECT_TRUE(stream.is_open()) << path.string();
    return std::string(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
}

void AddPage(mfd::LoadedWindowConfiguration& loaded,
             editor::EditorFileLayout& files,
             const std::filesystem::path& pageFile,
             const std::string& name,
             const bool defaultPage)
{
    mfd::PageDefinition page;
    page.name = name;
    page.normalizedName = mfd::NormalizePageName(name);
    page.title = name;
    page.defaultPage = defaultPage;
    page.layers.push_back(mfd::PageLayerDefinition {"layer"});
    page.editor.layers.push_back(mfd::EditorLayerDefinition {"layer", true});

    loaded.document.pages.push_back(page);
    files.pageFiles.push_back(pageFile);
}

std::pair<mfd::LoadedWindowConfiguration, editor::EditorFileLayout> MakeLoadedWindow(
    const std::filesystem::path& windowFile,
    const std::vector<std::tuple<std::filesystem::path, std::string, bool>>& pages)
{
    mfd::LoadedWindowConfiguration loaded;
    editor::EditorFileLayout files;

    loaded.window.sourceFile = windowFile;
    for (const auto& [pageFile, pageName, defaultPage] : pages)
    {
        AddPage(loaded, files, pageFile, pageName, defaultPage);
    }

    loaded.window.pageFiles = files.pageFiles;
    return {loaded, files};
}

std::vector<std::filesystem::path> ChangedFiles(
    const std::unordered_map<std::string, std::string>& before,
    const std::vector<std::filesystem::path>& files)
{
    std::vector<std::filesystem::path> changed;
    for (const std::filesystem::path& file : files)
    {
        const std::string key = std::filesystem::absolute(file).lexically_normal().generic_string();
        const auto iterator = before.find(key);
        const std::string after = ReadTextFile(file);
        if (iterator == before.end() || iterator->second != after)
        {
            changed.push_back(std::filesystem::absolute(file).lexically_normal());
        }
    }

    std::sort(changed.begin(), changed.end());
    return changed;
}
bool HasWarningAbout(const std::vector<std::string>& warnings, const std::string& fileName)
{
    return std::any_of(warnings.begin(), warnings.end(), [&fileName](const std::string& warning)
                       { return warning.find(fileName) != std::string::npos; });
}

/**
 * JSON spelling of the letter "a" as a unicode escape.
 * Assembled at run time: a compiler may translate such an escape written inside a raw string literal.
 */
std::string EscapedLowerA()
{
    return std::string(1U, '\\') + "u0061";
}
} // namespace

TEST(PageRenameServiceTests, RenamesPageReferencedByOneWindowAndKeepsWrapperCompatibility)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetRoot = tempDir.Path() / "assets";
    const std::filesystem::path windowFile = assetRoot / "windows" / "demo.json";
    const std::filesystem::path homeFile = assetRoot / "pages" / "home.json";
    const std::filesystem::path radarFile = assetRoot / "pages" / "radar.json";

    WriteTextFile(windowFile,
                  R"json({
  "pages": [
    "../pages/home.json",
    "../pages/radar.json"
  ],
  "defaultPage": "Home"
})json");
    WriteTextFile(homeFile, R"json({"name":"Home","staticReticles":[]})json");
    WriteTextFile(radarFile,
                  R"json({
  "page": {
    "id": "Radar",
    "staticReticles": []
  }
})json");

    auto [loaded, files] = MakeLoadedWindow(
        windowFile,
        {
            {homeFile, "Home", true},
            {radarFile, "Radar", false},
        });

    editor::PageRenameService service;
    const editor::RenamePagePlan plan = service.BuildPlan(
        loaded,
        files,
        editor::RenamePageRequest {1, "Tactical", assetRoot});

    ASSERT_TRUE(plan.canExecute) << plan.error;
    ASSERT_EQ(plan.references.size(), 1U);
    ASSERT_EQ(plan.filesToModify.size(), 1U);
    EXPECT_EQ(plan.filesToModify.front(), std::filesystem::absolute(radarFile).lexically_normal());

    editor::RenamePageResult result;
    std::string error;
    ASSERT_TRUE(service.Execute(plan, loaded, files, &result, &error)) << error;
    EXPECT_TRUE(result.updatedCurrentDocument);
    EXPECT_EQ(loaded.document.pages[1].name, "Tactical");

    const json renamedPage = json::parse(ReadTextFile(radarFile));
    EXPECT_EQ(renamedPage.at("page").at("id").get<std::string>(), "Tactical");

    const json windowDocument = json::parse(ReadTextFile(windowFile));
    EXPECT_EQ(windowDocument.at("defaultPage").get<std::string>(), "Home");
}

TEST(PageRenameServiceTests, RenamesPageReferencedBySeveralWindows)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetRoot = tempDir.Path() / "assets";
    const std::filesystem::path currentWindowFile = assetRoot / "windows" / "current.json";
    const std::filesystem::path cockpitWindowFile = assetRoot / "windows" / "cockpit.json";
    const std::filesystem::path radarFile = assetRoot / "pages" / "radar.json";

    WriteTextFile(currentWindowFile,
                  R"json({
  "pages": [
    "../pages/radar.json"
  ],
  "defaultPage": "Radar"
})json");
    WriteTextFile(cockpitWindowFile,
                  R"json({
  "pages": [
    "../pages/radar.json"
  ],
  "defaultPage": "Radar"
})json");
    WriteTextFile(radarFile, R"json({"name":"Radar","staticReticles":[]})json");

    auto [loaded, files] = MakeLoadedWindow(
        currentWindowFile,
        {
            {radarFile, "Radar", true},
        });

    editor::PageRenameService service;
    const editor::RenamePagePlan plan = service.BuildPlan(
        loaded,
        files,
        editor::RenamePageRequest {0, "Tactical", assetRoot});

    ASSERT_TRUE(plan.canExecute) << plan.error;
    ASSERT_EQ(plan.references.size(), 2U);
    ASSERT_EQ(plan.filesToModify.size(), 3U);

    editor::RenamePageResult result;
    std::string error;
    ASSERT_TRUE(service.Execute(plan, loaded, files, &result, &error)) << error;
    EXPECT_EQ(result.updatedWindowCount, 2U);

    EXPECT_EQ(json::parse(ReadTextFile(currentWindowFile)).at("defaultPage").get<std::string>(), "Tactical");
    EXPECT_EQ(json::parse(ReadTextFile(cockpitWindowFile)).at("defaultPage").get<std::string>(), "Tactical");
    EXPECT_EQ(json::parse(ReadTextFile(radarFile)).at("name").get<std::string>(), "Tactical");
}

TEST(PageRenameServiceTests, RenamesWindowDefaultPageWhenNeeded)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetRoot = tempDir.Path() / "assets";
    const std::filesystem::path windowFile = assetRoot / "windows" / "demo.json";
    const std::filesystem::path homeFile = assetRoot / "pages" / "home.json";
    const std::filesystem::path radarFile = assetRoot / "pages" / "radar.json";

    WriteTextFile(windowFile,
                  R"json({
  "pages": [
    "../pages/home.json",
    "../pages/radar.json"
  ],
  "defaultPage": "Radar"
})json");
    WriteTextFile(homeFile, R"json({"name":"Home","staticReticles":[]})json");
    WriteTextFile(radarFile, R"json({"name":"Radar","staticReticles":[]})json");

    auto [loaded, files] = MakeLoadedWindow(
        windowFile,
        {
            {homeFile, "Home", false},
            {radarFile, "Radar", true},
        });

    editor::PageRenameService service;
    const editor::RenamePagePlan plan = service.BuildPlan(
        loaded,
        files,
        editor::RenamePageRequest {1, "Tactical", assetRoot});

    ASSERT_TRUE(plan.canExecute) << plan.error;
    ASSERT_EQ(plan.references.size(), 1U);
    EXPECT_TRUE(plan.references.front().updatesDefaultPage);

    std::string error;
    ASSERT_TRUE(service.Execute(plan, loaded, files, nullptr, &error)) << error;
    EXPECT_EQ(json::parse(ReadTextFile(windowFile)).at("defaultPage").get<std::string>(), "Tactical");
}

TEST(PageRenameServiceTests, RefusesNameCollisionInsideOneWindow)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetRoot = tempDir.Path() / "assets";
    const std::filesystem::path windowFile = assetRoot / "windows" / "demo.json";
    const std::filesystem::path radarFile = assetRoot / "pages" / "radar.json";
    const std::filesystem::path tacticalFile = assetRoot / "pages" / "tactical.json";

    WriteTextFile(windowFile,
                  R"json({
  "pages": [
    "../pages/radar.json",
    "../pages/tactical.json"
  ],
  "defaultPage": "Radar"
})json");
    WriteTextFile(radarFile, R"json({"name":"Radar","staticReticles":[]})json");
    WriteTextFile(tacticalFile, R"json({"name":"Tactical","staticReticles":[]})json");

    auto [loaded, files] = MakeLoadedWindow(
        windowFile,
        {
            {radarFile, "Radar", true},
            {tacticalFile, "Tactical", false},
        });

    editor::PageRenameService service;
    const editor::RenamePagePlan plan = service.BuildPlan(
        loaded,
        files,
        editor::RenamePageRequest {0, "Tactical", assetRoot});

    EXPECT_FALSE(plan.canExecute);
    ASSERT_FALSE(plan.collisions.empty());
    EXPECT_NE(plan.error.find("already contains page name"), std::string::npos);
}

TEST(PageRenameServiceTests, ReportsClearErrorWhenNoWindowReferenceExistsUnderAssetsRoot)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetRoot = tempDir.Path() / "assets";
    const std::filesystem::path outsideWindowFile = tempDir.Path() / "external" / "draft.json";
    const std::filesystem::path radarFile = assetRoot / "pages" / "radar.json";

    WriteTextFile(radarFile, R"json({"name":"Radar","staticReticles":[]})json");

    auto [loaded, files] = MakeLoadedWindow(
        outsideWindowFile,
        {
            {radarFile, "Radar", true},
        });

    editor::PageRenameService service;
    const editor::RenamePagePlan plan = service.BuildPlan(
        loaded,
        files,
        editor::RenamePageRequest {0, "Tactical", assetRoot});

    EXPECT_FALSE(plan.canExecute);
    EXPECT_NE(plan.error.find("No window under the scanned assets root references page"), std::string::npos);
}

TEST(PageRenameServiceTests, ReportsInvalidWindowJsonMentioningThePageClearly)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetRoot = tempDir.Path() / "assets";
    const std::filesystem::path windowFile = assetRoot / "windows" / "demo.json";
    const std::filesystem::path brokenWindowFile = assetRoot / "windows" / "broken.json";
    const std::filesystem::path radarFile = assetRoot / "pages" / "radar.json";

    WriteTextFile(windowFile,
                  R"json({
  "pages": [
    "../pages/radar.json"
  ],
  "defaultPage": "Radar"
})json");
    // Truncated window that lists the page: its reference cannot be proven or updated safely.
    WriteTextFile(brokenWindowFile, R"json({ "pages": ["../pages/Radar.json")json");
    WriteTextFile(radarFile, R"json({"name":"Radar","staticReticles":[]})json");

    auto [loaded, files] = MakeLoadedWindow(
        windowFile,
        {
            {radarFile, "Radar", true},
        });

    editor::PageRenameService service;
    const editor::RenamePagePlan plan = service.BuildPlan(
        loaded,
        files,
        editor::RenamePageRequest {0, "Tactical", assetRoot});

    EXPECT_FALSE(plan.canExecute);
    EXPECT_NE(plan.error.find("valid window JSON files"), std::string::npos);
    EXPECT_NE(plan.error.find("broken.json"), std::string::npos);
}

TEST(PageRenameServiceTests, UnrelatedInvalidWindowJsonDoesNotBlockTheRename)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetRoot = tempDir.Path() / "assets";
    const std::filesystem::path windowFile = assetRoot / "windows" / "demo.json";
    const std::filesystem::path otherWindowFile = assetRoot / "windows" / "other.json";
    const std::filesystem::path brokenWindowFile = assetRoot / "windows" / "broken.json";
    const std::filesystem::path radarFile = assetRoot / "pages" / "radar.json";

    WriteTextFile(windowFile,
                  R"json({
  "pages": [
    "../pages/radar.json"
  ],
  "defaultPage": "Radar"
})json");
    WriteTextFile(otherWindowFile,
                  R"json({
  "pageFiles": [
    "../pages/radar.json"
  ],
  "defaultPage": "Radar"
})json");
    const std::string brokenContent = R"json({ "pages": ["../pages/engine.json")json";
    WriteTextFile(brokenWindowFile, brokenContent);
    WriteTextFile(radarFile, R"json({"name":"Radar","staticReticles":[]})json");

    auto [loaded, files] = MakeLoadedWindow(
        windowFile,
        {
            {radarFile, "Radar", true},
        });

    editor::PageRenameService service;
    const editor::RenamePagePlan plan = service.BuildPlan(
        loaded,
        files,
        editor::RenamePageRequest {0, "Tactical", assetRoot});

    ASSERT_TRUE(plan.canExecute) << plan.error;
    EXPECT_TRUE(plan.error.empty());
    EXPECT_TRUE(HasWarningAbout(plan.warnings, "broken.json"));

    std::string error;
    ASSERT_TRUE(service.Execute(plan, loaded, files, nullptr, &error)) << error;
    EXPECT_NE(ReadTextFile(radarFile).find("Tactical"), std::string::npos);
    EXPECT_NE(ReadTextFile(windowFile).find("Tactical"), std::string::npos);
    EXPECT_NE(ReadTextFile(otherWindowFile).find("Tactical"), std::string::npos);
    EXPECT_EQ(ReadTextFile(brokenWindowFile), brokenContent);
}

TEST(PageRenameServiceTests, RenamesSharedPageThroughAllSupportedWindowPageListAliases)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetRoot = tempDir.Path() / "assets";
    const std::filesystem::path mainWindow = assetRoot / "windows" / "main.json";
    const std::filesystem::path pageFilesWindow = assetRoot / "windows" / "files.json";
    const std::filesystem::path pageJsonsWindow = assetRoot / "windows" / "jsons.json";
    const std::filesystem::path jsonEntryWindow = assetRoot / "windows" / "object.json";
    const std::filesystem::path pageFile = assetRoot / "pages" / "radar.json";

    WriteTextFile(mainWindow, R"json({"pages":["../pages/radar.json"],"defaultPage":"Radar"})json");
    WriteTextFile(pageFilesWindow,
                  R"json({"pageFiles":[{"file":"../pages/radar.json"}],"defaultPage":"Radar","custom":"keep"})json");
    WriteTextFile(pageJsonsWindow,
                  R"json({"pageJsons":[{"path":"../pages/radar.json"}],"defaultPage":"Radar"})json");
    WriteTextFile(jsonEntryWindow,
                  R"json({"pageJsons":[{"json":"../pages/radar.json"}],"defaultPage":"Radar"})json");
    WriteTextFile(pageFile, R"json({"name":"Radar","staticReticles":[]})json");

    auto [loaded, files] = MakeLoadedWindow(mainWindow, {{pageFile, "Radar", true}});
    editor::PageRenameService service;
    const editor::RenamePagePlan plan = service.BuildPlan(loaded, files, {0, "Tactical", assetRoot});
    ASSERT_TRUE(plan.canExecute) << plan.error;
    EXPECT_EQ(plan.references.size(), 4U);
    EXPECT_EQ(plan.filesToModify.size(), 5U);

    std::string error;
    ASSERT_TRUE(service.Execute(plan, loaded, files, nullptr, &error)) << error;
    EXPECT_EQ(loaded.document.pages.front().name, "Tactical");
    EXPECT_EQ(json::parse(ReadTextFile(pageFile)).at("name"), "Tactical");
    for (const auto& windowFile : {mainWindow, pageFilesWindow, pageJsonsWindow, jsonEntryWindow})
    {
        EXPECT_EQ(json::parse(ReadTextFile(windowFile)).at("defaultPage"), "Tactical");
    }
    const json renamedWindow = json::parse(ReadTextFile(pageFilesWindow));
    EXPECT_EQ(renamedWindow.at("pageFiles").at(0).at("file"), "../pages/radar.json");
    EXPECT_EQ(renamedWindow.at("custom"), "keep");
    EXPECT_EQ(json::parse(ReadTextFile(pageJsonsWindow)).at("pageJsons").at(0).at("path"),
              "../pages/radar.json");
    EXPECT_EQ(json::parse(ReadTextFile(jsonEntryWindow)).at("pageJsons").at(0).at("json"),
              "../pages/radar.json");
}

TEST(PageRenameServiceTests, RejectsNameCollisionInSharedWindowUsingPageFilesAlias)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetRoot = tempDir.Path() / "assets";
    const std::filesystem::path mainWindow = assetRoot / "windows" / "main.json";
    const std::filesystem::path sharedWindow = assetRoot / "windows" / "shared.json";
    const std::filesystem::path radarFile = assetRoot / "pages" / "radar.json";
    const std::filesystem::path tacticalFile = assetRoot / "pages" / "tactical.json";

    WriteTextFile(mainWindow, R"json({"pages":["../pages/radar.json"],"defaultPage":"Radar"})json");
    WriteTextFile(sharedWindow,
                  R"json({"pageFiles":["../pages/radar.json","../pages/tactical.json"],"defaultPage":"Radar"})json");
    WriteTextFile(radarFile, R"json({"name":"Radar","staticReticles":[]})json");
    WriteTextFile(tacticalFile, R"json({"name":"Tactical","staticReticles":[]})json");

    auto [loaded, files] = MakeLoadedWindow(mainWindow, {{radarFile, "Radar", true}});
    editor::PageRenameService service;
    const editor::RenamePagePlan plan = service.BuildPlan(loaded, files, {0, "Tactical", assetRoot});
    EXPECT_FALSE(plan.canExecute);
    EXPECT_FALSE(plan.collisions.empty());
    EXPECT_NE(plan.error.find("already contains page name"), std::string::npos);
    EXPECT_EQ(json::parse(ReadTextFile(radarFile)).at("name"), "Radar");
}

TEST(PageRenameServiceTests, BuildPlanDoesNotModifyFiles)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetRoot = tempDir.Path() / "assets";
    const std::filesystem::path windowFile = assetRoot / "windows" / "demo.json";
    const std::filesystem::path radarFile = assetRoot / "pages" / "radar.json";

    WriteTextFile(windowFile,
                  R"json({
  "pages": [
    "../pages/radar.json"
  ],
  "defaultPage": "Radar"
})json");
    WriteTextFile(radarFile, R"json({"name":"Radar","staticReticles":[]})json");

    auto [loaded, files] = MakeLoadedWindow(
        windowFile,
        {
            {radarFile, "Radar", true},
        });

    const std::string windowBefore = ReadTextFile(windowFile);
    const std::string pageBefore = ReadTextFile(radarFile);

    editor::PageRenameService service;
    const editor::RenamePagePlan plan = service.BuildPlan(
        loaded,
        files,
        editor::RenamePageRequest {0, "Tactical", assetRoot});

    ASSERT_TRUE(plan.canExecute) << plan.error;
    EXPECT_EQ(ReadTextFile(windowFile), windowBefore);
    EXPECT_EQ(ReadTextFile(radarFile), pageBefore);
}

TEST(PageRenameServiceTests, ExecuteModifiesOnlyExpectedFiles)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetRoot = tempDir.Path() / "assets";
    const std::filesystem::path currentWindowFile = assetRoot / "windows" / "current.json";
    const std::filesystem::path supportWindowFile = assetRoot / "windows" / "support.json";
    const std::filesystem::path unrelatedWindowFile = assetRoot / "windows" / "unrelated.json";
    const std::filesystem::path radarFile = assetRoot / "pages" / "radar.json";
    const std::filesystem::path homeFile = assetRoot / "pages" / "home.json";

    WriteTextFile(currentWindowFile,
                  R"json({
  "pages": [
    "../pages/radar.json"
  ],
  "defaultPage": "Radar"
})json");
    WriteTextFile(supportWindowFile,
                  R"json({
  "pages": [
    "../pages/home.json",
    "../pages/radar.json"
  ],
  "defaultPage": "Home"
})json");
    WriteTextFile(unrelatedWindowFile,
                  R"json({
  "pages": [
    "../pages/home.json"
  ],
  "defaultPage": "Home"
})json");
    WriteTextFile(radarFile, R"json({"name":"Radar","staticReticles":[]})json");
    WriteTextFile(homeFile, R"json({"name":"Home","staticReticles":[]})json");

    auto [loaded, files] = MakeLoadedWindow(
        currentWindowFile,
        {
            {radarFile, "Radar", true},
        });

    std::unordered_map<std::string, std::string> before;
    for (const std::filesystem::path& file : {currentWindowFile, supportWindowFile, unrelatedWindowFile, radarFile, homeFile})
    {
        before.emplace(std::filesystem::absolute(file).lexically_normal().generic_string(), ReadTextFile(file));
    }

    editor::PageRenameService service;
    const editor::RenamePagePlan plan = service.BuildPlan(
        loaded,
        files,
        editor::RenamePageRequest {0, "Tactical", assetRoot});

    ASSERT_TRUE(plan.canExecute) << plan.error;
    ASSERT_EQ(plan.filesToModify.size(), 2U);

    std::string error;
    ASSERT_TRUE(service.Execute(plan, loaded, files, nullptr, &error)) << error;

    std::vector<std::filesystem::path> changed =
        ChangedFiles(before, {currentWindowFile, supportWindowFile, unrelatedWindowFile, radarFile, homeFile});
    std::sort(changed.begin(), changed.end());

    std::vector<std::filesystem::path> expected = plan.filesToModify;
    std::sort(expected.begin(), expected.end());
    EXPECT_EQ(changed, expected);
}

TEST(PageRenameServiceTests, IncludesExecWindowsWhenScanningAssetRoot)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetRoot = tempDir.Path() / "assets";
    const std::filesystem::path windowFile = assetRoot / "windows" / "demo.json";
    const std::filesystem::path execWindowFile = assetRoot / "_Exec" / "windows" / "staged.json";
    const std::filesystem::path radarFile = assetRoot / "pages" / "radar.json";

    WriteTextFile(windowFile,
                  R"json({
  "pages": [
    "../pages/radar.json"
  ],
  "defaultPage": "Radar"
})json");
    WriteTextFile(execWindowFile,
                  R"json({
  "pages": [
    "../../pages/radar.json"
  ],
  "defaultPage": "Radar"
})json");
    WriteTextFile(radarFile, R"json({"name":"Radar","staticReticles":[]})json");

    auto [loaded, files] = MakeLoadedWindow(
        windowFile,
        {
            {radarFile, "Radar", true},
        });

    editor::PageRenameService service;
    const editor::RenamePagePlan plan = service.BuildPlan(
        loaded,
        files,
        editor::RenamePageRequest {0, "Tactical", assetRoot});

    ASSERT_TRUE(plan.canExecute) << plan.error;
    ASSERT_EQ(plan.references.size(), 2U);
    ASSERT_EQ(plan.filesToModify.size(), 3U);

    std::string error;
    ASSERT_TRUE(service.Execute(plan, loaded, files, nullptr, &error)) << error;
    EXPECT_EQ(json::parse(ReadTextFile(execWindowFile)).at("defaultPage").get<std::string>(), "Tactical");
}

TEST(PageRenameServiceTests, AllowsRenameInsideExecAssetTree)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetRoot = tempDir.Path() / "_Exec" / "v142" / "Win32" / "Debug" / "assets";
    const std::filesystem::path windowFile = assetRoot / "windows" / "demo.json";
    const std::filesystem::path radarFile = assetRoot / "pages" / "radar.json";

    WriteTextFile(windowFile,
                  R"json({
  "pages": [
    "../pages/radar.json"
  ],
  "defaultPage": "Radar"
})json");
    WriteTextFile(radarFile, R"json({"name":"Radar","staticReticles":[]})json");

    auto [loaded, files] = MakeLoadedWindow(
        windowFile,
        {
            {radarFile, "Radar", true},
        });

    editor::PageRenameService service;
    const editor::RenamePagePlan plan = service.BuildPlan(
        loaded,
        files,
        editor::RenamePageRequest {0, "Tactical", assetRoot});

    ASSERT_TRUE(plan.canExecute) << plan.error;
    ASSERT_EQ(plan.references.size(), 1U);

    std::string error;
    ASSERT_TRUE(service.Execute(plan, loaded, files, nullptr, &error)) << error;
    EXPECT_EQ(json::parse(ReadTextFile(radarFile)).at("name").get<std::string>(), "Tactical");
    EXPECT_EQ(json::parse(ReadTextFile(windowFile)).at("defaultPage").get<std::string>(), "Tactical");
}

#if defined(_WIN32)
TEST(PageRenameServiceTests, FailedWindowPromotionRestoresPageAndLeavesEditorStateUntouched)
{
    ScopedTempDir tempDir;
    const auto root = tempDir.Path();
    const auto window = root / "windows" / "current.json";
    const auto page = root / "pages" / "radar.json";
    WriteTextFile(window, R"({"pages":["../pages/radar.json"],"defaultPage":"Radar"})");
    WriteTextFile(page, R"({"name":"Radar","staticReticles":[]})");
    auto [loaded, files] = MakeLoadedWindow(window, {{page, "Radar", true}});
    editor::PageRenameService service;
    const auto plan = service.BuildPlan(loaded, files, {0, "Tactical", root});
    ASSERT_TRUE(plan.canExecute) << plan.error;
    const auto pageBefore = ReadTextFile(page);
    const auto windowBefore = ReadTextFile(window);
    std::filesystem::permissions(window, std::filesystem::perms::owner_read,
                                 std::filesystem::perm_options::replace);
    std::string error;
    const bool success = service.Execute(plan, loaded, files, nullptr, &error);
    std::filesystem::permissions(window, std::filesystem::perms::owner_write,
                                 std::filesystem::perm_options::add);
    EXPECT_FALSE(success);
    EXPECT_FALSE(error.empty());
    EXPECT_EQ(ReadTextFile(page), pageBefore);
    EXPECT_EQ(ReadTextFile(window), windowBefore);
    EXPECT_EQ(loaded.document.pages.front().name, "Radar");
}
#endif

TEST(PageRenameServiceTests, RenamesPageInsideUserTreeWithoutAssetsFolder)
{
    ScopedTempDir tempDir;
    const std::filesystem::path projectRoot = tempDir.Path() / "my_mfd";
    const std::filesystem::path windowFile = projectRoot / "windows" / "demo.json";
    const std::filesystem::path radarFile = projectRoot / "pages" / "radar.json";

    WriteTextFile(windowFile, R"json({"pages":["../pages/radar.json"],"defaultPage":"Radar"})json");
    WriteTextFile(radarFile, R"json({"name":"Radar","staticReticles":[]})json");
    auto [loaded, files] = MakeLoadedWindow(windowFile, {{radarFile, "Radar", true}});

    const editor::EditorAssetPathService paths;
    const std::filesystem::path scanRoot = paths.ResolveRenameScanRoot(radarFile, windowFile);
    editor::PageRenameService service;
    const editor::RenamePagePlan plan =
        service.BuildPlan(loaded, files, editor::RenamePageRequest {0, "Tactical", scanRoot});

    ASSERT_TRUE(plan.canExecute) << plan.error;
    std::string error;
    ASSERT_TRUE(service.Execute(plan, loaded, files, nullptr, &error)) << error;
    EXPECT_EQ(json::parse(ReadTextFile(radarFile)).at("name").get<std::string>(), "Tactical");
    EXPECT_EQ(json::parse(ReadTextFile(windowFile)).at("defaultPage").get<std::string>(), "Tactical");
}

TEST(PageRenameServiceTests, ContentOnlyIssueInUnrelatedWindowWarnsInsteadOfBlocking)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetRoot = tempDir.Path() / "assets";
    const std::filesystem::path windowFile = assetRoot / "windows" / "demo.json";
    const std::filesystem::path otherWindowFile = assetRoot / "windows" / "other.json";
    const std::filesystem::path radarFile = assetRoot / "pages" / "radar.json";

    WriteTextFile(windowFile, R"json({"pages":["../pages/radar.json"],"defaultPage":"Radar"})json");
    WriteTextFile(otherWindowFile, R"json({"pages":[],"icon":42})json");
    WriteTextFile(radarFile, R"json({"name":"Radar","staticReticles":[]})json");
    auto [loaded, files] = MakeLoadedWindow(windowFile, {{radarFile, "Radar", true}});

    editor::PageRenameService service;
    const editor::RenamePagePlan plan =
        service.BuildPlan(loaded, files, editor::RenamePageRequest {0, "Tactical", assetRoot});

    ASSERT_TRUE(plan.canExecute) << plan.error;
    const bool warned = std::any_of(plan.warnings.begin(),
                                    plan.warnings.end(),
                                    [](const std::string& warning)
                                    { return warning.find("other.json") != std::string::npos; });
    EXPECT_TRUE(warned);
}

TEST(PageRenameServiceTests, MalformedPageListMentioningThePageStillBlocks)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetRoot = tempDir.Path() / "assets";
    const std::filesystem::path windowFile = assetRoot / "windows" / "demo.json";
    const std::filesystem::path otherWindowFile = assetRoot / "windows" / "other.json";
    const std::filesystem::path radarFile = assetRoot / "pages" / "radar.json";

    WriteTextFile(windowFile, R"json({"pages":["../pages/radar.json"],"defaultPage":"Radar"})json");
    // The list is malformed and still names the page file, so a reference may be hidden.
    WriteTextFile(otherWindowFile, R"json({"pages":[42,"../pages/radar.json"]})json");
    WriteTextFile(radarFile, R"json({"name":"Radar","staticReticles":[]})json");
    auto [loaded, files] = MakeLoadedWindow(windowFile, {{radarFile, "Radar", true}});

    editor::PageRenameService service;
    const editor::RenamePagePlan plan =
        service.BuildPlan(loaded, files, editor::RenamePageRequest {0, "Tactical", assetRoot});

    EXPECT_FALSE(plan.canExecute);
    EXPECT_NE(plan.error.find("other.json"), std::string::npos);
}

TEST(PageRenameServiceTests, InvalidWindowNamingThePageThroughJsonEscapesStillBlocks)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetRoot = tempDir.Path() / "assets";
    const std::filesystem::path windowFile = assetRoot / "windows" / "demo.json";
    const std::filesystem::path brokenWindowFile = assetRoot / "windows" / "broken.json";
    const std::filesystem::path radarFile = assetRoot / "pages" / "radar.json";

    WriteTextFile(windowFile, R"json({"pages":["../pages/radar.json"],"defaultPage":"Radar"})json");
    // Truncated window whose page entry spells "radar.json" with one \u escape and escaped solidi.
    const std::string brokenContent =
        R"json({ "defaultPage": "Radar", "pages": ["..\/pages\/r)json" + EscapedLowerA() + R"json(dar.json")json";
    ASSERT_EQ(brokenContent.find("radar.json"), std::string::npos);
    WriteTextFile(brokenWindowFile, brokenContent);
    WriteTextFile(radarFile, R"json({"name":"Radar","staticReticles":[]})json");
    auto [loaded, files] = MakeLoadedWindow(windowFile, {{radarFile, "Radar", true}});

    editor::PageRenameService service;
    const editor::RenamePagePlan plan =
        service.BuildPlan(loaded, files, editor::RenamePageRequest {0, "Tactical", assetRoot});

    EXPECT_FALSE(plan.canExecute);
    EXPECT_NE(plan.error.find("broken.json"), std::string::npos) << plan.error;
    EXPECT_EQ(ReadTextFile(brokenWindowFile), brokenContent);
}

TEST(PageRenameServiceTests, RenamesDefaultPageOfValidWindowNamingThePageThroughJsonEscapes)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetRoot = tempDir.Path() / "assets";
    const std::filesystem::path windowFile = assetRoot / "windows" / "demo.json";
    const std::filesystem::path escapedWindowFile = assetRoot / "windows" / "escaped.json";
    const std::filesystem::path radarFile = assetRoot / "pages" / "radar.json";

    WriteTextFile(windowFile, R"json({"pages":["../pages/radar.json"],"defaultPage":"Radar"})json");
    const std::string escapedContent = R"json({"pages":["..\/pages\/r)json" + EscapedLowerA() +
                                       R"json(dar.json"],"defaultPage":"R)json" + EscapedLowerA() + R"json(dar"})json";
    ASSERT_EQ(escapedContent.find("adar"), std::string::npos);
    WriteTextFile(escapedWindowFile, escapedContent);
    WriteTextFile(radarFile, R"json({"name":"Radar","staticReticles":[]})json");
    auto [loaded, files] = MakeLoadedWindow(windowFile, {{radarFile, "Radar", true}});

    editor::PageRenameService service;
    const editor::RenamePagePlan plan =
        service.BuildPlan(loaded, files, editor::RenamePageRequest {0, "Tactical", assetRoot});

    ASSERT_TRUE(plan.canExecute) << plan.error;
    ASSERT_EQ(plan.references.size(), 2U);

    std::string error;
    ASSERT_TRUE(service.Execute(plan, loaded, files, nullptr, &error)) << error;
    EXPECT_EQ(json::parse(ReadTextFile(escapedWindowFile)).at("defaultPage").get<std::string>(), "Tactical");
    EXPECT_EQ(json::parse(ReadTextFile(windowFile)).at("defaultPage").get<std::string>(), "Tactical");
}

TEST(PageRenameServiceTests, InvalidWindowOutsideAnyWindowsFolderNamingThePageStillBlocks)
{
    ScopedTempDir tempDir;
    const std::filesystem::path projectRoot = tempDir.Path() / "my_mfd";
    const std::filesystem::path windowFile = projectRoot / "hmi" / "demo.json";
    const std::filesystem::path brokenWindowFile = projectRoot / "hmi" / "broken.json";
    const std::filesystem::path radarFile = projectRoot / "pages" / "radar.json";

    WriteTextFile(windowFile, R"json({"pages":["../pages/radar.json"],"defaultPage":"Radar"})json");
    WriteTextFile(brokenWindowFile, R"json({ "defaultPage": "Radar", "pages": ["../pages/radar.json")json");
    WriteTextFile(radarFile, R"json({"name":"Radar","staticReticles":[]})json");
    auto [loaded, files] = MakeLoadedWindow(windowFile, {{radarFile, "Radar", true}});

    editor::PageRenameService service;
    const editor::RenamePagePlan plan =
        service.BuildPlan(loaded, files, editor::RenamePageRequest {0, "Tactical", projectRoot});

    EXPECT_FALSE(plan.canExecute);
    EXPECT_NE(plan.error.find("broken.json"), std::string::npos) << plan.error;
}

TEST(PageRenameServiceTests, InvalidUnrelatedFilesOutsideAnyWindowsFolderDoNotBlock)
{
    ScopedTempDir tempDir;
    const std::filesystem::path projectRoot = tempDir.Path() / "my_mfd";
    const std::filesystem::path windowFile = projectRoot / "hmi" / "demo.json";
    const std::filesystem::path brokenWindowFile = projectRoot / "hmi" / "broken.json";
    const std::filesystem::path brokenPageFile = projectRoot / "pages" / "broken_page.json";
    const std::filesystem::path radarFile = projectRoot / "pages" / "radar.json";

    WriteTextFile(windowFile, R"json({"pages":["../pages/radar.json"],"defaultPage":"Radar"})json");
    WriteTextFile(brokenWindowFile, R"json({ "defaultPage": "Engine", "pages": ["../pages/engine.json")json");
    WriteTextFile(brokenPageFile, R"json({ "name": "Broken", "staticReticles": [ )json");
    WriteTextFile(radarFile, R"json({"name":"Radar","staticReticles":[]})json");
    auto [loaded, files] = MakeLoadedWindow(windowFile, {{radarFile, "Radar", true}});

    editor::PageRenameService service;
    const editor::RenamePagePlan plan =
        service.BuildPlan(loaded, files, editor::RenamePageRequest {0, "Tactical", projectRoot});

    ASSERT_TRUE(plan.canExecute) << plan.error;
    EXPECT_TRUE(HasWarningAbout(plan.warnings, "broken.json"));
    EXPECT_TRUE(HasWarningAbout(plan.warnings, "broken_page.json"));
}

TEST(PageRenameServiceTests, WindowWithNonArrayPageListNamingThePageBlocks)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetRoot = tempDir.Path() / "assets";
    const std::filesystem::path windowFile = assetRoot / "windows" / "demo.json";
    const std::filesystem::path malformedWindowFile = assetRoot / "windows" / "malformed.json";
    const std::filesystem::path radarFile = assetRoot / "pages" / "radar.json";

    WriteTextFile(windowFile, R"json({"pages":["../pages/radar.json"],"defaultPage":"Radar"})json");
    // Valid JSON, but the page list is an object: no page reference can be read from it.
    WriteTextFile(malformedWindowFile,
                  R"json({"title":"Malformed","pages":{"first":"../pages/radar.json"},"defaultPage":"Radar"})json");
    WriteTextFile(radarFile, R"json({"name":"Radar","staticReticles":[]})json");
    auto [loaded, files] = MakeLoadedWindow(windowFile, {{radarFile, "Radar", true}});

    editor::PageRenameService service;
    const editor::RenamePagePlan plan =
        service.BuildPlan(loaded, files, editor::RenamePageRequest {0, "Tactical", assetRoot});

    EXPECT_FALSE(plan.canExecute);
    EXPECT_NE(plan.error.find("malformed.json"), std::string::npos) << plan.error;
}

TEST(PageRenameServiceTests, RenamesDefaultPageOfWindowNamingThePageFileWithAnotherLetterCase)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetRoot = tempDir.Path() / "assets";
    const std::filesystem::path windowFile = assetRoot / "windows" / "demo.json";
    const std::filesystem::path otherWindowFile = assetRoot / "windows" / "other.json";
    const std::filesystem::path radarFile = assetRoot / "pages" / "radar.json";

    WriteTextFile(windowFile, R"json({"pages":["../pages/radar.json"],"defaultPage":"Radar"})json");
    // Windows resolves this entry to the same file; the editor compares asset paths case-insensitively.
    WriteTextFile(otherWindowFile, R"json({"pages":["../Pages/Radar.JSON"],"defaultPage":"Radar"})json");
    WriteTextFile(radarFile, R"json({"name":"Radar","staticReticles":[]})json");
    auto [loaded, files] = MakeLoadedWindow(windowFile, {{radarFile, "Radar", true}});

    editor::PageRenameService service;
    const editor::RenamePagePlan plan =
        service.BuildPlan(loaded, files, editor::RenamePageRequest {0, "Tactical", assetRoot});

    ASSERT_TRUE(plan.canExecute) << plan.error;
    std::string error;
    ASSERT_TRUE(service.Execute(plan, loaded, files, nullptr, &error)) << error;
    EXPECT_EQ(json::parse(ReadTextFile(otherWindowFile)).at("defaultPage").get<std::string>(), "Tactical");
}

TEST(PageRenameServiceTests, SavingAPreRenameSnapshotBreaksTheOtherWindowsOfTheProject)
{
    // Characterization of the reason why the editor drops its Undo history after a global rename: an
    // Undo snapshot is a complete copy of the loaded document and file layout, exactly like the copy below.
    ScopedTempDir tempDir;
    const std::filesystem::path assetRoot = tempDir.Path() / "assets";
    const std::filesystem::path currentWindowFile = assetRoot / "windows" / "current.json";
    const std::filesystem::path otherWindowFile = assetRoot / "windows" / "other.json";
    const std::filesystem::path pageFile = assetRoot / "pages" / "main.json";
    const std::string windowJson =
        R"json({"reticleLibraryFolder":"../reticles","pages":["../pages/main.json"],"defaultPage":"Main"})json";
    WriteTextFile(currentWindowFile, windowJson);
    WriteTextFile(otherWindowFile, windowJson);
    WriteTextFile(pageFile, R"json({"name":"Main","layers":[{"id":"default"}]})json");
    std::filesystem::create_directories(assetRoot / "reticles");

    mfd::JsonLoader loader;
    mfd::LoadedWindowConfiguration loaded = loader.LoadWindowConfigurationForAuthoring(currentWindowFile);
    editor::EditorFileLayout files;
    files.pageFiles = loaded.window.pageFiles;
    const mfd::LoadedWindowConfiguration snapshotLoaded = loaded;
    const editor::EditorFileLayout snapshotFiles = files;

    editor::PageRenameService service;
    const editor::RenamePagePlan plan =
        service.BuildPlan(loaded, files, editor::RenamePageRequest {0, "Home", assetRoot});
    ASSERT_TRUE(plan.canExecute) << plan.error;
    std::string error;
    ASSERT_TRUE(service.Execute(plan, loaded, files, nullptr, &error)) << error;
    ASSERT_EQ(loader.LoadWindowConfigurationForAuthoring(otherWindowFile).document.pages.front().name, "Home")
        << "the rename itself keeps the other window loadable";

    // What Undo past the rename followed by Save would do if the history survived the rename.
    ASSERT_TRUE(editor::SaveEditorDocument(snapshotLoaded, snapshotFiles, &error)) << error;

    EXPECT_EQ(json::parse(ReadTextFile(pageFile)).at("name").get<std::string>(), "Main");
    EXPECT_EQ(json::parse(ReadTextFile(otherWindowFile)).at("defaultPage").get<std::string>(), "Home");
    std::string loadFailure;
    try
    {
        loader.LoadWindowConfigurationForAuthoring(otherWindowFile);
    }
    catch (const std::exception& exception)
    {
        loadFailure = exception.what();
    }
    EXPECT_NE(loadFailure.find("defaultPage 'Home'"), std::string::npos)
        << "the other window names a default page that the saved snapshot renamed back: " << loadFailure;
}

TEST(PageRenameServiceTests, RecoveringAPreRenameSnapshotBreaksTheOtherWindowsOfTheProject)
{
    // Characterization, green before and after the correction by design: it states why the editor
    // rewrites or removes its crash-recovery snapshot after a global rename. A snapshot is a complete
    // serialized copy of the document, written by the autosave up to 30 seconds earlier. The decision
    // itself is ResolveRecoverySnapshotAfterGlobalRename; its call in FinishGlobalRename is a manual check.
    ScopedTempDir tempDir;
    const std::filesystem::path assetRoot = tempDir.Path() / "assets";
    const std::filesystem::path currentWindowFile = assetRoot / "windows" / "current.json";
    const std::filesystem::path otherWindowFile = assetRoot / "windows" / "other.json";
    const std::filesystem::path pageFile = assetRoot / "pages" / "main.json";
    const std::string windowJson =
        R"json({"reticleLibraryFolder":"../reticles","pages":["../pages/main.json"],"defaultPage":"Main"})json";
    WriteTextFile(currentWindowFile, windowJson);
    WriteTextFile(otherWindowFile, windowJson);
    WriteTextFile(pageFile, R"json({"name":"Main","layers":[{"id":"default"}]})json");
    std::filesystem::create_directories(assetRoot / "reticles");

    mfd::JsonLoader loader;
    mfd::LoadedWindowConfiguration loaded = loader.LoadWindowConfigurationForAuthoring(currentWindowFile);
    editor::EditorFileLayout files;
    files.pageFiles = loaded.window.pageFiles;
    // What the autosave wrote while the document was dirty, before the rename.
    const std::string snapshotBeforeRename = editor::SerializeRecoveryBundleToJsonString(loaded, files);

    editor::PageRenameService service;
    const editor::RenamePagePlan plan =
        service.BuildPlan(loaded, files, editor::RenamePageRequest {0, "Home", assetRoot});
    ASSERT_TRUE(plan.canExecute) << plan.error;
    std::string error;
    ASSERT_TRUE(service.Execute(plan, loaded, files, nullptr, &error)) << error;
    ASSERT_EQ(loader.LoadWindowConfigurationForAuthoring(otherWindowFile).document.pages.front().name, "Home")
        << "the rename itself keeps the other window loadable";
    // What the editor writes instead once the rename is committed (RecoverySnapshotAction::Rewrite).
    const std::string snapshotAfterRename = editor::SerializeRecoveryBundleToJsonString(loaded, files);

    // "Recover" after an abnormal exit, had the pre-rename snapshot been left on disk.
    std::filesystem::path recoveredWindowFile;
    ASSERT_TRUE(editor::RestoreRecoveryBundle(snapshotBeforeRename, assetRoot, recoveredWindowFile, &error)) << error;

    EXPECT_EQ(json::parse(ReadTextFile(pageFile)).at("name").get<std::string>(), "Main");
    EXPECT_EQ(json::parse(ReadTextFile(otherWindowFile)).at("defaultPage").get<std::string>(), "Home");
    std::string loadFailure;
    try
    {
        loader.LoadWindowConfigurationForAuthoring(otherWindowFile);
    }
    catch (const std::exception& exception)
    {
        loadFailure = exception.what();
    }
    EXPECT_NE(loadFailure.find("defaultPage 'Home'"), std::string::npos)
        << "the other window names a default page that the recovered snapshot renamed back: " << loadFailure;

    // The snapshot rewritten after the rename recovers a project every window of which still loads.
    ASSERT_TRUE(editor::RestoreRecoveryBundle(snapshotAfterRename, assetRoot, recoveredWindowFile, &error)) << error;
    EXPECT_EQ(json::parse(ReadTextFile(pageFile)).at("name").get<std::string>(), "Home");
    EXPECT_EQ(loader.LoadWindowConfigurationForAuthoring(otherWindowFile).document.pages.front().name, "Home");
    EXPECT_EQ(loader.LoadWindowConfigurationForAuthoring(recoveredWindowFile).document.pages.front().name, "Home");
}

TEST(PageRenameServiceTests, JsonAboveTheScanBudgetBlocksTheRenameAndNamesTheFile)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetRoot = tempDir.Path() / "assets";
    const std::filesystem::path windowFile = assetRoot / "windows" / "demo.json";
    const std::filesystem::path radarFile = assetRoot / "pages" / "radar.json";
    const std::filesystem::path oversizedFile = assetRoot / "data" / "oversized.json";
    WriteTextFile(windowFile, R"json({"pages":["../pages/radar.json"],"defaultPage":"Radar"})json");
    WriteTextFile(radarFile, R"json({"name":"Radar","staticReticles":[]})json");
    // Valid JSON, one byte above the budget: the unbounded scan parsed it and found nothing to report.
    std::string oversizedJson = R"json({"note":"too large to scan"})json";
    oversizedJson.resize(static_cast<std::size_t>(editor::internal::kMaxScannedJsonFileBytes) + 1U, ' ');
    WriteTextFile(oversizedFile, oversizedJson);

    auto [loaded, files] = MakeLoadedWindow(windowFile, {{radarFile, "Radar", true}});
    const editor::RenamePagePlan plan =
        editor::PageRenameService().BuildPlan(loaded, files, editor::RenamePageRequest {0, "Tactical", assetRoot});

    EXPECT_FALSE(plan.canExecute) << "a file that was not scanned may hide a reference to the page";
    EXPECT_NE(plan.error.find("oversized.json"), std::string::npos) << plan.error;
    EXPECT_NE(plan.error.find(editor::internal::OversizedJsonScanMessage(editor::internal::AssetTreeScanBudget {})),
              std::string::npos)
        << plan.error;
}
