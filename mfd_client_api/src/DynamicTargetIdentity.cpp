/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
/**
 * @file
 * @brief Implementation of the internal identity analysis of dynamic reticle addressings.
 */

#include "internal/DynamicTargetIdentity.h"

#include "mfd/control/internal/DynamicReticleAlias.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <functional>
#include <numeric>
#include <optional>
#include <tuple>

namespace mfd::client::internal
{
namespace
{
#if defined(MFD_CLIENT_COUNT_IDENTITY_OPERATIONS)
constexpr bool kCountsOperations = true;
#else
constexpr bool kCountsOperations = false;
#endif

void CountOperation(std::size_t& counter) noexcept
{
    if constexpr (kCountsOperations)
    {
        ++counter;
    }
}

constexpr std::uint64_t kFnvOffset = 1469598103934665603ull;
constexpr std::uint64_t kFnvPrime = 1099511628211ull;

// Lower case and whitespace of every byte in the C locale, read once from `std::tolower` and
// `std::isspace`, so that a name is normalized as NormalizePageName does without a library call per
// character. MFDStudio never changes the C locale.
struct CharacterTables
{
    std::array<char, 256U> lower {};
    std::array<bool, 256U> space {};
};

CharacterTables BuildCharacterTables() noexcept
{
    CharacterTables tables;
    for (std::size_t byte = 0U; byte < tables.lower.size(); ++byte)
    {
        tables.lower[byte] = static_cast<char>(std::tolower(static_cast<int>(byte)));
        tables.space[byte] = std::isspace(static_cast<int>(byte)) != 0;
    }
    return tables;
}

const CharacterTables& Characters() noexcept
{
    static const CharacterTables tables = BuildCharacterTables();
    return tables;
}

std::string_view Trim(const CharacterTables& characters, const std::string_view name) noexcept
{
    std::size_t first = 0U;
    std::size_t last = name.size();
    while (first < last && characters.space[static_cast<unsigned char>(name[first])])
    {
        ++first;
    }
    while (last > first && characters.space[static_cast<unsigned char>(name[last - 1U])])
    {
        --last;
    }
    return name.substr(first, last - first);
}

// Writes `name` normalized (trimmed, lower case) into `normalized`.
void AssignNormalized(const CharacterTables& characters, std::string& normalized, const std::string_view name)
{
    const std::string_view trimmed = Trim(characters, name);
    normalized.resize(trimmed.size());
    for (std::size_t index = 0U; index < trimmed.size(); ++index)
    {
        normalized[index] = characters.lower[static_cast<unsigned char>(trimmed[index])];
    }
}

bool HasName(const CharacterTables& characters, const std::string_view name) noexcept
{
    return std::any_of(name.begin(), name.end(), [&characters](const char character)
                       { return !characters.space[static_cast<unsigned char>(character)]; });
}

// FNV-1a of `hash` followed by `name` normalized (trimmed, lower case), without a temporary string.
std::uint64_t AppendNormalizedFnv(std::uint64_t hash, const std::string_view name) noexcept
{
    const CharacterTables& characters = Characters();
    for (const char character : Trim(characters, name))
    {
        hash = (hash ^ static_cast<unsigned char>(characters.lower[static_cast<unsigned char>(character)])) * kFnvPrime;
    }
    return hash;
}

// FNV-1a state after the normalized page name and the separator: the start of every wire id
// derived on that page.
std::uint64_t WireIdPageState(const std::string_view page) noexcept
{
    return (AppendNormalizedFnv(kFnvOffset, page) ^ 0x1FU) * kFnvPrime;
}

// The wire id of a name, from the state of its page (see DeriveWireRuntimeId).
mfd::RuntimeDynamicId WireIdFromPageState(const std::uint64_t pageState, const std::string_view name) noexcept
{
    constexpr mfd::RuntimeDynamicId kGeneratedDynamicRuntimeIdBit = mfd::RuntimeDynamicId {1} << 63U;
    const mfd::RuntimeDynamicId runtimeId = AppendNormalizedFnv(pageState, name) & ~kGeneratedDynamicRuntimeIdBit;
    return runtimeId == 0U ? 1U : runtimeId;
}

// True when the two names are equal once normalized, compared in place.
bool NormalizedNamesEqual(const std::string_view first, const std::string_view second) noexcept
{
    if (first == second)
    {
        return true;
    }
    const CharacterTables& characters = Characters();
    const std::string_view left = Trim(characters, first);
    const std::string_view right = Trim(characters, second);
    if (left.size() != right.size())
    {
        return false;
    }
    for (std::size_t index = 0U; index < left.size(); ++index)
    {
        if (characters.lower[static_cast<unsigned char>(left[index])] !=
            characters.lower[static_cast<unsigned char>(right[index])])
        {
            return false;
        }
    }
    return true;
}

// True when `name`, normalized, starts like a runtime id alias: it may name the reticle of a runtime
// id in process. Most names are rejected on their first character.
bool MayBeRuntimeIdAlias(const CharacterTables& characters, const std::string_view name) noexcept
{
    const std::string_view trimmed = Trim(characters, name);
    const std::string_view prefix = mfd::detail::kRuntimeDynamicReticleAliasPrefix;
    return trimmed.size() >= prefix.size() && trimmed.front() == prefix.front() &&
           NormalizedNamesEqual(trimmed.substr(0U, prefix.size()), prefix);
}

// Two targets name one key: the same facets once normalized.
bool SameKey(const DynamicTargetView& first, const DynamicTargetView& second) noexcept
{
    return first.pageId == second.pageId && first.runtimeReticleId == second.runtimeReticleId &&
           NormalizedNamesEqual(first.page, second.page) && NormalizedNamesEqual(first.reticleName, second.reticleName);
}

// One bit per facet an addressing may carry; a set of bits is the shape of an addressing.
constexpr unsigned kPageNameFacet = 1U;
constexpr unsigned kPageIdFacet = 2U;
constexpr unsigned kReticleNameFacet = 4U;
constexpr unsigned kRuntimeIdFacet = 8U;

unsigned ShapeOf(const CharacterTables& characters, const DynamicTargetView& target) noexcept
{
    return (HasName(characters, target.page) ? kPageNameFacet : 0U) | (target.pageId != 0U ? kPageIdFacet : 0U) |
           (HasName(characters, target.reticleName) ? kReticleNameFacet : 0U) |
           (target.runtimeReticleId != 0U ? kRuntimeIdFacet : 0U);
}

// True when two different keys of `shape` never name one instance, on any path (see the header).
// Proof, for a shape with a runtime id, without reticle name, and without both a page name and a
// page id: in process and over the wire the reticle is its runtime id on its page (the alias of the
// runtime id in process; no key carries a name that could spell it). Two different keys of the
// shape differ on the runtime id, or on the one page facet the shape carries:
// - a page id: the pages differ on every path, which all resolve a page id to its page;
// - a page name: the pages differ in process and through a mapped client, which resolve a page
//   name to its page; a client without map refuses a page without id, so sends neither key.
// A shape with both a page name and a page id has no such proof: a client without map ignores the
// page name, so two keys differing only by it are one reticle. A shape with a reticle name has none
// either: one name with two runtime ids is one reticle in process, two names with one runtime id
// are one reticle over the wire, two names without runtime id may share a 63-bit wire id.
bool KeysOfShapeAreProvablyDistinct(const unsigned shape) noexcept
{
    const bool pageNameAndId = (shape & kPageNameFacet) != 0U && (shape & kPageIdFacet) != 0U;
    return (shape & kRuntimeIdFacet) != 0U && (shape & kReticleNameFacet) == 0U && !pageNameAndId;
}

// The facets every target carries (intersection of the shapes), and whether all have one shape.
struct TargetShapes
{
    unsigned common = 0U;
    bool sole = true;
};

TargetShapes CollectShapes(const std::vector<DynamicTargetView>& targets) noexcept
{
    const CharacterTables& characters = Characters();
    const unsigned first = ShapeOf(characters, targets.front());
    TargetShapes shapes {first, true};
    for (const DynamicTargetView& target : targets)
    {
        const unsigned shape = ShapeOf(characters, target);
        shapes.common &= shape;
        shapes.sole = shapes.sole && shape == first;
    }
    return shapes;
}

// Set of (kind, page id, value) identities of targets, each remembered with the first target that
// gave it: open addressing, one allocation, at most kMaxProbes slots per lookup. A value already
// held by another key, or a longer probe sequence, ends the check: then the full analysis decides,
// so a crafted set of values costs no more than that analysis.
class IdentityValueSet
{
public:
    // `probeLimitHits` counts the lookups ended by the probe limit (counting build only).
    IdentityValueSet(const std::size_t valueCount, std::size_t& probeLimitHits)
        : slots_(SlotCountFor(valueCount)), mask_(slots_.size() - 1U), probeLimitHits_(&probeLimitHits)
    {
    }

