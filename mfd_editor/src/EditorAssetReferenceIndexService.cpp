/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
#include "EditorAssetReferenceIndexService.h"
#include "internal/EditorAssetTreeScanBudget.h"
#include "mfd/apilevel1/widgets/WidgetJson.h"

/**
 * @file
 * @brief Implementation of the editor asset reference scanner.
 */

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <fstream>
#include <optional>
#include <string>
#include <system_error>
#include <tuple>
#include <unordered_map>
#include <utility>

#include <nlohmann/json.hpp>

#include "mfd/model/PageName.h"

namespace editor
{
namespace
{
using json = nlohmann::json;

enum class ParsedAssetKind
{
    Unknown,
    Window,
    Page,
    TemplateAsset,
    WidgetAsset
};

struct ParsedAssetFile
{
    std::filesystem::path file;
    ParsedAssetKind kind = ParsedAssetKind::Unknown;
    json document;
    std::string pageName;
    std::string templateId;
};

std::string Lowercase(std::string_view value)
{
    std::string lowered;
    lowered.reserve(value.size());

    for (const char character : value)
    {
        lowered.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(character))));
    }

    return lowered;
}

std::filesystem::path NormalizePath(std::filesystem::path path)
{
    if (path.empty())
    {
        return {};
    }

    std::error_code error;
    if (!path.is_absolute())
    {
        path = std::filesystem::absolute(path, error);
        if (error)
        {
            error.clear();
        }
    }

    return path.lexically_normal();
}

std::filesystem::path ResolvePath(const std::filesystem::path& baseFolder, const std::filesystem::path& candidate)
{
    if (candidate.empty())
    {
        return {};
    }

    if (candidate.is_absolute())
    {
        return NormalizePath(candidate);
    }

    return NormalizePath(baseFolder / candidate);
}

bool PathExists(const std::filesystem::path& path) noexcept
{
    if (path.empty())
    {
        return false;
    }

    std::error_code error;
    return std::filesystem::exists(path, error);
}

bool HasJsonExtension(const std::filesystem::path& path)
{
    return Lowercase(path.extension().string()) == ".json";
}

const json* FindField(const json& node, std::initializer_list<const char*> fieldNames)
{
    if (!node.is_object())
    {
        return nullptr;
    }

    for (const char* fieldName : fieldNames)
    {
        const auto iterator = node.find(fieldName);
        if (iterator != node.end())
        {
            return &(*iterator);
        }
    }

    return nullptr;
}

std::optional<std::string> GetStringField(const json& node, std::initializer_list<const char*> fieldNames)
{
    const json* field = FindField(node, fieldNames);
    if (field == nullptr || !field->is_string())
    {
        return std::nullopt;
    }

    return field->get<std::string>();
}

ParsedAssetKind ClassifyDocument(const json& document)
{
    if (!document.is_object())
    {
        return ParsedAssetKind::Unknown;
    }

    // A page list of the wrong JSON type still declares a window: ParseWindowPageFiles reports it
    // instead of letting the file be scanned as another asset kind with no page reference at all.
    if (FindField(document, {"pageFiles", "pages", "pageJsons"}) != nullptr)
    {
        return ParsedAssetKind::Window;
    }

    if (document.contains("schemaVersion") && document.contains("visuals")) return ParsedAssetKind::WidgetAsset;
    if (document.contains("elements") && document.at("elements").is_array())
    {
        return ParsedAssetKind::TemplateAsset;
    }

    const json* pageNode = &document;
    if (document.contains("page") && document.at("page").is_object())
    {
        pageNode = &document.at("page");
    }

    if (FindField(*pageNode, {"name", "id", "staticReticles", "strobe", "blinkTypes", "defaultBlinkType", "backgroundColor", "bg"}) !=
        nullptr)
    {
        return ParsedAssetKind::Page;
    }

    return ParsedAssetKind::Unknown;
}

/** @brief Root one scan walks: the requested folder, or the working directory when none is given. */
std::filesystem::path ScannedAssetRoot(const std::filesystem::path& requestedRoot)
{
    return NormalizePath(requestedRoot.empty() ? std::filesystem::current_path() : requestedRoot);
}

void AddScanError(AssetReferenceIndex& index, const std::filesystem::path& file, std::string message)
{
    index.errors.push_back(
        AssetScanError {NormalizePath(file), std::move(message), AssetScanErrorImpact::ReferencesMayBeIncomplete});
}

/** @brief Records an invalid field that cannot hide page, window or template references. */
void AddContentScanError(AssetReferenceIndex& index, const std::filesystem::path& file, std::string message)
{
    index.errors.push_back(AssetScanError {NormalizePath(file), std::move(message), AssetScanErrorImpact::ContentOnly});
}

void AddMissingAsset(AssetReferenceIndex& index,
                     const MissingAssetKind kind,
                     const std::filesystem::path& ownerFile,
                     std::filesystem::path referencedPath,
                     std::string pageName = {},
                     std::string reticleId = {},
                     std::string templateId = {},
                     std::string primitiveId = {},
                     std::string detail = {})
{
    index.missingAssets.push_back(MissingAssetReference {
        kind,
        NormalizePath(ownerFile),
        NormalizePath(std::move(referencedPath)),
        std::move(pageName),
        std::move(reticleId),
        std::move(templateId),
        std::move(primitiveId),
        std::move(detail)});
}

