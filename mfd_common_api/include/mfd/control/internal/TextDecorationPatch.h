/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
#pragma once

/**
 * @file
 * @brief Shared rules for the text-decoration patch across client, transport and runtime stages.
 */

#include <optional>

#include "mfd/control/CommandTypes.h"
#include "mfd/model/Reticle.h"

namespace mfd::detail
{
/** @brief Returns true when the patch carries no decoration flag. */
[[nodiscard]] inline bool IsEmptyTextDecorationPatch(const TextDecorationPatch& patch) noexcept
{
    return !patch.boxed && !patch.crossed && !patch.underlined && !patch.struckThrough;
}

/** @brief Returns true when both patches carry the same flags with the same values. */
[[nodiscard]] inline bool EqualTextDecorationPatch(const TextDecorationPatch& lhs,
                                                   const TextDecorationPatch& rhs) noexcept
{
    return lhs.boxed == rhs.boxed && lhs.crossed == rhs.crossed && lhs.underlined == rhs.underlined &&
           lhs.struckThrough == rhs.struckThrough;
}

/** @brief Copies one flag when the newer patch carries it, keeping the older value otherwise. */
inline void OverrideTextDecorationFlag(std::optional<bool>& destination, const std::optional<bool>& newer) noexcept
{
    if (newer.has_value())
    {
        destination = newer;
    }
}

/**
 * @brief Accumulates a newer patch over an older one, flag by flag.
 * @param destination Older patch, updated in place.
 * @param newer Latest patch; each flag it carries overrides @p destination.
 */
inline void OverrideTextDecorationPatch(TextDecorationPatch& destination, const TextDecorationPatch& newer) noexcept
{
    OverrideTextDecorationFlag(destination.boxed, newer.boxed);
    OverrideTextDecorationFlag(destination.crossed, newer.crossed);
    OverrideTextDecorationFlag(destination.underlined, newer.underlined);
    OverrideTextDecorationFlag(destination.struckThrough, newer.struckThrough);
}

/**
 * @brief Carries flags of a pending patch into the newest one without overriding it.
 * @param newest Latest patch, completed in place.
 * @param pending Older patch whose flags survive only where @p newest is silent.
 */
inline void FillAbsentTextDecorationPatch(TextDecorationPatch& newest, const TextDecorationPatch& pending) noexcept
{
    TextDecorationPatch merged = pending;
    OverrideTextDecorationPatch(merged, newest);
    newest = merged;
}

/** @brief Copies one flag into the delta when it differs from the previously published value. */
inline void CopyChangedTextDecorationFlag(const std::optional<bool>& desired,
                                          const std::optional<bool>& previous,
                                          std::optional<bool>& delta) noexcept
{
    if (desired.has_value() && desired != previous)
    {
        delta = desired;
    }
}

/**
 * @brief Keeps in @p delta only the flags that changed since the previously published patch.
 * @param desired Patch describing the wanted state.
 * @param previous Patch last published.
 * @param delta Receives the changed flags; other flags are left untouched.
 */
inline void CopyChangedTextDecorationPatch(const TextDecorationPatch& desired,
                                           const TextDecorationPatch& previous,
                                           TextDecorationPatch& delta) noexcept
{
    CopyChangedTextDecorationFlag(desired.boxed, previous.boxed, delta.boxed);
    CopyChangedTextDecorationFlag(desired.crossed, previous.crossed, delta.crossed);
    CopyChangedTextDecorationFlag(desired.underlined, previous.underlined, delta.underlined);
    CopyChangedTextDecorationFlag(desired.struckThrough, previous.struckThrough, delta.struckThrough);
}

/**
 * @brief Builds the patch that reproduces a complete decoration state.
 * @param decoration Decorations to reproduce.
 * @return Patch carrying the four flags.
 */
[[nodiscard]] inline TextDecorationPatch MakeTextDecorationPatch(const TextDecoration& decoration) noexcept
{
    TextDecorationPatch patch;
    patch.boxed = decoration.boxed;
    patch.crossed = decoration.crossed;
    patch.underlined = decoration.underlined;
    patch.struckThrough = decoration.struckThrough;
    return patch;
}

/**
 * @brief Applies the flags carried by a patch to authored decorations.
 * @param patch Flags to apply.
 * @param decoration Decorations updated in place.
 * @return true when the patch carried at least one flag.
 */
inline bool ApplyTextDecorationPatch(const TextDecorationPatch& patch, TextDecoration& decoration) noexcept
{
    decoration.boxed = patch.boxed.value_or(decoration.boxed);
    decoration.crossed = patch.crossed.value_or(decoration.crossed);
    decoration.underlined = patch.underlined.value_or(decoration.underlined);
    decoration.struckThrough = patch.struckThrough.value_or(decoration.struckThrough);
    return !IsEmptyTextDecorationPatch(patch);
}
} // namespace mfd::detail
