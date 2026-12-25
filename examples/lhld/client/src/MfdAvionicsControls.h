/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
#pragma once

/**
 * @file
 * @brief Pure option-select-button actions of the overlay and added pages.
 */

#include "MfdTypes.h"

namespace lhld
{
/**
 * @addtogroup lhld_integration
 * @{
 */

/**
 * @brief Applies one button press to the overlay and page controls.
 * @param controls Controls to update.
 * @param page Displayed page.
 * @param osbOneBased Pressed button in [1, kOsbCount].
 * @return `true` when the button is owned by these controls. A `false` result
 * leaves @p controls unchanged so the caller can apply its own action.
 */
bool ApplyAvionicsOsb(AvionicsControls& controls, MfdPage page, int osbOneBased) noexcept;

/**
 * @brief Returns the stores presentation effectively drawn.
 * @param masterMode Aircraft master mode.
 * @param requested Presentation requested by the operator.
 * @return The inventory in navigation mode, which has no weapon data, otherwise
 * the requested presentation.
 */
StoresView EffectiveStoresView(MasterMode masterMode, StoresView requested) noexcept;

/**
 * @brief Returns to the main view of every format.
 * @param controls Controls whose SMS view and HSD control page are closed.
 * @note Call it when another format or master mode is displayed, so a format
 * never reopens on a secondary page.
 */
void ResetSecondaryViews(AvionicsControls& controls) noexcept;

/**
 * @brief Returns the next loaded station carrying a weapon of one master mode.
 * @param stores Stores state.
 * @param masterMode Master mode selecting missiles or air-to-ground weapons.
 * @return Station after the selected one, wrapping around, or 0 when none is loaded.
 */
int NextWeaponStation(const StoresState& stores, MasterMode masterMode) noexcept;

/**
 * @brief Selects a weapon usable in the current master mode.
 * @param stores Stores state; unchanged in navigation mode or when the selected
 * station already carries a suitable weapon.
 * @param masterMode Entered master mode.
 */
void SelectWeaponForMasterMode(StoresState& stores, MasterMode masterMode) noexcept;

/** @} */
} // namespace lhld
