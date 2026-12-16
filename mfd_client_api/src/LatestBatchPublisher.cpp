/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
/**
 * @file
 * @brief Implementation for LatestBatchPublisher.
 */

#include "mfd/control/internal/ColorUpdate.h"

#include "mfd/client/LatestBatchPublisher.h"

#include <algorithm>
#include <cctype>
#include <condition_variable>
#include <exception>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <numeric>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

#include "mfd/control/CommandClient.h"
#include "mfd/control/internal/CommandWorkBudget.h"
#include "mfd/control/internal/ExternalStreamPatch.h"
#include "mfd/control/internal/TextDecorationPatch.h"
#include "mfd/core/internal/CompositeKey.h"
#include "mfd/model/PageName.h"

namespace mfd::client
{
struct LatestBatchPublisher::Impl
{
    std::unique_ptr<mfd::CommandClient> ownedClient {};
    SendFunction sendFunction {};
    ErrorFunction errorFunction {};
    std::thread worker {};
    std::thread::id workerId {}; // Protected by mutex; never read the thread during join.
    std::mutex joinMutex {};
    mutable std::mutex mutex {};
    std::condition_variable wakeCondition {};
    std::condition_variable idleCondition {};
    std::optional<mfd::CommandBatch> pendingBatch {};
    // A batch built by a BatchBuilder that a limit refused while something was unsent. Its builder
    // already committed the client's last-sent state, so it is kept whole and becomes the pending
    // batch once the unsent batch is delivered; until then every submission is refused, so that
    // nothing overtakes it, a builder's before its batch is built.
    std::optional<mfd::CommandBatch> keptBatch {};
    std::string lastError {};
    bool ready = false;
    bool stopRequested = false;
    bool sending = false;
    std::size_t sendingWidgetCommands = 0U;
    // Work units of the batch being sent: with the pending batch, the unsent batch the cap bounds.
    std::size_t sendingWorkUnits = 0U;
    // Set after a failed send when no submission arrived during it; the next accepted
    // submission clears it. Prevents a busy retry loop on a persistent failure.
    bool retryBlocked = false;
    // Number of accepted submissions made outside the worker thread. The worker compares it
    // with the value captured when it took the batch to detect a submission made while that
    // batch was being sent. A send/error callback submission is merged but not counted:
    // otherwise a callback submitting on every failure would retry without end.
    std::uint64_t submissionGeneration = 0U;
};

namespace
{
// Position of a dynamic lifecycle command inside the batch it was collected from: the command
// index and, for an entry of a bulk upsert, the entry index.
struct DynamicCommandLocation
{
    std::size_t commandIndex = 0U;
    std::size_t reticleIndex = 0U;
};

// Role of one collected dynamic command in the lifecycle of its reticle or set.
enum class DynamicEntryRole
{
    // Set-level visibility or strobe magnet: the latest command replaces the earlier ones.
    SetState,
    // Delta of the current instance of the reticle.
    Upsert,
    // Patch-less upsert kept ahead of a removal: the removal then finds an instance whether or not
    // the runtime had one before the pending batch, which may have created it.
    ExistenceOnly,
    // Lifecycle barrier: the instances before it and after it are not the same.
    Removal
};

struct DynamicLifecycleOperation
{
    // Empty once the operation is discarded.
    std::string key;
    mfd::UserCommand command;
    DynamicEntryRole role = DynamicEntryRole::Upsert;
    // True when another upsert of the same instance is kept as a separate entry (name/id
    // conflict): only the order of these entries keeps the latest write winning, so none may be
    // folded.
    bool keptInOrder = false;
};

constexpr std::size_t kNoDynamicOperation = static_cast<std::size_t>(-1);

// Where the collected operations of one key are. A reticle keeps at most: an existence-only
// upsert, one removal, then the upserts of the instance created after it (one entry, or several
// kept in order). Every other command of the key is folded or discarded while collecting.
struct DynamicLifecycleIndexes
{
    std::size_t removal = kNoDynamicOperation;
    // First and latest upsert of the current instance; the latest set-level command for a set.
    std::size_t instanceFirst = kNoDynamicOperation;
    std::size_t instanceLatest = kNoDynamicOperation;
    // Group of keys that may name one instance (see FindAmbiguousDynamicTargets), or none.
    std::size_t ambiguousGroup = kNoDynamicOperation;
};

// Collection state of one group of keys that may name one runtime instance.
struct AmbiguousGroupState
{
    // Key of the latest command of the group.
    const std::string* latestKey = nullptr;
};

// Dynamic reticle keys that may name one runtime instance through two addressings, by group, and
// the collection state of each group.
struct AmbiguousDynamicTargets
{
    std::unordered_map<std::string, std::size_t> groupOfKey;
    std::vector<AmbiguousGroupState> groups;
};

using DynamicOperationMap = std::unordered_map<std::string, DynamicLifecycleIndexes>;
using DynamicFirstCommandMap = std::unordered_map<std::string, DynamicCommandLocation>;

std::size_t CountWidgetCommands(const std::vector<mfd::UserCommand>& commands)
{
    return static_cast<std::size_t>(std::count_if(commands.begin(), commands.end(), [](const mfd::UserCommand& command)
    { return std::holds_alternative<mfd::api1::UpdateWidgetCommand>(command); }));
}

bool IsResetWindowCommand(const mfd::UserCommand& command) noexcept
{
    return std::holds_alternative<mfd::ResetWindowCommand>(command);
}

bool ContainsResetWindowCommand(const std::vector<mfd::UserCommand>& commands) noexcept
{
    return std::any_of(commands.begin(), commands.end(), IsResetWindowCommand);
}

// A reset voids every command that precedes it. Removes the last ResetWindowCommand of
// `commands` and everything before it; returns true when a reset was found. The commands left
// are those submitted after the reset: they describe the state wanted once it is applied.
bool DropCommandsVoidedByReset(std::vector<mfd::UserCommand>& commands)
{
    const auto lastReset = std::find_if(commands.rbegin(), commands.rend(), IsResetWindowCommand);
    if (lastReset == commands.rend())
    {
        return false;
    }

    commands.erase(commands.begin(), lastReset.base());
    return true;
}

void PrependResetWindowCommand(std::vector<mfd::UserCommand>& commands)
{
    if (ContainsResetWindowCommand(commands))
    {
        return;
    }

    commands.insert(commands.begin(), mfd::UserCommand {mfd::ResetWindowCommand {}});
}

// A page, a template or a strobe is addressed by its authored name, by its generated id, or by
// both. Two addressings conflict when a field they both carry differs.
bool IdentitiesConflict(const std::string& firstName,
                        const mfd::TransportId firstId,
                        const std::string& secondName,
                        const mfd::TransportId secondId) noexcept
{
    return (!firstName.empty() && !secondName.empty() && firstName != secondName) ||
           (firstId != 0U && secondId != 0U && firstId != secondId);
}

// Appends one part of a lifecycle key: the authored name when the command carries one, else the
// generated id under its own tag, so two entities addressed by id only never share a key.
void AppendNameOrIdKeyField(std::string& key,
                            const char nameTag,
                            const char idTag,
                            const std::string& name,
                            const mfd::TransportId id)
{
    if (!name.empty() || id == 0U)
    {
        mfd::detail::AppendCompositeStringField(key, nameTag, name);
        return;
    }

    mfd::detail::AppendCompositeUnsignedField(key, idTag, id);
}

// Addressing of one dynamic reticle as a command carries it. Names are normalized (trimmed, lower
// case), as the runtime and CommandClient compare them.
struct DynamicTargetFacets
{
    std::string pageName;
    mfd::TransportId pageId = 0U;
    std::string reticleName;
    mfd::RuntimeDynamicId runtimeReticleId = 0U;
};

// One bit per facet an addressing may carry; a set of bits is the shape of an addressing.
constexpr unsigned kPageNameFacet = 1U;
constexpr unsigned kPageIdFacet = 2U;
constexpr unsigned kReticleNameFacet = 4U;
constexpr unsigned kRuntimeIdFacet = 8U;
constexpr unsigned kAllDynamicFacets = kPageNameFacet | kPageIdFacet | kReticleNameFacet | kRuntimeIdFacet;

// True when a name survives normalization: NormalizePageName trims ASCII whitespace.
bool CarriesNameFacet(const std::string& name) noexcept
{
    return std::any_of(name.begin(), name.end(), [](const char character)
                       { return std::isspace(static_cast<unsigned char>(character)) == 0; });
}

unsigned DynamicTargetShape(const std::string& page,
                            const mfd::TransportId pageId,
                            const std::string& reticleId,
                            const mfd::RuntimeDynamicId runtimeReticleId) noexcept
{
    return (CarriesNameFacet(page) ? kPageNameFacet : 0U) | (pageId != 0U ? kPageIdFacet : 0U) |
           (CarriesNameFacet(reticleId) ? kReticleNameFacet : 0U) | (runtimeReticleId != 0U ? kRuntimeIdFacet : 0U);
}

unsigned DynamicTargetShape(const DynamicTargetFacets& facets) noexcept
{
    return (facets.pageName.empty() ? 0U : kPageNameFacet) | (facets.pageId != 0U ? kPageIdFacet : 0U) |
           (facets.reticleName.empty() ? 0U : kReticleNameFacet) |
           (facets.runtimeReticleId != 0U ? kRuntimeIdFacet : 0U);
}

DynamicTargetFacets MakeDynamicTargetFacets(const std::string& page,
                                            const mfd::TransportId pageId,
                                            const std::string& reticleId,
                                            const mfd::RuntimeDynamicId runtimeReticleId)
{
    return DynamicTargetFacets {mfd::NormalizePageName(page), pageId, mfd::NormalizePageName(reticleId), runtimeReticleId};
}

// Key of the facets selected by `facetMask` that the addressing carries. With every facet, two
// addressings get one key only when they carry the same facets with the same values: then the
// runtime resolves both to one instance, through CommandClient (runtime id, or one derived from the
// normalized page and name) and in-process (normalized name, or the runtime id alias) alike.
std::string MakeDynamicTargetKey(const DynamicTargetFacets& facets, const unsigned facetMask)
{
    std::string key;
    key.reserve(1U + facets.pageName.size() + facets.reticleName.size() + 4U * mfd::detail::kCompositeKeyFieldOverhead);
    key.push_back('D');
    const unsigned carried = DynamicTargetShape(facets) & facetMask;
    if ((carried & kPageNameFacet) != 0U)
    {
        mfd::detail::AppendCompositeStringField(key, 'P', facets.pageName);
    }
    if ((carried & kPageIdFacet) != 0U)
    {
        mfd::detail::AppendCompositeUnsignedField(key, 'I', facets.pageId);
    }
    if ((carried & kReticleNameFacet) != 0U)
    {
        mfd::detail::AppendCompositeStringField(key, 'N', facets.reticleName);
    }
    if ((carried & kRuntimeIdFacet) != 0U)
    {
        mfd::detail::AppendCompositeUnsignedField(key, 'R', facets.runtimeReticleId);
    }
    return key;
}

// Appends `name` as NormalizePageName gives it (ASCII whitespace trimmed, lower case) without a
// temporary string, so that a key of long names costs one allocation, the key itself.
void AppendNormalizedCompositeStringField(std::string& key, const char tag, const std::string& name)
{
    std::size_t first = 0U;
    std::size_t last = name.size();
    while (first < last && std::isspace(static_cast<unsigned char>(name[first])) != 0)
    {
        ++first;
    }
    while (last > first && std::isspace(static_cast<unsigned char>(name[last - 1U])) != 0)
    {
        --last;
    }

    const std::string_view trimmed(name.data() + first, last - first);
    mfd::detail::AppendCompositeStringField(key, tag, trimmed);
    const auto normalizedBegin = key.end() - static_cast<std::ptrdiff_t>(trimmed.size());
    std::transform(normalizedBegin, key.end(), normalizedBegin, [](const char character)
                   { return static_cast<char>(std::tolower(static_cast<unsigned char>(character))); });
}

// Same key as MakeDynamicTargetKey(MakeDynamicTargetFacets(...), kAllDynamicFacets), built in place.
std::string MakeDynamicReticleKey(const std::string& page,
                                  const mfd::TransportId pageId,
                                  const std::string& reticleId,
                                  const mfd::RuntimeDynamicId runtimeReticleId)
{
    std::string key;
    key.reserve(1U + page.size() + reticleId.size() + 4U * mfd::detail::kCompositeKeyFieldOverhead);
    key.push_back('D');
    if (CarriesNameFacet(page))
    {
        AppendNormalizedCompositeStringField(key, 'P', page);
    }
    if (pageId != 0U)
    {
        mfd::detail::AppendCompositeUnsignedField(key, 'I', pageId);
    }
    if (CarriesNameFacet(reticleId))
    {
        AppendNormalizedCompositeStringField(key, 'N', reticleId);
    }
    if (runtimeReticleId != 0U)
    {
        mfd::detail::AppendCompositeUnsignedField(key, 'R', runtimeReticleId);
    }
    return key;
}

std::string MakeDynamicReticleKey(const mfd::DynamicReticleHandle& target)
{
    return MakeDynamicReticleKey(target.page, target.pageId, target.reticleId, target.runtimeReticleId);
}

std::string MakeDynamicTemplateKey(const std::string& page,
                                   const mfd::TransportId pageId,
                                   const std::string& templateId,
                                   const mfd::TransportId templateTransportId)
{
    std::string key;
    key.reserve(1U + page.size() + templateId.size() +
                2U * mfd::detail::kCompositeKeyFieldOverhead);
    key.push_back('T');
    // Names compared without case, as the runtime resolves pages and templates.
    AppendNameOrIdKeyField(key, 'P', 'I', mfd::NormalizePageName(page), pageId);
    AppendNameOrIdKeyField(key, 'T', 'J', mfd::NormalizePageName(templateId), templateTransportId);
    return key;
}

std::string MakeDynamicLifecycleKey(const mfd::UpsertDynamicReticleCommand& command)
{
    return MakeDynamicReticleKey(command.target);
}

std::string MakeDynamicLifecycleKey(const mfd::RemoveDynamicReticleCommand& command)
{
    return MakeDynamicReticleKey(command.target);
}

std::string MakeDynamicLifecycleKey(const mfd::SetDynamicReticleSetVisibilityCommand& command)
{
    return MakeDynamicTemplateKey(command.page, command.pageId, command.templateId, command.templateTransportId);
}

std::string MakeDynamicLifecycleKey(const mfd::SetDynamicReticleSetStrobeMagnetEnabledCommand& command)
{
    std::string key =
        MakeDynamicTemplateKey(command.page, command.pageId, command.templateId, command.templateTransportId);
    mfd::detail::AppendCompositeStringField(key, 'F', "strobe_magnet");
    return key;
}

// Key of a single-target dynamic lifecycle command, or an empty key for any other command. A bulk
// upsert has one key per entry (see PutExpandedDynamicLifecycleValues, IndexFirstDynamicCommands).
std::string MakeDynamicLifecycleKeyOf(const mfd::UserCommand& command)
{
    return std::visit(
        [](const auto& value) -> std::string
        {
            using Command = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<Command, mfd::UpsertDynamicReticleCommand> ||
                          std::is_same_v<Command, mfd::RemoveDynamicReticleCommand> ||
                          std::is_same_v<Command, mfd::SetDynamicReticleSetVisibilityCommand> ||
                          std::is_same_v<Command, mfd::SetDynamicReticleSetStrobeMagnetEnabledCommand>)
            {
                return MakeDynamicLifecycleKey(value);
            }
            else
            {
                return {};
            }
        },
        command);
}

// Role of a command that MakeDynamicLifecycleKeyOf gives a key.
DynamicEntryRole DynamicEntryRoleOf(const mfd::UserCommand& command) noexcept
{
    if (std::holds_alternative<mfd::RemoveDynamicReticleCommand>(command))
    {
        return DynamicEntryRole::Removal;
    }

    return std::holds_alternative<mfd::UpsertDynamicReticleCommand>(command) ? DynamicEntryRole::Upsert
                                                                               : DynamicEntryRole::SetState;
}

// Set of the shapes of the dynamic reticle addressings of `commands`, bit `1 << shape` per shape.
std::uint32_t CollectDynamicTargetShapes(const std::vector<mfd::UserCommand>& commands) noexcept
{
    std::uint32_t shapes = 0U;
    for (const mfd::UserCommand& command : commands)
    {
        const mfd::DynamicReticleHandle* target = nullptr;
        if (const auto* upsert = std::get_if<mfd::UpsertDynamicReticleCommand>(&command))
        {
            target = &upsert->target;
        }
        else if (const auto* removal = std::get_if<mfd::RemoveDynamicReticleCommand>(&command))
        {
            target = &removal->target;
        }
        else if (const auto* bulk = std::get_if<mfd::UpsertDynamicReticlesCommand>(&command))
        {
            for (const mfd::DynamicReticleState& state : bulk->reticles)
            {
                shapes |= 1U << DynamicTargetShape(bulk->page, bulk->pageId, state.reticleId, state.runtimeReticleId);
            }
        }

        if (target != nullptr)
        {
            shapes |= 1U << DynamicTargetShape(target->page, target->pageId, target->reticleId, target->runtimeReticleId);
        }
    }
    return shapes;
}

void AppendDynamicTargetFacets(const std::vector<mfd::UserCommand>& commands, std::vector<DynamicTargetFacets>& targets)
{
    for (const mfd::UserCommand& command : commands)
    {
        const mfd::DynamicReticleHandle* target = nullptr;
        if (const auto* upsert = std::get_if<mfd::UpsertDynamicReticleCommand>(&command))
        {
            target = &upsert->target;
        }
        else if (const auto* removal = std::get_if<mfd::RemoveDynamicReticleCommand>(&command))
        {
            target = &removal->target;
        }
        else if (const auto* bulk = std::get_if<mfd::UpsertDynamicReticlesCommand>(&command))
        {
            for (const mfd::DynamicReticleState& state : bulk->reticles)
            {
                targets.push_back(
                    MakeDynamicTargetFacets(bulk->page, bulk->pageId, state.reticleId, state.runtimeReticleId));
            }
        }

        if (target != nullptr)
        {
            targets.push_back(
                MakeDynamicTargetFacets(target->page, target->pageId, target->reticleId, target->runtimeReticleId));
        }
    }
}

std::size_t FindDynamicTargetGroup(std::vector<std::size_t>& parents, std::size_t index) noexcept
{
    while (parents[index] != index)
    {
        parents[index] = parents[parents[index]];
        index = parents[index];
    }
    return index;
}

// Runtime id CommandClient sends for a reticle addressed by name: the same derivation as
// MakeStableNamedRuntimeDynamicId in CommandClient.cpp (FNV-1a of the normalized page and name, top
// bit cleared, never 0). The test ReticleRemovedThroughItsWireRuntimeIdKeepsItsLifecycleOrder fails
// if the two diverge.
mfd::RuntimeDynamicId DeriveWireRuntimeId(const std::string& normalizedPage, const std::string& normalizedName) noexcept
{
    constexpr std::uint64_t kFnvOffset = 1469598103934665603ull;
    constexpr std::uint64_t kFnvPrime = 1099511628211ull;
    constexpr mfd::RuntimeDynamicId kGeneratedDynamicRuntimeIdBit = mfd::RuntimeDynamicId {1} << 63U;
    std::uint64_t hash = kFnvOffset;
    for (const char character : normalizedPage)
    {
        hash = (hash ^ static_cast<unsigned char>(character)) * kFnvPrime;
    }
    hash = (hash ^ 0x1FU) * kFnvPrime;
    for (const char character : normalizedName)
    {
        hash = (hash ^ static_cast<unsigned char>(character)) * kFnvPrime;
    }
    const mfd::RuntimeDynamicId runtimeId = hash & ~kGeneratedDynamicRuntimeIdBit;
    return runtimeId == 0U ? 1U : runtimeId;
}

// False when the two addressings provably name different pages.
bool DynamicPagesMayMatch(const DynamicTargetFacets& first, const DynamicTargetFacets& second) noexcept
{
    return !IdentitiesConflict(first.pageName, first.pageId, second.pageName, second.pageId);
}

// Page names proven by an addressing that carries both the page name and its generated id.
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

// Identities under which the runtime may resolve an addressing. In-process, CommandProcessor uses
// the name, else the alias of the runtime id; over the wire, CommandClient sends the runtime id,
// else one derived from the page and the name, which needs the page name.
void AppendDynamicIdentityTokens(const DynamicTargetFacets& facets,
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
    else if (!pageName.empty() && !facets.reticleName.empty())
    {
        tokens.push_back("W" + std::to_string(DeriveWireRuntimeId(pageName, facets.reticleName)));
    }
}

void JoinDynamicTargetGroups(std::vector<std::size_t>& parents, const std::size_t first, const std::size_t second)
{
    parents[FindDynamicTargetGroup(parents, first)] = FindDynamicTargetGroup(parents, second);
}

// Groups the keys that may name one instance: they share an identity token on pages that may be
// one page, or one of them has an unknown wire identity and the other a runtime id. Keys that are
// provably distinct, through both runtime paths, stay apart.
void GroupDynamicTargetsSharingAnIdentity(const std::vector<DynamicTargetFacets>& keyFacets,
                                          std::vector<std::size_t>& parents)
{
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
        AppendDynamicIdentityTokens(keyFacets[index], pageName, tokens);
        for (std::string& token : tokens)
        {
            keysOfToken[std::move(token)].push_back(index);
        }
        if (keyFacets[index].runtimeReticleId != 0U)
        {
            keysWithRuntimeId.push_back(index);
        }
        // Without runtime id nor page name, the wire identity is unknown: it may be any runtime id.
        if (keyFacets[index].runtimeReticleId == 0U && pageName.empty())
        {
            keysWithUnknownWireIdentity.push_back(index);
        }
    }

