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
#include "internal/EditorRenameExecution.h"
#include "mfd/io/JsonLoader.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <ostream>
#include <stdexcept>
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

namespace
{
/**
 * @brief Reads every regular file below one folder, and where every symbolic link below it leads.
 * @return File contents keyed by path, and link targets keyed by link path followed by " ->": two equal
 * snapshots prove that nothing was written, created or removed, and that no link became a regular file.
 * A link to a file is listed twice: as a link, and with the content of the file it leads to.
 */
std::map<std::string, std::string> SnapshotTree(const std::filesystem::path& root)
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
            snapshot.emplace(entry.path().generic_string(), ReadTextFile(entry.path()));
        }
    }

    return snapshot;
}

/**
 * @brief An open window saved exactly as it is loaded: pages Main (default) and Other.
 * @note Each test changes the document only, or the files only, before planning a page rename.
 */
class PageRenameOpenDocumentTests : public ::testing::Test
{
protected:
    void SetUp() override
    {
        assetRoot_ = tempDir_.Path() / "assets";
        windowFile_ = assetRoot_ / "windows" / "current.json";
        mainFile_ = assetRoot_ / "pages" / "main.json";
        otherFile_ = assetRoot_ / "pages" / "other.json";
        WriteTextFile(windowFile_,
                      R"json({"reticleLibraryFolder":"../reticles","pages":["../pages/main.json","../pages/other.json"],"defaultPage":"Main"})json");
        WriteTextFile(mainFile_, R"json({"name":"Main","layers":[{"id":"layer"}],"staticReticles":[]})json");
        WriteTextFile(otherFile_, R"json({"name":"Other","layers":[{"id":"layer"}],"staticReticles":[]})json");
        std::filesystem::create_directories(assetRoot_ / "reticles");
        std::tie(loaded_, files_) = MakeLoadedWindow(windowFile_, {{mainFile_, "Main", true}, {otherFile_, "Other", false}});
    }

    /** @brief Removes one page from the open window without saving, as "Remove from window" does. */
    void RemovePageFromTheDocument(const std::size_t pageIndex)
    {
        loaded_.document.pages.erase(loaded_.document.pages.begin() + static_cast<std::ptrdiff_t>(pageIndex));
        files_.pageFiles.erase(files_.pageFiles.begin() + static_cast<std::ptrdiff_t>(pageIndex));
    }

    [[nodiscard]] editor::RenamePagePlan PlanRename(const int pageIndex, const std::string& newPageName) const
    {
        return service_.BuildPlan(loaded_, files_, editor::RenamePageRequest {pageIndex, newPageName, assetRoot_});
    }

    /**
     * @brief Plans the rename, expects a refusal and proves that the refused plan cannot write anything.
     * @return The refused plan.
     */
    [[nodiscard]] editor::RenamePagePlan PlanExpectingRefusalWithoutAnyWrite(const int pageIndex,
                                                                             const std::string& newPageName)
    {
        const std::map<std::string, std::string> before = SnapshotTree(assetRoot_);
        const std::string nameBefore = loaded_.document.pages[static_cast<std::size_t>(pageIndex)].name;

        const editor::RenamePagePlan plan = PlanRename(pageIndex, newPageName);
        EXPECT_FALSE(plan.canExecute) << "'" << newPageName << "' was accepted";
        std::string error;
        EXPECT_FALSE(service_.Execute(plan, loaded_, files_, nullptr, &error));

        EXPECT_EQ(SnapshotTree(assetRoot_), before) << "a refused rename must not write, create or remove a file";
        EXPECT_EQ(loaded_.document.pages[static_cast<std::size_t>(pageIndex)].name, nameBefore);
        return plan;
    }

    /** @brief Path spelling used by the service in its messages. */
    [[nodiscard]] static std::string Shown(const std::filesystem::path& file)
    {
        return std::filesystem::absolute(file).lexically_normal().string();
    }

    ScopedTempDir tempDir_;
    std::filesystem::path assetRoot_;
    std::filesystem::path windowFile_;
    std::filesystem::path mainFile_;
    std::filesystem::path otherFile_;
    mfd::LoadedWindowConfiguration loaded_;
    editor::EditorFileLayout files_;
    editor::PageRenameService service_;
};
} // namespace

