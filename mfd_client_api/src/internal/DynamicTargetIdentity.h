/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
#pragma once

/**
 * @file
 * @brief Internal identity analysis of LatestBatchPublisher: which dynamic reticle addressings of
 * the unsent batch may name one runtime instance.
 *
 * @details Private to `mfd_client_api`. The identity tests and benchmark compile the implementation
 * themselves; the tests define `MFD_CLIENT_COUNT_IDENTITY_OPERATIONS`, which turns on the operation
 * counters. The library is compiled without it, and its counters stay zero at no cost.
 *
 * The analysis models every path a publisher's batch may take, since the publisher does not know
 * which one its send function uses:
 * - in process, CommandProcessor resolves the page by generated id (refusing a page name that
 *   disagrees) or by name, and the reticle by name, else by the alias of its runtime id;
 * - over the wire with a transport map, CommandClient resolves the page the same way and sends the
 *   page id and the runtime id, or for a reticle named without runtime id the FNV-1a wire id of the
 *   page name of the map and the reticle name;
 * - over the wire without transport map (the publisher's own UDP client), CommandClient refuses a
 *   page without generated id, never checks the page name against the id, and derives the wire id
 *   of a named reticle from the page name as the command spells it, empty when it has none.
 * Two addressings may name one reticle when one of these paths may resolve both to it.
 */

