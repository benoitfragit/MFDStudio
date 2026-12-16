/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
#pragma once

/**
 * @file
 * @brief Reference of the dynamic target grouping: the pairwise grouping LatestBatchPublisher used
 * before it was indexed (with the round-5 changes for a client without transport map), kept to
 * check that the indexed one gives exactly the same groups, and the adversarial key layouts of the
 * identity tests and benchmark.
 */

#include "internal/DynamicTargetIdentity.h"

#include <cstddef>
#include <string_view>
#include <vector>

namespace mfd::client::test
{
/** @brief Work of the pairwise grouping. */
struct PairwiseGroupingOperations
{
    /** @brief Pairs of keys whose pages were compared. */
    std::size_t pageChecks = 0U;
    /** @brief Groups joined. */
    std::size_t joins = 0U;
};

/**
 * @brief Groups @p keyFacets pair by pair: every pair of keys sharing an identity token, and every
 * pair of a key with an unknown wire identity and a key with a runtime id, joins when their pages
 * may be one (see GroupDynamicTargetsSharingAnIdentity for the model).
 * @param keyFacets Facets of the keys.
 * @param operations Counts the pairs compared and the joins.
 * @return For each key, the smallest key of its group.
 */
std::vector<std::size_t> GroupPairwise(const std::vector<mfd::client::internal::DynamicTargetFacets>& keyFacets,
                                       PairwiseGroupingOperations& operations);

/**
 * @brief For each key of @p groups, the smallest key of its group: one form per partition.
 */
std::vector<std::size_t> SmallestKeyOfEachGroup(mfd::client::internal::DynamicTargetGroups& groups);

/** @brief Key layouts that put many keys on one identity (the quadratic cases of the pairwise grouping). */
enum class DynamicTargetLayout
{
    /** @brief One name on many pages given by id only, and once on a page given by name. */
    OneNameOnEveryPageId,
    /** @brief One runtime id on many pages given by name: no two keys match. */
    OneRuntimeIdOnEveryPageName,
    /** @brief One name on pages given by name, by id, and by both: the matches bridge the pages. */
    OneNameBridgingPages,
    /** @brief One name, once without any page, then on many pages. */
    OneNameOnAnyPage,
    /** @brief Names on pages given by id only (unknown wire identity) and runtime ids on those pages. */
    UnknownWireIdentitiesAndRuntimeIds,
    /** @brief Names on one page given by name and id, and the same names on that page given by id only. */
    LearnedPageName,
    /** @brief The full addressing of generated clients, one per reticle: no two keys match. */
    GeneratedClient,
    /** @brief Names on pages given by id only (unknown to a mapped client) and names on many pages given by name. */
    UnknownNamesAndManyPageNames
};

/** @brief Every DynamicTargetLayout, in declaration order. */
extern const DynamicTargetLayout kDynamicTargetLayouts[8];

/** @brief Name of @p layout, for messages and the benchmark table. */
std::string_view DynamicTargetLayoutName(DynamicTargetLayout layout) noexcept;

/** @brief @p count keys in @p layout. */
std::vector<mfd::client::internal::DynamicTargetFacets> MakeDynamicTargetLayout(DynamicTargetLayout layout,
                                                                                std::size_t count);
} // namespace mfd::client::test
