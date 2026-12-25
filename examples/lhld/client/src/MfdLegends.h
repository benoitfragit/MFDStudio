/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
#pragma once

/**
 * @file
 * @brief Text of the option-select-button legends and shared MFD formatting.
 */

#include <string>

#include "MfdTypes.h"

namespace lhld
{
/**
 * @addtogroup lhld_integration
 * @{
 */

/** @brief Legend drawn next to one option-select button. */
struct OsbLegendView
{
    /** @brief Legend text; a line feed separates two lines. Empty when unused. */
    std::string text {};
    /** @brief True when the option is active and its legend is boxed. */
    bool selected = false;
};

/**
 * @brief Builds the legend of one button.
 * @param page Displayed page.
 * @param osbOneBased Button number in [1, kOsbCount].
 * @param input Sample supplying the data-driven legends.
 * @return Legend text and selection state.
 */
OsbLegendView BuildOsbLegend(MfdPage page, int osbOneBased, const MfdInputSample& input);

/**
 * @brief Returns the mnemonic of the store carried by one station.
 * @param station 1-based station number.
 * @return Mnemonic with static storage duration, or an empty string for an
 * invalid station.
 */
const char* StationStoreMnemonic(int station) noexcept;

/**
 * @brief Returns the search, track or air-combat mnemonic of the FCR.
 * @param input Sample to inspect.
 */
const char* RadarStatusMnemonic(const MfdInputSample& input) noexcept;

/**
 * @brief Formats a value rounded to the nearest integer.
 * @param value Value to format; a non-finite value is formatted as zero.
 */
std::string FormatMfdInteger(float value);

/**
 * @brief Formats a value with a fixed number of decimals.
 * @param value Value to format; a non-finite value is formatted as zero.
 * @param decimals Number of decimals.
 */
std::string FormatMfdFixed(float value, int decimals);

/**
 * @brief Formats a direction as three digits in [000, 359].
 * @param degrees Direction in degrees; a non-finite value is formatted as zero.
 */
std::string FormatMfdHeading(float degrees);

/** @} */
} // namespace lhld
