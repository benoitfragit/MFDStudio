/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
#pragma once

/**
 * @file
 * @brief Adapter for the HSD tactical layers, ground map, pod, weapon and utility pages.
 */

#include <array>

#include "MfdDatalinkSymbols.h"
#include "MfdTypes.h"

namespace lhld
{
/**
 * @brief Writes the pages and layers added beside the FCR.
 *
 * Holds only generated dynamic-reticle handles; every value comes from the
 * semantic sample.
 */
class MfdSensorPages
{
public:
    /** @brief Forgets every dynamic handle after the generated UI was initialized again. */
    void Reset() noexcept;

    /**
     * @brief Writes the added pages and HSD layers for one frame.
     * @param ui Generated UI.
     * @param input Complete semantic sample.
     */
    void Populate(lhld_ui::LhldUi& ui, const MfdInputSample& input);

private:
    void PopulateHsdLayers(lhld_ui::NavMockupPage& nav, const MfdInputSample& input);
    void PopulateGroundMap(lhld_ui::GroundMapMockupPage& page, const MfdInputSample& input);

    MfdDatalinkSymbols hsdDatalink_ {};
    std::array<lhld_ui::NavThreatRingDynamicReticle*, kMaxThreatRings> threats_ {};
    std::array<lhld_ui::GmReturnDynamicReticle*, kMaxGroundReturns> groundReturns_ {};
    lhld_ui::GmSteerpointDynamicReticle* groundSteerpoint_ = nullptr;
};
} // namespace lhld
