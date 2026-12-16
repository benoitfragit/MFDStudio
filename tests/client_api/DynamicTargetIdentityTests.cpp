/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
/**
 * @file
 * @brief Tests of the identity analysis of LatestBatchPublisher: the indexed grouping gives exactly
 * the groups of the pairwise reference, and its work grows near-linearly where the pairwise one is
 * quadratic. Built with MFD_CLIENT_COUNT_IDENTITY_OPERATIONS, so the operation counters are live.
 */

#include "DynamicTargetGroupingReference.h"
#include "internal/DynamicTargetIdentity.h"
#include "mfd/control/internal/DynamicReticleAlias.h"

#include <gtest/gtest.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <iterator>
#include <limits>
#include <random>
#include <string_view>
#include <utility>
#include <string>
#include <vector>

namespace
{
using mfd::client::internal::AnalyseDynamicTargets;
using mfd::client::internal::DeriveWireRuntimeId;
using mfd::client::internal::DynamicTargetAnalysis;
using mfd::client::internal::DynamicTargetFacets;
using mfd::client::internal::DynamicTargetProof;
using mfd::client::internal::DynamicTargetView;
using mfd::client::internal::DynamicTargetGroupingOperations;
using mfd::client::internal::DynamicTargetGroups;
using mfd::client::internal::GroupDynamicTargetsSharingAnIdentity;
using mfd::client::test::DynamicTargetLayout;
using mfd::client::test::PairwiseGroupingOperations;

/** @brief Groups of the indexed grouping, as the smallest key of each key's group, and its work. */
struct IndexedGrouping
{
    std::vector<std::size_t> smallestKeys;
    DynamicTargetGroupingOperations operations;
    std::size_t joins = 0U;
    std::size_t findSteps = 0U;

    /** @brief Every operation counted: identities indexed, comparisons, page lookups, joins and find steps. */
    std::size_t Total() const noexcept
    {
        return operations.indexedIdentities + operations.comparisons + operations.pageLookups + joins + findSteps;
    }
};

IndexedGrouping GroupIndexed(const std::vector<DynamicTargetFacets>& keys)
{
    IndexedGrouping grouping;
    DynamicTargetGroups groups(keys.size());
    grouping.operations = GroupDynamicTargetsSharingAnIdentity(keys, groups);
    grouping.joins = groups.Joins();
    grouping.findSteps = groups.FindSteps();
    grouping.smallestKeys = mfd::client::test::SmallestKeyOfEachGroup(groups);
    return grouping;
}

std::vector<std::size_t> GroupByReference(const std::vector<DynamicTargetFacets>& keys)
{
    PairwiseGroupingOperations operations;
    return mfd::client::test::GroupPairwise(keys, operations);
}

std::string DescribeKeys(const std::vector<DynamicTargetFacets>& keys)
{
    std::string text;
    for (const DynamicTargetFacets& facets : keys)
    {
        text += "{'" + facets.pageName + "' " + std::to_string(facets.pageId) + " '" + facets.reticleName + "' " +
                std::to_string(facets.runtimeReticleId) + "} ";
    }
    return text;
}

/**
 * @brief Draws facets from small sets, so that keys share pages, names and runtime ids often. One
 * value per draw, from the raw `std::mt19937` output, which the standard fixes: the same keys on
 * every compiler (R4V4-05).
 */
class FacetDraw
{
public:
    explicit FacetDraw(const std::uint32_t seed) : generator_(seed) {}

    std::size_t Next(const std::size_t bound) { return static_cast<std::size_t>(generator_() % bound); }

