/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */

/**
 * @file
 * @brief Unit tests covering the editor asset reference index service.
 */

#include "EditorAssetReferenceIndexService.h"
#include "internal/EditorAssetTreeScanBudget.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <system_error>
#include <vector>

#include <gtest/gtest.h>

namespace
{
class ScopedTempDir
{
public:
    ScopedTempDir()
    {
        const auto ticks = std::chrono::steady_clock::now().time_since_epoch().count();
        path_ = std::filesystem::temp_directory_path() /
                std::filesystem::path("mfd_asset_reference_index_tests_" + std::to_string(ticks));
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

void WriteTextFile(const std::filesystem::path& path, const std::string& content)
{
    std::filesystem::create_directories(path.parent_path());
    std::ofstream output(path);
    ASSERT_TRUE(output.is_open()) << path.string();
    output << content;
}

void TouchFile(const std::filesystem::path& path)
{
    WriteTextFile(path, "stub");
}

/** @brief Finds the scan error recorded for one file or folder, whatever its position in the sorted list. */
const editor::AssetScanError* FindScanError(const editor::AssetReferenceIndex& index, const std::filesystem::path& file)
{
    const std::filesystem::path normalizedFile = std::filesystem::absolute(file).lexically_normal();
    for (const editor::AssetScanError& error : index.errors)
    {
        if (error.file == normalizedFile)
        {
            return &error;
        }
    }

    return nullptr;
}

const editor::ReticleReference* FindReference(const editor::AssetReferenceIndex& index,
                                              const editor::ReticleReferenceKind kind,
                                              const std::filesystem::path& ownerFile,
                                              const std::string& reticleId = {},
                                              const std::string& templateId = {},
                                              const std::string& primitiveId = {})
{
    const std::filesystem::path normalizedOwnerFile = std::filesystem::absolute(ownerFile).lexically_normal();
    for (const auto& reference : index.reticles)
    {
        if (reference.kind == kind &&
            reference.ownerFile == normalizedOwnerFile &&
            reference.reticleId == reticleId &&
            reference.templateId == templateId &&
            reference.primitiveId == primitiveId)
        {
            return &reference;
        }
    }

    return nullptr;
}

const editor::MissingAssetReference* FindMissingAsset(const editor::AssetReferenceIndex& index,
                                                      const editor::MissingAssetKind kind,
                                                      const std::filesystem::path& ownerFile,
                                                      const std::filesystem::path& referencedPath = {},
                                                      const std::string& templateId = {})
{
    const std::filesystem::path normalizedOwnerFile = std::filesystem::absolute(ownerFile).lexically_normal();
    const std::filesystem::path normalizedReferencedPath =
        referencedPath.empty() ? std::filesystem::path {} : std::filesystem::absolute(referencedPath).lexically_normal();

    for (const auto& missing : index.missingAssets)
    {
        if (missing.kind == kind &&
            missing.ownerFile == normalizedOwnerFile &&
            missing.referencedPath == normalizedReferencedPath &&
            missing.templateId == templateId)
        {
            return &missing;
        }
    }

    return nullptr;
}
} // namespace

TEST(AssetReferenceIndexServiceTests, BuildIndexTracksWindowPagesTemplatesImagesAndWindowAssets)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetRoot = tempDir.Path() / "assets";
    const std::filesystem::path windowFile = assetRoot / "windows" / "demo.json";
    const std::filesystem::path pageFile = assetRoot / "pages" / "radar.json";
    const std::filesystem::path radarTemplateFile = assetRoot / "reticles" / "radar_track.json";
    const std::filesystem::path strobeTemplateFile = assetRoot / "reticles" / "strobe_cursor.json";
    const std::filesystem::path pageImageFile = assetRoot / "picture" / "page_badge.png";
    const std::filesystem::path templateImageFile = assetRoot / "picture" / "template_badge.png";
    const std::filesystem::path fontFile = assetRoot / "fonts" / "main.ttf";
    const std::filesystem::path iconFile = assetRoot / "branding" / "icon.png";

