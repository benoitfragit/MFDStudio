/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */

/**
 * @file
 * @brief Unit tests covering the global reticle-template rename planning service.
 */

#include "EditorAssetPathService.h"
#include "EditorReticleRenameService.h"
#include "internal/EditorAssetTreeScanBudget.h"
#include "internal/EditorRenameExecution.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <ostream>
#include <stdexcept>
#include <string>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include <algorithm>
#include <nlohmann/json.hpp>

namespace
{
using json = nlohmann::json;
constexpr std::string_view kDefaultLayerId = "default";

class ScopedTempDir
{
public:
    ScopedTempDir()
    {
        const auto ticks = std::chrono::steady_clock::now().time_since_epoch().count();
        path_ = std::filesystem::temp_directory_path() /
                std::filesystem::path("mfd_reticle_rename_tests_" + std::to_string(ticks));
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

void WriteWindowJson(const std::filesystem::path& windowFile,
                     const std::filesystem::path& reticleFolder,
                     const std::vector<std::filesystem::path>& pageFiles,
                     const std::string& defaultPage)
{
    json window = json::object();
    window["title"] = "Current";
    window["reticleLibraryFolder"] =
        std::filesystem::relative(reticleFolder, windowFile.parent_path()).generic_string();
    window["pages"] = json::array();
    for (const std::filesystem::path& pageFile : pageFiles)
    {
        window["pages"].push_back(std::filesystem::relative(pageFile, windowFile.parent_path()).generic_string());
    }
    if (!defaultPage.empty())
    {
        window["defaultPage"] = defaultPage;
    }

    WriteTextFile(windowFile, window.dump(2) + '\n');
}

void WritePageJson(const std::filesystem::path& pageFile,
                   const std::string& pageName,
                   const std::vector<std::pair<std::string, std::string>>& staticReticles,
                   const std::optional<std::pair<std::string, std::string>>& strobe = std::nullopt)
{
    json page = json::object();
    page["name"] = pageName;
    page["title"] = pageName;
    page["layers"] = json::array({json {{"id", std::string(kDefaultLayerId)}}});
    page["staticReticles"] = json::array();

    for (const auto& [reticleId, templateId] : staticReticles)
    {
        json reticle = json::object();
        reticle["id"] = reticleId;
        reticle["template"] = templateId;
        reticle["layerId"] = std::string(kDefaultLayerId);
        page["staticReticles"].push_back(std::move(reticle));
    }

    if (strobe.has_value())
    {
        json strobeNode = json::object();
        strobeNode["name"] = "Default";
        strobeNode["id"] = strobe->first;
        strobeNode["template"] = strobe->second;
        strobeNode["capture"] = {{"shape", "circle"}, {"radius", 0.1f}};
        page["strobes"] = json::array({std::move(strobeNode)});
        page["activeStrobe"] = "Default";
    }

    WriteTextFile(pageFile, page.dump(2) + '\n');
}

void WriteTemplateJson(const std::filesystem::path& templateFile,
                       const std::string& templateId,
                       const std::string_view imageFile = {})
{
    json primitive = json::object();
    primitive["id"] = "body";
    if (imageFile.empty())
    {
        primitive["type"] = "text";
        primitive["text"] = "T";
        primitive["size"] = 0.04f;
    }
    else
    {
        primitive["type"] = "image";
        primitive["file"] = std::string(imageFile);
        primitive["size"] = json::array({0.2f, 0.2f});
    }

    json document = json::object();
    document["id"] = templateId;
    document["elements"] = json::array({primitive});
    WriteTextFile(templateFile, document.dump(2) + '\n');
}

mfd::PageDefinition MakePage(const std::string& name, const bool defaultPage = false)
{
    mfd::PageDefinition page;
    page.name = name;
    page.normalizedName = mfd::NormalizePageName(name);
    page.title = name;
    page.defaultPage = defaultPage;
    page.layers.push_back(mfd::PageLayerDefinition {std::string(kDefaultLayerId)});
    return page;
}

void AddStaticTemplateReference(mfd::PageDefinition& page,
                                const std::string& reticleId,
                                const std::string& templateId)
{
    mfd::ReticleGroup reticle;
    reticle.id = reticleId;
    reticle.sourceTemplateId = templateId;
    reticle.layerId = std::string(kDefaultLayerId);
    page.staticReticles.push_back(std::move(reticle));
}

void SetStrobeTemplateReference(mfd::PageDefinition& page,
                                const std::string& reticleId,
                                const std::string& templateId)
{
    mfd::PageStrobeDefinition strobe;
    strobe.name = "Default";
    strobe.normalizedName = mfd::NormalizePageName(strobe.name);
    strobe.reticle.id = reticleId;
    strobe.reticle.sourceTemplateId = templateId;
    strobe.capture.shape = mfd::StrobeCaptureShape::Circle;
    strobe.capture.radius = 0.1f;
    page.strobes.push_back(std::move(strobe));
    page.activeStrobeName = "Default";
    page.normalizedActiveStrobeName = mfd::NormalizePageName(page.activeStrobeName);
}

mfd::ReticleGroup MakeTemplate(const std::string& templateId)
{
    mfd::ReticleGroup reticle;
    reticle.id = templateId;
    reticle.sourceTemplateId = templateId;

    mfd::Primitive primitive;
    primitive.id = "body";
    primitive.type = mfd::PrimitiveType::Text;
    primitive.geometry = mfd::TextGeometry {"T", 0.04f};
    reticle.primitives.push_back(std::move(primitive));
    return reticle;
}

mfd::ReticleGroup MakeImageTemplate(const std::string& templateId, const std::filesystem::path& imageFile)
{
    mfd::ReticleGroup reticle;
    reticle.id = templateId;
    reticle.sourceTemplateId = templateId;

    mfd::Primitive primitive;
    primitive.id = "image";
    primitive.type = mfd::PrimitiveType::Image;
    primitive.geometry = mfd::ImageGeometry {imageFile, 0.2f, 0.2f};
    reticle.primitives.push_back(std::move(primitive));
    return reticle;
}

void AddPage(mfd::LoadedWindowConfiguration& loaded,
             editor::EditorFileLayout& files,
             const std::filesystem::path& pageFile,
             mfd::PageDefinition page)
{
    loaded.document.pages.push_back(std::move(page));
    files.pageFiles.push_back(pageFile);
}

void AddTemplate(mfd::LoadedWindowConfiguration& loaded,
                 editor::EditorFileLayout& files,
                 const std::filesystem::path& templateFile,
                 mfd::ReticleGroup reticle)
{
    files.templateFiles[reticle.id] = templateFile;
    loaded.document.reticleLibrary.emplace(reticle.id, std::move(reticle));
}

std::pair<mfd::LoadedWindowConfiguration, editor::EditorFileLayout> MakeLoadedWindow(
    const std::filesystem::path& windowFile,
    const std::filesystem::path& reticleFolder,
    const std::vector<std::pair<std::filesystem::path, mfd::PageDefinition>>& pages)
{
    mfd::LoadedWindowConfiguration loaded;
    editor::EditorFileLayout files;

    loaded.window.sourceFile = windowFile;
    loaded.window.reticleLibraryFolder = reticleFolder;
    for (const auto& [pageFile, page] : pages)
    {
        AddPage(loaded, files, pageFile, page);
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

TEST(ReticleRenameServiceTests, RejectsUnchangedAndBlankTemplateIdsWithoutWriting)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetsRoot = tempDir.Path() / "assets";
    const std::filesystem::path reticleFolder = assetsRoot / "reticles";
    const std::filesystem::path windowFile = assetsRoot / "windows" / "current.json";
    const std::filesystem::path templateFile = reticleFolder / "track_box.json";

    WriteWindowJson(windowFile, reticleFolder, {}, {});
    WriteTemplateJson(templateFile, "track_box");
    auto [loaded, files] = MakeLoadedWindow(windowFile, reticleFolder, {});
    AddTemplate(loaded, files, templateFile, MakeTemplate("track_box"));
    const std::string originalTemplate = ReadTextFile(templateFile);

    editor::ReticleRenameService service;
    for (const std::string& newId : {"track_box", " TRACK_BOX ", ""})
    {
        const editor::RenameReticlePlan plan = service.BuildPlan(
            loaded,
            files,
            editor::RenameReticleRequest {"track_box", newId, assetsRoot, true});
        EXPECT_FALSE(plan.canExecute) << newId;
        EXPECT_FALSE(plan.error.empty()) << newId;
        EXPECT_EQ(ReadTextFile(templateFile), originalTemplate);
    }
}

TEST(ReticleRenameServiceTests, RenamesUnreferencedTemplateAfterExplicitReview)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetsRoot = tempDir.Path() / "assets";
    const std::filesystem::path reticleFolder = assetsRoot / "reticles";
    const std::filesystem::path windowFile = assetsRoot / "windows" / "current.json";
    const std::filesystem::path templateFile = reticleFolder / "track_box.json";

    WriteWindowJson(windowFile, reticleFolder, {}, {});
    WriteTemplateJson(templateFile, "track_box");
    auto [loaded, files] = MakeLoadedWindow(windowFile, reticleFolder, {});
    AddTemplate(loaded, files, templateFile, MakeTemplate("track_box"));

    editor::ReticleRenameService service;
    const editor::RenameReticlePlan plan = service.BuildPlan(
        loaded,
        files,
        editor::RenameReticleRequest {"track_box", "threat_box", assetsRoot, true});
    ASSERT_TRUE(plan.canExecute) << plan.error;
    EXPECT_TRUE(plan.references.empty());
    EXPECT_EQ(json::parse(ReadTextFile(templateFile)).at("id"), "track_box");
    EXPECT_TRUE(std::filesystem::exists(templateFile));
    EXPECT_FALSE(std::filesystem::exists(plan.targetTemplateFile));

    std::string error;
    ASSERT_TRUE(service.Execute(plan, loaded, files, nullptr, &error)) << error;
    EXPECT_FALSE(std::filesystem::exists(templateFile));
    EXPECT_EQ(json::parse(ReadTextFile(plan.targetTemplateFile)).at("id"), "threat_box");
    EXPECT_EQ(files.templateFiles.at("threat_box"), plan.targetTemplateFile);
    EXPECT_EQ(loaded.document.reticleLibrary.count("threat_box"), 1U);
    EXPECT_EQ(loaded.document.reticleLibrary.count("track_box"), 0U);
}

TEST(ReticleRenameServiceTests, RenamesReticleUsedByOnePage)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetsRoot = tempDir.Path() / "assets";
    const std::filesystem::path reticleFolder = assetsRoot / "reticles";
    const std::filesystem::path windowFile = assetsRoot / "windows" / "current.json";
    const std::filesystem::path radarFile = assetsRoot / "pages" / "radar.json";
    const std::filesystem::path templateFile = reticleFolder / "track_box.json";

    WritePageJson(radarFile, "Radar", {{"track", "track_box"}});
    WriteTemplateJson(templateFile, "track_box");
    WriteWindowJson(windowFile, reticleFolder, {radarFile}, "Radar");

    mfd::PageDefinition radarPage = MakePage("Radar", true);
    AddStaticTemplateReference(radarPage, "track", "track_box");

    auto [loaded, files] = MakeLoadedWindow(windowFile, reticleFolder, {{radarFile, radarPage}});
    AddTemplate(loaded, files, templateFile, MakeTemplate("track_box"));

    editor::ReticleRenameService service;
    const editor::RenameReticlePlan plan = service.BuildPlan(
        loaded,
        files,
        editor::RenameReticleRequest {"track_box", "threat_box", assetsRoot, false});

    ASSERT_TRUE(plan.canExecute) << plan.error;
    ASSERT_EQ(plan.references.size(), 1U);
    EXPECT_EQ(plan.filesToModify.size(), 2U);
    EXPECT_TRUE(plan.filesToDelete.empty());

    editor::RenameReticleResult result;
    std::string error;
    ASSERT_TRUE(service.Execute(plan, loaded, files, &result, &error)) << error;

    EXPECT_TRUE(loaded.document.reticleLibrary.find("track_box") == loaded.document.reticleLibrary.end());
    EXPECT_TRUE(loaded.document.reticleLibrary.find("threat_box") != loaded.document.reticleLibrary.end());
    ASSERT_EQ(loaded.document.pages.front().staticReticles.size(), 1U);
    EXPECT_EQ(loaded.document.pages.front().staticReticles.front().sourceTemplateId, "threat_box");

    const json pageDocument = json::parse(ReadTextFile(radarFile));
    ASSERT_TRUE(pageDocument.at("staticReticles").is_array());
    EXPECT_EQ(pageDocument.at("staticReticles").front().at("template").get<std::string>(), "threat_box");

    const json templateDocument = json::parse(ReadTextFile(templateFile));
    EXPECT_EQ(templateDocument.at("id").get<std::string>(), "threat_box");
    EXPECT_EQ(result.updatedPageCount, 1U);
}

TEST(ReticleRenameServiceTests, UnrelatedInvalidJsonDoesNotBlockTheRename)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetsRoot = tempDir.Path() / "assets";
    const std::filesystem::path reticleFolder = assetsRoot / "reticles";
    const std::filesystem::path windowFile = assetsRoot / "windows" / "current.json";
    const std::filesystem::path radarFile = assetsRoot / "pages" / "radar.json";
    const std::filesystem::path otherPageFile = assetsRoot / "pages" / "engine.json";
    const std::filesystem::path brokenPageFile = assetsRoot / "pages" / "broken.json";
    const std::filesystem::path brokenTemplateFile = reticleFolder / "broken_template.json";
    const std::filesystem::path templateFile = reticleFolder / "track_box.json";

