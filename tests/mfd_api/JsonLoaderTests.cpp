/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
/**
 * @file
 * @brief GoogleTest coverage for JsonLoaderTests.
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>

#include "mfd/io/JsonLoader.h"
#include "mfd/model/PageDefinition.h"
#include "mfd/model/RuntimeBudgets.h"

namespace
{
using namespace std::chrono_literals;

std::filesystem::path RepositoryRoot()
{
    const std::filesystem::path testFile = std::filesystem::path(__FILE__).lexically_normal();
    return testFile.parent_path().parent_path().parent_path();
}

class TemporaryFolder
{
public:
    TemporaryFolder()
    {
        const auto uniqueId =
            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
        path_ = std::filesystem::temp_directory_path() / ("mfd_json_loader_tests_" + uniqueId);
        std::filesystem::create_directories(path_);
    }

    TemporaryFolder(const TemporaryFolder&) = delete;
    TemporaryFolder& operator=(const TemporaryFolder&) = delete;

    ~TemporaryFolder()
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
    ASSERT_TRUE(stream.is_open()) << "Unable to create test file: " << path.string();
    stream << content;
    stream.close();
}

/**
 * @brief Writes a one-page document whose static reticle "label_instance" is made of one text element.
 * @param folder Empty test folder receiving `pages.json` and `reticles/label.json`.
 * @param textElementJson JSON object of the text element.
 * @return Path of the pages file to load.
 */
std::filesystem::path WriteDocumentWithTextElement(const std::filesystem::path& folder,
                                                   const std::string& textElementJson)
{
    WriteTextFile(folder / "reticles" / "label.json",
                  R"json({ "id": "label", "elements": [)json" + textElementJson + "] }");

    const std::filesystem::path pagesFile = folder / "pages.json";
    WriteTextFile(pagesFile,
                  R"json({
  "reticleLibraryFolder": "reticles",
  "pages": [
    {
      "name": "Main",
      "layers": [
        { "id": "default" }
      ],
      "staticReticles": [
        { "id": "label_instance", "template": "label", "layerId": "default" }
      ]
    }
  ]
})json");
    return pagesFile;
}

/** @brief Expects both maps to record the same files with the same write time, size and fingerprint. */
void ExpectSameRevisions(const mfd::AssetFileRevisions& actual, const mfd::AssetFileRevisions& expected)
{
    ASSERT_EQ(actual.size(), expected.size());
    for (const auto& [path, revision] : expected)
    {
        const auto recorded = actual.find(path);
        ASSERT_NE(recorded, actual.end()) << path.string();
        EXPECT_TRUE(recorded->second.writeTime == revision.writeTime) << path.string();
        EXPECT_EQ(recorded->second.size, revision.size) << path.string();
        EXPECT_EQ(recorded->second.fingerprint, revision.fingerprint) << path.string();
    }
}
} // namespace

TEST(JsonLoaderTests, AcceptsJsonFileAtByteBudgetAndRejectsBoundaryPlusOne)
{
    TemporaryFolder workspace;
    const std::filesystem::path reticleFolder = workspace.Path() / "reticles";
    const std::filesystem::path pagesFile = workspace.Path() / "pages.json";
    std::filesystem::create_directories(reticleFolder);

    std::string json =
        R"json({"reticleLibraryFolder":"reticles","pages":[{"name":"Main","layers":[{"id":"default"}]}]})json";
    ASSERT_LT(json.size(), mfd::runtime_validation::kMaxJsonFileBytes);
    json.resize(mfd::runtime_validation::kMaxJsonFileBytes, ' ');
    WriteTextFile(pagesFile, json);

    mfd::JsonLoader loader;
    EXPECT_NO_THROW(loader.LoadDocument(pagesFile));

    json.push_back(' ');
    WriteTextFile(pagesFile, json);
    EXPECT_THROW(loader.LoadDocument(pagesFile), std::runtime_error);
}

TEST(JsonLoaderTests, AuthoringRevisionCaptureIsTransactionalAndUsesRawBytes)
{
    TemporaryFolder workspace;
    const auto window = workspace.Path() / "window.json";
    const auto page = workspace.Path() / "page.json";
    const auto addedPage = workspace.Path() / "added.json";
    std::filesystem::create_directories(workspace.Path() / "reticles");
    const std::string pageBytes =
        R"json({ "name": "Main", "layers": [{ "id": "default" }] })json" "\r\n";
    WriteTextFile(window, R"json({ "reticleLibraryFolder": "reticles", "pages": ["page.json"] })json");
    WriteTextFile(page, pageBytes);

    mfd::AssetFileRevisions revisions;
    mfd::JsonLoader loader;
    const auto loaded = loader.LoadWindowConfigurationForAuthoring(window, revisions);
    ASSERT_EQ(loaded.document.pages.size(), 1U);
    ASSERT_EQ(revisions.size(), 2U);
    const auto expected = mfd::MakeAssetFileRevision(pageBytes, std::filesystem::last_write_time(page));
    EXPECT_EQ(revisions.at(page).size, pageBytes.size());
    EXPECT_EQ(revisions.at(page).fingerprint, expected.fingerprint);

    // The failing reload reads a rewritten Window and an added valid page before it reaches the
    // broken page: revisions written straight into the caller's map would show at least one of them.
    const mfd::AssetFileRevisions committed = revisions;
    WriteTextFile(window,
                  R"json({ "reticleLibraryFolder": "reticles", "pages": ["added.json", "page.json"] })json");
    WriteTextFile(addedPage, R"json({ "name": "Added", "layers": [{ "id": "default" }] })json");
    WriteTextFile(page, "{");
    EXPECT_THROW(loader.LoadWindowConfigurationForAuthoring(window, revisions), std::runtime_error);
    ExpectSameRevisions(revisions, committed);

    mfd::AssetFileRevisions neverLoaded;
    EXPECT_THROW(loader.LoadWindowConfigurationForAuthoring(window, neverLoaded), std::runtime_error);
    EXPECT_TRUE(neverLoaded.empty()) << "a failed load must not publish the files it read before failing";
}

TEST(JsonLoaderTests, WindowApiLevelDefaultsToLegacyAndAcceptsSupportedLevels)
{
    TemporaryFolder workspace;
    const std::filesystem::path pageFile = workspace.Path() / "page.json";
    const std::filesystem::path implicitWindowFile = workspace.Path() / "implicit_window.json";
    const std::filesystem::path explicitWindowFile = workspace.Path() / "explicit_window.json";
    const std::filesystem::path levelOneWindowFile = workspace.Path() / "level_one_window.json";
    std::filesystem::create_directories(workspace.Path() / "reticles");

    WriteTextFile(pageFile,
                  R"json({
  "name": "Main",
  "layers": [{ "id": "default" }],
  "staticReticles": []
})json");
    WriteTextFile(
        implicitWindowFile,
        R"json({ "reticleLibraryFolder": "reticles", "pages": ["page.json"] })json");
    WriteTextFile(
        explicitWindowFile,
        R"json({ "apiLevel": 0, "reticleLibraryFolder": "reticles", "pages": ["page.json"] })json");
    WriteTextFile(
        levelOneWindowFile,
        R"json({ "apiLevel": 1, "reticleLibraryFolder": "reticles", "pages": ["page.json"] })json");

    mfd::JsonLoader loader;
    const mfd::LoadedWindowConfiguration implicitLevel =
        loader.LoadWindowConfiguration(implicitWindowFile);
    const mfd::LoadedWindowConfiguration explicitLevel =
        loader.LoadWindowConfiguration(explicitWindowFile);
    const mfd::LoadedWindowConfiguration levelOne =
        loader.LoadWindowConfiguration(levelOneWindowFile);

    EXPECT_EQ(implicitLevel.window.apiLevel, mfd::ApiLevel::Legacy);
    EXPECT_EQ(explicitLevel.window.apiLevel, mfd::ApiLevel::Legacy);
    EXPECT_EQ(levelOne.window.apiLevel, mfd::ApiLevel::Level1);
}

TEST(JsonLoaderTests, WindowApiLevelRejectsUnsupportedAndMalformedValues)
{
    TemporaryFolder workspace;
    const std::filesystem::path pageFile = workspace.Path() / "page.json";
    WriteTextFile(pageFile,
                  R"json({
  "name": "Main",
  "layers": [{ "id": "default" }],
  "staticReticles": []
})json");

    const std::array<std::string_view, 6> invalidValues {{
        "2",
        "-1",
        "0.5",
        "\"0\"",
        "true",
        "null",
    }};

    mfd::JsonLoader loader;
    for (std::size_t index = 0; index < invalidValues.size(); ++index)
    {
        const std::filesystem::path windowFile =
            workspace.Path() / ("invalid_window_" + std::to_string(index) + ".json");
        WriteTextFile(windowFile,
                      "{ \"apiLevel\": " + std::string(invalidValues[index]) +
                          ", \"pages\": [\"page.json\"] }");

        try
        {
            loader.LoadWindowConfiguration(windowFile);
            FAIL() << "Expected apiLevel value to be rejected: " << invalidValues[index];
        }
        catch (const std::runtime_error& exception)
        {
            EXPECT_NE(std::string(exception.what()).find("apiLevel"), std::string::npos);
        }
    }
}