    // False when the identity is already held by a target of another key, or after kMaxProbes slots.
    // The page id of an identity is the page id of its target.
    bool InsertFromOneKey(const std::uint32_t kind,
                          const std::uint64_t value,
                          const std::size_t target,
                          const std::vector<DynamicTargetView>& targets)
    {
        const mfd::TransportId pageId = targets[target].pageId;
        std::size_t slot = static_cast<std::size_t>(Mix(kind, pageId, value)) & mask_;
        for (std::size_t probe = 0U; probe < kMaxProbes; ++probe)
        {
            Slot& entry = slots_[slot];
            if (entry.targetPlusOne == 0U)
            {
                entry = Slot {value, static_cast<std::uint32_t>(target + 1U), kind};
                return true;
            }
            const DynamicTargetView& held = targets[entry.targetPlusOne - 1U];
            if (entry.kind == kind && entry.value == value && held.pageId == pageId)
            {
                return SameKey(held, targets[target]);
            }
            slot = (slot + 1U) & mask_;
        }
        CountOperation(*probeLimitHits_);
        return false;
    }

private:
    static constexpr std::size_t kMaxProbes = 32U;

    struct Slot
    {
        std::uint64_t value = 0U;
        std::uint32_t targetPlusOne = 0U;
        std::uint32_t kind = 0U;
    };

    // A power of two at least twice the values: short probe sequences.
    static std::size_t SlotCountFor(const std::size_t valueCount) noexcept
    {
        std::size_t count = 16U;
        while (count < 2U * valueCount)
        {
            count *= 2U;
        }
        return count;
    }

    // SplitMix64 finalizer of the identity.
    static std::uint64_t Mix(const std::uint32_t kind, const mfd::TransportId pageId, const std::uint64_t value) noexcept
    {
        std::uint64_t mixed = value ^ (pageId * 0x9E3779B97F4A7C15ull) ^ (static_cast<std::uint64_t>(kind) << 61U);
        mixed = (mixed ^ (mixed >> 30U)) * 0xBF58476D1CE4E5B9ull;
        mixed = (mixed ^ (mixed >> 27U)) * 0x94D049BB133111EBull;
        return mixed ^ (mixed >> 31U);
    }

