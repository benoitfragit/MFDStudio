/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
#pragma once

/** @file @brief Internal bounds of the recursive asset-tree scans made for references and collisions. */

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>

#include "EditorAssetReferenceIndexService.h"
#include "mfd/model/RuntimeBudgets.h"

namespace editor::internal
{
/**
 * @brief Files and folders one scan may enumerate.
 * @note An authored tree is small: the largest example tree of this repository holds 55 entries and the
 * whole checkout about 1,300. 20,000 leaves a wide margin for real projects and still stops a scan
 * whose root turned out to be a home folder, a build tree or a drive.
 */
constexpr std::size_t kMaxScannedTreeEntries = 20'000U;

/**
 * @brief Largest JSON file one scan parses.
 * @note The loader's own limit: a larger file cannot be a window, a page, a template or a widget
 * definition that loads. The largest authored JSON of this repository is 68 KiB.
 */
constexpr std::uintmax_t kMaxScannedJsonFileBytes = mfd::runtime_validation::kMaxJsonFileBytes;

/**
 * @brief JSON bytes one scan parses in total.
 * @note Every parsed document is kept until the references are resolved, so this bounds the memory of a
 * scan as well as its duration. All example trees of this repository together hold 0.6 MiB of JSON.
 */
constexpr std::uintmax_t kMaxScannedJsonBytes = 64U * 1024U * 1024U;

/** @brief Bounds of one recursive scan; the defaults are replaced only by deterministic tests. */
struct AssetTreeScanBudget
{
    std::size_t maxEntries = kMaxScannedTreeEntries;
    std::uintmax_t maxJsonFileBytes = kMaxScannedJsonFileBytes;
    std::uintmax_t maxJsonBytes = kMaxScannedJsonBytes;
};

/** @brief What a scan may do with one JSON file. */
enum class JsonScanVerdict
{
    /** @brief The file fits both budgets and has been accounted. */
    Parse,
    /** @brief The file alone exceeds the per-file budget: it is not read and the scan goes on. */
    SkipFile,
    /** @brief The file does not fit what is left of the total budget: the scan must stop. */
    StopScan
};

/**
 * @brief Consumption of one scan budget.
 * @note Pure arithmetic without I/O, shared by every recursive scan so they stop on the same rules.
 */
class AssetTreeScanMeter
{
public:
    /** @param budget Bounds to enforce; copied. */
    explicit AssetTreeScanMeter(const AssetTreeScanBudget& budget) noexcept : budget_(budget) {}

    /**
     * @brief Accounts one enumerated file or folder.
     * @return `false` when the entry budget is already spent: the scan must stop without reading the entry.
     */
    [[nodiscard]] bool VisitEntry() noexcept
    {
        if (visitedEntries_ >= budget_.maxEntries)
        {
            return false;
        }

        ++visitedEntries_;
        return true;
    }

    /**
     * @brief Decides whether one JSON file may be parsed, and accounts it when it may.
     * @param bytes Size of the file.
     * @return The verdict; only `Parse` consumes the total budget.
     */
    [[nodiscard]] JsonScanVerdict AdmitJson(const std::uintmax_t bytes) noexcept
    {
        if (bytes > budget_.maxJsonFileBytes)
        {
            return JsonScanVerdict::SkipFile;
        }
        if (bytes > budget_.maxJsonBytes - parsedJsonBytes_)
        {
            return JsonScanVerdict::StopScan;
        }

        parsedJsonBytes_ += bytes;
        return JsonScanVerdict::Parse;
    }

private:
    AssetTreeScanBudget budget_;
    std::size_t visitedEntries_ = 0U;
    /** @brief Never above `budget_.maxJsonBytes`. */
    std::uintmax_t parsedJsonBytes_ = 0U;
};

/** @brief Scan error text for one JSON file above the per-file budget. */
[[nodiscard]] std::string OversizedJsonScanMessage(const AssetTreeScanBudget& budget);

/** @brief Scan error text for a scan stopped by its entry budget or by its total JSON budget. */
[[nodiscard]] std::string StoppedScanMessage(const AssetTreeScanBudget& budget);

/**
 * @brief Builds the reference index of one asset tree within explicit bounds.
 * @param request Scan options describing the asset root.
 * @param budget Bounds of the scan.
 * @return The index of everything read before a bound was reached. A JSON file above the per-file
 * budget is reported on that file, and a scan stopped by the entry or total budget is reported on the
 * asset root, both as `AssetScanErrorImpact::ReferencesMayBeIncomplete`.
 * @note `AssetReferenceIndexService::BuildIndex` is this function with the default budget.
 */
[[nodiscard]] AssetReferenceIndex BuildAssetReferenceIndex(const AssetReferenceIndexRequest& request,
                                                           const AssetTreeScanBudget& budget);

/**
 * @brief Finds the error telling that a scan did not cover its whole asset tree.
 * @param index Result of the scan.
 * @param assetRoot Root the scan was asked to walk, as given in the scan request.
 * @return The first error recorded on the root itself (scan budget reached, root missing, folder that
 * could not be enumerated), or `nullptr` when the walk reached the end of the tree. An error on one
 * file, such as a JSON above the per-file budget, is not a stopped scan: the walk went on.
 * @note Every consumer that reads the index as the complete list of references must ask this first: a
 * reference missing from a stopped scan is not a reference that does not exist. The returned pointer
 * refers into @p index.
 */
[[nodiscard]] const AssetScanError* FindStoppedScanError(const AssetReferenceIndex& index,
                                                         const std::filesystem::path& assetRoot);
} // namespace editor::internal