    WriteTextFile(windowFile,
                  R"({
  "title": "Demo",
  "reticleLibraryFolder": "../reticles",
  "fontFile": "../fonts/main.ttf",
  "iconFile": "../branding/icon.png",
  "pages": [
    "../pages/sub/../radar.json"
  ],
  "defaultPage": "Radar"
})");
    WriteTextFile(pageFile,
                  R"({
  "name": "Radar",
  "layers": [
    { "id": "default" }
  ],
  "dynamicReticleBindings": [
    { "templateId": "radar_track", "layerId": "default", "orderInLayer": 0 }
  ],
  "staticReticles": [
    {
      "id": "track_alpha",
      "template": "radar_track",
      "layerId": "default"
    },
    {
      "id": "inline_badge",
      "layerId": "default",
      "elements": [
        {
          "id": "page_picture",
          "type": "image",
          "file": "../picture/./page_badge.png"
        }
      ]
    }
  ],
  "strobe": {
    "id": "cursor",
    "template": "strobe_cursor"
  }
})");
    WriteTextFile(radarTemplateFile,
                  R"({
  "id": "radar_track",
  "elements": [
    {
      "id": "template_picture",
      "type": "image",
      "file": "../picture/template_badge.png"
    }
  ]
})");
    WriteTextFile(strobeTemplateFile, R"({"id":"strobe_cursor","elements":[]})");
    TouchFile(pageImageFile);
    TouchFile(templateImageFile);
    TouchFile(fontFile);
    TouchFile(iconFile);

    editor::AssetReferenceIndexService service;
    const editor::AssetReferenceIndex index = service.BuildIndex(editor::AssetReferenceIndexRequest {assetRoot});

    ASSERT_TRUE(index.errors.empty());
    ASSERT_EQ(index.pages.size(), 1U);
    EXPECT_EQ(index.pages[0].windowFile, std::filesystem::absolute(windowFile).lexically_normal());
    EXPECT_EQ(index.pages[0].pageFile, std::filesystem::absolute(pageFile).lexically_normal());
    EXPECT_EQ(index.pages[0].pageName, "Radar");
    EXPECT_TRUE(index.pages[0].defaultPage);

    const editor::ReticleReference* pageTemplateReference =
        FindReference(index, editor::ReticleReferenceKind::PageReticleTemplate, pageFile, "track_alpha", "radar_track");
    ASSERT_NE(pageTemplateReference, nullptr);
    EXPECT_EQ(pageTemplateReference->targetFile, std::filesystem::absolute(radarTemplateFile).lexically_normal());

    const editor::ReticleReference* strobeTemplateReference =
        FindReference(index, editor::ReticleReferenceKind::PageStrobeTemplate, pageFile, "cursor", "strobe_cursor");
    ASSERT_NE(strobeTemplateReference, nullptr);
    EXPECT_EQ(strobeTemplateReference->targetFile, std::filesystem::absolute(strobeTemplateFile).lexically_normal());

    const editor::ReticleReference* pageDynamicTemplateReference =
        FindReference(index, editor::ReticleReferenceKind::PageDynamicTemplate, pageFile, {}, "radar_track");
    ASSERT_NE(pageDynamicTemplateReference, nullptr);
    EXPECT_EQ(pageDynamicTemplateReference->targetFile, std::filesystem::absolute(radarTemplateFile).lexically_normal());

    const editor::ReticleReference* pageImageReference = FindReference(
        index, editor::ReticleReferenceKind::ReticleImageAsset, pageFile, "inline_badge", {}, "page_picture");
    ASSERT_NE(pageImageReference, nullptr);
    EXPECT_EQ(pageImageReference->targetFile, std::filesystem::absolute(pageImageFile).lexically_normal());

    const editor::ReticleReference* templateImageReference = FindReference(
        index, editor::ReticleReferenceKind::ReticleImageAsset, radarTemplateFile, "radar_track", "radar_track", "template_picture");
    ASSERT_NE(templateImageReference, nullptr);
    EXPECT_EQ(templateImageReference->targetFile, std::filesystem::absolute(templateImageFile).lexically_normal());

    const editor::ReticleReference* fontReference =
        FindReference(index, editor::ReticleReferenceKind::WindowFontAsset, windowFile);
    ASSERT_NE(fontReference, nullptr);
    EXPECT_EQ(fontReference->targetFile, std::filesystem::absolute(fontFile).lexically_normal());

    const editor::ReticleReference* iconReference =
        FindReference(index, editor::ReticleReferenceKind::WindowIconAsset, windowFile);
    ASSERT_NE(iconReference, nullptr);
    EXPECT_EQ(iconReference->targetFile, std::filesystem::absolute(iconFile).lexically_normal());

    EXPECT_TRUE(index.missingAssets.empty());
}

TEST(AssetReferenceIndexServiceTests, BuildIndexDetectsMissingPagesAndTemplates)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetRoot = tempDir.Path() / "assets";
    const std::filesystem::path windowFile = assetRoot / "windows" / "demo.json";
    const std::filesystem::path pageFile = assetRoot / "pages" / "radar.json";
    const std::filesystem::path missingPageFile = assetRoot / "pages" / "missing.json";

    WriteTextFile(windowFile,
                  R"({
  "reticleLibraryFolder": "../reticles",
  "pages": [
    "../pages/radar.json",
    "../pages/missing.json"
  ]
})");
    WriteTextFile(pageFile,
                  R"({
  "name": "Radar",
  "staticReticles": [
    {
      "id": "track_alpha",
      "template": "missing_template"
    }
  ]
})");

    editor::AssetReferenceIndexService service;
    const editor::AssetReferenceIndex index = service.BuildIndex(editor::AssetReferenceIndexRequest {assetRoot});

    EXPECT_NE(FindMissingAsset(index, editor::MissingAssetKind::PageFile, windowFile, missingPageFile), nullptr);

    const editor::MissingAssetReference* missingTemplate =
        FindMissingAsset(index, editor::MissingAssetKind::ReticleTemplate, pageFile, {}, "missing_template");
    ASSERT_NE(missingTemplate, nullptr);
    EXPECT_EQ(missingTemplate->reticleId, "track_alpha");
    EXPECT_EQ(missingTemplate->pageName, "Radar");
}

TEST(AssetReferenceIndexServiceTests, BuildIndexScansExecLikeAnyOtherFolder)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetRoot = tempDir.Path() / "assets";
    const std::filesystem::path liveWindowFile = assetRoot / "windows" / "live.json";
    const std::filesystem::path livePageFile = assetRoot / "pages" / "live.json";
    const std::filesystem::path execWindowFile = assetRoot / "_Exec" / "windows" / "staged.json";
    const std::filesystem::path execPageFile = assetRoot / "_Exec" / "pages" / "staged.json";

    WriteTextFile(liveWindowFile, R"({"pages":["../pages/live.json"]})");
    WriteTextFile(livePageFile, R"({"name":"Live","staticReticles":[]})");
    WriteTextFile(execWindowFile, R"({"pages":["../pages/staged.json"]})");
    WriteTextFile(execPageFile, R"({"name":"Staged","staticReticles":[]})");

    editor::AssetReferenceIndexService service;

    const editor::AssetReferenceIndex defaultIndex = service.BuildIndex(editor::AssetReferenceIndexRequest {assetRoot});
    ASSERT_EQ(defaultIndex.pages.size(), 2U);

    const editor::AssetReferenceIndex includeExecIndex = service.BuildIndex(editor::AssetReferenceIndexRequest {assetRoot});
    ASSERT_EQ(includeExecIndex.pages.size(), 2U);
}

TEST(AssetReferenceIndexServiceTests, BuildIndexReportsInvalidJsonWithoutCrashing)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetRoot = tempDir.Path() / "assets";
    const std::filesystem::path windowFile = assetRoot / "windows" / "demo.json";
    const std::filesystem::path validPageFile = assetRoot / "pages" / "valid.json";
    const std::filesystem::path invalidTemplateFile = assetRoot / "reticles" / "broken.json";

    WriteTextFile(windowFile, R"({"pages":["../pages/valid.json"]})");
    WriteTextFile(validPageFile, R"({"name":"Valid","staticReticles":[]})");
    WriteTextFile(invalidTemplateFile, R"({"id":"broken","elements":[})");

    editor::AssetReferenceIndexService service;
    const editor::AssetReferenceIndex index = service.BuildIndex(editor::AssetReferenceIndexRequest {assetRoot});

    ASSERT_EQ(index.pages.size(), 1U);
    ASSERT_FALSE(index.errors.empty());

    bool foundInvalidTemplateError = false;
    for (const auto& error : index.errors)
    {
        if (error.file == std::filesystem::absolute(invalidTemplateFile).lexically_normal())
        {
            foundInvalidTemplateError = true;
            break;
        }
    }

    EXPECT_TRUE(foundInvalidTemplateError);
}