    std::vector<Slot> slots_;
    std::size_t mask_;
    std::size_t* probeLimitHits_;
};

constexpr std::uint32_t kRuntimeIdValue = 0U;
constexpr std::uint32_t kNameValue = 1U;

// True when every target gives a page id and a runtime id, no name may spell a runtime id alias,
// and no two different keys share a page id with a runtime id or with a name. Exact: on every
// path the page is then its id, the reticle its runtime id over the wire and its name, else the
// alias of its runtime id, in process; keys sharing none of these are alone. A name hash shared by
// two names is a doubt: the answer is false and the full grouping decides.
bool RuntimeIdsAreOneToOne(const std::vector<DynamicTargetView>& targets,
                           const TargetShapes& shapes,
                           std::size_t& probeLimitHits)
{
    if ((shapes.common & (kPageIdFacet | kRuntimeIdFacet)) != (kPageIdFacet | kRuntimeIdFacet))
    {
        return false;
    }
    const CharacterTables& characters = Characters();
    const std::uint64_t emptyPageState = WireIdPageState({});
    IdentityValueSet identities(2U * targets.size(), probeLimitHits);
    for (std::size_t index = 0U; index < targets.size(); ++index)
    {
        const DynamicTargetView& target = targets[index];
        if (!identities.InsertFromOneKey(kRuntimeIdValue, target.runtimeReticleId, index, targets))
        {
            return false;
        }
        if (!HasName(characters, target.reticleName))
        {
            continue;
        }
        if (MayBeRuntimeIdAlias(characters, target.reticleName))
        {
            return false;
        }
        const mfd::RuntimeDynamicId nameHash = WireIdFromPageState(emptyPageState, target.reticleName);
        if (!identities.InsertFromOneKey(kNameValue, nameHash, index, targets))
        {
            return false;
        }
    }
    return true;
}

// True when every target gives a page name and a reticle name only, and no two different keys share
// a wire id. Exact: no path sends such a target without map; in process and through a mapped
// client two such keys are one reticle only on one page with one name (one key), or when their wire
// ids are equal. Equal wire ids of different keys, a collision, are a doubt: the answer is false.
bool NamedWireIdsAreDistinct(const std::vector<DynamicTargetView>& targets,
                             const TargetShapes& shapes,
                             std::size_t& probeLimitHits)
{
    if (!shapes.sole || shapes.common != (kPageNameFacet | kReticleNameFacet))
    {
        return false;
    }
    IdentityValueSet wireIds(targets.size(), probeLimitHits);
    // Targets of one page usually follow one another: the page part of the hash is reused.
    std::string_view statePage = targets.front().page;
    std::uint64_t pageState = WireIdPageState(statePage);
    for (std::size_t index = 0U; index < targets.size(); ++index)
    {
        if (targets[index].page != statePage)
        {
            statePage = targets[index].page;
            pageState = WireIdPageState(statePage);
        }
        const mfd::RuntimeDynamicId wireId = WireIdFromPageState(pageState, targets[index].reticleName);
        if (!wireIds.InsertFromOneKey(kRuntimeIdValue, wireId, index, targets))
        {
            return false;
        }
    }
    return true;
}

bool SameFacets(const DynamicTargetFacets& first, const DynamicTargetFacets& second) noexcept
{
    return first.pageName == second.pageName && first.pageId == second.pageId &&
           first.reticleName == second.reticleName && first.runtimeReticleId == second.runtimeReticleId;
}

// Hash of the facets of a key: equal facets, equal hashes. 64 bits on every platform.
std::uint64_t HashFacets(const DynamicTargetFacets& facets) noexcept
{
    constexpr std::uint64_t kMix = 0x9E3779B97F4A7C15ull;
    std::uint64_t hash = std::hash<std::string>()(facets.pageName);
    hash = hash * kMix ^ facets.pageId;
    hash = hash * kMix ^ std::hash<std::string>()(facets.reticleName);
    return hash * kMix ^ facets.runtimeReticleId;
}

// One key to sort: the hash of its facets and its index.
struct HashedFacets
{
    std::uint64_t hash = 0U;
    std::size_t index = 0U;
};

// Orders keys by the hash of their facets, then by their facets, then by index: equal facets end up
// adjacent, and most comparisons compare integers.
class HashedFacetsOrder
{
public:
    explicit HashedFacetsOrder(const std::vector<DynamicTargetFacets>& facets) noexcept : facets_(&facets) {}