void AddReference(AssetReferenceIndex& index,
                  const ReticleReferenceKind kind,
                  const std::filesystem::path& ownerFile,
                  const std::filesystem::path& targetFile,
                  std::string pageName = {},
                  std::string reticleId = {},
                  std::string templateId = {},
                  std::string primitiveId = {})
{
    index.reticles.push_back(ReticleReference {
        kind,
        NormalizePath(ownerFile),
        NormalizePath(targetFile),
        std::move(pageName),
        std::move(reticleId),
        std::move(templateId),
        std::move(primitiveId)});
}

void ScanImageElements(const json& elements,
                       const std::filesystem::path& ownerFile,
                       const std::string& pageName,
                       const std::string& reticleId,
                       const std::string& templateId,
                       AssetReferenceIndex& index)
{
    if (!elements.is_array())
    {
        AddContentScanError(index, ownerFile, "Reticle elements must be a JSON array");
        return;
    }

    for (const auto& element : elements)
    {
        if (!element.is_object())
        {
            continue;
        }

        const std::string primitiveType = Lowercase(element.value("type", ""));
        if (primitiveType != "image")
        {
            continue;
        }

        const std::string primitiveId = element.value("id", "");
        const json* fileField = FindField(element, {"file", "image", "source", "path"});
        if (fileField == nullptr || !fileField->is_string())
        {
            AddContentScanError(index,
                                ownerFile,
                                "Image primitive '" + primitiveId + "' must declare one string file path");
            continue;
        }

        const std::filesystem::path imageFile = ResolvePath(ownerFile.parent_path(), fileField->get<std::string>());
        AddReference(index,
                     ReticleReferenceKind::ReticleImageAsset,
                     ownerFile,
                     imageFile,
                     pageName,
                     reticleId,
                     templateId,
                     primitiveId);

        if (!PathExists(imageFile))
        {
            AddMissingAsset(index,
                            MissingAssetKind::ImageFile,
                            ownerFile,
                            imageFile,
                            pageName,
                            reticleId,
                            templateId,
                            primitiveId,
                            "Image asset does not exist");
        }
    }
}

void ScanReticleNode(const json& reticleNode,
                     const std::filesystem::path& ownerFile,
                     const std::string& pageName,
                     const ReticleReferenceKind templateReferenceKind,
                     const std::unordered_map<std::string, std::filesystem::path>& templateFilesById,
                     AssetReferenceIndex& index)
{
    if (!reticleNode.is_object())
    {
        return;
    }

    const std::string reticleId = reticleNode.value("id", "");
    if (const json* templateField = FindField(reticleNode, {"template"});
        templateField != nullptr && templateField->is_string())
    {
        const std::string templateId = templateField->get<std::string>();
        const auto iterator = templateFilesById.find(templateId);
        AddReference(index,
                     templateReferenceKind,
                     ownerFile,
                     iterator != templateFilesById.end() ? iterator->second : std::filesystem::path {},
                     pageName,
                     reticleId.empty() ? templateId : reticleId,
                     templateId);

        if (iterator == templateFilesById.end())
        {
            AddMissingAsset(index,
                            MissingAssetKind::ReticleTemplate,
                            ownerFile,
                            {},
                            pageName,
                            reticleId.empty() ? templateId : reticleId,
                            templateId,
                            {},
                            "Reticle template id was not found under the scanned assets root");
        }
    }

    if (const json* elements = FindField(reticleNode, {"elements"}); elements != nullptr)
    {
        ScanImageElements(*elements, ownerFile, pageName, reticleId, {}, index);
    }
}

std::vector<std::filesystem::path> ParseWindowPageFiles(const json& document,
                                                        const std::filesystem::path& ownerFile,
                                                        AssetReferenceIndex& index)
{
    std::vector<std::filesystem::path> pageFiles;
    const json* pages = FindField(document, {"pageFiles", "pages", "pageJsons"});
    if (pages == nullptr)
    {
        return pageFiles;
    }

    if (!pages->is_array())
    {
        AddScanError(index, ownerFile, "Window pages field must be a JSON array");
        return pageFiles;
    }

    pageFiles.reserve(pages->size());
    for (const auto& entry : *pages)
    {
        if (entry.is_string())
        {
            pageFiles.push_back(ResolvePath(ownerFile.parent_path(), entry.get<std::string>()));
            continue;
        }

        if (entry.is_object())
        {
            const json* fileField = FindField(entry, {"file", "path", "json"});
            if (fileField != nullptr && fileField->is_string())
            {
                pageFiles.push_back(ResolvePath(ownerFile.parent_path(), fileField->get<std::string>()));
                continue;
            }
        }

        AddScanError(index,
                     ownerFile,
                     "Each page entry must be a string path or an object containing file/path/json");
    }

    return pageFiles;
}

void ProcessWindowAssetReference(const json& document,
                                 const std::filesystem::path& ownerFile,
                                 const std::initializer_list<const char*> fieldNames,
                                 const ReticleReferenceKind referenceKind,
                                 const MissingAssetKind missingKind,
                                 AssetReferenceIndex& index)
{
    const json* field = FindField(document, fieldNames);
    if (field == nullptr)
    {
        return;
    }

    if (!field->is_string())
    {
        AddContentScanError(index, ownerFile, "Window asset path fields must be strings");
        return;
    }

    const std::filesystem::path targetFile = ResolvePath(ownerFile.parent_path(), field->get<std::string>());
    AddReference(index, referenceKind, ownerFile, targetFile);
    if (!PathExists(targetFile))
    {
        AddMissingAsset(index, missingKind, ownerFile, targetFile, {}, {}, {}, {}, "Window asset does not exist");
    }
}