// ED-03: the page list of the open window is compared on disk and in the editor.

TEST_F(PageRenameOpenDocumentTests, PageListedOnlyByTheSavedWindowWithTheNewNameBlocksTheRename)
{
    // "Other" is removed from the window in the editor and the window is not saved: on disk it still lists it.
    RemovePageFromTheDocument(1U);

    const editor::RenamePagePlan plan = PlanExpectingRefusalWithoutAnyWrite(0, "Other");

    EXPECT_EQ(plan.error, "Refusing the rename because one referenced window already contains page name 'Other'.");
    ASSERT_EQ(plan.collisions.size(), 1U);
    EXPECT_EQ(plan.collisions.front().windowFile.string(), Shown(windowFile_));
    EXPECT_EQ(plan.collisions.front().conflictingPageFile.string(), Shown(otherFile_));
}

TEST_F(PageRenameOpenDocumentTests, SavedWindowThatDoesNotListTheRenamedPageBlocksTheRename)
{
    // The editor replaced main.json by a copy with the same page name and the window is not saved. Renaming
    // the copy would rewrite the saved window's defaultPage, which still designates main.json.
    const std::filesystem::path copyFile = assetRoot_ / "pages" / "copy.json";
    WriteTextFile(copyFile, R"json({"name":"Main","layers":[{"id":"layer"}],"staticReticles":[]})json");
    files_.pageFiles[0] = copyFile;

    const editor::RenamePagePlan plan = PlanExpectingRefusalWithoutAnyWrite(0, "Home");

    EXPECT_EQ(plan.error,
              "Save the current window before renaming this page globally because the window file on disk does not "
              "list this page yet: " + Shown(windowFile_));
    mfd::JsonLoader loader;
    EXPECT_EQ(loader.LoadWindowConfigurationForAuthoring(windowFile_).document.pages.front().name, "Main")
        << "the saved window must still load with its own default page";
}

TEST_F(PageRenameOpenDocumentTests, SavedWindowWhosePageListCannotBeScannedBlocksTheRename)
{
    // Another program replaced the page list by an object: what the saved window lists is unknown.
    WriteTextFile(windowFile_, R"json({"pages":{"first":"../pages/main.json"},"defaultPage":"Main"})json");

    const editor::RenamePagePlan plan = PlanExpectingRefusalWithoutAnyWrite(0, "Home");

    EXPECT_EQ(plan.error,
              "Save or reload the current window before renaming this page globally because its window file on disk "
              "could not be scanned: " + Shown(windowFile_) + " (Window pages field must be a JSON array)");
}

TEST_F(PageRenameOpenDocumentTests, PageListedOnlyByTheSavedWindowThatCannotBeReadBlocksTheRename)
{
    RemovePageFromTheDocument(1U);
    // The page the saved window still lists is truncated: nothing proves it does not carry the new name.
    WriteTextFile(otherFile_, R"json({"name":"Hom)json");

    const editor::RenamePagePlan plan = PlanExpectingRefusalWithoutAnyWrite(0, "Home");

    EXPECT_EQ(plan.error.find("Save or reload the current window before renaming this page globally because page JSON '" +
                              Shown(otherFile_) + "', which only the saved window still lists, could not be read: "),
              0U)
        << plan.error;
}

TEST_F(PageRenameOpenDocumentTests, UnsavedPageListChangesAroundTheRenamedPageDoNotBlock)
{
    // "Other" removed and a new page added, both unsaved: the saved window still lists main.json, and the
    // page it lists only on disk does not carry the new name.
    RemovePageFromTheDocument(1U);
    AddPage(loaded_, files_, assetRoot_ / "pages" / "draft.json", "Draft", false);

    const editor::RenamePagePlan plan = PlanRename(0, "Home");
    ASSERT_TRUE(plan.canExecute) << plan.error;
    EXPECT_TRUE(plan.collisions.empty());
    std::string error;
    ASSERT_TRUE(service_.Execute(plan, loaded_, files_, nullptr, &error)) << error;

    mfd::JsonLoader loader;
    const mfd::LoadedWindowConfiguration reloaded = loader.LoadWindowConfigurationForAuthoring(windowFile_);
    ASSERT_EQ(reloaded.document.pages.size(), 2U);
    EXPECT_EQ(reloaded.document.pages[0].name, "Home");
    EXPECT_TRUE(reloaded.document.pages[0].defaultPage);
    EXPECT_EQ(loaded_.document.pages[0].name, "Home");
}

