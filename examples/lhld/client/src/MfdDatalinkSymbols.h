/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
#pragma once

/**
 * @file
 * @brief Dynamic datalink symbols of one generated page.
 */

#include <array>

#include "LhldUi.h"
#include "MfdAvionicsProjection.h"
#include "MfdLegends.h"
#include "MfdTypes.h"

namespace lhld
{
/** @brief Projected view of every datalink track on one page. */
using DatalinkViews = std::array<DatalinkTrackView, kMaxDatalinkTracks>;

/**
 * @brief Owns the datalink reticle handles of one generated page.
 *
 * One handle per identity is created the first time a track slot needs it and
 * is hidden afterwards when the slot shows another identity.
 */
class MfdDatalinkSymbols
{
public:
    /** @brief Forgets every handle after the generated UI was initialized again. */
    void Reset() noexcept;

    /**
     * @brief Writes every datalink symbol.
     * @param page Generated page binding the four datalink templates.
     * @param tracks Published tracks.
     * @param views Projection of @p tracks on this page.
     */
    template <typename Page>
    void Populate(Page& page,
                  const std::array<DatalinkTrack, kMaxDatalinkTracks>& tracks,
                  const DatalinkViews& views)
    {
        for (std::size_t index = 0; index < kMaxDatalinkTracks; ++index)
        {
            const DatalinkTrack& track = tracks[index];
            const DatalinkTrackView& view = views[index];
            ApplySymbol(page.DynamicDatalinkFriendly(), friendly_[index], track, view, DatalinkIdentity::Friendly);
            ApplySymbol(page.DynamicDatalinkUnknown(), unknown_[index], track, view, DatalinkIdentity::Unknown);
            ApplySymbol(page.DynamicDatalinkHostile(), hostile_[index], track, view, DatalinkIdentity::Hostile);
            ApplySymbol(page.DynamicDatalinkWingman(), wingman_[index], track, view, DatalinkIdentity::Wingman);
            if (wingman_[index] != nullptr)
            {
                wingman_[index]->FlightNumber().SetText(FormatMfdInteger(static_cast<float>(track.flightNumber)));
            }
        }
    }

private:
    static mfd::ColorRgba SymbolColor(DatalinkIdentity identity) noexcept;

    /**
     * @brief Writes the symbol of one identity for one track slot.
     *
     * The four generated reticle classes have the same members but no common
     * base; ReticleSet and Reticle are always one matching generated pair.
     */
    template <typename ReticleSet, typename Reticle>
    static void ApplySymbol(ReticleSet& set,
                            Reticle*& reticle,
                            const DatalinkTrack& track,
                            const DatalinkTrackView& view,
                            const DatalinkIdentity identity)
    {
        const bool visible = view.visible && track.identity == identity;
        if (visible && reticle == nullptr)
        {
            reticle = &set.Create();
        }
        if (reticle == nullptr)
        {
            return;
        }
        reticle->SetVisible(visible);
        if (!visible)
        {
            return;
        }
        const mfd::ColorRgba color = SymbolColor(identity);
        reticle->SetPosition(mfd::Vec2 {view.position.x, view.position.y});
        reticle->HeadingVector().SetRotationDegrees(view.headingRotationDegrees);
        reticle->SetColor(color);
        reticle->Symbol().SetFillColor(track.radarCorrelated ? color : mfd::ColorRgba {0, 0, 0, 0});
        reticle->Altitude().SetText(FormatMfdInteger(track.altitudeFt / 1000.0f));
    }

    std::array<lhld_ui::DatalinkFriendlyDynamicReticle*, kMaxDatalinkTracks> friendly_ {};
    std::array<lhld_ui::DatalinkWingmanDynamicReticle*, kMaxDatalinkTracks> wingman_ {};
    std::array<lhld_ui::DatalinkUnknownDynamicReticle*, kMaxDatalinkTracks> unknown_ {};
    std::array<lhld_ui::DatalinkHostileDynamicReticle*, kMaxDatalinkTracks> hostile_ {};
};
} // namespace lhld