    DynamicTargetFacets Facets()
    {
        static const char* const kPageNames[] = {"", "radar", "map"};
        static const mfd::TransportId kPageIds[] = {0U, 11U, 12U};
        // Names that spell a runtime id alias, and near misses that do not.
        static const char* const kNames[] = {"",
                                             "a",
                                             "b",
                                             "__runtime_dynamic_5",
                                             "__runtime_dynamic_05",
                                             "__runtime_dynamic_0",
                                             "__runtime_dynamic_18446744073709551615",
                                             // 2^64 + 5: an id that wraps to 5 is no alias.
                                             "__runtime_dynamic_18446744073709551621",
                                             "__runtime_dynamic_5x",
                                             "__runtime_dynamic_",
                                             // Two names whose wire ids collide on page `radar`.
                                             "n20xfmy3jga5a",
                                             "igzjejqelsn0c"};
        const mfd::RuntimeDynamicId runtimeIds[] = {0U,
                                                    0U,
                                                    5U,
                                                    6U,
                                                    std::numeric_limits<mfd::RuntimeDynamicId>::max(),
                                                    DeriveWireRuntimeId("radar", "a"),
                                                    DeriveWireRuntimeId("map", "b")};
        DynamicTargetFacets facets;
        facets.pageName = kPageNames[Next(std::size(kPageNames))];
        facets.pageId = kPageIds[Next(std::size(kPageIds))];
        facets.reticleName = kNames[Next(std::size(kNames))];
        facets.runtimeReticleId = runtimeIds[Next(std::size(runtimeIds))];
        return facets;
    }

private:
    std::mt19937 generator_;
};

/** @brief Whether the two keys end in one group. */
bool Grouped(const DynamicTargetFacets& first, const DynamicTargetFacets& second)
{
    const std::vector<std::size_t> smallest = GroupIndexed({first, second}).smallestKeys;
    return smallest[0] == smallest[1];
}
} // namespace

/**
 * @brief F05 (round 5): on random keys drawn from small sets (pages by name, by id, by both or
 * absent; names, runtime ids, alias spellings and their near misses; runtime ids equal to the wire
 * id of a name), the indexed grouping gives exactly the groups of the pairwise reference.
 */
TEST(DynamicTargetIdentityTests, IndexedGroupingMatchesThePairwiseReferenceOnRandomKeys)
{
    FacetDraw draw(20261216U);
    std::size_t groupedKeys = 0U;
    for (std::size_t caseIndex = 0U; caseIndex < 3000U && !testing::Test::HasFailure(); ++caseIndex)
    {
        const std::size_t count = 1U + draw.Next(24U);
        std::vector<DynamicTargetFacets> keys;
        for (std::size_t index = 0U; index < count; ++index)
        {
            keys.push_back(draw.Facets());
        }
        const std::vector<std::size_t> indexed = GroupIndexed(keys).smallestKeys;
        ASSERT_EQ(indexed, GroupByReference(keys)) << "case " << caseIndex << ": " << DescribeKeys(keys);
        for (std::size_t index = 0U; index < count; ++index)
        {
            groupedKeys += indexed[index] != index ? 1U : 0U;
        }
    }
    // The draw must produce groups, not only lone keys.
    EXPECT_GT(groupedKeys, 1000U);
}

/**
 * @brief F05 (round 5): the adversarial layouts, which put many keys on one identity, give exactly
 * the groups of the pairwise reference.
 */
TEST(DynamicTargetIdentityTests, IndexedGroupingMatchesThePairwiseReferenceOnAdversarialLayouts)
{
    for (const DynamicTargetLayout layout : mfd::client::test::kDynamicTargetLayouts)
    {
        for (const std::size_t count : {1U, 2U, 3U, 64U, 1024U})
        {
            SCOPED_TRACE(std::string(mfd::client::test::DynamicTargetLayoutName(layout)) + ", " + std::to_string(count) +
                         " keys");
            const std::vector<DynamicTargetFacets> keys = mfd::client::test::MakeDynamicTargetLayout(layout, count);
            EXPECT_EQ(GroupIndexed(keys).smallestKeys, GroupByReference(keys));
        }
    }
}

/**
 * @brief F05 (round 5): the work of the indexed grouping grows near-linearly on every adversarial
 * layout (at most 6 times more for 4 times more keys, and at most 40 n log2 n operations), where
 * the pairwise reference compares 16 times more pairs for 4 times more keys.
 */