TEST_F(PageRenameOpenDocumentTests, UnsavedPageOfTheOpenWindowWithTheNewNameStillCollides)
{
    AddPage(loaded_, files_, assetRoot_ / "pages" / "draft.json", "Draft", false);

    const editor::RenamePagePlan plan = PlanExpectingRefusalWithoutAnyWrite(0, "draft");

    EXPECT_EQ(plan.error, "Refusing the rename because one referenced window already contains page name 'draft'.");
    ASSERT_EQ(plan.collisions.size(), 1U) << "a page listed on disk and in the editor is reported once";
}

// ED-01, related note: a commit whose cleanup fails is a committed rename, not a failed one.

namespace
{
/** @brief Commit fault injection: no backup file can be removed once the transaction is committed. */
void FailBackupCleanup(const editor::internal::FileCommitPoint point, const std::filesystem::path& path)
{
    if (point == editor::internal::FileCommitPoint::Cleanup &&
        path.filename().string().find(".mfd_backup_") != std::string::npos)
    {
        throw std::runtime_error("backup locked");
    }
}

/** @brief Commit fault injection: no staged file can be promoted, so the transaction is rolled back. */
void FailPromotion(const editor::internal::FileCommitPoint point, const std::filesystem::path&)
{
    if (point == editor::internal::FileCommitPoint::Promote)
    {
        throw std::runtime_error("promotion refused");
    }
}
} // namespace

TEST_F(PageRenameOpenDocumentTests, CleanupFailureAfterTheCommitStillRenamesTheOpenDocument)
{
    const editor::RenamePagePlan plan = PlanRename(0, "Home");
    ASSERT_TRUE(plan.canExecute) << plan.error;
    editor::RenamePageResult result;
    std::string error = "not cleared";
    mfd::AssetFileRevisions revisions;

    const bool renamed =
        editor::internal::ExecutePageRename(plan, loaded_, files_, &result, &error, &revisions, FailBackupCleanup);

    // The files are committed. A reported failure would keep the old name in the document, and the next
    // Save would write it back over a project whose windows already use the new one.
    EXPECT_TRUE(renamed) << error;
    EXPECT_TRUE(error.empty()) << error;
    EXPECT_EQ(json::parse(ReadTextFile(mainFile_)).at("name").get<std::string>(), "Home");
    EXPECT_EQ(json::parse(ReadTextFile(windowFile_)).at("defaultPage").get<std::string>(), "Home");
    EXPECT_EQ(loaded_.document.pages[0].name, "Home");
    EXPECT_EQ(loaded_.document.pages[0].normalizedName, "home");
    EXPECT_EQ(result.warning.find("Assets committed, but transaction cleanup was incomplete:"), 0U) << result.warning;
    EXPECT_NE(result.warning.find("backup locked"), std::string::npos) << result.warning;
    EXPECT_EQ(result.modifiedFiles.size(), 2U);
    ASSERT_EQ(revisions.size(), 2U) << "the watcher needs the revisions of the files the rename wrote";
    EXPECT_EQ(revisions.at(Shown(mainFile_)).fingerprint,
              mfd::MakeAssetFileRevision(ReadTextFile(mainFile_), {}).fingerprint);
    EXPECT_EQ(revisions.at(Shown(windowFile_)).fingerprint,
              mfd::MakeAssetFileRevision(ReadTextFile(windowFile_), {}).fingerprint);
}