TEST(JsonLoaderTests, LoadWindowConfigurationResolvesRelativeAssetsAndBlinkDefaults)
{
    TemporaryFolder workspace;
    const std::filesystem::path fontFile = workspace.Path() / "fonts" / "demo.ttf";
    const std::filesystem::path iconFile = workspace.Path() / "branding" / "demo_icon.png";
    const std::filesystem::path reticleFolder = workspace.Path() / "reticles";
    const std::filesystem::path pagesFolder = workspace.Path() / "pages";
    const std::filesystem::path windowFile = workspace.Path() / "window.json";
    const std::filesystem::path documentWindowFile = workspace.Path() / "window_for_document.json";
    const std::filesystem::path pageFile = pagesFolder / "main.json";

    WriteTextFile(reticleFolder / "marker.json",
                  R"json({
  "id": "marker",
  "elements": [
    {
      "id": "marker_text",
      "type": "text",
      "text": "MARK",
      "size": 0.04
    }
  ]
})json");

    WriteTextFile(pageFile,
                  R"json({
  "name": "Main",
  "title": "Main Page",
  "layers": [
    { "id": "default" }
  ],
  "blinkTypes": [
    { "name": "slow", "durationMs": 1200 },
    { "name": "caution", "durationMs": 1200 },
    { "name": "fast", "durationMs": 300 }
  ],
  "defaultBlink": "slow",
  "staticReticles": [
    { "id": "default_marker", "template": "marker", "layerId": "default", "blink": true },
    { "id": "caution_marker", "template": "marker", "layerId": "default", "blink": "caution" }
  ]
})json");

    WriteTextFile(fontFile, "dummy font file");
    WriteTextFile(iconFile, "dummy icon file");

    WriteTextFile(windowFile,
                  R"json({
  "title": "Test Window",
  "size": [640, 480],
  "position": [10, 20],
  "targetFps": 40,
  "fontFile": "fonts/demo.ttf",
  "iconFile": "branding/demo_icon.png",
  "reticleLibraryFolder": "reticles",
  "commands": {
    "udp": {
      "enabled": true,
      "address": "127.0.0.1",
      "port": 48000,
      "maxPacketSize": 2048
    }
  },
  "feedback": {
    "fastIntervalMs": 25,
    "heartbeatIntervalMs": 400,
    "udp": {
      "enabled": true,
      "address": "127.0.0.1",
      "port": 48001,
      "maxPacketSize": 1024
    }
  },
  "defaultPage": "Main",
  "pages": [
    "pages/main.json"
  ]
})json");

    WriteTextFile(documentWindowFile,
                  R"json({
  "title": "Aliased Window",
  "width": 800,
  "height": 600,
  "x": 30,
  "y": 40,
  "fps": 55,
  "reticles": "reticles",
  "defaultPage": "Main",
  "pages": [
    {
      "path": "pages/main.json"
    }
  ]
})json");

    WriteTextFile(documentWindowFile,
                  R"json({
  "title": "Aliased Window",
  "width": 800,
  "height": 600,
  "x": 30,
  "y": 40,
  "fps": 55,
  "reticles": "reticles",
  "pages": [
    {
      "path": "pages/main.json"
    }
  ]
})json");

    WriteTextFile(documentWindowFile,
                  R"json({
  "title": "Aliased Window",
  "width": 800,
  "height": 600,
  "x": 30,
  "y": 40,
  "fps": 55,
  "reticles": "reticles",
  "pages": [
    {
      "path": "pages/main.json"
    }
  ]
})json");

    mfd::JsonLoader loader;
    const mfd::LoadedWindowConfiguration loaded = loader.LoadWindowConfiguration(windowFile);

    EXPECT_EQ(loaded.window.title, "Test Window");
    EXPECT_EQ(loaded.window.width, 640);
    EXPECT_EQ(loaded.window.height, 480);
    EXPECT_EQ(loaded.window.positionX, 10);
    EXPECT_EQ(loaded.window.positionY, 20);
    EXPECT_EQ(loaded.window.targetFps, 40);
    EXPECT_EQ(loaded.window.fontFile.lexically_normal(), fontFile.lexically_normal());
    EXPECT_EQ(loaded.window.iconFile.lexically_normal(), iconFile.lexically_normal());
    ASSERT_TRUE(loaded.window.commandTransports.udp.has_value());
    ASSERT_TRUE(loaded.window.feedbackTransports.udp.has_value());
    EXPECT_EQ(loaded.window.commandTransports.udp->port, 48000);
    EXPECT_EQ(loaded.window.feedbackTransports.udp->port, 48001);
    EXPECT_FLOAT_EQ(loaded.window.feedbackFastIntervalSeconds, 0.025f);
    EXPECT_FLOAT_EQ(loaded.window.feedbackHeartbeatIntervalSeconds, 0.400f);
    EXPECT_EQ(loaded.window.reticleLibraryFolder.lexically_normal(), reticleFolder.lexically_normal());
    ASSERT_EQ(loaded.window.pageFiles.size(), 1U);
    EXPECT_EQ(loaded.window.pageFiles.front().lexically_normal(), pageFile.lexically_normal());

    ASSERT_EQ(loaded.document.pages.size(), 1U);
    const mfd::PageDefinition& page = loaded.document.pages.front();
    EXPECT_EQ(page.name, "Main");
    EXPECT_TRUE(page.defaultPage);
    EXPECT_EQ(page.defaultBlinkTypeName, "slow");
    ASSERT_EQ(page.blinkTypes.size(), 3U);
    ASSERT_EQ(page.staticReticles.size(), 2U);
    EXPECT_EQ(page.staticReticles[0].blink.enabled, true);
    EXPECT_EQ(page.staticReticles[0].blink.durationMs, 1200U);
    EXPECT_EQ(page.staticReticles[1].blink.typeName, "caution");
    EXPECT_EQ(page.staticReticles[1].blink.durationMs, 1200U);
}

TEST(JsonLoaderTests, LoadDocumentParsesPrimitiveReticleSensitivityFlags)
{
    TemporaryFolder workspace;
    const std::filesystem::path pagesFile = workspace.Path() / "pages.json";
    const std::filesystem::path reticleFolder = workspace.Path() / "reticles";

    WriteTextFile(reticleFolder / "label.json",
                  R"json({
  "id": "label",
  "elements": [
    {
      "id": "caption",
      "type": "text",
      "reticleRotationSensitive": false,
      "reticleScaleSensitive": false
    }
  ]
})json");

    WriteTextFile(pagesFile,
                  R"json({
  "reticleLibraryFolder": "reticles",
  "pages": [
    {
      "name": "Main",
      "layers": [
        { "id": "default" }
      ],
      "staticReticles": [
        { "id": "label_instance", "template": "label", "layerId": "default" }
      ],
      "strobes": [
        {
          "name": "Default",
          "template": "label",
          "id": "label_strobe"
        }
      ]
    }
  ]
})json");

    mfd::JsonLoader loader;
    const mfd::MfdDocument document = loader.LoadDocument(pagesFile);
    ASSERT_EQ(document.pages.size(), 1U);
    const mfd::PageDefinition& page = document.pages.front();
    ASSERT_EQ(page.staticReticles.size(), 1U);
    ASSERT_EQ(page.staticReticles.front().primitives.size(), 1U);
    EXPECT_FALSE(page.staticReticles.front().primitives.front().reticleRotationSensitive);
    EXPECT_FALSE(page.staticReticles.front().primitives.front().reticleScaleSensitive);
    ASSERT_EQ(page.strobes.size(), 1U);
    ASSERT_EQ(page.strobes.front().reticle.primitives.size(), 1U);
    EXPECT_FALSE(page.strobes.front().reticle.primitives.front().reticleRotationSensitive);
    EXPECT_FALSE(page.strobes.front().reticle.primitives.front().reticleScaleSensitive);
}

TEST(JsonLoaderTests, LoadDocumentParsesTextAndTimeAlignmentFields)
{
    TemporaryFolder workspace;
    const std::filesystem::path pagesFile = workspace.Path() / "pages.json";
    const std::filesystem::path reticleFolder = workspace.Path() / "reticles";

    WriteTextFile(reticleFolder / "label.json",
                  R"json({
  "id": "label",
  "elements": [
    {
      "id": "caption",
      "type": "text",
      "text": "UTC",
      "align": "left"
    },
    {
      "id": "clock",
      "type": "time",
      "alignment": "right",
      "utc": true
    }
  ]
})json");

    WriteTextFile(pagesFile,
                  R"json({
  "reticleLibraryFolder": "reticles",
  "pages": [
    {
      "name": "Main",
      "layers": [
        { "id": "default" }
      ],
      "staticReticles": [
        { "id": "label_instance", "template": "label", "layerId": "default" }
      ],
      "strobes": [
        {
          "name": "Default",
          "template": "label",
          "id": "label_strobe"
        }
      ]
    }
  ]
})json");

    mfd::JsonLoader loader;
    const mfd::MfdDocument document = loader.LoadDocument(pagesFile);
    ASSERT_EQ(document.pages.size(), 1U);
    const mfd::PageDefinition& page = document.pages.front();
    ASSERT_EQ(page.staticReticles.size(), 1U);
    ASSERT_EQ(page.staticReticles.front().primitives.size(), 2U);

    const auto& textGeometry = std::get<mfd::TextGeometry>(page.staticReticles.front().primitives[0].geometry);
    const auto& timeGeometry = std::get<mfd::TimeGeometry>(page.staticReticles.front().primitives[1].geometry);
    EXPECT_EQ(textGeometry.align, mfd::Align::Left);
    EXPECT_EQ(timeGeometry.align, mfd::Align::Right);

    ASSERT_EQ(page.strobes.size(), 1U);
    ASSERT_EQ(page.strobes.front().reticle.primitives.size(), 2U);
    const auto& strobeTextGeometry = std::get<mfd::TextGeometry>(page.strobes.front().reticle.primitives[0].geometry);
    const auto& strobeTimeGeometry = std::get<mfd::TimeGeometry>(page.strobes.front().reticle.primitives[1].geometry);
    EXPECT_EQ(strobeTextGeometry.align, mfd::Align::Left);
    EXPECT_EQ(strobeTimeGeometry.align, mfd::Align::Right);
}

TEST(JsonLoaderTests, LoadDocumentParsesTextDecorationFlagsAndDisablesAbsentOnes)
{
    TemporaryFolder workspace;
    const std::filesystem::path pagesFile = WriteDocumentWithTextElement(
        workspace.Path(),
        R"json({
  "id": "caption",
  "type": "text",
  "text": "LOCK",
  "boxed": true,
  "underlined": false,
  "struckThrough": true
})json");

    mfd::JsonLoader loader;
    const mfd::MfdDocument document = loader.LoadDocument(pagesFile);
    ASSERT_EQ(document.pages.size(), 1U);
    ASSERT_EQ(document.pages.front().staticReticles.size(), 1U);
    ASSERT_EQ(document.pages.front().staticReticles.front().primitives.size(), 1U);
    const auto& text =
        std::get<mfd::TextGeometry>(document.pages.front().staticReticles.front().primitives.front().geometry);
    EXPECT_TRUE(text.decoration.boxed);
    EXPECT_FALSE(text.decoration.crossed) << "an absent flag is disabled";
    EXPECT_FALSE(text.decoration.underlined);
    EXPECT_TRUE(text.decoration.struckThrough);
}

TEST(JsonLoaderTests, LoadDocumentRejectsTextDecorationFlagThatIsNotABoolean)
{
    for (const char* key : {"boxed", "crossed", "underlined", "struckThrough"})
    {
        for (const char* value : {"1", "\"true\"", "null"})
        {
            TemporaryFolder workspace;
            const std::string textElement = std::string(R"json({ "id": "caption", "type": "text", "text": "LOCK", ")json") +
                                            key + "\": " + value + " }";
            const std::filesystem::path pagesFile = WriteDocumentWithTextElement(workspace.Path(), textElement);

            mfd::JsonLoader loader;
            try
            {
                loader.LoadDocument(pagesFile);
                ADD_FAILURE() << "Expected " << textElement << " to be rejected";
            }
            catch (const std::runtime_error& exception)
            {
                const std::string message = exception.what();
                const std::string expectedRule = std::string("Text decoration '") + key + "' must be a boolean";
                EXPECT_NE(message.find(expectedRule), std::string::npos) << message;
                EXPECT_NE(message.find((workspace.Path() / "reticles" / "label.json").string()), std::string::npos)
                    << message;
            }
        }
    }
}