namespace
{
/** Writes exact bytes: the mention probe works on file content, never on a decoded document. */
void WriteBinaryFile(const std::filesystem::path& path, const std::string& content)
{
    std::filesystem::create_directories(path.parent_path());
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    ASSERT_TRUE(output.is_open()) << path.string();
    output.write(content.data(), static_cast<std::streamsize>(content.size()));
}

/**
 * JSON unicode escape for one UTF-16 code unit given as four hexadecimal digits.
 * Assembled at run time: a compiler may translate such an escape written inside a raw string literal.
 */
std::string UnicodeEscape(const std::string& hexDigits)
{
    return std::string(1U, '\\') + "u" + hexDigits;
}
} // namespace

TEST(ScanErrorFileMayMentionTests, FindsPlainAndCaseVariantMentionsAndRejectsUnrelatedContent)
{
    ScopedTempDir tempDir;
    const std::filesystem::path file = tempDir.Path() / "broken.json";
    WriteBinaryFile(file, R"json({ "pages": ["../pages/Radar.JSON")json");

    EXPECT_TRUE(editor::ScanErrorFileMayMention(file, "radar.json"));
    EXPECT_FALSE(editor::ScanErrorFileMayMention(file, "engine.json"));
}

TEST(ScanErrorFileMayMentionTests, DecodesJsonEscapesBeforeSearching)
{
    ScopedTempDir tempDir;
    const std::filesystem::path unicodeFile = tempDir.Path() / "unicode.json";
    const std::filesystem::path upperHexFile = tempDir.Path() / "upper_hex.json";
    const std::filesystem::path solidusFile = tempDir.Path() / "solidus.json";

    WriteBinaryFile(unicodeFile, R"json({ "template": "tr)json" + UnicodeEscape("0061") + R"json(ck_box" )json");
    WriteBinaryFile(upperHexFile, R"json({ "template": "track)json" + UnicodeEscape("005F") + R"json(box" )json");
    WriteBinaryFile(solidusFile, R"json({ "pages": ["..\/pages\/radar.json")json");

    EXPECT_TRUE(editor::ScanErrorFileMayMention(unicodeFile, "track_box"));
    EXPECT_TRUE(editor::ScanErrorFileMayMention(upperHexFile, "track_box"));
    EXPECT_TRUE(editor::ScanErrorFileMayMention(solidusFile, "pages/radar.json"));
    EXPECT_FALSE(editor::ScanErrorFileMayMention(unicodeFile, "threat_box"));
}

TEST(ScanErrorFileMayMentionTests, DecodesEscapedNonAsciiCharactersAndSurrogatePairs)
{
    ScopedTempDir tempDir;
    const std::filesystem::path accentFile = tempDir.Path() / "accent.json";
    const std::filesystem::path surrogateFile = tempDir.Path() / "surrogate.json";
    const std::string accentedId = "rep\xC3\xA8re";            // U+00E8 in UTF-8
    const std::string emojiId = "cible_\xF0\x9F\x8E\xAF";       // U+1F3AF in UTF-8

    WriteBinaryFile(accentFile, R"json({ "template": "rep)json" + UnicodeEscape("00e8") + R"json(re" )json");
    WriteBinaryFile(surrogateFile,
                    R"json({ "template": "cible_)json" + UnicodeEscape("d83c") + UnicodeEscape("dfaf") + R"json(" )json");

    EXPECT_TRUE(editor::ScanErrorFileMayMention(accentFile, accentedId));
    EXPECT_TRUE(editor::ScanErrorFileMayMention(surrogateFile, emojiId));
}

TEST(ScanErrorFileMayMentionTests, StaysConservativeWhenTheContentCannotBeDecodedReliably)
{
    ScopedTempDir tempDir;
    const std::filesystem::path truncatedEscapeFile = tempDir.Path() / "truncated_escape.json";
    const std::filesystem::path utf16File = tempDir.Path() / "utf16.json";
    const std::filesystem::path loneSurrogateFile = tempDir.Path() / "lone_surrogate.json";

    WriteBinaryFile(truncatedEscapeFile, R"json({ "template": "tr)json" + std::string(1U, '\\') + "u00");
    WriteBinaryFile(utf16File, std::string("{\0 \0\"\0t\0", 8U));
    WriteBinaryFile(loneSurrogateFile, R"json({ "template": "x)json" + UnicodeEscape("d83c") + R"json(y" )json");

    EXPECT_TRUE(editor::ScanErrorFileMayMention(truncatedEscapeFile, "track_box"));
    EXPECT_TRUE(editor::ScanErrorFileMayMention(utf16File, "track_box"));
    EXPECT_TRUE(editor::ScanErrorFileMayMention(loneSurrogateFile, "track_box"));
}