TEST(DynamicTargetIdentityTests, IndexedGroupingWorkGrowsNearLinearly)
{
    for (const DynamicTargetLayout layout : mfd::client::test::kDynamicTargetLayouts)
    {
        const std::string name(mfd::client::test::DynamicTargetLayoutName(layout));
        SCOPED_TRACE(name);
        std::size_t previous = 0U;
        for (const std::size_t count : {256U, 1024U, 4096U})
        {
            const IndexedGrouping grouping = GroupIndexed(mfd::client::test::MakeDynamicTargetLayout(layout, count));
            const std::size_t total = grouping.Total();
            std::cout << "[ counters ] " << name << ", " << count << " keys: " << total << " operations ("
                      << grouping.operations.indexedIdentities << " identities, " << grouping.operations.comparisons
                      << " comparisons, " << grouping.operations.pageLookups << " page lookups, " << grouping.joins
                      << " joins, " << grouping.findSteps << " find steps)\n";
            EXPECT_GT(grouping.operations.comparisons, 0U) << "the operation counters are not compiled in";
            const double bound = 40.0 * static_cast<double>(count) * std::log2(static_cast<double>(count));
            EXPECT_LE(static_cast<double>(total), bound) << count << " keys";
            if (previous != 0U)
            {
                EXPECT_LE(total, 6U * previous) << count << " keys against " << count / 4U;
            }
            previous = total;
        }
    }

    PairwiseGroupingOperations smaller;
    PairwiseGroupingOperations larger;
    mfd::client::test::GroupPairwise(
        mfd::client::test::MakeDynamicTargetLayout(DynamicTargetLayout::OneRuntimeIdOnEveryPageName, 256U), smaller);
    mfd::client::test::GroupPairwise(
        mfd::client::test::MakeDynamicTargetLayout(DynamicTargetLayout::OneRuntimeIdOnEveryPageName, 1024U), larger);
    EXPECT_GE(larger.pageChecks, 15U * smaller.pageChecks) << "the layout must be quadratic for the pairwise grouping";
}

/**
 * @brief F04 (round 5): the pairs that one runtime path resolves to one instance are grouped, and
 * the pairs distinct on both paths are not.
 */
TEST(DynamicTargetIdentityTests, KeysSharingAnIdentityOnEitherPathAreGrouped)
{
    // Over the wire, CommandClient sends the runtime id: two names, one runtime id.
    EXPECT_TRUE(Grouped({"radar", 0U, "a", 7U}, {"radar", 0U, "b", 7U}));
    EXPECT_TRUE(Grouped({"radar", 12U, "a", 7U}, {"radar", 12U, "b", 7U}));
    // In process, CommandProcessor resolves the name: one name, two runtime ids.
    EXPECT_TRUE(Grouped({"radar", 0U, "a", 5U}, {"radar", 0U, "a", 6U}));
    // A name derives the wire id that a runtime id spells.
    EXPECT_TRUE(Grouped({"radar", 0U, "a", 0U}, {"radar", 0U, {}, DeriveWireRuntimeId("radar", "a")}));
    // A name spelling the in-process alias of a runtime id, without leading zero.
    EXPECT_TRUE(Grouped({"radar", 0U, "__runtime_dynamic_5", 0U}, {"radar", 0U, {}, 5U}));
    EXPECT_FALSE(Grouped({"radar", 0U, "__runtime_dynamic_05", 0U}, {"radar", 0U, {}, 5U}));
    EXPECT_FALSE(Grouped({"radar", 0U, "__runtime_dynamic_18446744073709551621", 0U}, {"radar", 0U, {}, 5U}));
    EXPECT_TRUE(Grouped({"radar", 0U, "__runtime_dynamic_18446744073709551615", 0U},
                        {"radar", 0U, {}, std::numeric_limits<mfd::RuntimeDynamicId>::max()}));
    // Distinct on both paths: runtime ids only, or names without runtime id (distinct wire ids).
    EXPECT_FALSE(Grouped({"radar", 0U, {}, 5U}, {"radar", 0U, {}, 6U}));
    EXPECT_FALSE(Grouped({"radar", 0U, "a", 0U}, {"radar", 0U, "b", 0U}));
    // Different pages.
    EXPECT_FALSE(Grouped({"radar", 0U, "a", 7U}, {"map", 0U, "b", 7U}));
    EXPECT_FALSE(Grouped({{}, 11U, "a", 5U}, {{}, 12U, "a", 6U}));
    EXPECT_FALSE(Grouped({"radar", 11U, "a", 7U}, {"radar", 12U, "b", 7U}));
    // R5-P1-1: a client without transport map resolves the page by id and ignores the page name.
    EXPECT_TRUE(Grouped({"radar", 11U, {}, 7U}, {"elsewhere", 11U, {}, 7U}));
    EXPECT_TRUE(Grouped({"radar", 11U, "a", 7U}, {"elsewhere", 11U, "b", 7U}));
    EXPECT_TRUE(Grouped({"radar", 11U, "a", 5U}, {"elsewhere", 11U, "a", 6U}));
    // R5-P1-1: without map, a name on a page given by id only gets the wire id of an empty page name.
    EXPECT_TRUE(Grouped({{}, 11U, "a", 0U}, {"radar", 11U, {}, DeriveWireRuntimeId({}, "a")}));
    EXPECT_TRUE(Grouped({{}, 11U, "a", 0U}, {"radar", 11U, "b", DeriveWireRuntimeId({}, "a")}));
    // R5 (verification): through a mapped client, a name on a page given by id only, no page name
    // learned, derives its wire id from the page name of the map, which may be the page name of a
    // name given without page id: colliding there, the two are one reticle; not colliding, two.
    EXPECT_TRUE(Grouped({{}, 11U, "n20xfmy3jga5a", 0U}, {"radar", 0U, "igzjejqelsn0c", 0U}));
    EXPECT_FALSE(Grouped({{}, 11U, "a", 0U}, {"radar", 0U, "b", 0U}));
    // Documented residual: two names on a page given by id only, no page name learned, are not
    // compared under the page name of the map, which the publisher does not have. These two collide
    // under `radar` and stay apart.
    EXPECT_FALSE(Grouped({{}, 11U, "n20xfmy3jga5a", 0U}, {{}, 11U, "igzjejqelsn0c", 0U}));
    // When another key gives the page name `radar` without page id, the two collide under it.
    {
        DynamicTargetGroups groups(3U);
        mfd::client::internal::GroupDynamicTargetsSharingAnIdentity(
            {{{}, 11U, "n20xfmy3jga5a", 0U}, {{}, 11U, "igzjejqelsn0c", 0U}, {"radar", 0U, "x", 0U}}, groups);
        EXPECT_EQ(groups.Find(0U), groups.Find(1U));
        EXPECT_NE(groups.Find(0U), groups.Find(2U));
    }
}

