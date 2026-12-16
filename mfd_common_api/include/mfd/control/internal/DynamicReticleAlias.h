/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
#pragma once

/**
 * @file
 * @brief Internal spelling of the in-process id of a dynamic reticle addressed by runtime id only.
 *
 * @details CommandProcessor names such a reticle with this alias; LatestBatchPublisher reads it back
 * to know which authored names designate the same reticle. One definition keeps the two in step.
 */

#include "mfd/runtime/GeneratedTransportMap.h"

#include <limits>
#include <string>
#include <string_view>

namespace mfd::detail
{
/** @brief Prefix of the alias; the runtime id follows in decimal, without leading zero. */
inline constexpr std::string_view kRuntimeDynamicReticleAliasPrefix = "__runtime_dynamic_";

/**
 * @brief In-process reticle id of a dynamic reticle addressed by runtime id only.
 * @param runtimeReticleId Runtime id, not 0.
 * @return The prefix followed by @p runtimeReticleId in decimal.
 */
inline std::string MakeRuntimeDynamicReticleAlias(const RuntimeDynamicId runtimeReticleId)
{
    return std::string(kRuntimeDynamicReticleAliasPrefix) + std::to_string(runtimeReticleId);
}

/**
 * @brief The runtime id whose alias is @p normalizedName.
 * @param normalizedName Reticle id as the runtime compares it (trimmed, lower case).
 * @return The runtime id that MakeRuntimeDynamicReticleAlias() spells as @p normalizedName, or 0
 * when it spells none (another text, a leading zero, a value above the largest runtime id).
 * @note At most 21 digits are read: a longer number overflows first.
 */
inline RuntimeDynamicId RuntimeIdOfDynamicReticleAlias(const std::string_view normalizedName) noexcept
{
    const std::string_view prefix = kRuntimeDynamicReticleAliasPrefix;
    if (normalizedName.size() <= prefix.size() || normalizedName.substr(0U, prefix.size()) != prefix ||
        normalizedName[prefix.size()] == '0')
    {
        return 0U;
    }

    constexpr RuntimeDynamicId kLargest = std::numeric_limits<RuntimeDynamicId>::max();
    RuntimeDynamicId runtimeId = 0U;
    for (const char character : normalizedName.substr(prefix.size()))
    {
        if (character < '0' || character > '9')
        {
            return 0U;
        }
        const auto digit = static_cast<RuntimeDynamicId>(character - '0');
        if (runtimeId > (kLargest - digit) / 10U)
        {
            return 0U;
        }
        runtimeId = runtimeId * 10U + digit;
    }
    return runtimeId;
}
} // namespace mfd::detail