TEST_F(PageRenameOpenDocumentTests, RolledBackCommitLeavesTheOpenDocumentAndTheFilesUntouched)
{
    const editor::RenamePagePlan plan = PlanRename(0, "Home");
    ASSERT_TRUE(plan.canExecute) << plan.error;
    const std::map<std::string, std::string> before = SnapshotTree(assetRoot_);
    editor::RenamePageResult result;
    std::string error;
    mfd::AssetFileRevisions revisions;

    EXPECT_FALSE(editor::internal::ExecutePageRename(plan, loaded_, files_, &result, &error, &revisions, FailPromotion));

    EXPECT_NE(error.find("promotion refused"), std::string::npos) << error;
    EXPECT_EQ(SnapshotTree(assetRoot_), before);
    EXPECT_EQ(loaded_.document.pages[0].name, "Main");
    EXPECT_TRUE(revisions.empty());
    EXPECT_TRUE(result.warning.empty());
}

TEST(GlobalRenameStatusTests, CommittedRenameReportsLeftoverTransactionFilesAfterItsSummary)
{
    EXPECT_EQ(editor::internal::DescribeCommittedRename("Page 'Main' renamed to 'Home'.", {}),
              "Page 'Main' renamed to 'Home'.");
    EXPECT_EQ(editor::internal::DescribeCommittedRename("Page 'Main' renamed to 'Home'.", "Assets committed, but X"),
              "Page 'Main' renamed to 'Home'. Warning: Assets committed, but X");
}

// A scan error refusal says what is known: a file that names the page, a file that could not be checked,
// or a scan that was cut short.

namespace
{
/**
 * @brief Creates JSON files that exhaust the total JSON budget of one scan, without writing their bytes.
 * @note Each file is admitted alone (it has the per-file budget size); together they exceed the total
 * budget, so the scan stops on the scanned root whatever the enumeration order.
 */
void CreateJsonFilesExceedingTheScanBudget(const std::filesystem::path& folder)
{
    const std::uintmax_t fileBytes = editor::internal::kMaxScannedJsonFileBytes;
    const std::uintmax_t fileCount = editor::internal::kMaxScannedJsonBytes / fileBytes + 1U;
    for (std::uintmax_t fileIndex = 0U; fileIndex < fileCount; ++fileIndex)
    {
        const std::filesystem::path file = folder / ("filler_" + std::to_string(fileIndex) + ".json");
        WriteTextFile(file, "");
        std::filesystem::resize_file(file, fileBytes);
    }
}
} // namespace

TEST_F(PageRenameOpenDocumentTests, ScanErrorOnAFileThatCannotBeCheckedDoesNotClaimAMention)
{
    // Binary content: the file cannot be decoded, so whether it names the page file is unknown.
    const std::filesystem::path binaryFile = assetRoot_ / "windows" / "binary.json";
    WriteTextFile(binaryFile, std::string("{\"pages\":[") + std::string(1U, '\0'));

    const editor::RenamePagePlan plan = PlanExpectingRefusalWithoutAnyWrite(0, "Home");

    EXPECT_EQ(plan.error.find(
                  "Safe global rename requires valid window JSON files under the scanned assets root. Fix this file "
                  "first because it could not be checked for a mention of 'main.json' and may be a window listing "
                  "this page. Scan error: " + Shown(binaryFile) + " ("),
              0U)
        << plan.error;
}

TEST_F(PageRenameOpenDocumentTests, ScanCutShortIsReportedAsAnIncompleteScanNotAsAFileToFix)
{
    CreateJsonFilesExceedingTheScanBudget(assetRoot_ / "data");

    const editor::RenamePagePlan plan = PlanRename(0, "Home");

    EXPECT_FALSE(plan.canExecute);
    EXPECT_EQ(plan.error,
              "Safe global rename requires a complete scan of the assets root. The scan was cut short, so a window "
              "listing this page may be missing from this review. Scan error: " + Shown(assetRoot_) + " (" +
                  editor::internal::StoppedScanMessage(editor::internal::AssetTreeScanBudget {}) + ")");
}

// ST-02, ST-13: a link that the scan cannot read through refuses the rename and says which link.

namespace
{
/** @brief Creates a symbolic link; `false` when the platform refuses it (the caller skips). */
bool CreateLink(const std::filesystem::path& target, const std::filesystem::path& link, const bool toFolder)
{
    std::error_code error;
    if (toFolder)
    {
        std::filesystem::create_directory_symlink(target, link, error);
    }
    else
    {
        std::filesystem::create_symlink(target, link, error);
    }
    return !error;
}
} // namespace