    for (const auto& [token, keys] : keysOfToken)
    {
        for (std::size_t first = 0U; first < keys.size(); ++first)
        {
            for (std::size_t second = first + 1U; second < keys.size(); ++second)
            {
                if (DynamicPagesMayMatch(keyFacets[keys[first]], keyFacets[keys[second]]))
                {
                    JoinDynamicTargetGroups(parents, keys[first], keys[second]);
                }
            }
        }
    }

    for (const std::size_t unknown : keysWithUnknownWireIdentity)
    {
        for (const std::size_t withRuntimeId : keysWithRuntimeId)
        {
            if (DynamicPagesMayMatch(keyFacets[unknown], keyFacets[withRuntimeId]))
            {
                JoinDynamicTargetGroups(parents, unknown, withRuntimeId);
            }
        }
    }
}

// Finds the dynamic reticle keys of the pending and newest batches that may name one instance under
// another key. Two different keys of one shape differ on a facet both carry: they never name one
// instance. With a single shape, the common case of generated clients, nothing is allocated.
void FindAmbiguousDynamicTargets(const std::vector<mfd::UserCommand>& pendingCommands,
                                 const std::vector<mfd::UserCommand>& newestCommands,
                                 AmbiguousDynamicTargets& ambiguous)
{
    const std::uint32_t shapes = CollectDynamicTargetShapes(pendingCommands) | CollectDynamicTargetShapes(newestCommands);
    if ((shapes & (shapes - 1U)) == 0U)
    {
        return;
    }

    std::vector<DynamicTargetFacets> targets;
    AppendDynamicTargetFacets(pendingCommands, targets);
    AppendDynamicTargetFacets(newestCommands, targets);
    std::unordered_map<std::string, std::size_t> keyIndexes;
    std::vector<DynamicTargetFacets> keyFacets;
    keyIndexes.reserve(targets.size());
    for (DynamicTargetFacets& facets : targets)
    {
        if (keyIndexes.try_emplace(MakeDynamicTargetKey(facets, kAllDynamicFacets), keyFacets.size()).second)
        {
            keyFacets.push_back(std::move(facets));
        }
    }

    std::vector<std::size_t> parents(keyFacets.size());
    std::iota(parents.begin(), parents.end(), std::size_t {0U});
    GroupDynamicTargetsSharingAnIdentity(keyFacets, parents);

    std::vector<std::size_t> groupSizes(keyFacets.size(), 0U);
    for (std::size_t index = 0U; index < keyFacets.size(); ++index)
    {
        ++groupSizes[FindDynamicTargetGroup(parents, index)];
    }
    for (const auto& [key, index] : keyIndexes)
    {
        const std::size_t group = FindDynamicTargetGroup(parents, index);
        if (groupSizes[group] > 1U)
        {
            ambiguous.groupOfKey.emplace(key, group);
        }
    }
    ambiguous.groups.assign(ambiguous.groupOfKey.empty() ? 0U : keyFacets.size(), AmbiguousGroupState {});
}

// True when two template addressings provably name different templates: both names given and
// different (compared without case, as the runtime does), or both generated ids given and different.
// A template named in one and identified by id only in the other may be the same: within one
// instance lifecycle the runtime refuses another template, so for valid frames it is the same.
bool DynamicTemplatesConflict(const std::string& firstName,
                              const mfd::TransportId firstId,
                              const std::string& secondName,
                              const mfd::TransportId secondId)
{
    return (!firstName.empty() && !secondName.empty() && !mfd::PageNamesEqual(firstName, secondName)) ||
           (firstId != 0U && secondId != 0U && firstId != secondId);
}

// Completes the template addressing of an upsert that absorbs the patch of another upsert of the
// same template: an absent name or generated id is taken from the other one. The absorbed patch
// may address primitives through the generated template id, which the runtime needs to resolve them.
void CompleteDynamicTemplateIdentity(std::string& templateId,
                                     mfd::TransportId& templateTransportId,
                                     const std::string& absorbedTemplateId,
                                     const mfd::TransportId absorbedTemplateTransportId)
{
    if (templateId.empty())
    {
        templateId = absorbedTemplateId;
    }
    if (templateTransportId == 0U)
    {
        templateTransportId = absorbedTemplateTransportId;
    }
}

bool StaticReticlePatchesHaveNameIdConflict(const mfd::ReticlePatch& newest, const mfd::ReticlePatch& pending);
void MergeStaticReticlePatchFillingNewestAbsentFields(mfd::ReticlePatch& newest, const mfd::ReticlePatch& pending);

// Discards the operations of `key` from `first` to `last`, both included.
void DiscardDynamicOperations(std::vector<DynamicLifecycleOperation>& operations,
                              const std::string& key,
                              const std::size_t first,
                              const std::size_t last)
{
    if (first == kNoDynamicOperation)
    {
        return;
    }

    for (std::size_t index = first; index <= last; ++index)
    {
        if (operations[index].key == key)
        {
            operations[index].key.clear();
        }
    }
}

// Keeps only the target and the template of an upsert: the deltas of an instance that a later
// removal ends are discarded, its existence is kept for that removal. It also hides the instance:
// when the 512-unit split sends it apart from the removal, the runtime never draws, even for one
// part, an instance the client removed, nor a default-visible one it never received.
void ReduceToExistenceOnlyUpsert(DynamicLifecycleOperation& operation)
{
    mfd::ReticlePatch& patch = std::get<mfd::UpsertDynamicReticleCommand>(operation.command).patch;
    patch = mfd::ReticlePatch {};
    patch.visible = false;
    operation.role = DynamicEntryRole::ExistenceOnly;
    operation.keptInOrder = false;
}