TEST(ScanErrorFileMayMentionTests, NonAsciiTokenIsOnlyDismissedByPureAsciiContent)
{
    ScopedTempDir tempDir;
    const std::filesystem::path asciiFile = tempDir.Path() / "ascii.json";
    const std::filesystem::path otherAccentFile = tempDir.Path() / "other_accent.json";
    const std::string accentedFileName = "rep\xC3\xA8re.json"; // lower-case U+00E8

    WriteBinaryFile(asciiFile, R"json({ "pages": ["../pages/engine.json")json");
    // Upper-case U+00C8: a case-insensitive file system resolves it to the same file.
    WriteBinaryFile(otherAccentFile, std::string(R"json({ "pages": ["../pages/REP)json") + "\xC3\x88" + R"json(RE.json")json");

    EXPECT_FALSE(editor::ScanErrorFileMayMention(asciiFile, accentedFileName));
    EXPECT_TRUE(editor::ScanErrorFileMayMention(otherAccentFile, accentedFileName));
}

TEST(ScanErrorFileMayMentionTests, MissingFileAndEmptyTokenAreReportedAsPossiblyRelated)
{
    ScopedTempDir tempDir;
    const std::filesystem::path file = tempDir.Path() / "present.json";
    WriteBinaryFile(file, "{}");

    EXPECT_TRUE(editor::ScanErrorFileMayMention(tempDir.Path() / "absent.json", "radar.json"));
    EXPECT_TRUE(editor::ScanErrorFileMayMention(file, ""));
}

TEST(ScanErrorFileMayMentionTests, ProbeTellsAProvenMentionFromContentThatCannotBeJudged)
{
    ScopedTempDir tempDir;
    const std::filesystem::path readableFile = tempDir.Path() / "broken.json";
    const std::filesystem::path binaryFile = tempDir.Path() / "binary.json";
    WriteBinaryFile(readableFile, R"json({ "pages": ["../pages/Radar.JSON")json");
    WriteBinaryFile(binaryFile, std::string("{ \"pages\": [") + std::string(1U, '\0') + "radar.json");

    EXPECT_EQ(editor::ProbeScanErrorFile(readableFile, "radar.json"), editor::ScanErrorMention::Present);
    EXPECT_EQ(editor::ProbeScanErrorFile(readableFile, "engine.json"), editor::ScanErrorMention::Absent);
    // Nothing below was found in a file: the name may be there, which a refusal must not state as a fact.
    EXPECT_EQ(editor::ProbeScanErrorFile(binaryFile, "radar.json"), editor::ScanErrorMention::Unknown);
    EXPECT_EQ(editor::ProbeScanErrorFile(tempDir.Path(), "radar.json"), editor::ScanErrorMention::Unknown);
    EXPECT_EQ(editor::ProbeScanErrorFile(tempDir.Path() / "absent.json", "radar.json"),
              editor::ScanErrorMention::Unknown);
    EXPECT_EQ(editor::ProbeScanErrorFile(readableFile, ""), editor::ScanErrorMention::Unknown);
}

TEST(AssetReferenceIndexServiceTests, BuildIndexReportsWindowWhosePageListIsNotAnArray)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetRoot = tempDir.Path() / "assets";
    const std::filesystem::path windowFile = assetRoot / "windows" / "malformed.json";

    WriteTextFile(windowFile, R"({"title":"Malformed","pages":{"first":"../pages/radar.json"}})");

    editor::AssetReferenceIndexService service;
    const editor::AssetReferenceIndex index = service.BuildIndex(editor::AssetReferenceIndexRequest {assetRoot});

    ASSERT_EQ(index.errors.size(), 1U);
    EXPECT_EQ(index.errors.front().file, std::filesystem::absolute(windowFile).lexically_normal());
    EXPECT_EQ(index.errors.front().impact, editor::AssetScanErrorImpact::ReferencesMayBeIncomplete);
}

TEST(AssetReferenceIndexServiceTests, BuildIndexAttributesWronglyTypedReticleFieldsToTheirFile)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetRoot = tempDir.Path() / "assets";
    const std::filesystem::path pageFile = assetRoot / "pages" / "typed.json";
    const std::filesystem::path validPageFile = assetRoot / "pages" / "valid.json";
    const std::filesystem::path templateFile = assetRoot / "reticles" / "track_box.json";

    // A numeric reticle id cannot be read as a string: the scan of this page stops there.
    WriteTextFile(pageFile, R"({"name":"Typed","staticReticles":[{"id":5,"template":"track_box"}]})");
    WriteTextFile(validPageFile, R"({"name":"Valid","staticReticles":[{"id":"track","template":"track_box"}]})");
    WriteTextFile(templateFile, R"({"id":"track_box","elements":[]})");

    editor::AssetReferenceIndexService service;
    editor::AssetReferenceIndex index;
    ASSERT_NO_THROW(index = service.BuildIndex(editor::AssetReferenceIndexRequest {assetRoot}));

    ASSERT_EQ(index.errors.size(), 1U);
    EXPECT_EQ(index.errors.front().file, std::filesystem::absolute(pageFile).lexically_normal());
    EXPECT_EQ(index.errors.front().impact, editor::AssetScanErrorImpact::ReferencesMayBeIncomplete);
    EXPECT_NE(FindReference(index, editor::ReticleReferenceKind::PageReticleTemplate, validPageFile, "track", "track_box"),
              nullptr);
}

TEST(AssetTreeScanMeterTests, EntryBudgetAdmitsExactlyItsCountThenRefusesForGood)
{
    editor::internal::AssetTreeScanBudget budget;
    budget.maxEntries = 3U;
    editor::internal::AssetTreeScanMeter meter(budget);

    EXPECT_TRUE(meter.VisitEntry());
    EXPECT_TRUE(meter.VisitEntry());
    EXPECT_TRUE(meter.VisitEntry());
    EXPECT_FALSE(meter.VisitEntry());
    EXPECT_FALSE(meter.VisitEntry());

    budget.maxEntries = 0U;
    editor::internal::AssetTreeScanMeter empty(budget);
    EXPECT_FALSE(empty.VisitEntry()) << "a zero budget must stop the scan, not disable the bound";
}

TEST(AssetTreeScanMeterTests, JsonIsAdmittedUpToThePerFileAndTotalBudgets)
{
    using editor::internal::JsonScanVerdict;
    editor::internal::AssetTreeScanBudget budget;
    budget.maxJsonFileBytes = 100U;
    budget.maxJsonBytes = 250U;
    editor::internal::AssetTreeScanMeter meter(budget);

    EXPECT_EQ(meter.AdmitJson(100U), JsonScanVerdict::Parse) << "the per-file bound is inclusive";
    EXPECT_EQ(meter.AdmitJson(101U), JsonScanVerdict::SkipFile);
    EXPECT_EQ(meter.AdmitJson(100U), JsonScanVerdict::Parse) << "a refused file must not consume the total";
    EXPECT_EQ(meter.AdmitJson(51U), JsonScanVerdict::StopScan);
    EXPECT_EQ(meter.AdmitJson(50U), JsonScanVerdict::Parse) << "the total bound is inclusive";
    EXPECT_EQ(meter.AdmitJson(1U), JsonScanVerdict::StopScan);
    EXPECT_EQ(meter.AdmitJson(0U), JsonScanVerdict::Parse);
    EXPECT_EQ(meter.AdmitJson(std::numeric_limits<std::uintmax_t>::max()), JsonScanVerdict::SkipFile);
}