/**
 * @brief R5 (review): the alias that the publisher reads back is the one CommandProcessor spells,
 * through the shared helper, and only its canonical spelling.
 */
TEST(DynamicTargetIdentityTests, AliasSpellingIsTheRuntimeOne)
{
    for (const mfd::RuntimeDynamicId runtimeId :
         {mfd::RuntimeDynamicId {1U}, mfd::RuntimeDynamicId {7U}, mfd::RuntimeDynamicId {9001U},
          std::numeric_limits<mfd::RuntimeDynamicId>::max()})
    {
        const std::string alias = mfd::detail::MakeRuntimeDynamicReticleAlias(runtimeId);
        EXPECT_EQ(mfd::detail::RuntimeIdOfDynamicReticleAlias(alias), runtimeId) << alias;
        EXPECT_TRUE(Grouped({"radar", 0U, alias, 0U}, {"radar", 0U, {}, runtimeId})) << alias;
    }
    EXPECT_EQ(mfd::detail::RuntimeIdOfDynamicReticleAlias("__runtime_dynamic_"), 0U);
    EXPECT_EQ(mfd::detail::RuntimeIdOfDynamicReticleAlias("__runtime_dynamic_0"), 0U);
    EXPECT_EQ(mfd::detail::RuntimeIdOfDynamicReticleAlias("__runtime_dynamic_07"), 0U);
    EXPECT_EQ(mfd::detail::RuntimeIdOfDynamicReticleAlias("__runtime_dynamic_7x"), 0U);
    EXPECT_EQ(mfd::detail::RuntimeIdOfDynamicReticleAlias("__runtime_dynamic_18446744073709551616"), 0U);
}