// A removal ends the current instance of the reticle. Before the first removal of the batch,
// that instance may have been created by the batch itself: its first upsert stays as an
// existence-only upsert, so the removal finds an instance whatever the runtime held. After the
// first removal, the instance was created by the batch: "removal, upserts, removal" reduces to
// the first removal, which keeps at most one barrier per reticle.
void PutPendingDynamicRemoval(std::vector<DynamicLifecycleOperation>& operations,
                              DynamicLifecycleIndexes& indexes,
                              const std::string& key,
                              mfd::UserCommand command)
{
    const bool firstRemoval = indexes.removal == kNoDynamicOperation;
    if (firstRemoval && indexes.instanceFirst != kNoDynamicOperation)
    {
        ReduceToExistenceOnlyUpsert(operations[indexes.instanceFirst]);
        DiscardDynamicOperations(operations, key, indexes.instanceFirst + 1U, indexes.instanceLatest);
    }
    else
    {
        DiscardDynamicOperations(operations, key, indexes.instanceFirst, indexes.instanceLatest);
    }

    indexes.instanceFirst = kNoDynamicOperation;
    indexes.instanceLatest = kNoDynamicOperation;
    if (firstRemoval)
    {
        indexes.removal = operations.size();
        operations.push_back(DynamicLifecycleOperation {key, std::move(command), DynamicEntryRole::Removal, false});
    }
}

// An upsert after a removal, or the first one of the batch, starts the current instance. A later
// upsert of the same template is folded over the latest one (the later value wins field by field,
// the patch rule of static reticles), so no field sent once is lost; when the two mix name and
// generated-id addressing, both are kept in order.
void PutPendingDynamicUpsert(std::vector<DynamicLifecycleOperation>& operations,
                             DynamicLifecycleIndexes& indexes,
                             const std::string& key,
                             mfd::UserCommand command)
{
    if (indexes.instanceFirst == kNoDynamicOperation)
    {
        indexes.instanceFirst = operations.size();
        indexes.instanceLatest = operations.size();
        operations.push_back(DynamicLifecycleOperation {key, std::move(command), DynamicEntryRole::Upsert, false});
        return;
    }

    DynamicLifecycleOperation& latest = operations[indexes.instanceLatest];
    auto& pendingUpsert = std::get<mfd::UpsertDynamicReticleCommand>(latest.command);
    auto& newestUpsert = std::get<mfd::UpsertDynamicReticleCommand>(command);
    if (DynamicTemplatesConflict(pendingUpsert.templateId, pendingUpsert.templateTransportId,
                                 newestUpsert.templateId, newestUpsert.templateTransportId))
    {
        // Another template without a removal: the runtime refuses it for an existing instance.
        // The newest upsert replaces the queued deltas, as before.
        DiscardDynamicOperations(operations, key, indexes.instanceFirst + 1U, indexes.instanceLatest);
        operations[indexes.instanceFirst] =
            DynamicLifecycleOperation {key, std::move(command), DynamicEntryRole::Upsert, false};
        indexes.instanceLatest = indexes.instanceFirst;
        return;
    }

    if (StaticReticlePatchesHaveNameIdConflict(newestUpsert.patch, pendingUpsert.patch))
    {
        // Keep name/id writes ordered until transport resolves their identities.
        latest.keptInOrder = true;
        indexes.instanceLatest = operations.size();
        operations.push_back(DynamicLifecycleOperation {key, std::move(command), DynamicEntryRole::Upsert, true});
        return;
    }

    MergeStaticReticlePatchFillingNewestAbsentFields(newestUpsert.patch, pendingUpsert.patch);
    CompleteDynamicTemplateIdentity(newestUpsert.templateId, newestUpsert.templateTransportId,
                                    pendingUpsert.templateId, pendingUpsert.templateTransportId);
    latest.command = std::move(command);
}

// A key that may name one instance with another key of its group starts another segment whenever
// a command of another key of the group came last: nothing is folded or discarded across it, so
// the commands of the group keep their submission order, however many segments that takes. The
// unsent-batch cap (LatestBatchPublisher::kMaxUnsentWorkUnits), not a fold, bounds them.
void StartSegmentAfterAmbiguousCommand(const std::string& storedKey,
                                       const bool inserted,
                                       DynamicLifecycleIndexes& indexes,
                                       AmbiguousDynamicTargets& ambiguous)
{
    if (inserted && !ambiguous.groupOfKey.empty())
    {
        const auto groupIt = ambiguous.groupOfKey.find(storedKey);
        indexes.ambiguousGroup = groupIt == ambiguous.groupOfKey.end() ? kNoDynamicOperation : groupIt->second;
    }
    if (indexes.ambiguousGroup == kNoDynamicOperation)
    {
        return;
    }

    AmbiguousGroupState& group = ambiguous.groups[indexes.ambiguousGroup];
    if (group.latestKey == &storedKey)
    {
        return;
    }

    group.latestKey = &storedKey;
    indexes.removal = kNoDynamicOperation;
    indexes.instanceFirst = kNoDynamicOperation;
    indexes.instanceLatest = kNoDynamicOperation;
}

// A set-level command is a complete state: the latest one of a key replaces the earlier and takes
// its place at the end, so keys that may name one set (page or template by name in one command,
// by generated id in another) keep the order of their latest commands.
void PutPendingDynamicSetState(std::vector<DynamicLifecycleOperation>& operations,
                               DynamicLifecycleIndexes& indexes,
                               const std::string& key,
                               mfd::UserCommand command)
{
    if (indexes.instanceLatest != kNoDynamicOperation)
    {
        operations[indexes.instanceLatest].key.clear();
    }
    indexes.instanceLatest = operations.size();
    operations.push_back(DynamicLifecycleOperation {key, std::move(command), DynamicEntryRole::SetState, false});
}

// Coalesces the dynamic lifecycle commands of one pending batch per reticle or set. Removal then
// recreation is a lifecycle barrier: the removal is kept ahead of the upserts of the instance
// created after it, and fields are folded only between upserts of one instance.
void PutPendingDynamicCommand(std::vector<DynamicLifecycleOperation>& operations,
                              DynamicOperationMap& operationIndexes,
                              AmbiguousDynamicTargets& ambiguous,
                              std::string key,
                              mfd::UserCommand command,
                              const DynamicEntryRole role)
{
    const auto [indexIt, inserted] = operationIndexes.try_emplace(std::move(key));
    const std::string& storedKey = indexIt->first;
    DynamicLifecycleIndexes& indexes = indexIt->second;
    StartSegmentAfterAmbiguousCommand(storedKey, inserted, indexes, ambiguous);
    if (role == DynamicEntryRole::Removal)
    {
        PutPendingDynamicRemoval(operations, indexes, storedKey, std::move(command));
        return;
    }

    if (role == DynamicEntryRole::SetState)
    {
        PutPendingDynamicSetState(operations, indexes, storedKey, std::move(command));
        return;
    }

    PutPendingDynamicUpsert(operations, indexes, storedKey, std::move(command));
}

void PutExpandedDynamicLifecycleValues(const mfd::UpsertDynamicReticlesCommand& command,
                                       std::vector<DynamicLifecycleOperation>& operations,
                                       DynamicOperationMap& operationIndexes,
                                       AmbiguousDynamicTargets& ambiguous)
{
    operations.reserve(operations.size() + command.reticles.size());
    operationIndexes.reserve(operationIndexes.size() + command.reticles.size());

    for (const mfd::DynamicReticleState& state : command.reticles)
    {
        mfd::UpsertDynamicReticleCommand expandedCommand;
        expandedCommand.target =
            mfd::DynamicReticleHandle {command.page, state.reticleId, command.pageId, state.runtimeReticleId};
        expandedCommand.templateId = command.templateId;
        expandedCommand.templateTransportId = command.templateTransportId;
        expandedCommand.patch = state.patch;

        std::string lifecycleKey = MakeDynamicLifecycleKey(expandedCommand);
        PutPendingDynamicCommand(operations,
                                 operationIndexes,
                                 ambiguous,
                                 std::move(lifecycleKey),
                                 std::move(expandedCommand),
                                 DynamicEntryRole::Upsert);
    }
}

void CollectDynamicLifecycleCommands(const std::vector<mfd::UserCommand>& source,
                                     std::vector<DynamicLifecycleOperation>& operations,
                                     DynamicOperationMap& operationIndexes,
                                     AmbiguousDynamicTargets& ambiguous)
{
    operations.reserve(operations.size() + source.size());
    operationIndexes.reserve(operationIndexes.size() + source.size());

    for (const mfd::UserCommand& command : source)
    {
        if (const auto* bulk = std::get_if<mfd::UpsertDynamicReticlesCommand>(&command))
        {
            PutExpandedDynamicLifecycleValues(*bulk, operations, operationIndexes, ambiguous);
            continue;
        }

        std::string key = MakeDynamicLifecycleKeyOf(command);
        if (!key.empty())
        {
            PutPendingDynamicCommand(
                operations, operationIndexes, ambiguous, std::move(key), command, DynamicEntryRoleOf(command));
        }
    }
}

// Locates the first command of each dynamic reticle and set in the newest batch. Unlike the
// pending batch, the newest batch is not coalesced: its commands are sent as submitted.
void IndexFirstDynamicCommands(const std::vector<mfd::UserCommand>& commands, DynamicFirstCommandMap& firstCommands)
{
    firstCommands.reserve(commands.size());
    for (std::size_t commandIndex = 0U; commandIndex < commands.size(); ++commandIndex)
    {
        const mfd::UserCommand& command = commands[commandIndex];
        if (const auto* bulk = std::get_if<mfd::UpsertDynamicReticlesCommand>(&command))
        {
            firstCommands.reserve(firstCommands.size() + bulk->reticles.size());
            for (std::size_t reticleIndex = 0U; reticleIndex < bulk->reticles.size(); ++reticleIndex)
            {
                const mfd::DynamicReticleState& state = bulk->reticles[reticleIndex];
                firstCommands.try_emplace(
                    MakeDynamicReticleKey(bulk->page, bulk->pageId, state.reticleId, state.runtimeReticleId),
                    DynamicCommandLocation {commandIndex, reticleIndex});
            }
            continue;
        }

        std::string key = MakeDynamicLifecycleKeyOf(command);
        if (!key.empty())
        {
            firstCommands.try_emplace(std::move(key), DynamicCommandLocation {commandIndex, 0U});
        }
    }
}

// The first upsert of a reticle in the newest batch: where an undelivered delta of the same
// instance is folded, and the template that upsert names.
struct DynamicUpsertSlot
{
    mfd::ReticlePatch* patch = nullptr;
    std::string* templateId = nullptr;
    mfd::TransportId* templateTransportId = nullptr;
};

// Returns the upsert located at `location` in `commands`, or an empty slot when that command is
// not an upsert (a removal, or a set-level command).
DynamicUpsertSlot FindDynamicUpsertSlot(std::vector<mfd::UserCommand>& commands, const DynamicCommandLocation location)
{
    if (location.commandIndex >= commands.size())
    {
        return {};
    }

    mfd::UserCommand& command = commands[location.commandIndex];
    if (auto* upsert = std::get_if<mfd::UpsertDynamicReticleCommand>(&command))
    {
        return DynamicUpsertSlot {&upsert->patch, &upsert->templateId, &upsert->templateTransportId};
    }

    auto* bulk = std::get_if<mfd::UpsertDynamicReticlesCommand>(&command);
    if (bulk == nullptr || location.reticleIndex >= bulk->reticles.size())
    {
        return {};
    }

    return DynamicUpsertSlot {&bulk->reticles[location.reticleIndex].patch, &bulk->templateId, &bulk->templateTransportId};
}

using StaticUpdateKeyToIndex = std::unordered_map<std::string, std::size_t>;
using ContainerUpdateKeyToIndex = std::unordered_map<std::string, std::size_t>;

// Spelling of a static reticle or container target, as the runtime resolves it. Two commands with
// one key name one target. Commands with two keys name two targets, unless their spellings are of
// different classes (a page by name against a page by id, a target by name against a target by
// generated id): nothing then proves that they name two (see FindAmbiguousStateTargets).
struct StateTargetSpelling
{
    // Empty when the command addresses no target, which the runtime refuses.
    std::string key;
    // 'n' page by name, 'i' page by generated id, '-' no page, '*' page not used for resolution.
    char pageClass = '-';
    // 'n' target by name, 'i' target by generated id.
    char targetClass = 'n';
    // Page part of the key, and the target name (normalized) or id.
    std::string page;
    std::string target;
};

void SpellStateTargetPage(StateTargetSpelling& spelling, const std::string& page, const mfd::TransportId pageId)
{
    if (CarriesNameFacet(page))
    {
        spelling.pageClass = 'n';
        AppendNormalizedCompositeStringField(spelling.page, 'P', page);
    }
    else if (pageId != 0U)
    {
        spelling.pageClass = 'i';
        mfd::detail::AppendCompositeUnsignedField(spelling.page, 'I', pageId);
    }
}

// The runtime resolves a static reticle by its generated id alone when it has one (the page is
// then only checked), else by its normalized page and reticle names.
std::string MakeStaticReticleKey(const mfd::StaticReticleHandle& target)
{
    std::string key;
    if (target.reticleId != 0U)
    {
        key.push_back('S');
        mfd::detail::AppendCompositeUnsignedField(key, 'T', target.reticleId);
        return key;
    }
    if (!CarriesNameFacet(target.reticle))
    {
        return key;
    }

    key.reserve(1U + target.page.size() + target.reticle.size() + 2U * mfd::detail::kCompositeKeyFieldOverhead);
    key.push_back('S');
    if (CarriesNameFacet(target.page))
    {
        AppendNormalizedCompositeStringField(key, 'P', target.page);
    }
    else if (target.pageId != 0U)
    {
        mfd::detail::AppendCompositeUnsignedField(key, 'I', target.pageId);
    }
    AppendNormalizedCompositeStringField(key, 'N', target.reticle);
    return key;
}

StateTargetSpelling SpellStaticReticle(const mfd::StaticReticleHandle& target)
{
    StateTargetSpelling spelling;
    spelling.key = MakeStaticReticleKey(target);
    if (target.reticleId != 0U)
    {
        spelling.pageClass = '*';
        spelling.targetClass = 'i';
        spelling.target = std::to_string(target.reticleId);
    }
    else if (!spelling.key.empty())
    {
        SpellStateTargetPage(spelling, target.page, target.pageId);
        AppendNormalizedCompositeStringField(spelling.target, 'N', target.reticle);
    }
    return spelling;
}

