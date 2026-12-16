/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
/**
 * @file
 * @brief Reference pairwise dynamic target grouping, with its operation counts: the grouping of
 * LatestBatchPublisher at 59c433a, with the two intended changes of round 5 (marked R5-P1-1) that
 * model a CommandClient without transport map.
 */

#include "DynamicTargetGroupingReference.h"

#include <numeric>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>

namespace mfd::client::test
{
namespace
{
using mfd::client::internal::DynamicTargetFacets;

std::size_t FindGroup(std::vector<std::size_t>& parents, std::size_t index) noexcept
{
    while (parents[index] != index)
    {
        parents[index] = parents[parents[index]];
        index = parents[index];
    }
    return index;
}

void JoinGroups(std::vector<std::size_t>& parents,
                const std::size_t first,
                const std::size_t second,
                PairwiseGroupingOperations& operations)
{
    ++operations.joins;
    parents[FindGroup(parents, first)] = FindGroup(parents, second);
}

// Round 5 (R5-P1-1), an intended change from the grouping of 59c433a: two page ids decide alone,
// since a CommandClient without transport map resolves the page by id and never checks the name.
bool PagesMayMatch(const DynamicTargetFacets& first, const DynamicTargetFacets& second) noexcept
{
    if (first.pageId != 0U && second.pageId != 0U)
    {
        return first.pageId == second.pageId;
    }
    return first.pageName.empty() || second.pageName.empty() || first.pageName == second.pageName;
}

using LearnedPageNames = std::unordered_map<mfd::TransportId, std::string>;

const std::string& KnownPageName(const DynamicTargetFacets& facets, const LearnedPageNames& learnedPageNames)
{
    if (!facets.pageName.empty() || facets.pageId == 0U)
    {
        return facets.pageName;
    }
    const auto learned = learnedPageNames.find(facets.pageId);
    return learned == learnedPageNames.end() ? facets.pageName : learned->second;
}

void AppendIdentityTokens(const DynamicTargetFacets& facets,
                          const std::string& pageName,
                          std::vector<std::string>& tokens)
{
    if (!facets.reticleName.empty())
    {
        tokens.push_back("N" + facets.reticleName);
    }
    if (facets.runtimeReticleId != 0U)
    {
        tokens.push_back("N__runtime_dynamic_" + std::to_string(facets.runtimeReticleId));
        tokens.push_back("W" + std::to_string(facets.runtimeReticleId));
    }
    else if (!facets.reticleName.empty())
    {
        if (!pageName.empty())
        {
            tokens.push_back("W" + std::to_string(mfd::client::internal::DeriveWireRuntimeId(pageName, facets.reticleName)));
        }
        // Round 5, intended: a client without map derives the wire id from the page name as spelled,
        // empty for a page given by id only.
        if (facets.pageName.empty() && facets.pageId != 0U)
        {
            tokens.push_back("W" + std::to_string(mfd::client::internal::DeriveWireRuntimeId({}, facets.reticleName)));
        }
    }
}
} // namespace

std::vector<std::size_t> GroupPairwise(const std::vector<DynamicTargetFacets>& keyFacets,
                                       PairwiseGroupingOperations& operations)
{
    std::vector<std::size_t> parents(keyFacets.size());
    std::iota(parents.begin(), parents.end(), std::size_t {0U});

    LearnedPageNames learnedPageNames;
    for (const DynamicTargetFacets& facets : keyFacets)
    {
        if (!facets.pageName.empty() && facets.pageId != 0U)
        {
            learnedPageNames.try_emplace(facets.pageId, facets.pageName);
        }
    }

    std::unordered_map<std::string, std::vector<std::size_t>> keysOfToken;
    std::vector<std::string> tokens;
    std::vector<std::size_t> keysWithRuntimeId;
    std::vector<std::size_t> keysWithUnknownWireIdentity;
    for (std::size_t index = 0U; index < keyFacets.size(); ++index)
    {
        tokens.clear();
        const std::string& pageName = KnownPageName(keyFacets[index], learnedPageNames);
        AppendIdentityTokens(keyFacets[index], pageName, tokens);
        for (std::string& token : tokens)
        {
            keysOfToken[std::move(token)].push_back(index);
        }
        if (keyFacets[index].runtimeReticleId != 0U)
        {
            keysWithRuntimeId.push_back(index);
        }
        if (keyFacets[index].runtimeReticleId == 0U && pageName.empty())
        {
            keysWithUnknownWireIdentity.push_back(index);
        }
    }

    // Round 5 (verification), intended: a mapped client derives the wire id of a name on a page given
    // by id only, with no learned page name, from the page name of the map, which may be any page name
    // P a named key gives without page id or runtime id. Such an unknown key joins the named keys of P
    // whose wire id equals its wire id under P, and the other such unknown keys whose wire ids under P
    // equal its own. Past a budget linear in the keys, every such pair joins instead.
    std::set<std::string> pageNames;
    std::vector<std::size_t> namedOnPageNameOnly;
    for (std::size_t index = 0U; index < keyFacets.size(); ++index)
    {
        const DynamicTargetFacets& facets = keyFacets[index];
        if (facets.runtimeReticleId == 0U && facets.pageId == 0U && !facets.pageName.empty() && !facets.reticleName.empty())
        {
            pageNames.insert(facets.pageName);
            namedOnPageNameOnly.push_back(index);
        }
    }
    std::vector<std::size_t> namedUnknownKeys;
    for (const std::size_t unknown : keysWithUnknownWireIdentity)
    {
        if (!keyFacets[unknown].reticleName.empty() && keyFacets[unknown].pageId != 0U)
        {
            namedUnknownKeys.push_back(unknown);
        }
    }
    if (!namedUnknownKeys.empty() && !pageNames.empty())
    {
        if (namedUnknownKeys.size() > (64U * keyFacets.size() + 4096U) / pageNames.size())
        {
            for (const std::size_t unknown : namedUnknownKeys)
            {
                JoinGroups(parents, unknown, namedUnknownKeys.front(), operations);
            }
            for (const std::size_t named : namedOnPageNameOnly)
            {
                JoinGroups(parents, named, namedUnknownKeys.front(), operations);
            }
        }
        else
        {
            using mfd::client::internal::DeriveWireRuntimeId;
            for (const std::size_t unknown : namedUnknownKeys)
            {
                for (const std::size_t named : namedOnPageNameOnly)
                {
                    const DynamicTargetFacets& facets = keyFacets[named];
                    ++operations.pageChecks;
                    if (DeriveWireRuntimeId(facets.pageName, keyFacets[unknown].reticleName) ==
                        DeriveWireRuntimeId(facets.pageName, facets.reticleName))
                    {
                        JoinGroups(parents, unknown, named, operations);
                    }
                }
                for (const std::size_t other : namedUnknownKeys)
                {
                    for (const std::string& pageName : pageNames)
                    {
                        ++operations.pageChecks;
                        if (DeriveWireRuntimeId(pageName, keyFacets[unknown].reticleName) ==
                            DeriveWireRuntimeId(pageName, keyFacets[other].reticleName))
                        {
                            JoinGroups(parents, unknown, other, operations);
                        }
                    }
                }
            }
        }
    }

    for (const auto& tokenKeys : keysOfToken)
    {
        const std::vector<std::size_t>& keys = tokenKeys.second;
        for (std::size_t first = 0U; first < keys.size(); ++first)
        {
            for (std::size_t second = first + 1U; second < keys.size(); ++second)
            {
                ++operations.pageChecks;
                if (PagesMayMatch(keyFacets[keys[first]], keyFacets[keys[second]]))
                {
                    JoinGroups(parents, keys[first], keys[second], operations);
                }
            }
        }
    }

    for (const std::size_t unknown : keysWithUnknownWireIdentity)
    {
        for (const std::size_t withRuntimeId : keysWithRuntimeId)
        {
            ++operations.pageChecks;
            if (PagesMayMatch(keyFacets[unknown], keyFacets[withRuntimeId]))
            {
                JoinGroups(parents, unknown, withRuntimeId, operations);
            }
        }
    }

    std::vector<std::size_t> smallest(keyFacets.size());
    std::vector<std::size_t> smallestOfRoot(keyFacets.size(), keyFacets.size());
    for (std::size_t index = 0U; index < keyFacets.size(); ++index)
    {
        std::size_t& rootSmallest = smallestOfRoot[FindGroup(parents, index)];
        if (rootSmallest == keyFacets.size())
        {
            rootSmallest = index;
        }
        smallest[index] = rootSmallest;
    }
    return smallest;
}

std::vector<std::size_t> SmallestKeyOfEachGroup(mfd::client::internal::DynamicTargetGroups& groups)
{
    const std::size_t count = groups.Size();
    std::vector<std::size_t> smallest(count);
    std::vector<std::size_t> smallestOfRoot(count, count);
    for (std::size_t index = 0U; index < count; ++index)
    {
        std::size_t& rootSmallest = smallestOfRoot[groups.Find(index)];
        if (rootSmallest == count)
        {
            rootSmallest = index;
        }
        smallest[index] = rootSmallest;
    }
    return smallest;
}

const DynamicTargetLayout kDynamicTargetLayouts[8] = {DynamicTargetLayout::OneNameOnEveryPageId,
                                                      DynamicTargetLayout::OneRuntimeIdOnEveryPageName,
                                                      DynamicTargetLayout::OneNameBridgingPages,
                                                      DynamicTargetLayout::OneNameOnAnyPage,
                                                      DynamicTargetLayout::UnknownWireIdentitiesAndRuntimeIds,
                                                      DynamicTargetLayout::LearnedPageName,
                                                      DynamicTargetLayout::GeneratedClient,
                                                      DynamicTargetLayout::UnknownNamesAndManyPageNames};

std::string_view DynamicTargetLayoutName(const DynamicTargetLayout layout) noexcept
{
    switch (layout)
    {
    case DynamicTargetLayout::OneNameOnEveryPageId:
        return "one name on every page id";
    case DynamicTargetLayout::OneRuntimeIdOnEveryPageName:
        return "one runtime id on every page name";
    case DynamicTargetLayout::OneNameBridgingPages:
        return "one name bridging pages";
    case DynamicTargetLayout::OneNameOnAnyPage:
        return "one name on any page";
    case DynamicTargetLayout::UnknownWireIdentitiesAndRuntimeIds:
        return "unknown wire ids and runtime ids";
    case DynamicTargetLayout::LearnedPageName:
        return "learned page name";
    case DynamicTargetLayout::GeneratedClient:
        return "generated client";
    case DynamicTargetLayout::UnknownNamesAndManyPageNames:
        return "unknown names, many page names";
    }
    return "unknown layout";
}

std::vector<DynamicTargetFacets> MakeDynamicTargetLayout(const DynamicTargetLayout layout, const std::size_t count)
{
    constexpr mfd::TransportId kFirstPageId = 100U;
    constexpr mfd::RuntimeDynamicId kGeneratedRuntimeIdBit = mfd::RuntimeDynamicId {1} << 63U;
    std::vector<DynamicTargetFacets> keys;
    keys.reserve(count);
    for (std::size_t index = 0U; index < count; ++index)
    {
        const std::string number = std::to_string(index);
        const mfd::TransportId pageId = kFirstPageId + index;
        switch (layout)
        {
        case DynamicTargetLayout::OneNameOnEveryPageId:
            keys.push_back(index == 0U ? DynamicTargetFacets {"radar", 0U, "a", 0U}
                                       : DynamicTargetFacets {{}, pageId, "a", 0U});
            break;
        case DynamicTargetLayout::OneRuntimeIdOnEveryPageName:
            keys.push_back(DynamicTargetFacets {"p" + number, 0U, {}, 7U});
            break;
        case DynamicTargetLayout::OneNameBridgingPages:
            if (index % 3U == 0U)
            {
                keys.push_back(DynamicTargetFacets {"p" + number, 0U, "a", 0U});
            }
            else if (index % 3U == 1U)
            {
                keys.push_back(DynamicTargetFacets {{}, pageId, "a", 0U});
            }
            else
            {
                keys.push_back(DynamicTargetFacets {"p" + number, pageId, "a", 0U});
            }
            break;
        case DynamicTargetLayout::OneNameOnAnyPage:
            keys.push_back(index == 0U ? DynamicTargetFacets {{}, 0U, "a", 0U}
                                       : DynamicTargetFacets {"p" + number, pageId, "a", 0U});
            break;
        case DynamicTargetLayout::UnknownWireIdentitiesAndRuntimeIds:
            if (index % 2U == 0U)
            {
                keys.push_back(DynamicTargetFacets {{}, kFirstPageId + index / 2U % 16U, "n" + number, 0U});
            }
            else
            {
                keys.push_back(DynamicTargetFacets {{}, kFirstPageId + index / 2U % 16U, {}, 1000U + index});
            }
            break;
        case DynamicTargetLayout::LearnedPageName:
            keys.push_back(index % 2U == 0U ? DynamicTargetFacets {"radar", 12U, "t" + std::to_string(index / 2U), 0U}
                                            : DynamicTargetFacets {{}, 12U, "t" + std::to_string(index / 2U), 0U});
            break;
        case DynamicTargetLayout::GeneratedClient:
            keys.push_back(DynamicTargetFacets {"radar", 12U, "r" + number, kGeneratedRuntimeIdBit | (index + 1U)});
            break;
        case DynamicTargetLayout::UnknownNamesAndManyPageNames:
            keys.push_back(index % 2U == 0U ? DynamicTargetFacets {{}, kFirstPageId + index / 2U % 16U, "n" + number, 0U}
                                            : DynamicTargetFacets {"p" + number, 0U, "m" + number, 0U});
            break;
        }
    }
    return keys;
}
} // namespace mfd::client::test