    WritePageJson(radarFile, "Radar", {{"track", "track_box"}});
    WritePageJson(otherPageFile, "Engine", {{"track", "track_box"}});
    WriteTemplateJson(templateFile, "track_box");
    WriteWindowJson(windowFile, reticleFolder, {radarFile}, "Radar");
    const std::string brokenPage = R"json({ "name": "Broken", "staticReticles": [ { "template": "gauge" )json";
    const std::string brokenTemplate = "{ \"id\": \"gauge\", ";
    WriteTextFile(brokenPageFile, brokenPage);
    WriteTextFile(brokenTemplateFile, brokenTemplate);

    mfd::PageDefinition radarPage = MakePage("Radar", true);
    AddStaticTemplateReference(radarPage, "track", "track_box");

    auto [loaded, files] = MakeLoadedWindow(windowFile, reticleFolder, {{radarFile, radarPage}});
    AddTemplate(loaded, files, templateFile, MakeTemplate("track_box"));

    editor::ReticleRenameService service;
    const editor::RenameReticlePlan plan = service.BuildPlan(
        loaded,
        files,
        editor::RenameReticleRequest {"track_box", "threat_box", assetsRoot, false});

    ASSERT_TRUE(plan.canExecute) << plan.error;
    EXPECT_TRUE(HasWarningAbout(plan.warnings, "broken.json"));
    EXPECT_TRUE(HasWarningAbout(plan.warnings, "broken_template.json"));

    std::string error;
    ASSERT_TRUE(service.Execute(plan, loaded, files, nullptr, &error)) << error;

    EXPECT_EQ(json::parse(ReadTextFile(templateFile)).at("id").get<std::string>(), "threat_box");
    EXPECT_EQ(json::parse(ReadTextFile(radarFile)).at("staticReticles").front().at("template").get<std::string>(),
              "threat_box");
    EXPECT_EQ(json::parse(ReadTextFile(otherPageFile)).at("staticReticles").front().at("template").get<std::string>(),
              "threat_box");
    EXPECT_EQ(ReadTextFile(brokenPageFile), brokenPage);
    EXPECT_EQ(ReadTextFile(brokenTemplateFile), brokenTemplate);
}

TEST(ReticleRenameServiceTests, InvalidJsonMentioningTheReticleStillBlocksWithItsFileName)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetsRoot = tempDir.Path() / "assets";
    const std::filesystem::path reticleFolder = assetsRoot / "reticles";
    const std::filesystem::path windowFile = assetsRoot / "windows" / "current.json";
    const std::filesystem::path radarFile = assetsRoot / "pages" / "radar.json";
    const std::filesystem::path brokenPageFile = assetsRoot / "pages" / "broken.json";
    const std::filesystem::path templateFile = reticleFolder / "track_box.json";

    WritePageJson(radarFile, "Radar", {{"track", "track_box"}});
    WriteTemplateJson(templateFile, "track_box");
    WriteWindowJson(windowFile, reticleFolder, {radarFile}, "Radar");
    WriteTextFile(brokenPageFile, R"json({ "name": "Broken", "staticReticles": [ { "template": "track_box" )json");

    mfd::PageDefinition radarPage = MakePage("Radar", true);
    AddStaticTemplateReference(radarPage, "track", "track_box");

    auto [loaded, files] = MakeLoadedWindow(windowFile, reticleFolder, {{radarFile, radarPage}});
    AddTemplate(loaded, files, templateFile, MakeTemplate("track_box"));

    editor::ReticleRenameService service;
    const editor::RenameReticlePlan plan = service.BuildPlan(
        loaded,
        files,
        editor::RenameReticleRequest {"track_box", "threat_box", assetsRoot, false});

    EXPECT_FALSE(plan.canExecute);
    EXPECT_NE(plan.error.find("broken.json"), std::string::npos);
    EXPECT_NE(plan.error.find("track_box"), std::string::npos);
}

TEST(ReticleRenameServiceTests, RenamesReticleUsedBySeveralPagesIncludingStrobe)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetsRoot = tempDir.Path() / "assets";
    const std::filesystem::path reticleFolder = assetsRoot / "reticles";
    const std::filesystem::path windowFile = assetsRoot / "windows" / "current.json";
    const std::filesystem::path radarFile = assetsRoot / "pages" / "radar.json";
    const std::filesystem::path supportFile = assetsRoot / "pages" / "support.json";
    const std::filesystem::path tacticalFile = assetsRoot / "pages" / "tactical.json";
    const std::filesystem::path templateFile = reticleFolder / "track_box.json";

    WritePageJson(radarFile, "Radar", {{"track", "track_box"}});
    WritePageJson(supportFile, "Support", {}, std::make_optional(std::make_pair(std::string("cursor"), std::string("track_box"))));
    WritePageJson(tacticalFile, "Tactical", {{"secondary", "track_box"}});
    WriteTemplateJson(templateFile, "track_box");
    WriteWindowJson(windowFile, reticleFolder, {radarFile, supportFile}, "Radar");

    mfd::PageDefinition radarPage = MakePage("Radar", true);
    AddStaticTemplateReference(radarPage, "track", "track_box");

    mfd::PageDefinition supportPage = MakePage("Support");
    SetStrobeTemplateReference(supportPage, "cursor", "track_box");

    auto [loaded, files] = MakeLoadedWindow(windowFile, reticleFolder, {{radarFile, radarPage}, {supportFile, supportPage}});
    AddTemplate(loaded, files, templateFile, MakeTemplate("track_box"));

    editor::ReticleRenameService service;
    const editor::RenameReticlePlan plan = service.BuildPlan(
        loaded,
        files,
        editor::RenameReticleRequest {"track_box", "threat_box", assetsRoot, false});

    ASSERT_TRUE(plan.canExecute) << plan.error;
    ASSERT_EQ(plan.references.size(), 3U);
    ASSERT_EQ(plan.filesToModify.size(), 4U);

    std::string error;
    ASSERT_TRUE(service.Execute(plan, loaded, files, nullptr, &error)) << error;

    EXPECT_EQ(loaded.document.pages[0].staticReticles.front().sourceTemplateId, "threat_box");
    ASSERT_EQ(loaded.document.pages[1].strobes.size(), 1U);
    EXPECT_EQ(loaded.document.pages[1].strobes.front().reticle.sourceTemplateId, "threat_box");
    EXPECT_EQ(json::parse(ReadTextFile(tacticalFile)).at("staticReticles").front().at("template").get<std::string>(), "threat_box");
}

TEST(ReticleRenameServiceTests, RenamesDynamicBindingsWithoutEditorState)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetsRoot = tempDir.Path() / "assets";
    const std::filesystem::path reticleFolder = assetsRoot / "reticles";
    const std::filesystem::path windowFile = assetsRoot / "windows" / "current.json";
    const std::filesystem::path radarFile = assetsRoot / "pages" / "radar.json";
    const std::filesystem::path templateFile = reticleFolder / "track_box.json";

    const json pageDocument = {
        {"name", "Radar"},
        {"title", "Radar"},
        {"layers", json::array({json {{"id", "default"}}})},
        {"dynamicReticleBindings",
         json::array({json {{"templateId", "track_box"}, {"layerId", "default"}, {"orderInLayer", 0}}})},
        {"staticReticles", json::array()}};
    WriteTextFile(radarFile, pageDocument.dump(2) + '\n');
    WriteTemplateJson(templateFile, "track_box");
    WriteWindowJson(windowFile, reticleFolder, {radarFile}, "Radar");

    mfd::PageDefinition radarPage = MakePage("Radar", true);
    radarPage.dynamicReticleBindings.push_back(mfd::DynamicReticleLayerBinding {"track_box", "default", 0});

    auto [loaded, files] = MakeLoadedWindow(windowFile, reticleFolder, {{radarFile, radarPage}});
    AddTemplate(loaded, files, templateFile, MakeTemplate("track_box"));

    editor::ReticleRenameService service;
    const editor::RenameReticlePlan plan = service.BuildPlan(
        loaded,
        files,
        editor::RenameReticleRequest {"track_box", "threat_box", assetsRoot, false});

    ASSERT_TRUE(plan.canExecute) << plan.error;
    ASSERT_EQ(plan.references.size(), 1U);

    std::string error;
    ASSERT_TRUE(service.Execute(plan, loaded, files, nullptr, &error)) << error;

    ASSERT_EQ(loaded.document.pages.front().dynamicReticleBindings.size(), 1U);
    EXPECT_EQ(loaded.document.pages.front().dynamicReticleBindings.front().templateId, "threat_box");

    const json persistedPage = json::parse(ReadTextFile(radarFile));
    ASSERT_TRUE(persistedPage.at("dynamicReticleBindings").is_array());
    EXPECT_EQ(persistedPage.at("dynamicReticleBindings").front().at("templateId").get<std::string>(), "threat_box");
}

TEST(ReticleRenameServiceTests, RenamesDynamicBindingsWhenEditorStateIsPresent)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetsRoot = tempDir.Path() / "assets";
    const std::filesystem::path reticleFolder = assetsRoot / "reticles";
    const std::filesystem::path windowFile = assetsRoot / "windows" / "current.json";
    const std::filesystem::path radarFile = assetsRoot / "pages" / "radar.json";
    const std::filesystem::path templateFile = reticleFolder / "track_box.json";

    const json pageDocument = {
        {"name", "Radar"},
        {"title", "Radar"},
        {"layers", json::array({json {{"id", "default"}}})},
        {"dynamicReticleBindings",
         json::array({json {{"templateId", "track_box"}, {"layerId", "default"}, {"orderInLayer", 0}}})},
        {"staticReticles", json::array({json {{"id", "track"}, {"template", "track_box"}}})},
        {"strobes",
         json::array({json {{"name", "Default"},
                            {"id", "cursor"},
                            {"template", "track_box"},
                            {"capture", json {{"shape", "circle"}, {"radius", 0.1f}}}}})},
        {"activeStrobe", "Default"},
        {"_editor", json {{"layers", json::array({json {{"id", "default"}, {"visible", false}}})}}}};
    WriteTextFile(radarFile, pageDocument.dump(2) + '\n');
    WriteTemplateJson(templateFile, "track_box");
    WriteWindowJson(windowFile, reticleFolder, {radarFile}, "Radar");

    mfd::PageDefinition radarPage = MakePage("Radar", true);
    radarPage.editor.layers.push_back(mfd::EditorLayerDefinition {"default", false});
    radarPage.dynamicReticleBindings.push_back(mfd::DynamicReticleLayerBinding {"track_box", "default", 0});
    AddStaticTemplateReference(radarPage, "track", "track_box");
    SetStrobeTemplateReference(radarPage, "cursor", "track_box");

    auto [loaded, files] = MakeLoadedWindow(windowFile, reticleFolder, {{radarFile, radarPage}});
    AddTemplate(loaded, files, templateFile, MakeTemplate("track_box"));

    editor::ReticleRenameService service;
    const editor::RenameReticlePlan plan = service.BuildPlan(
        loaded,
        files,
        editor::RenameReticleRequest {"track_box", "threat_box", assetsRoot, false});

    ASSERT_TRUE(plan.canExecute) << plan.error;
    ASSERT_EQ(plan.references.size(), 3U);

    std::string error;
    ASSERT_TRUE(service.Execute(plan, loaded, files, nullptr, &error)) << error;

    ASSERT_EQ(loaded.document.pages.front().dynamicReticleBindings.size(), 1U);
    EXPECT_EQ(loaded.document.pages.front().staticReticles.front().sourceTemplateId, "threat_box");
    ASSERT_EQ(loaded.document.pages.front().strobes.size(), 1U);
    EXPECT_EQ(loaded.document.pages.front().strobes.front().reticle.sourceTemplateId, "threat_box");
    EXPECT_EQ(loaded.document.pages.front().dynamicReticleBindings.front().templateId, "threat_box");

    const json persistedPage = json::parse(ReadTextFile(radarFile));
    EXPECT_EQ(persistedPage.at("staticReticles").front().at("template").get<std::string>(), "threat_box");
    EXPECT_EQ(persistedPage.at("strobes").at(0).at("template").get<std::string>(), "threat_box");
    EXPECT_EQ(persistedPage.at("dynamicReticleBindings").front().at("templateId").get<std::string>(), "threat_box");
    EXPECT_FALSE(persistedPage.at("_editor").at("layers").empty());
}

