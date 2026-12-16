/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
#include "EditorReticleRenameService.h"
#include "internal/EditorAssetIdentifier.h"
#include "internal/EditorAssetTreeScanBudget.h"
#include "internal/EditorFileCommit.h"
#include "internal/EditorRenameExecution.h"

/**
 * @file
 * @brief Implementation of the editor global reticle-template rename planning service.
 */

#include <algorithm>
#include <cctype>
#include <fstream>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include <nlohmann/json.hpp>

#include "mfd/model/PageName.h"

namespace editor
{
namespace
{
using json = nlohmann::json;

struct PendingWrite
{
    std::filesystem::path file {};
    std::string content {};
    bool pageFile = false;
};

struct PageUsageAccumulator
{
    std::filesystem::path pageFile {};
    std::string pageName {};
    std::vector<RenameReticleReference> oldReferences {};
    std::vector<RenameReticleCollision> newReferences {};
};

/** @brief Id the loader gives one reticle template file. */
struct LoaderTemplateId
{
    std::string id {};
    /** @brief The file declares no id, so the loader names the template after the file. */
    bool isFileName = false;
};

/** @brief Template file that already answers to the requested id, read as the loader reads it. */
struct TemplateIdCollision
{
    std::filesystem::path file {};
    /** @brief The id is the file name, as in @ref LoaderTemplateId::isFileName. */
    bool idIsFileName = false;
};

/** @brief Start of every refusal caused by a difference between the open document and its saved files. */
constexpr const char* kSaveOrReloadBeforeReticleRename =
    "Save or reload the current window before renaming this reticle globally because ";

std::string TrimAsciiWhitespace(const std::string_view value)
{
    std::size_t first = 0U;
    while (first < value.size() &&
           std::isspace(static_cast<unsigned char>(value[first])) != 0)
    {
        ++first;
    }

    std::size_t last = value.size();
    while (last > first &&
           std::isspace(static_cast<unsigned char>(value[last - 1U])) != 0)
    {
        --last;
    }

    return std::string(value.substr(first, last - first));
}

std::string Lowercase(const std::string_view value)
{
    std::string lowered;
    lowered.reserve(value.size());

    for (const char character : value)
    {
        lowered.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(character))));
    }

    return lowered;
}

std::string NormalizeIdentifier(const std::string_view value)
{
    return mfd::NormalizePageName(value);
}