TEST(AssetTreeScanMeterTests, DefaultBudgetStopsExactlyAtTheDocumentedBounds)
{
    using editor::internal::JsonScanVerdict;
    // The handbook (editor.md, "Rename and extraction") and the Doxygen of
    // AssetReferenceIndexService::BuildIndex quote these three numbers, and they decide which projects a
    // global rename or a page import refuses. Changing one is a behaviour change: update both texts and
    // these expectations in the same commit.
    constexpr std::uintmax_t kMebibyte = 1024U * 1024U;
    EXPECT_EQ(editor::internal::kMaxScannedTreeEntries, 20'000U);
    EXPECT_EQ(editor::internal::kMaxScannedJsonFileBytes, 16U * kMebibyte);
    EXPECT_EQ(editor::internal::kMaxScannedJsonBytes, 64U * kMebibyte);

    // N and N + 1 on the budget the services really use.
    editor::internal::AssetTreeScanMeter meter(editor::internal::AssetTreeScanBudget {});
    for (std::size_t entry = 0U; entry < 20'000U; ++entry)
    {
        ASSERT_TRUE(meter.VisitEntry()) << "entry " << entry + 1U << " is within the budget";
    }
    EXPECT_FALSE(meter.VisitEntry()) << "entry 20,001 stops the scan";

    EXPECT_EQ(meter.AdmitJson(16U * kMebibyte + 1U), JsonScanVerdict::SkipFile);
    for (int file = 0; file < 4; ++file)
    {
        EXPECT_EQ(meter.AdmitJson(16U * kMebibyte), JsonScanVerdict::Parse) << "file " << file + 1;
    }
    EXPECT_EQ(meter.AdmitJson(1U), JsonScanVerdict::StopScan) << "64 MiB and one byte stop the scan";
}

TEST(StoppedScanErrorTests, AScanStoppedByABudgetIsReportedWithTheMessageRecordedOnItsRoot)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetRoot = tempDir.Path() / "assets";
    const std::string pageJson = R"({"name":"Page","staticReticles":[]})";
    constexpr std::size_t kPageCount = 6U;
    for (std::size_t page = 0U; page < kPageCount; ++page)
    {
        WriteTextFile(assetRoot / ("page_" + std::to_string(page) + ".json"), pageJson);
    }
    const editor::AssetReferenceIndexRequest request {assetRoot};

    editor::internal::AssetTreeScanBudget entryBudget;
    entryBudget.maxEntries = kPageCount - 1U;
    const editor::AssetReferenceIndex stoppedByEntries = editor::internal::BuildAssetReferenceIndex(request, entryBudget);
    const editor::AssetScanError* entryStop = editor::internal::FindStoppedScanError(stoppedByEntries, assetRoot);
    ASSERT_NE(entryStop, nullptr) << "one file was not visited: the index is not the whole tree";
    EXPECT_EQ(entryStop->message, editor::internal::StoppedScanMessage(entryBudget));

    editor::internal::AssetTreeScanBudget byteBudget;
    byteBudget.maxJsonBytes = pageJson.size();
    const editor::AssetReferenceIndex stoppedByBytes = editor::internal::BuildAssetReferenceIndex(request, byteBudget);
    const editor::AssetScanError* byteStop = editor::internal::FindStoppedScanError(stoppedByBytes, assetRoot);
    ASSERT_NE(byteStop, nullptr);
    EXPECT_EQ(byteStop->message, editor::internal::StoppedScanMessage(byteBudget));

    EXPECT_EQ(editor::internal::FindStoppedScanError(stoppedByEntries, tempDir.Path()), nullptr)
        << "an error on the scanned root says nothing about another folder";
}

TEST(StoppedScanErrorTests, ATreeThatExactlyFitsItsBudgetIsNotAStoppedScan)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetRoot = tempDir.Path() / "assets";
    const std::string pageJson = R"({"name":"Page","staticReticles":[]})";
    constexpr std::size_t kPageCount = 4U;
    for (std::size_t page = 0U; page < kPageCount; ++page)
    {
        WriteTextFile(assetRoot / ("page_" + std::to_string(page) + ".json"), pageJson);
    }
    editor::internal::AssetTreeScanBudget budget;
    budget.maxEntries = kPageCount;
    budget.maxJsonBytes = kPageCount * pageJson.size();

    const editor::AssetReferenceIndex index =
        editor::internal::BuildAssetReferenceIndex(editor::AssetReferenceIndexRequest {assetRoot}, budget);

    EXPECT_EQ(editor::internal::FindStoppedScanError(index, assetRoot), nullptr);
}

TEST(StoppedScanErrorTests, AnOversizedFileAloneIsNotAStoppedScan)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetRoot = tempDir.Path() / "assets";
    const std::filesystem::path oversizedFile = assetRoot / "data" / "oversized.json";
    const std::string pageJson = R"({"name":"Page","staticReticles":[]})";
    WriteTextFile(assetRoot / "pages" / "page.json", pageJson);
    WriteTextFile(oversizedFile, pageJson + std::string(64U, ' '));
    editor::internal::AssetTreeScanBudget budget;
    budget.maxJsonFileBytes = pageJson.size();

    const editor::AssetReferenceIndex index =
        editor::internal::BuildAssetReferenceIndex(editor::AssetReferenceIndexRequest {assetRoot}, budget);

    ASSERT_NE(FindScanError(index, oversizedFile), nullptr) << "the fixture must produce the per-file error";
    EXPECT_EQ(editor::internal::FindStoppedScanError(index, assetRoot), nullptr)
        << "the walk went on after the skipped file: every other file was visited";
}

TEST(StoppedScanErrorTests, ARootThatCannotBeWalkedIsAStoppedScan)
{
    ScopedTempDir tempDir;
    const std::filesystem::path missingRoot = tempDir.Path() / "not_created";

    const editor::AssetReferenceIndex index = editor::internal::BuildAssetReferenceIndex(
        editor::AssetReferenceIndexRequest {missingRoot}, editor::internal::AssetTreeScanBudget {});

    EXPECT_NE(editor::internal::FindStoppedScanError(index, missingRoot), nullptr)
        << "nothing was read: no reference may be taken as absent";
}