TEST(ReticleRenameServiceTests, RefusesCollisionInsideOnePage)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetsRoot = tempDir.Path() / "assets";
    const std::filesystem::path reticleFolder = assetsRoot / "reticles";
    const std::filesystem::path windowFile = assetsRoot / "windows" / "current.json";
    const std::filesystem::path radarFile = assetsRoot / "pages" / "radar.json";
    const std::filesystem::path templateFile = reticleFolder / "track_box.json";

    WritePageJson(radarFile, "Radar", {{"track", "track_box"}, {"existing", "threat_box"}});
    WriteTemplateJson(templateFile, "track_box");
    WriteWindowJson(windowFile, reticleFolder, {radarFile}, "Radar");

    mfd::PageDefinition radarPage = MakePage("Radar", true);
    AddStaticTemplateReference(radarPage, "track", "track_box");
    AddStaticTemplateReference(radarPage, "existing", "threat_box");

    auto [loaded, files] = MakeLoadedWindow(windowFile, reticleFolder, {{radarFile, radarPage}});
    AddTemplate(loaded, files, templateFile, MakeTemplate("track_box"));

    editor::ReticleRenameService service;
    const editor::RenameReticlePlan plan = service.BuildPlan(
        loaded,
        files,
        editor::RenameReticleRequest {"track_box", "threat_box", assetsRoot, false});

    EXPECT_FALSE(plan.canExecute);
    ASSERT_FALSE(plan.collisions.empty());
    EXPECT_NE(plan.error.find("already references target template id"), std::string::npos);
}

TEST(ReticleRenameServiceTests, ReportsClearErrorWhenReticleIsMissing)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetsRoot = tempDir.Path() / "assets";
    const std::filesystem::path reticleFolder = assetsRoot / "reticles";
    const std::filesystem::path windowFile = assetsRoot / "windows" / "current.json";
    const std::filesystem::path radarFile = assetsRoot / "pages" / "radar.json";

    WritePageJson(radarFile, "Radar", {{"track", "track_box"}});
    WriteWindowJson(windowFile, reticleFolder, {radarFile}, "Radar");

    mfd::PageDefinition radarPage = MakePage("Radar", true);
    AddStaticTemplateReference(radarPage, "track", "track_box");

    auto [loaded, files] = MakeLoadedWindow(windowFile, reticleFolder, {{radarFile, radarPage}});

    editor::ReticleRenameService service;
    const editor::RenameReticlePlan plan = service.BuildPlan(
        loaded,
        files,
        editor::RenameReticleRequest {"unknown_template", "threat_box", assetsRoot, false});

    EXPECT_FALSE(plan.canExecute);
    EXPECT_NE(plan.error.find("does not exist in the current editor document"), std::string::npos);
}

TEST(ReticleRenameServiceTests, LogicalRenameOnlyKeepsTemplateFilePath)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetsRoot = tempDir.Path() / "assets";
    const std::filesystem::path reticleFolder = assetsRoot / "reticles";
    const std::filesystem::path windowFile = assetsRoot / "windows" / "current.json";
    const std::filesystem::path radarFile = assetsRoot / "pages" / "radar.json";
    const std::filesystem::path templateFile = reticleFolder / "track_box.json";

    WritePageJson(radarFile, "Radar", {{"track", "track_box"}});
    WriteTemplateJson(templateFile, "track_box");
    WriteWindowJson(windowFile, reticleFolder, {radarFile}, "Radar");

    mfd::PageDefinition radarPage = MakePage("Radar", true);
    AddStaticTemplateReference(radarPage, "track", "track_box");

    auto [loaded, files] = MakeLoadedWindow(windowFile, reticleFolder, {{radarFile, radarPage}});
    AddTemplate(loaded, files, templateFile, MakeTemplate("track_box"));

    editor::ReticleRenameService service;
    const editor::RenameReticlePlan plan = service.BuildPlan(
        loaded,
        files,
        editor::RenameReticleRequest {"track_box", "threat_box", assetsRoot, false});

    ASSERT_TRUE(plan.canExecute) << plan.error;
    EXPECT_EQ(plan.currentTemplateFile, plan.targetTemplateFile);

    std::string error;
    ASSERT_TRUE(service.Execute(plan, loaded, files, nullptr, &error)) << error;
    EXPECT_TRUE(std::filesystem::exists(templateFile));
    EXPECT_FALSE(std::filesystem::exists(reticleFolder / "threat_box.json"));
}

TEST(ReticleRenameServiceTests, LogicalRenamePlusFileMoveDeletesOldTemplateJson)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetsRoot = tempDir.Path() / "assets";
    const std::filesystem::path reticleFolder = assetsRoot / "reticles";
    const std::filesystem::path windowFile = assetsRoot / "windows" / "current.json";
    const std::filesystem::path radarFile = assetsRoot / "pages" / "radar.json";
    const std::filesystem::path templateFile = reticleFolder / "track_box.json";
    const std::filesystem::path renamedTemplateFile = reticleFolder / "threat_box.json";

    WritePageJson(radarFile, "Radar", {{"track", "track_box"}});
    WriteTemplateJson(templateFile, "track_box");
    WriteWindowJson(windowFile, reticleFolder, {radarFile}, "Radar");

    mfd::PageDefinition radarPage = MakePage("Radar", true);
    AddStaticTemplateReference(radarPage, "track", "track_box");

    auto [loaded, files] = MakeLoadedWindow(windowFile, reticleFolder, {{radarFile, radarPage}});
    AddTemplate(loaded, files, templateFile, MakeTemplate("track_box"));

    editor::ReticleRenameService service;
    const editor::RenameReticlePlan plan = service.BuildPlan(
        loaded,
        files,
        editor::RenameReticleRequest {"track_box", "threat_box", assetsRoot, true});

    ASSERT_TRUE(plan.canExecute) << plan.error;
    EXPECT_EQ(plan.targetTemplateFile, std::filesystem::absolute(renamedTemplateFile).lexically_normal());
    ASSERT_EQ(plan.filesToDelete.size(), 1U);

    editor::RenameReticleResult result;
    std::string error;
    ASSERT_TRUE(service.Execute(plan, loaded, files, &result, &error)) << error;

    EXPECT_FALSE(std::filesystem::exists(templateFile));
    EXPECT_TRUE(std::filesystem::exists(renamedTemplateFile));
    EXPECT_TRUE(result.renamedTemplateFile);
    EXPECT_EQ(json::parse(ReadTextFile(renamedTemplateFile)).at("id").get<std::string>(), "threat_box");
}

TEST(ReticleRenameServiceTests, RenamesTemplateFileAndRewritesRelativeImagePaths)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetsRoot = tempDir.Path() / "assets";
    const std::filesystem::path reticleFolder = assetsRoot / "reticles";
    const std::filesystem::path nestedTemplateFolder = reticleFolder / "custom";
    const std::filesystem::path imageFile = assetsRoot / "images" / "cursor.png";
    const std::filesystem::path windowFile = assetsRoot / "windows" / "current.json";
    const std::filesystem::path radarFile = assetsRoot / "pages" / "radar.json";
    const std::filesystem::path templateFile = nestedTemplateFolder / "track_box.json";
    const std::filesystem::path renamedTemplateFile = reticleFolder / "threat_box.json";

    WriteTextFile(imageFile, "not-a-real-image");
    WritePageJson(radarFile, "Radar", {{"track", "track_box"}});
    WriteTemplateJson(templateFile, "track_box", "../../images/cursor.png");
    WriteWindowJson(windowFile, reticleFolder, {radarFile}, "Radar");

    mfd::PageDefinition radarPage = MakePage("Radar", true);
    AddStaticTemplateReference(radarPage, "track", "track_box");

    auto [loaded, files] = MakeLoadedWindow(windowFile, reticleFolder, {{radarFile, radarPage}});
    AddTemplate(loaded, files, templateFile, MakeImageTemplate("track_box", imageFile));

    editor::ReticleRenameService service;
    const editor::RenameReticlePlan plan = service.BuildPlan(
        loaded,
        files,
        editor::RenameReticleRequest {"track_box", "threat_box", assetsRoot, true});

    ASSERT_TRUE(plan.canExecute) << plan.error;

    std::string error;
    ASSERT_TRUE(service.Execute(plan, loaded, files, nullptr, &error)) << error;

    const json renamedTemplate = json::parse(ReadTextFile(renamedTemplateFile));
    ASSERT_TRUE(renamedTemplate.at("elements").is_array());
    EXPECT_EQ(renamedTemplate.at("elements").front().at("file").get<std::string>(), "../images/cursor.png");
}

TEST(ReticleRenameServiceTests, BuildPlanDoesNotModifyFiles)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetsRoot = tempDir.Path() / "assets";
    const std::filesystem::path reticleFolder = assetsRoot / "reticles";
    const std::filesystem::path windowFile = assetsRoot / "windows" / "current.json";
    const std::filesystem::path radarFile = assetsRoot / "pages" / "radar.json";
    const std::filesystem::path templateFile = reticleFolder / "track_box.json";

    WritePageJson(radarFile, "Radar", {{"track", "track_box"}});
    WriteTemplateJson(templateFile, "track_box");
    WriteWindowJson(windowFile, reticleFolder, {radarFile}, "Radar");

    mfd::PageDefinition radarPage = MakePage("Radar", true);
    AddStaticTemplateReference(radarPage, "track", "track_box");

    auto [loaded, files] = MakeLoadedWindow(windowFile, reticleFolder, {{radarFile, radarPage}});
    AddTemplate(loaded, files, templateFile, MakeTemplate("track_box"));

    const std::string pageBefore = ReadTextFile(radarFile);
    const std::string templateBefore = ReadTextFile(templateFile);

    editor::ReticleRenameService service;
    const editor::RenameReticlePlan plan = service.BuildPlan(
        loaded,
        files,
        editor::RenameReticleRequest {"track_box", "threat_box", assetsRoot, false});

    ASSERT_TRUE(plan.canExecute) << plan.error;
    EXPECT_EQ(ReadTextFile(radarFile), pageBefore);
    EXPECT_EQ(ReadTextFile(templateFile), templateBefore);
}

TEST(ReticleRenameServiceTests, ExecuteModifiesOnlyExpectedFiles)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetsRoot = tempDir.Path() / "assets";
    const std::filesystem::path reticleFolder = assetsRoot / "reticles";
    const std::filesystem::path windowFile = assetsRoot / "windows" / "current.json";
    const std::filesystem::path radarFile = assetsRoot / "pages" / "radar.json";
    const std::filesystem::path supportFile = assetsRoot / "pages" / "support.json";
    const std::filesystem::path unrelatedFile = assetsRoot / "pages" / "unrelated.json";
    const std::filesystem::path templateFile = reticleFolder / "track_box.json";

    WritePageJson(radarFile, "Radar", {{"track", "track_box"}});
    WritePageJson(supportFile, "Support", {{"backup", "track_box"}});
    WritePageJson(unrelatedFile, "Unrelated", {{"other", "other_template"}});
    WriteTemplateJson(templateFile, "track_box");
    WriteWindowJson(windowFile, reticleFolder, {radarFile}, "Radar");

    mfd::PageDefinition radarPage = MakePage("Radar", true);
    AddStaticTemplateReference(radarPage, "track", "track_box");

    auto [loaded, files] = MakeLoadedWindow(windowFile, reticleFolder, {{radarFile, radarPage}});
    AddTemplate(loaded, files, templateFile, MakeTemplate("track_box"));

    std::unordered_map<std::string, std::string> before;
    for (const std::filesystem::path& file : {radarFile, supportFile, unrelatedFile, templateFile})
    {
        before.emplace(std::filesystem::absolute(file).lexically_normal().generic_string(), ReadTextFile(file));
    }

    editor::ReticleRenameService service;
    const editor::RenameReticlePlan plan = service.BuildPlan(
        loaded,
        files,
        editor::RenameReticleRequest {"track_box", "threat_box", assetsRoot, false});

    ASSERT_TRUE(plan.canExecute) << plan.error;
    ASSERT_EQ(plan.filesToModify.size(), 3U);

    std::string error;
    ASSERT_TRUE(service.Execute(plan, loaded, files, nullptr, &error)) << error;

    const std::vector<std::filesystem::path> changed =
        ChangedFiles(before, {radarFile, supportFile, unrelatedFile, templateFile});
    std::vector<std::filesystem::path> expected = plan.filesToModify;
    std::sort(expected.begin(), expected.end());
    EXPECT_EQ(changed, expected);
}