void ProcessWindowDocument(const ParsedAssetFile& asset,
                           const std::unordered_map<std::string, std::string>& pageNamesByPath,
                           AssetReferenceIndex& index)
{
    const std::optional<std::string> defaultPageName = GetStringField(asset.document, {"defaultPage"});
    const std::vector<std::filesystem::path> pageFiles = ParseWindowPageFiles(asset.document, asset.file, index);

    for (const auto& pageFile : pageFiles)
    {
        std::string pageName;
        const auto pageNameIterator = pageNamesByPath.find(pageFile.generic_string());
        if (pageNameIterator != pageNamesByPath.end())
        {
            pageName = pageNameIterator->second;
        }

        index.pages.push_back(PageReference {
            NormalizePath(asset.file),
            NormalizePath(pageFile),
            pageName,
            defaultPageName.has_value() && !pageName.empty() && mfd::PageNamesEqual(pageName, *defaultPageName)});

        if (!PathExists(pageFile))
        {
            AddMissingAsset(index,
                            MissingAssetKind::PageFile,
                            asset.file,
                            pageFile,
                            pageName,
                            {},
                            {},
                            {},
                            "Window references a missing page JSON file");
        }
    }

    ProcessWindowAssetReference(
        asset.document,
        asset.file,
        {"fontFile", "font", "fontPath"},
        ReticleReferenceKind::WindowFontAsset,
        MissingAssetKind::FontFile,
        index);
    ProcessWindowAssetReference(
        asset.document,
        asset.file,
        {"iconFile", "icon", "windowIcon", "windowIconFile", "iconPath"},
        ReticleReferenceKind::WindowIconAsset,
        MissingAssetKind::IconFile,
        index);
}

void ProcessPageDocument(const ParsedAssetFile& asset,
                         const std::unordered_map<std::string, std::filesystem::path>& templateFilesById,
                         AssetReferenceIndex& index)
{
    const json& pageNode =
        asset.document.contains("page") && asset.document.at("page").is_object() ? asset.document.at("page")
                                                                                  : asset.document;

    if (const json* widgets = FindField(pageNode, {"widgets"}); widgets != nullptr)
    {
        if (!widgets->is_array() || widgets->size() > 4096) AddContentScanError(index, asset.file, "Invalid widgets array");
        else for (const auto& widget : *widgets)
        {
            try
            {
                const auto target = mfd::api1::ResolveWidgetAsset(asset.file.parent_path(),
                    mfd::api1::WidgetAssetRoot(asset.file), widget.at("definition").get<std::string>());
                AddReference(index, ReticleReferenceKind::PageWidgetDefinition, asset.file, target,
                    asset.pageName, widget.value("id", ""));
                if (!std::filesystem::is_regular_file(target))
                    AddMissingAsset(index, MissingAssetKind::WidgetDefinition, asset.file, target,
                        asset.pageName, widget.value("id", ""), {}, {}, "Widget definition does not exist");
            }
            catch (const std::exception& failure) { AddContentScanError(index, asset.file, failure.what()); }
        }
    }
    if (const json* staticReticles = FindField(pageNode, {"staticReticles"}); staticReticles != nullptr)
    {
        if (!staticReticles->is_array())
        {
            AddScanError(index, asset.file, "Page staticReticles field must be a JSON array");
        }
        else
        {
            for (const auto& reticleNode : *staticReticles)
            {
                ScanReticleNode(reticleNode,
                                asset.file,
                                asset.pageName,
                                ReticleReferenceKind::PageReticleTemplate,
                                templateFilesById,
                                index);
            }
        }
    }

    if (const json* strobes = FindField(pageNode, {"strobes"}); strobes != nullptr)
    {
        if (!strobes->is_array())
        {
            AddScanError(index, asset.file, "Page strobes field must be a JSON array");
        }
        else
        {
            for (std::size_t indexValue = 0; indexValue < strobes->size(); ++indexValue)
            {
                const json& strobeNode = strobes->at(indexValue);
                if (!strobeNode.is_object())
                {
                    AddScanError(index,
                                 asset.file,
                                 "Page strobes[" + std::to_string(indexValue) + "] entry must be a JSON object");
                    continue;
                }

                ScanReticleNode(strobeNode,
                                asset.file,
                                asset.pageName,
                                ReticleReferenceKind::PageStrobeTemplate,
                                templateFilesById,
                                index);
            }
        }
    }

    if (const json* strobe = FindField(pageNode, {"strobe"}); strobe != nullptr)
    {
        if (!strobe->is_object())
        {
            AddScanError(index, asset.file, "Page strobe field must be a JSON object");
        }
        else
        {
            ScanReticleNode(*strobe,
                            asset.file,
                            asset.pageName,
                            ReticleReferenceKind::PageStrobeTemplate,
                            templateFilesById,
                            index);
        }
    }

    const json* dynamicBindings = FindField(pageNode, {"dynamicReticleBindings"});
    if (dynamicBindings != nullptr)
    {
        if (!dynamicBindings->is_array())
        {
            AddScanError(index, asset.file, "Page dynamicReticleBindings field must be a JSON array");
        }
        else
        {
            for (const auto& entry : *dynamicBindings)
            {
                if (!entry.is_object())
                {
                    AddScanError(index, asset.file, "Page dynamicReticleBindings entries must be JSON objects");
                    continue;
                }

                if (!entry.contains("templateId") || !entry.at("templateId").is_string())
                {
                    AddScanError(index, asset.file, "Page dynamicReticleBindings.templateId fields must be strings");
                    continue;
                }

                const std::string templateId = entry.at("templateId").get<std::string>();
                const auto iterator = templateFilesById.find(templateId);
                AddReference(index,
                             ReticleReferenceKind::PageDynamicTemplate,
                             asset.file,
                             iterator != templateFilesById.end() ? iterator->second : std::filesystem::path {},
                             asset.pageName,
                             {},
                             templateId);

                if (iterator == templateFilesById.end())
                {
                    AddMissingAsset(index,
                                    MissingAssetKind::ReticleTemplate,
                                    asset.file,
                                    {},
                                    asset.pageName,
                                    {},
                                    templateId,
                                    {},
                                    "Dynamic reticle binding template id was not found under the scanned assets root");
                }
            }
        }
    }
}

