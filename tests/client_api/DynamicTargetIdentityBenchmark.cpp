/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
/**
 * @file
 * @brief Measurement of the identity grouping of LatestBatchPublisher against the pairwise grouping
 * it replaced, on the adversarial layouts of the identity tests.
 *
 * @details Not a test of behaviour: it prints measurements and fails only when the two groupings
 * disagree. Registered with the `local` label, which the `*-ci` test presets exclude. Run it from the
 * build tree, built in Release:
 *
 *     client_api_identity_benchmark [key count...]
 *
 * Each figure is the shortest of several runs of one grouping call, wall-clock time on the calling
 * thread. The library calls the grouping under the publisher mutex, once per merge of two batches.
 */

#include "DynamicTargetGroupingReference.h"
#include "internal/DynamicTargetIdentity.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace
{
using mfd::client::internal::DynamicTargetFacets;
using mfd::client::internal::DynamicTargetGroups;
using mfd::client::test::DynamicTargetLayout;

constexpr int kRuns = 5;

std::vector<std::size_t> GroupIndexed(const std::vector<DynamicTargetFacets>& keys)
{
    DynamicTargetGroups groups(keys.size());
    mfd::client::internal::GroupDynamicTargetsSharingAnIdentity(keys, groups);
    return mfd::client::test::SmallestKeyOfEachGroup(groups);
}

std::vector<std::size_t> GroupPairwise(const std::vector<DynamicTargetFacets>& keys)
{
    mfd::client::test::PairwiseGroupingOperations operations;
    return mfd::client::test::GroupPairwise(keys, operations);
}

/** @brief Shortest time of kRuns calls of @p group, in microseconds; @p groups receives the last result. */
double ShortestMicroseconds(std::vector<std::size_t> (*group)(const std::vector<DynamicTargetFacets>&),
                            const std::vector<DynamicTargetFacets>& keys,
                            std::vector<std::size_t>& groups)
{
    double shortest = 0.0;
    for (int run = 0; run < kRuns; ++run)
    {
        const auto start = std::chrono::steady_clock::now();
        groups = group(keys);
        const std::chrono::duration<double, std::micro> elapsed = std::chrono::steady_clock::now() - start;
        shortest = run == 0 ? elapsed.count() : std::min(shortest, elapsed.count());
    }
    return shortest;
}

std::vector<std::size_t> KeyCounts(const int argc, char** argv)
{
    std::vector<std::size_t> counts;
    for (int index = 1; index < argc; ++index)
    {
        const long count = std::strtol(argv[index], nullptr, 10);
        if (count > 0)
        {
            counts.push_back(static_cast<std::size_t>(count));
        }
    }
    if (counts.empty())
    {
        counts = {256U, 1024U, 4096U};
    }
    return counts;
}
} // namespace

int main(int argc, char** argv)
{
    std::printf("%-34s %6s %14s %14s %9s\n", "layout", "keys", "pairwise (us)", "indexed (us)", "speed-up");
    bool agree = true;
    for (const DynamicTargetLayout layout : mfd::client::test::kDynamicTargetLayouts)
    {
        const std::string name(mfd::client::test::DynamicTargetLayoutName(layout));
        for (const std::size_t count : KeyCounts(argc, argv))
        {
            const std::vector<DynamicTargetFacets> keys = mfd::client::test::MakeDynamicTargetLayout(layout, count);
            std::vector<std::size_t> pairwiseGroups;
            std::vector<std::size_t> indexedGroups;
            const double pairwise = ShortestMicroseconds(GroupPairwise, keys, pairwiseGroups);
            const double indexed = ShortestMicroseconds(GroupIndexed, keys, indexedGroups);
            agree = agree && pairwiseGroups == indexedGroups;
            std::printf("%-34s %6zu %14.1f %14.1f %8.1fx\n", name.c_str(), count, pairwise, indexed,
                        indexed > 0.0 ? pairwise / indexed : 0.0);
        }
    }
    if (!agree)
    {
        std::printf("the indexed and pairwise groupings disagree\n");
        return 1;
    }
    return 0;
}