TEST(AssetReferenceIndexServiceTests, OversizedJsonIsReportedInsteadOfBeingParsed)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetRoot = tempDir.Path() / "assets";
    const std::filesystem::path oversizedWindow = assetRoot / "windows" / "oversized.json";
    const std::filesystem::path smallWindow = assetRoot / "windows" / "small.json";
    const std::filesystem::path pageFile = assetRoot / "pages" / "radar.json";
    const std::string windowJson = R"({"title":"W","pages":["../pages/radar.json"]})";
    constexpr std::size_t kFileBudgetBytes = 64U;
    editor::internal::AssetTreeScanBudget budget;
    budget.maxJsonFileBytes = kFileBudgetBytes;

    // Valid JSON padded with whitespace: parsing it would succeed and list the page.
    ASSERT_LE(windowJson.size(), kFileBudgetBytes) << "the unpadded window must fit the budget";
    WriteTextFile(oversizedWindow, windowJson + std::string(kFileBudgetBytes, ' '));
    WriteTextFile(smallWindow, windowJson);
    WriteTextFile(pageFile, R"({"name":"Radar","staticReticles":[]})");

    const editor::AssetReferenceIndex index =
        editor::internal::BuildAssetReferenceIndex(editor::AssetReferenceIndexRequest {assetRoot}, budget);

    const editor::AssetScanError* error = FindScanError(index, oversizedWindow);
    ASSERT_NE(error, nullptr) << "the oversized file was parsed or silently skipped";
    EXPECT_EQ(error->impact, editor::AssetScanErrorImpact::ReferencesMayBeIncomplete);
    EXPECT_EQ(error->message, editor::internal::OversizedJsonScanMessage(budget));
    ASSERT_EQ(index.pages.size(), 1U) << "only the window within the budget may contribute references";
    EXPECT_EQ(index.pages.front().windowFile, std::filesystem::absolute(smallWindow).lexically_normal());
    EXPECT_EQ(index.errors.size(), 1U) << "the rest of the tree is still scanned";
}

TEST(AssetReferenceIndexServiceTests, TreeAboveTheEntryBudgetYieldsAnIncompleteScanError)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetRoot = tempDir.Path() / "assets";
    constexpr std::size_t kPageCount = 12U;
    for (std::size_t page = 0U; page < kPageCount; ++page)
    {
        WriteTextFile(assetRoot / ("page_" + std::to_string(page) + ".json"),
                      R"({"name":"P)" + std::to_string(page) +
                          R"(","staticReticles":[{"id":"r","template":"missing"}]})");
    }
    editor::internal::AssetTreeScanBudget budget;
    budget.maxEntries = 5U;

    const editor::AssetReferenceIndex index =
        editor::internal::BuildAssetReferenceIndex(editor::AssetReferenceIndexRequest {assetRoot}, budget);

    const editor::AssetScanError* error = FindScanError(index, assetRoot);
    ASSERT_NE(error, nullptr) << "a truncated scan must say that references may be missing";
    EXPECT_EQ(error->impact, editor::AssetScanErrorImpact::ReferencesMayBeIncomplete);
    EXPECT_EQ(error->message, editor::internal::StoppedScanMessage(budget));
    // One missing-template entry per parsed page: the scan read no more files than its budget.
    EXPECT_EQ(index.missingAssets.size(), budget.maxEntries);

    budget.maxEntries = 0U;
    const editor::AssetReferenceIndex unread =
        editor::internal::BuildAssetReferenceIndex(editor::AssetReferenceIndexRequest {assetRoot}, budget);
    EXPECT_NE(FindScanError(unread, assetRoot), nullptr);
    EXPECT_TRUE(unread.missingAssets.empty());

    budget.maxEntries = kPageCount;
    const editor::AssetReferenceIndex complete =
        editor::internal::BuildAssetReferenceIndex(editor::AssetReferenceIndexRequest {assetRoot}, budget);
    EXPECT_TRUE(complete.errors.empty()) << "a tree that exactly fits its budget is scanned completely";
    EXPECT_EQ(complete.missingAssets.size(), kPageCount);
}

TEST(AssetReferenceIndexServiceTests, TotalJsonBudgetStopsTheScanWithAnIncompleteScanError)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetRoot = tempDir.Path() / "assets";
    const std::string pageJson = R"({"name":"Page","staticReticles":[{"id":"r","template":"missing"}]})";
    constexpr std::size_t kPageCount = 6U;
    for (std::size_t page = 0U; page < kPageCount; ++page)
    {
        WriteTextFile(assetRoot / ("page_" + std::to_string(page) + ".json"), pageJson);
    }
    editor::internal::AssetTreeScanBudget budget;
    budget.maxJsonBytes = 2U * pageJson.size() + 1U;

    const editor::AssetReferenceIndex index =
        editor::internal::BuildAssetReferenceIndex(editor::AssetReferenceIndexRequest {assetRoot}, budget);

    const editor::AssetScanError* error = FindScanError(index, assetRoot);
    ASSERT_NE(error, nullptr);
    EXPECT_EQ(error->impact, editor::AssetScanErrorImpact::ReferencesMayBeIncomplete);
    EXPECT_EQ(error->message, editor::internal::StoppedScanMessage(budget));
    EXPECT_EQ(index.missingAssets.size(), 2U) << "two pages fit the total budget, the third stops the scan";
}

// ST-01, ST-02, ST-13: every part of the tree that the walk does not read is reported, and only that.

namespace
{
/**
 * @brief Creates a symbolic link to a folder.
 * @return `false` when the platform refuses it (Windows without the symbolic link privilege): the caller skips.
 */
bool CreateFolderLink(const std::filesystem::path& target, const std::filesystem::path& link)
{
    std::error_code error;
    std::filesystem::create_directory_symlink(target, link, error);
    return !error;
}

/**
 * @brief Creates a symbolic link to a file, which may not exist.
 * @return `false` when the platform refuses it: the caller skips.
 */
bool CreateFileLink(const std::filesystem::path& target, const std::filesystem::path& link)
{
    std::error_code error;
    std::filesystem::create_symlink(target, link, error);
    return !error;
}

/** @brief Says whether @p text contains @p part. */
bool Contains(const std::string& text, const std::string& part)
{
    return text.find(part) != std::string::npos;
}
} // namespace