TEST(ReticleRenameServiceTests, IncludesExecPagesWhenScanningAssetRoot)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetsRoot = tempDir.Path() / "assets";
    const std::filesystem::path reticleFolder = assetsRoot / "reticles";
    const std::filesystem::path execPageFile = assetsRoot / "_Exec" / "pages" / "staged.json";
    const std::filesystem::path windowFile = assetsRoot / "windows" / "current.json";
    const std::filesystem::path radarFile = assetsRoot / "pages" / "radar.json";
    const std::filesystem::path templateFile = reticleFolder / "track_box.json";

    WritePageJson(radarFile, "Radar", {{"track", "track_box"}});
    WritePageJson(execPageFile, "Staged", {{"staged_track", "track_box"}});
    WriteTemplateJson(templateFile, "track_box");
    WriteWindowJson(windowFile, reticleFolder, {radarFile}, "Radar");

    mfd::PageDefinition radarPage = MakePage("Radar", true);
    AddStaticTemplateReference(radarPage, "track", "track_box");

    auto [loaded, files] = MakeLoadedWindow(windowFile, reticleFolder, {{radarFile, radarPage}});
    AddTemplate(loaded, files, templateFile, MakeTemplate("track_box"));

    editor::ReticleRenameService service;
    const editor::RenameReticlePlan plan = service.BuildPlan(
        loaded,
        files,
        editor::RenameReticleRequest {"track_box", "threat_box", assetsRoot, false});

    ASSERT_TRUE(plan.canExecute) << plan.error;
    ASSERT_EQ(plan.references.size(), 2U);
    ASSERT_EQ(plan.filesToModify.size(), 3U);

    std::string error;
    ASSERT_TRUE(service.Execute(plan, loaded, files, nullptr, &error)) << error;
    EXPECT_EQ(json::parse(ReadTextFile(execPageFile)).at("staticReticles").front().at("template").get<std::string>(), "threat_box");
}

TEST(ReticleRenameServiceTests, AllowsRenameInsideExecAssetTree)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetsRoot = tempDir.Path() / "_Exec" / "v142" / "Win32" / "Debug" / "assets";
    const std::filesystem::path reticleFolder = assetsRoot / "reticles";
    const std::filesystem::path windowFile = assetsRoot / "windows" / "current.json";
    const std::filesystem::path radarFile = assetsRoot / "pages" / "radar.json";
    const std::filesystem::path templateFile = reticleFolder / "track_box.json";

    WritePageJson(radarFile, "Radar", {{"track", "track_box"}});
    WriteTemplateJson(templateFile, "track_box");
    WriteWindowJson(windowFile, reticleFolder, {radarFile}, "Radar");

    mfd::PageDefinition radarPage = MakePage("Radar", true);
    AddStaticTemplateReference(radarPage, "track", "track_box");

    auto [loaded, files] = MakeLoadedWindow(windowFile, reticleFolder, {{radarFile, radarPage}});
    AddTemplate(loaded, files, templateFile, MakeTemplate("track_box"));

    editor::ReticleRenameService service;
    const editor::RenameReticlePlan plan = service.BuildPlan(
        loaded,
        files,
        editor::RenameReticleRequest {"track_box", "threat_box", assetsRoot, false});

    ASSERT_TRUE(plan.canExecute) << plan.error;
    ASSERT_EQ(plan.references.size(), 1U);

    std::string error;
    ASSERT_TRUE(service.Execute(plan, loaded, files, nullptr, &error)) << error;
    EXPECT_EQ(json::parse(ReadTextFile(radarFile)).at("staticReticles").front().at("template").get<std::string>(), "threat_box");
    EXPECT_EQ(json::parse(ReadTextFile(templateFile)).at("id").get<std::string>(), "threat_box");
}

#if defined(_WIN32)
TEST(ReticleRenameServiceTests, FailedPagePromotionRestoresTemplateAndKeepsReferencesAndLayout)
{
    ScopedTempDir tempDir;
    const auto root = tempDir.Path();
    const auto reticles = root / "reticles";
    const auto window = root / "windows" / "current.json";
    const auto page = root / "pages" / "radar.json";
    const auto original = reticles / "track_box.json";
    WritePageJson(page, "Radar", {{"track", "track_box"}});
    WriteTemplateJson(original, "track_box");
    WriteWindowJson(window, reticles, {page}, "Radar");
    auto radar = MakePage("Radar", true);
    AddStaticTemplateReference(radar, "track", "track_box");
    auto [loaded, files] = MakeLoadedWindow(window, reticles, {{page, radar}});
    AddTemplate(loaded, files, original, MakeTemplate("track_box"));
    editor::ReticleRenameService service;
    const auto plan = service.BuildPlan(loaded, files, {"track_box", "threat_box", root, true});
    ASSERT_TRUE(plan.canExecute) << plan.error;
    const auto pageBefore = ReadTextFile(page);
    const auto templateBefore = ReadTextFile(original);
    std::filesystem::permissions(page, std::filesystem::perms::owner_read,
                                 std::filesystem::perm_options::replace);
    std::string error;
    const bool success = service.Execute(plan, loaded, files, nullptr, &error);
    std::filesystem::permissions(page, std::filesystem::perms::owner_write,
                                 std::filesystem::perm_options::add);
    EXPECT_FALSE(success);
    EXPECT_FALSE(error.empty());
    EXPECT_EQ(ReadTextFile(page), pageBefore);
    EXPECT_EQ(ReadTextFile(original), templateBefore);
    EXPECT_FALSE(std::filesystem::exists(plan.targetTemplateFile));
    EXPECT_EQ(loaded.document.pages.front().staticReticles.front().sourceTemplateId, "track_box");
    EXPECT_EQ(files.templateFiles.at("track_box"), original);
    EXPECT_EQ(loaded.document.reticleLibrary.count("track_box"), 1U);
    // A destination created after planning must also be rejected without changing references.
    WriteTextFile(plan.targetTemplateFile, "existing destination");
    EXPECT_FALSE(service.Execute(plan, loaded, files, nullptr, &error));
    EXPECT_EQ(ReadTextFile(plan.targetTemplateFile), "existing destination");
    EXPECT_EQ(ReadTextFile(page), pageBefore);
}
#endif

TEST(ReticleRenameServiceTests, ContentOnlyIssueInUnrelatedTemplateWarnsInsteadOfBlocking)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetsRoot = tempDir.Path() / "assets";
    const std::filesystem::path reticleFolder = assetsRoot / "reticles";
    const std::filesystem::path windowFile = assetsRoot / "windows" / "current.json";
    const std::filesystem::path radarFile = assetsRoot / "pages" / "radar.json";
    const std::filesystem::path templateFile = reticleFolder / "track_box.json";
    const std::filesystem::path unrelatedTemplateFile = reticleFolder / "legacy_badge.json";

    WritePageJson(radarFile, "Radar", {{"track", "track_box"}});
    WriteTemplateJson(templateFile, "track_box");
    WriteTextFile(unrelatedTemplateFile,
                  R"json({"id":"legacy_badge","elements":[{"id":"logo","type":"image"}]})json");
    WriteWindowJson(windowFile, reticleFolder, {radarFile}, "Radar");

    mfd::PageDefinition radarPage = MakePage("Radar", true);
    AddStaticTemplateReference(radarPage, "track", "track_box");
    auto [loaded, files] = MakeLoadedWindow(windowFile, reticleFolder, {{radarFile, radarPage}});
    AddTemplate(loaded, files, templateFile, MakeTemplate("track_box"));

    editor::ReticleRenameService service;
    const editor::RenameReticlePlan plan = service.BuildPlan(
        loaded, files, editor::RenameReticleRequest {"track_box", "threat_box", assetsRoot, false});

    ASSERT_TRUE(plan.canExecute) << plan.error;
    EXPECT_EQ(plan.references.size(), 1U);
    const bool warned = std::any_of(plan.warnings.begin(),
                                    plan.warnings.end(),
                                    [](const std::string& warning)
                                    { return warning.find("legacy_badge.json") != std::string::npos; });
    EXPECT_TRUE(warned);
}

TEST(ReticleRenameServiceTests, RenamesReticleInsideUserTreeWithoutAssetsFolder)
{
    ScopedTempDir tempDir;
    const std::filesystem::path projectRoot = tempDir.Path() / "my_mfd";
    const std::filesystem::path reticleFolder = projectRoot / "reticles";
    const std::filesystem::path windowFile = projectRoot / "windows" / "current.json";
    const std::filesystem::path radarFile = projectRoot / "pages" / "radar.json";
    const std::filesystem::path templateFile = reticleFolder / "track_box.json";

    WritePageJson(radarFile, "Radar", {{"track", "track_box"}});
    WriteTemplateJson(templateFile, "track_box");
    WriteWindowJson(windowFile, reticleFolder, {radarFile}, "Radar");

    mfd::PageDefinition radarPage = MakePage("Radar", true);
    AddStaticTemplateReference(radarPage, "track", "track_box");
    auto [loaded, files] = MakeLoadedWindow(windowFile, reticleFolder, {{radarFile, radarPage}});
    AddTemplate(loaded, files, templateFile, MakeTemplate("track_box"));

    const editor::EditorAssetPathService paths;
    editor::ReticleRenameService service;
    const editor::RenameReticlePlan plan = service.BuildPlan(
        loaded,
        files,
        editor::RenameReticleRequest {
            "track_box", "threat_box", paths.ResolveRenameScanRoot(templateFile, windowFile), true});

    ASSERT_TRUE(plan.canExecute) << plan.error;
    std::string error;
    ASSERT_TRUE(service.Execute(plan, loaded, files, nullptr, &error)) << error;
    const json pageDocument = json::parse(ReadTextFile(radarFile));
    EXPECT_EQ(pageDocument.at("staticReticles").front().at("template").get<std::string>(), "threat_box");
}

TEST(ReticleRenameServiceTests, InvalidPageNamingTheTemplateThroughJsonEscapesStillBlocks)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetsRoot = tempDir.Path() / "assets";
    const std::filesystem::path reticleFolder = assetsRoot / "reticles";
    const std::filesystem::path windowFile = assetsRoot / "windows" / "current.json";
    const std::filesystem::path radarFile = assetsRoot / "pages" / "radar.json";
    const std::filesystem::path brokenPageFile = assetsRoot / "pages" / "broken.json";
    const std::filesystem::path templateFile = reticleFolder / "track_box.json";

    WritePageJson(radarFile, "Radar", {{"track", "track_box"}});
    WriteTemplateJson(templateFile, "track_box");
    WriteWindowJson(windowFile, reticleFolder, {radarFile}, "Radar");
    // Truncated page whose template reference spells "track_box" with one \u escape.
    const std::string brokenPage = R"json({ "name": "Broken", "staticReticles": [ { "template": "tr)json" +
                                   EscapedLowerA() + R"json(ck_box" )json";
    ASSERT_EQ(brokenPage.find("track_box"), std::string::npos);
    WriteTextFile(brokenPageFile, brokenPage);

    mfd::PageDefinition radarPage = MakePage("Radar", true);
    AddStaticTemplateReference(radarPage, "track", "track_box");
    auto [loaded, files] = MakeLoadedWindow(windowFile, reticleFolder, {{radarFile, radarPage}});
    AddTemplate(loaded, files, templateFile, MakeTemplate("track_box"));

    editor::ReticleRenameService service;
    const editor::RenameReticlePlan plan = service.BuildPlan(
        loaded,
        files,
        editor::RenameReticleRequest {"track_box", "threat_box", assetsRoot, false});

    EXPECT_FALSE(plan.canExecute);
    EXPECT_NE(plan.error.find("broken.json"), std::string::npos) << plan.error;
    EXPECT_EQ(ReadTextFile(brokenPageFile), brokenPage);
}