    bool operator()(const HashedFacets& first, const HashedFacets& second) const noexcept
    {
        if (first.hash != second.hash)
        {
            return first.hash < second.hash;
        }
        const DynamicTargetFacets& left = (*facets_)[first.index];
        const DynamicTargetFacets& right = (*facets_)[second.index];
        return std::tie(left.pageName, left.pageId, left.reticleName, left.runtimeReticleId, first.index) <
               std::tie(right.pageName, right.pageId, right.reticleName, right.runtimeReticleId, second.index);
    }

private:
    const std::vector<DynamicTargetFacets>* facets_;
};

// The distinct keys of `targets`, normalized, in the order of their first target: O(n log n),
// without a string key per target. `normalizedTargets` counts the targets normalized.
std::vector<DynamicTargetFacets> DistinctKeys(const std::vector<DynamicTargetView>& targets,
                                              std::size_t& normalizedTargets)
{
    std::vector<DynamicTargetFacets> facets;
    facets.reserve(targets.size());
    for (const DynamicTargetView& target : targets)
    {
        CountOperation(normalizedTargets);
        facets.push_back(NormalizeDynamicTarget(target));
    }

    std::vector<HashedFacets> order;
    order.reserve(facets.size());
    for (std::size_t index = 0U; index < facets.size(); ++index)
    {
        order.push_back(HashedFacets {HashFacets(facets[index]), index});
    }
    std::sort(order.begin(), order.end(), HashedFacetsOrder(facets));
    std::vector<std::size_t> firstOccurrences;
    firstOccurrences.reserve(order.size());
    for (std::size_t position = 0U; position < order.size(); ++position)
    {
        if (position == 0U || order[position - 1U].hash != order[position].hash ||
            !SameFacets(facets[order[position - 1U].index], facets[order[position].index]))
        {
            firstOccurrences.push_back(order[position].index);
        }
    }
    std::sort(firstOccurrences.begin(), firstOccurrences.end());

    std::vector<DynamicTargetFacets> distinct;
    distinct.reserve(firstOccurrences.size());
    for (const std::size_t index : firstOccurrences)
    {
        distinct.push_back(std::move(facets[index]));
    }
    return distinct;
}

// Kind of an identity under which a runtime path may resolve a dynamic reticle addressing.
enum class IdentityKind : std::uint8_t
{
    // In process, by an authored name that is no runtime id alias.
    InProcessName,
    // In process, by the alias of a runtime id: the runtime id itself, or a name spelling its alias.
    InProcessAlias,
    // Over the wire, by the runtime id CommandClient sends.
    Wire
};

// One identity of a key, with the page facets that key carries.
struct IdentityEntry
{
    IdentityKind kind = IdentityKind::InProcessName;
    // Runtime id of an alias or of a wire identity; hash of the name of an InProcessName identity,
    // so that most comparisons of the sort compare integers.
    std::uint64_t value = 0U;
    // Name of an InProcessName identity; empty otherwise.
    std::string_view name;
    std::string_view pageName;
    mfd::TransportId pageId = 0U;
    std::size_t key = 0U;
};

// Orders the entries by identity, then by page facets: within one identity, a key giving no page id
// comes first (no page at all, then the page names in order), then the keys of each page id (no
// page name, then the page names in order).
class IdentityEntryOrder
{
public:
    explicit IdentityEntryOrder(std::size_t& comparisons) noexcept : comparisons_(&comparisons) {}

    bool operator()(const IdentityEntry& first, const IdentityEntry& second) const noexcept
    {
        CountOperation(*comparisons_);
        return std::tie(first.kind, first.value, first.name, first.pageId, first.pageName, first.key) <
               std::tie(second.kind, second.value, second.name, second.pageId, second.pageName, second.key);
    }

private:
    std::size_t* comparisons_;
};

// A key of the wire-identity join, by the page id it gives (0 when none).
struct PageIdKey
{
    mfd::TransportId pageId = 0U;
    std::size_t key = 0U;
};

class PageIdKeyOrder
{
public:
    explicit PageIdKeyOrder(std::size_t& comparisons) noexcept : comparisons_(&comparisons) {}

    bool operator()(const PageIdKey& first, const PageIdKey& second) const noexcept
    {
        CountOperation(*comparisons_);
        return std::tie(first.pageId, first.key) < std::tie(second.pageId, second.key);
    }

private:
    std::size_t* comparisons_;
};

// Orders keys by page name, then by key.
class KeyPageNameOrder
{
public:
    KeyPageNameOrder(const std::vector<DynamicTargetFacets>& keyFacets, std::size_t& comparisons) noexcept
        : keyFacets_(&keyFacets), comparisons_(&comparisons)
    {
    }

    bool operator()(const std::size_t first, const std::size_t second) const noexcept
    {
        CountOperation(*comparisons_);
        const std::string_view left = (*keyFacets_)[first].pageName;
        const std::string_view right = (*keyFacets_)[second].pageName;
        return left < right || (left == right && first < second);
    }

private:
    const std::vector<DynamicTargetFacets>* keyFacets_;
    std::size_t* comparisons_;
};

// Orders by page id only, to search the keys of one page id.
bool PageIdLess(const PageIdKey& first, const PageIdKey& second) noexcept
{
    return first.pageId < second.pageId;
}

bool SameIdentity(const IdentityEntry& first, const IdentityEntry& second) noexcept
{
    return first.kind == second.kind && first.value == second.value && first.name == second.name;
}

bool SamePageFacets(const IdentityEntry& first, const IdentityEntry& second) noexcept
{
    return first.pageName == second.pageName && first.pageId == second.pageId;
}

// A page name proven by a key that carries both the page name and its generated id.
struct LearnedPageName
{
    mfd::TransportId pageId = 0U;
    std::size_t key = 0U;
    std::string_view pageName;
};

bool LearnedPageIdLess(const LearnedPageName& learned, const mfd::TransportId pageId) noexcept
{
    return learned.pageId < pageId;
}

bool SameLearnedPageId(const LearnedPageName& first, const LearnedPageName& second) noexcept
{
    return first.pageId == second.pageId;
}

// Orders learned page names by page id, then by the key that gives the name: the first key first.
class LearnedPageNameOrder
{
public:
    explicit LearnedPageNameOrder(std::size_t& comparisons) noexcept : comparisons_(&comparisons) {}