TEST(AssetTreeWalkTests, WindowBehindAFolderLinkIsReportedAsNotScanned)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetRoot = tempDir.Path() / "assets";
    const std::filesystem::path outsideFolder = tempDir.Path() / "outside";
    WriteTextFile(assetRoot / "windows" / "current.json", R"({"pages":["../pages/radar.json"]})");
    WriteTextFile(assetRoot / "pages" / "radar.json", R"({"name":"Radar","staticReticles":[]})");
    WriteTextFile(outsideFolder / "other.json", R"({"pages":["../assets/pages/radar.json"]})");
    const std::filesystem::path link = assetRoot / "linked";
    if (!CreateFolderLink(outsideFolder, link))
    {
        GTEST_SKIP() << "symbolic links to folders cannot be created here";
    }

    const editor::AssetReferenceIndex index = editor::internal::BuildAssetReferenceIndex(
        editor::AssetReferenceIndexRequest {assetRoot}, editor::internal::AssetTreeScanBudget {});

    const editor::AssetScanError* notScanned = editor::internal::FindStoppedScanError(index, assetRoot);
    ASSERT_NE(notScanned, nullptr) << "the window behind the link was neither scanned nor reported";
    EXPECT_TRUE(Contains(notScanned->message, std::filesystem::absolute(link).lexically_normal().string()))
        << notScanned->message;
    EXPECT_EQ(index.pages.size(), 1U) << "the link is not followed: only the window inside the tree is indexed";
}

TEST(AssetTreeWalkTests, FolderLinkToAnAncestorEndsWithoutRevisitingTheTree)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetRoot = tempDir.Path() / "assets";
    WriteTextFile(assetRoot / "windows" / "current.json", R"({"pages":["../pages/radar.json"]})");
    WriteTextFile(assetRoot / "pages" / "radar.json", R"({"name":"Radar","staticReticles":[]})");
    const std::filesystem::path loop = assetRoot / "windows" / "up";
    if (!CreateFolderLink(assetRoot, loop))
    {
        GTEST_SKIP() << "symbolic links to folders cannot be created here";
    }

    const editor::AssetReferenceIndex index = editor::internal::BuildAssetReferenceIndex(
        editor::AssetReferenceIndexRequest {assetRoot}, editor::internal::AssetTreeScanBudget {});

    const editor::AssetScanError* notScanned = editor::internal::FindStoppedScanError(index, assetRoot);
    ASSERT_NE(notScanned, nullptr) << "the link was skipped without a word";
    EXPECT_TRUE(Contains(notScanned->message, std::filesystem::absolute(loop).lexically_normal().string()))
        << notScanned->message;
    EXPECT_NE(notScanned->message, editor::internal::StoppedScanMessage(editor::internal::AssetTreeScanBudget {}))
        << "the loop must not be walked until the entry budget runs out";
    EXPECT_EQ(index.pages.size(), 1U) << "the window is indexed once";
}

TEST(AssetTreeWalkTests, DanglingJsonLinkIsReportedOnTheLinkWithItsMissingTarget)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetRoot = tempDir.Path() / "assets";
    WriteTextFile(assetRoot / "windows" / "current.json", R"({"pages":["../pages/radar.json"]})");
    WriteTextFile(assetRoot / "pages" / "radar.json", R"({"name":"Radar","staticReticles":[]})");
    const std::filesystem::path danglingJson = assetRoot / "windows" / "dangling.json";
    const std::filesystem::path danglingText = assetRoot / "notes.txt";
    if (!CreateFileLink("gone.json", danglingJson) || !CreateFileLink("gone.txt", danglingText))
    {
        GTEST_SKIP() << "symbolic links cannot be created here";
    }

    const editor::AssetReferenceIndex index = editor::internal::BuildAssetReferenceIndex(
        editor::AssetReferenceIndexRequest {assetRoot}, editor::internal::AssetTreeScanBudget {});

    const editor::AssetScanError* error = FindScanError(index, danglingJson);
    ASSERT_NE(error, nullptr) << "a JSON name whose file cannot be read may be a window";
    EXPECT_EQ(error->impact, editor::AssetScanErrorImpact::ReferencesMayBeIncomplete);
    EXPECT_TRUE(Contains(error->message, "Symbolic link to a missing target 'gone.json'")) << error->message;
    EXPECT_EQ(FindScanError(index, danglingText), nullptr) << "a name the scan never reads is not an error";
    EXPECT_EQ(editor::internal::FindStoppedScanError(index, assetRoot), nullptr)
        << "the walk itself went through the whole tree";
    EXPECT_EQ(index.errors.size(), 1U);
}

namespace
{
/**
 * @brief Reads folders from the disk, except the first folder below the root, whose read fails after a given
 * number of entries.
 * @note Stands for a folder without read permission or a share that drops during the read, which a test
 * running as root cannot produce with `chmod`. Failing the first folder read leaves every other folder to be
 * read after the failure, whatever order the file system lists them in.
 */
class FolderReaderFailingOnTheFirstFolder final : public editor::internal::AssetTreeFolderReader
{
public:
    /**
     * @param root Root of the walk; read from the disk, unless @p failRoot.
     * @param entriesBeforeFailure Entries returned before the failure.
     * @param failedFolder Receives the folder whose read failed.
     * @param failRoot Fails the root itself instead of the first folder below it.
     */
    FolderReaderFailingOnTheFirstFolder(const std::filesystem::path& root,
                                        const std::size_t entriesBeforeFailure,
                                        std::filesystem::path& failedFolder,
                                        const bool failRoot = false)
        : root_(std::filesystem::absolute(root).lexically_normal()),
          entriesBeforeFailure_(entriesBeforeFailure),
          failedFolder_(failedFolder),
          failRoot_(failRoot)
    {
    }

