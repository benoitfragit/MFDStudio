/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
#pragma once

/**
 * @file
 * @brief Format selection, format menu and page resolution for one MFD.
 */

#include <array>
#include <cstddef>

#include "MfdTypes.h"

namespace lhld
{
/**
 * @addtogroup lhld_integration
 * @{
 */

/** @brief Number of master modes that remember their own formats. */
inline constexpr std::size_t kMasterModeCount = 4U;

/**
 * @brief Returns the authored page that presents the current selection.
 * @param selection Formats assigned to the MFD.
 * @param masterMode Aircraft master mode; FCR and SMS present another page in A-G.
 * @param controls Page-level controls, such as the SMS view or the HSD control page.
 * @return Page to activate in the runtime.
 */
MfdPage ResolveMfdPage(const MfdFormatSelection& selection,
                       MasterMode masterMode,
                       const AvionicsControls& controls) noexcept;

/**
 * @brief Returns the exact page name authored in `lhld_window.json`.
 * @param page Semantic page.
 * @return Null-terminated authored name with static storage duration.
 */
const char* MfdPageName(MfdPage page) noexcept;

/**
 * @brief Returns the mnemonic drawn next to a format-select button.
 * @param format Format assigned to the button.
 * @return Mnemonic, or an empty string for @ref MfdFormat::Blank.
 */
const char* MfdFormatMnemonic(MfdFormat format) noexcept;

/**
 * @brief Returns the button that selects one format on the menu page.
 * @param format Format offered by the menu.
 * @return 1-based OSB number.
 */
int MenuOsbForFormat(MfdFormat format) noexcept;

/**
 * @brief Returns the format selected by one button on the menu page.
 * @param osbOneBased Button number.
 * @param format Receives the format when the button is used by the menu.
 * @return `true` when the button selects a format.
 */
bool TryGetMenuFormat(int osbOneBased, MfdFormat& format) noexcept;

/**
 * @brief Returns the slot selected by one format-select button.
 * @param osbOneBased Button number.
 * @param slot Receives the slot index when the button is OSB 14, 13 or 12.
 * @return `true` for a format-select button.
 */
bool TryGetFormatSlot(int osbOneBased, std::size_t& slot) noexcept;

/**
 * @brief Owns the formats of one MFD for every master mode.
 *
 * - pressing a format-select button displays its format;
 * - pressing the button of the displayed format opens the menu, and pressing
 *   it again closes the menu;
 * - choosing a format in the menu assigns it to the displayed slot. A format is
 *   assigned to one slot at most, so its previous slot becomes blank;
 * - each master mode recalls its own formats;
 * - SWAP exchanges the formats with those of the opposite MFD.
 */
class MfdFormatManager
{
public:
    MfdFormatManager() noexcept;

    /** @brief Restores the default formats of both MFDs and selects air-to-air. */
    void Reset() noexcept;

    /**
     * @brief Recalls the formats of one master mode.
     * @param mode Current master mode. An unchanged mode has no effect.
     */
    void SetMasterMode(MasterMode mode) noexcept;

    /**
     * @brief Handles the buttons owned by format selection.
     * @param osbOneBased Pressed button.
     * @return `true` when the press was consumed: OSB 12 to 15 on any page, and
     * every button while the menu is open.
     */
    bool PressOsb(int osbOneBased) noexcept;

    /**
     * @brief Displays a format, assigning it to the displayed slot when needed.
     * @param format Requested format.
     */
    void ShowFormat(MfdFormat format) noexcept;

    /** @brief Exchanges the formats of this MFD with those of the opposite one. */
    void Swap() noexcept;

    /** @brief Returns the formats of this MFD in the current master mode. */
    const MfdFormatSelection& Selection() const noexcept;

private:
    using ModeFormats = std::array<MfdFormatSelection, kMasterModeCount>;

    MfdFormatSelection& Current() noexcept;

    /** @brief Formats of this MFD, indexed by master mode. */
    ModeFormats formats_ {};
    /** @brief Formats of the opposite MFD, indexed by master mode. */
    ModeFormats oppositeFormats_ {};
    /** @brief Master mode whose formats are displayed. */
    MasterMode masterMode_ = MasterMode::AirToAir;
};

/** @} */
} // namespace lhld
