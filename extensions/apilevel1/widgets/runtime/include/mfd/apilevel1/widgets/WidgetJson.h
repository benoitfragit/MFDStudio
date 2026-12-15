#pragma once
#include "mfd/apilevel1/widgets/WidgetModel.h"
#include <functional>
#include <nlohmann/json_fwd.hpp>
namespace mfd::api1
{
/** @brief Source asset root: nearest assets ancestor, otherwise the Window directory. */
MFD_API std::filesystem::path WidgetAssetRoot(const std::filesystem::path& windowFile);
using WidgetVisualParser = std::function<ReticleGroup(const nlohmann::json&, const std::filesystem::path&)>;
/**
 * @brief Reads and parses one widget definition file on behalf of the widget loader.
 * @param file Canonical path of a definition that already passed the loader checks: `.json`
 *        extension, regular file, at most 1 MiB, inside the asset root.
 * @return The parsed JSON document of that file.
 * @note An exception thrown by the reader aborts the load and reaches its caller. An empty reader
 *       makes the loader read the file itself.
 */
using WidgetJsonReader = std::function<nlohmann::json(const std::filesystem::path&)>;
using WidgetVisualSerializer = std::function<nlohmann::json(const ReticleGroup&, const std::filesystem::path&)>;
/** @brief Canonicalize a dependency inside the authored asset root; reject escapes, including symlinks. */
MFD_API std::filesystem::path ResolveWidgetAsset(const std::filesystem::path& baseFolder,
    const std::filesystem::path& assetRoot, const std::string& reference);
MFD_API std::shared_ptr<const WidgetDefinition> LoadWidgetDefinition(const std::filesystem::path& file,
    const std::filesystem::path& assetRoot, const WidgetVisualParser& parseVisual);
MFD_API std::vector<WidgetInstance> ParsePageWidgets(const nlohmann::json& page,
    const std::filesystem::path& baseFolder, const std::filesystem::path& assetRoot, const WidgetVisualParser& parseVisual);
/**
 * @brief Authoring variant using the caller's bounded JSON reader to capture file revisions.
 * @param page Page JSON object; its optional `widgets` member must be an array of at most
 *        `kMaximumWidgetCount` instances.
 * @param baseFolder Folder of the Page file; every `definition` reference is relative to it.
 * @param assetRoot Authored asset root that every resolved definition and resource must stay inside.
 * @param parseVisual Parses the `reticle` of one visual state, given the folder of its definition file.
 * @param readJson Reads each definition file; called once per distinct file of the Page, so a
 *        definition shared by several instances is read once. Empty: the files are read directly.
 * @return The instances in document order, sharing one `WidgetDefinition` per distinct file; empty
 *         when the Page has no `widgets` member.
 * @throws std::exception When the Page or a definition is malformed, over a limit or outside the
 *         asset root, and whatever @p readJson or @p parseVisual throws.
 */
MFD_API std::vector<WidgetInstance> ParsePageWidgets(const nlohmann::json& page,
    const std::filesystem::path& baseFolder, const std::filesystem::path& assetRoot,
    const WidgetVisualParser& parseVisual, const WidgetJsonReader& readJson);
MFD_API nlohmann::json SerializePageWidgets(const std::vector<WidgetInstance>& widgets);
MFD_API nlohmann::json SerializeWidgetDefinition(const WidgetDefinition& definition,
    const WidgetVisualSerializer& serializeVisual);
}