TEST(JsonLoaderTests, LoadDocumentIgnoresKeysThatDoNotApplyToThePrimitiveTypeIncludingTextDecorations)
{
    // The loader reads the keys of the primitive type only. A decoration key on a time or a line
    // primitive is therefore not read at all, whatever its value, like a radius on a text primitive.
    for (const char* element : {
             R"json({ "id": "clock", "type": "time", "boxed": true, "underlined": "not a boolean" })json",
             R"json({ "id": "tick", "type": "line", "crossed": true, "struckThrough": 1 })json",
             R"json({ "id": "caption", "type": "text", "text": "LOCK", "radius": 3, "format": "%H" })json"})
    {
        SCOPED_TRACE(element);
        TemporaryFolder workspace;
        const std::filesystem::path pagesFile = WriteDocumentWithTextElement(workspace.Path(), element);

        mfd::JsonLoader loader;
        const mfd::MfdDocument document = loader.LoadDocument(pagesFile);
        ASSERT_EQ(document.pages.size(), 1U);
        ASSERT_EQ(document.pages.front().staticReticles.size(), 1U);
        ASSERT_EQ(document.pages.front().staticReticles.front().primitives.size(), 1U);
        const mfd::Primitive& primitive = document.pages.front().staticReticles.front().primitives.front();
        if (const auto* text = std::get_if<mfd::TextGeometry>(&primitive.geometry))
        {
            EXPECT_EQ(text->text, "LOCK");
            EXPECT_FALSE(mfd::HasTextDecoration(text->decoration));
        }
    }
}

TEST(JsonLoaderTests, LoadDocumentRejectsUnknownDefaultBlinkType)
{
    TemporaryFolder workspace;
    const std::filesystem::path pagesFile = workspace.Path() / "pages.json";
    const std::filesystem::path reticleFolder = workspace.Path() / "reticles";

    WriteTextFile(reticleFolder / "marker.json",
                  R"json({
  "id": "marker",
  "elements": [
    { "id": "shape", "type": "circle", "radius": 0.05 }
  ]
})json");

    WriteTextFile(pagesFile,
                  R"json({
  "reticleLibraryFolder": "reticles",
  "pages": [
    {
      "name": "Main",
      "layers": [
        { "id": "default" }
      ],
      "blinkTypes": [
        { "name": "slow", "durationMs": 1000 }
      ],
      "defaultBlink": "missing",
      "staticReticles": [
        { "id": "marker_1", "template": "marker", "layerId": "default" }
      ]
    }
  ]
})json");

    mfd::JsonLoader loader;
    EXPECT_THROW(loader.LoadDocument(pagesFile), std::runtime_error);
}

TEST(JsonLoaderTests, LoadDocumentRejectsUnknownReticleBlinkType)
{
    TemporaryFolder workspace;
    const std::filesystem::path pagesFile = workspace.Path() / "pages.json";
    const std::filesystem::path reticleFolder = workspace.Path() / "reticles";

    WriteTextFile(reticleFolder / "marker.json",
                  R"json({
  "id": "marker",
  "elements": [
    { "id": "shape", "type": "circle", "radius": 0.05 }
  ]
})json");

    WriteTextFile(pagesFile,
                  R"json({
  "reticleLibraryFolder": "reticles",
  "pages": [
    {
      "name": "Main",
      "layers": [
        { "id": "default" }
      ],
      "blinkTypes": [
        { "name": "slow", "durationMs": 1000 }
      ],
      "staticReticles": [
        { "id": "marker_1", "template": "marker", "layerId": "default", "blink": "fast" }
      ]
    }
  ]
})json");

    mfd::JsonLoader loader;
    EXPECT_THROW(loader.LoadDocument(pagesFile), std::runtime_error);
}

TEST(JsonLoaderTests, LoadDocumentReportsInvalidJsonPathAndParseContext)
{
    TemporaryFolder workspace;
    const std::filesystem::path pagesFile = workspace.Path() / "pages.json";

    WriteTextFile(pagesFile,
                  R"json({
  "reticleLibraryFolder": "reticles",
  "pages": [
    {
      "name": "Broken"
    }
  ]
)json");

    mfd::JsonLoader loader;
    try
    {
        loader.LoadDocument(pagesFile);
        FAIL() << "Expected std::runtime_error for malformed JSON";
    }
    catch (const std::runtime_error& exception)
    {
        const std::string message = exception.what();
        EXPECT_NE(message.find("Unable to parse JSON file"), std::string::npos);
        EXPECT_NE(message.find(pagesFile.string()), std::string::npos);
        EXPECT_NE(message.find("byte"), std::string::npos);
    }
}

TEST(JsonLoaderTests, LoadWindowConfigurationRejectsCaseInsensitiveDuplicateTemplateIds)
{
    TemporaryFolder workspace;
    const std::filesystem::path firstTemplate = workspace.Path() / "reticles" / "a_first.json";
    const std::filesystem::path secondTemplate = workspace.Path() / "reticles" / "z_second.json";
    const std::filesystem::path pageFile = workspace.Path() / "pages" / "main.json";
    const std::filesystem::path windowFile = workspace.Path() / "window.json";

    WriteTextFile(firstTemplate, R"json({"id":"Radar_Track","elements":[]})json");
    WriteTextFile(secondTemplate, R"json({"id":"radar_track","elements":[]})json");
    WriteTextFile(pageFile, R"json({"name":"Main","layers":[{"id":"default"}]})json");
    WriteTextFile(
        windowFile,
        R"json({"reticleLibraryFolder":"reticles","pages":["pages/main.json"]})json");

    mfd::JsonLoader loader;
    try
    {
        loader.LoadWindowConfiguration(windowFile);
        FAIL() << "Expected duplicate template identifiers to be rejected";
    }
    catch (const std::runtime_error& exception)
    {
        const std::string error = exception.what();
        EXPECT_NE(error.find("Duplicate reticle template id 'radar_track'"), std::string::npos);
        EXPECT_NE(error.find(firstTemplate.string()), std::string::npos);
        EXPECT_NE(error.find(secondTemplate.string()), std::string::npos);
    }
}

TEST(JsonLoaderTests, LoadWindowConfigurationAndLoadDocumentSupportWindowAliasesAndPageWrapper)
{
    TemporaryFolder workspace;
    const std::filesystem::path reticleFolder = workspace.Path() / "reticles";
    const std::filesystem::path pagesFolder = workspace.Path() / "pages";
    const std::filesystem::path windowFile = workspace.Path() / "window.json";
    const std::filesystem::path documentWindowFile = workspace.Path() / "window_for_document.json";
    const std::filesystem::path pageFile = pagesFolder / "main.json";

    WriteTextFile(reticleFolder / "filename_marker.json",
                  R"json({
  "elements": [
    {
      "id": "label",
      "type": "text",
      "text": "FN",
      "size": 0.04
    }
  ]
})json");

    WriteTextFile(pageFile,
                  R"json({
  "page": {
    "id": "Main",
    "layers": [
      { "id": "default" }
    ],
    "view": {
      "center": [0.25, -0.5],
      "zoom": 1.0
    },
    "blinks": [
      { "id": "slow", "periodMs": 750 }
    ],
    "defaultBlinkType": "slow",
    "staticReticles": [
      {
        "id": "marker_1",
        "template": "filename_marker",
        "layerId": "default",
        "blink": {
          "enabled": true,
          "blinkType": "slow"
        }
      }
    ]
  }
})json");

    WriteTextFile(windowFile,
                  R"json({
  "title": "Aliased Window",
  "width": 800,
  "height": 600,
  "x": 30,
  "y": 40,
  "fps": 55,
  "reticles": "reticles",
  "commands": {
    "udp": {
      "enabled": true,
      "host": "127.0.0.1",
      "listenPort": 49000,
      "bufferSize": 3000
    }
  },
  "events": {
    "udp": {
      "enabled": true,
      "host": "127.0.0.1",
      "listenPort": 49001,
      "bufferSize": 1500
    }
  },
  "defaultPage": "Main",
  "pageFiles": [
    {
      "path": "pages/main.json"
    }
  ]
})json");

    WriteTextFile(documentWindowFile,
                  R"json({
  "title": "Aliased Window",
  "width": 800,
  "height": 600,
  "x": 30,
  "y": 40,
  "fps": 55,
  "reticles": "reticles",
  "defaultPage": "Main",
  "pages": [
    {
      "path": "pages/main.json"
    }
  ]
})json");

    mfd::JsonLoader loader;
    const mfd::LoadedWindowConfiguration loadedWindow = loader.LoadWindowConfiguration(windowFile);

    EXPECT_EQ(loadedWindow.window.width, 800);
    EXPECT_EQ(loadedWindow.window.height, 600);
    EXPECT_EQ(loadedWindow.window.positionX, 30);
    EXPECT_EQ(loadedWindow.window.positionY, 40);
    EXPECT_EQ(loadedWindow.window.targetFps, 55);
    ASSERT_TRUE(loadedWindow.window.commandTransports.udp.has_value());
    ASSERT_TRUE(loadedWindow.window.feedbackTransports.udp.has_value());
    EXPECT_EQ(loadedWindow.window.commandTransports.udp->port, 49000);
    EXPECT_EQ(loadedWindow.window.commandTransports.udp->maxPacketSize, 3000U);
    EXPECT_EQ(loadedWindow.window.feedbackTransports.udp->port, 49001);
    EXPECT_EQ(loadedWindow.window.feedbackTransports.udp->maxPacketSize, 1500U);

    ASSERT_EQ(loadedWindow.document.pages.size(), 1U);
    const mfd::PageDefinition& page = loadedWindow.document.pages.front();
    EXPECT_EQ(page.name, "Main");
    EXPECT_TRUE(page.defaultPage);
    EXPECT_FLOAT_EQ(page.view.center.x, 0.25f);
    EXPECT_FLOAT_EQ(page.view.center.y, -0.5f);
    EXPECT_FLOAT_EQ(page.view.zoom, 1.0f);
    ASSERT_EQ(page.staticReticles.size(), 1U);
    EXPECT_EQ(page.staticReticles.front().sourceTemplateId, "filename_marker");
    EXPECT_EQ(page.staticReticles.front().blink.durationMs, 750U);

    const mfd::MfdDocument loadedDocument = loader.LoadDocument(documentWindowFile);
    ASSERT_EQ(loadedDocument.pages.size(), 1U);
    EXPECT_TRUE(loadedDocument.pages.front().defaultPage);
    EXPECT_EQ(loadedDocument.pages.front().staticReticles.front().sourceTemplateId, "filename_marker");
}