#include "mfd/runtime/GeneratedTransportMap.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace mfd::client::internal
{
/**
 * @brief Runtime id CommandClient sends for a reticle addressed by name without runtime id.
 * @param page Page name as CommandClient holds it (normalized here, as NormalizePageName does in the
 * C locale, which MFDStudio never changes).
 * @param name Reticle name (normalized here).
 * @return The derivation of MakeStableNamedRuntimeDynamicId in CommandClient.cpp: FNV-1a of the
 * normalized page, 0x1F and the normalized name, top bit cleared, never 0. Computed in place.
 */
mfd::RuntimeDynamicId DeriveWireRuntimeId(std::string_view page, std::string_view name) noexcept;

/** @brief Addressing of one dynamic reticle as a command spells it; the strings are not owned. */
struct DynamicTargetView
{
    std::string_view page;
    mfd::TransportId pageId = 0U;
    std::string_view reticleName;
    mfd::RuntimeDynamicId runtimeReticleId = 0U;
};

/**
 * @brief Addressing of one dynamic reticle, names normalized (trimmed, lower case), as the runtime
 * and CommandClient compare them; an empty name or a zero id is absent.
 */
struct DynamicTargetFacets
{
    std::string pageName;
    mfd::TransportId pageId = 0U;
    std::string reticleName;
    mfd::RuntimeDynamicId runtimeReticleId = 0U;
};

/** @brief The facets of @p target, normalized. */
DynamicTargetFacets NormalizeDynamicTarget(const DynamicTargetView& target);

/**
 * @brief Disjoint groups of indexes (union-find with path halving).
 * @note Find() and Join() count their work only in a build that counts operations (see the file
 * documentation); FindSteps() and Joins() are zero otherwise.
 */
class DynamicTargetGroups
{
public:
    /** @brief @p count indexes, each in a group of its own. */
    explicit DynamicTargetGroups(std::size_t count);

    /** @brief Number of indexes. */
    [[nodiscard]] std::size_t Size() const noexcept;

    /**
     * @brief Representative of the group of @p index.
     * @pre @p index < Size().
     */
    std::size_t Find(std::size_t index) noexcept;

    /**
     * @brief Merges the groups of @p first and @p second.
     * @pre Both indexes < Size().
     */
    void Join(std::size_t first, std::size_t second) noexcept;

    /** @brief Parent links followed by Find() and Join(). */
    [[nodiscard]] std::size_t FindSteps() const noexcept;

    /** @brief Join() calls. */
    [[nodiscard]] std::size_t Joins() const noexcept;

private:
    std::vector<std::size_t> parents_;
    std::size_t findSteps_ = 0U;
    std::size_t joins_ = 0U;
};

/**
 * @brief Work of one GroupDynamicTargetsSharingAnIdentity() call, zero unless the build counts
 * operations. Joins and find steps are counted by the DynamicTargetGroups it is given.
 */
struct DynamicTargetGroupingOperations
{
    /** @brief Identities indexed: at most three per key, plus one per key in the wire-identity join. */
    std::size_t indexedIdentities = 0U;
    /** @brief Comparisons made by the sorts that index the identities. */
    std::size_t comparisons = 0U;
    /** @brief Binary searches for the keys of one page. */
    std::size_t pageLookups = 0U;
};

/**
 * @brief Joins in @p groups the keys that may name one runtime instance (see the file documentation).
 *
 * @details Two keys may name one instance when they share an identity on pages that may be one
 * page, or when one has an unknown wire identity and the other a runtime id, or a wire id derived
 * from a page name without page id, on pages that may be one. The identities of a key:
 * - in process: its name, else the alias of its runtime id (a name spelling the alias of a runtime
 *   id is that alias; a key with both has both, conservatively);
 * - over the wire: its runtime id; without one, the wire id derived from its page name, or, for a
 *   page given by generated id only, from the page name another key gives that id (mapped client)
 *   and from an empty page name (client without map). A page given by id only with no such name
 *   has an unknown wire identity: it may be any runtime id, or the wire id of any name under any
 *   page name. Two such keys are not compared with each other: whether their names collide under
 *   the page name of the map cannot be known without the map (a documented residual).
 * Two pages may be one unless both keys give page ids and they differ, or only one or none gives a
 * page id and both give page names that differ: a client without map resolves the page by id alone.
 * The groups are the transitive closure of these pairs; they are computed from the identities
 * sorted with their page facets, in O(n log n) for n keys, never pair by pair.
 *
 * @param keyFacets Facets of distinct keys.
 * @param groups Groups of the keys, one index per key; joined in place.
 * @return Operations performed (see DynamicTargetGroupingOperations).
 * @pre groups.Size() == keyFacets.size().
 */
DynamicTargetGroupingOperations GroupDynamicTargetsSharingAnIdentity(const std::vector<DynamicTargetFacets>& keyFacets,
                                                                     DynamicTargetGroups& groups);

/** @brief How AnalyseDynamicTargets() concluded. */
enum class DynamicTargetProof
{
    /** @brief No dynamic reticle target. */
    NoTarget,
    /** @brief Every target has one addressing shape whose different keys are always distinct. */
    DistinctShape,
    /** @brief Every target gives a page id and a runtime id, one-to-one with its names. */
    OneToOneRuntimeIds,
    /** @brief Every target gives a page name and a reticle name only, with distinct wire ids. */
    DistinctNamedWireIds,
    /** @brief The keys were normalized and grouped (GroupDynamicTargetsSharingAnIdentity()). */
    Grouped
};

/** @brief Result of AnalyseDynamicTargets(). */
struct DynamicTargetAnalysis
{
    /** @brief How the analysis concluded. */
    DynamicTargetProof proof = DynamicTargetProof::NoTarget;
    /** @brief Distinct keys, in the order of their first target; empty unless the proof is Grouped. */
    std::vector<DynamicTargetFacets> keys;
    /** @brief Groups of #keys. */
    DynamicTargetGroups groups {0U};
    /** @brief Work of the grouping; zero unless the proof is Grouped and the build counts operations. */
    DynamicTargetGroupingOperations operations;
    /** @brief Targets normalized into strings; counted only in a build that counts operations. */
    std::size_t normalizedTargets = 0U;
    /** @brief GroupDynamicTargetsSharingAnIdentity() calls; counted only in a build that counts operations. */
    std::size_t groupings = 0U;
    /** @brief Cheap proofs given up at their probe limit; counted only in a build that counts operations. */
    std::size_t probeLimitHits = 0U;
};

/**
 * @brief Finds the keys of @p targets that may name one runtime instance.
 *
 * @details Exact, from the cheapest proof to the full grouping, every check falling back to the
 * next one on any doubt:
 * - one addressing shape that carries a runtime id and no reticle name, and not both a page name
 *   and a page id: different keys are always distinct (nothing allocated);
 * - every target gives a page id and a runtime id, and no name spells a runtime id alias: keys are
 *   alone unless two of them share a page id and a runtime id, or a page id and a name (two sorts
 *   of hashes, no string allocated);
 * - every target gives a page name and a reticle name only: keys are alone unless two of them
 *   share a wire id (one sort of wire ids, no string allocated);
 * - otherwise the keys are normalized, deduplicated and grouped by
 *   GroupDynamicTargetsSharingAnIdentity().
 * @param targets Every dynamic reticle target of the batches, in order.
 * @return The proof, and for a grouping the distinct keys and their groups.
 */
DynamicTargetAnalysis AnalyseDynamicTargets(const std::vector<DynamicTargetView>& targets);
} // namespace mfd::client::internal