namespace
{
/** @brief Normalized distinct keys of @p targets, in the order of their first target: the plain way. */
std::vector<DynamicTargetFacets> PlainDistinctKeys(const std::vector<DynamicTargetView>& targets)
{
    std::vector<DynamicTargetFacets> keys;
    for (const DynamicTargetView& target : targets)
    {
        const DynamicTargetFacets facets = mfd::client::internal::NormalizeDynamicTarget(target);
        bool known = false;
        for (const DynamicTargetFacets& key : keys)
        {
            known = known || (key.pageName == facets.pageName && key.pageId == facets.pageId &&
                              key.reticleName == facets.reticleName && key.runtimeReticleId == facets.runtimeReticleId);
        }
        if (!known)
        {
            keys.push_back(facets);
        }
    }
    return keys;
}

/** @brief True when the reference groups no two of @p keys. */
bool EveryKeyAlone(const std::vector<DynamicTargetFacets>& keys)
{
    const std::vector<std::size_t> smallest = GroupByReference(keys);
    for (std::size_t index = 0U; index < smallest.size(); ++index)
    {
        if (smallest[index] != index)
        {
            return false;
        }
    }
    return true;
}

/**
 * @brief Expects AnalyseDynamicTargets() to agree with the reference: no group when it proves the
 * keys alone, else the same distinct keys and the same groups.
 */
void ExpectAnalysisMatchesTheReference(const std::vector<DynamicTargetView>& targets, const DynamicTargetAnalysis& analysis)
{
    const std::vector<DynamicTargetFacets> keys = PlainDistinctKeys(targets);
    if (analysis.proof != DynamicTargetProof::Grouped)
    {
        EXPECT_TRUE(analysis.keys.empty());
        EXPECT_TRUE(EveryKeyAlone(keys)) << "a fast proof missed a group";
        return;
    }
    ASSERT_EQ(analysis.keys.size(), keys.size());
    for (std::size_t index = 0U; index < keys.size(); ++index)
    {
        EXPECT_EQ(analysis.keys[index].pageName, keys[index].pageName);
        EXPECT_EQ(analysis.keys[index].pageId, keys[index].pageId);
        EXPECT_EQ(analysis.keys[index].reticleName, keys[index].reticleName);
        EXPECT_EQ(analysis.keys[index].runtimeReticleId, keys[index].runtimeReticleId);
    }
    DynamicTargetGroups groups = analysis.groups;
    EXPECT_EQ(mfd::client::test::SmallestKeyOfEachGroup(groups), GroupByReference(keys));
}

/**
 * @brief Draws raw targets as commands spell them (letter case, spaces), in four modes: the shape
 * of generated clients, names on pages by name, runtime ids alone, and any mix. One value per draw.
 */
class TargetDraw
{
public:
    explicit TargetDraw(const std::uint32_t seed) : generator_(seed) {}

    std::size_t Next(const std::size_t bound) { return static_cast<std::size_t>(generator_() % bound); }

    DynamicTargetView Target(const std::size_t mode)
    {
        static const char* const kPages[] = {"Radar", " radar", "RADAR ", "Map", ""};
        static const mfd::TransportId kPageIds[] = {0U, 11U, 12U};
        static const char* const kNames[] = {"a", "A ", "b", " b", "c", "", "__Runtime_Dynamic_5", "__runtime_dynamic_6"};
        static const mfd::RuntimeDynamicId kRuntimeIds[] = {0U, 5U, 6U, 7U};
        DynamicTargetView target;
        target.page = kPages[Next(mode == 3U ? 5U : 4U)];
        target.pageId = mode == 1U ? 0U : kPageIds[mode == 0U ? 1U + Next(2U) : Next(3U)];
        target.reticleName = mode == 2U ? "" : kNames[Next(mode == 3U ? std::size(kNames) : 5U)];
        target.runtimeReticleId = mode == 1U ? 0U : kRuntimeIds[mode == 3U ? Next(4U) : 1U + Next(3U)];
        if (mode == 2U && Next(2U) == 0U)
        {
            target.pageId = 0U;
        }
        return target;
    }

private:
    std::mt19937 generator_;
};
} // namespace

/**
 * @brief R5 (review): the cheap proofs of AnalyseDynamicTargets() are exact. On random raw targets,
 * whenever the analysis proves every key alone the full reference groups none, and otherwise it
 * gives the reference's keys and groups. Every proof is reached.
 */