TEST(JsonLoaderTests, LoadDocumentParsesInlineAndTemplateReticleClipping)
{
    TemporaryFolder workspace;
    const std::filesystem::path pagesFile = workspace.Path() / "pages.json";
    const std::filesystem::path reticleFolder = workspace.Path() / "reticles";

    WriteTextFile(reticleFolder / "mask_template.json",
                  R"json({
  "id": "mask_template",
  "clipping": {
    "mode": "outer",
    "primitive": "body"
  },
  "elements": [
    { "id": "body", "type": "rectangle", "width": 0.12, "height": 0.08 },
    { "id": "mark", "type": "line", "start": [-0.04, 0.0], "end": [0.04, 0.0] }
  ]
})json");

    WriteTextFile(pagesFile,
                  R"json({
  "reticleLibraryFolder": "reticles",
  "pages": [
    {
      "name": "Radar",
      "layers": [
        { "id": "default" }
      ],
      "staticReticles": [
        {
          "id": "template_instance",
          "template": "mask_template",
          "layerId": "default",
          "clipping": {
            "mode": "inner",
            "primitive": "body"
          }
        },
        {
          "id": "template_inherited",
          "template": "mask_template",
          "layerId": "default"
        },
        {
          "id": "inline_instance",
          "layerId": "default",
          "clipping": {
            "mode": "outer",
            "primitive": "clip"
          },
          "elements": [
            { "id": "clip", "type": "ellipse", "width": 0.10, "height": 0.06 },
            { "id": "label", "type": "text", "text": "T", "size": 0.03 }
          ]
        }
      ]
    }
  ]
})json");

    mfd::JsonLoader loader;
    const mfd::MfdDocument loaded = loader.LoadDocument(pagesFile);

    ASSERT_EQ(loaded.reticleLibrary.size(), 1U);
    const auto templateIt = loaded.reticleLibrary.find("mask_template");
    ASSERT_NE(templateIt, loaded.reticleLibrary.end());
    EXPECT_EQ(templateIt->second.clipping.mode, mfd::ReticleClipMode::Outer);
    EXPECT_EQ(templateIt->second.clipping.primitiveId, "body");

    ASSERT_EQ(loaded.pages.size(), 1U);
    ASSERT_EQ(loaded.pages.front().staticReticles.size(), 3U);
    EXPECT_EQ(loaded.pages.front().staticReticles[0].clipping.mode, mfd::ReticleClipMode::Inner);
    EXPECT_EQ(loaded.pages.front().staticReticles[0].clipping.primitiveId, "body");
    EXPECT_EQ(loaded.pages.front().staticReticles[1].clipping.mode, mfd::ReticleClipMode::Outer);
    EXPECT_EQ(loaded.pages.front().staticReticles[1].clipping.primitiveId, "body");
    EXPECT_EQ(loaded.pages.front().staticReticles[2].clipping.mode, mfd::ReticleClipMode::Outer);
    EXPECT_EQ(loaded.pages.front().staticReticles[2].clipping.primitiveId, "clip");
}

TEST(JsonLoaderTests, LoadDocumentReportsSemanticClippingDiagnostics)
{
    TemporaryFolder workspace;
    const std::filesystem::path pagesFile = workspace.Path() / "pages.json";
    std::filesystem::create_directories(workspace.Path() / "reticles");

    WriteTextFile(pagesFile,
                  R"json({
  "reticleLibraryFolder": "reticles",
  "pages": [
    {
      "name": "Main",
      "layers": [
        { "id": "default" }
      ],
      "staticReticles": [
        {
          "id": "adi_group",
          "layerId": "default",
          "clipping": { "mode": "inner" },
          "elements": [
            { "id": "mask", "type": "circle", "radius": 0.1 }
          ]
        }
      ]
    }
  ]
})json");

    mfd::JsonLoader loader;
    EXPECT_THROW(
        {
            try
            {
                loader.LoadDocument(pagesFile);
            }
            catch (const std::runtime_error& exception)
            {
                EXPECT_NE(std::string(exception.what()).find("MFD016"), std::string::npos);
                throw;
            }
        },
        std::runtime_error);
}

TEST(JsonLoaderTests, LoadDocumentParsesExposedPrimitiveFlags)
{
    TemporaryFolder workspace;
    const std::filesystem::path pagesFile = workspace.Path() / "pages.json";
    const std::filesystem::path reticleFolder = workspace.Path() / "reticles";

    WriteTextFile(reticleFolder / "progress_bar.json",
                  R"json({
  "id": "progress_bar",
  "elements": [
    { "id": "fill_bar", "type": "rectangle", "width": 0.22, "height": 0.06, "exposed": true },
    { "id": "frame", "type": "rectangle", "width": 0.28, "height": 0.10, "client": { "expose": true } },
    { "id": "mask", "type": "rectangle", "width": 0.30, "height": 0.12 }
  ]
})json");

    WriteTextFile(pagesFile,
                  R"json({
  "reticleLibraryFolder": "reticles",
  "pages": [
    {
      "name": "Page2",
      "layers": [
        { "id": "default" }
      ],
      "staticReticles": [
        { "id": "progress_bar_01", "template": "progress_bar", "layerId": "default" }
      ]
    }
  ]
})json");

    mfd::JsonLoader loader;
    const mfd::MfdDocument loaded = loader.LoadDocument(pagesFile);

    const auto templateIt = loaded.reticleLibrary.find("progress_bar");
    ASSERT_NE(templateIt, loaded.reticleLibrary.end());
    ASSERT_EQ(templateIt->second.primitives.size(), 3U);
    EXPECT_TRUE(templateIt->second.primitives[0].exposed);
    EXPECT_TRUE(templateIt->second.primitives[1].exposed);
    EXPECT_FALSE(templateIt->second.primitives[2].exposed);
}

TEST(JsonLoaderTests, LoadDocumentParsesPageDynamicReticleBindings)
{
    TemporaryFolder workspace;
    const std::filesystem::path pagesFile = workspace.Path() / "pages.json";
    const std::filesystem::path reticleFolder = workspace.Path() / "reticles";

    WriteTextFile(reticleFolder / "radar_track.json",
                  R"json({
  "id": "radar_track",
  "elements": [
    { "id": "shape", "type": "circle", "radius": 0.05 }
  ]
})json");
    WriteTextFile(reticleFolder / "cursor.json",
                  R"json({
  "id": "cursor",
  "elements": [
    { "id": "shape", "type": "line", "start": [-0.05, 0.0], "end": [0.05, 0.0] }
  ]
})json");

    WriteTextFile(pagesFile,
                  R"json({
  "reticleLibraryFolder": "reticles",
  "pages": [
    {
      "name": "Radar",
      "layers": [
        { "id": "default" }
      ],
      "dynamicReticleBindings": [
        { "templateId": "radar_track", "layerId": "default", "orderInLayer": 0 },
        { "templateId": "cursor", "layerId": "default", "orderInLayer": 1 }
      ],
      "staticReticles": [
        { "id": "track_1", "template": "radar_track", "layerId": "default" }
      ]
    }
  ]
})json");

    mfd::JsonLoader loader;
    const mfd::MfdDocument loaded = loader.LoadDocument(pagesFile);

    ASSERT_EQ(loaded.pages.size(), 1U);
    ASSERT_EQ(loaded.pages.front().layers.size(), 1U);
    EXPECT_EQ(loaded.pages.front().layers.front().id, "default");
    ASSERT_EQ(loaded.pages.front().dynamicReticleBindings.size(), 2U);
    EXPECT_EQ(loaded.pages.front().dynamicReticleBindings.at(0).templateId, "radar_track");
    EXPECT_EQ(loaded.pages.front().dynamicReticleBindings.at(0).layerId, "default");
    EXPECT_EQ(loaded.pages.front().dynamicReticleBindings.at(0).orderInLayer, 0);
    EXPECT_EQ(loaded.pages.front().dynamicReticleBindings.at(1).templateId, "cursor");
    EXPECT_EQ(loaded.pages.front().dynamicReticleBindings.at(1).layerId, "default");
    EXPECT_EQ(loaded.pages.front().dynamicReticleBindings.at(1).orderInLayer, 1);
}

TEST(JsonLoaderTests, LoadDocumentParsesReticleClipEraseLayerOnlyFlag)
{
    TemporaryFolder workspace;
    const std::filesystem::path pagesFile = workspace.Path() / "pages.json";

    WriteTextFile(workspace.Path() / "reticles" / "mask.json",
                  R"json({
  "id": "mask",
  "elements": [
    { "id": "shape", "type": "circle", "radius": 0.1 }
  ]
})json");

    WriteTextFile(pagesFile,
                  R"json({
  "reticleLibraryFolder": "reticles",
  "pages": [
    {
      "name": "Radar",
      "layers": [ { "id": "default" } ],
      "staticReticles": [
        { "id": "plain", "template": "mask", "layerId": "default",
          "clipping": { "mode": "inner", "primitive": "shape" } },
        { "id": "local", "template": "mask", "layerId": "default",
          "clipping": { "mode": "inner", "primitive": "shape", "eraseLayerOnly": true } }
      ]
    }
  ]
})json");

    mfd::JsonLoader loader;
    const mfd::MfdDocument loaded = loader.LoadDocument(pagesFile);

    ASSERT_EQ(loaded.pages.size(), 1U);
    ASSERT_EQ(loaded.pages.front().staticReticles.size(), 2U);
    // An absent field keeps the historical global clipping behaviour.
    EXPECT_FALSE(loaded.pages.front().staticReticles.at(0).clipping.eraseLayerOnly);
    // An explicit true is parsed.
    EXPECT_TRUE(loaded.pages.front().staticReticles.at(1).clipping.eraseLayerOnly);
}

TEST(JsonLoaderTests, LoadDocumentRejectsNonBooleanReticleClipEraseLayerOnly)
{
    TemporaryFolder workspace;
    const std::filesystem::path pagesFile = workspace.Path() / "pages.json";

    WriteTextFile(workspace.Path() / "reticles" / "mask.json",
                  R"json({
  "id": "mask",
  "elements": [
    { "id": "shape", "type": "circle", "radius": 0.1 }
  ]
})json");

    WriteTextFile(pagesFile,
                  R"json({
  "reticleLibraryFolder": "reticles",
  "pages": [
    {
      "name": "Radar",
      "layers": [ { "id": "default" } ],
      "staticReticles": [
        { "id": "local", "template": "mask", "layerId": "default",
          "clipping": { "mode": "inner", "primitive": "shape", "eraseLayerOnly": "yes" } }
      ]
    }
  ]
})json");

    mfd::JsonLoader loader;
    EXPECT_THROW(loader.LoadDocument(pagesFile), std::runtime_error);
}

TEST(JsonLoaderTests, LoadWindowConfigurationRejectsUnknownDefaultPageName)
{
    TemporaryFolder workspace;
    const std::filesystem::path reticleFolder = workspace.Path() / "reticles";
    const std::filesystem::path pagesFolder = workspace.Path() / "pages";
    const std::filesystem::path windowFile = workspace.Path() / "window.json";

    WriteTextFile(reticleFolder / "marker.json",
                  R"json({
  "id": "marker",
  "elements": [
    { "id": "shape", "type": "circle", "radius": 0.05 }
  ]
})json");

    WriteTextFile(pagesFolder / "main.json",
                  R"json({
  "name": "Main",
  "layers": [
    { "id": "default" }
  ],
  "staticReticles": [
    { "id": "marker_1", "template": "marker", "layerId": "default" }
  ]
})json");

    WriteTextFile(pagesFolder / "radar.json",
                  R"json({
  "name": "Radar",
  "layers": [
    { "id": "default" }
  ],
  "staticReticles": [
    { "id": "marker_2", "template": "marker", "layerId": "default" }
  ]
})json");

    WriteTextFile(windowFile,
                  R"json({
  "reticleLibraryFolder": "reticles",
  "defaultPage": "Missing",
  "pages": [
    "pages/main.json",
    "pages/radar.json"
  ]
})json");

    mfd::JsonLoader loader;
    EXPECT_THROW(loader.LoadWindowConfiguration(windowFile), std::runtime_error);
}

