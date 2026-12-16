/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
#pragma once

/**
 * @file
 * @brief Central asset reference scanner used by editor rename, import, highlight and diagnostics workflows.
 */

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace editor
{
/**
 * @brief Kinds of non-page asset references discovered while scanning editor assets.
 */
enum class ReticleReferenceKind
{
    PageReticleTemplate,
    PageStrobeTemplate,
    PageDynamicTemplate,
    ReticleImageAsset,
    WindowFontAsset,
    WindowIconAsset,
    PageWidgetDefinition,
    WidgetReticleTemplate
};

/**
 * @brief Kinds of missing assets reported by the reference index.
 */
enum class MissingAssetKind
{
    PageFile,
    ReticleTemplate,
    ImageFile,
    FontFile,
    IconFile,
    WidgetDefinition
};

/**
 * @brief Input options controlling one asset reference scan.
 */
struct AssetReferenceIndexRequest
{
    /** @brief Root folder scanned recursively for source JSON assets. */
    std::filesystem::path assetsRoot;
};

/**
 * @brief One `window -> page` relationship discovered in source assets.
 */
struct PageReference
{
    /** @brief Window JSON file owning the page reference. */
    std::filesystem::path windowFile;
    /** @brief Resolved page JSON path. */
    std::filesystem::path pageFile;
    /** @brief Resolved page name when the page JSON could be parsed. */
    std::string pageName;
    /** @brief Indicates whether the window declares this page as its default page. */
    bool defaultPage = false;
};

/**
 * @brief One asset dependency discovered from a window, page or reticle JSON file.
 *
 * @note The type keeps a generic shape because later editor workflows consume a
 * single dependency stream even when the target is a template, an image, a
 * font, or a window icon.
 */
struct ReticleReference
{
    /** @brief Semantic kind of dependency. */
    ReticleReferenceKind kind = ReticleReferenceKind::PageReticleTemplate;
    /** @brief JSON file owning the dependency. */
    std::filesystem::path ownerFile;
    /** @brief Resolved target asset path when one concrete file exists. */
    std::filesystem::path targetFile;
    /** @brief Page name owning the dependency when relevant. */
    std::string pageName;
    /** @brief Reticle id owning the dependency when relevant. */
    std::string reticleId;
    /** @brief Referenced template id when relevant. */
    std::string templateId;
    /** @brief Referenced primitive id when relevant. */
    std::string primitiveId;
};

/**
 * @brief One missing asset discovered while traversing references.
 */
struct MissingAssetReference
{
    /** @brief Semantic kind of missing dependency. */
    MissingAssetKind kind = MissingAssetKind::PageFile;
    /** @brief File that declared the missing dependency. */
    std::filesystem::path ownerFile;
    /**
     * @brief Resolved missing path when one path was available.
     *
     * @note Template-id-only failures may leave this path empty when no single
     * file target can be resolved yet.
     */
    std::filesystem::path referencedPath;
    /** @brief Page name owning the missing dependency when relevant. */
    std::string pageName;
    /** @brief Reticle id owning the missing dependency when relevant. */
    std::string reticleId;
    /** @brief Referenced template id when relevant. */
    std::string templateId;
    /** @brief Referenced primitive id when relevant. */
    std::string primitiveId;
    /** @brief Human-readable detail attached to the failure. */
    std::string detail;
};

/**
 * @brief Tells whether one scan error can hide page, window or template references.
 */
enum class AssetScanErrorImpact
{
    /** @brief The file or one of its reference lists could not be read, so references may be missing. */
    ReferencesMayBeIncomplete,
    /** @brief The file was read and its reference lists were scanned; only unrelated content is invalid. */
    ContentOnly
};

/**
 * @brief One non-fatal scan error such as invalid JSON, ambiguous metadata or a scan budget reached.
 */
struct AssetScanError
{
    /** @brief File that triggered the scan error; the scanned root when the walk itself did not cover the tree. */
    std::filesystem::path file;
    /** @brief Error message describing the scan failure. */
    std::string message;
    /**
     * @brief Whether the error can hide references.
     * @note Global rename workflows must refuse on `ReferencesMayBeIncomplete` but may only warn on
     * `ContentOnly`, otherwise one unrelated defect blocks every rename under the scanned root.
     */
    AssetScanErrorImpact impact = AssetScanErrorImpact::ReferencesMayBeIncomplete;
};

/**
 * @brief Full result of one asset reference scan.
 */
struct AssetReferenceIndex
{
    /** @brief Window-to-page relationships. */
    std::vector<PageReference> pages;
    /** @brief Non-page asset dependencies. */
    std::vector<ReticleReference> reticles;
    /** @brief Missing assets discovered while walking dependencies. */
    std::vector<MissingAssetReference> missingAssets;
    /** @brief Non-fatal scan errors discovered while parsing files. */
    std::vector<AssetScanError> errors;
};

/**
 * @brief Scans one asset tree and builds the editor reference graph without mutating any file.
 */
class AssetReferenceIndexService
{
public:
    /**
     * @brief Scans the requested asset tree and returns the discovered references.
     * @param request Scan options describing the asset root.
     * @return Structured reference graph, missing assets and scan errors.
     * @note The scan is bounded by `internal::AssetTreeScanBudget`: at most 20,000 files and folders
     * enumerated, JSON files of at most 16 MiB parsed, and at most 64 MiB of JSON parsed in total. A
     * larger file is reported on that file, and a scan stopped by a bound on the asset root, both as
     * `AssetScanErrorImpact::ReferencesMayBeIncomplete`; the references read so far are still returned.
     * @note Links to folders are never followed. Such a link, a folder that cannot be read in full and an
     * entry whose type cannot be read are reported on the asset root; a `*.json` link whose target is
     * missing is reported on the link. All are `ReferencesMayBeIncomplete`.
     */
    [[nodiscard]] AssetReferenceIndex BuildIndex(const AssetReferenceIndexRequest& request) const;
};

/**
 * @brief What the content of a file whose scan failed says about one asset name.
 */
enum class ScanErrorMention
{
    /** @brief The whole file was read and decoded, and it never names the asset. */
    Absent,
    /** @brief The file was read and decoded, and it names the asset. */
    Present,
    /** @brief The content could not be judged: the file may name the asset. */
    Unknown
};

/**
 * @brief Searches a file whose scan failed for one asset name, and says when the search proves nothing.
 * @param file File reported by @ref AssetScanError::file.
 * @param token Identifier or file name being renamed, compared ASCII case-insensitively.
 * @return `Absent` and `Present` only for a file that was read and decoded completely. `Unknown` for
 * every case that @ref ScanErrorFileMayMention reports as a possible mention without having found one:
 * an empty @p token, a path that is not a regular file (the scanned root of a scan cut short), an
 * unreadable or oversized file, undecodable content, or a non-ASCII @p token against non-ASCII content.
 * @note Lets a refusal state what is known: "this file names the asset" or "this file could not be checked".
 */
[[nodiscard]] ScanErrorMention ProbeScanErrorFile(const std::filesystem::path& file, std::string_view token);

/**
 * @brief Tells whether a file whose scan failed may still reference one asset.
 *
 * @details A scan error means the references declared by that file are not fully known. Global
 * rename workflows use this probe to keep blocking only on files that could be affected. The file
 * may not be parseable, so its raw text is searched after a lexical pass that replaces every JSON
 * string escape (unicode escapes and surrogate pairs, escaped solidus, ...) by the characters it
 * denotes: a reference has the same spelling here as once a JSON parser has decoded it.
 *
 * @param file File reported by @ref AssetScanError::file.
 * @param token Identifier or file name being renamed, compared ASCII case-insensitively.
 * @return `false` only when the whole file was read, decoded and never mentions @p token. `true`
 * when it mentions @p token, cannot be read, is not a regular file, exceeds the bounded probe size,
 * or cannot be decoded reliably (NUL bytes, unknown or truncated escape, unpaired surrogate).
 * @note An empty @p token is always reported as mentioned so callers fail safe.
 * @note A @p token holding non-ASCII characters is only dismissed by content that is pure ASCII once
 * decoded, because the case and normalization variants of such characters are not enumerated.
 * @note File-system aliases of a file name (symbolic links, Windows short names) are not detected.
 * @note Same search as @ref ProbeScanErrorFile: `true` for `Present` and for `Unknown`.
 */
[[nodiscard]] bool ScanErrorFileMayMention(const std::filesystem::path& file, std::string_view token);
} // namespace editor