TEST(ReticleRenameServiceTests, RenamesEscapedTemplateIdInValidPageOfAnotherWindow)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetsRoot = tempDir.Path() / "assets";
    const std::filesystem::path reticleFolder = assetsRoot / "reticles";
    const std::filesystem::path windowFile = assetsRoot / "windows" / "current.json";
    const std::filesystem::path radarFile = assetsRoot / "pages" / "radar.json";
    const std::filesystem::path escapedPageFile = assetsRoot / "pages" / "escaped.json";
    const std::filesystem::path templateFile = reticleFolder / "track_box.json";

    WritePageJson(radarFile, "Radar", {{"track", "track_box"}});
    WriteTemplateJson(templateFile, "track_box");
    WriteWindowJson(windowFile, reticleFolder, {radarFile}, "Radar");
    const std::string escapedPage = R"json({"name":"Escaped","staticReticles":[{"id":"track","template":"tr)json" +
                                    EscapedLowerA() + R"json(ck_box"}]})json";
    ASSERT_EQ(escapedPage.find("track_box"), std::string::npos);
    WriteTextFile(escapedPageFile, escapedPage);

    mfd::PageDefinition radarPage = MakePage("Radar", true);
    AddStaticTemplateReference(radarPage, "track", "track_box");
    auto [loaded, files] = MakeLoadedWindow(windowFile, reticleFolder, {{radarFile, radarPage}});
    AddTemplate(loaded, files, templateFile, MakeTemplate("track_box"));

    editor::ReticleRenameService service;
    const editor::RenameReticlePlan plan = service.BuildPlan(
        loaded,
        files,
        editor::RenameReticleRequest {"track_box", "threat_box", assetsRoot, false});

    ASSERT_TRUE(plan.canExecute) << plan.error;
    std::string error;
    ASSERT_TRUE(service.Execute(plan, loaded, files, nullptr, &error)) << error;
    EXPECT_EQ(json::parse(ReadTextFile(escapedPageFile)).at("staticReticles").front().at("template").get<std::string>(),
              "threat_box");
}

TEST(ReticleRenameServiceTests, RenamesStrobeListReferencesInPagesOfOtherWindows)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetsRoot = tempDir.Path() / "assets";
    const std::filesystem::path reticleFolder = assetsRoot / "reticles";
    const std::filesystem::path windowFile = assetsRoot / "windows" / "current.json";
    const std::filesystem::path radarFile = assetsRoot / "pages" / "radar.json";
    const std::filesystem::path supportFile = assetsRoot / "pages" / "support.json";
    const std::filesystem::path mixedFile = assetsRoot / "pages" / "mixed.json";
    const std::filesystem::path templateFile = reticleFolder / "track_box.json";

    WritePageJson(radarFile, "Radar", {{"track", "track_box"}});
    // Neither page belongs to the current window: both are rewritten from their JSON on disk.
    WritePageJson(supportFile, "Support", {}, std::make_optional(std::make_pair(std::string("cursor"), std::string("track_box"))));
    WritePageJson(mixedFile,
                  "Mixed",
                  {{"secondary", "track_box"}},
                  std::make_optional(std::make_pair(std::string("cursor"), std::string("track_box"))));
    WriteTemplateJson(templateFile, "track_box");
    WriteWindowJson(windowFile, reticleFolder, {radarFile}, "Radar");

    mfd::PageDefinition radarPage = MakePage("Radar", true);
    AddStaticTemplateReference(radarPage, "track", "track_box");
    auto [loaded, files] = MakeLoadedWindow(windowFile, reticleFolder, {{radarFile, radarPage}});
    AddTemplate(loaded, files, templateFile, MakeTemplate("track_box"));

    editor::ReticleRenameService service;
    const editor::RenameReticlePlan plan = service.BuildPlan(
        loaded,
        files,
        editor::RenameReticleRequest {"track_box", "threat_box", assetsRoot, false});

    ASSERT_TRUE(plan.canExecute) << plan.error;
    EXPECT_EQ(plan.references.size(), 4U);

    std::string error;
    ASSERT_TRUE(service.Execute(plan, loaded, files, nullptr, &error)) << error;

    const json support = json::parse(ReadTextFile(supportFile));
    EXPECT_EQ(support.at("strobes").front().at("template").get<std::string>(), "threat_box");
    const json mixed = json::parse(ReadTextFile(mixedFile));
    EXPECT_EQ(mixed.at("staticReticles").front().at("template").get<std::string>(), "threat_box");
    EXPECT_EQ(mixed.at("strobes").front().at("template").get<std::string>(), "threat_box");
    EXPECT_EQ(ReadTextFile(supportFile).find("track_box"), std::string::npos);
    EXPECT_EQ(ReadTextFile(mixedFile).find("track_box"), std::string::npos);
}

TEST(ReticleRenameServiceTests, RenamesTemplateReferencedByWidgetDefinitionVisual)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetsRoot = tempDir.Path() / "assets";
    const std::filesystem::path reticleFolder = assetsRoot / "reticles";
    const std::filesystem::path windowFile = assetsRoot / "windows" / "current.json";
    const std::filesystem::path radarFile = assetsRoot / "pages" / "radar.json";
    const std::filesystem::path widgetFile = assetsRoot / "widgets" / "button.json";
    const std::filesystem::path templateFile = reticleFolder / "track_box.json";

    WritePageJson(radarFile, "Radar", {{"track", "track_box"}});
    WriteTemplateJson(templateFile, "track_box");
    WriteWindowJson(windowFile, reticleFolder, {radarFile}, "Radar");
    WriteTextFile(widgetFile,
                  R"json({
  "schemaVersion": 1,
  "id": "button",
  "type": "button",
  "visuals": [
    {"state": "normal", "reticle": {"id": "face", "template": "track_box"}},
    {"state": "pressed", "reticle": {"id": "face", "template": "other_box"}}
  ]
})json");

    mfd::PageDefinition radarPage = MakePage("Radar", true);
    AddStaticTemplateReference(radarPage, "track", "track_box");
    auto [loaded, files] = MakeLoadedWindow(windowFile, reticleFolder, {{radarFile, radarPage}});
    AddTemplate(loaded, files, templateFile, MakeTemplate("track_box"));

    editor::ReticleRenameService service;
    const editor::RenameReticlePlan plan = service.BuildPlan(
        loaded,
        files,
        editor::RenameReticleRequest {"track_box", "threat_box", assetsRoot, false});

    ASSERT_TRUE(plan.canExecute) << plan.error;
    std::string error;
    ASSERT_TRUE(service.Execute(plan, loaded, files, nullptr, &error)) << error;

    const json widget = json::parse(ReadTextFile(widgetFile));
    EXPECT_EQ(widget.at("visuals").at(0).at("reticle").at("template").get<std::string>(), "threat_box");
    EXPECT_EQ(widget.at("visuals").at(1).at("reticle").at("template").get<std::string>(), "other_box");
}

TEST(ReticleRenameServiceTests, InvalidJsonBelowAnAncestorFolderNamedWindowsStillBlocks)
{
    ScopedTempDir tempDir;
    // The whole project lives below a folder that happens to be called "windows".
    const std::filesystem::path assetsRoot = tempDir.Path() / "windows" / "project" / "assets";
    const std::filesystem::path reticleFolder = assetsRoot / "reticles";
    const std::filesystem::path windowFile = assetsRoot / "hmi" / "current.json";
    const std::filesystem::path radarFile = assetsRoot / "pages" / "radar.json";
    const std::filesystem::path brokenPageFile = assetsRoot / "pages" / "broken.json";
    const std::filesystem::path templateFile = reticleFolder / "track_box.json";

    WritePageJson(radarFile, "Radar", {{"track", "track_box"}});
    WriteTemplateJson(templateFile, "track_box");
    WriteWindowJson(windowFile, reticleFolder, {radarFile}, "Radar");
    WriteTextFile(brokenPageFile, R"json({ "name": "Broken", "staticReticles": [ { "template": "track_box" )json");

    mfd::PageDefinition radarPage = MakePage("Radar", true);
    AddStaticTemplateReference(radarPage, "track", "track_box");
    auto [loaded, files] = MakeLoadedWindow(windowFile, reticleFolder, {{radarFile, radarPage}});
    AddTemplate(loaded, files, templateFile, MakeTemplate("track_box"));

    editor::ReticleRenameService service;
    const editor::RenameReticlePlan plan = service.BuildPlan(
        loaded,
        files,
        editor::RenameReticleRequest {"track_box", "threat_box", assetsRoot, false});

    EXPECT_FALSE(plan.canExecute);
    EXPECT_NE(plan.error.find("broken.json"), std::string::npos) << plan.error;
}

TEST(ReticleRenameServiceTests, InvalidJsonInsideWindowsFolderIsJudgedByItsContent)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetsRoot = tempDir.Path() / "assets";
    const std::filesystem::path reticleFolder = assetsRoot / "reticles";
    const std::filesystem::path windowFile = assetsRoot / "windows" / "current.json";
    const std::filesystem::path radarFile = assetsRoot / "pages" / "radar.json";
    const std::filesystem::path unrelatedBrokenFile = assetsRoot / "windows" / "unrelated.json";
    const std::filesystem::path misplacedBrokenPageFile = assetsRoot / "windows" / "misplaced_page.json";
    const std::filesystem::path templateFile = reticleFolder / "track_box.json";

    WritePageJson(radarFile, "Radar", {{"track", "track_box"}});
    WriteTemplateJson(templateFile, "track_box");
    WriteWindowJson(windowFile, reticleFolder, {radarFile}, "Radar");
    WriteTextFile(unrelatedBrokenFile, R"json({ "title": "Draft", "pages": ["../pages/engine.json")json");

    mfd::PageDefinition radarPage = MakePage("Radar", true);
    AddStaticTemplateReference(radarPage, "track", "track_box");
    auto [loaded, files] = MakeLoadedWindow(windowFile, reticleFolder, {{radarFile, radarPage}});
    AddTemplate(loaded, files, templateFile, MakeTemplate("track_box"));

    editor::ReticleRenameService service;
    const editor::RenameReticleRequest request {"track_box", "threat_box", assetsRoot, false};
    const editor::RenameReticlePlan unrelatedPlan = service.BuildPlan(loaded, files, request);
    ASSERT_TRUE(unrelatedPlan.canExecute) << unrelatedPlan.error;
    EXPECT_TRUE(HasWarningAbout(unrelatedPlan.warnings, "unrelated.json"));

    // A truncated page stored in the windows folder cannot be classified: only its content decides.
    WriteTextFile(misplacedBrokenPageFile,
                  R"json({ "name": "Misplaced", "staticReticles": [ { "template": "track_box" )json");
    const editor::RenameReticlePlan blockedPlan = service.BuildPlan(loaded, files, request);
    EXPECT_FALSE(blockedPlan.canExecute);
    EXPECT_NE(blockedPlan.error.find("misplaced_page.json"), std::string::npos) << blockedPlan.error;
}

namespace
{
/**
 * @brief A reviewed rename of `track_box` whose planned external files change on disk before it runs.
 * @note The current window owns the Radar page; the Support page and the button widget belong to other
 * windows, so `Execute` rewrites them from their JSON on disk.
 */
class ReticleRenameStalePlanTests : public ::testing::Test
{
protected:
    void SetUp() override
    {
        assetsRoot_ = tempDir_.Path() / "assets";
        reticleFolder_ = assetsRoot_ / "reticles";
        windowFile_ = assetsRoot_ / "windows" / "current.json";
        radarFile_ = assetsRoot_ / "pages" / "radar.json";
        supportFile_ = assetsRoot_ / "pages" / "support.json";
        widgetFile_ = assetsRoot_ / "widgets" / "button.json";
        templateFile_ = reticleFolder_ / "track_box.json";

        WritePageJson(radarFile_, "Radar", {{"track", "track_box"}});
        WritePageJson(supportFile_, "Support", {{"backup", "track_box"}});
        WriteTextFile(widgetFile_,
                      R"json({"schemaVersion":1,"id":"button","type":"button",
"visuals":[{"state":"normal","reticle":{"id":"face","template":"track_box"}}]})json");
        WriteTemplateJson(templateFile_, "track_box");
        WriteWindowJson(windowFile_, reticleFolder_, {radarFile_}, "Radar");

        mfd::PageDefinition radarPage = MakePage("Radar", true);
        AddStaticTemplateReference(radarPage, "track", "track_box");
        std::tie(loaded_, files_) = MakeLoadedWindow(windowFile_, reticleFolder_, {{radarFile_, radarPage}});
        AddTemplate(loaded_, files_, templateFile_, MakeTemplate("track_box"));

        plan_ = service_.BuildPlan(loaded_, files_,
                                   editor::RenameReticleRequest {"track_box", "threat_box", assetsRoot_, false});
        ASSERT_TRUE(plan_.canExecute) << plan_.error;
        ASSERT_EQ(plan_.filesToModify.size(), 4U) << "template, current page, external page and widget definition";
    }