TEST(DynamicTargetIdentityTests, AnalysisMatchesTheFullGroupingOnRandomTargets)
{
    TargetDraw draw(20261217U);
    std::size_t proofs[5] = {0U, 0U, 0U, 0U, 0U};
    for (std::size_t caseIndex = 0U; caseIndex < 4000U && !testing::Test::HasFailure(); ++caseIndex)
    {
        const std::size_t mode = caseIndex % 4U;
        const std::size_t count = 1U + draw.Next(6U);
        std::vector<DynamicTargetView> targets;
        for (std::size_t index = 0U; index < count; ++index)
        {
            targets.push_back(draw.Target(mode));
        }
        const DynamicTargetAnalysis analysis = AnalyseDynamicTargets(targets);
        ++proofs[static_cast<std::size_t>(analysis.proof)];
        SCOPED_TRACE("case " + std::to_string(caseIndex));
        ExpectAnalysisMatchesTheReference(targets, analysis);
    }
    EXPECT_GT(proofs[static_cast<std::size_t>(DynamicTargetProof::DistinctShape)], 100U);
    EXPECT_GT(proofs[static_cast<std::size_t>(DynamicTargetProof::OneToOneRuntimeIds)], 100U);
    EXPECT_GT(proofs[static_cast<std::size_t>(DynamicTargetProof::DistinctNamedWireIds)], 100U);
    EXPECT_GT(proofs[static_cast<std::size_t>(DynamicTargetProof::Grouped)], 100U);
}

/**
 * @brief R5 (review): a shared hash is a doubt, never a proof. Two names whose 63-bit FNV-1a wire ids
 * collide on page `radar` are one reticle over the wire: the named proof falls back and the grouping
 * joins them. Two names whose hashes collide on an empty page (the name hash of the runtime-id
 * proof) are distinct: that proof falls back and the grouping keeps them apart. The colliding names
 * were found by a cycle search.
 */
TEST(DynamicTargetIdentityTests, FastProofsFallBackOnHashCollisions)
{
    ASSERT_EQ(DeriveWireRuntimeId("radar", "n20xfmy3jga5a"), DeriveWireRuntimeId("radar", "igzjejqelsn0c"));
    ASSERT_EQ(DeriveWireRuntimeId({}, "j0uznv2jhnn2h"), DeriveWireRuntimeId({}, "mw3e4yqgcx3fb"));

    const std::vector<DynamicTargetView> named = {{"Radar", 0U, "n20xfmy3jga5a", 0U}, {"Radar", 0U, "igzjejqelsn0c", 0U}};
    const DynamicTargetAnalysis namedAnalysis = AnalyseDynamicTargets(named);
    EXPECT_EQ(namedAnalysis.proof, DynamicTargetProof::Grouped);
    ExpectAnalysisMatchesTheReference(named, namedAnalysis);
    EXPECT_FALSE(EveryKeyAlone(PlainDistinctKeys(named))) << "one wire id on one page is one reticle";

    const std::vector<DynamicTargetView> generated = {{"Radar", 11U, "j0uznv2jhnn2h", 5U},
                                                      {"Radar", 11U, "mw3e4yqgcx3fb", 6U}};
    const DynamicTargetAnalysis generatedAnalysis = AnalyseDynamicTargets(generated);
    EXPECT_EQ(generatedAnalysis.proof, DynamicTargetProof::Grouped);
    ExpectAnalysisMatchesTheReference(generated, generatedAnalysis);
    EXPECT_TRUE(EveryKeyAlone(PlainDistinctKeys(generated)));
}

/**
 * @brief R5 (review): a batch of one shape without shared identity, the usual case, is proven alone
 * without normalizing a string or calling the grouping, at any size and with long names.
 */