TEST(JsonLoaderTests, LoadWindowConfigurationRejectsLegacyPageEntryDefaultFlag)
{
    TemporaryFolder workspace;
    const std::filesystem::path reticleFolder = workspace.Path() / "reticles";
    const std::filesystem::path pagesFolder = workspace.Path() / "pages";
    const std::filesystem::path windowFile = workspace.Path() / "window.json";

    WriteTextFile(reticleFolder / "marker.json",
                  R"json({
  "id": "marker",
  "elements": [
    { "id": "shape", "type": "circle", "radius": 0.05 }
  ]
})json");

    WriteTextFile(pagesFolder / "main.json",
                  R"json({
  "name": "Main",
  "layers": [
    { "id": "default" }
  ],
  "staticReticles": [
    { "id": "marker_1", "template": "marker", "layerId": "default" }
  ]
})json");

    WriteTextFile(windowFile,
                  R"json({
  "reticleLibraryFolder": "reticles",
  "pages": [
    { "file": "pages/main.json", "default": true }
  ]
})json");

    mfd::JsonLoader loader;
    EXPECT_THROW(loader.LoadWindowConfiguration(windowFile), std::runtime_error);
}

TEST(JsonLoaderTests, LoadDocumentRejectsDuplicateBlinkTypeNamesAfterNormalization)
{
    TemporaryFolder workspace;
    const std::filesystem::path pagesFile = workspace.Path() / "pages.json";
    const std::filesystem::path reticleFolder = workspace.Path() / "reticles";

    WriteTextFile(reticleFolder / "marker.json",
                  R"json({
  "id": "marker",
  "elements": [
    { "id": "shape", "type": "circle", "radius": 0.05 }
  ]
})json");

    WriteTextFile(pagesFile,
                  R"json({
  "reticleLibraryFolder": "reticles",
  "pages": [
    {
      "name": "Main",
      "layers": [
        { "id": "default" }
      ],
      "blinkTypes": [
        { "name": "Slow", "durationMs": 1000 },
        { "name": " slow ", "durationMs": 800 }
      ],
      "staticReticles": [
        { "id": "marker_1", "template": "marker", "layerId": "default" }
      ]
    }
  ]
})json");

    mfd::JsonLoader loader;
    EXPECT_THROW(loader.LoadDocument(pagesFile), std::runtime_error);
}

TEST(JsonLoaderTests, LoadDocumentRejectsBlinkEnabledWithoutDeclaredPageBlinkTypes)
{
    TemporaryFolder workspace;
    const std::filesystem::path pagesFile = workspace.Path() / "pages.json";
    const std::filesystem::path reticleFolder = workspace.Path() / "reticles";

    WriteTextFile(reticleFolder / "marker.json",
                  R"json({
  "id": "marker",
  "elements": [
    { "id": "shape", "type": "circle", "radius": 0.05 }
  ]
})json");

    WriteTextFile(pagesFile,
                  R"json({
  "reticleLibraryFolder": "reticles",
  "pages": [
    {
      "name": "Main",
      "layers": [
        { "id": "default" }
      ],
      "staticReticles": [
        { "id": "marker_1", "template": "marker", "layerId": "default", "blink": true }
      ]
    }
  ]
})json");

    mfd::JsonLoader loader;
    EXPECT_THROW(loader.LoadDocument(pagesFile), std::runtime_error);
}

TEST(JsonLoaderTests, LoadDocumentRejectsDuplicateReticleIdsIncludingStrobe)
{
    TemporaryFolder workspace;
    const std::filesystem::path pagesFile = workspace.Path() / "pages.json";
    const std::filesystem::path reticleFolder = workspace.Path() / "reticles";

    WriteTextFile(reticleFolder / "marker.json",
                  R"json({
  "id": "marker",
  "elements": [
    { "id": "shape", "type": "circle", "radius": 0.05 }
  ]
})json");

    WriteTextFile(pagesFile,
                  R"json({
  "reticleLibraryFolder": "reticles",
  "pages": [
    {
      "name": "Main",
      "layers": [
        { "id": "default" }
      ],
      "staticReticles": [
        { "id": "dup", "template": "marker", "layerId": "default" }
      ],
      "strobe": {
        "id": "dup",
        "template": "marker"
      }
    }
  ]
})json");

    mfd::JsonLoader loader;
    EXPECT_THROW(loader.LoadDocument(pagesFile), std::runtime_error);
}

TEST(JsonLoaderTests, LoadDocumentParsesOptionalStrobeMagnetVisualShape)
{
    TemporaryFolder workspace;
    const std::filesystem::path pagesFile = workspace.Path() / "pages.json";
    const std::filesystem::path reticleFolder = workspace.Path() / "reticles";

    WriteTextFile(reticleFolder / "marker.json",
                  R"json({
  "id": "marker",
  "elements": [
    { "id": "shape", "type": "circle", "radius": 0.05 }
  ]
})json");

    WriteTextFile(pagesFile,
                  R"json({
  "reticleLibraryFolder": "reticles",
  "pages": [
    {
      "name": "DefaultVisual",
      "layers": [
        { "id": "default" }
      ],
      "strobe": {
        "id": "default_strobe",
        "template": "marker",
        "magnet": {
          "enabled": true,
          "radius": 0.2,
          "strength": 0.5
        }
      }
    },
    {
      "name": "SquareVisual",
      "layers": [
        { "id": "default" }
      ],
      "strobe": {
        "id": "visual_strobe",
        "template": "marker",
        "magnet": {
          "enabled": true,
          "radius": 0.2,
          "visual": {
            "enabled": true,
            "shape": "square",
            "size": 0.11
          }
        }
      }
    }
  ]
})json");

    mfd::JsonLoader loader;
    const mfd::MfdDocument document = loader.LoadDocument(pagesFile);

    ASSERT_EQ(document.pages.size(), 2U);
    const mfd::PageStrobeDefinition* defaultStrobe = mfd::FindActivePageStrobeDefinition(document.pages[0]);
    ASSERT_NE(defaultStrobe, nullptr);
    EXPECT_TRUE(defaultStrobe->magnet.enabled);
    EXPECT_FALSE(defaultStrobe->magnet.visualShapeEnabled);
    EXPECT_EQ(defaultStrobe->magnet.visualShape, mfd::StrobeMagnetVisualShape::Circle);

    const mfd::PageStrobeDefinition* visualStrobe = mfd::FindActivePageStrobeDefinition(document.pages[1]);
    ASSERT_NE(visualStrobe, nullptr);
    EXPECT_TRUE(visualStrobe->magnet.enabled);
    EXPECT_TRUE(visualStrobe->magnet.visualShapeEnabled);
    EXPECT_EQ(visualStrobe->magnet.visualShape, mfd::StrobeMagnetVisualShape::Square);
    EXPECT_FLOAT_EQ(visualStrobe->magnet.visualShapeSize, 0.11f);
}

TEST(JsonLoaderTests, LoadWindowConfigurationRejectsInvalidPageEntryObject)
{
    TemporaryFolder workspace;
    const std::filesystem::path reticleFolder = workspace.Path() / "reticles";
    const std::filesystem::path windowFile = workspace.Path() / "window.json";

    WriteTextFile(reticleFolder / "marker.json",
                  R"json({
  "id": "marker",
  "elements": [
    { "id": "shape", "type": "circle", "radius": 0.05 }
  ]
})json");

    WriteTextFile(windowFile,
                  R"json({
  "reticleLibraryFolder": "reticles",
  "pages": [
    {}
  ]
})json");

    mfd::JsonLoader loader;
    EXPECT_THROW(loader.LoadWindowConfiguration(windowFile), std::runtime_error);
}

TEST(JsonLoaderTests, LoadDocumentRejectsTemplateChainingInReticleLibrary)
{
    TemporaryFolder workspace;
    const std::filesystem::path pagesFile = workspace.Path() / "pages.json";
    const std::filesystem::path reticleFolder = workspace.Path() / "reticles";

    WriteTextFile(reticleFolder / "invalid_template.json",
                  R"json({
  "template": "other_template",
  "elements": [
    { "id": "shape", "type": "circle", "radius": 0.05 }
  ]
})json");

    WriteTextFile(pagesFile,
                  R"json({
  "reticleLibraryFolder": "reticles",
  "pages": [
    {
      "name": "Main",
      "layers": [
        { "id": "default" }
      ],
      "staticReticles": [
        {
          "id": "inline_marker",
          "layerId": "default",
          "elements": [
            { "id": "shape", "type": "circle", "radius": 0.05 }
          ]
        }
      ]
    }
  ]
})json");

    mfd::JsonLoader loader;
    EXPECT_THROW(loader.LoadDocument(pagesFile), std::runtime_error);
}

TEST(JsonLoaderTests, LoadRepositoryRadarLoadWindowConfigurationSmokeTest)
{
    mfd::JsonLoader loader;
    const std::filesystem::path windowFile = RepositoryRoot() / "examples/radar_load/assets/windows/radar_load_window.json";

    const mfd::LoadedWindowConfiguration loaded = loader.LoadWindowConfiguration(windowFile);

    ASSERT_EQ(loaded.document.pages.size(), 1U);
    const mfd::PageDefinition& page = loaded.document.pages.front();
    EXPECT_EQ(page.name, "RadarLoad");
    EXPECT_TRUE(page.defaultPage);
    EXPECT_FALSE(page.dynamicReticleBindings.empty());
    EXPECT_FALSE(page.staticReticles.empty());
    EXPECT_FALSE(loaded.document.reticleLibrary.empty());
}

TEST(JsonLoaderTests, LoadRepositoryDemoWindowConfigurationSmokeTest)
{
    mfd::JsonLoader loader;
    const std::filesystem::path windowFile = RepositoryRoot() / "examples/demo/assets/windows/demo_window.json";

    const mfd::LoadedWindowConfiguration loaded = loader.LoadWindowConfiguration(windowFile);

    ASSERT_EQ(loaded.document.pages.size(), 3U);
    EXPECT_EQ(loaded.document.pages[0].name, "Primitives");
    EXPECT_EQ(loaded.document.pages[1].name, "BlinkStrobe");
    EXPECT_EQ(loaded.document.pages[2].name, "Clipping");
    EXPECT_FALSE(loaded.document.reticleLibrary.empty());

    const auto clippingPageIt = std::find_if(
        loaded.document.pages.begin(),
        loaded.document.pages.end(),
        [](const mfd::PageDefinition& page)
        {
            return page.name == "Clipping";
        });
    ASSERT_NE(clippingPageIt, loaded.document.pages.end());

    const auto clippingReticleIt = std::find_if(
        clippingPageIt->staticReticles.begin(),
        clippingPageIt->staticReticles.end(),
        [](const mfd::ReticleGroup& reticle)
        {
            return reticle.id == "ball_clip";
        });
    ASSERT_NE(clippingReticleIt, clippingPageIt->staticReticles.end());
    EXPECT_EQ(clippingReticleIt->clipping.mode, mfd::ReticleClipMode::Outer);
    EXPECT_EQ(clippingReticleIt->clipping.primitiveId, "ball_outer_circle");
}