void ProcessTemplateDocument(const ParsedAssetFile& asset, AssetReferenceIndex& index)
{
    const json* elements = FindField(asset.document, {"elements"});
    if (elements == nullptr)
    {
        return;
    }

    ScanImageElements(*elements, asset.file, {}, asset.templateId, asset.templateId, index);
}

void ProcessParsedAsset(const ParsedAssetFile& asset,
                        const std::unordered_map<std::string, std::string>& pageNamesByPath,
                        const std::unordered_map<std::string, std::filesystem::path>& templateFilesById,
                        AssetReferenceIndex& index)
{
    switch (asset.kind)
    {
    case ParsedAssetKind::Window:
        ProcessWindowDocument(asset, pageNamesByPath, index);
        break;
    case ParsedAssetKind::Page:
        ProcessPageDocument(asset, templateFilesById, index);
        break;
    case ParsedAssetKind::TemplateAsset:
        ProcessTemplateDocument(asset, index);
        break;
    case ParsedAssetKind::WidgetAsset:
        if (!asset.document.at("visuals").is_array() || asset.document.at("visuals").size() > 7)
            AddScanError(index, asset.file, "Invalid widget visuals array");
        else for (const auto& visual : asset.document.at("visuals"))
        {
            if (visual.contains("reticle")) ScanReticleNode(visual.at("reticle"), asset.file, {},
                ReticleReferenceKind::WidgetReticleTemplate, templateFilesById, index);
        }
        break;
    case ParsedAssetKind::Unknown:
    default:
        break;
    }
}

std::string GenericPathKey(const std::filesystem::path& path)
{
    return path.generic_string();
}

char AsciiLower(const char character) noexcept
{
    return character >= 'A' && character <= 'Z' ? static_cast<char>(character - 'A' + 'a') : character;
}

std::string AsciiLowercase(const std::string_view value)
{
    std::string lowered;
    lowered.reserve(value.size());

    for (const char character : value)
    {
        lowered.push_back(AsciiLower(character));
    }

    return lowered;
}

bool HasNonAsciiByte(const std::string_view value) noexcept
{
    return std::any_of(value.begin(),
                       value.end(),
                       [](const char character)
                       {
                           return static_cast<unsigned char>(character) >= 0x80U;
                       });
}

int HexDigitValue(const char character) noexcept
{
    if (character >= '0' && character <= '9')
    {
        return character - '0';
    }
    if (character >= 'a' && character <= 'f')
    {
        return character - 'a' + 10;
    }
    if (character >= 'A' && character <= 'F')
    {
        return character - 'A' + 10;
    }

    return -1;
}

/** @brief Reads the four hexadecimal digits of one JSON unicode escape; fails when truncated or not hexadecimal. */
bool ReadEscapedCodeUnit(const std::string_view content, const std::size_t digitsOffset, std::uint32_t& codeUnit) noexcept
{
    constexpr std::size_t kDigitCount = 4U;
    if (digitsOffset > content.size() || content.size() - digitsOffset < kDigitCount)
    {
        return false;
    }

    codeUnit = 0U;
    for (std::size_t digit = 0U; digit < kDigitCount; ++digit)
    {
        const int value = HexDigitValue(content[digitsOffset + digit]);
        if (value < 0)
        {
            return false;
        }

        codeUnit = (codeUnit << 4U) | static_cast<std::uint32_t>(value);
    }

    return true;
}

/** @brief Appends one Unicode scalar value as UTF-8, folding ASCII letters to lower case. */
void AppendSearchableCodePoint(std::string& text, const std::uint32_t codePoint)
{
    if (codePoint < 0x80U)
    {
        text.push_back(AsciiLower(static_cast<char>(codePoint)));
    }
    else if (codePoint < 0x800U)
    {
        text.push_back(static_cast<char>(0xC0U | (codePoint >> 6U)));
        text.push_back(static_cast<char>(0x80U | (codePoint & 0x3FU)));
    }
    else if (codePoint < 0x10000U)
    {
        text.push_back(static_cast<char>(0xE0U | (codePoint >> 12U)));
        text.push_back(static_cast<char>(0x80U | ((codePoint >> 6U) & 0x3FU)));
        text.push_back(static_cast<char>(0x80U | (codePoint & 0x3FU)));
    }
    else
    {
        text.push_back(static_cast<char>(0xF0U | (codePoint >> 18U)));
        text.push_back(static_cast<char>(0x80U | ((codePoint >> 12U) & 0x3FU)));
        text.push_back(static_cast<char>(0x80U | ((codePoint >> 6U) & 0x3FU)));
        text.push_back(static_cast<char>(0x80U | (codePoint & 0x3FU)));
    }
}

/**
 * @brief Decodes the JSON unicode escape whose digits start at @p digitsOffset, pairing surrogates.
 * @param digitsOffset Offset of the first hexadecimal digit; advanced past everything consumed.
 * @return `false` when the escape is truncated, not hexadecimal, or one half of a broken surrogate pair.
 */