// The runtime resolves a container by its page and generated id, or by its page and exact name
// (letter case included).
StateTargetSpelling SpellContainer(const mfd::api1::ContainerHandle& target)
{
    StateTargetSpelling spelling;
    if (target.containerTransportId == 0U && target.containerId.empty())
    {
        return spelling;
    }

    SpellStateTargetPage(spelling, target.page, target.pageId);
    spelling.key.push_back('C');
    spelling.key += spelling.page;
    if (target.containerTransportId != 0U)
    {
        spelling.targetClass = 'i';
        spelling.target = std::to_string(target.containerTransportId);
        mfd::detail::AppendCompositeUnsignedField(spelling.key, 'T', target.containerTransportId);
        return spelling;
    }

    mfd::detail::AppendCompositeStringField(spelling.key, 'N', target.containerId);
    mfd::detail::AppendCompositeStringField(spelling.target, 'N', target.containerId);
    return spelling;
}

std::string MakeContainerKey(const mfd::api1::ContainerHandle& target)
{
    return SpellContainer(target).key;
}

// Class pair of a spelling without building it: page class, then target class.
unsigned StateTargetClasses(const std::string& page, const mfd::TransportId pageId, const bool byGeneratedId) noexcept
{
    const unsigned pageClass = CarriesNameFacet(page) ? 1U : (pageId != 0U ? 2U : 3U);
    return pageClass | (byGeneratedId ? 4U : 0U);
}

// Keys of one command kind that may name one target, by group, and the key of the latest command
// of each group while the pending commands are collected.
struct AmbiguousStateTargets
{
    std::unordered_map<std::string, std::size_t> groupOfKey;
    std::vector<std::string> latestKeyOfGroup;
};

// One target value of FindAmbiguousStateTargets: its first key and the page classes it is
// reached through (one bit each).
struct StateTargetValue
{
    std::size_t first = 0U;
    unsigned pageClasses = 0U;
};

unsigned StatePageClassBit(const char pageClass) noexcept
{
    return pageClass == 'n' ? 1U : (pageClass == 'i' ? 2U : 4U);
}

// True when more than one bit of `classes` is set.
bool MixesClasses(const unsigned classes) noexcept
{
    return (classes & (classes - 1U)) != 0U;
}

// Groups the keys of `spellings` that may name one target. Keys of one class pair are provably
// distinct. Across classes: a target by name and a target by generated id may be one, so when
// both occur every key joins one group; and two spellings of one target value through a page by
// name and a page by id may be one.
void FindAmbiguousStateTargets(const std::vector<StateTargetSpelling>& spellings, AmbiguousStateTargets& ambiguous)
{
    std::unordered_map<std::string, std::size_t> indexOfKey;
    std::vector<const StateTargetSpelling*> distinct;
    bool byName = false;
    bool byId = false;
    for (const StateTargetSpelling& spelling : spellings)
    {
        if (!spelling.key.empty() && indexOfKey.try_emplace(spelling.key, distinct.size()).second)
        {
            distinct.push_back(&spelling);
            byName = byName || spelling.targetClass == 'n';
            byId = byId || spelling.targetClass == 'i';
        }
    }
    if (distinct.size() < 2U)
    {
        return;
    }

    std::vector<std::size_t> parents(distinct.size());
    std::iota(parents.begin(), parents.end(), std::size_t {0U});
    if (byName && byId)
    {
        for (std::size_t index = 1U; index < distinct.size(); ++index)
        {
            JoinDynamicTargetGroups(parents, index, 0U);
        }
    }
    else
    {
        std::unordered_map<std::string, StateTargetValue> targets;
        for (std::size_t index = 0U; index < distinct.size(); ++index)
        {
            const StateTargetSpelling& spelling = *distinct[index];
            StateTargetValue& target = targets.try_emplace(spelling.target, StateTargetValue {index, 0U}).first->second;
            target.pageClasses |= StatePageClassBit(spelling.pageClass);
        }
        for (std::size_t index = 0U; index < distinct.size(); ++index)
        {
            const StateTargetValue& target = targets.at(distinct[index]->target);
            if (MixesClasses(target.pageClasses))
            {
                JoinDynamicTargetGroups(parents, index, target.first);
            }
        }
    }

    std::unordered_map<std::size_t, std::size_t> groupOfRoot;
    std::vector<std::size_t> rootSizes(distinct.size(), 0U);
    for (std::size_t index = 0U; index < distinct.size(); ++index)
    {
        ++rootSizes[FindDynamicTargetGroup(parents, index)];
    }
    for (std::size_t index = 0U; index < distinct.size(); ++index)
    {
        const std::size_t root = FindDynamicTargetGroup(parents, index);
        if (rootSizes[root] < 2U)
        {
            continue;
        }
        const auto [group, inserted] = groupOfRoot.try_emplace(root, ambiguous.latestKeyOfGroup.size());
        if (inserted)
        {
            ambiguous.latestKeyOfGroup.emplace_back();
        }
        ambiguous.groupOfKey.emplace(distinct[index]->key, group->second);
    }
}

// True when a pending command of `key` must start an entry of its own: another key of its group
// came last, so nothing may be folded across it.
bool StartsStateTargetSegment(AmbiguousStateTargets& ambiguous, const std::string& key)
{
    if (ambiguous.groupOfKey.empty())
    {
        return false;
    }
    const auto group = ambiguous.groupOfKey.find(key);
    if (group == ambiguous.groupOfKey.end())
    {
        return false;
    }
    std::string& latestKey = ambiguous.latestKeyOfGroup[group->second];
    if (latestKey == key)
    {
        return false;
    }
    latestKey = key;
    return true;
}

bool IsAmbiguousStateTarget(const AmbiguousStateTargets& ambiguous, const std::string& key)
{
    return ambiguous.groupOfKey.find(key) != ambiguous.groupOfKey.end();
}

template <typename FieldType>
void FillOptionalIfNewestAbsent(std::optional<FieldType>& newestField, const std::optional<FieldType>& pendingField)
{
    if (!newestField.has_value() && pendingField.has_value())
    {
        newestField = pendingField;
    }
}

template <typename ScalarMap>
void CarryMapEntriesIfNewestAbsent(ScalarMap& newestMap, const ScalarMap& pendingMap)
{
    if (pendingMap.empty())
    {
        // Nothing to carry: reserving here would allocate buckets for every merged reticle.
        return;
    }

    newestMap.reserve(newestMap.size() + pendingMap.size());
    for (const auto& entry : pendingMap)
    {
        newestMap.try_emplace(entry.first, entry.second);
    }
}

void MergePrimitivePatchFillingNewestAbsentFields(mfd::PrimitivePatch& newest, const mfd::PrimitivePatch& pending)
{
    mfd::detail::MergeExternalStreamControl(newest, pending, newest);
    FillOptionalIfNewestAbsent(newest.visible, pending.visible);
    FillOptionalIfNewestAbsent(newest.position, pending.position);
    FillOptionalIfNewestAbsent(newest.rotationDegrees, pending.rotationDegrees);
    FillOptionalIfNewestAbsent(newest.scale, pending.scale);
    mfd::detail::MergeColorUpdate(newest.color, newest.colorPreset, pending.color, pending.colorPreset,
                                  newest.color, newest.colorPreset);
    mfd::detail::MergeColorUpdate(newest.fillColor, newest.fillColorPreset, pending.fillColor, pending.fillColorPreset,
                                  newest.fillColor, newest.fillColorPreset);
    FillOptionalIfNewestAbsent(newest.filled, pending.filled);
    FillOptionalIfNewestAbsent(newest.thickness, pending.thickness);
    FillOptionalIfNewestAbsent(newest.lineStyle, pending.lineStyle);
    FillOptionalIfNewestAbsent(newest.text, pending.text);
    FillOptionalIfNewestAbsent(newest.letterSpacing, pending.letterSpacing);
    mfd::detail::FillAbsentTextDecorationPatch(newest.textDecoration, pending.textDecoration);
    FillOptionalIfNewestAbsent(newest.lineStart, pending.lineStart);
    FillOptionalIfNewestAbsent(newest.lineEnd, pending.lineEnd);
    FillOptionalIfNewestAbsent(newest.radius, pending.radius);
    FillOptionalIfNewestAbsent(newest.innerRadius, pending.innerRadius);
    FillOptionalIfNewestAbsent(newest.outerRadius, pending.outerRadius);
    FillOptionalIfNewestAbsent(newest.width, pending.width);
    FillOptionalIfNewestAbsent(newest.height, pending.height);
    FillOptionalIfNewestAbsent(newest.size, pending.size);
    FillOptionalIfNewestAbsent(newest.points, pending.points);
    FillOptionalIfNewestAbsent(newest.closed, pending.closed);
    FillOptionalIfNewestAbsent(newest.segments, pending.segments);
    FillOptionalIfNewestAbsent(newest.startAngleDegrees, pending.startAngleDegrees);
    FillOptionalIfNewestAbsent(newest.endAngleDegrees, pending.endAngleDegrees);
    FillOptionalIfNewestAbsent(newest.timeUtc, pending.timeUtc);
    FillOptionalIfNewestAbsent(newest.timeFields, pending.timeFields);

    // The numeric time override is exclusive: `timeValue` and the `clearTimeValue`
    // flag must never coexist. The newest patch decides the time semantics whenever
    // it already carries either signal; only an otherwise-silent newest patch may
    // inherit the pending time intent.
    const bool newestDecidesTime = newest.timeValue.has_value() || newest.clearTimeValue;
    if (!newestDecidesTime)
    {
        if (pending.timeValue.has_value())
        {
            newest.timeValue = pending.timeValue;
        }
        else if (pending.clearTimeValue)
        {
            newest.clearTimeValue = true;
        }
    }
}

template <typename PrimitivePatchMap>
void MergePrimitivePatchMap(PrimitivePatchMap& newestMap, const PrimitivePatchMap& pendingMap)
{
    if (pendingMap.empty())
    {
        return;
    }

    newestMap.reserve(newestMap.size() + pendingMap.size());
    for (const auto& entry : pendingMap)
    {
        const auto [insertIt, inserted] = newestMap.try_emplace(entry.first, entry.second);
        if (!inserted)
        {
            MergePrimitivePatchFillingNewestAbsentFields(insertIt->second, entry.second);
        }
    }
}

void FillStaticReticleScalarFields(mfd::ReticlePatch& newest, const mfd::ReticlePatch& pending)
{
    FillOptionalIfNewestAbsent(newest.visible, pending.visible);
    FillOptionalIfNewestAbsent(newest.blinkEnabled, pending.blinkEnabled);
    FillOptionalIfNewestAbsent(newest.blinkType, pending.blinkType);
    FillOptionalIfNewestAbsent(newest.blinkTypeId, pending.blinkTypeId);
    FillOptionalIfNewestAbsent(newest.position, pending.position);
    FillOptionalIfNewestAbsent(newest.rotationDegrees, pending.rotationDegrees);
    FillOptionalIfNewestAbsent(newest.scale, pending.scale);
    mfd::detail::MergeColorUpdate(newest.color, newest.colorPreset, pending.color, pending.colorPreset,
                                  newest.color, newest.colorPreset);
    FillOptionalIfNewestAbsent(newest.thickness, pending.thickness);
    FillOptionalIfNewestAbsent(newest.text, pending.text);
    FillOptionalIfNewestAbsent(newest.letterSpacing, pending.letterSpacing);
}

void MergeStaticReticleMapsWithinSameIdentificationSpace(mfd::ReticlePatch& newest, const mfd::ReticlePatch& pending)
{
    CarryMapEntriesIfNewestAbsent(newest.texts, pending.texts);
    CarryMapEntriesIfNewestAbsent(newest.textsById, pending.textsById);
    CarryMapEntriesIfNewestAbsent(newest.letterSpacings, pending.letterSpacings);
    CarryMapEntriesIfNewestAbsent(newest.letterSpacingsById, pending.letterSpacingsById);

    MergePrimitivePatchMap(newest.primitivePatches, pending.primitivePatches);
    MergePrimitivePatchMap(newest.primitivePatchesById, pending.primitivePatchesById);
}

// True when folding `pending` into `newest` would place a name-addressed primitive
// entry and a generated-id primitive entry in the same command. Transport
// normalization resolves each named entry to its generated id inside a single
// command (see NormalizePatchForTransport / MoveNamedPrimitiveFields, which does an
// insert_or_assign), so a stale pending named write could overwrite the newest
// generated-id write for the same primitive. Such pairs must stay in separate
// commands so ordering alone keeps "latest wins" true.
bool StaticReticlePatchesHaveNameIdConflict(const mfd::ReticlePatch& newest, const mfd::ReticlePatch& pending)
{
    const bool textsConflict = (!pending.texts.empty() && !newest.textsById.empty()) ||
                               (!pending.textsById.empty() && !newest.texts.empty());
    const bool letterSpacingsConflict =
        (!pending.letterSpacings.empty() && !newest.letterSpacingsById.empty()) ||
        (!pending.letterSpacingsById.empty() && !newest.letterSpacings.empty());
    const bool primitivePatchesConflict =
        (!pending.primitivePatches.empty() && !newest.primitivePatchesById.empty()) ||
        (!pending.primitivePatchesById.empty() && !newest.primitivePatches.empty());

    return textsConflict || letterSpacingsConflict || primitivePatchesConflict;
}

void MergeStaticReticlePatchFillingNewestAbsentFields(mfd::ReticlePatch& newest, const mfd::ReticlePatch& pending)
{
    FillStaticReticleScalarFields(newest, pending);
    MergeStaticReticleMapsWithinSameIdentificationSpace(newest, pending);
}