TEST(JsonLoaderTests, LoadRepositoryDemoWindowConfigurationMarksPrimitivesAsDefaultPage)
{
    mfd::JsonLoader loader;
    const std::filesystem::path windowFile = RepositoryRoot() / "examples/demo/assets/windows/demo_window.json";

    const mfd::LoadedWindowConfiguration loaded = loader.LoadWindowConfiguration(windowFile);

    std::size_t defaultPageCount = 0U;
    const mfd::PageDefinition* defaultPage = nullptr;
    for (const auto& page : loaded.document.pages)
    {
        if (!page.defaultPage)
        {
            continue;
        }

        ++defaultPageCount;
        defaultPage = &page;
    }

    ASSERT_EQ(defaultPageCount, 1U);
    ASSERT_NE(defaultPage, nullptr);
    EXPECT_EQ(defaultPage->name, "Primitives");
}

TEST(JsonLoaderTests, LoadRepositoryHudWindowConfigurationSmokeTest)
{
    mfd::JsonLoader loader;
    const std::filesystem::path windowFile = RepositoryRoot() / "examples/hud/assets/windows/hud_window.json";

    const mfd::LoadedWindowConfiguration loaded = loader.LoadWindowConfiguration(windowFile);

    ASSERT_EQ(loaded.document.pages.size(), 1U);
    EXPECT_EQ(loaded.document.pages[0].name, "HUD");

    std::size_t defaultPageCount = 0U;
    const mfd::PageDefinition* defaultPage = nullptr;
    for (const auto& page : loaded.document.pages)
    {
        if (!page.defaultPage)
        {
            continue;
        }

        ++defaultPageCount;
        defaultPage = &page;
    }

    ASSERT_EQ(defaultPageCount, 1U);
    ASSERT_NE(defaultPage, nullptr);
    EXPECT_EQ(defaultPage->name, "HUD");
    EXPECT_FALSE(loaded.document.reticleLibrary.empty());
}

TEST(JsonLoaderTests, LoadWindowConfigurationRejectsNonPositiveUdpPacketSizes)
{
    TemporaryFolder workspace;
    const std::filesystem::path windowFile = workspace.Path() / "window.json";
    const std::filesystem::path pageFile = workspace.Path() / "page.json";

    WriteTextFile(pageFile,
                  R"json({
  "name": "Main",
  "layers": [
    { "id": "default" }
  ],
  "staticReticles": []
})json");
    WriteTextFile(windowFile,
                  R"json({
  "commands": {
    "udp": {
      "enabled": true,
      "maxPacketSize": 0
    }
  },
  "pages": ["page.json"]
})json");

    mfd::JsonLoader loader;
    EXPECT_THROW(loader.LoadWindowConfiguration(windowFile), std::runtime_error);
}

TEST(JsonLoaderTests, LoadWindowConfigurationRejectsUdpPacketSizesOutsideSupportedRange)
{
    TemporaryFolder workspace;
    const std::filesystem::path highWindowFile = workspace.Path() / "window_high.json";
    const std::filesystem::path lowWindowFile = workspace.Path() / "window_low.json";
    const std::filesystem::path pageFile = workspace.Path() / "page.json";

    WriteTextFile(pageFile,
                  R"json({
  "name": "Main",
  "layers": [
    { "id": "default" }
  ],
  "staticReticles": []
})json");
    WriteTextFile(highWindowFile,
                  R"json({
  "commands": {
    "udp": {
      "enabled": true,
      "maxPacketSize": 70000
    }
  },
  "pages": ["page.json"]
})json");
    WriteTextFile(lowWindowFile,
                  R"json({
  "feedback": {
    "udp": {
      "enabled": true,
      "maxPacketSize": 32
    }
  },
  "pages": ["page.json"]
})json");

    mfd::JsonLoader loader;
    EXPECT_THROW(loader.LoadWindowConfiguration(highWindowFile), std::runtime_error);
    EXPECT_THROW(loader.LoadWindowConfiguration(lowWindowFile), std::runtime_error);
}

TEST(JsonLoaderTests, LoadWindowConfigurationRejectsWindowMetricsOutsideSignedIntRange)
{
    TemporaryFolder workspace;
    const std::filesystem::path windowFile = workspace.Path() / "window.json";
    const std::filesystem::path pageFile = workspace.Path() / "page.json";

    WriteTextFile(pageFile,
                  R"json({
  "name": "Main",
  "layers": [
    { "id": "default" }
  ],
  "staticReticles": []
})json");
    WriteTextFile(windowFile,
                  R"json({
  "width": 3000000000,
  "height": 600,
  "pages": ["page.json"]
})json");

    mfd::JsonLoader loader;
    EXPECT_THROW(loader.LoadWindowConfiguration(windowFile), std::runtime_error);
}

TEST(JsonLoaderTests, LoadWindowConfigurationRejectsNonPositiveOrOversizedWindowDimensions)
{
    TemporaryFolder workspace;
    const std::filesystem::path invalidSizeFile = workspace.Path() / "window_invalid_size.json";
    const std::filesystem::path oversizedFile = workspace.Path() / "window_oversized.json";
    const std::filesystem::path pageFile = workspace.Path() / "page.json";

    WriteTextFile(pageFile,
                  R"json({
  "name": "Main",
  "layers": [
    { "id": "default" }
  ],
  "staticReticles": []
})json");

    WriteTextFile(invalidSizeFile,
                  R"json({
  "width": 0,
  "height": -1,
  "pages": ["page.json"]
})json");

    WriteTextFile(oversizedFile,
                  R"json({
  "width": 16385,
  "height": 600,
  "pages": ["page.json"]
})json");

    mfd::JsonLoader loader;
    EXPECT_THROW(loader.LoadWindowConfiguration(invalidSizeFile), std::runtime_error);
    EXPECT_THROW(loader.LoadWindowConfiguration(oversizedFile), std::runtime_error);
}

TEST(JsonLoaderTests, LoadDocumentRejectsTriangleWithMoreThanThreePoints)
{
    TemporaryFolder workspace;
    const std::filesystem::path pagesFile = workspace.Path() / "pages.json";

    WriteTextFile(pagesFile,
                  R"json({
  "pages": [
    {
      "name": "Main",
      "layers": [
        { "id": "default" }
      ],
      "staticReticles": [
        {
          "id": "shape",
          "layerId": "default",
          "elements": [
            {
              "id": "tri",
              "type": "triangle",
              "points": [[0,0], [1,0], [0,1], [1,1]]
            }
          ]
        }
      ]
    }
  ]
})json");

    mfd::JsonLoader loader;
    EXPECT_THROW(loader.LoadDocument(pagesFile), std::runtime_error);
}

TEST(JsonLoaderTests, LoadDocumentRejectsBezierWithAmbiguousPointFields)
{
    TemporaryFolder workspace;
    const std::filesystem::path pagesFile = workspace.Path() / "pages.json";

    WriteTextFile(pagesFile,
                  R"json({
  "pages": [
    {
      "name": "Main",
      "layers": [
        { "id": "default" }
      ],
      "staticReticles": [
        {
          "id": "shape",
          "layerId": "default",
          "elements": [
            {
              "id": "curve",
              "type": "bezier",
              "controlPoints": [[0,0], [1,0], [1,1]],
              "points": [[0,0], [0.5,1], [1,1]]
            }
          ]
        }
      ]
    }
  ]
})json");

    mfd::JsonLoader loader;
    EXPECT_THROW(loader.LoadDocument(pagesFile), std::runtime_error);
}

namespace
{
std::string MakeBezierPagesJson(const int controlPointCount)
{
    std::string controlPoints;
    for (int index = 0; index < controlPointCount; ++index)
    {
        const float x = -0.3f + 0.005f * static_cast<float>(index);
        controlPoints += index == 0 ? "" : ", ";
        controlPoints += "[" + std::to_string(x) + ", 0.0]";
    }

    return std::string(R"json({
  "reticleLibraryFolder": "reticles",
  "pages": [
    {
      "name": "Main",
      "layers": [
        { "id": "default" }
      ],
      "staticReticles": [
        {
          "id": "shape",
          "layerId": "default",
          "elements": [
            { "id": "curve", "type": "bezier", "controlPoints": [)json") +
           controlPoints +
           R"json(] }
          ]
        }
      ]
    }
  ]
})json";
}
} // namespace

TEST(JsonLoaderTests, LoadDocumentAcceptsBezierAtControlPointBudget)
{
    TemporaryFolder workspace;
    const std::filesystem::path pagesFile = workspace.Path() / "pages.json";
    std::filesystem::create_directories(workspace.Path() / "reticles");
    WriteTextFile(pagesFile, MakeBezierPagesJson(64));

    mfd::JsonLoader loader;
    EXPECT_NO_THROW(loader.LoadDocument(pagesFile));
}

TEST(JsonLoaderTests, LoadDocumentRejectsBezierAboveControlPointBudget)
{
    TemporaryFolder workspace;
    const std::filesystem::path pagesFile = workspace.Path() / "pages.json";
    std::filesystem::create_directories(workspace.Path() / "reticles");

    // 65 control points would make De Casteljau sampling O(65^2 * segments) and risk a frame stall.
    WriteTextFile(pagesFile, MakeBezierPagesJson(65));

    mfd::JsonLoader loader;
    EXPECT_THROW(loader.LoadDocument(pagesFile), std::runtime_error);
}

TEST(JsonLoaderTests, LoadDocumentParsesArcPrimitiveWithAnglesAndSegments)
{
    TemporaryFolder workspace;
    const std::filesystem::path pagesFile = workspace.Path() / "pages.json";
    const std::filesystem::path reticleFolder = workspace.Path() / "reticles";

    std::filesystem::create_directories(reticleFolder);

    WriteTextFile(pagesFile,
                  R"json({
  "reticleLibraryFolder": "reticles",
  "pages": [
    {
      "name": "Main",
      "layers": [
        { "id": "default" }
      ],
      "staticReticles": [
        {
          "id": "shape",
          "layerId": "default",
          "elements": [
            {
              "id": "scan_arc",
              "type": "arc",
              "radius": 0.24,
              "startAngle": -45.0,
              "endAngleDegrees": 135.0,
              "segments": 40
            }
          ]
        }
      ]
    }
  ]
})json");

    mfd::JsonLoader loader;
    const mfd::MfdDocument document = loader.LoadDocument(pagesFile);

    ASSERT_EQ(document.pages.size(), 1U);
    ASSERT_EQ(document.pages.front().staticReticles.size(), 1U);
    ASSERT_EQ(document.pages.front().staticReticles.front().primitives.size(), 1U);
    const mfd::Primitive& primitive = document.pages.front().staticReticles.front().primitives.front();
    EXPECT_EQ(primitive.type, mfd::PrimitiveType::Arc);
    const auto* arc = std::get_if<mfd::ArcGeometry>(&primitive.geometry);
    ASSERT_NE(arc, nullptr);
    EXPECT_FLOAT_EQ(arc->radius, 0.24f);
    EXPECT_FLOAT_EQ(arc->startAngleDegrees, -45.0f);
    EXPECT_FLOAT_EQ(arc->endAngleDegrees, 135.0f);
    EXPECT_EQ(arc->segments, 40);
}