bool AppendEscapedCodePoint(const std::string_view content, std::size_t& digitsOffset, std::string& text)
{
    constexpr std::uint32_t kHighSurrogateFirst = 0xD800U;
    constexpr std::uint32_t kLowSurrogateFirst = 0xDC00U;
    constexpr std::uint32_t kSurrogateLast = 0xDFFFU;
    constexpr std::size_t kDigitCount = 4U;
    constexpr std::size_t kEscapePrefixLength = 2U;

    std::uint32_t codeUnit = 0U;
    if (!ReadEscapedCodeUnit(content, digitsOffset, codeUnit))
    {
        return false;
    }
    digitsOffset += kDigitCount;

    if (codeUnit < kHighSurrogateFirst || codeUnit > kSurrogateLast)
    {
        AppendSearchableCodePoint(text, codeUnit);
        return true;
    }

    std::uint32_t lowSurrogate = 0U;
    const bool followedByEscape = codeUnit < kLowSurrogateFirst &&
                                  content.size() - digitsOffset >= kEscapePrefixLength &&
                                  content[digitsOffset] == '\\' &&
                                  content[digitsOffset + 1U] == 'u';
    if (!followedByEscape ||
        !ReadEscapedCodeUnit(content, digitsOffset + kEscapePrefixLength, lowSurrogate) ||
        lowSurrogate < kLowSurrogateFirst ||
        lowSurrogate > kSurrogateLast)
    {
        return false;
    }
    digitsOffset += kEscapePrefixLength + kDigitCount;

    AppendSearchableCodePoint(
        text,
        0x10000U + ((codeUnit - kHighSurrogateFirst) << 10U) + (lowSurrogate - kLowSurrogateFirst));
    return true;
}

/**
 * @brief Rewrites raw JSON text into the form identifiers and paths take once a JSON parser decoded them.
 *
 * @details Every string escape is replaced by the bytes it denotes and ASCII letters are folded to
 * lower case, so one reference has a single searchable spelling. The pass is purely lexical because
 * a file with a scan error may not be parseable at all.
 *
 * @return `false` when the text cannot be decoded reliably: a NUL byte (binary or UTF-16/32 content),
 * an unknown or truncated escape, or an unpaired surrogate.
 */
bool DecodeSearchableJsonText(const std::string_view content, std::string& text)
{
    text.clear();
    text.reserve(content.size());

    std::size_t index = 0U;
    while (index < content.size())
    {
        const char character = content[index];
        if (character == '\0')
        {
            return false;
        }
        if (character != '\\')
        {
            text.push_back(AsciiLower(character));
            ++index;
            continue;
        }
        if (index + 1U >= content.size())
        {
            return false;
        }

        const char escape = content[index + 1U];
        index += 2U;
        switch (escape)
        {
        case '"':
        case '\\':
        case '/':
            text.push_back(escape);
            break;
        case 'b':
            text.push_back('\b');
            break;
        case 'f':
            text.push_back('\f');
            break;
        case 'n':
            text.push_back('\n');
            break;
        case 'r':
            text.push_back('\r');
            break;
        case 't':
            text.push_back('\t');
            break;
        case 'u':
            if (!AppendEscapedCodePoint(content, index, text))
            {
                return false;
            }
            break;
        default:
            return false;
        }
    }

    return true;
}

/**
 * @brief Applies the scan budget to one JSON file before it is opened.
 * @return `Parse` when the file may be read. Otherwise the reason is already recorded as a scan error:
 * on the file when it is skipped, on the asset root when the whole scan must stop.
 */
internal::JsonScanVerdict AdmitJsonFile(const std::filesystem::directory_entry& entry,
                                        const std::filesystem::path& entryPath,
                                        const std::filesystem::path& assetRoot,
                                        const internal::AssetTreeScanBudget& budget,
                                        internal::AssetTreeScanMeter& meter,
                                        AssetReferenceIndex& index)
{
    std::error_code sizeError;
    const std::uintmax_t bytes = entry.file_size(sizeError);
    if (sizeError)
    {
        // A file of unknown size cannot be held to the budget, so it is not opened.
        AddScanError(index, entryPath, "Unable to read the JSON file size: " + sizeError.message());
        return internal::JsonScanVerdict::SkipFile;
    }

    const internal::JsonScanVerdict verdict = meter.AdmitJson(bytes);
    if (verdict == internal::JsonScanVerdict::SkipFile)
    {
        AddScanError(index, entryPath, internal::OversizedJsonScanMessage(budget));
    }
    else if (verdict == internal::JsonScanVerdict::StopScan)
    {
        AddScanError(index, assetRoot, internal::StoppedScanMessage(budget));
    }

    return verdict;
}