    /**
     * @brief Executes the reviewed plan and expects a refusal that changed neither a file nor the document.
     * @return The error reported by `Execute`.
     */
    [[nodiscard]] std::string ExecuteExpectingRefusalWithoutAnyChange()
    {
        const std::vector<std::filesystem::path> assets {
            windowFile_, radarFile_, supportFile_, widgetFile_, templateFile_};
        std::unordered_map<std::string, std::string> before;
        for (const std::filesystem::path& file : assets)
        {
            before.emplace(std::filesystem::absolute(file).lexically_normal().generic_string(), ReadTextFile(file));
        }

        std::string error;
        EXPECT_FALSE(service_.Execute(plan_, loaded_, files_, nullptr, &error))
            << "the rename reported success although one planned file kept the old template id";
        EXPECT_TRUE(ChangedFiles(before, assets).empty()) << "a refused rename must not write any file";
        EXPECT_EQ(loaded_.document.reticleLibrary.count("track_box"), 1U);
        EXPECT_EQ(loaded_.document.reticleLibrary.count("threat_box"), 0U);
        EXPECT_EQ(loaded_.document.pages.front().staticReticles.front().sourceTemplateId, "track_box");
        EXPECT_EQ(files_.templateFiles.count("track_box"), 1U);
        EXPECT_EQ(files_.templateFiles.count("threat_box"), 0U);
        return error;
    }

    ScopedTempDir tempDir_;
    std::filesystem::path assetsRoot_;
    std::filesystem::path reticleFolder_;
    std::filesystem::path windowFile_;
    std::filesystem::path radarFile_;
    std::filesystem::path supportFile_;
    std::filesystem::path widgetFile_;
    std::filesystem::path templateFile_;
    mfd::LoadedWindowConfiguration loaded_;
    editor::EditorFileLayout files_;
    editor::ReticleRenameService service_;
    editor::RenameReticlePlan plan_;
};
} // namespace

TEST_F(ReticleRenameStalePlanTests, PlannedFileThatNoLongerNamesTheTemplateFailsBeforeAnyWrite)
{
    // Another program retargets the external page after the review.
    WritePageJson(supportFile_, "Support", {{"backup", "other_box"}});

    const std::string error = ExecuteExpectingRefusalWithoutAnyChange();

    EXPECT_NE(error.find("could not be rewritten"), std::string::npos) << error;
    EXPECT_NE(error.find(std::filesystem::absolute(supportFile_).lexically_normal().string()), std::string::npos)
        << "the refusal must name the file to look at: " << error;
}

TEST_F(ReticleRenameStalePlanTests, PageWhoseStrobesAreNotAnArrayIsRefusedInsteadOfRewritten)
{
    // An object of strobes is not a page the loader accepts; iterating it would still find the reference.
    WriteTextFile(supportFile_,
                  R"json({"name":"Support","staticReticles":[{"id":"backup","template":"track_box"}],
"strobes":{"first":{"id":"cursor","template":"track_box"}}})json");

    const std::string error = ExecuteExpectingRefusalWithoutAnyChange();

    EXPECT_EQ(error, "Page strobes field must be a JSON array.");
}

TEST_F(ReticleRenameStalePlanTests, WidgetWhoseVisualsAreNotAnArrayIsRefusedInsteadOfRewritten)
{
    WriteTextFile(widgetFile_,
                  R"json({"schemaVersion":1,"id":"button","type":"button",
"visuals":{"normal":{"state":"normal","reticle":{"id":"face","template":"track_box"}}}})json");

    const std::string error = ExecuteExpectingRefusalWithoutAnyChange();

    EXPECT_EQ(error, "Widget visuals field must be a JSON array.");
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
 * @brief An open window saved exactly as it is loaded: Radar uses `track_box` and `other_box`, Map uses `other_box`.
 * @note Each test changes the document only, or the files only, before planning the rename of `track_box`.
 */
class ReticleRenameOpenDocumentTests : public ::testing::Test
{
protected:
    void SetUp() override
    {
        assetsRoot_ = tempDir_.Path() / "assets";
        reticleFolder_ = assetsRoot_ / "reticles";
        windowFile_ = assetsRoot_ / "windows" / "current.json";
        radarFile_ = assetsRoot_ / "pages" / "radar.json";
        mapFile_ = assetsRoot_ / "pages" / "map.json";
        templateFile_ = reticleFolder_ / "track_box.json";
        otherTemplateFile_ = reticleFolder_ / "other_box.json";

        WritePageJson(radarFile_, "Radar", {{"track", "track_box"}, {"other", "other_box"}});
        WritePageJson(mapFile_, "Map", {{"marker", "other_box"}});
        WriteTemplateJson(templateFile_, "track_box");
        WriteTemplateJson(otherTemplateFile_, "other_box");
        WriteWindowJson(windowFile_, reticleFolder_, {radarFile_, mapFile_}, "Radar");

        mfd::PageDefinition radarPage = MakePage("Radar", true);
        AddStaticTemplateReference(radarPage, "track", "track_box");
        AddStaticTemplateReference(radarPage, "other", "other_box");
        mfd::PageDefinition mapPage = MakePage("Map");
        AddStaticTemplateReference(mapPage, "marker", "other_box");
        std::tie(loaded_, files_) =
            MakeLoadedWindow(windowFile_, reticleFolder_, {{radarFile_, radarPage}, {mapFile_, mapPage}});
        AddTemplate(loaded_, files_, templateFile_, MakeTemplate("track_box"));
        AddTemplate(loaded_, files_, otherTemplateFile_, MakeTemplate("other_box"));
    }

    [[nodiscard]] mfd::PageDefinition& RadarPage()
    {
        return loaded_.document.pages[0];
    }

    [[nodiscard]] mfd::PageDefinition& MapPage()
    {
        return loaded_.document.pages[1];
    }

    /** @brief Adds a library template that exists in the document only, as "New library reticle" does. */
    void AddUnsavedTemplate(const std::string& templateId)
    {
        AddTemplate(loaded_, files_, reticleFolder_ / (templateId + ".json"), MakeTemplate(templateId));
    }

    [[nodiscard]] editor::RenameReticlePlan PlanRename(const std::string& newTemplateId,
                                                       const bool renameTemplateFile = false) const
    {
        return service_.BuildPlan(
            loaded_, files_, editor::RenameReticleRequest {"track_box", newTemplateId, assetsRoot_, renameTemplateFile});
    }

    /**
     * @brief Plans the rename, expects a refusal and proves that the refused plan cannot write anything.
     * @return The refusal shown to the user.
     */
    [[nodiscard]] std::string PlanExpectingRefusalWithoutAnyWrite(const std::string& newTemplateId,
                                                                  const bool renameTemplateFile = false)
    {
        const std::map<std::string, std::string> before = SnapshotTree(assetsRoot_);
        const std::size_t templateCount = loaded_.document.reticleLibrary.size();

        const editor::RenameReticlePlan plan = PlanRename(newTemplateId, renameTemplateFile);
        EXPECT_FALSE(plan.canExecute) << "'" << newTemplateId << "' was accepted";
        std::string error;
        EXPECT_FALSE(service_.Execute(plan, loaded_, files_, nullptr, &error));

        EXPECT_EQ(SnapshotTree(assetsRoot_), before) << "a refused rename must not write, create or remove a file";
        EXPECT_EQ(loaded_.document.reticleLibrary.size(), templateCount);
        EXPECT_EQ(loaded_.document.reticleLibrary.count("track_box"), 1U);
        EXPECT_EQ(files_.templateFiles.count("track_box"), 1U);
        return plan.error;
    }

    /** @brief Path spelling used by the service in its messages. */
    [[nodiscard]] static std::string Shown(const std::filesystem::path& file)
    {
        return std::filesystem::absolute(file).lexically_normal().string();
    }

    ScopedTempDir tempDir_;
    std::filesystem::path assetsRoot_;
    std::filesystem::path reticleFolder_;
    std::filesystem::path windowFile_;
    std::filesystem::path radarFile_;
    std::filesystem::path mapFile_;
    std::filesystem::path templateFile_;
    std::filesystem::path otherTemplateFile_;
    mfd::LoadedWindowConfiguration loaded_;
    editor::EditorFileLayout files_;
    editor::ReticleRenameService service_;
};

const char* const kSaveOrReloadBeforeReticleRename =
    "Save or reload the current window before renaming this reticle globally because ";
} // namespace

// ED-04: the new id is checked against the open document and against ids the loader takes from file names.

TEST_F(ReticleRenameOpenDocumentTests, IdOfAnUnsavedTemplateOfTheOpenWindowIsRefused)
{
    AddUnsavedTemplate("draft_box");
    AddStaticTemplateReference(MapPage(), "draft", "draft_box");

    for (const bool renameTemplateFile : {false, true})
    {
        // The second spelling proves the lookup is the normalized one used when a library reticle is created.
        for (const std::string newTemplateId : {"draft_box", "Draft_Box"})
        {
            const std::string error = PlanExpectingRefusalWithoutAnyWrite(newTemplateId, renameTemplateFile);
            EXPECT_EQ(error,
                      "Refusing the rename because the current editor document already holds a reticle template with id '" +
                          newTemplateId + "'. Choose a different id.");
            EXPECT_EQ(loaded_.document.reticleLibrary.count("draft_box"), 1U) << "the unsaved template was erased";
        }
    }
}

TEST_F(ReticleRenameOpenDocumentTests, ReviewedPlanDoesNotEraseATemplateCreatedAfterTheReview)
{
    const editor::RenameReticlePlan plan = PlanRename("draft_box");
    ASSERT_TRUE(plan.canExecute) << plan.error;
    const std::map<std::string, std::string> before = SnapshotTree(assetsRoot_);

    // The document changes under the reviewed plan: a template takes the requested id.
    AddUnsavedTemplate("draft_box");
    std::get<mfd::TextGeometry>(loaded_.document.reticleLibrary.at("draft_box").primitives.front().geometry).text = "D";

    std::string error;
    EXPECT_FALSE(service_.Execute(plan, loaded_, files_, nullptr, &error));

    EXPECT_EQ(error,
              "The rename plan is out of date: reticle template id 'draft_box' is now used by another template of the "
              "current editor document.");
    EXPECT_EQ(SnapshotTree(assetsRoot_), before);
    ASSERT_EQ(loaded_.document.reticleLibrary.count("draft_box"), 1U);
    EXPECT_EQ(std::get<mfd::TextGeometry>(loaded_.document.reticleLibrary.at("draft_box").primitives.front().geometry).text,
              "D")
        << "the template created after the review was replaced by the renamed one";
    EXPECT_EQ(loaded_.document.reticleLibrary.count("track_box"), 1U);
}

TEST_F(ReticleRenameOpenDocumentTests, IdTakenByATemplateFileWithoutIdIsRefused)
{
    // The loader gives a template file its file name as id when "id" is absent or empty.
    const std::filesystem::path unnamedTemplateFile = reticleFolder_ / "Threat_Box.json";
    for (const char* unnamedTemplateJson :
         {R"json({"elements":[{"id":"body","type":"text","text":"T","size":0.04}]})json",
          R"json({"id":"","elements":[{"id":"body","type":"text","text":"T","size":0.04}]})json"})
    {
        WriteTextFile(unnamedTemplateFile, unnamedTemplateJson);

        const std::string error = PlanExpectingRefusalWithoutAnyWrite("threat_box");

        EXPECT_EQ(error,
                  "Refusing the rename because another reticle template already uses id 'threat_box': " +
                      Shown(unnamedTemplateFile) + " (the file declares no id, so its file name is its id)");
    }
}

TEST_F(ReticleRenameOpenDocumentTests, FileNameOfATemplateThatDeclaresAnotherIdIsNotACollision)
{
    WriteTemplateJson(reticleFolder_ / "threat_box.json", "legacy_box");
    // Not a template: a JSON without elements never gets its file name as template id.
    WriteTextFile(assetsRoot_ / "notes" / "threat_box.json", R"json({"comment":"not a reticle"})json");

    const editor::RenameReticlePlan plan = PlanRename("threat_box");

    EXPECT_TRUE(plan.canExecute) << plan.error;
}

// ED-03: the pages of the open window are compared on disk and in the editor before they are rewritten.

TEST_F(ReticleRenameOpenDocumentTests, ReferenceLeftOnlyInTheSavedPageBlocksTheRename)
{
    // The instance is deleted in the editor and the window is not saved: radar.json still names track_box.
    RadarPage().staticReticles.erase(RadarPage().staticReticles.begin());

    const std::string error = PlanExpectingRefusalWithoutAnyWrite("threat_box");

    EXPECT_EQ(error,
              std::string(kSaveOrReloadBeforeReticleRename) +
                  "page 'Radar' still references 'track_box' on disk but no longer in the editor: " + Shown(radarFile_));
}