TEST(JsonLoaderTests, LoadDocumentParsesPrimitiveLineStylesFromDirectAndNestedFields)
{
    TemporaryFolder workspace;
    const std::filesystem::path pagesFile = workspace.Path() / "pages.json";
    const std::filesystem::path reticleFolder = workspace.Path() / "reticles";

    std::filesystem::create_directories(reticleFolder);

    WriteTextFile(pagesFile,
                  R"json({
  "reticleLibraryFolder": "reticles",
  "pages": [
    {
      "name": "Main",
      "layers": [
        { "id": "default" }
      ],
      "staticReticles": [
        {
          "id": "shape",
          "layerId": "default",
          "elements": [
            {
              "id": "solid_line",
              "type": "line",
              "start": [-0.20, 0.0],
              "end": [0.20, 0.0]
            },
            {
              "id": "dotted_ring",
              "type": "ring",
              "radius": 0.18,
              "lineStyle": "dotted"
            },
            {
              "id": "dashed_arc",
              "type": "arc",
              "radius": 0.24,
              "startAngle": 0.0,
              "endAngle": 180.0,
              "style": {
                "lineStyle": "dashed"
              }
            }
          ]
        }
      ]
    }
  ]
})json");

    mfd::JsonLoader loader;
    const mfd::MfdDocument document = loader.LoadDocument(pagesFile);

    ASSERT_EQ(document.pages.size(), 1U);
    ASSERT_EQ(document.pages.front().staticReticles.size(), 1U);
    const auto& primitives = document.pages.front().staticReticles.front().primitives;
    ASSERT_EQ(primitives.size(), 3U);
    EXPECT_EQ(primitives[0].style.lineStyle, mfd::LineStyle::Solid);
    EXPECT_EQ(primitives[1].style.lineStyle, mfd::LineStyle::Dotted);
    EXPECT_EQ(primitives[2].style.lineStyle, mfd::LineStyle::Dashed);
}

TEST(JsonLoaderTests, LoadDocumentResolvesImagePrimitivePathsAndDrawOnTop)
{
    TemporaryFolder workspace;
    const std::filesystem::path pagesFile = workspace.Path() / "pages.json";
    const std::filesystem::path imageFolder = workspace.Path() / "picture";
    const std::filesystem::path reticleFolder = workspace.Path() / "reticles";

    WriteTextFile(imageFolder / "badge.png", "not_a_real_png_but_a_valid_path_for_loader_tests");
    std::filesystem::create_directories(reticleFolder);
    WriteTextFile(pagesFile,
                  R"json({
  "reticleLibraryFolder": "reticles",
  "pages": [
    {
      "name": "Images",
      "layers": [
        { "id": "default" }
      ],
      "staticReticles": [
        {
          "id": "badge_layer",
          "layerId": "default",
          "drawOnTop": true,
          "elements": [
            {
              "id": "badge",
              "type": "image",
              "file": "picture/badge.png",
              "size": [0.30, 0.12]
            }
          ]
        }
      ]
    }
  ]
})json");

    mfd::JsonLoader loader;
    const mfd::MfdDocument document = loader.LoadDocument(pagesFile);

    ASSERT_EQ(document.pages.size(), 1U);
    ASSERT_EQ(document.pages.front().staticReticles.size(), 1U);
    const mfd::ReticleGroup& reticle = document.pages.front().staticReticles.front();
    EXPECT_TRUE(reticle.drawOnTop);
    ASSERT_EQ(reticle.primitives.size(), 1U);
    const mfd::Primitive& primitive = reticle.primitives.front();
    EXPECT_EQ(primitive.type, mfd::PrimitiveType::Image);
    const auto* image = std::get_if<mfd::ImageGeometry>(&primitive.geometry);
    ASSERT_NE(image, nullptr);
    EXPECT_EQ(image->file.lexically_normal(), (imageFolder / "badge.png").lexically_normal());
    EXPECT_FLOAT_EQ(image->width, 0.30f);
    EXPECT_FLOAT_EQ(image->height, 0.12f);
}

TEST(JsonLoaderTests, LoadDocumentKeepsNonZeroRingBandWhenOnlyOuterRadiusIsProvided)
{
    TemporaryFolder workspace;
    const std::filesystem::path pagesFile = workspace.Path() / "pages.json";
    const std::filesystem::path reticleFolder = workspace.Path() / "reticles";

    WriteTextFile(reticleFolder / "small_ring.json",
                  R"json({
  "id": "small_ring",
  "elements": [
    {
      "id": "ring_small",
      "type": "ring",
      "radius": 0.01
    }
  ]
})json");

    WriteTextFile(pagesFile,
                  R"json({
  "reticleLibraryFolder": "reticles",
  "pages": [
    {
      "name": "Main",
      "layers": [
        { "id": "default" }
      ],
      "staticReticles": [
        {
          "id": "shape",
          "template": "small_ring",
          "layerId": "default"
        }
      ]
    }
  ]
})json");

    mfd::JsonLoader loader;
    const mfd::MfdDocument document = loader.LoadDocument(pagesFile);

    ASSERT_EQ(document.pages.size(), 1U);
    ASSERT_EQ(document.pages.front().staticReticles.size(), 1U);
    ASSERT_EQ(document.pages.front().staticReticles.front().primitives.size(), 1U);
    const mfd::Primitive& primitive = document.pages.front().staticReticles.front().primitives.front();
    const auto* ring = std::get_if<mfd::RingGeometry>(&primitive.geometry);
    ASSERT_NE(ring, nullptr);
    EXPECT_LT(ring->innerRadius, ring->outerRadius);
}

TEST(JsonLoaderTests, LoadDocumentRejectsConflictingTransformAliases)
{
    TemporaryFolder workspace;
    const std::filesystem::path pagesFile = workspace.Path() / "pages.json";

    WriteTextFile(pagesFile,
                  R"json({
  "pages": [
    {
      "name": "Main",
      "layers": [
        { "id": "default" }
      ],
      "staticReticles": [
        {
          "id": "shape",
          "layerId": "default",
          "position": [0.1, 0.2],
          "at": [-0.3, 0.4],
          "elements": [
            { "id": "circle", "type": "circle", "radius": 0.05 }
          ]
        }
      ]
    }
  ]
})json");

    mfd::JsonLoader loader;
    EXPECT_THROW(loader.LoadDocument(pagesFile), std::runtime_error);
}

TEST(JsonLoaderTests, LoadWindowConfigurationRejectsFloatingPointUdpPort)
{
    TemporaryFolder workspace;
    const std::filesystem::path windowFile = workspace.Path() / "window.json";
    const std::filesystem::path pageFile = workspace.Path() / "page.json";

    WriteTextFile(pageFile,
                  R"json({
  "name": "Main",
  "layers": [
    { "id": "default" }
  ],
  "staticReticles": []
})json");

    WriteTextFile(windowFile,
                  R"json({
  "commands": {
    "udp": {
      "enabled": true,
      "port": 48000.0
    }
  },
  "pages": ["page.json"]
})json");

    mfd::JsonLoader loader;
    EXPECT_THROW(loader.LoadWindowConfiguration(windowFile), std::runtime_error);
}

TEST(JsonLoaderTests, LoadDocumentRejectsVec2ArraysWithExtraCoordinates)
{
    TemporaryFolder workspace;
    const std::filesystem::path pagesFile = workspace.Path() / "pages.json";

    WriteTextFile(pagesFile,
                  R"json({
  "pages": [
    {
      "name": "Main",
      "layers": [
        { "id": "default" }
      ],
      "staticReticles": [
        {
          "id": "shape",
          "layerId": "default",
          "elements": [
            {
              "id": "line",
              "type": "line",
              "start": [0.0, 0.0, 1.0],
              "end": [1.0, 1.0]
            }
          ]
        }
      ]
    }
  ]
})json");

    mfd::JsonLoader loader;
    EXPECT_THROW(loader.LoadDocument(pagesFile), std::runtime_error);
}

TEST(JsonLoaderTests, LoadDocumentRejectsPolylinePointListsExceedingRuntimeBudget)
{
    TemporaryFolder workspace;
    const std::filesystem::path pagesFile = workspace.Path() / "pages.json";
    std::ostringstream points;
    for (std::size_t index = 0; index < 2049U; ++index)
    {
        if (index > 0U)
        {
            points << ',';
        }

        points << '[' << static_cast<double>(index) * 0.001 << ",0.0]";
    }

    const std::string document =
        std::string(R"json({
  "pages": [
    {
      "name": "Main",
      "layers": [
        { "id": "default" }
      ],
      "staticReticles": [
        {
          "id": "shape",
          "layerId": "default",
          "elements": [
            {
              "id": "poly",
              "type": "polyline",
              "points": [)json") +
        points.str() +
        R"json(]
            }
          ]
        }
      ]
    }
  ]
})json";

    WriteTextFile(pagesFile, document);

    mfd::JsonLoader loader;
    EXPECT_THROW(loader.LoadDocument(pagesFile), std::runtime_error);
}

TEST(JsonLoaderTests, LoadDocumentRejectsPrimitiveSegmentsOutsideRuntimeBudget)
{
    TemporaryFolder workspace;
    const std::filesystem::path pagesFile = workspace.Path() / "pages.json";

    WriteTextFile(pagesFile,
                  R"json({
  "pages": [
    {
      "name": "Main",
      "layers": [
        { "id": "default" }
      ],
      "staticReticles": [
        {
          "id": "shape",
          "layerId": "default",
          "elements": [
            {
              "id": "scan_arc",
              "type": "arc",
              "radius": 0.24,
              "segments": 5000
            }
          ]
        }
      ]
    }
  ]
})json");

    mfd::JsonLoader loader;
    EXPECT_THROW(loader.LoadDocument(pagesFile), std::runtime_error);
}

TEST(JsonLoaderTests, LoadDocumentRejectsNonPositivePageZoom)
{
    TemporaryFolder workspace;
    const std::filesystem::path pagesFile = workspace.Path() / "pages.json";

    WriteTextFile(pagesFile,
                  R"json({
  "pages": [
    {
      "name": "Main",
      "layers": [
        { "id": "default" }
      ],
      "view": {
        "center": [0.0, 0.0],
        "zoom": 0.0
      },
      "staticReticles": []
    }
  ]
})json");

    mfd::JsonLoader loader;
    EXPECT_THROW(loader.LoadDocument(pagesFile), std::runtime_error);
}