TEST_F(PageRenameOpenDocumentTests, WindowReachedOnlyThroughAFolderLinkBlocksTheRename)
{
    // The window outside the tree lists the page and names it as default page: a rename must rewrite it.
    const std::filesystem::path outsideWindow = tempDir_.Path() / "outside" / "other.json";
    WriteTextFile(outsideWindow, R"json({"pages":["../assets/pages/main.json"],"defaultPage":"Main"})json");
    const std::filesystem::path link = assetRoot_ / "linked";
    if (!CreateLink(outsideWindow.parent_path(), link, true))
    {
        GTEST_SKIP() << "symbolic links to folders cannot be created here";
    }
    const std::string outsideBefore = ReadTextFile(outsideWindow);

    const editor::RenamePagePlan plan = PlanExpectingRefusalWithoutAnyWrite(0, "Home");

    EXPECT_EQ(plan.error.find("Safe global rename requires a complete scan of the assets root. The scan was cut "
                              "short, so a window listing this page may be missing from this review. Scan error: " +
                              Shown(assetRoot_) + " ("),
              0U)
        << plan.error;
    EXPECT_NE(plan.error.find(Shown(link)), std::string::npos) << "the refusal names the link: " << plan.error;
    EXPECT_EQ(ReadTextFile(outsideWindow), outsideBefore);
}

TEST_F(PageRenameOpenDocumentTests, DanglingJsonLinkBlocksTheRenameWithItsTrueReason)
{
    const std::filesystem::path danglingLink = assetRoot_ / "windows" / "dangling.json";
    if (!CreateLink("gone.json", danglingLink, false))
    {
        GTEST_SKIP() << "symbolic links cannot be created here";
    }

    const editor::RenamePagePlan plan = PlanExpectingRefusalWithoutAnyWrite(0, "Home");

    EXPECT_EQ(plan.error.find(
                  "Safe global rename requires valid window JSON files under the scanned assets root. Fix this file "
                  "first because it could not be checked for a mention of 'main.json' and may be a window listing "
                  "this page. Scan error: " + Shown(danglingLink) + " (Symbolic link to a missing target 'gone.json'"),
              0U)
        << plan.error;
}

TEST_F(PageRenameOpenDocumentTests, DanglingLinkThatIsNotJsonDoesNotBlockTheRename)
{
    if (!CreateLink("gone.txt", assetRoot_ / "notes.txt", false))
    {
        GTEST_SKIP() << "symbolic links cannot be created here";
    }

    const editor::RenamePagePlan plan = PlanRename(0, "Home");

    EXPECT_TRUE(plan.canExecute) << "the scan never reads such a name, so it hides nothing: " << plan.error;
}

// F03 (PR #161): a rename that would write through a link is refused by its review, which names the link
// and where it leads. Replacing the link with a regular file would leave the file it leads to unchanged.

namespace
{
/** @brief Tells whether @p path is still a symbolic link that leads to @p target. */
bool IsLinkTo(const std::filesystem::path& path, const std::filesystem::path& target)
{
    std::error_code error;
    return std::filesystem::is_symlink(std::filesystem::symlink_status(path, error)) &&
           std::filesystem::read_symlink(path, error) == target && !error;
}
} // namespace

TEST_F(PageRenameOpenDocumentTests, WindowToRewriteThroughALinkLeadingOutsideTheRootBlocksTheReview)
{
    // The window names the page as its default page: the rename must rewrite it, and it is a link.
    const std::filesystem::path outsideWindow = tempDir_.Path() / "outside" / "other.json";
    WriteTextFile(outsideWindow, R"json({"pages":["../pages/main.json"],"defaultPage":"Main"})json");
    const std::filesystem::path link = assetRoot_ / "windows" / "other.json";
    if (!CreateLink(outsideWindow, link, false))
    {
        GTEST_SKIP() << "symbolic links cannot be created here";
    }
    const std::string outsideBefore = ReadTextFile(outsideWindow);

    const editor::RenamePagePlan plan = PlanExpectingRefusalWithoutAnyWrite(0, "Home");

    EXPECT_NE(plan.error.find("'" + Shown(link) + "' is a symbolic link to '" + outsideWindow.string() + "'"),
              std::string::npos)
        << plan.error;
    EXPECT_TRUE(IsLinkTo(link, outsideWindow));
    EXPECT_EQ(ReadTextFile(outsideWindow), outsideBefore);
}

