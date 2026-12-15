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

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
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