TEST_F(ReticleRenameOpenDocumentTests, RewrittenPageUsingAnUnsavedTemplateBlocksTheRename)
{
    AddUnsavedTemplate("draft_box");
    AddStaticTemplateReference(RadarPage(), "draft", "draft_box");

    const std::string error = PlanExpectingRefusalWithoutAnyWrite("threat_box");

    EXPECT_EQ(error,
              std::string(kSaveOrReloadBeforeReticleRename) +
                  "page 'Radar' would be rewritten with reticle template 'draft_box', which is not saved on disk yet.");
}

TEST_F(ReticleRenameOpenDocumentTests, RewrittenPageUsingADocumentOnlyTemplateWithoutTrackedFileBlocksTheRename)
{
    // A working copy such as the widget visual template: held by the library, with no file layout entry.
    loaded_.document.reticleLibrary.emplace("WidgetVisual_Arm", MakeTemplate("WidgetVisual_Arm"));
    AddStaticTemplateReference(RadarPage(), "draft", "WidgetVisual_Arm");

    const std::string error = PlanExpectingRefusalWithoutAnyWrite("threat_box");

    EXPECT_EQ(error,
              std::string(kSaveOrReloadBeforeReticleRename) +
                  "page 'Radar' would be rewritten with reticle template 'WidgetVisual_Arm', which is not saved on disk yet.");
}

TEST_F(ReticleRenameOpenDocumentTests, SavedTemplateNamedAfterItsFileDoesNotBlockTheRename)
{
    // No "id" in the JSON: the loader names the template after the file, and the editor tracks no file for it.
    WriteTextFile(reticleFolder_ / "Legacy_Box.json",
                  R"json({"elements":[{"id":"body","type":"text","text":"T","size":0.04}]})json");
    loaded_.document.reticleLibrary.emplace("Legacy_Box", MakeTemplate("Legacy_Box"));
    AddStaticTemplateReference(RadarPage(), "legacy", "Legacy_Box");

    const editor::RenameReticlePlan plan = PlanRename("threat_box");

    EXPECT_TRUE(plan.canExecute) << plan.error;
}

TEST_F(ReticleRenameOpenDocumentTests, RewrittenPageUsingAnUnsavedStrobeOrDynamicTemplateBlocksTheRename)
{
    AddUnsavedTemplate("draft_box");
    SetStrobeTemplateReference(RadarPage(), "cursor", "draft_box");
    EXPECT_NE(PlanExpectingRefusalWithoutAnyWrite("threat_box").find("reticle template 'draft_box'"), std::string::npos);

    RadarPage().strobes.clear();
    RadarPage().dynamicReticleBindings.push_back(mfd::DynamicReticleLayerBinding {"draft_box", std::string(kDefaultLayerId), 0});
    EXPECT_NE(PlanExpectingRefusalWithoutAnyWrite("threat_box").find("reticle template 'draft_box'"), std::string::npos);
}

TEST_F(ReticleRenameOpenDocumentTests, RewrittenPageUsingAnUnsavedWidgetDefinitionBlocksTheRename)
{
    auto definition = std::make_shared<mfd::api1::WidgetDefinition>();
    definition->id = "ArmButton";
    definition->sourceFile = assetsRoot_ / "widgets" / "arm_button.json";
    mfd::api1::WidgetInstance widget;
    widget.id = "arm";
    widget.definitionFile = "../widgets/arm_button.json";
    widget.definition = definition;
    RadarPage().widgets.push_back(widget);

    const std::string error = PlanExpectingRefusalWithoutAnyWrite("threat_box");

    EXPECT_EQ(error,
              std::string(kSaveOrReloadBeforeReticleRename) +
                  "page 'Radar' would be rewritten with widget definition 'ArmButton', which is not saved on disk yet.");
}

TEST_F(ReticleRenameOpenDocumentTests, UnreadableSavedPageThatMayStillReferenceTheTemplateBlocksTheRename)
{
    RadarPage().staticReticles.erase(RadarPage().staticReticles.begin());
    // Another program left the page truncated: its references are unknown and it still names the template.
    WriteTextFile(radarFile_, R"json({"name":"Radar","staticReticles":[{"id":"track","template":"track_box")json");

    const std::string error = PlanExpectingRefusalWithoutAnyWrite("threat_box");

    EXPECT_EQ(error.find(std::string(kSaveOrReloadBeforeReticleRename) +
                         "the saved JSON of page 'Radar' could not be scanned and may still reference 'track_box'. "
                         "Scan error: " + Shown(radarFile_) + " ("),
              0U)
        << error;
}

TEST_F(ReticleRenameOpenDocumentTests, UnreadableSavedPageIsReplacedWhenTheEditorStillReferencesTheTemplate)
{
    // The editor holds the page with its reference: the rename rewrites the whole file from the document.
    WriteTextFile(radarFile_, R"json({"name":"Radar","staticReticles":[{"id":"track","template":"track_box")json");

    const editor::RenameReticlePlan plan = PlanRename("threat_box");
    ASSERT_TRUE(plan.canExecute) << plan.error;
    std::string error;
    ASSERT_TRUE(service_.Execute(plan, loaded_, files_, nullptr, &error)) << error;

    EXPECT_EQ(json::parse(ReadTextFile(radarFile_)).at("staticReticles").at(0).at("template").get<std::string>(),
              "threat_box");
}

TEST_F(ReticleRenameOpenDocumentTests, UnsavedEditsThatKeepTheUsageAndTheNeededTemplatesDoNotBlock)
{
    // Unsaved edits of the rewritten page: an instance moved, the title changed, one more use of a saved template.
    RadarPage().staticReticles[0].transform.position = mfd::Vec2 {0.25f, -0.5f};
    RadarPage().title = "Radar (edited)";
    AddStaticTemplateReference(RadarPage(), "second_other", "other_box");
    // Unsaved edits of a page the rename does not rewrite, even with a template that is not saved yet.
    AddUnsavedTemplate("draft_box");
    AddStaticTemplateReference(MapPage(), "draft", "draft_box");
    const std::string mapBefore = ReadTextFile(mapFile_);

    const editor::RenameReticlePlan plan = PlanRename("threat_box");
    ASSERT_TRUE(plan.canExecute) << plan.error;
    ASSERT_EQ(plan.references.size(), 1U);
    std::string error;
    ASSERT_TRUE(service_.Execute(plan, loaded_, files_, nullptr, &error)) << error;

    const json radar = json::parse(ReadTextFile(radarFile_));
    EXPECT_EQ(radar.at("staticReticles").at(0).at("template").get<std::string>(), "threat_box");
    EXPECT_EQ(radar.at("title").get<std::string>(), "Radar (edited)");
    EXPECT_EQ(ReadTextFile(mapFile_), mapBefore) << "a page without the renamed template must not be written";
    EXPECT_EQ(RadarPage().staticReticles[0].sourceTemplateId, "threat_box");
    EXPECT_EQ(loaded_.document.reticleLibrary.count("draft_box"), 1U);
}

TEST_F(ReticleRenameOpenDocumentTests, ReferenceAddedOnlyInTheEditorIsRenamedWithItsPage)
{
    // Map gains its first use of the renamed template, unsaved: the page is rewritten with the new id.
    AddStaticTemplateReference(MapPage(), "tracked", "track_box");

    const editor::RenameReticlePlan plan = PlanRename("threat_box");
    ASSERT_TRUE(plan.canExecute) << plan.error;
    std::string error;
    ASSERT_TRUE(service_.Execute(plan, loaded_, files_, nullptr, &error)) << error;

    const json map = json::parse(ReadTextFile(mapFile_));
    ASSERT_EQ(map.at("staticReticles").size(), 2U);
    EXPECT_EQ(map.at("staticReticles").at(1).at("template").get<std::string>(), "threat_box");
}