TEST_F(PageRenameOpenDocumentTests, PageFileThatIsALinkToAnotherFileOfTheTreeBlocksTheReview)
{
    // Two paths of the tree lead to one page: the open window lists the link, the scan also reads the target.
    const std::filesystem::path sharedPage = assetRoot_ / "shared" / "main.json";
    WriteTextFile(sharedPage, ReadTextFile(mainFile_));
    std::filesystem::remove(mainFile_);
    if (!CreateLink("../shared/main.json", mainFile_, false))
    {
        GTEST_SKIP() << "symbolic links cannot be created here";
    }
    // Another window lists the target: the refusal is about the link, and never advises to list it.
    WriteTextFile(assetRoot_ / "windows" / "second.json",
                  R"json({"pages":["../shared/main.json"],"defaultPage":"Main"})json");

    const editor::RenamePagePlan plan = PlanExpectingRefusalWithoutAnyWrite(0, "Home");

    EXPECT_EQ(plan.error.find("'" + Shown(mainFile_) + "' is a symbolic link to '" + Shown(sharedPage) + "'"), 0U)
        << plan.error;
    EXPECT_TRUE(IsLinkTo(mainFile_, "../shared/main.json"));
}

TEST_F(PageRenameOpenDocumentTests, WindowListingThePageThroughALinkBlocksTheReview)
{
    // The second window reaches the renamed page through a link: a rename by path would not rewrite it.
    const std::filesystem::path alias = assetRoot_ / "pages" / "main_alias.json";
    if (!CreateLink("main.json", alias, false))
    {
        GTEST_SKIP() << "symbolic links cannot be created here";
    }
    const std::filesystem::path secondWindow = assetRoot_ / "windows" / "second.json";
    WriteTextFile(secondWindow, R"json({"pages":["../pages/main_alias.json"],"defaultPage":"Main"})json");

    const editor::RenamePagePlan plan = PlanExpectingRefusalWithoutAnyWrite(0, "Home");

    EXPECT_NE(plan.error.find("'" + Shown(secondWindow) + "' lists this page as '" + Shown(alias) + "'"),
              std::string::npos)
        << plan.error;
    EXPECT_TRUE(IsLinkTo(alias, "main.json"));
}

TEST_F(PageRenameOpenDocumentTests, LinkedWindowThatNeedsNoRewriteIsReadAndKeptThroughARollback)
{
    // A link is read like the file it leads to; only a write through it is refused.
    const std::filesystem::path outsideWindow = tempDir_.Path() / "outside" / "viewer.json";
    WriteTextFile(outsideWindow,
                  R"json({"pages":["../pages/main.json","../pages/other.json"],"defaultPage":"Other"})json");
    const std::filesystem::path link = assetRoot_ / "windows" / "viewer.json";
    if (!CreateLink(outsideWindow, link, false))
    {
        GTEST_SKIP() << "symbolic links cannot be created here";
    }
    const std::string outsideBefore = ReadTextFile(outsideWindow);
    const std::map<std::string, std::string> before = SnapshotTree(assetRoot_);
    const editor::RenamePagePlan plan = PlanRename(0, "Home");
    ASSERT_TRUE(plan.canExecute) << plan.error;
    std::string error;

    EXPECT_FALSE(editor::internal::ExecutePageRename(plan, loaded_, files_, nullptr, &error, nullptr, FailPromotion));

    EXPECT_NE(error.find("promotion refused"), std::string::npos) << error;
    EXPECT_EQ(SnapshotTree(assetRoot_), before);
    EXPECT_EQ(loaded_.document.pages[0].name, "Main");
    EXPECT_TRUE(service_.Execute(plan, loaded_, files_, nullptr, &error)) << error;
    EXPECT_TRUE(IsLinkTo(link, outsideWindow));
    EXPECT_EQ(ReadTextFile(outsideWindow), outsideBefore);
    EXPECT_EQ(json::parse(ReadTextFile(windowFile_)).at("defaultPage").get<std::string>(), "Home");
}