std::string PathKey(const std::filesystem::path& path)
{
    return Lowercase(path.generic_string());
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

bool PathsEqual(const std::filesystem::path& lhs, const std::filesystem::path& rhs)
{
    return PathKey(NormalizePath(lhs)) == PathKey(NormalizePath(rhs));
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

bool IsPathInsideRoot(const std::filesystem::path& path, const std::filesystem::path& root)
{
    if (path.empty() || root.empty())
    {
        return false;
    }

    const std::filesystem::path normalizedPath = NormalizePath(path);
    const std::filesystem::path normalizedRoot = NormalizePath(root);
    auto pathIt = normalizedPath.begin();
    const auto pathEnd = normalizedPath.end();

    for (auto rootIt = normalizedRoot.begin(); rootIt != normalizedRoot.end(); ++rootIt, ++pathIt)
    {
        if (pathIt == pathEnd)
        {
            return false;
        }

        if (Lowercase(pathIt->string()) != Lowercase(rootIt->string()))
        {
            return false;
        }
    }

    return true;
}

json LoadJsonFile(const std::filesystem::path& path)
{
    std::ifstream input(path, std::ios::binary);
    if (!input.is_open())
    {
        throw std::runtime_error("Unable to open JSON file: " + path.string());
    }

    json document;
    input >> document;
    return document;
}


bool IsTemplateReferenceKind(const ReticleReferenceKind kind)
{
    return kind == ReticleReferenceKind::PageReticleTemplate ||
           kind == ReticleReferenceKind::PageStrobeTemplate ||
           kind == ReticleReferenceKind::PageDynamicTemplate ||
           kind == ReticleReferenceKind::WidgetReticleTemplate;
}

void AppendUniquePath(std::vector<std::filesystem::path>& paths, const std::filesystem::path& candidate)
{
    const std::filesystem::path normalizedCandidate = NormalizePath(candidate);
    if (normalizedCandidate.empty())
    {
        return;
    }

    const auto iterator = std::find_if(paths.begin(),
                                       paths.end(),
                                       [&normalizedCandidate](const std::filesystem::path& existing)
                                       {
                                           return PathsEqual(existing, normalizedCandidate);
                                       });
    if (iterator == paths.end())
    {
        paths.push_back(normalizedCandidate);
    }
}

void RemovePath(std::vector<std::filesystem::path>& paths, const std::filesystem::path& candidate)
{
    const std::filesystem::path normalizedCandidate = NormalizePath(candidate);
    paths.erase(std::remove_if(paths.begin(),
                               paths.end(),
                               [&normalizedCandidate](const std::filesystem::path& existing)
                               {
                                   return PathsEqual(existing, normalizedCandidate);
                               }),
                paths.end());
}

void SortPaths(std::vector<std::filesystem::path>& paths)
{
    std::sort(paths.begin(),
              paths.end(),
              [](const std::filesystem::path& lhs, const std::filesystem::path& rhs)
              {
                  return PathKey(lhs) < PathKey(rhs);
              });
}

void SortReferences(std::vector<RenameReticleReference>& references)
{
    std::sort(references.begin(),
              references.end(),
              [](const RenameReticleReference& lhs, const RenameReticleReference& rhs)
              {
                  return std::make_tuple(PathKey(lhs.pageFile),
                                         lhs.pageName,
                                         static_cast<int>(lhs.kind),
                                         lhs.ownerReticleId) <
                         std::make_tuple(PathKey(rhs.pageFile),
                                         rhs.pageName,
                                         static_cast<int>(rhs.kind),
                                         rhs.ownerReticleId);
              });
}

void SortCollisions(std::vector<RenameReticleCollision>& collisions)
{
    std::sort(collisions.begin(),
              collisions.end(),
              [](const RenameReticleCollision& lhs, const RenameReticleCollision& rhs)
              {
                  return std::make_tuple(PathKey(lhs.pageFile),
                                         lhs.pageName,
                                         static_cast<int>(lhs.kind),
                                         lhs.conflictingReticleId,
                                         lhs.conflictingTemplateId) <
                         std::make_tuple(PathKey(rhs.pageFile),
                                         rhs.pageName,
                                         static_cast<int>(rhs.kind),
                                         rhs.conflictingReticleId,
                                         rhs.conflictingTemplateId);
              });
}

const mfd::ReticleGroup* FindTemplateById(const mfd::LoadedWindowConfiguration& loaded,
                                          const std::string_view templateId,
                                          std::string* matchedKey)
{
    const std::string normalizedTemplateId = NormalizeIdentifier(templateId);
    for (const auto& entry : loaded.document.reticleLibrary)
    {
        if (NormalizeIdentifier(entry.first) != normalizedTemplateId)
        {
            continue;
        }

        if (matchedKey != nullptr)
        {
            *matchedKey = entry.first;
        }
        return &entry.second;
    }

    return nullptr;
}

std::optional<std::filesystem::path> FindTrackedTemplateFile(const EditorFileLayout& files,
                                                             const std::string_view templateId,
                                                             std::string* matchedKey)
{
    const std::string normalizedTemplateId = NormalizeIdentifier(templateId);
    for (const auto& entry : files.templateFiles)
    {
        if (NormalizeIdentifier(entry.first) != normalizedTemplateId)
        {
            continue;
        }

        if (matchedKey != nullptr)
        {
            *matchedKey = entry.first;
        }
        return NormalizePath(entry.second);
    }

    return std::nullopt;
}

std::string PageNameOrFallback(const std::string_view pageName, const std::filesystem::path& pageFile)
{
    if (!pageName.empty())
    {
        return std::string(pageName);
    }

    return pageFile.stem().string();
}

std::string OwnerReticleIdOrFallback(const std::string_view ownerReticleId, const std::string_view templateId)
{
    if (!ownerReticleId.empty())
    {
        return std::string(ownerReticleId);
    }

    return std::string(templateId);
}

void AddReferenceAccumulator(PageUsageAccumulator& usage,
                             const ReticleReferenceKind kind,
                             const std::filesystem::path& pageFile,
                             const std::string_view pageName,
                             const std::string_view ownerReticleId,
                             const std::string_view templateId)
{
    usage.pageFile = NormalizePath(pageFile);
    usage.pageName = PageNameOrFallback(pageName, usage.pageFile);
    usage.oldReferences.push_back(RenameReticleReference {
        kind,
        usage.pageFile,
        usage.pageName,
        OwnerReticleIdOrFallback(ownerReticleId, templateId)});
}

void AddCollisionAccumulator(PageUsageAccumulator& usage,
                             const ReticleReferenceKind kind,
                             const std::filesystem::path& pageFile,
                             const std::string_view pageName,
                             const std::string_view ownerReticleId,
                             const std::string_view templateId)
{
    usage.pageFile = NormalizePath(pageFile);
    usage.pageName = PageNameOrFallback(pageName, usage.pageFile);
    usage.newReferences.push_back(RenameReticleCollision {
        usage.pageFile,
        usage.pageName,
        kind,
        OwnerReticleIdOrFallback(ownerReticleId, templateId),
        std::string(templateId)});
}

std::string PageUsageKey(const std::filesystem::path& pageFile)
{
    return PathKey(NormalizePath(pageFile));
}

void CollectCurrentPageUsage(const mfd::PageDefinition& page,
                             const std::filesystem::path& pageFile,
                             const std::string_view oldTemplateId,
                             const std::string_view newTemplateId,
                             PageUsageAccumulator& usage)
{
    const std::string normalizedOldTemplateId = NormalizeIdentifier(oldTemplateId);
    const std::string normalizedNewTemplateId = NormalizeIdentifier(newTemplateId);

    for (const mfd::ReticleGroup& reticle : page.staticReticles)
    {
        if (reticle.sourceTemplateId.empty())
        {
            continue;
        }

        const std::string normalizedSourceTemplateId = NormalizeIdentifier(reticle.sourceTemplateId);
        if (normalizedSourceTemplateId == normalizedOldTemplateId)
        {
            AddReferenceAccumulator(
                usage,
                ReticleReferenceKind::PageReticleTemplate,
                pageFile,
                page.name,
                reticle.id,
                reticle.sourceTemplateId);
        }
        else if (normalizedSourceTemplateId == normalizedNewTemplateId)
        {
            AddCollisionAccumulator(
                usage,
                ReticleReferenceKind::PageReticleTemplate,
                pageFile,
                page.name,
                reticle.id,
                reticle.sourceTemplateId);
        }
    }

    for (const auto& strobe : page.strobes)
    {
        if (strobe.reticle.sourceTemplateId.empty())
        {
            continue;
        }

        const std::string normalizedStrobeTemplateId = NormalizeIdentifier(strobe.reticle.sourceTemplateId);
        if (normalizedStrobeTemplateId == normalizedOldTemplateId)
        {
            AddReferenceAccumulator(usage,
                                    ReticleReferenceKind::PageStrobeTemplate,
                                    pageFile,
                                    page.name,
                                    strobe.reticle.id,
                                    strobe.reticle.sourceTemplateId);
        }
        else if (normalizedStrobeTemplateId == normalizedNewTemplateId)
        {
            AddCollisionAccumulator(usage,
                                    ReticleReferenceKind::PageStrobeTemplate,
                                    pageFile,
                                    page.name,
                                    strobe.reticle.id,
                                    strobe.reticle.sourceTemplateId);
        }
    }

    for (const auto& binding : page.dynamicReticleBindings)
    {
        const std::string normalizedDynamicTemplateId = NormalizeIdentifier(binding.templateId);
        if (normalizedDynamicTemplateId == normalizedOldTemplateId)
        {
            AddReferenceAccumulator(usage,
                                    ReticleReferenceKind::PageDynamicTemplate,
                                    pageFile,
                                    page.name,
                                    {},
                                    binding.templateId);
        }
        else if (normalizedDynamicTemplateId == normalizedNewTemplateId)
        {
            AddCollisionAccumulator(usage,
                                    ReticleReferenceKind::PageDynamicTemplate,
                                    pageFile,
                                    page.name,
                                    {},
                                    binding.templateId);
        }
    }
}

std::size_t RenamePageTemplateReferences(mfd::PageDefinition& page,
                                         const std::string_view oldTemplateId,
                                         const std::string_view newTemplateId)
{
    const std::string normalizedOldTemplateId = NormalizeIdentifier(oldTemplateId);
    std::size_t updatedReferenceCount = 0U;

    for (mfd::ReticleGroup& reticle : page.staticReticles)
    {
        if (NormalizeIdentifier(reticle.sourceTemplateId) != normalizedOldTemplateId)
        {
            continue;
        }

        reticle.sourceTemplateId = std::string(newTemplateId);
        ++updatedReferenceCount;
    }

    for (auto& strobe : page.strobes)
    {
        if (NormalizeIdentifier(strobe.reticle.sourceTemplateId) != normalizedOldTemplateId)
        {
            continue;
        }

        strobe.reticle.sourceTemplateId = std::string(newTemplateId);
        ++updatedReferenceCount;
    }

    for (auto& binding : page.dynamicReticleBindings)
    {
        if (NormalizeIdentifier(binding.templateId) != normalizedOldTemplateId)
        {
            continue;
        }

        binding.templateId = std::string(newTemplateId);
        ++updatedReferenceCount;
    }

    return updatedReferenceCount;
}

json& ExtractMutablePageNode(json& document)
{
    if (document.is_object() &&
        document.contains("page") &&
        document.at("page").is_object())
    {
        return document.at("page");
    }

    return document;
}

void RewriteTemplateReferenceField(json& node,
                                   const std::string_view normalizedOldTemplateId,
                                   const std::string_view newTemplateId,
                                   std::size_t& updatedReferenceCount)
{
    if (!node.is_object() || !node.contains("template"))
    {
        return;
    }

    if (!node.at("template").is_string())
    {
        throw std::runtime_error("Page reticle template fields must be strings.");
    }

    if (NormalizeIdentifier(node.at("template").get<std::string>()) != normalizedOldTemplateId)
    {
        return;
    }

    node["template"] = std::string(newTemplateId);
    ++updatedReferenceCount;
}

std::size_t RewritePageTemplateReferences(json& document,
                                          const std::string_view oldTemplateId,
                                          const std::string_view newTemplateId)
{
    json& pageNode = ExtractMutablePageNode(document);
    if (!pageNode.is_object())
    {
        throw std::runtime_error("Page JSON must contain one object root or one {\"page\": {...}} wrapper.");
    }

    const std::string normalizedOldTemplateId = NormalizeIdentifier(oldTemplateId);
    std::size_t updatedReferenceCount = 0U;

    if (pageNode.contains("staticReticles"))
    {
        if (!pageNode.at("staticReticles").is_array())
        {
            throw std::runtime_error("Page staticReticles field must be a JSON array.");
        }

        for (auto& reticleNode : pageNode.at("staticReticles"))
        {
            RewriteTemplateReferenceField(reticleNode, normalizedOldTemplateId, newTemplateId, updatedReferenceCount);
        }
    }

    if (pageNode.contains("strobes"))
    {
        if (!pageNode.at("strobes").is_array())
        {
            throw std::runtime_error("Page strobes field must be a JSON array.");
        }

        for (auto& strobeNode : pageNode.at("strobes"))
        {
            RewriteTemplateReferenceField(strobeNode, normalizedOldTemplateId, newTemplateId, updatedReferenceCount);
        }
    }

    if (pageNode.contains("strobe"))
    {
        if (!pageNode.at("strobe").is_object())
        {
            throw std::runtime_error("Page strobe field must be a JSON object.");
        }

        RewriteTemplateReferenceField(pageNode.at("strobe"), normalizedOldTemplateId, newTemplateId, updatedReferenceCount);
    }

    if (pageNode.contains("_editor"))
    {
        if (!pageNode.at("_editor").is_object())
        {
            throw std::runtime_error("Page _editor field must be a JSON object.");
        }
    }

    if (pageNode.contains("dynamicReticleBindings"))
    {
        if (!pageNode.at("dynamicReticleBindings").is_array())
        {
            throw std::runtime_error("Page dynamicReticleBindings field must be a JSON array.");
        }

        for (auto& bindingNode : pageNode.at("dynamicReticleBindings"))
        {
            if (!bindingNode.is_object())
            {
                throw std::runtime_error("Page dynamicReticleBindings entries must be JSON objects.");
            }

            if (!bindingNode.contains("templateId") || !bindingNode.at("templateId").is_string())
            {
                throw std::runtime_error("Page dynamicReticleBindings.templateId fields must be strings.");
            }

            if (NormalizeIdentifier(bindingNode.at("templateId").get<std::string>()) == normalizedOldTemplateId)
            {
                bindingNode["templateId"] = std::string(newTemplateId);
                ++updatedReferenceCount;
            }
        }
    }

    return updatedReferenceCount;
}

/** @brief Recognizes a widget definition asset with the same convention as the reference index. */
bool IsWidgetDefinitionDocument(const json& document)
{
    return document.is_object() && document.contains("schemaVersion") && document.contains("visuals");
}

std::size_t RewriteWidgetTemplateReferences(json& document,
                                            const std::string_view oldTemplateId,
                                            const std::string_view newTemplateId)
{
    json& visuals = document.at("visuals");
    if (!visuals.is_array())
    {
        throw std::runtime_error("Widget visuals field must be a JSON array.");
    }

    const std::string normalizedOldTemplateId = NormalizeIdentifier(oldTemplateId);
    std::size_t updatedReferenceCount = 0U;
    for (auto& visualNode : visuals)
    {
        if (visualNode.is_object() && visualNode.contains("reticle"))
        {
            RewriteTemplateReferenceField(
                visualNode.at("reticle"), normalizedOldTemplateId, newTemplateId, updatedReferenceCount);
        }
    }

    return updatedReferenceCount;
}

/** @brief Folder the loader lists for reticle templates; the folder of the renamed file when the window names none. */
std::filesystem::path ReticleLibraryFolder(const mfd::LoadedWindowConfiguration& loaded,
                                           const std::filesystem::path& currentTemplateFile)
{
    return loaded.window.reticleLibraryFolder.empty() ? currentTemplateFile.parent_path()
                                                      : loaded.window.reticleLibraryFolder;
}

std::filesystem::path PreferredRenamedTemplateFile(const mfd::LoadedWindowConfiguration& loaded,
                                                   const std::filesystem::path& currentTemplateFile,
                                                   const std::string_view newTemplateId)
{
    return NormalizePath(DefaultTemplateFilePath(ReticleLibraryFolder(loaded, currentTemplateFile), newTemplateId));
}

/**
 * @brief Tells whether a template file sits directly in the reticle library folder.
 * @note The loader lists that folder without recursion: a template stored anywhere else is not loaded,
 * and every page that references it then fails with an unknown template.
 */
bool IsDirectlyInReticleLibraryFolder(const std::filesystem::path& templateFile,
                                      const mfd::LoadedWindowConfiguration& loaded,
                                      const std::filesystem::path& currentTemplateFile)
{
    // A sibling built in the folder spells the folder like the parent of the tested file, whatever
    // trailing separator the window asset carries.
    const std::filesystem::path sibling =
        NormalizePath(ReticleLibraryFolder(loaded, currentTemplateFile) / templateFile.filename());
    return PathsEqual(templateFile.parent_path(), sibling.parent_path());
}

/** @brief Name of the page of the open window stored in @p pageFile; the file stem when no page matches. */
std::string CurrentPageName(const mfd::LoadedWindowConfiguration& loaded,
                            const EditorFileLayout& files,
                            const std::filesystem::path& pageFile)
{
    const std::size_t pageCount = std::min(files.pageFiles.size(), loaded.document.pages.size());
    for (std::size_t pageIndex = 0U; pageIndex < pageCount; ++pageIndex)
    {
        if (PathsEqual(files.pageFiles[pageIndex], pageFile))
        {
            return PageNameOrFallback(loaded.document.pages[pageIndex].name, pageFile);
        }
    }

    return pageFile.stem().string();
}

/**
 * @brief Tells whether the saved project holds the file of one template of the open document.
 * @param templateKey Key of the template in the loaded library.
 * @note A tracked template is saved when its tracked file exists. An untracked one is either a template
 * the loader named after its file because the JSON declares no id, stored as `<key>.json`, or a
 * template that only the document holds; the default file name Save would use is accepted as well.
 */
bool IsTemplateSavedOnDisk(const mfd::LoadedWindowConfiguration& loaded,
                           const EditorFileLayout& files,
                           const std::string_view templateKey)
{
    if (const std::optional<std::filesystem::path> trackedFile = FindTrackedTemplateFile(files, templateKey, nullptr);
        trackedFile.has_value())
    {
        return PathExists(*trackedFile);
    }

    const std::filesystem::path& libraryFolder = loaded.window.reticleLibraryFolder;
    return PathExists(libraryFolder / (std::string(templateKey) + ".json")) ||
           PathExists(DefaultTemplateFilePath(libraryFolder, templateKey));
}

/**
 * @brief Names the first reticle template that a page references and that exists in the open document only.
 * @param normalizedOldTemplateId Renamed id, skipped: its template is written together with the page.
 * @param normalizedNewTemplateId Requested id, skipped: a reference to it is reported as a collision.
 * @return The template id as the page spells it, or no value.
 * @note A reference to a template the document does not hold is left to the serializer, which refuses it.
 */
std::optional<std::string> FindUnsavedTemplateOfPage(const mfd::PageDefinition& page,
                                                     const mfd::LoadedWindowConfiguration& loaded,
                                                     const EditorFileLayout& files,
                                                     const std::string_view normalizedOldTemplateId,
                                                     const std::string_view normalizedNewTemplateId)
{
    std::vector<std::string_view> referencedTemplateIds;
    referencedTemplateIds.reserve(page.staticReticles.size() + page.strobes.size() + page.dynamicReticleBindings.size());
    for (const mfd::ReticleGroup& reticle : page.staticReticles)
    {
        referencedTemplateIds.push_back(reticle.sourceTemplateId);
    }
    for (const auto& strobe : page.strobes)
    {
        referencedTemplateIds.push_back(strobe.reticle.sourceTemplateId);
    }
    for (const auto& binding : page.dynamicReticleBindings)
    {
        referencedTemplateIds.push_back(binding.templateId);
    }

    // One file probe per template, however many instances the page holds.
    std::unordered_set<std::string> probedTemplateIds;
    probedTemplateIds.reserve(referencedTemplateIds.size());
    for (const std::string_view templateId : referencedTemplateIds)
    {
        const std::string normalizedTemplateId = NormalizeIdentifier(templateId);
        if (normalizedTemplateId.empty() || normalizedTemplateId == normalizedOldTemplateId ||
            normalizedTemplateId == normalizedNewTemplateId)
        {
            continue;
        }
        if (!probedTemplateIds.insert(normalizedTemplateId).second)
        {
            continue;
        }

        std::string templateKey;
        if (FindTemplateById(loaded, templateId, &templateKey) != nullptr &&
            !IsTemplateSavedOnDisk(loaded, files, templateKey))
        {
            return std::string(templateId);
        }
    }

    return std::nullopt;
}

/**
 * @brief Describes the first asset that a page needs and that exists in the open document only.
 * @return `reticle template '<id>'` or `widget definition '<id>'`, or no value when the saved project
 * already holds everything the page references.
 * @note The rename serializes such a page from the document over its saved JSON. A reference to an
 * unsaved asset would then be written to disk before the asset itself, and the saved window would no
 * longer load if the session ended without a Save.
 */
std::optional<std::string> FindUnsavedPageDependency(const mfd::PageDefinition& page,
                                                     const mfd::LoadedWindowConfiguration& loaded,
                                                     const EditorFileLayout& files,
                                                     const std::string_view normalizedOldTemplateId,
                                                     const std::string_view normalizedNewTemplateId)
{
    if (const std::optional<std::string> templateId =
            FindUnsavedTemplateOfPage(page, loaded, files, normalizedOldTemplateId, normalizedNewTemplateId);
        templateId.has_value())
    {
        return "reticle template '" + *templateId + "'";
    }

    for (const mfd::api1::WidgetInstance& widget : page.widgets)
    {
        if (widget.definition != nullptr && !widget.definition->sourceFile.empty() &&
            !PathExists(widget.definition->sourceFile))
        {
            return "widget definition '" + widget.definition->id + "'";
        }
    }

    return std::nullopt;
}

/**
 * @brief Says why a file whose scan failed blocks the rename of one template.
 * @param file File reported by the scan error.
 * @param templateId Id being renamed.
 * @param templateFileName Name of the JSON file of that template.
 * @return What is known: the name the file mentions, or that it could not be checked. No value when the
 * file was read completely and names neither the id nor the file: it cannot hide a reference.
 */
std::optional<std::string> DescribeBlockingScanError(const std::filesystem::path& file,
                                                     const std::string& templateId,
                                                     const std::string& templateFileName)
{
    const ScanErrorMention idMention = ProbeScanErrorFile(file, templateId);
    if (idMention == ScanErrorMention::Present)
    {
        return "it mentions '" + templateId + "'";
    }

    const ScanErrorMention fileNameMention = ProbeScanErrorFile(file, templateFileName);
    if (fileNameMention == ScanErrorMention::Present)
    {
        return "it mentions '" + templateFileName + "'";
    }
    if (idMention == ScanErrorMention::Unknown || fileNameMention == ScanErrorMention::Unknown)
    {
        return "it could not be checked for references to '" + templateId + "'";
    }

    return std::nullopt;
}

/**
 * @brief Reads the id the loader gives one JSON document stored in @p file.
 * @return The declared `id`, or the file stem when `id` is absent or empty, exactly as the library loader
 * does. No value for a document that is not a reticle template, or whose `id` is not a string: the loader
 * refuses such a file, so it cannot be a competing template.
 */
std::optional<LoaderTemplateId> ReadLoaderTemplateId(const json& document, const std::filesystem::path& file)
{
    if (!document.is_object() || !document.contains("elements") || !document.at("elements").is_array())
    {
        return std::nullopt;
    }

    if (document.contains("id"))
    {
        if (!document.at("id").is_string())
        {
            return std::nullopt;
        }

        std::string declaredId = document.at("id").get<std::string>();
        if (!declaredId.empty())
        {
            return LoaderTemplateId {std::move(declaredId), false};
        }
    }

    return LoaderTemplateId {file.stem().string(), true};
}

/**
 * @brief Tells whether the collision scan may parse one JSON file.
 * @return `false` for a file of unknown size or above the per-file budget: the reference scan of the
 * same tree has already reported it, and a file the loader refuses cannot be a competing template.
 * @throws std::runtime_error When the total budget of the scan is spent.
 */
bool AdmitCollisionCandidate(const std::filesystem::directory_entry& entry, internal::AssetTreeScanMeter& meter)
{
    std::error_code sizeError;
    const std::uintmax_t bytes = entry.file_size(sizeError);
    if (sizeError)
    {
        return false;
    }

    const internal::JsonScanVerdict verdict = meter.AdmitJson(bytes);
    if (verdict == internal::JsonScanVerdict::StopScan)
    {
        throw std::runtime_error(internal::StoppedScanMessage(internal::AssetTreeScanBudget {}));
    }

    return verdict == internal::JsonScanVerdict::Parse;
}

std::optional<TemplateIdCollision> FindTemplateIdCollision(const std::filesystem::path& assetsRoot,
                                                           const std::string_view newTemplateId,
                                                           const std::filesystem::path& excludedFile)
{
    const std::string normalizedNewTemplateId = NormalizeIdentifier(newTemplateId);
    // Second walk of the tree the reference scan just bounded: it stops on the same rules.
    internal::AssetTreeScanMeter meter {internal::AssetTreeScanBudget {}};

    const internal::AssetTreeJsonListing listing =
        internal::ListAssetTreeJsonFiles(assetsRoot, meter, internal::FileSystemFolderReader {});
    if (!listing.errors.empty())
    {
        // A folder or a link that was not read may hold a template with the new id.
        const AssetScanError& walkError = listing.errors.front();
        throw std::runtime_error(walkError.message + " (" + walkError.file.string() + ")");
    }
    if (listing.stopped)
    {
        throw std::runtime_error(internal::StoppedScanMessage(internal::AssetTreeScanBudget {}));
    }

    for (const std::filesystem::directory_entry& entry : listing.files)
    {
        const std::filesystem::path entryPath = NormalizePath(entry.path());
        if (PathsEqual(entryPath, excludedFile) || !AdmitCollisionCandidate(entry, meter))
        {
            continue;
        }

        try
        {
            const std::optional<LoaderTemplateId> templateId = ReadLoaderTemplateId(LoadJsonFile(entryPath), entryPath);
            if (templateId.has_value() && NormalizeIdentifier(templateId->id) == normalizedNewTemplateId)
            {
                return TemplateIdCollision {entryPath, templateId->isFileName};
            }
        }
        catch (const std::exception&)
        {
            // The reference scan of the same tree reports this file; it cannot be a template that loads.
            continue;
        }
    }

    return std::nullopt;
}

} // namespace

RenameReticlePlan ReticleRenameService::BuildPlan(const mfd::LoadedWindowConfiguration& loaded,
                                                  const EditorFileLayout& files,
                                                  const RenameReticleRequest& request) const
{
    RenameReticlePlan plan;
    plan.assetsRoot = NormalizePath(request.assetsRoot);
    plan.renameTemplateFile = request.renameTemplateFile;

    try
    {
        const std::string requestedOldTemplateId = TrimAsciiWhitespace(request.oldTemplateId);
        const std::string requestedNewTemplateId = TrimAsciiWhitespace(request.newTemplateId);
        if (NormalizeIdentifier(requestedOldTemplateId).empty())
        {
            throw std::runtime_error("No reticle template is selected.");
        }
        if (NormalizeIdentifier(requestedNewTemplateId).empty())
        {
            throw std::runtime_error("The new reticle template id cannot be empty.");
        }
        if (NormalizeIdentifier(requestedOldTemplateId) == NormalizeIdentifier(requestedNewTemplateId))
        {
            throw std::runtime_error("Choose a different reticle template id before applying the global rename.");
        }
        // Judged as typed, before trimming: an id that Save refuses is never repaired into another one.
        if (!internal::IsPortableAssetIdentifier(request.newTemplateId))
        {
            throw std::runtime_error(internal::NonPortableTemplateIdMessage(request.newTemplateId) +
                                     internal::PortableAssetIdentifierRule());
        }

        std::string currentTemplateKey;
        const mfd::ReticleGroup* currentTemplate = FindTemplateById(loaded, requestedOldTemplateId, &currentTemplateKey);
        if (currentTemplate == nullptr)
        {
            throw std::runtime_error("The selected reticle template does not exist in the current editor document.");
        }
        // Files on disk are scanned further down; a template that exists in the document only is found here.
        if (internal::ReticleLibraryIdExistsNormalized(loaded.document.reticleLibrary, requestedNewTemplateId))
        {
            throw std::runtime_error(
                "Refusing the rename because the current editor document already holds a reticle template with id '" +
                requestedNewTemplateId + "'. Choose a different id.");
        }

        plan.oldReticleName = currentTemplate->id.empty() ? currentTemplateKey : currentTemplate->id;
        plan.newReticleName = requestedNewTemplateId;

        const std::optional<std::filesystem::path> trackedTemplateFile =
            FindTrackedTemplateFile(files, currentTemplateKey, nullptr);
        if (!trackedTemplateFile.has_value())
        {
            throw std::runtime_error("The selected reticle template does not expose a tracked source JSON file.");
        }

        plan.currentTemplateFile = NormalizePath(*trackedTemplateFile);
        plan.targetTemplateFile = request.renameTemplateFile
                                      ? PreferredRenamedTemplateFile(loaded, plan.currentTemplateFile, plan.newReticleName)
                                      : plan.currentTemplateFile;

        if (plan.assetsRoot.empty() || !PathExists(plan.assetsRoot))
        {
            throw std::runtime_error("The scanned assets root does not exist.");
        }
        if (plan.currentTemplateFile.empty() || !PathExists(plan.currentTemplateFile))
        {
            throw std::runtime_error("The selected reticle template JSON file could not be found on disk.");
        }
        if (!IsPathInsideRoot(plan.currentTemplateFile, plan.assetsRoot))
        {
            throw std::runtime_error("Refusing to rename one reticle template JSON outside the protected scanned assets root.");
        }
        if (!IsPathInsideRoot(plan.targetTemplateFile, plan.assetsRoot))
        {
            throw std::runtime_error("Refusing to move the reticle template JSON outside the protected scanned assets root.");
        }
        if (request.renameTemplateFile &&
            !IsDirectlyInReticleLibraryFolder(plan.targetTemplateFile, loaded, plan.currentTemplateFile))
        {
            throw std::runtime_error(
                "Refusing to move the reticle template JSON outside the reticle library folder: " +
                plan.targetTemplateFile.string());
        }
        if (request.renameTemplateFile &&
            !PathsEqual(plan.currentTemplateFile, plan.targetTemplateFile) &&
            PathExists(plan.targetTemplateFile))
        {
            throw std::runtime_error(
                "Refusing to rename the reticle template file because the target path already exists: " +
                plan.targetTemplateFile.string());
        }

        const AssetReferenceIndex index = referenceIndexService_.BuildIndex(AssetReferenceIndexRequest {plan.assetsRoot});

        std::unordered_set<std::string> currentPageFileKeys;
        currentPageFileKeys.reserve(files.pageFiles.size());
        for (const std::filesystem::path& pageFile : files.pageFiles)
        {
            if (!pageFile.empty())
            {
                currentPageFileKeys.insert(PageUsageKey(pageFile));
            }
        }

        std::vector<const AssetScanError*> unreadableCurrentPages;
        for (const AssetScanError& errorEntry : index.errors)
        {
            const std::string errorFileKey = PageUsageKey(errorEntry.file);
            if (PathsEqual(errorEntry.file, plan.currentTemplateFile))
            {
                continue;
            }
            if (currentPageFileKeys.find(errorFileKey) != currentPageFileKeys.end())
            {
                // Judged below, once the pages that the rename rewrites from the document are known.
                if (errorEntry.impact == AssetScanErrorImpact::ReferencesMayBeIncomplete)
                {
                    unreadableCurrentPages.push_back(&errorEntry);
                }
                continue;
            }

            if (errorEntry.impact == AssetScanErrorImpact::ContentOnly)
            {
                // Page reticle lists and template ids were read, so this defect cannot hide a reference.
                plan.warnings.push_back("Ignored unrelated scan issue in " + errorEntry.file.string() + ": " +
                                        errorEntry.message);
                continue;
            }

            // A scan that was cut short is reported on the scanned root: no file is at fault.
            if (PathsEqual(errorEntry.file, plan.assetsRoot))
            {
                throw std::runtime_error(
                    "Safe global reticle rename requires a complete scan of the assets root. The scan was cut short, so "
                    "references to '" + plan.oldReticleName + "' may be missing from this review. Scan error: " +
                    errorEntry.file.string() + " (" + errorEntry.message + ")");
            }

            // A file that could not be scanned may be a page or a widget wherever it is stored: its
            // folder proves nothing. Only content that never names this template id or its JSON file does.
            const std::optional<std::string> blockingReason = DescribeBlockingScanError(
                errorEntry.file, plan.oldReticleName, plan.currentTemplateFile.filename().string());
            if (!blockingReason.has_value())
            {
                plan.warnings.push_back(
                    "Skipped one invalid JSON file that does not mention this reticle: " +
                        errorEntry.file.string() + " (" + errorEntry.message + ")");
                continue;
            }

            throw std::runtime_error(
                "Safe global reticle rename requires valid page and reticle JSON files under the scanned assets root. "
                "Fix this file first because " + *blockingReason +
                ". Scan error: " +
                errorEntry.file.string() + " (" + errorEntry.message + ")");
        }

        if (const std::optional<TemplateIdCollision> existingTemplate =
                FindTemplateIdCollision(plan.assetsRoot, plan.newReticleName, plan.currentTemplateFile);
            existingTemplate.has_value())
        {
            throw std::runtime_error(
                "Refusing the rename because another reticle template already uses id '" + plan.newReticleName +
                "': " + existingTemplate->file.string() +
                (existingTemplate->idIsFileName ? " (the file declares no id, so its file name is its id)" : ""));
        }

        const std::string normalizedOldTemplateId = NormalizeIdentifier(plan.oldReticleName);
        const std::string normalizedNewTemplateId = NormalizeIdentifier(plan.newReticleName);

        std::unordered_map<std::string, PageUsageAccumulator> usageByPage;
        usageByPage.reserve(index.reticles.size() + loaded.document.pages.size());
        // Pages of the open window that reference the renamed template in the editor: the rename
        // serializes each of them from the document over its saved JSON.
        std::unordered_set<std::string> rewrittenPageKeys;
        rewrittenPageKeys.reserve(loaded.document.pages.size());

        for (int pageIndex = 0; pageIndex < static_cast<int>(loaded.document.pages.size()); ++pageIndex)
        {
            const mfd::PageDefinition& page = loaded.document.pages[static_cast<std::size_t>(pageIndex)];
            const std::filesystem::path pageFile =
                pageIndex < static_cast<int>(files.pageFiles.size()) ? NormalizePath(files.pageFiles[static_cast<std::size_t>(pageIndex)])
                                                                     : std::filesystem::path {};
            PageUsageAccumulator usage;
            CollectCurrentPageUsage(page, pageFile, plan.oldReticleName, plan.newReticleName, usage);
            if (usage.oldReferences.empty() && usage.newReferences.empty())
            {
                continue;
            }

            if (pageFile.empty())
            {
                throw std::runtime_error(
                    "Save the current window before renaming this reticle globally because one current page does not expose a tracked source JSON file.");
            }
            if (!IsPathInsideRoot(pageFile, plan.assetsRoot))
            {
                throw std::runtime_error(
                    "Refusing to rename the reticle globally because current page '" + page.name +
                    "' sits outside the protected scanned assets root.");
            }
            if (!PathExists(pageFile))
            {
                throw std::runtime_error(
                    "Save the current window before renaming this reticle globally because page JSON '" +
                    pageFile.string() + "' does not exist on disk yet.");
            }

            usage.pageFile = pageFile;
            usage.pageName = PageNameOrFallback(page.name, pageFile);
            if (!usage.oldReferences.empty())
            {
                if (const std::optional<std::string> unsavedDependency = FindUnsavedPageDependency(
                        page, loaded, files, normalizedOldTemplateId, normalizedNewTemplateId);
                    unsavedDependency.has_value())
                {
                    throw std::runtime_error(std::string(kSaveOrReloadBeforeReticleRename) + "page '" + usage.pageName +
                                             "' would be rewritten with " + *unsavedDependency +
                                             ", which is not saved on disk yet.");
                }

                rewrittenPageKeys.insert(PageUsageKey(pageFile));
            }
            usageByPage[PageUsageKey(pageFile)] = std::move(usage);
        }

        for (const AssetScanError* errorEntry : unreadableCurrentPages)
        {
            // A page rewritten from the document is replaced as a whole, whatever its saved JSON holds.
            // One that stays on disk must not hide a reference to the renamed template.
            if (rewrittenPageKeys.find(PageUsageKey(errorEntry->file)) == rewrittenPageKeys.end() &&
                ScanErrorFileMayMention(errorEntry->file, plan.oldReticleName))
            {
                throw std::runtime_error(
                    std::string(kSaveOrReloadBeforeReticleRename) + "the saved JSON of page '" +
                    CurrentPageName(loaded, files, errorEntry->file) +
                    "' could not be scanned and may still reference '" + plan.oldReticleName +
                    "'. Scan error: " + errorEntry->file.string() + " (" + errorEntry->message + ")");
            }
        }

        for (const ReticleReference& reference : index.reticles)
        {
            if (!IsTemplateReferenceKind(reference.kind))
            {
                continue;
            }

            const std::filesystem::path pageFile = NormalizePath(reference.ownerFile);
            const std::string pageKey = PageUsageKey(pageFile);
            const std::string normalizedTemplateId = NormalizeIdentifier(reference.templateId);
            if (currentPageFileKeys.find(pageKey) != currentPageFileKeys.end())
            {
                // The document decides what a page of the open window references. A reference that only
                // its saved JSON still holds would keep the old id, because that page is not rewritten.
                if (normalizedTemplateId == normalizedOldTemplateId &&
                    rewrittenPageKeys.find(pageKey) == rewrittenPageKeys.end())
                {
                    throw std::runtime_error(
                        std::string(kSaveOrReloadBeforeReticleRename) + "page '" +
                        CurrentPageName(loaded, files, pageFile) + "' still references '" + plan.oldReticleName +
                        "' on disk but no longer in the editor: " + pageFile.string());
                }
                continue;
            }

            if (normalizedTemplateId != normalizedOldTemplateId &&
                normalizedTemplateId != normalizedNewTemplateId)
            {
                continue;
            }

            auto& usage = usageByPage[pageKey];
            if (normalizedTemplateId == normalizedOldTemplateId)
            {
                AddReferenceAccumulator(
                    usage,
                    reference.kind,
                    pageFile,
                    reference.pageName,
                    reference.reticleId,
                    reference.templateId);
            }
            else
            {
                AddCollisionAccumulator(
                    usage,
                    reference.kind,
                    pageFile,
                    reference.pageName,
                    reference.reticleId,
                    reference.templateId);
            }
        }

        AppendUniquePath(plan.filesToModify, plan.targetTemplateFile);

        for (const auto& entry : usageByPage)
        {
            const PageUsageAccumulator& usage = entry.second;
            if (usage.oldReferences.empty())
            {
                continue;
            }

            plan.references.insert(plan.references.end(), usage.oldReferences.begin(), usage.oldReferences.end());
            plan.collisions.insert(plan.collisions.end(), usage.newReferences.begin(), usage.newReferences.end());
            AppendUniquePath(plan.filesToModify, usage.pageFile);
        }

        if (request.renameTemplateFile && !PathsEqual(plan.currentTemplateFile, plan.targetTemplateFile))
        {
            AppendUniquePath(plan.filesToDelete, plan.currentTemplateFile);
        }

        plan.warnings.push_back(
            "This rename may change generated template transport ids, mappingHash values, and generated client API names.");
        if (request.renameTemplateFile)
        {
            plan.warnings.push_back(
                "When the template JSON file moves, relative image paths are rewritten from the new file location.");
        }

        SortPaths(plan.filesToModify);
        SortPaths(plan.filesToDelete);
        SortReferences(plan.references);
        SortCollisions(plan.collisions);

        if (!plan.collisions.empty())
        {
            throw std::runtime_error(
                "Refusing the rename because at least one page already references target template id '" +
                plan.newReticleName + "'.");
        }
        // The commit refuses the same links; the review says so before the user confirms.
        std::string linkRefusal = internal::DescribeFirstLinkOnAssetPaths(plan.filesToModify, plan.assetsRoot);
        if (linkRefusal.empty())
        {
            linkRefusal = internal::DescribeFirstLinkOnAssetPaths(plan.filesToDelete, plan.assetsRoot);
        }
        if (!linkRefusal.empty())
        {
            throw std::runtime_error(linkRefusal);
        }

        plan.canExecute = true;
    }
    catch (const std::exception& exception)
    {
        plan.canExecute = false;
        plan.error = exception.what();
    }

    return plan;
}

bool ReticleRenameService::Execute(const RenameReticlePlan& plan,
                                   mfd::LoadedWindowConfiguration& loaded,
                                   EditorFileLayout& files,
                                   RenameReticleResult* result,
                                   std::string* error,
                                    mfd::AssetFileRevisions* revisions) const
{
    return internal::ExecuteReticleRename(plan, loaded, files, result, error, revisions, {});
}

namespace internal
{
bool ExecuteReticleRename(const RenameReticlePlan& plan,
                          mfd::LoadedWindowConfiguration& loaded,
                          EditorFileLayout& files,
                          RenameReticleResult* result,
                          std::string* error,
                          mfd::AssetFileRevisions* revisions,
                          const FileCommitCheckpoint& checkpoint)
{
    try
    {
        if (!plan.canExecute)
        {
            throw std::runtime_error(plan.error.empty() ? "The reticle rename plan cannot execute." : plan.error);
        }

        std::string currentTemplateKey;
        const mfd::ReticleGroup* currentTemplate = FindTemplateById(loaded, plan.oldReticleName, &currentTemplateKey);
        if (currentTemplate == nullptr)
        {
            throw std::runtime_error("The targeted reticle template no longer exists in the current editor document.");
        }

        std::string trackedTemplateKey;
        const std::optional<std::filesystem::path> trackedTemplateFile =
            FindTrackedTemplateFile(files, plan.oldReticleName, &trackedTemplateKey);
        if (!trackedTemplateFile.has_value() || !PathsEqual(*trackedTemplateFile, plan.currentTemplateFile))
        {
            throw std::runtime_error("The targeted reticle template JSON file no longer matches the tracked editor layout.");
        }

        if (!PathExists(plan.currentTemplateFile))
        {
            throw std::runtime_error("The targeted reticle template JSON file no longer exists on disk.");
        }
        // The plan was reviewed against an earlier document: never replace a template that took the id since.
        if (internal::ReticleLibraryIdExistsNormalized(loaded.document.reticleLibrary, plan.newReticleName))
        {
            throw std::runtime_error("The rename plan is out of date: reticle template id '" + plan.newReticleName +
                                     "' is now used by another template of the current editor document.");
        }

        mfd::ReticleGroup renamedTemplate = *currentTemplate;
        renamedTemplate.id = plan.newReticleName;
        renamedTemplate.sourceTemplateId.clear();

        mfd::ReticleLibrary serializedLibrary = loaded.document.reticleLibrary;
        serializedLibrary.erase(currentTemplateKey);
        serializedLibrary.erase(plan.newReticleName);
        serializedLibrary.emplace(plan.newReticleName, renamedTemplate);

        std::unordered_map<std::string, int> currentPageIndexByFile;
        currentPageIndexByFile.reserve(files.pageFiles.size());
        for (int pageIndex = 0; pageIndex < static_cast<int>(files.pageFiles.size()); ++pageIndex)
        {
            currentPageIndexByFile.emplace(PageUsageKey(files.pageFiles[static_cast<std::size_t>(pageIndex)]), pageIndex);
        }

        std::vector<PendingWrite> writes;
        writes.reserve(plan.filesToModify.size());
        std::unordered_set<std::string> updatedPageKeys;
        updatedPageKeys.reserve(plan.references.size());

        writes.push_back(PendingWrite {
            plan.targetTemplateFile,
            SerializeReticleTemplateToJsonString(renamedTemplate, plan.targetTemplateFile.parent_path()),
            false});

        for (const std::filesystem::path& file : plan.filesToModify)
        {
            const std::filesystem::path normalizedFile = NormalizePath(file);
            if (PathsEqual(normalizedFile, plan.targetTemplateFile))
            {
                continue;
            }

            const auto currentPageIterator = currentPageIndexByFile.find(PageUsageKey(normalizedFile));
            if (currentPageIterator != currentPageIndexByFile.end())
            {
                const int currentPageIndex = currentPageIterator->second;
                if (currentPageIndex < 0 || currentPageIndex >= static_cast<int>(loaded.document.pages.size()))
                {
                    throw std::runtime_error("The targeted current page no longer exists in the editor document.");
                }

                mfd::PageDefinition pageCopy = loaded.document.pages[static_cast<std::size_t>(currentPageIndex)];
                if (RenamePageTemplateReferences(pageCopy, plan.oldReticleName, plan.newReticleName) == 0U)
                {
                    continue;
                }

                writes.push_back(PendingWrite {
                    normalizedFile,
                    SerializePageToJsonString(pageCopy, serializedLibrary, files, static_cast<std::size_t>(currentPageIndex)),
                    true});
                updatedPageKeys.insert(PageUsageKey(normalizedFile));
                continue;
            }

            json assetDocument = LoadJsonFile(normalizedFile);
            const bool widgetDefinition = IsWidgetDefinitionDocument(assetDocument);
            const std::size_t rewrittenReferenceCount =
                widgetDefinition
                    ? RewriteWidgetTemplateReferences(assetDocument, plan.oldReticleName, plan.newReticleName)
                    : RewritePageTemplateReferences(assetDocument, plan.oldReticleName, plan.newReticleName);
            if (rewrittenReferenceCount == 0U)
            {
                // The plan found references here. Skipping the file would report success while
                // leaving them on the old template id, so refuse before anything is written.
                throw std::runtime_error(
                    "The references to reticle template '" + plan.oldReticleName +
                    "' planned for this file could not be rewritten and nothing was written. The rename review "
                    "shows a new plan: check it, or use Rescan, then confirm again: " +
                    normalizedFile.string());
            }

            writes.push_back(PendingWrite {
                normalizedFile,
                assetDocument.dump(2) + '\n',
                !widgetDefinition});
            if (!widgetDefinition)
            {
                updatedPageKeys.insert(PageUsageKey(normalizedFile));
            }
        }

        auto updatedPages = loaded.document.pages;
        for (mfd::PageDefinition& page : updatedPages)
        {
            RenamePageTemplateReferences(page, plan.oldReticleName, plan.newReticleName);
        }
        EditorFileLayout updatedFiles = files;
        updatedFiles.templateFiles.erase(trackedTemplateKey);
        updatedFiles.templateFiles.erase(plan.newReticleName);
        updatedFiles.templateFiles.emplace(plan.newReticleName, plan.targetTemplateFile);
        RemovePath(updatedFiles.removedTemplateFiles, plan.currentTemplateFile);
        RemovePath(updatedFiles.removedTemplateFiles, plan.targetTemplateFile);
        RenameReticleResult preparedResult;

        if (result != nullptr)
        {
            preparedResult.modifiedFiles.reserve(writes.size());
            preparedResult.deletedFiles = plan.filesToDelete;
            preparedResult.updatedPageCount = updatedPageKeys.size();
            preparedResult.renamedTemplateFile = !plan.filesToDelete.empty();
            preparedResult.updatedCurrentDocument = true;

            for (const PendingWrite& write : writes)
            {
                preparedResult.modifiedFiles.push_back(write.file);
            }
        }

        std::vector<internal::AssetFileWrite> transactionWrites;
        transactionWrites.reserve(writes.size());
        for (PendingWrite& write : writes)
        {
            const bool newTemplateFile = PathsEqual(write.file, plan.targetTemplateFile) &&
                                         !PathsEqual(plan.currentTemplateFile, plan.targetTemplateFile);
            transactionWrites.push_back({write.file, std::move(write.content), !newTemplateFile});
        }
        // Past this call the files carry the new id: the document follows, cleanup failure or not.
        const AssetCommitOutcome commit =
            CommitAssetFilesReportingCleanup(
                transactionWrites, plan.filesToDelete, checkpoint, revisions, plan.assetsRoot);
        loaded.document.reticleLibrary.swap(serializedLibrary);
        loaded.document.pages.swap(updatedPages);
        files = std::move(updatedFiles);
        if (result != nullptr)
        {
            if (!commit.cleanupFailures.empty())
            {
                preparedResult.warning = IncompleteCleanupMessage(commit);
            }
            *result = std::move(preparedResult);
        }

        if (error != nullptr)
        {
            error->clear();
        }

        return true;
    }
    catch (const std::exception& exception)
    {
        if (error != nullptr)
        {
            *error = exception.what();
        }
        return false;
    }
}
} // namespace internal
} // namespace editor