    [[nodiscard]] editor::internal::AssetTreeFolderRead ReadFolder(
        const std::filesystem::path& folder,
        const std::size_t maxEntries,
        std::vector<std::filesystem::directory_entry>& entries) const override
    {
        const bool isRoot = std::filesystem::absolute(folder).lexically_normal() == root_;
        if (!failedFolder_.empty() || isRoot != failRoot_)
        {
            return disk_.ReadFolder(folder, maxEntries, entries);
        }

        failedFolder_ = std::filesystem::absolute(folder).lexically_normal();
        editor::internal::AssetTreeFolderRead read =
            disk_.ReadFolder(folder, (std::min)(maxEntries, entriesBeforeFailure_), entries);
        read.truncated = false;
        read.error = std::make_error_code(std::errc::permission_denied);
        return read;
    }

private:
    editor::internal::FileSystemFolderReader disk_;
    std::filesystem::path root_;
    std::size_t entriesBeforeFailure_;
    std::filesystem::path& failedFolder_;
    bool failRoot_;
};

/** @brief Page `radar.json` at the root and three folders holding two windows each that list it. */
std::filesystem::path WriteThreeWindowFolders(const std::filesystem::path& base)
{
    const std::filesystem::path assetRoot = base / "assets";
    WriteTextFile(assetRoot / "radar.json", R"({"name":"Radar","staticReticles":[]})");
    for (const char* folder : {"a", "b", "c"})
    {
        for (const char* window : {"w1.json", "w2.json"})
        {
            WriteTextFile(assetRoot / folder / window, R"({"pages":["../radar.json"]})");
        }
    }
    return assetRoot;
}

/** @brief Text of the injected read failure. */
std::string PermissionDeniedText()
{
    return std::make_error_code(std::errc::permission_denied).message();
}
} // namespace

TEST(AssetTreeWalkTests, FolderThatCannotBeReadMakesTheScanIncompleteAndTheWalkGoesOn)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetRoot = WriteThreeWindowFolders(tempDir.Path());
    std::filesystem::path failedFolder;
    const FolderReaderFailingOnTheFirstFolder reader(assetRoot, 0U, failedFolder);

    const editor::AssetReferenceIndex index = editor::internal::BuildAssetReferenceIndex(
        editor::AssetReferenceIndexRequest {assetRoot}, editor::internal::AssetTreeScanBudget {}, reader);

    ASSERT_FALSE(failedFolder.empty()) << "the fixture must fail one folder";
    const editor::AssetScanError* notScanned = editor::internal::FindStoppedScanError(index, assetRoot);
    ASSERT_NE(notScanned, nullptr) << "the windows of the unreadable folder were skipped without a word";
    EXPECT_EQ(notScanned->message,
              "The folder '" + failedFolder.string() + "' could not be read, so the files in it were not scanned: " +
                  PermissionDeniedText());
    EXPECT_EQ(index.pages.size(), 4U) << "the two other folders, read after the failure, are still scanned";
}

TEST(AssetTreeWalkTests, FolderReadInPartMakesTheScanIncompleteAndKeepsWhatWasRead)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetRoot = WriteThreeWindowFolders(tempDir.Path());
    std::filesystem::path failedFolder;
    const FolderReaderFailingOnTheFirstFolder reader(assetRoot, 1U, failedFolder);

    const editor::AssetReferenceIndex index = editor::internal::BuildAssetReferenceIndex(
        editor::AssetReferenceIndexRequest {assetRoot}, editor::internal::AssetTreeScanBudget {}, reader);

    ASSERT_FALSE(failedFolder.empty()) << "the fixture must fail one folder";
    const editor::AssetScanError* notScanned = editor::internal::FindStoppedScanError(index, assetRoot);
    ASSERT_NE(notScanned, nullptr) << "an iteration error in the middle of a folder ended its read silently";
    EXPECT_EQ(notScanned->message,
              "The folder '" + failedFolder.string() +
                  "' could only be read in part, so some of the files in it were not scanned: " + PermissionDeniedText());
    EXPECT_EQ(index.pages.size(), 5U) << "the window read before the failure and the other folders are scanned";
}

TEST(AssetTreeWalkTests, RootThatCannotBeReadIsAStoppedScan)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetRoot = WriteThreeWindowFolders(tempDir.Path());
    std::filesystem::path failedFolder;
    const FolderReaderFailingOnTheFirstFolder reader(assetRoot, 0U, failedFolder, true);

    const editor::AssetReferenceIndex index = editor::internal::BuildAssetReferenceIndex(
        editor::AssetReferenceIndexRequest {assetRoot}, editor::internal::AssetTreeScanBudget {}, reader);

    const editor::AssetScanError* notScanned = editor::internal::FindStoppedScanError(index, assetRoot);
    ASSERT_NE(notScanned, nullptr);
    EXPECT_EQ(notScanned->message, "Unable to enumerate asset root: " + PermissionDeniedText());
    EXPECT_TRUE(index.pages.empty());
}

TEST(AssetTreeWalkTests, ReaderIsNeverAskedForMoreEntriesThanTheBudgetLeaves)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetRoot = WriteThreeWindowFolders(tempDir.Path());
    // 3 folders and 7 files: the walk stops inside the tree, and says so, at every budget below 10.
    for (std::size_t maxEntries = 0U; maxEntries < 10U; ++maxEntries)
    {
        editor::internal::AssetTreeScanMeter meter(editor::internal::AssetTreeScanBudget {maxEntries, 1024U, 1024U});
        const editor::internal::AssetTreeJsonListing listing =
            editor::internal::ListAssetTreeJsonFiles(assetRoot, meter, editor::internal::FileSystemFolderReader {});
        EXPECT_TRUE(listing.stopped) << maxEntries;
        EXPECT_EQ(meter.RemainingEntries(), 0U) << maxEntries;
    }

    editor::internal::AssetTreeScanMeter exact(editor::internal::AssetTreeScanBudget {10U, 1024U, 1024U});
    const editor::internal::AssetTreeJsonListing complete =
        editor::internal::ListAssetTreeJsonFiles(assetRoot, exact, editor::internal::FileSystemFolderReader {});
    EXPECT_FALSE(complete.stopped);
    EXPECT_TRUE(complete.errors.empty());
    EXPECT_EQ(complete.files.size(), 7U);
}