void SortIndex(AssetReferenceIndex& index)
{
    std::sort(index.pages.begin(),
              index.pages.end(),
              [](const PageReference& lhs, const PageReference& rhs)
              {
                  return std::make_tuple(
                             GenericPathKey(lhs.windowFile),
                             GenericPathKey(lhs.pageFile),
                             lhs.pageName,
                             lhs.defaultPage) <
                         std::make_tuple(
                             GenericPathKey(rhs.windowFile),
                             GenericPathKey(rhs.pageFile),
                             rhs.pageName,
                             rhs.defaultPage);
              });

    std::sort(index.reticles.begin(),
              index.reticles.end(),
              [](const ReticleReference& lhs, const ReticleReference& rhs)
              {
                  return std::make_tuple(static_cast<int>(lhs.kind),
                                         GenericPathKey(lhs.ownerFile),
                                         GenericPathKey(lhs.targetFile),
                                         lhs.pageName,
                                         lhs.reticleId,
                                         lhs.templateId,
                                         lhs.primitiveId) <
                         std::make_tuple(static_cast<int>(rhs.kind),
                                         GenericPathKey(rhs.ownerFile),
                                         GenericPathKey(rhs.targetFile),
                                         rhs.pageName,
                                         rhs.reticleId,
                                         rhs.templateId,
                                         rhs.primitiveId);
              });

    std::sort(index.missingAssets.begin(),
              index.missingAssets.end(),
              [](const MissingAssetReference& lhs, const MissingAssetReference& rhs)
              {
                  return std::make_tuple(static_cast<int>(lhs.kind),
                                         GenericPathKey(lhs.ownerFile),
                                         GenericPathKey(lhs.referencedPath),
                                         lhs.pageName,
                                         lhs.reticleId,
                                         lhs.templateId,
                                         lhs.primitiveId,
                                         lhs.detail) <
                         std::make_tuple(static_cast<int>(rhs.kind),
                                         GenericPathKey(rhs.ownerFile),
                                         GenericPathKey(rhs.referencedPath),
                                         rhs.pageName,
                                         rhs.reticleId,
                                         rhs.templateId,
                                         rhs.primitiveId,
                                         rhs.detail);
              });

    std::sort(index.errors.begin(),
              index.errors.end(),
              [](const AssetScanError& lhs, const AssetScanError& rhs)
              {
                  return std::make_tuple(GenericPathKey(lhs.file), lhs.message) <
                         std::make_tuple(GenericPathKey(rhs.file), rhs.message);
              });
}

/** @brief What the walk of an asset tree does with one entry. */
enum class AssetTreeEntryKind
{
    /** @brief A folder: its entries are read. */
    Folder,
    /** @brief A `*.json` regular file, or a link to one: listed for parsing, never written through (F03). */
    JsonFile,
    /** @brief An entry the scan never reads: another file name, a device, a dangling link not named `*.json`. */
    Skipped,
    /** @brief A symbolic link or a junction that leads to a folder: not followed. */
    FolderLink,
    /** @brief A link named `*.json` whose target does not exist. */
    MissingJsonTarget,
    /** @brief An entry whose type or target cannot be read. */
    Unknown
};

/**
 * @brief Classifies one entry without following it into a folder.
 * @param error Receives the reason of an `Unknown` result.
 */
AssetTreeEntryKind ClassifyAssetTreeEntry(const std::filesystem::directory_entry& entry, std::error_code& error)
{
    const std::filesystem::file_status entryStatus = entry.symlink_status(error);
    if (error)
    {
        return AssetTreeEntryKind::Unknown;
    }
    if (entryStatus.type() == std::filesystem::file_type::directory)
    {
        return AssetTreeEntryKind::Folder;
    }

    const bool jsonName = HasJsonExtension(entry.path());
    if (entryStatus.type() == std::filesystem::file_type::regular)
    {
        return jsonName ? AssetTreeEntryKind::JsonFile : AssetTreeEntryKind::Skipped;
    }

    // A symbolic link, a Windows junction or a special file: what it leads to decides.
    const std::filesystem::file_status targetStatus = entry.status(error);
    if (targetStatus.type() == std::filesystem::file_type::not_found)
    {
        error.clear();
        return jsonName ? AssetTreeEntryKind::MissingJsonTarget : AssetTreeEntryKind::Skipped;
    }
    if (error)
    {
        return AssetTreeEntryKind::Unknown;
    }
    if (std::filesystem::is_directory(targetStatus))
    {
        return AssetTreeEntryKind::FolderLink;
    }

    return jsonName && std::filesystem::is_regular_file(targetStatus) ? AssetTreeEntryKind::JsonFile
                                                                     : AssetTreeEntryKind::Skipped;
}

/** @brief Records one part of the tree that the walk did not read. */
void AddWalkError(internal::AssetTreeJsonListing& listing, const std::filesystem::path& file, std::string message)
{
    listing.errors.push_back(AssetScanError {file, std::move(message), AssetScanErrorImpact::ReferencesMayBeIncomplete});
}

/** @brief Scan error text for a `*.json` link whose target does not exist; names the target when it can be read. */
std::string MissingLinkTargetMessage(const std::filesystem::path& link)
{
    std::error_code error;
    const std::filesystem::path target = std::filesystem::read_symlink(link, error);
    const std::string namedTarget = error ? std::string() : " '" + target.string() + "'";
    return "Symbolic link to a missing target" + namedTarget +
           ": the file it names cannot be read, so it may be a window, a page or a template. Restore the target "
           "or remove the link";
}

/** @brief Scan error text for a folder that could not be read in full. */
std::string FolderReadFailureMessage(const std::filesystem::path& folder,
                                     const std::filesystem::path& root,
                                     const bool nothingRead,
                                     const std::error_code& error)
{
    if (nothingRead && folder == root)
    {
        return "Unable to enumerate asset root: " + error.message();
    }

    const std::string shownFolder = NormalizePath(folder).string();
    return nothingRead ? "The folder '" + shownFolder + "' could not be read, so the files in it were not scanned: " +
                             error.message()
                       : "The folder '" + shownFolder +
                             "' could only be read in part, so some of the files in it were not scanned: " +
                             error.message();
}

/**
 * @brief Files one entry read by the walk: a folder to read later, a JSON file, or a part of the tree not read.
 * @param pendingFolders Folders still to read; a folder entry is appended.
 */