TEST(JsonLoaderTests, LoadDocumentParsesPageTitleDisplayChrome)
{
    TemporaryFolder workspace;
    const std::filesystem::path pagesFile = workspace.Path() / "pages.json";
    const std::filesystem::path reticleFolder = workspace.Path() / "reticles";
    std::filesystem::create_directories(reticleFolder);

    WriteTextFile(pagesFile,
                  R"json({
  "reticleLibraryFolder": "reticles",
  "pages": [
    {
      "name": "Main",
      "title": "Main page",
      "titleDisplay": {
        "visible": false,
        "at": [-1.1, 0.8],
        "scale": [1.5, 0.9],
        "stroke": "#FFAA33FF",
        "lineWidth": 0.0075,
        "lineStyle": "dashed",
        "decoration": "frame"
      },
      "layers": [
        { "id": "default" }
      ],
      "staticReticles": []
    }
  ]
})json");

    mfd::JsonLoader loader;
    const mfd::MfdDocument document = loader.LoadDocument(pagesFile);

    ASSERT_EQ(document.pages.size(), 1U);
    const mfd::PageTitleDisplayDefinition& titleDisplay = document.pages.front().titleDisplay;
    EXPECT_FALSE(titleDisplay.visible);
    EXPECT_FLOAT_EQ(titleDisplay.transform.position.x, -1.1f);
    EXPECT_FLOAT_EQ(titleDisplay.transform.position.y, 0.8f);
    EXPECT_FLOAT_EQ(titleDisplay.transform.scale.x, 1.5f);
    EXPECT_FLOAT_EQ(titleDisplay.transform.scale.y, 0.9f);
    EXPECT_EQ(titleDisplay.color.r, 255);
    EXPECT_EQ(titleDisplay.color.g, 170);
    EXPECT_EQ(titleDisplay.color.b, 51);
    EXPECT_EQ(titleDisplay.color.a, 255);
    EXPECT_FLOAT_EQ(titleDisplay.lineWidth, 0.0075f);
    EXPECT_EQ(titleDisplay.lineStyle, mfd::LineStyle::Dashed);
    EXPECT_EQ(titleDisplay.decoration, mfd::PageTitleDecoration::Frame);
}

TEST(JsonLoaderTests, LoadDocumentRejectsNonFiniteRgbColorChannel)
{
    TemporaryFolder workspace;
    const std::filesystem::path pagesFile = workspace.Path() / "pages.json";
    const std::filesystem::path reticleFolder = workspace.Path() / "reticles";
    std::filesystem::create_directories(reticleFolder);

    WriteTextFile(pagesFile,
                  R"json({
  "reticleLibraryFolder": "reticles",
  "pages": [
    {
      "name": "Main",
      "title": "Main page",
      "titleDisplay": {
        "stroke": "rgb(1e999,0,0)"
      },
      "layers": [
        { "id": "default" }
      ],
      "staticReticles": []
    }
  ]
})json");

    mfd::JsonLoader loader;
    EXPECT_THROW(loader.LoadDocument(pagesFile), std::runtime_error);
}

TEST(JsonLoaderTests, LoadDocumentRejectsInfiniteRgbColorChannel)
{
    TemporaryFolder workspace;
    const std::filesystem::path pagesFile = workspace.Path() / "pages.json";
    const std::filesystem::path reticleFolder = workspace.Path() / "reticles";
    std::filesystem::create_directories(reticleFolder);

    WriteTextFile(pagesFile,
                  R"json({
  "reticleLibraryFolder": "reticles",
  "pages": [
    {
      "name": "Main",
      "title": "Main page",
      "titleDisplay": {
        "stroke": "rgb(inf,0,0)"
      },
      "layers": [
        { "id": "default" }
      ],
      "staticReticles": []
    }
  ]
})json");

    mfd::JsonLoader loader;
    EXPECT_THROW(loader.LoadDocument(pagesFile), std::runtime_error);
}

TEST(JsonLoaderTests, LoadDocumentParsesFiniteRgbColorChannel)
{
    TemporaryFolder workspace;
    const std::filesystem::path pagesFile = workspace.Path() / "pages.json";
    const std::filesystem::path reticleFolder = workspace.Path() / "reticles";
    std::filesystem::create_directories(reticleFolder);

    WriteTextFile(pagesFile,
                  R"json({
  "reticleLibraryFolder": "reticles",
  "pages": [
    {
      "name": "Main",
      "title": "Main page",
      "titleDisplay": {
        "stroke": "rgb(255,0,0)"
      },
      "layers": [
        { "id": "default" }
      ],
      "staticReticles": []
    }
  ]
})json");

    mfd::JsonLoader loader;
    const mfd::MfdDocument document = loader.LoadDocument(pagesFile);

    ASSERT_EQ(document.pages.size(), 1U);
    const mfd::PageTitleDisplayDefinition& titleDisplay = document.pages.front().titleDisplay;
    EXPECT_EQ(titleDisplay.color.r, 255);
    EXPECT_EQ(titleDisplay.color.g, 0);
    EXPECT_EQ(titleDisplay.color.b, 0);
    EXPECT_EQ(titleDisplay.color.a, 255);
}

TEST(JsonLoaderTests, LoadDocumentRejectsNonBooleanPageTitleDisplayVisibility)
{
    TemporaryFolder workspace;
    const std::filesystem::path pagesFile = workspace.Path() / "pages.json";
    const std::filesystem::path reticleFolder = workspace.Path() / "reticles";
    std::filesystem::create_directories(reticleFolder);

    WriteTextFile(pagesFile,
                  R"json({
  "reticleLibraryFolder": "reticles",
  "pages": [
    {
      "name": "Main",
      "title": "Main page",
      "titleDisplay": {
        "visible": "false"
      },
      "layers": [
        { "id": "default" }
      ],
      "staticReticles": []
    }
  ]
})json");

    mfd::JsonLoader loader;
    EXPECT_THROW(loader.LoadDocument(pagesFile), std::runtime_error);
}

TEST(JsonLoaderTests, LoadDocumentRejectsNonObjectPageTitleDisplayBlock)
{
    TemporaryFolder workspace;
    const std::filesystem::path pagesFile = workspace.Path() / "pages.json";

    WriteTextFile(pagesFile,
                  R"json({
  "pages": [
    {
      "name": "Main",
      "titleDisplay": 123,
      "layers": [
        { "id": "default" }
      ],
      "staticReticles": []
    }
  ]
})json");

    mfd::JsonLoader loader;
    EXPECT_THROW(loader.LoadDocument(pagesFile), std::runtime_error);
}

TEST(JsonLoaderTests, LoadDocumentRejectsEmptyActiveStrobeName)
{
    TemporaryFolder workspace;
    const std::filesystem::path pagesFile = workspace.Path() / "pages.json";
    const std::filesystem::path reticleFolder = workspace.Path() / "reticles";

    WriteTextFile(reticleFolder / "marker.json",
                  R"json({
  "id": "marker",
  "elements": [
    { "id": "shape", "type": "circle", "radius": 0.05 }
  ]
})json");

    WriteTextFile(pagesFile,
                  R"json({
  "reticleLibraryFolder": "reticles",
  "pages": [
    {
      "name": "Main",
      "activeStrobe": "   ",
      "layers": [
        { "id": "default" }
      ],
      "strobe": {
        "id": "marker_strobe",
        "template": "marker"
      }
    }
  ]
})json");

    mfd::JsonLoader loader;
    EXPECT_THROW(loader.LoadDocument(pagesFile), std::runtime_error);
}

TEST(JsonLoaderTests, NamedBuiltInPaletteMatchesSharedApi)
{
    TemporaryFolder workspace;
    const auto pagesFile = workspace.Path() / "palette.json";
    std::filesystem::create_directory(workspace.Path() / "reticles");
    constexpr const char* names[] = {"black", "white", "red", "green", "blue", "yellow", "cyan", "amber"};
    for (int index = 0; index < 8; ++index)
    {
        WriteTextFile(pagesFile, std::string {"{\"reticleLibraryFolder\":\"reticles\",\"pages\":[{\"name\":\"Palette\",\"backgroundColor\":\""} +
                                     names[index] + "\",\"layers\":[{\"id\":\"default\"}]}]}");
        const auto document = mfd::JsonLoader {}.LoadDocument(pagesFile);
        ASSERT_EQ(document.pages.size(), 1U);
        const auto expected = *mfd::TryColorPreset(static_cast<mfd::ColorPreset>(index + 1));
        const auto actual = document.pages.front().backgroundColor;
        EXPECT_EQ(actual.r, expected.r);
        EXPECT_EQ(actual.g, expected.g);
        EXPECT_EQ(actual.b, expected.b);
        EXPECT_EQ(actual.a, expected.a);
    }
}

namespace
{
mfd::ColorRgba LoadTestColor(const std::filesystem::path& root, const std::string& color)
{
    const auto pages = root / "pages.json";
    WriteTextFile(pages, "{\"reticleLibraryFolder\":\"reticles\",\"pages\":[{\"name\":\"Color\",\"backgroundColor\":" +
                        color + ",\"layers\":[{\"id\":\"default\"}]}]}");
    return mfd::JsonLoader {}.LoadDocument(pages).pages.front().backgroundColor;
}
}

TEST(JsonLoaderTests, ColorConversionsClampExtremeFiniteValuesBeforeRounding)
{
    TemporaryFolder workspace;
    std::filesystem::create_directory(workspace.Path() / "reticles");
    for (const std::string& color : {
            "[1e308,-1e308,0.5,1e308]",
            "\"rgba(1e308,-1e308,0.5,1e308)\"",
            "\"rgba(1e308%,-1e308%,50%,1e308%)\"",
            "{\"r\":1e308,\"g\":-1e308,\"b\":0.5,\"opacity\":1e308}"})
    {
        SCOPED_TRACE(color);
        const auto actual = LoadTestColor(workspace.Path(), color);
        EXPECT_EQ(actual.r, 255);
        EXPECT_EQ(actual.g, 0);
        EXPECT_EQ(actual.b, 128);
        EXPECT_EQ(actual.a, 255);
    }
    const auto boundaries = LoadTestColor(workspace.Path(), "[0,1,255,127.5]");
    EXPECT_EQ(boundaries.r, 0);
    EXPECT_EQ(boundaries.g, 255);
    EXPECT_EQ(boundaries.b, 255);
    EXPECT_EQ(boundaries.a, 128);
    EXPECT_EQ(LoadTestColor(workspace.Path(), "{\"opacity\":50}").a, 128);
    EXPECT_EQ(LoadTestColor(workspace.Path(), "{\"opacity\":-1e308}").a, 0);
}

TEST(JsonLoaderTests, RgbFunctionsRejectMalformedSuffixesParenthesesAndNonFiniteTokens)
{
    TemporaryFolder workspace;
    std::filesystem::create_directory(workspace.Path() / "reticles");
    for (const std::string& value : {"rgb(255,0,0)garbage", "rgb(255,0,0))", "rgb((255),0,0)",
                                   "rgb(255,0,0", "rgb(255,0)", "rgb(255,0,0,)", "rgba(255,0,0)",
                                   "rgb(255,,0)", "rgb(nan,0,0)", "rgba(0,0,0,inf)", "rgb(-inf,0,0)"})
    {
        SCOPED_TRACE(value);
        EXPECT_THROW(LoadTestColor(workspace.Path(), "\"" + value + "\""), std::exception);
    }
    EXPECT_EQ(LoadTestColor(workspace.Path(), "\" rgb(255,0,0)  \"").r, 255);
    EXPECT_EQ(LoadTestColor(workspace.Path(), "\"rgba(255,0,0,50%)\"").a, 128);
}