    bool operator()(const LearnedPageName& first, const LearnedPageName& second) const noexcept
    {
        CountOperation(*comparisons_);
        return std::tie(first.pageId, first.key) < std::tie(second.pageId, second.key);
    }

private:
    std::size_t* comparisons_;
};

// The name of each page id given by the first key that carries both, sorted by page id: the page
// name of the map, for a mapped client, which refuses a key whose name and id disagree.
std::vector<LearnedPageName> LearnPageNames(const std::vector<DynamicTargetFacets>& keyFacets,
                                            DynamicTargetGroupingOperations& operations)
{
    std::vector<LearnedPageName> learned;
    for (std::size_t key = 0U; key < keyFacets.size(); ++key)
    {
        if (!keyFacets[key].pageName.empty() && keyFacets[key].pageId != 0U)
        {
            learned.push_back(LearnedPageName {keyFacets[key].pageId, key, keyFacets[key].pageName});
        }
    }
    std::sort(learned.begin(), learned.end(), LearnedPageNameOrder(operations.comparisons));
    learned.erase(std::unique(learned.begin(), learned.end(), SameLearnedPageId), learned.end());
    return learned;
}

std::string_view KnownPageName(const DynamicTargetFacets& facets,
                               const std::vector<LearnedPageName>& learnedPageNames,
                               DynamicTargetGroupingOperations& operations)
{
    if (!facets.pageName.empty() || facets.pageId == 0U)
    {
        return facets.pageName;
    }
    CountOperation(operations.pageLookups);
    const auto learned =
        std::lower_bound(learnedPageNames.begin(), learnedPageNames.end(), facets.pageId, LearnedPageIdLess);
    const bool found = learned != learnedPageNames.end() && learned->pageId == facets.pageId;
    return found ? learned->pageName : std::string_view {};
}

// Appends the identities of one key (see GroupDynamicTargetsSharingAnIdentity).
void AppendIdentityEntries(const DynamicTargetFacets& facets,
                           const std::string_view knownPageName,
                           const std::size_t key,
                           std::vector<IdentityEntry>& entries)
{
    IdentityEntry entry;
    entry.pageName = facets.pageName;
    entry.pageId = facets.pageId;
    entry.key = key;
    if (!facets.reticleName.empty())
    {
        const mfd::RuntimeDynamicId alias = mfd::detail::RuntimeIdOfDynamicReticleAlias(facets.reticleName);
        entry.kind = alias != 0U ? IdentityKind::InProcessAlias : IdentityKind::InProcessName;
        entry.name = alias != 0U ? std::string_view {} : std::string_view {facets.reticleName};
        entry.value = alias != 0U ? alias : std::uint64_t {std::hash<std::string_view>()(entry.name)};
        entries.push_back(entry);
    }
    entry.name = {};
    if (facets.runtimeReticleId != 0U)
    {
        entry.kind = IdentityKind::InProcessAlias;
        entry.value = facets.runtimeReticleId;
        entries.push_back(entry);
        entry.kind = IdentityKind::Wire;
        entries.push_back(entry);
        return;
    }
    if (facets.reticleName.empty())
    {
        return;
    }
    entry.kind = IdentityKind::Wire;
    // A mapped client derives the wire id from the page name of the map.
    if (!knownPageName.empty())
    {
        entry.value = DeriveWireRuntimeId(knownPageName, facets.reticleName);
        entries.push_back(entry);
    }
    // A client without map derives it from the page name as spelled, empty for a page given by id only.
    if (facets.pageName.empty() && facets.pageId != 0U)
    {
        entry.value = DeriveWireRuntimeId({}, facets.reticleName);
        entries.push_back(entry);
    }
}

// Within one identity, the entries [begin, end) sorted by IdentityEntryOrder: joins the keys whose
// pages may be one. Two page facets conflict when both give a page id and the ids differ, or not
// both give a page id and both give a page name and the names differ. With the entries grouped by
// identical page facets (classes):
// - a class giving no page matches every class: all join;
// - the classes of one page id match one another, whatever their page names: they join;
// - a class giving a page name only matches every class giving a page id only: when both kinds
//   exist, they are all connected, through any one of the other kind;
// - a class giving a page name only matches every class giving that name and a page id;
// - nothing else matches.
// The joins follow those pairs, or pairs connected through them, so the groups are the transitive
// closure of the matching pairs. `classes` is a reused buffer.
void JoinKeysSharingOneIdentity(const std::vector<IdentityEntry>& entries,
                                const std::size_t begin,
                                const std::size_t end,
                                std::vector<std::size_t>& classes,
                                DynamicTargetGroups& groups,
                                DynamicTargetGroupingOperations& operations)
{
    classes.clear();
    for (std::size_t index = begin; index < end; ++index)
    {
        if (classes.empty() || !SamePageFacets(entries[classes.back()], entries[index]))
        {
            classes.push_back(index);
        }
        else
        {
            groups.Join(entries[index].key, entries[classes.back()].key);
        }
    }
    if (classes.size() < 2U)
    {
        return;
    }

    const IdentityEntry& firstClass = entries[classes.front()];
    if (firstClass.pageName.empty() && firstClass.pageId == 0U)
    {
        for (std::size_t index = 1U; index < classes.size(); ++index)
        {
            groups.Join(entries[classes[index]].key, firstClass.key);
        }
        return;
    }

    // Classes without page id come first: each gives a page name only, in name order.
    const auto firstWithPageId = std::find_if(classes.begin(), classes.end(), [&entries](const std::size_t entry)
                                              { return entries[entry].pageId != 0U; });
    for (auto withPageId = firstWithPageId; withPageId != classes.end(); ++withPageId)
    {
        if (withPageId != firstWithPageId && entries[*(withPageId - 1)].pageId == entries[*withPageId].pageId)
        {
            groups.Join(entries[*withPageId].key, entries[*(withPageId - 1)].key);
        }
    }

    const bool hasNameOnly = firstWithPageId != classes.begin();
    const bool hasIdOnly = std::any_of(firstWithPageId, classes.end(), [&entries](const std::size_t entry)
                                       { return entries[entry].pageName.empty(); });
    if (hasNameOnly && hasIdOnly)
    {
        for (const std::size_t entry : classes)
        {
            if (entries[entry].pageName.empty() || entries[entry].pageId == 0U)
            {
                groups.Join(entries[entry].key, firstClass.key);
            }
        }
    }
    if (!hasNameOnly)
    {
        return;
    }

    for (auto withPageId = firstWithPageId; withPageId != classes.end(); ++withPageId)
    {
        const IdentityEntry& entry = entries[*withPageId];
        if (entry.pageName.empty())
        {
            continue;
        }
        CountOperation(operations.pageLookups);
        const auto nameOnly = std::lower_bound(classes.begin(), firstWithPageId, entry.pageName,
                                               [&entries](const std::size_t candidate, const std::string_view pageName)
                                               { return entries[candidate].pageName < pageName; });
        if (nameOnly != firstWithPageId && entries[*nameOnly].pageName == entry.pageName)
        {
            groups.Join(entry.key, entries[*nameOnly].key);
        }
    }
}

// True for a named key without runtime id on a page given by name only: its wire id derives from
// that page name, on the mapped path (no other path sends it).
bool DerivesWireIdFromPageNameOnly(const DynamicTargetFacets& facets) noexcept
{
    return facets.runtimeReticleId == 0U && facets.pageId == 0U && !facets.pageName.empty() &&
           !facets.reticleName.empty();
}

// True for an unknown key a mapped client derives a wire id for: a name, a page id, no runtime id,
// and no page name in the waiting frames. Without page id no client sends it.
bool HasHypotheticalWireIds(const DynamicTargetFacets& facets) noexcept
{
    return facets.runtimeReticleId == 0U && facets.pageName.empty() && facets.pageId != 0U &&
           !facets.reticleName.empty();
}

// The most (unknown key, page name) pairs hashed: linear in the keys, and far above real layouts (a
// window's pages named in the frames times the names on pages given by id only). Beyond it, every
// unknown key with a name joins every named key on a page given by name only: those keys then keep
// their submission order and the waiting frame grows until the cap. A narrower fallback is not
// conservative: an unknown key left unhashed may collide with any of those keys, which joins them.
std::size_t HypotheticalWireIdBudget(const std::size_t keyCount) noexcept
{
    return 64U * keyCount + 4096U;
}

// Wire ids of one page name, each with the first key that gave it: open addressing, stamped per
// page so that it is reused without clearing, at most kMaxProbes slots per lookup.
class PageWireIdSet
{
public:
    explicit PageWireIdSet(const std::size_t valueCount) : slots_(SlotCountFor(valueCount)), mask_(slots_.size() - 1U) {}