TEST_F(PageRenameOpenDocumentTests, FolderTurnedIntoALinkAfterTheReviewIsRefusedByTheCommit)
{
    const editor::RenamePagePlan plan = PlanRename(0, "Home");
    ASSERT_TRUE(plan.canExecute) << plan.error;
    // Between the review and the confirmation, the windows folder moves out of the tree and a link replaces it.
    const std::filesystem::path movedWindows = tempDir_.Path() / "outside" / "windows";
    std::filesystem::create_directories(movedWindows.parent_path());
    std::filesystem::rename(windowFile_.parent_path(), movedWindows);
    if (!CreateLink(movedWindows, windowFile_.parent_path(), true))
    {
        GTEST_SKIP() << "symbolic links to folders cannot be created here";
    }
    const std::map<std::string, std::string> before = SnapshotTree(assetRoot_);
    const std::string movedWindowBefore = ReadTextFile(movedWindows / "current.json");
    std::string error;

    EXPECT_FALSE(service_.Execute(plan, loaded_, files_, nullptr, &error));

    EXPECT_NE(error.find("The folder '" + Shown(windowFile_.parent_path()) + "' on the path of '" + Shown(windowFile_) +
                         "' is a symbolic link to '" + movedWindows.string() + "'"),
              std::string::npos)
        << error;
    EXPECT_EQ(SnapshotTree(assetRoot_), before);
    EXPECT_EQ(ReadTextFile(movedWindows / "current.json"), movedWindowBefore);
    EXPECT_EQ(loaded_.document.pages[0].name, "Main");
}

// ED-06: the new name obeys the rule of Save.

namespace
{
/** @brief One new page name that a global rename must refuse, with the reason shown to the user. */
struct RefusedPageName
{
    std::string label;
    std::string newPageName;
    std::string expectedError;
};

void PrintTo(const RefusedPageName& refused, std::ostream* stream)
{
    *stream << "new page name '" << refused.newPageName << "'";
}

std::string NonPortablePageNameRefusal(const std::string& newPageName)
{
    return "Page name is not a portable asset identifier: " + newPageName +
           " (it cannot be '.' or '..', contain < > : \" / \\ | ? * or a control character, end with a space or a dot, "
           "or be a reserved device name such as con, nul, com1 or lpt1)";
}

class PageRenameRefusedNameTests : public PageRenameOpenDocumentTests,
                                   public ::testing::WithParamInterface<RefusedPageName>
{
};

std::string RefusedPageNameLabel(const ::testing::TestParamInfo<RefusedPageName>& info)
{
    return info.param.label;
}
} // namespace

TEST_P(PageRenameRefusedNameTests, NameThatSaveWouldRejectIsRefusedWithoutAnyWrite)
{
    const editor::RenamePagePlan plan = PlanExpectingRefusalWithoutAnyWrite(0, GetParam().newPageName);

    EXPECT_EQ(plan.error, GetParam().expectedError);
}

INSTANTIATE_TEST_SUITE_P(
    PortableIdentifier,
    PageRenameRefusedNameTests,
    ::testing::Values(
        RefusedPageName {"Slash", "a/b", NonPortablePageNameRefusal("a/b")},
        RefusedPageName {"ParentFolderWithBackslash", "..\\x", NonPortablePageNameRefusal("..\\x")},
        RefusedPageName {"ParentFolderWithSlash", "../x", NonPortablePageNameRefusal("../x")},
        RefusedPageName {"ReservedDeviceName", "con", NonPortablePageNameRefusal("con")},
        RefusedPageName {"TrailingDot", "x.", NonPortablePageNameRefusal("x.")},
        RefusedPageName {"OnlySpaces", "   ", "The new page name cannot be empty."},
        RefusedPageName {"TrailingSpace", "x ", NonPortablePageNameRefusal("x ")}),
    RefusedPageNameLabel);