void ListAssetTreeEntry(const std::filesystem::directory_entry& entry,
                        const std::filesystem::path& root,
                        std::vector<std::filesystem::path>& pendingFolders,
                        internal::AssetTreeJsonListing& listing)
{
    std::error_code error;
    switch (ClassifyAssetTreeEntry(entry, error))
    {
    case AssetTreeEntryKind::Folder:
        pendingFolders.push_back(entry.path());
        return;
    case AssetTreeEntryKind::JsonFile:
        listing.files.push_back(entry);
        return;
    case AssetTreeEntryKind::Skipped:
        return;
    case AssetTreeEntryKind::FolderLink:
        AddWalkError(listing,
                     root,
                     "The link '" + NormalizePath(entry.path()).string() +
                         "' leads to a folder. Links to folders are not followed, so the files behind it were not "
                         "scanned");
        return;
    case AssetTreeEntryKind::MissingJsonTarget:
        AddWalkError(listing, entry.path(), MissingLinkTargetMessage(entry.path()));
        return;
    case AssetTreeEntryKind::Unknown:
        AddWalkError(listing,
                     root,
                     "The entry '" + NormalizePath(entry.path()).string() +
                         "' could not be examined, so what it holds or leads to was not scanned: " + error.message());
        return;
    }
}
} // namespace

ScanErrorMention ProbeScanErrorFile(const std::filesystem::path& file, const std::string_view token)
{
    // Authored JSON assets are far below this bound; larger files stay "possibly related".
    constexpr std::uintmax_t kMaxProbedBytes = 16U * 1024U * 1024U;

    if (token.empty())
    {
        return ScanErrorMention::Unknown;
    }

    std::error_code error;
    if (!std::filesystem::is_regular_file(file, error) || error)
    {
        return ScanErrorMention::Unknown;
    }

    const std::uintmax_t size = std::filesystem::file_size(file, error);
    if (error || size > kMaxProbedBytes)
    {
        return ScanErrorMention::Unknown;
    }

    std::ifstream input(file, std::ios::binary);
    if (!input.is_open())
    {
        return ScanErrorMention::Unknown;
    }

    std::string content(static_cast<std::size_t>(size), '\0');
    input.read(content.data(), static_cast<std::streamsize>(content.size()));
    if (input.gcount() != static_cast<std::streamsize>(content.size()))
    {
        return ScanErrorMention::Unknown;
    }

    std::string searchableText;
    if (!DecodeSearchableJsonText(content, searchableText))
    {
        return ScanErrorMention::Unknown;
    }

    const std::string searchableToken = AsciiLowercase(token);
    if (searchableText.find(searchableToken) != std::string::npos)
    {
        return ScanErrorMention::Present;
    }

    // Letters outside ASCII have case and normalization variants that file systems may treat as
    // equal and that this probe cannot enumerate: only pure ASCII content clears such a token.
    return HasNonAsciiByte(searchableToken) && HasNonAsciiByte(searchableText) ? ScanErrorMention::Unknown
                                                                               : ScanErrorMention::Absent;
}

bool ScanErrorFileMayMention(const std::filesystem::path& file, const std::string_view token)
{
    return ProbeScanErrorFile(file, token) != ScanErrorMention::Absent;
}

AssetReferenceIndex AssetReferenceIndexService::BuildIndex(const AssetReferenceIndexRequest& request) const
{
    return internal::BuildAssetReferenceIndex(request, internal::AssetTreeScanBudget {});
}