TEST(ReticleRenameServiceTests, ProjectLoadedFromDiskRenamesAndStillLoads)
{
    // A clean document, built by the loader itself: none of the unsaved-change guards may refuse it.
    ScopedTempDir tempDir;
    const std::filesystem::path assetsRoot = tempDir.Path() / "assets";
    const std::filesystem::path reticleFolder = assetsRoot / "reticles";
    const std::filesystem::path windowFile = assetsRoot / "windows" / "current.json";
    const std::filesystem::path radarFile = assetsRoot / "pages" / "radar.json";
    WritePageJson(radarFile,
                  "Radar",
                  {{"track", "track_box"}, {"other", "other_box"}},
                  std::make_optional(std::make_pair(std::string("cursor"), std::string("track_box"))));
    WriteTemplateJson(reticleFolder / "track_box.json", "track_box");
    WriteTemplateJson(reticleFolder / "other_box.json", "other_box");
    WriteWindowJson(windowFile, reticleFolder, {radarFile}, "Radar");

    mfd::JsonLoader loader;
    mfd::LoadedWindowConfiguration loaded = loader.LoadWindowConfigurationForAuthoring(windowFile);
    editor::EditorFileLayout files;
    files.pageFiles = loaded.window.pageFiles;
    std::string error;
    ASSERT_TRUE(editor::DiscoverReticleTemplateFiles(loaded.window.reticleLibraryFolder, files, &error)) << error;

    editor::ReticleRenameService service;
    const editor::RenameReticlePlan plan =
        service.BuildPlan(loaded, files, editor::RenameReticleRequest {"track_box", "threat_box", assetsRoot, true});
    ASSERT_TRUE(plan.canExecute) << plan.error;
    ASSERT_TRUE(service.Execute(plan, loaded, files, nullptr, &error)) << error;

    const mfd::LoadedWindowConfiguration reloaded = loader.LoadWindowConfigurationForAuthoring(windowFile);
    EXPECT_EQ(reloaded.document.reticleLibrary.count("threat_box"), 1U);
    EXPECT_EQ(reloaded.document.reticleLibrary.count("track_box"), 0U);
    EXPECT_EQ(reloaded.document.pages.front().staticReticles.front().sourceTemplateId, "threat_box");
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

TEST_F(ReticleRenameOpenDocumentTests, CleanupFailureAfterTheCommitStillRenamesTheOpenDocument)
{
    const std::filesystem::path movedTemplateFile = reticleFolder_ / "threat_box.json";
    const editor::RenameReticlePlan plan = PlanRename("threat_box", true);
    ASSERT_TRUE(plan.canExecute) << plan.error;
    editor::RenameReticleResult result;
    std::string error = "not cleared";
    mfd::AssetFileRevisions revisions;

    const bool renamed =
        editor::internal::ExecuteReticleRename(plan, loaded_, files_, &result, &error, &revisions, FailBackupCleanup);

    // The files are committed. A reported failure would keep the old id in the document, and the next
    // Save would write it back while the pages of other windows already use the new one.
    EXPECT_TRUE(renamed) << error;
    EXPECT_TRUE(error.empty()) << error;
    EXPECT_FALSE(std::filesystem::exists(templateFile_));
    EXPECT_EQ(json::parse(ReadTextFile(movedTemplateFile)).at("id").get<std::string>(), "threat_box");
    EXPECT_EQ(json::parse(ReadTextFile(radarFile_)).at("staticReticles").at(0).at("template").get<std::string>(),
              "threat_box");
    EXPECT_EQ(loaded_.document.reticleLibrary.count("threat_box"), 1U);
    EXPECT_EQ(loaded_.document.reticleLibrary.count("track_box"), 0U);
    EXPECT_EQ(RadarPage().staticReticles[0].sourceTemplateId, "threat_box");
    ASSERT_EQ(files_.templateFiles.count("threat_box"), 1U);
    EXPECT_EQ(files_.templateFiles.at("threat_box").string(), Shown(movedTemplateFile));
    EXPECT_EQ(result.warning.find("Assets committed, but transaction cleanup was incomplete:"), 0U) << result.warning;
    EXPECT_NE(result.warning.find("backup locked"), std::string::npos) << result.warning;
    EXPECT_TRUE(result.renamedTemplateFile);
    ASSERT_EQ(revisions.size(), 2U) << "the watcher needs the revisions of the files the rename wrote";
    EXPECT_EQ(revisions.at(Shown(movedTemplateFile)).fingerprint,
              mfd::MakeAssetFileRevision(ReadTextFile(movedTemplateFile), {}).fingerprint);
    EXPECT_EQ(revisions.at(Shown(radarFile_)).fingerprint,
              mfd::MakeAssetFileRevision(ReadTextFile(radarFile_), {}).fingerprint);
}

TEST_F(ReticleRenameOpenDocumentTests, RolledBackCommitLeavesTheOpenDocumentAndTheFilesUntouched)
{
    const editor::RenameReticlePlan plan = PlanRename("threat_box", true);
    ASSERT_TRUE(plan.canExecute) << plan.error;
    const std::map<std::string, std::string> before = SnapshotTree(assetsRoot_);
    editor::RenameReticleResult result;
    std::string error;
    mfd::AssetFileRevisions revisions;

    EXPECT_FALSE(
        editor::internal::ExecuteReticleRename(plan, loaded_, files_, &result, &error, &revisions, FailPromotion));

    EXPECT_NE(error.find("promotion refused"), std::string::npos) << error;
    EXPECT_EQ(SnapshotTree(assetsRoot_), before);
    EXPECT_EQ(loaded_.document.reticleLibrary.count("track_box"), 1U);
    EXPECT_EQ(RadarPage().staticReticles[0].sourceTemplateId, "track_box");
    EXPECT_EQ(files_.templateFiles.count("track_box"), 1U);
    EXPECT_TRUE(revisions.empty());
    EXPECT_TRUE(result.warning.empty());
}

// A scan error refusal says what is known: the name a file mentions, a file that could not be checked,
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

TEST_F(ReticleRenameOpenDocumentTests, ScanErrorOnAFileThatCannotBeCheckedDoesNotClaimAMention)
{
    // Binary content: the file cannot be decoded, so whether it references the template is unknown.
    const std::filesystem::path binaryFile = assetsRoot_ / "pages" / "binary.json";
    WriteTextFile(binaryFile, std::string("{\"staticReticles\":[") + std::string(1U, '\0'));

    const std::string error = PlanExpectingRefusalWithoutAnyWrite("threat_box");

    EXPECT_EQ(error.find(
                  "Safe global reticle rename requires valid page and reticle JSON files under the scanned assets "
                  "root. Fix this file first because it could not be checked for references to 'track_box'. "
                  "Scan error: " + Shown(binaryFile) + " ("),
              0U)
        << error;
}

TEST_F(ReticleRenameOpenDocumentTests, ScanErrorOnAFileNamingOnlyTheTemplateFileQuotesThatName)
{
    // The template id and its file name differ, and a truncated JSON names the file only.
    const std::filesystem::path legacyTemplateFile = reticleFolder_ / "legacy.json";
    std::filesystem::rename(templateFile_, legacyTemplateFile);
    files_.templateFiles["track_box"] = legacyTemplateFile;
    const std::filesystem::path brokenFile = assetsRoot_ / "pages" / "broken.json";
    WriteTextFile(brokenFile, R"json({"comment":"uses ../reticles/legacy.json")json");

    const std::string error = PlanExpectingRefusalWithoutAnyWrite("threat_box");

    EXPECT_EQ(error.find(
                  "Safe global reticle rename requires valid page and reticle JSON files under the scanned assets "
                  "root. Fix this file first because it mentions 'legacy.json'. Scan error: " + Shown(brokenFile) + " ("),
              0U)
        << error;
}

TEST_F(ReticleRenameOpenDocumentTests, ScanCutShortIsReportedAsAnIncompleteScanNotAsAFileToFix)
{
    CreateJsonFilesExceedingTheScanBudget(assetsRoot_ / "data");

    const editor::RenameReticlePlan plan = PlanRename("threat_box");

    EXPECT_FALSE(plan.canExecute);
    EXPECT_EQ(plan.error,
              "Safe global reticle rename requires a complete scan of the assets root. The scan was cut short, so "
              "references to 'track_box' may be missing from this review. Scan error: " + Shown(assetsRoot_) + " (" +
                  editor::internal::StoppedScanMessage(editor::internal::AssetTreeScanBudget {}) + ")");
}

TEST_F(ReticleRenameOpenDocumentTests, PageReachedOnlyThroughAFolderLinkBlocksTheRename)
{
    // ST-02: the page outside the tree uses the template; a rename must rewrite it.
    const std::filesystem::path outsidePage = tempDir_.Path() / "outside" / "hidden.json";
    WritePageJson(outsidePage, "Hidden", {{"track", "track_box"}});
    const std::filesystem::path link = assetsRoot_ / "linked";
    std::error_code linkError;
    std::filesystem::create_directory_symlink(outsidePage.parent_path(), link, linkError);
    if (linkError)
    {
        GTEST_SKIP() << "symbolic links to folders cannot be created here";
    }
    const std::string outsideBefore = ReadTextFile(outsidePage);

    const std::string error = PlanExpectingRefusalWithoutAnyWrite("threat_box");

    EXPECT_EQ(error.find("Safe global reticle rename requires a complete scan of the assets root. The scan was cut "
                         "short, so references to 'track_box' may be missing from this review. Scan error: " +
                         Shown(assetsRoot_) + " ("),
              0U)
        << error;
    EXPECT_NE(error.find(Shown(link)), std::string::npos) << "the refusal names the link: " << error;
    EXPECT_EQ(ReadTextFile(outsidePage), outsideBefore);
}

// F03 (PR #161): a rename that would write or delete through a link is refused by its review, which names the
// link and where it leads. Replacing or removing the link would leave the file it leads to unchanged.

namespace
{
/** @brief Creates a symbolic link to a file; `false` when the platform refuses it (the caller skips). */
bool CreateFileLink(const std::filesystem::path& target, const std::filesystem::path& link)
{
    std::error_code error;
    std::filesystem::create_symlink(target, link, error);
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

TEST_F(ReticleRenameOpenDocumentTests, PageToRewriteThroughALinkLeadingOutsideTheRootBlocksTheReview)
{
    // The page of another window uses the template: the rename must rewrite it, and it is a link.
    const std::filesystem::path outsidePage = tempDir_.Path() / "outside" / "hidden.json";
    WritePageJson(outsidePage, "Hidden", {{"track", "track_box"}});
    const std::filesystem::path link = assetsRoot_ / "pages" / "hidden.json";
    if (!CreateFileLink(outsidePage, link))
    {
        GTEST_SKIP() << "symbolic links cannot be created here";
    }
    const std::string outsideBefore = ReadTextFile(outsidePage);

    const std::string error = PlanExpectingRefusalWithoutAnyWrite("threat_box");

    EXPECT_NE(error.find("'" + Shown(link) + "' is a symbolic link to '" + outsidePage.string() + "'"),
              std::string::npos)
        << error;
    EXPECT_TRUE(IsLinkTo(link, outsidePage));
    EXPECT_EQ(ReadTextFile(outsidePage), outsideBefore);
}

TEST_F(ReticleRenameOpenDocumentTests, PageReachedThroughALinkAndThroughItsOwnPathBlocksTheReview)
{
    // Both paths are in the tree and both use the template: the review used to accept, the commit then failed.
    const std::filesystem::path alias = assetsRoot_ / "pages" / "radar_alias.json";
    if (!CreateFileLink("radar.json", alias))
    {
        GTEST_SKIP() << "symbolic links cannot be created here";
    }

    const std::string error = PlanExpectingRefusalWithoutAnyWrite("threat_box");

    EXPECT_NE(error.find("'" + Shown(alias) + "' is a symbolic link to '" + Shown(radarFile_) + "'"),
              std::string::npos)
        << error;
    EXPECT_TRUE(IsLinkTo(alias, "radar.json"));
}

TEST_F(ReticleRenameOpenDocumentTests, TemplateFileThatIsALinkIsNeitherMovedNorRewritten)
{
    // The template file lives in a library outside the tree; the reticle folder holds a link to it.
    const std::filesystem::path libraryTemplate = tempDir_.Path() / "library" / "track_box.json";
    WriteTextFile(libraryTemplate, ReadTextFile(templateFile_));
    std::filesystem::remove(templateFile_);
    if (!CreateFileLink(libraryTemplate, templateFile_))
    {
        GTEST_SKIP() << "symbolic links cannot be created here";
    }
    const std::string libraryBefore = ReadTextFile(libraryTemplate);

    for (const bool renameTemplateFile : {false, true})
    {
        const std::string error = PlanExpectingRefusalWithoutAnyWrite("threat_box", renameTemplateFile);

        EXPECT_NE(error.find("'" + Shown(templateFile_) + "' is a symbolic link to '" + libraryTemplate.string() + "'"),
                  std::string::npos)
            << "renameTemplateFile " << renameTemplateFile << ": " << error;
        EXPECT_TRUE(IsLinkTo(templateFile_, libraryTemplate));
        EXPECT_EQ(ReadTextFile(libraryTemplate), libraryBefore);
    }
}

TEST_F(ReticleRenameOpenDocumentTests, FolderTurnedIntoALinkAfterTheReviewIsRefusedByTheCommit)
{
    const editor::RenameReticlePlan plan = PlanRename("threat_box");
    ASSERT_TRUE(plan.canExecute) << plan.error;
    // Between the review and the confirmation, the pages folder moves out of the tree and a link replaces it.
    const std::filesystem::path movedPages = tempDir_.Path() / "outside" / "pages";
    std::filesystem::create_directories(movedPages.parent_path());
    std::filesystem::rename(radarFile_.parent_path(), movedPages);
    std::error_code linkError;
    std::filesystem::create_directory_symlink(movedPages, radarFile_.parent_path(), linkError);
    if (linkError)
    {
        GTEST_SKIP() << "symbolic links to folders cannot be created here";
    }
    const std::map<std::string, std::string> before = SnapshotTree(assetsRoot_);
    const std::string movedRadarBefore = ReadTextFile(movedPages / "radar.json");
    std::string error;

    EXPECT_FALSE(service_.Execute(plan, loaded_, files_, nullptr, &error));

    EXPECT_NE(error.find("The folder '" + Shown(radarFile_.parent_path()) + "' on the path of '" + Shown(radarFile_) +
                         "' is a symbolic link to '" + movedPages.string() + "'"),
              std::string::npos)
        << error;
    EXPECT_EQ(SnapshotTree(assetsRoot_), before);
    EXPECT_EQ(ReadTextFile(movedPages / "radar.json"), movedRadarBefore);
    EXPECT_EQ(loaded_.document.reticleLibrary.count("track_box"), 1U);
}

// ED-06: the new id obeys the rule of Save and the moved file stays in the library folder.

namespace
{
/** @brief One new template id that a global rename must refuse, with the reason shown to the user. */
struct RefusedTemplateId
{
    std::string label;
    std::string newTemplateId;
    std::string expectedError;
};

void PrintTo(const RefusedTemplateId& refused, std::ostream* stream)
{
    *stream << "new template id '" << refused.newTemplateId << "'";
}

std::string NonPortableTemplateIdRefusal(const std::string& newTemplateId)
{
    return "Template id is not a portable asset identifier: " + newTemplateId +
           " (it cannot be '.' or '..', contain < > : \" / \\ | ? * or a control character, end with a space or a dot, "
           "or be a reserved device name such as con, nul, com1 or lpt1)";
}

class ReticleRenameRefusedIdTests : public ReticleRenameOpenDocumentTests,
                                    public ::testing::WithParamInterface<RefusedTemplateId>
{
};

std::string RefusedTemplateIdLabel(const ::testing::TestParamInfo<RefusedTemplateId>& info)
{
    return info.param.label;
}
} // namespace

TEST_P(ReticleRenameRefusedIdTests, IdThatSaveWouldRejectIsRefusedWithoutAnyWrite)
{
    for (const bool renameTemplateFile : {false, true})
    {
        const std::string error = PlanExpectingRefusalWithoutAnyWrite(GetParam().newTemplateId, renameTemplateFile);
        EXPECT_EQ(error, GetParam().expectedError) << "renameTemplateFile=" << renameTemplateFile;
    }
}

INSTANTIATE_TEST_SUITE_P(
    PortableIdentifier,
    ReticleRenameRefusedIdTests,
    ::testing::Values(
        RefusedTemplateId {"Slash", "a/b", NonPortableTemplateIdRefusal("a/b")},
        RefusedTemplateId {"ParentFolderWithBackslash", "..\\x", NonPortableTemplateIdRefusal("..\\x")},
        RefusedTemplateId {"ParentFolderWithSlash", "../x", NonPortableTemplateIdRefusal("../x")},
        RefusedTemplateId {"ReservedDeviceName", "con", NonPortableTemplateIdRefusal("con")},
        RefusedTemplateId {"TrailingDot", "x.", NonPortableTemplateIdRefusal("x.")},
        RefusedTemplateId {"OnlySpaces", "   ", "The new reticle template id cannot be empty."},
        RefusedTemplateId {"TrailingSpace", "x ", NonPortableTemplateIdRefusal("x ")}),
    RefusedTemplateIdLabel);