// Folds an undelivered delta into the newest upsert of the same dynamic reticle instance: the
// newest value wins field by field and no field sent once is lost. Returns false when the
// delta cannot be folded and must instead be sent whole before the newest batch: its writes are
// already kept in order, or its primitive maps and the newest ones mix name and generated-id
// addressing, which only ordering resolves (see StaticReticlePatchesHaveNameIdConflict).
bool TryFoldPendingDynamicDeltaIntoNewest(const bool pendingKeptInOrder,
                                          const mfd::ReticlePatch& pendingPatch,
                                          mfd::ReticlePatch* newestPatch)
{
    if (pendingKeptInOrder || newestPatch == nullptr ||
        StaticReticlePatchesHaveNameIdConflict(*newestPatch, pendingPatch))
    {
        return false;
    }

    MergeStaticReticlePatchFillingNewestAbsentFields(*newestPatch, pendingPatch);
    return true;
}

// Decides the fate of a pending upsert whose reticle the newest batch also names, `slot` being
// the first command of the newest batch for that reticle. Returns true when the upsert must be
// carried ahead of the newest batch; false when it was folded into the slot or is discarded.
bool KeepPendingDynamicUpsert(DynamicLifecycleOperation& operation,
                              const std::size_t operationIndex,
                              const DynamicLifecycleIndexes& indexes,
                              const DynamicUpsertSlot& slot)
{
    auto& pendingUpsert = std::get<mfd::UpsertDynamicReticleCommand>(operation.command);
    if (slot.patch == nullptr)
    {
        // The newest batch first removes this instance: its deltas are obsolete. When no pending
        // removal precedes it, the instance may exist only through this batch, so its first upsert
        // stays, without its patch, for the newest removal to find it.
        if (indexes.removal != kNoDynamicOperation || operationIndex != indexes.instanceFirst)
        {
            return false;
        }

        ReduceToExistenceOnlyUpsert(operation);
        return true;
    }

    // Another template without a removal: the runtime refuses it for this instance, which the
    // newest upsert replaces.
    if (DynamicTemplatesConflict(pendingUpsert.templateId, pendingUpsert.templateTransportId,
                                 *slot.templateId, *slot.templateTransportId))
    {
        return false;
    }

    // Same instance: the latest-state fold; not foldable deltas are applied ahead, in order.
    if (!TryFoldPendingDynamicDeltaIntoNewest(operation.keptInOrder, pendingUpsert.patch, slot.patch))
    {
        return true;
    }

    // The folded patch may address primitives by the generated id of the template.
    CompleteDynamicTemplateIdentity(*slot.templateId, *slot.templateTransportId,
                                    pendingUpsert.templateId, pendingUpsert.templateTransportId);
    return false;
}

// Same for any pending dynamic operation. A removal stays ahead of the newest batch, the barrier
// between two instances, unless the newest batch first removes the instance created after it:
// "removal, creation, removal" then reduces to the newest removal, which still finds an instance.
bool KeepPendingDynamicOperation(DynamicLifecycleOperation& operation,
                                 const std::size_t operationIndex,
                                 const DynamicOperationMap& pendingIndexes,
                                 const DynamicUpsertSlot& slot)
{
    if (operation.role == DynamicEntryRole::SetState)
    {
        // The newest set-level command replaces it.
        return false;
    }

    if (operation.role == DynamicEntryRole::ExistenceOnly)
    {
        return true;
    }

    const DynamicLifecycleIndexes& indexes = pendingIndexes.at(operation.key);
    if (indexes.ambiguousGroup != kNoDynamicOperation)
    {
        // Another key may name the same instance: keep the submission order, fold nothing.
        return true;
    }

    if (operation.role == DynamicEntryRole::Removal)
    {
        return slot.patch != nullptr || indexes.instanceFirst == kNoDynamicOperation;
    }

    return KeepPendingDynamicUpsert(operation, operationIndex, indexes, slot);
}

// Folds a pending static delta into the newest command targeting the same reticle.
// Simple top-level fields always merge field by field (newest wins). Map families are
// folded in place only when pending and newest share the same identification space;
// when a name/id conflict exists the pending maps are moved into `carried` so the
// caller can apply them *before* the newest command, keeping "latest wins" true after
// transport normalization. Returns true when `carried` received maps to apply.
bool FoldPendingStaticPatchIntoNewestKeepingLatestWins(mfd::ReticlePatch& newest,
                                                       mfd::ReticlePatch& pending,
                                                       mfd::ReticlePatch& carried)
{
    FillStaticReticleScalarFields(newest, pending);

    if (!StaticReticlePatchesHaveNameIdConflict(newest, pending))
    {
        MergeStaticReticleMapsWithinSameIdentificationSpace(newest, pending);
        return false;
    }

    carried.texts = std::move(pending.texts);
    carried.textsById = std::move(pending.textsById);
    carried.letterSpacings = std::move(pending.letterSpacings);
    carried.letterSpacingsById = std::move(pending.letterSpacingsById);
    carried.primitivePatches = std::move(pending.primitivePatches);
    carried.primitivePatchesById = std::move(pending.primitivePatchesById);
    return true;
}

// Collects the pending static reticle deltas, coalescing repeated updates for the
// same reticle into a single "latest pending state" per identity (the later update
// wins field by field). Two updates for the same reticle that would mix the named and
// the generated-id primitive spaces are kept as separate ordered entries instead of
// being coalesced, so their order alone keeps the later write winning. A key that may
// name one reticle with another key (see FindAmbiguousStateTargets) starts a new entry
// whenever another key of its group came last, so those updates keep their order. Of
// the updates that address no reticle, which the runtime refuses whatever their number,
// only the latest is kept.
void CollectStaticReticleUpdates(const std::vector<mfd::UserCommand>& source,
                                 std::vector<mfd::UpdateReticleCommand>& identifiedUpdates,
                                 StaticUpdateKeyToIndex& identifiedIndexes,
                                 AmbiguousStateTargets& ambiguous,
                                 std::optional<mfd::UpdateReticleCommand>& latestUnaddressedUpdate)
{
    identifiedUpdates.reserve(source.size());
    identifiedIndexes.reserve(source.size());

    for (const mfd::UserCommand& command : source)
    {
        const mfd::UpdateReticleCommand* update = std::get_if<mfd::UpdateReticleCommand>(&command);
        if (update == nullptr)
        {
            continue;
        }

        const std::string key = MakeStaticReticleKey(update->target);
        if (key.empty())
        {
            latestUnaddressedUpdate = *update;
            continue;
        }

        const bool newSegment = StartsStateTargetSegment(ambiguous, key);
        const auto [indexIt, inserted] = identifiedIndexes.try_emplace(key, identifiedUpdates.size());
        if (inserted || newSegment)
        {
            indexIt->second = identifiedUpdates.size();
            identifiedUpdates.push_back(*update);
            continue;
        }

        const std::size_t storedIndex = indexIt->second;
        if (StaticReticlePatchesHaveNameIdConflict(identifiedUpdates[storedIndex].patch, update->patch))
        {
            indexIt->second = identifiedUpdates.size();
            identifiedUpdates.push_back(*update);
            continue;
        }

        mfd::UpdateReticleCommand laterUpdate = *update;
        MergeStaticReticlePatchFillingNewestAbsentFields(laterUpdate.patch, identifiedUpdates[storedIndex].patch);
        identifiedUpdates[storedIndex] = std::move(laterUpdate);
    }
}

void IndexStaticReticleUpdates(const std::vector<mfd::UserCommand>& commands, StaticUpdateKeyToIndex& indexes)
{
    indexes.reserve(commands.size());

    for (std::size_t index = 0; index < commands.size(); ++index)
    {
        const mfd::UpdateReticleCommand* update = std::get_if<mfd::UpdateReticleCommand>(&commands[index]);
        if (update == nullptr)
        {
            continue;
        }

        const std::string key = MakeStaticReticleKey(update->target);
        if (key.empty())
        {
            continue;
        }

        indexes.try_emplace(key, index);
    }
}

void MergeContainerPatchFillingNewestAbsentFields(mfd::api1::ContainerStatePatch& newest,
                                                  const mfd::api1::ContainerStatePatch& pending)
{
    FillOptionalIfNewestAbsent(newest.visible, pending.visible);
    FillOptionalIfNewestAbsent(newest.enabled, pending.enabled);
    FillOptionalIfNewestAbsent(newest.scrollOffset, pending.scrollOffset);
}

// Same rule as CollectStaticReticleUpdates for container updates.
void CollectContainerUpdates(const std::vector<mfd::UserCommand>& commands,
                             std::vector<mfd::api1::UpdateContainerCommand>& identifiedUpdates,
                             ContainerUpdateKeyToIndex& identifiedIndexes,
                             AmbiguousStateTargets& ambiguous,
                             std::optional<mfd::api1::UpdateContainerCommand>& latestUnaddressedUpdate)
{
    identifiedUpdates.reserve(commands.size());
    identifiedIndexes.reserve(commands.size());
    for (const mfd::UserCommand& command : commands)
    {
        const auto* update = std::get_if<mfd::api1::UpdateContainerCommand>(&command);
        if (update == nullptr) continue;

        const std::string key = MakeContainerKey(update->target);
        if (key.empty())
        {
            latestUnaddressedUpdate = *update;
            continue;
        }

        const bool newSegment = StartsStateTargetSegment(ambiguous, key);
        const auto [position, inserted] = identifiedIndexes.try_emplace(key, identifiedUpdates.size());
        if (inserted || newSegment)
        {
            position->second = identifiedUpdates.size();
            identifiedUpdates.push_back(*update);
            continue;
        }

        mfd::api1::UpdateContainerCommand laterUpdate = *update;
        MergeContainerPatchFillingNewestAbsentFields(laterUpdate.patch, identifiedUpdates[position->second].patch);
        identifiedUpdates[position->second] = std::move(laterUpdate);
    }
}

void IndexContainerUpdates(const std::vector<mfd::UserCommand>& commands,
                           ContainerUpdateKeyToIndex& indexes)
{
    indexes.reserve(commands.size());
    for (std::size_t index = 0U; index < commands.size(); ++index)
    {
        const auto* update = std::get_if<mfd::api1::UpdateContainerCommand>(&commands[index]);
        if (update == nullptr) continue;
        const std::string key = MakeContainerKey(update->target);
        if (!key.empty()) indexes.try_emplace(key, index);
    }
}

constexpr unsigned kNoStateTargetClasses = 0U;
constexpr unsigned kMixedStateTargetClasses = 8U;

// Records the class pair of one spelling: the pair itself while all agree, else "mixed".
void NoteStateTargetClasses(unsigned& classes, const unsigned spelled) noexcept
{
    classes = classes == kNoStateTargetClasses || classes == spelled ? spelled : kMixedStateTargetClasses;
}

// Spellings of the static reticle (`containers` false) or container updates of both batches.
void CollectStateTargetSpellings(const std::vector<mfd::UserCommand>& pending,
                                 const std::vector<mfd::UserCommand>& newest,
                                 const bool containers,
                                 std::vector<StateTargetSpelling>& spellings)
{
    spellings.clear();
    for (const std::vector<mfd::UserCommand>* commands : {&pending, &newest})
    {
        for (const mfd::UserCommand& command : *commands)
        {
            const auto* update = containers ? nullptr : std::get_if<mfd::UpdateReticleCommand>(&command);
            const auto* container = containers ? std::get_if<mfd::api1::UpdateContainerCommand>(&command) : nullptr;
            if (update != nullptr)
            {
                spellings.push_back(SpellStaticReticle(update->target));
            }
            else if (container != nullptr)
            {
                spellings.push_back(SpellContainer(container->target));
            }
        }
    }
}

// Groups the static reticle and container keys of `pending` and `newest` that may name one target.
void FindAmbiguousStaticAndContainerTargets(const std::vector<mfd::UserCommand>& pending,
                                            const std::vector<mfd::UserCommand>& newest,
                                            AmbiguousStateTargets& staticTargets,
                                            AmbiguousStateTargets& containerTargets)
{
    // Spellings of one class pair are provably distinct: only a mix of classes needs the
    // spellings themselves.
    unsigned staticClasses = kNoStateTargetClasses;
    unsigned containerClasses = kNoStateTargetClasses;
    for (const std::vector<mfd::UserCommand>* commands : {&pending, &newest})
    {
        for (const mfd::UserCommand& command : *commands)
        {
            if (const auto* update = std::get_if<mfd::UpdateReticleCommand>(&command))
            {
                const bool byId = update->target.reticleId != 0U;
                NoteStateTargetClasses(
                    staticClasses, byId ? 4U : StateTargetClasses(update->target.page, update->target.pageId, false));
            }
            else if (const auto* container = std::get_if<mfd::api1::UpdateContainerCommand>(&command))
            {
                const bool byId = container->target.containerTransportId != 0U;
                NoteStateTargetClasses(
                    containerClasses, StateTargetClasses(container->target.page, container->target.pageId, byId));
            }
        }
    }

    std::vector<StateTargetSpelling> spellings;
    if (staticClasses == kMixedStateTargetClasses)
    {
        CollectStateTargetSpellings(pending, newest, false, spellings);
        FindAmbiguousStateTargets(spellings, staticTargets);
    }
    if (containerClasses == kMixedStateTargetClasses)
    {
        CollectStateTargetSpellings(pending, newest, true, spellings);
        FindAmbiguousStateTargets(spellings, containerTargets);
    }
}

// True when `commands` hold a static reticle update (`containers` false) or a container update
// that addresses no target.
bool ContainsUnaddressedUpdate(const std::vector<mfd::UserCommand>& commands, const bool containers)
{
    for (const mfd::UserCommand& command : commands)
    {
        const auto* update = containers ? nullptr : std::get_if<mfd::UpdateReticleCommand>(&command);
        const auto* container = containers ? std::get_if<mfd::api1::UpdateContainerCommand>(&command) : nullptr;
        if ((update != nullptr && MakeStaticReticleKey(update->target).empty()) ||
            (container != nullptr && MakeContainerKey(container->target).empty()))
        {
            return true;
        }
    }
    return false;
}