TEST(DynamicTargetIdentityTests, CollisionFreeSingleShapeBatchesBuildNoStringAndNoGrouping)
{
    constexpr std::size_t kCount = 1000U;
    std::vector<std::string> names;
    for (std::size_t index = 0U; index < kCount; ++index)
    {
        names.push_back("Long reticle name number " + std::to_string(index));
    }
    std::vector<DynamicTargetView> generated;
    std::vector<DynamicTargetView> named;
    std::vector<DynamicTargetView> byRuntimeId;
    for (std::size_t index = 0U; index < kCount; ++index)
    {
        const mfd::RuntimeDynamicId runtimeId = (mfd::RuntimeDynamicId {1U} << 63U) | (index + 1U);
        generated.push_back(DynamicTargetView {"Radar", 11U, names[index], runtimeId});
        named.push_back(DynamicTargetView {"Radar", 0U, names[index], 0U});
        byRuntimeId.push_back(DynamicTargetView {"Radar", 0U, {}, runtimeId});
    }
    // Each batch twice, as a pending and a newest frame addressing the same reticles.
    generated.insert(generated.end(), generated.begin(), generated.end());
    named.insert(named.end(), named.begin(), named.end());
    byRuntimeId.insert(byRuntimeId.end(), byRuntimeId.begin(), byRuntimeId.end());

    const std::pair<const char*, const std::vector<DynamicTargetView>*> batches[] = {
        {"generated", &generated}, {"named", &named}, {"runtime id", &byRuntimeId}};
    for (const auto& [name, targets] : batches)
    {
        SCOPED_TRACE(name);
        const DynamicTargetAnalysis analysis = AnalyseDynamicTargets(*targets);
        EXPECT_NE(analysis.proof, DynamicTargetProof::Grouped);
        EXPECT_TRUE(analysis.keys.empty());
        EXPECT_EQ(analysis.normalizedTargets, 0U);
        EXPECT_EQ(analysis.groupings, 0U);
    }

    // The counters are live: a batch that needs the grouping counts it.
    const DynamicTargetAnalysis grouped =
        AnalyseDynamicTargets({DynamicTargetView {"Radar", 0U, "a", 7U}, DynamicTargetView {"Radar", 0U, "b", 7U}});
    EXPECT_EQ(grouped.proof, DynamicTargetProof::Grouped);
    EXPECT_EQ(grouped.normalizedTargets, 2U);
    EXPECT_EQ(grouped.groupings, 1U);
}

namespace
{
/**
 * @brief The slot hash of the cheap proofs (SplitMix64 of the identity, as IdentityValueSet::Mix in
 * DynamicTargetIdentity.cpp). Only used to build colliding identities; the test checks through the
 * probe-limit counter that they still collide.
 */
std::uint64_t ProofSlotHash(const mfd::TransportId pageId, const std::uint64_t value)
{
    std::uint64_t mixed = value ^ (pageId * 0x9E3779B97F4A7C15ull);
    mixed = (mixed ^ (mixed >> 30U)) * 0xBF58476D1CE4E5B9ull;
    mixed = (mixed ^ (mixed >> 27U)) * 0x94D049BB133111EBull;
    return mixed ^ (mixed >> 31U);
}
} // namespace

/**
 * @brief R5 (review): a crafted set of identities that all fall in one slot of the cheap proof's
 * table ends the proof at its probe limit, so its cost stays linear, and the full grouping decides:
 * here it joins two keys sharing the last runtime id, which the proof never reached.
 */
TEST(DynamicTargetIdentityTests, ProbeLimitHandsCollidingIdentitiesToTheGrouping)
{
    // 34 targets, 68 values: a table of 256 slots. Runtime ids whose slots are all equal.
    constexpr std::uint64_t kSlotMask = 255U;
    const std::uint64_t slot = ProofSlotHash(11U, 1U) & kSlotMask;
    std::vector<mfd::RuntimeDynamicId> runtimeIds;
    for (mfd::RuntimeDynamicId candidate = 1U; runtimeIds.size() < 33U; ++candidate)
    {
        if ((ProofSlotHash(11U, candidate) & kSlotMask) == slot)
        {
            runtimeIds.push_back(candidate);
        }
    }
    std::vector<DynamicTargetView> targets;
    for (const mfd::RuntimeDynamicId runtimeId : runtimeIds)
    {
        targets.push_back(DynamicTargetView {"Radar", 11U, {}, runtimeId});
    }
    // The page name differs, the page id and the runtime id do not: one reticle without map.
    targets.push_back(DynamicTargetView {"Elsewhere", 11U, {}, runtimeIds.back()});

    const DynamicTargetAnalysis analysis = AnalyseDynamicTargets(targets);
    EXPECT_GT(analysis.probeLimitHits, 0U) << "the crafted identities no longer collide";
    EXPECT_EQ(analysis.proof, DynamicTargetProof::Grouped);
    ExpectAnalysisMatchesTheReference(targets, analysis);
    EXPECT_FALSE(EveryKeyAlone(PlainDistinctKeys(targets)));
}