namespace internal
{
std::string OversizedJsonScanMessage(const AssetTreeScanBudget& budget)
{
    return "JSON file exceeds the " + std::to_string(budget.maxJsonFileBytes) +
           " byte scan budget and was not read";
}

std::string StoppedScanMessage(const AssetTreeScanBudget& budget)
{
    return "The asset scan stopped at its budget of " + std::to_string(budget.maxEntries) +
           " files and folders or " + std::to_string(budget.maxJsonBytes) +
           " bytes of JSON. Keep the window, its pages and its reticles in a dedicated folder";
}

AssetTreeFolderRead FileSystemFolderReader::ReadFolder(const std::filesystem::path& folder,
                                                       const std::size_t maxEntries,
                                                       std::vector<std::filesystem::directory_entry>& entries) const
{
    AssetTreeFolderRead read;
    std::filesystem::directory_iterator iterator(folder, read.error);
    const std::filesystem::directory_iterator end;
    std::size_t appended = 0U;
    // Ends on the end of the folder, on the first error (the iterator then equals `end`) or at the bound.
    while (!read.error && iterator != end)
    {
        if (appended == maxEntries)
        {
            read.truncated = true;
            break;
        }

        entries.push_back(*iterator);
        ++appended;
        iterator.increment(read.error);
    }

    return read;
}

AssetTreeJsonListing ListAssetTreeJsonFiles(const std::filesystem::path& root,
                                            AssetTreeScanMeter& meter,
                                            const AssetTreeFolderReader& reader)
{
    AssetTreeJsonListing listing;
    // Links are never followed, so each folder is reached once; the entry budget bounds the walk anyway.
    std::vector<std::filesystem::path> pendingFolders {root};
    std::vector<std::filesystem::directory_entry> entries;
    while (!pendingFolders.empty())
    {
        const std::filesystem::path folder = std::move(pendingFolders.back());
        pendingFolders.pop_back();
        entries.clear();
        const AssetTreeFolderRead read = reader.ReadFolder(folder, meter.RemainingEntries(), entries);
        for (const std::filesystem::directory_entry& entry : entries)
        {
            if (!meter.VisitEntry())
            {
                // Only a reader that ignores its bound gets here.
                listing.stopped = true;
                return listing;
            }
            ListAssetTreeEntry(entry, root, pendingFolders, listing);
        }

        if (read.error)
        {
            // The other folders are still read: one failure hides this folder only, and says so.
            AddWalkError(listing, root, FolderReadFailureMessage(folder, root, entries.empty(), read.error));
        }
        if (read.truncated)
        {
            listing.stopped = true;
            return listing;
        }
    }

    return listing;
}

AssetReferenceIndex BuildAssetReferenceIndex(const AssetReferenceIndexRequest& request,
                                             const AssetTreeScanBudget& budget)
{
    return BuildAssetReferenceIndex(request, budget, FileSystemFolderReader {});
}

AssetReferenceIndex BuildAssetReferenceIndex(const AssetReferenceIndexRequest& request,
                                             const AssetTreeScanBudget& budget,
                                             const AssetTreeFolderReader& reader)
{
    AssetReferenceIndex index;
    AssetTreeScanMeter meter(budget);

    const std::filesystem::path assetRoot = ScannedAssetRoot(request.assetsRoot);

    std::error_code rootError;
    if (!std::filesystem::exists(assetRoot, rootError) || !std::filesystem::is_directory(assetRoot, rootError))
    {
        AddScanError(index, assetRoot, "Asset root does not exist or is not a directory");
        return index;
    }

    std::vector<ParsedAssetFile> parsedAssets;
    std::unordered_map<std::string, std::filesystem::path> templateFilesById;

    const AssetTreeJsonListing listing = ListAssetTreeJsonFiles(assetRoot, meter, reader);
    for (const AssetScanError& walkError : listing.errors)
    {
        AddScanError(index, walkError.file, walkError.message);
    }

    bool stoppedByJsonBudget = false;
    for (const std::filesystem::directory_entry& entry : listing.files)
    {
        const std::filesystem::path entryPath = NormalizePath(entry.path());
        const JsonScanVerdict verdict = AdmitJsonFile(entry, entryPath, assetRoot, budget, meter, index);
        if (verdict == JsonScanVerdict::StopScan)
        {
            stoppedByJsonBudget = true;
            break;
        }
        if (verdict == JsonScanVerdict::SkipFile)
        {
            continue;
        }

        try
        {
            std::ifstream input(entryPath);
            if (!input.is_open())
            {
                AddScanError(index, entryPath, "Unable to open JSON file");
            }
            else
            {
                json document;
                input >> document;

                ParsedAssetFile parsedAsset;
                parsedAsset.file = entryPath;
                parsedAsset.kind = ClassifyDocument(document);
                parsedAsset.document = std::move(document);
                if (parsedAsset.kind == ParsedAssetKind::Page)
                {
                    const json& pageNode =
                        parsedAsset.document.contains("page") && parsedAsset.document.at("page").is_object()
                            ? parsedAsset.document.at("page")
                            : parsedAsset.document;
                    parsedAsset.pageName = pageNode.value("name", pageNode.value("id", ""));
                }
                else if (parsedAsset.kind == ParsedAssetKind::TemplateAsset)
                {
                    parsedAsset.templateId = parsedAsset.document.value("id", "");
                    if (parsedAsset.templateId.empty())
                    {
                        AddContentScanError(index, entryPath, "Reticle template files must declare one non-empty id");
                    }
                    else if (const auto [iteratorTemplate, inserted] =
                                 templateFilesById.emplace(parsedAsset.templateId, parsedAsset.file);
                             !inserted)
                    {
                        AddScanError(index,
                                     entryPath,
                                     "Duplicate reticle template id '" + parsedAsset.templateId + "'");
                        AddScanError(index,
                                     iteratorTemplate->second,
                                     "Duplicate reticle template id '" + parsedAsset.templateId + "'");
                    }
                }

                parsedAssets.push_back(std::move(parsedAsset));
            }
        }
        catch (const nlohmann::json::parse_error& exception)
        {
            AddScanError(index, entryPath, exception.what());
        }
        catch (const nlohmann::json::exception& exception)
        {
            AddScanError(index, entryPath, exception.what());
        }
        catch (const std::exception& exception)
        {
            AddScanError(index, entryPath, exception.what());
        }
    }

    if (listing.stopped && !stoppedByJsonBudget)
    {
        // The references found so far are kept; the error tells the callers that some may be missing.
        AddScanError(index, assetRoot, StoppedScanMessage(budget));
    }

    std::unordered_map<std::string, std::string> pageNamesByPath;
    for (const ParsedAssetFile& asset : parsedAssets)
    {
        if (asset.kind == ParsedAssetKind::Page)
        {
            pageNamesByPath.emplace(asset.file.generic_string(), asset.pageName);
        }
    }

    for (const ParsedAssetFile& asset : parsedAssets)
    {
        try
        {
            ProcessParsedAsset(asset, pageNamesByPath, templateFilesById, index);
        }
        catch (const nlohmann::json::exception& exception)
        {
            // A wrongly typed field interrupted the scan of this file: its references may be incomplete.
            AddScanError(index, asset.file, exception.what());
        }
    }

    SortIndex(index);
    return index;
}

const AssetScanError* FindStoppedScanError(const AssetReferenceIndex& index, const std::filesystem::path& assetRoot)
{
    // Scan errors carry normalized paths, and only an error about the walk itself names the root.
    const std::filesystem::path scannedRoot = ScannedAssetRoot(assetRoot);
    for (const AssetScanError& error : index.errors)
    {
        if (error.impact == AssetScanErrorImpact::ReferencesMayBeIncomplete && error.file == scannedRoot)
        {
            return &error;
        }
    }

    return nullptr;
}
} // namespace internal
} // namespace editor