// --- Ordered state commands: page activation, page view, window display, strobe ---------------
//
// These commands are few per batch and are all kept by one rule, MergePendingStateCommands. Each
// kind describes itself through three overloads:
//  - MayShareStateTarget: both commands may act on the same target, so their order matters;
//  - ShareStateTarget: both provably act on the same target, so the later one absorbs the other;
//  - FillNewestAbsentStateFields: completes the later command with the fields only the earlier
//    one carries (nothing for a command that is a complete state).

// One page is active per window: the latest activation replaces any earlier one.
bool MayShareStateTarget(const mfd::ActivatePageCommand&, const mfd::ActivatePageCommand&) noexcept
{
    return true;
}

bool ShareStateTarget(const mfd::ActivatePageCommand&, const mfd::ActivatePageCommand&) noexcept
{
    return true;
}

void FillNewestAbsentStateFields(mfd::ActivatePageCommand&, const mfd::ActivatePageCommand&) noexcept
{
}

// The window has one display state, updated field by field.
bool MayShareStateTarget(const mfd::UpdateWindowDisplayCommand&, const mfd::UpdateWindowDisplayCommand&) noexcept
{
    return true;
}

bool ShareStateTarget(const mfd::UpdateWindowDisplayCommand&, const mfd::UpdateWindowDisplayCommand&) noexcept
{
    return true;
}

void FillNewestAbsentStateFields(mfd::UpdateWindowDisplayCommand& newest,
                                 const mfd::UpdateWindowDisplayCommand& pending)
{
    FillOptionalIfNewestAbsent(newest.patch.invertColors, pending.patch.invertColors);
    FillOptionalIfNewestAbsent(newest.patch.brightness, pending.patch.brightness);
    FillOptionalIfNewestAbsent(newest.patch.disabled, pending.patch.disabled);
}

// Appends a pending state command to the ordered list of its kind, or lets it absorb the
// previous command that may share its target when both provably share it.
template <typename Command>
void AppendPendingStateCommand(std::vector<Command>& ordered, const Command& command)
{
    for (std::size_t index = ordered.size(); index > 0U; --index)
    {
        Command& earlier = ordered[index - 1U];
        if (!MayShareStateTarget(earlier, command))
        {
            continue;
        }

        if (ShareStateTarget(earlier, command))
        {
            Command later = command;
            FillNewestAbsentStateFields(later, earlier);
            earlier = std::move(later);
            return;
        }
        break;
    }

    ordered.push_back(command);
}

template <typename Command>
bool HasLaterStateCommandOfSameTarget(const std::vector<Command>& ordered, const std::size_t index)
{
    for (std::size_t later = index + 1U; later < ordered.size(); ++later)
    {
        if (MayShareStateTarget(ordered[later], ordered[index]))
        {
            return true;
        }
    }

    return false;
}

template <typename Command>
Command* FindFirstStateCommandOfSameTarget(std::vector<mfd::UserCommand>& commands, const Command& pending)
{
    for (mfd::UserCommand& command : commands)
    {
        Command* const candidate = std::get_if<Command>(&command);
        if (candidate != nullptr && MayShareStateTarget(*candidate, pending))
        {
            return candidate;
        }
    }

    return nullptr;
}

// Keeps the undelivered commands of one state kind. Commands that may share a target stay in
// their order. The latest pending command of a target is absorbed by the first command of the
// newest batch for that target when both provably share it, the newest value winning field by
// field; every other pending command is carried, oldest first, ahead of the newest batch.
template <typename Command>
void MergePendingStateCommands(const std::vector<mfd::UserCommand>& pendingCommands,
                               std::vector<mfd::UserCommand>& newestCommands,
                               std::vector<mfd::UserCommand>& carriedOperations)
{
    std::vector<Command> ordered;
    for (const mfd::UserCommand& pendingCommand : pendingCommands)
    {
        if (const Command* const pending = std::get_if<Command>(&pendingCommand))
        {
            AppendPendingStateCommand(ordered, *pending);
        }
    }

    for (std::size_t index = 0U; index < ordered.size(); ++index)
    {
        Command* const following = HasLaterStateCommandOfSameTarget(ordered, index)
                                       ? nullptr
                                       : FindFirstStateCommandOfSameTarget(newestCommands, ordered[index]);
        if (following != nullptr && ShareStateTarget(*following, ordered[index]))
        {
            FillNewestAbsentStateFields(*following, ordered[index]);
            continue;
        }

        carriedOperations.push_back(mfd::UserCommand {std::move(ordered[index])});
    }
}

// Page of a page view or strobe update: its normalized name, or its generated id when it has no
// name (the runtime checks that both agree when both are given).
std::string MakeCommandPageKey(const std::string& page, const mfd::TransportId pageId)
{
    std::string key;
    if (CarriesNameFacet(page))
    {
        AppendNormalizedCompositeStringField(key, 'P', page);
    }
    else
    {
        mfd::detail::AppendCompositeUnsignedField(key, 'I', pageId);
    }
    return key;
}

// A page view is the complete view of one page. Of the pending views of one page spelling only
// the latest is kept, and the kept views go in the order of those latest views: whether or not
// two spellings name one page, the view written last is applied last. A view of the newest batch
// through the same spelling makes the pending one redundant.
void MergePendingPageViews(const std::vector<mfd::UserCommand>& pendingCommands,
                           const std::vector<mfd::UserCommand>& newestCommands,
                           std::vector<mfd::UserCommand>& carriedOperations)
{
    std::vector<const mfd::SetPageViewCommand*> ordered;
    std::unordered_map<std::string, std::size_t> latestOfKey;
    for (const mfd::UserCommand& command : pendingCommands)
    {
        if (const auto* view = std::get_if<mfd::SetPageViewCommand>(&command))
        {
            const auto [latest, inserted] =
                latestOfKey.try_emplace(MakeCommandPageKey(view->page, view->pageId), ordered.size());
            if (!inserted)
            {
                ordered[latest->second] = nullptr;
                latest->second = ordered.size();
            }
            ordered.push_back(view);
        }
    }
    if (ordered.empty())
    {
        return;
    }

    for (const mfd::UserCommand& command : newestCommands)
    {
        if (const auto* view = std::get_if<mfd::SetPageViewCommand>(&command))
        {
            const auto latest = latestOfKey.find(MakeCommandPageKey(view->page, view->pageId));
            if (latest != latestOfKey.end())
            {
                ordered[latest->second] = nullptr;
            }
        }
    }
    for (const mfd::SetPageViewCommand* view : ordered)
    {
        if (view != nullptr)
        {
            carriedOperations.push_back(mfd::UserCommand {*view});
        }
    }
}

// Target of a strobe update: its page, and the strobe it selects (generated id, else normalized
// name), empty when it selects none and acts on the current strobe of the page.
struct StrobeUpdateTarget
{
    std::string page;
    char pageClass = '-';
    std::string strobe;
};

StrobeUpdateTarget MakeStrobeUpdateTarget(const mfd::UpdateStrobeCommand& update)
{
    StrobeUpdateTarget target;
    target.page = MakeCommandPageKey(update.page, update.pageId);
    target.pageClass = CarriesNameFacet(update.page) ? 'n' : (update.pageId != 0U ? 'i' : '-');
    if (update.strobeId != 0U)
    {
        mfd::detail::AppendCompositeUnsignedField(target.strobe, 'I', update.strobeId);
    }
    else if (CarriesNameFacet(update.strobe))
    {
        AppendNormalizedCompositeStringField(target.strobe, 'N', update.strobe);
    }
    return target;
}

// Two pages may be one unless both are spelled alike (both by name, or both by id) and differ.
bool StrobePagesMayMatch(const StrobeUpdateTarget& first, const StrobeUpdateTarget& second) noexcept
{
    return first.page == second.page || first.pageClass != second.pageClass;
}

bool StrobeTargetsMatch(const StrobeUpdateTarget& first, const StrobeUpdateTarget& second) noexcept
{
    return first.page == second.page && first.strobe == second.strobe;
}

// Folds `later` into `earlier`, which acts on the same strobe: the later values win, and the target
// stays the earlier one (`later` selects the same strobe, or selects none and acts on it).
void FoldStrobeUpdate(mfd::UpdateStrobeCommand& earlier, const mfd::UpdateStrobeCommand& later)
{
    if (later.active.has_value())
    {
        earlier.active = later.active;
    }
    if (later.position.has_value())
    {
        earlier.position = later.position;
    }
}

// One pending strobe update kept for the merge, in order.
struct PendingStrobeEntry
{
    mfd::UpdateStrobeCommand update;
    StrobeUpdateTarget target;
    bool alive = true;
};

constexpr std::size_t kNoStrobeEntry = static_cast<std::size_t>(-1);

// Spelling classes of the strobe updates of both batches: page classes (one bit each), and per
// page the strobe classes (1 by name, 2 by generated id).
struct StrobeSpellingClasses
{
    unsigned pageClasses = 0U;
    std::unordered_map<std::string, unsigned> strobeClassesOfPage;
};

void NoteStrobeSpellingClasses(StrobeSpellingClasses& classes, const StrobeUpdateTarget& target)
{
    classes.pageClasses |= StatePageClassBit(target.pageClass);
    if (!target.strobe.empty())
    {
        classes.strobeClassesOfPage[target.page] |= target.strobe.front() == 'N' ? 1U : 2U;
    }
}

// Per-strobe folding state of one page (see MergePendingStrobeUpdates).
struct StrobePageFold
{
    // Entry of each strobe selected so far, and of the leading update that selects none.
    std::unordered_map<std::string, std::size_t> entryOfStrobe;
    std::size_t leading = kNoStrobeEntry;
    // Strobe selected last, when any.
    std::string selected;
    bool anySelection = false;
};

// Per-strobe rule: a selecting update folds into its strobe's entry, which moves to the end; one
// that selects nothing folds into the strobe selected last, or into the leading entry.
void PutStrobeUpdateFoldedPerStrobe(std::vector<PendingStrobeEntry>& ordered, StrobePageFold& fold, PendingStrobeEntry entry)
{
    if (!entry.target.strobe.empty())
    {
        fold.selected = entry.target.strobe;
        fold.anySelection = true;
        const auto [strobe, inserted] = fold.entryOfStrobe.try_emplace(entry.target.strobe, ordered.size());
        if (inserted)
        {
            ordered.push_back(std::move(entry));
            return;
        }
        PendingStrobeEntry moved = std::move(ordered[strobe->second]);
        ordered[strobe->second].alive = false;
        FoldStrobeUpdate(moved.update, entry.update);
        strobe->second = ordered.size();
        ordered.push_back(std::move(moved));
        return;
    }

    std::size_t& into = fold.anySelection ? fold.entryOfStrobe.at(fold.selected) : fold.leading;
    if (into != kNoStrobeEntry)
    {
        FoldStrobeUpdate(ordered[into].update, entry.update);
        return;
    }
    into = ordered.size();
    ordered.push_back(std::move(entry));
}

// Ordered rule: an update folds only into the previous update that may act on the same page,
// when both act on the same target.
void PutStrobeUpdateInOrder(std::vector<PendingStrobeEntry>& ordered, PendingStrobeEntry entry)
{
    for (std::size_t index = ordered.size(); index > 0U; --index)
    {
        PendingStrobeEntry& earlier = ordered[index - 1U];
        if (!earlier.alive || !StrobePagesMayMatch(earlier.target, entry.target))
        {
            continue;
        }
        if (StrobeTargetsMatch(earlier.target, entry.target))
        {
            FoldStrobeUpdate(earlier.update, entry.update);
            return;
        }
        break;
    }
    ordered.push_back(std::move(entry));
}

bool HasLaterStrobeUpdateOfPage(const std::vector<PendingStrobeEntry>& ordered, const std::size_t index)
{
    for (std::size_t later = index + 1U; later < ordered.size(); ++later)
    {
        if (ordered[later].alive && StrobePagesMayMatch(ordered[later].target, ordered[index].target))
        {
            return true;
        }
    }
    return false;
}

mfd::UpdateStrobeCommand* FindFirstStrobeUpdateOfPage(std::vector<mfd::UserCommand>& commands,
                                                      const StrobeUpdateTarget& target)
{
    for (mfd::UserCommand& command : commands)
    {
        auto* const candidate = std::get_if<mfd::UpdateStrobeCommand>(&command);
        if (candidate != nullptr && StrobePagesMayMatch(MakeStrobeUpdateTarget(*candidate), target))
        {
            return candidate;
        }
    }
    return nullptr;
}

// Strobe updates act on the strobe they select, or on the current strobe of their page when they
// select none; selecting a strobe makes it the current one. The updates of pages that may be one
// keep their order, except that an update of the same target as the update of that page just
// before it is folded into it. When every page is spelled alike (all by name, or all by id) and
// the strobes of a page are too, its updates fold per strobe: an update that selects a strobe
// folds into the entry of that strobe, which moves after the others of the page, so the strobe
// selected last stays current; one that selects nothing folds into the strobe selected last, or,
// before any selection, into a leading entry for the strobe current before the batch. Each page
// then keeps one entry per strobe at most, plus that leading entry.
void MergePendingStrobeUpdates(const std::vector<mfd::UserCommand>& pendingCommands,
                               std::vector<mfd::UserCommand>& newestCommands,
                               std::vector<mfd::UserCommand>& carriedOperations)
{
    std::vector<PendingStrobeEntry> entries;
    StrobeSpellingClasses classes;
    for (const mfd::UserCommand& command : pendingCommands)
    {
        if (const auto* update = std::get_if<mfd::UpdateStrobeCommand>(&command))
        {
            entries.push_back(PendingStrobeEntry {*update, MakeStrobeUpdateTarget(*update), true});
            NoteStrobeSpellingClasses(classes, entries.back().target);
        }
    }
    if (entries.empty())
    {
        return;
    }
    for (const mfd::UserCommand& command : newestCommands)
    {
        if (const auto* update = std::get_if<mfd::UpdateStrobeCommand>(&command))
        {
            NoteStrobeSpellingClasses(classes, MakeStrobeUpdateTarget(*update));
        }
    }

    // Pages spelled two ways, and pages whose strobes are, keep the ordered rule.
    const bool pagesProvable = !MixesClasses(classes.pageClasses) && (classes.pageClasses & 4U) == 0U;
    std::unordered_map<std::string, StrobePageFold> folds;
    std::vector<PendingStrobeEntry> ordered;
    ordered.reserve(entries.size());
    for (PendingStrobeEntry& entry : entries)
    {
        if (pagesProvable && !MixesClasses(classes.strobeClassesOfPage[entry.target.page]))
        {
            StrobePageFold& fold = folds[entry.target.page];
            PutStrobeUpdateFoldedPerStrobe(ordered, fold, std::move(entry));
        }
        else
        {
            PutStrobeUpdateInOrder(ordered, std::move(entry));
        }
    }

    // The latest pending update of a page may fold into the first update of the newest batch that
    // may act on that page, when both act on the same target; the others are carried, in order.
    for (std::size_t index = 0U; index < ordered.size(); ++index)
    {
        PendingStrobeEntry& entry = ordered[index];
        if (!entry.alive)
        {
            continue;
        }
        mfd::UpdateStrobeCommand* const following =
            HasLaterStrobeUpdateOfPage(ordered, index) ? nullptr : FindFirstStrobeUpdateOfPage(newestCommands, entry.target);
        if (following != nullptr && StrobeTargetsMatch(MakeStrobeUpdateTarget(*following), entry.target))
        {
            FillOptionalIfNewestAbsent(following->active, entry.update.active);
            FillOptionalIfNewestAbsent(following->position, entry.update.position);
            continue;
        }
        carriedOperations.push_back(mfd::UserCommand {std::move(entry.update)});
    }
}

