/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
#pragma once

/**
 * @file
 * @brief Overlay added to the generated FCR page.
 */

#include "MfdDatalinkSymbols.h"
#include "MfdTypes.h"

namespace lhld
{
/**
 * @brief Writes datalink, IFF, launch-zone, SOI and format data on the FCR page.
 *
 * The overlay only touches reticles added for it. The search picture, tracks,
 * cursor and target data stay owned by @ref MfdController.
 */
class MfdFcrOverlay
{
public:
    /** @brief Forgets every dynamic handle after the generated UI was initialized again. */
    void Reset() noexcept;

    /**
     * @brief Writes the overlay for one frame.
     * @param radar Generated FCR page.
     * @param input Complete semantic sample.
     * @param frame Projected FCR geometry of the same sample.
     */
    void Populate(lhld_ui::RadarMockupPage& radar, const MfdInputSample& input, const RadarFrame& frame);

private:
    void PopulateIffReply(lhld_ui::RadarMockupPage& radar, const MfdInputSample& input, const RadarFrame& frame);

    MfdDatalinkSymbols datalink_ {};
    lhld_ui::RadarIffReplyDynamicReticle* iffReply_ = nullptr;
};
} // namespace lhld