    // Starts the wire ids of another page name.
    void NextPage() noexcept { ++stamp_; }

    // The key that already gave `wireId` on this page (or `key` when none), or nothing after the
    // probe limit.
    std::optional<std::size_t> FindOrInsert(const std::uint64_t wireId, const std::size_t key)
    {
        std::size_t slot = static_cast<std::size_t>(wireId * 0x9E3779B97F4A7C15ull >> 20U) & mask_;
        for (std::size_t probe = 0U; probe < kMaxProbes; ++probe)
        {
            Slot& entry = slots_[slot];
            if (entry.stamp != stamp_)
            {
                entry = Slot {wireId, static_cast<std::uint32_t>(key), stamp_};
                return key;
            }
            if (entry.wireId == wireId)
            {
                return entry.key;
            }
            slot = (slot + 1U) & mask_;
        }
        return std::nullopt;
    }

    // The key that gave `wireId` on this page, if any, or nothing after the probe limit.
    std::optional<std::size_t> Find(const std::uint64_t wireId, const std::size_t noKey) const
    {
        std::size_t slot = static_cast<std::size_t>(wireId * 0x9E3779B97F4A7C15ull >> 20U) & mask_;
        for (std::size_t probe = 0U; probe < kMaxProbes; ++probe)
        {
            const Slot& entry = slots_[slot];
            if (entry.stamp != stamp_)
            {
                return noKey;
            }
            if (entry.wireId == wireId)
            {
                return entry.key;
            }
            slot = (slot + 1U) & mask_;
        }
        return std::nullopt;
    }

private:
    static constexpr std::size_t kMaxProbes = 32U;

    struct Slot
    {
        std::uint64_t wireId = 0U;
        std::uint32_t key = 0U;
        std::uint32_t stamp = 0U;
    };

    static std::size_t SlotCountFor(const std::size_t valueCount) noexcept
    {
        std::size_t count = 16U;
        while (count < 2U * valueCount)
        {
            count *= 2U;
        }
        return count;
    }