void MergePendingBatchPreservingUndeliveredDeltas(std::optional<mfd::CommandBatch>& pendingBatch,
                                                  mfd::CommandBatch&& newestBatch)
{
    if (!pendingBatch.has_value())
    {
        pendingBatch = std::move(newestBatch);
        return;
    }

    if (pendingBatch->mappingHash != newestBatch.mappingHash)
    {
        pendingBatch = std::move(newestBatch);
        return;
    }

    if (ContainsResetWindowCommand(newestBatch.commands))
    {
        pendingBatch = std::move(newestBatch);
        return;
    }

    // The pending commands submitted after a pending reset are undelivered state like any
    // other: only those the reset voids are dropped, and the reset itself is sent first.
    const bool pendingHasReset = DropCommandsVoidedByReset(pendingBatch->commands);

    std::vector<DynamicLifecycleOperation> pendingDynamicOperations;
    DynamicOperationMap pendingDynamicIndexes;
    std::vector<mfd::UpdateReticleCommand> pendingStaticUpdates;
    StaticUpdateKeyToIndex pendingStaticIndexes;
    std::optional<mfd::UpdateReticleCommand> unaddressedPendingStaticUpdate;
    std::vector<mfd::api1::UpdateContainerCommand> pendingContainerUpdates;
    ContainerUpdateKeyToIndex pendingContainerIndexes;
    std::optional<mfd::api1::UpdateContainerCommand> unaddressedPendingContainerUpdate;
    AmbiguousDynamicTargets ambiguousDynamicTargets;
    FindAmbiguousDynamicTargets(pendingBatch->commands, newestBatch.commands, ambiguousDynamicTargets);
    CollectDynamicLifecycleCommands(
        pendingBatch->commands, pendingDynamicOperations, pendingDynamicIndexes, ambiguousDynamicTargets);
    AmbiguousStateTargets ambiguousStaticTargets;
    AmbiguousStateTargets ambiguousContainerTargets;
    FindAmbiguousStaticAndContainerTargets(
        pendingBatch->commands, newestBatch.commands, ambiguousStaticTargets, ambiguousContainerTargets);
    CollectStaticReticleUpdates(pendingBatch->commands,
                                pendingStaticUpdates,
                                pendingStaticIndexes,
                                ambiguousStaticTargets,
                                unaddressedPendingStaticUpdate);
    CollectContainerUpdates(pendingBatch->commands,
                            pendingContainerUpdates,
                            pendingContainerIndexes,
                            ambiguousContainerTargets,
                            unaddressedPendingContainerUpdate);
    // The runtime refuses a batch holding an update that addresses no target, whatever their
    // number: one such update of the newest batch makes the pending ones redundant.
    if (ContainsUnaddressedUpdate(newestBatch.commands, false))
    {
        unaddressedPendingStaticUpdate.reset();
    }
    if (ContainsUnaddressedUpdate(newestBatch.commands, true))
    {
        unaddressedPendingContainerUpdate.reset();
    }

    DynamicFirstCommandMap newestDynamicCommands;
    IndexFirstDynamicCommands(newestBatch.commands, newestDynamicCommands);

    mfd::CommandBatch mergedBatch = std::move(newestBatch);

    StaticUpdateKeyToIndex newestStaticIndexes;
    IndexStaticReticleUpdates(mergedBatch.commands, newestStaticIndexes);
    ContainerUpdateKeyToIndex newestContainerIndexes;
    IndexContainerUpdates(mergedBatch.commands, newestContainerIndexes);

    std::vector<mfd::UserCommand> carriedOperations;
    carriedOperations.reserve(pendingDynamicOperations.size() + pendingStaticUpdates.size() +
                              pendingContainerUpdates.size() + 2U);

    const std::vector<mfd::UserCommand>& pendingCommands = pendingBatch->commands;
    MergePendingStateCommands<mfd::ActivatePageCommand>(pendingCommands, mergedBatch.commands, carriedOperations);
    MergePendingPageViews(pendingCommands, mergedBatch.commands, carriedOperations);
    MergePendingStateCommands<mfd::UpdateWindowDisplayCommand>(pendingCommands,
                                                               mergedBatch.commands,
                                                               carriedOperations);

    for (std::size_t operationIndex = 0U; operationIndex < pendingDynamicOperations.size(); ++operationIndex)
    {
        DynamicLifecycleOperation& operation = pendingDynamicOperations[operationIndex];
        if (operation.key.empty())
        {
            continue;
        }

        const auto newestIt = newestDynamicCommands.find(operation.key);
        if (newestIt == newestDynamicCommands.end() ||
            KeepPendingDynamicOperation(operation,
                                        operationIndex,
                                        pendingDynamicIndexes,
                                        FindDynamicUpsertSlot(mergedBatch.commands, newestIt->second)))
        {
            // Carried ahead of the newest batch, in collection order: an existence-only upsert,
            // then the removal, then the upserts of the following instance.
            carriedOperations.push_back(std::move(operation.command));
        }
    }

    for (std::size_t pendingIndex = 0U; pendingIndex < pendingStaticUpdates.size(); ++pendingIndex)
    {
        mfd::UpdateReticleCommand& pendingUpdate = pendingStaticUpdates[pendingIndex];
        const std::string key = MakeStaticReticleKey(pendingUpdate.target);
        const auto newestIt = newestStaticIndexes.find(key);
        // Updates of one reticle kept apart by a name/id conflict are ordered: only the latest
        // may be folded into the newest update, the earlier ones stay ahead of it.
        // So are the updates of a key that may name one reticle with another key.
        const auto latestPendingIt = pendingStaticIndexes.find(key);
        const bool isLatestPendingUpdate =
            latestPendingIt != pendingStaticIndexes.end() && latestPendingIt->second == pendingIndex;
        if (newestIt == newestStaticIndexes.end() || !isLatestPendingUpdate ||
            IsAmbiguousStateTarget(ambiguousStaticTargets, key))
        {
            carriedOperations.push_back(mfd::UserCommand {std::move(pendingUpdate)});
            continue;
        }

        mfd::UpdateReticleCommand& newestUpdate =
            std::get<mfd::UpdateReticleCommand>(mergedBatch.commands[newestIt->second]);

        mfd::UpdateReticleCommand carriedUpdate;
        carriedUpdate.target = pendingUpdate.target;
        if (FoldPendingStaticPatchIntoNewestKeepingLatestWins(newestUpdate.patch,
                                                              pendingUpdate.patch,
                                                              carriedUpdate.patch))
        {
            carriedOperations.push_back(mfd::UserCommand {std::move(carriedUpdate)});
        }
    }

    if (unaddressedPendingStaticUpdate.has_value())
    {
        carriedOperations.push_back(mfd::UserCommand {std::move(*unaddressedPendingStaticUpdate)});
    }

    for (mfd::api1::UpdateContainerCommand& pendingUpdate : pendingContainerUpdates)
    {
        const std::string key = MakeContainerKey(pendingUpdate.target);
        const auto newestIt = newestContainerIndexes.find(key);
        if (newestIt == newestContainerIndexes.end() || IsAmbiguousStateTarget(ambiguousContainerTargets, key))
        {
            carriedOperations.push_back(mfd::UserCommand {std::move(pendingUpdate)});
            continue;
        }

        auto& newestUpdate =
            std::get<mfd::api1::UpdateContainerCommand>(mergedBatch.commands[newestIt->second]);
        MergeContainerPatchFillingNewestAbsentFields(newestUpdate.patch, pendingUpdate.patch);
    }

    if (unaddressedPendingContainerUpdate.has_value())
    {
        carriedOperations.push_back(mfd::UserCommand {std::move(*unaddressedPendingContainerUpdate)});
    }

    MergePendingStrobeUpdates(pendingCommands, mergedBatch.commands, carriedOperations);

    for (const mfd::UserCommand& pendingCommand : pendingCommands)
    {
        if (std::holds_alternative<mfd::api1::UpdateWidgetCommand>(pendingCommand))
        {
            carriedOperations.push_back(pendingCommand);
        }
    }

    if (carriedOperations.empty())
    {
        if (pendingHasReset)
        {
            PrependResetWindowCommand(mergedBatch.commands);
        }
        pendingBatch = std::move(mergedBatch);
        return;
    }

    mergedBatch.commands.insert(mergedBatch.commands.begin(),
                                std::make_move_iterator(carriedOperations.begin()),
                                std::make_move_iterator(carriedOperations.end()));
    if (pendingHasReset)
    {
        PrependResetWindowCommand(mergedBatch.commands);
    }
    pendingBatch = std::move(mergedBatch);
}

// Moves the entries of a bulk upsert from `keptEntries` on into a second command for the same
// page and template.
mfd::UpsertDynamicReticlesCommand TakeBulkUpsertEntriesFrom(mfd::UpsertDynamicReticlesCommand& bulk,
                                                           const std::size_t keptEntries)
{
    const auto firstMoved = bulk.reticles.begin() + static_cast<std::ptrdiff_t>(keptEntries);
    mfd::UpsertDynamicReticlesCommand remainder;
    remainder.page = bulk.page;
    remainder.pageId = bulk.pageId;
    remainder.templateId = bulk.templateId;
    remainder.templateTransportId = bulk.templateTransportId;
    remainder.reticles.assign(std::make_move_iterator(firstMoved), std::make_move_iterator(bulk.reticles.end()));
    bulk.reticles.erase(firstMoved, bulk.reticles.end());
    return remainder;
}

// The runtime applies one batch atomically and refuses a batch above the atomic work limit, so
// a larger batch could never be delivered and would block every later one. Keeps in `batch` the
// leading commands that fit the limit and returns the remainder, in order, with the same
// sequence and mapping hash; returns nothing when the whole batch fits. A bulk upsert that
// straddles the limit is cut between two entries. The kept part is never empty.
std::optional<mfd::CommandBatch> TakeCommandsBeyondAtomicWorkLimit(mfd::CommandBatch& batch)
{
    std::size_t workUnits = 0U;
    for (std::size_t index = 0U; index < batch.commands.size(); ++index)
    {
        const std::size_t freeUnits = mfd::detail::kMaxAtomicCommandWorkUnits - workUnits;
        const std::size_t commandUnits = mfd::detail::EstimateCommandWorkUnits(batch.commands[index]);
        if (commandUnits <= freeUnits)
        {
            workUnits += commandUnits;
            continue;
        }

        mfd::CommandBatch remainder;
        remainder.sequence = batch.sequence;
        remainder.mappingHash = batch.mappingHash;
        remainder.fragment = batch.fragment;
        remainder.commands.reserve(batch.commands.size() - index);
        std::size_t firstMovedCommand = index;
        auto* const bulk = std::get_if<mfd::UpsertDynamicReticlesCommand>(&batch.commands[index]);
        if (bulk != nullptr && freeUnits > 0U)
        {
            remainder.commands.emplace_back(TakeBulkUpsertEntriesFrom(*bulk, freeUnits));
            firstMovedCommand = index + 1U;
        }

        const auto firstMoved = batch.commands.begin() + static_cast<std::ptrdiff_t>(firstMovedCommand);
        remainder.commands.insert(remainder.commands.end(),
                                  std::make_move_iterator(firstMoved),
                                  std::make_move_iterator(batch.commands.end()));
        batch.commands.erase(firstMoved, batch.commands.end());
        return remainder;
    }

    return std::nullopt;
}

// Merges `newestBatch` into `pendingBatch` unless the result, with the `sendingUnits` of the part
// being sent, would exceed LatestBatchPublisher::kMaxUnsentWorkUnits; then leaves both batches
// untouched and returns false. A merge never holds more units than its two batches together, so
// the merge is made in place when they fit, and on copies only near the cap.
bool MergeWithinUnsentWorkUnitCap(std::optional<mfd::CommandBatch>& pendingBatch,
                                  mfd::CommandBatch& newestBatch,
                                  const std::size_t sendingUnits)
{
    constexpr std::size_t cap = LatestBatchPublisher::kMaxUnsentWorkUnits;
    const std::size_t pendingUnits = pendingBatch ? mfd::detail::EstimateCommandWorkUnits(*pendingBatch) : 0U;
    const std::size_t newestUnits = mfd::detail::EstimateCommandWorkUnits(newestBatch);
    const std::size_t unsentUnits = std::min(cap, pendingUnits) + std::min(cap, sendingUnits);
    if (unsentUnits <= cap && newestUnits <= cap - unsentUnits)
    {
        MergePendingBatchPreservingUndeliveredDeltas(pendingBatch, std::move(newestBatch));
        return true;
    }

    std::optional<mfd::CommandBatch> merged = pendingBatch;
    MergePendingBatchPreservingUndeliveredDeltas(merged, mfd::CommandBatch {newestBatch});
    const std::size_t mergedUnits = mfd::detail::EstimateCommandWorkUnits(*merged);
    if (sendingUnits > cap || mergedUnits > cap - sendingUnits)
    {
        return false;
    }
    pendingBatch = std::move(merged);
    return true;
}