    std::vector<Slot> slots_;
    std::size_t mask_;
    std::uint32_t stamp_ = 1U;
};

// Joins every unknown key with a name and every named key on a page given by name only.
void JoinEveryHypotheticalPair(const std::vector<DynamicTargetFacets>& keyFacets,
                               const std::vector<std::size_t>& unknownNamed,
                               DynamicTargetGroups& groups)
{
    for (const std::size_t unknown : unknownNamed)
    {
        groups.Join(unknown, unknownNamed.front());
    }
    for (std::size_t key = 0U; key < keyFacets.size(); ++key)
    {
        if (DerivesWireIdFromPageNameOnly(keyFacets[key]))
        {
            groups.Join(key, unknownNamed.front());
        }
    }
}

// Through a mapped client, an unknown key with a name gets the wire id derived from the page name of
// the map, which the publisher does not have. That page name may be one a named key gives without
// page id (their pages may be one: the unknown key gives no page name, the other no page id). For
// each such page name P, the unknown key is joined with the named keys of P whose wire id equals
// its wire id under P, and with the unknown keys whose wire ids under P equal its own. Two unknown
// keys colliding under a page name that no key gives are not detected: the publisher cannot know it
// (a documented residual). Linear in the pairs hashed, which the budget bounds; past the budget, or
// at a probe limit, the conservative JoinEveryHypotheticalPair.
void JoinHypotheticalWireIdCollisions(const std::vector<DynamicTargetFacets>& keyFacets,
                                      const std::vector<PageIdKey>& unknownKeys,
                                      DynamicTargetGroups& groups,
                                      DynamicTargetGroupingOperations& operations)
{
    std::vector<std::size_t> unknownNamed;
    for (const PageIdKey& unknownKey : unknownKeys)
    {
        if (HasHypotheticalWireIds(keyFacets[unknownKey.key]))
        {
            unknownNamed.push_back(unknownKey.key);
        }
    }
    std::vector<std::size_t> namedByPage;
    for (std::size_t key = 0U; key < keyFacets.size(); ++key)
    {
        if (DerivesWireIdFromPageNameOnly(keyFacets[key]))
        {
            namedByPage.push_back(key);
        }
    }
    if (unknownNamed.empty() || namedByPage.empty())
    {
        return;
    }
    std::sort(namedByPage.begin(), namedByPage.end(), KeyPageNameOrder(keyFacets, operations.comparisons));
    std::size_t pageCount = 0U;
    for (std::size_t position = 0U; position < namedByPage.size(); ++position)
    {
        const bool newPage = position == 0U ||
                             keyFacets[namedByPage[position - 1U]].pageName != keyFacets[namedByPage[position]].pageName;
        pageCount += newPage ? 1U : 0U;
    }
    if (unknownNamed.size() > HypotheticalWireIdBudget(keyFacets.size()) / pageCount)
    {
        JoinEveryHypotheticalPair(keyFacets, unknownNamed, groups);
        return;
    }

    PageWireIdSet wireIds(unknownNamed.size());
    for (std::size_t first = 0U; first < namedByPage.size();)
    {
        const std::string_view pageName = keyFacets[namedByPage[first]].pageName;
        std::size_t last = first + 1U;
        while (last < namedByPage.size() && keyFacets[namedByPage[last]].pageName == pageName)
        {
            ++last;
        }
        const std::uint64_t pageState = WireIdPageState(pageName);
        wireIds.NextPage();
        for (const std::size_t unknown : unknownNamed)
        {
            CountOperation(operations.pageLookups);
            const std::optional<std::size_t> holder =
                wireIds.FindOrInsert(WireIdFromPageState(pageState, keyFacets[unknown].reticleName), unknown);
            if (!holder.has_value())
            {
                JoinEveryHypotheticalPair(keyFacets, unknownNamed, groups);
                return;
            }
            groups.Join(unknown, *holder);
        }
        for (std::size_t position = first; position < last; ++position)
        {
            const std::size_t named = namedByPage[position];
            const std::optional<std::size_t> holder =
                wireIds.Find(WireIdFromPageState(pageState, keyFacets[named].reticleName), named);
            if (!holder.has_value())
            {
                JoinEveryHypotheticalPair(keyFacets, unknownNamed, groups);
                return;
            }
            groups.Join(named, *holder);
        }
        first = last;
    }
}

// Joins each key with an unknown wire identity to the keys with a runtime id whose pages may be
// one: an unknown key gives no page name, so it matches a key giving no page id or its page id.
// - an unknown key giving no page id matches every key with a runtime id: all join;
// - otherwise, the keys with a runtime id and no page id match every unknown key, so they are all
//   connected; each page id of unknown keys connects its unknown keys, its keys with a runtime id,
//   and those keys without page id.
// The joins follow those pairs, or pairs connected through them.
void JoinUnknownWireIdentities(std::vector<PageIdKey>& unknownKeys,
                               std::vector<PageIdKey>& runtimeIdKeys,
                               DynamicTargetGroups& groups,
                               DynamicTargetGroupingOperations& operations)
{
    if (unknownKeys.empty() || runtimeIdKeys.empty())
    {
        return;
    }
    std::sort(unknownKeys.begin(), unknownKeys.end(), PageIdKeyOrder(operations.comparisons));
    std::sort(runtimeIdKeys.begin(), runtimeIdKeys.end(), PageIdKeyOrder(operations.comparisons));

    const auto withoutPageIdEnd = std::find_if(runtimeIdKeys.begin(), runtimeIdKeys.end(), [](const PageIdKey& entry)
                                               { return entry.pageId != 0U; });
    const bool hasRuntimeIdWithoutPageId = withoutPageIdEnd != runtimeIdKeys.begin();
    if (unknownKeys.front().pageId == 0U)
    {
        const std::size_t anchor = unknownKeys.front().key;
        for (const PageIdKey& runtimeIdKey : runtimeIdKeys)
        {
            groups.Join(runtimeIdKey.key, anchor);
        }
        for (const PageIdKey& unknownKey : unknownKeys)
        {
            CountOperation(operations.pageLookups);
            const PageIdKey onPage {unknownKey.pageId, 0U};
            if (unknownKey.pageId == 0U || hasRuntimeIdWithoutPageId ||
                std::binary_search(runtimeIdKeys.begin(), runtimeIdKeys.end(), onPage, PageIdLess))
            {
                groups.Join(unknownKey.key, anchor);
            }
        }
        return;
    }

    for (auto runtimeIdKey = runtimeIdKeys.begin(); runtimeIdKey != withoutPageIdEnd; ++runtimeIdKey)
    {
        groups.Join(runtimeIdKey->key, runtimeIdKeys.front().key);
    }
    for (auto first = unknownKeys.begin(); first != unknownKeys.end();)
    {
        const mfd::TransportId pageId = first->pageId;
        const auto last = std::find_if(first, unknownKeys.end(), [pageId](const PageIdKey& entry)
                                       { return entry.pageId != pageId; });
        CountOperation(operations.pageLookups);
        const auto onPage =
            std::equal_range(withoutPageIdEnd, runtimeIdKeys.end(), PageIdKey {pageId, 0U}, PageIdLess);
        if (hasRuntimeIdWithoutPageId || onPage.first != onPage.second)
        {
            for (auto unknownKey = first; unknownKey != last; ++unknownKey)
            {
                groups.Join(unknownKey->key, first->key);
            }
            for (auto runtimeIdKey = onPage.first; runtimeIdKey != onPage.second; ++runtimeIdKey)
            {
                groups.Join(runtimeIdKey->key, first->key);
            }
            if (hasRuntimeIdWithoutPageId)
            {
                groups.Join(runtimeIdKeys.front().key, first->key);
            }
        }
        first = last;
    }
}
} // namespace

mfd::RuntimeDynamicId DeriveWireRuntimeId(const std::string_view page, const std::string_view name) noexcept
{
    return WireIdFromPageState(WireIdPageState(page), name);
}

DynamicTargetFacets NormalizeDynamicTarget(const DynamicTargetView& target)
{
    const CharacterTables& characters = Characters();
    DynamicTargetFacets facets;
    AssignNormalized(characters, facets.pageName, target.page);
    facets.pageId = target.pageId;
    AssignNormalized(characters, facets.reticleName, target.reticleName);
    facets.runtimeReticleId = target.runtimeReticleId;
    return facets;
}

DynamicTargetGroups::DynamicTargetGroups(const std::size_t count) : parents_(count)
{
    std::iota(parents_.begin(), parents_.end(), std::size_t {0U});
}

std::size_t DynamicTargetGroups::Size() const noexcept
{
    return parents_.size();
}

std::size_t DynamicTargetGroups::Find(std::size_t index) noexcept
{
    while (parents_[index] != index)
    {
        CountOperation(findSteps_);
        parents_[index] = parents_[parents_[index]];
        index = parents_[index];
    }
    return index;
}

void DynamicTargetGroups::Join(const std::size_t first, const std::size_t second) noexcept
{
    CountOperation(joins_);
    parents_[Find(first)] = Find(second);
}

std::size_t DynamicTargetGroups::FindSteps() const noexcept
{
    return findSteps_;
}

std::size_t DynamicTargetGroups::Joins() const noexcept
{
    return joins_;
}

DynamicTargetGroupingOperations GroupDynamicTargetsSharingAnIdentity(const std::vector<DynamicTargetFacets>& keyFacets,
                                                                     DynamicTargetGroups& groups)
{
    DynamicTargetGroupingOperations operations;
    const std::vector<LearnedPageName> learnedPageNames = LearnPageNames(keyFacets, operations);
    std::vector<IdentityEntry> entries;
    entries.reserve(3U * keyFacets.size());
    std::vector<PageIdKey> unknownKeys;
    std::vector<PageIdKey> runtimeIdKeys;
    for (std::size_t key = 0U; key < keyFacets.size(); ++key)
    {
        const DynamicTargetFacets& facets = keyFacets[key];
        const std::string_view knownPageName = KnownPageName(facets, learnedPageNames, operations);
        AppendIdentityEntries(facets, knownPageName, key, entries);
        if (facets.runtimeReticleId != 0U)
        {
            runtimeIdKeys.push_back(PageIdKey {facets.pageId, key});
        }
        // A mapped client without page name for the id: the wire identity may be any runtime id.
        else if (knownPageName.empty())
        {
            unknownKeys.push_back(PageIdKey {facets.pageId, key});
        }
    }
    if constexpr (kCountsOperations)
    {
        operations.indexedIdentities = entries.size() + unknownKeys.size() + runtimeIdKeys.size();
    }

    std::sort(entries.begin(), entries.end(), IdentityEntryOrder(operations.comparisons));
    std::vector<std::size_t> classes;
    for (std::size_t begin = 0U; begin < entries.size();)
    {
        std::size_t end = begin + 1U;
        while (end < entries.size() && SameIdentity(entries[begin], entries[end]))
        {
            ++end;
        }
        JoinKeysSharingOneIdentity(entries, begin, end, classes, groups, operations);
        begin = end;
    }
    JoinHypotheticalWireIdCollisions(keyFacets, unknownKeys, groups, operations);
    JoinUnknownWireIdentities(unknownKeys, runtimeIdKeys, groups, operations);
    return operations;
}

DynamicTargetAnalysis AnalyseDynamicTargets(const std::vector<DynamicTargetView>& targets)
{
    DynamicTargetAnalysis analysis;
    if (targets.empty())
    {
        return analysis;
    }
    const TargetShapes shapes = CollectShapes(targets);
    if (shapes.sole && KeysOfShapeAreProvablyDistinct(shapes.common))
    {
        analysis.proof = DynamicTargetProof::DistinctShape;
        return analysis;
    }
    if (RuntimeIdsAreOneToOne(targets, shapes, analysis.probeLimitHits))
    {
        analysis.proof = DynamicTargetProof::OneToOneRuntimeIds;
        return analysis;
    }
    if (NamedWireIdsAreDistinct(targets, shapes, analysis.probeLimitHits))
    {
        analysis.proof = DynamicTargetProof::DistinctNamedWireIds;
        return analysis;
    }

    analysis.proof = DynamicTargetProof::Grouped;
    analysis.keys = DistinctKeys(targets, analysis.normalizedTargets);
    analysis.groups = DynamicTargetGroups(analysis.keys.size());
    CountOperation(analysis.groupings);
    analysis.operations = GroupDynamicTargetsSharingAnIdentity(analysis.keys, analysis.groups);
    return analysis;
}
} // namespace mfd::client::internal