constexpr char kUnsentBatchFullError[] =
    "Unsent batch is full (LatestBatchPublisher::kMaxUnsentWorkUnits work units); retry this batch once the "
    "unsent batch is delivered";

template<typename ImplType>
void StartWorker(ImplType& impl)
{
    if (!impl.ready || !impl.sendFunction)
    {
        return;
    }

    impl.worker = std::thread(
        [&impl]()
        {
            {
                std::lock_guard<std::mutex> lock(impl.mutex);
                impl.workerId = std::this_thread::get_id();
            }
            for (;;)
            {
                mfd::CommandBatch batch;
                std::uint64_t sentGeneration = 0U;

                {
                    std::unique_lock<std::mutex> lock(impl.mutex);
                    impl.wakeCondition.wait(
                        lock,
                        [&impl]()
                        {
                            return impl.stopRequested ||
                                   (impl.pendingBatch.has_value() && !impl.retryBlocked);
                        });

                    if (impl.stopRequested)
                    {
                        break;
                    }

                    batch = std::move(*impl.pendingBatch);
                    // What exceeds one atomic batch stays pending and is sent right after.
                    impl.pendingBatch = TakeCommandsBeyondAtomicWorkLimit(batch);
                    impl.sending = true;
                    impl.sendingWidgetCommands = CountWidgetCommands(batch.commands);
                    impl.sendingWorkUnits = mfd::detail::EstimateCommandWorkUnits(batch);
                    sentGeneration = impl.submissionGeneration;
                }

                bool success = false;
                std::string error;

                try
                {
                    success = impl.sendFunction(batch);
                    if (!success)
                    {
                        error = impl.errorFunction ? impl.errorFunction() : "Unable to send the latest command batch";
                        if (error.empty())
                        {
                            error = "Unable to send the latest command batch";
                        }
                    }
                }
                catch (const std::exception& exception)
                {
                    error = exception.what();
                }
                catch (...)
                {
                    error = "Unknown exception while sending the latest command batch";
                }

                {
                    std::lock_guard<std::mutex> lock(impl.mutex);
                    impl.sending = false;
                    impl.sendingWidgetCommands = 0U;
                    impl.sendingWorkUnits = 0U;
                    if (success)
                    {
                        impl.lastError.clear();
                        if (!impl.pendingBatch.has_value() && impl.keptBatch.has_value())
                        {
                            // The unsent batch is delivered: the kept batch is sent next.
                            impl.pendingBatch = std::move(impl.keptBatch);
                            impl.keptBatch.reset();
                        }
                    }
                    else
                    {
                        if (!impl.stopRequested)
                        {
                            std::optional<mfd::CommandBatch> retryBatch {std::move(batch)};
                            if (impl.pendingBatch.has_value())
                            {
                                MergePendingBatchPreservingUndeliveredDeltas(
                                    retryBatch,
                                    std::move(*impl.pendingBatch));
                            }
                            impl.pendingBatch = std::move(retryBatch);
                            // A submission accepted during the send makes the merged batch
                            // sendable once more; without one, wait for the next submission.
                            impl.retryBlocked = impl.submissionGeneration == sentGeneration;
                        }
                        impl.lastError = std::move(error);
                    }
                }

                impl.idleCondition.notify_all();
            }

            {
                std::lock_guard<std::mutex> lock(impl.mutex);
                impl.workerId = {};
            }
            impl.idleCondition.notify_all();
        });
}

} // namespace

// Submission rules of LatestBatchPublisher. A named friend, so that they can read its private Impl
// without exposing them in the public header.
struct LatestBatchPublisherSubmission
{
    static void RecordRefusal(LatestBatchPublisher::Impl& impl, const char* refusal, bool fromWorker);
    static const char* Accept(LatestBatchPublisher::Impl& impl, mfd::CommandBatch& batch, bool keepRefused);
    static bool TakesSubmissions(LatestBatchPublisher::Impl& impl);
    static bool Submit(LatestBatchPublisher::Impl& impl, mfd::CommandBatch batch, bool keepRefused);
};

// Records a refusal. Only a send can empty the unsent batch: a refusal wakes a blocked retry, at
// most one attempt per refusal. Callback refusals wake nothing, so they cannot loop.
void LatestBatchPublisherSubmission::RecordRefusal(LatestBatchPublisher::Impl& impl, const char* refusal, const bool fromWorker)
{
    impl.lastError = refusal;
    if (impl.retryBlocked && !fromWorker)
    {
        impl.retryBlocked = false;
        impl.wakeCondition.notify_one();
    }
}

// Offers `batch` to the unsent state; returns nullptr when it is accepted, else why it is refused.
// A batch submitted when nothing is unsent (nothing pending, nothing being sent) is always
// accepted, whatever its size: the worker sends it as consecutive batches of at most 512 units.
// Otherwise the widget limit and the cap apply to the merge. With `keepRefused` (a batch built by
// a BatchBuilder), a batch those limits refuse is kept whole behind the unsent batch instead.
const char* LatestBatchPublisherSubmission::Accept(LatestBatchPublisher::Impl& impl, mfd::CommandBatch& batch, const bool keepRefused)
{
    if (impl.keptBatch.has_value())
    {
        if (!keepRefused)
        {
            return kUnsentBatchFullError;
        }
        // A builder that raced the one whose batch is kept: merged behind it, in order.
        MergePendingBatchPreservingUndeliveredDeltas(impl.keptBatch, std::move(batch));
        return nullptr;
    }
    if (!impl.pendingBatch.has_value() && !impl.sending)
    {
        impl.pendingBatch = std::move(batch);
        return nullptr;
    }

    const std::size_t queuedWidgets = impl.pendingBatch ? CountWidgetCommands(impl.pendingBatch->commands) : 0U;
    const char* refusal = nullptr;
    if (queuedWidgets + impl.sendingWidgetCommands + CountWidgetCommands(batch.commands) > 4096U)
    {
        refusal = "Widget confirmation queue is full; retry this batch after sending resumes";
    }
    else if (!MergeWithinUnsentWorkUnitCap(impl.pendingBatch, batch, impl.sendingWorkUnits))
    {
        refusal = kUnsentBatchFullError;
    }
    if (refusal != nullptr && keepRefused)
    {
        impl.keptBatch = std::move(batch);
        return nullptr;
    }
    return refusal;
}

// Checks that `impl` takes submissions; records why not otherwise.
bool LatestBatchPublisherSubmission::TakesSubmissions(LatestBatchPublisher::Impl& impl)
{
    if (!impl.ready)
    {
        if (impl.lastError.empty())
        {
            impl.lastError = "Latest batch publisher is not ready";
        }
        return false;
    }
    if (impl.stopRequested)
    {
        impl.lastError = "Latest batch publisher has been stopped";
        return false;
    }
    return true;
}

// Submits `batch` (see Accept) and wakes the worker when it is accepted.
bool LatestBatchPublisherSubmission::Submit(LatestBatchPublisher::Impl& impl, mfd::CommandBatch batch, const bool keepRefused)
{
    {
        std::lock_guard<std::mutex> lock(impl.mutex);
        if (!TakesSubmissions(impl))
        {
            return false;
        }

        const bool fromWorker = impl.workerId == std::this_thread::get_id();
        const char* const refusal = Accept(impl, batch, keepRefused);
        if (refusal != nullptr)
        {
            RecordRefusal(impl, refusal, fromWorker);
            return false;
        }
        impl.retryBlocked = false;
        if (!fromWorker)
        {
            ++impl.submissionGeneration;
        }
    }

    impl.wakeCondition.notify_one();
    return true;
}

std::unique_ptr<mfd::CommandClient> MakeOwnedClient(const mfd::WindowCommandTransportConfig& config)
{
    return std::make_unique<mfd::CommandClient>(config);
}

std::unique_ptr<mfd::CommandClient> MakeOwnedClient(const mfd::WindowUdpCommandTransport& config)
{
    return std::make_unique<mfd::CommandClient>(config);
}

LatestBatchPublisher::LatestBatchPublisher(const mfd::WindowCommandTransportConfig& config)
    : impl_(std::make_unique<Impl>())
{
    impl_->ownedClient = MakeOwnedClient(config);
    impl_->ready = impl_->ownedClient != nullptr && impl_->ownedClient->IsReady();
    impl_->lastError =
        impl_->ready ? std::string {} :
                       (impl_->ownedClient == nullptr ? "Unable to create the realtime command client"
                                                      : impl_->ownedClient->LastError());

    if (impl_->ready)
    {
        mfd::CommandClient* client = impl_->ownedClient.get();
        impl_->sendFunction = [client](const mfd::CommandBatch& batch)
        {
            return client->SendBatch(batch);
        };
        impl_->errorFunction = [client]()
        {
            return client->LastError();
        };
    }

    StartWorker(*impl_);
}

LatestBatchPublisher::LatestBatchPublisher(const mfd::WindowUdpCommandTransport& config)
    : impl_(std::make_unique<Impl>())
{
    impl_->ownedClient = MakeOwnedClient(config);
    impl_->ready = impl_->ownedClient != nullptr && impl_->ownedClient->IsReady();
    impl_->lastError =
        impl_->ready ? std::string {} :
                       (impl_->ownedClient == nullptr ? "Unable to create the realtime UDP command client"
                                                      : impl_->ownedClient->LastError());

    if (impl_->ready)
    {
        mfd::CommandClient* client = impl_->ownedClient.get();
        impl_->sendFunction = [client](const mfd::CommandBatch& batch)
        {
            return client->SendBatch(batch);
        };
        impl_->errorFunction = [client]()
        {
            return client->LastError();
        };
    }

    StartWorker(*impl_);
}

LatestBatchPublisher::LatestBatchPublisher(SendFunction sendFunction, ErrorFunction errorFunction)
    : impl_(std::make_unique<Impl>())
{
    impl_->sendFunction = std::move(sendFunction);
    impl_->errorFunction = std::move(errorFunction);
    impl_->ready = static_cast<bool>(impl_->sendFunction);
    if (!impl_->ready)
    {
        impl_->lastError = "Latest batch publisher requires a valid send callback";
    }

    StartWorker(*impl_);
}

LatestBatchPublisher::~LatestBatchPublisher()
{
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        if (impl_->workerId == std::this_thread::get_id())
        {
            // The callback still uses Impl after returning. Enforce the lifetime
            // precondition instead of detaching or allowing a use-after-free.
            std::terminate();
        }
    }
    Stop();
}

bool LatestBatchPublisher::IsReady() const noexcept
{
    if (impl_ == nullptr)
    {
        return false;
    }

    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->ready && !impl_->stopRequested;
}

bool LatestBatchPublisher::SubmitLatest(mfd::CommandBatch batch)
{
    if (impl_ == nullptr)
    {
        return false;
    }
    return LatestBatchPublisherSubmission::Submit(*impl_, std::move(batch), false);
}

bool LatestBatchPublisher::SubmitLatest(BatchBuilder batchBuilder)
{
    if (impl_ == nullptr)
    {
        return false;
    }

    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        if (!LatestBatchPublisherSubmission::TakesSubmissions(*impl_))
        {
            return false;
        }
        if (!batchBuilder)
        {
            impl_->lastError = "Latest batch publisher requires a valid batch builder";
            return false;
        }
        if (impl_->keptBatch.has_value())
        {
            // Refused before the builder runs, so the client's staged changes stay unsent.
            LatestBatchPublisherSubmission::RecordRefusal(
                *impl_, kUnsentBatchFullError, impl_->workerId == std::this_thread::get_id());
            return false;
        }
    }

    // User code may query or stop the publisher while building. Readiness and stop are checked
    // again before queuing. A limit never refuses the built batch: its builder may already have
    // committed the client's last-sent state.
    return LatestBatchPublisherSubmission::Submit(*impl_, batchBuilder(), true);
}

bool LatestBatchPublisher::SubmitLatest(std::vector<mfd::UserCommand> commands, const std::uint32_t sequence)
{
    mfd::CommandBatch batch;
    batch.sequence = sequence;
    batch.commands = std::move(commands);
    return SubmitLatest(std::move(batch));
}

void LatestBatchPublisher::Flush()
{
    if (impl_ == nullptr)
    {
        return;
    }

    std::unique_lock<std::mutex> lock(impl_->mutex);
    impl_->idleCondition.wait(
        lock,
        [this]()
        {
            return (!impl_->pendingBatch.has_value() || impl_->retryBlocked) && !impl_->sending;
        });
}

void LatestBatchPublisher::Stop()
{
    if (impl_ == nullptr)
    {
        return;
    }

    bool calledFromWorker = false;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        impl_->stopRequested = true;
        impl_->pendingBatch.reset();
        impl_->keptBatch.reset();
        impl_->retryBlocked = false;
        calledFromWorker = impl_->workerId == std::this_thread::get_id();
    }

    impl_->wakeCondition.notify_all();
    impl_->idleCondition.notify_all();
    if (calledFromWorker)
    {
        // Never wait for a joiner that may itself be waiting for this callback.
        return;
    }

    std::lock_guard<std::mutex> joinLock(impl_->joinMutex);
    if (impl_->worker.joinable())
    {
        impl_->worker.join();
        std::lock_guard<std::mutex> lock(impl_->mutex);
        impl_->workerId = {};
    }
}

std::string LatestBatchPublisher::LastError() const
{
    if (impl_ == nullptr)
    {
        return {};
    }

    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->lastError;
}
} // namespace mfd::client
