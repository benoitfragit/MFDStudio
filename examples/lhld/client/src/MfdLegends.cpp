/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
/**
 * @file
 * @brief Implementation of MFD legends and formatting.
 */

#include "MfdLegends.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <utility>

#include "MfdAvionicsControls.h"
#include "MfdFormatManager.h"

namespace lhld
{
namespace
{
constexpr int kDeclutterOsb = 11;
constexpr float kMaximumFormattedMagnitude = 999999.0f;

// Fixed demo loadout, indexed by station.
constexpr std::array<const char*, kStationCount> kLoadout = {
    "AIM-9", "AIM-9", "GBU-12", "TGP", "TANK", "GBU-12", "GBU-12", "AIM-9", "AIM-9"};

float Printable(const float value) noexcept
{
    return std::isfinite(value)
        ? std::clamp(value, -kMaximumFormattedMagnitude, kMaximumFormattedMagnitude)
        : 0.0f;
}

bool HasActiveTrackState(const MfdInputSample& input, const RadarTrackState state) noexcept
{
    return std::any_of(
        input.tracks.begin(),
        input.tracks.end(),
        [state](const RadarTrack& track) { return track.active && track.state == state; });
}

const char* AcmMnemonic(const AcmSubmode submode) noexcept
{
    switch (submode)
    {
    case AcmSubmode::Hud:
        return "20";
    case AcmSubmode::Vertical:
        return "60";
    case AcmSubmode::Boresight:
        return "BORE";
    case AcmSubmode::Slewable:
        return "SLEW";
    }
    return "20";
}

const char* PolarityMnemonic(const VideoPolarity polarity) noexcept
{
    return polarity == VideoPolarity::WhiteHot ? "WHOT" : "BHOT";
}

const char* WeaponVideoSubmodeMnemonic(const WeaponVideoSubmode submode) noexcept
{
    switch (submode)
    {
    case WeaponVideoSubmode::Preplanned:
        return "PRE";
    case WeaponVideoSubmode::Visual:
        return "VIS";
    case WeaponVideoSubmode::Boresight:
        return "BORE";
    }
    return "PRE";
}

bool PageHasSelectiveJettison(const MfdPage page) noexcept
{
    return page == MfdPage::Sms || page == MfdPage::Ag;
}

OsbLegendView Legend(std::string text, const bool selected = false)
{
    return OsbLegendView {std::move(text), selected};
}

OsbLegendView RadarLegend(const int osb, const MfdInputSample& input)
{
    switch (osb)
    {
    case 1:
        return Legend(input.avionics.controls.acmSelected ? "ACM" : "CRM");
    case 2:
        return Legend(RadarStatusMnemonic(input));
    case 3:
        return Legend(input.radar.fieldOfView == RadarFieldOfView::Expanded ? "EXP" : "NORM");
    case 4:
        return Legend("OVRD");
    case 5:
        return Legend("CNTL");
    default:
        return {};
    }
}

int CountLoadedAirAirStores(const StoresState& stores) noexcept
{
    int count = 0;
    for (int station = 1; station <= static_cast<int>(kStationCount); ++station)
    {
        if (IsAirAirStoreStation(station) && IsStationLoaded(stores, station))
        {
            ++count;
        }
    }
    return count;
}

// Shows the selected missile station on its own wing, or the first loaded one.
OsbLegendView MissileStationLegend(const StoresState& stores, const int firstStation, const int secondStation)
{
    if (stores.selectedStation == secondStation && IsStationLoaded(stores, secondStation))
    {
        return Legend(FormatMfdInteger(static_cast<float>(secondStation)), true);
    }
    if (IsStationLoaded(stores, firstStation))
    {
        return Legend(FormatMfdInteger(static_cast<float>(firstStation)), stores.selectedStation == firstStation);
    }
    if (IsStationLoaded(stores, secondStation))
    {
        return Legend(FormatMfdInteger(static_cast<float>(secondStation)));
    }
    return {};
}

OsbLegendView MissileLegend(const int osb, const MfdInputSample& input)
{
    switch (osb)
    {
    case 1:
        return Legend(input.masterMode == MasterMode::Dogfight ? "DGFT" : "AAM");
    case 6:
        return Legend(FormatMfdInteger(static_cast<float>(CountLoadedAirAirStores(input.stores))) + " AIM-9");
    case 10:
        return MissileStationLegend(input.stores, 8, 9);
    case 16:
        return MissileStationLegend(input.stores, 1, 2);
    default:
        return {};
    }
}

OsbLegendView StoresLegend(const int osb, const MfdInputSample& input)
{
    const StoresView view = EffectiveStoresView(input.masterMode, input.avionics.controls.storesView);
    if (osb == 4)
    {
        // In NAV the inventory replaces the weapon view, so there is nothing to toggle from it.
        const bool toggles = input.masterMode != MasterMode::Nav || view != StoresView::Inventory;
        return toggles ? Legend("INV", view == StoresView::Inventory) : OsbLegendView {};
    }
    switch (view)
    {
    case StoresView::Weapon:
        return MissileLegend(osb, input);
    case StoresView::Inventory:
        return osb == 1 ? Legend("STBY") : OsbLegendView {};
    case StoresView::SelectiveJettison:
        return osb == 6 ? Legend("STEP") : OsbLegendView {};
    }
    return {};
}

OsbLegendView AirGroundLegend(const int osb, const MfdInputSample& input)
{
    const StoresState& stores = input.stores;
    switch (osb)
    {
    case 1:
        return Legend("A-G");
    case 2:
        return Legend(stores.deliveryMode == AirGroundDeliveryMode::Ccip ? "CCIP" : "CCRP");
    case 4:
        return Legend("INV");
    case 6:
        return Legend(FormatMfdInteger(static_cast<float>(CountReadyAirGroundStores(stores))) + " GBU-12");
    case 7:
        return Legend("PROF " + FormatMfdInteger(static_cast<float>(stores.profile)));
    case 8:
        return Legend(stores.ripplePairs == 2 ? "PAIR" : "SGL");
    case 9:
        return Legend(FormatMfdFixed(stores.releaseIntervalSeconds, 2) + "SEC");
    case 10:
        return Legend("RP " + FormatMfdInteger(static_cast<float>(stores.rippleQuantity)));
    default:
        return {};
    }
}

OsbLegendView HsdLegend(const int osb, const MfdInputSample& input)
{
    switch (osb)
    {
    case 1:
        return Legend(input.nav.centeredDisplay ? "CEN" : "DEP");
    case 5:
        return Legend("CNTL");
    case 7:
        return Legend("STPT");
    case 8:
        return Legend("ADD");
    default:
        return {};
    }
}

OsbLegendView HsdControlLegend(const int osb, const HsdLayers& layers)
{
    switch (osb)
    {
    case 1:
        return Legend("FCR", layers.radarVolume);
    case 2:
        return Legend("PRE", layers.threats);
    case 5:
        return Legend("CNTL", true);
    case 10:
        return Legend("RINGS", layers.rings);
    case 18:
        return Legend("NAV1", layers.route);
    case 20:
        return Legend("ADLNK", layers.datalink);
    default:
        return {};
    }
}

OsbLegendView GroundMapLegend(const int osb, const GroundMapControls& controls)
{
    switch (osb)
    {
    case 1:
        return Legend("GM");
    case 4:
        return Legend("OVRD");
    case 7:
        return Legend("FZ", controls.frozen);
    case 9:
        return Legend("CZ");
    default:
        return {};
    }
}

OsbLegendView TgpLegend(const int osb, const TgpControls& controls)
{
    if (osb == 1)
    {
        return Legend(controls.mode == TgpMode::Standby ? "STBY" : "A-G");
    }
    if (controls.mode == TgpMode::Standby)
    {
        return {};
    }
    switch (osb)
    {
    case 3:
        return Legend(controls.fieldOfView == TgpFieldOfView::Wide ? "WIDE" : "NARO");
    case 6:
        return Legend(PolarityMnemonic(controls.polarity));
    default:
        return {};
    }
}

OsbLegendView WeaponVideoLegend(const int osb, const WeaponVideoControls& controls)
{
    switch (osb)
    {
    case 1:
        return Legend(controls.powered ? "OPER" : "STBY");
    case 2:
        return Legend(WeaponVideoSubmodeMnemonic(controls.submode));
    case 3:
        return Legend("FOV", controls.narrowFieldOfView);
    case 7:
        return Legend(controls.polarity == VideoPolarity::WhiteHot ? "HOC" : "COH");
    default:
        return {};
    }
}

OsbLegendView MenuLegend(const int osb, const MfdInputSample& input)
{
    MfdFormat format = MfdFormat::Blank;
    if (!TryGetMenuFormat(osb, format))
    {
        return {};
    }
    const std::size_t slot = input.formats.activeSlot;
    const bool selected = slot < kFormatSlotCount && input.formats.slots[slot] == format;
    return Legend(format == MfdFormat::Blank ? "BLANK" : MfdFormatMnemonic(format), selected);
}

OsbLegendView TestLegend(const int osb)
{
    switch (osb)
    {
    case 1:
        return Legend("BIT1");
    case 3:
        return Legend("CLR");
    case 6:
        return Legend("MFDS");
    case 7:
        return Legend("RALT");
    case 8:
        return Legend("TGP");
    case 17:
        return Legend("SMS");
    case 18:
        return Legend("FCR");
    case 19:
        return Legend("DTE");
    default:
        return {};
    }
}

OsbLegendView DteLegend(const int osb)
{
    switch (osb)
    {
    case 1:
        return Legend("ON");
    case 3:
        return Legend("LOAD");
    case 6:
        return Legend("MPD");
    case 7:
        return Legend("COMM");
    case 8:
        return Legend("INV");
    case 9:
        return Legend("PROF");
    case 20:
        return Legend("FCR");
    default:
        return {};
    }
}

OsbLegendView DeclutterLegend(const MfdPage page, const MfdInputSample& input)
{
    if (PageHasSelectiveJettison(page))
    {
        return Legend("S-J", input.avionics.controls.storesView == StoresView::SelectiveJettison);
    }
    if (page == MfdPage::Nav)
    {
        return Legend("DCLT", input.nav.declutterActive);
    }
    return {};
}
} // namespace

const char* StationStoreMnemonic(const int station) noexcept
{
    if (station < 1 || station > static_cast<int>(kStationCount))
    {
        return "";
    }
    return kLoadout[static_cast<std::size_t>(station - 1)];
}

const char* RadarStatusMnemonic(const MfdInputSample& input) noexcept
{
    if (HasActiveTrackState(input, RadarTrackState::SingleTargetTrack))
    {
        return "STT";
    }
    if (input.avionics.controls.acmSelected)
    {
        return AcmMnemonic(input.avionics.controls.acmSubmode);
    }
    switch (input.radar.submode)
    {
    case RadarSubmode::Rws:
        return HasActiveTrackState(input, RadarTrackState::SystemTarget) ? "SAM" : "RWS";
    case RadarSubmode::Tws:
        return "TWS";
    case RadarSubmode::Stt:
        return "STT";
    }
    return "RWS";
}

std::string FormatMfdInteger(const float value)
{
    return FormatMfdFixed(std::round(Printable(value)), 0);
}

std::string FormatMfdFixed(const float value, const int decimals)
{
    char buffer[32] {};
    // Adding zero turns a negative zero into a positive one.
    std::snprintf(buffer, sizeof(buffer), "%.*f", std::clamp(decimals, 0, 6), Printable(value) + 0.0f);
    return buffer;
}

std::string FormatMfdHeading(const float degrees)
{
    float wrapped = std::fmod(std::isfinite(degrees) ? degrees : 0.0f, 360.0f);
    if (wrapped < 0.0f)
    {
        wrapped += 360.0f;
    }
    char buffer[8] {};
    std::snprintf(buffer, sizeof(buffer), "%03d", static_cast<int>(std::lround(wrapped)) % 360);
    return buffer;
}

OsbLegendView BuildOsbLegend(const MfdPage page, const int osbOneBased, const MfdInputSample& input)
{
    std::size_t slot = 0U;
    if (TryGetFormatSlot(osbOneBased, slot))
    {
        return Legend(MfdFormatMnemonic(input.formats.slots[slot]), slot == input.formats.activeSlot);
    }
    if (osbOneBased == kSwapOsb)
    {
        return Legend("SWAP");
    }
    if (osbOneBased == kDeclutterOsb)
    {
        return DeclutterLegend(page, input);
    }

    const AvionicsControls& controls = input.avionics.controls;
    switch (page)
    {
    case MfdPage::Radar:
        return RadarLegend(osbOneBased, input);
    case MfdPage::Sms:
        return StoresLegend(osbOneBased, input);
    case MfdPage::Nav:
        return HsdLegend(osbOneBased, input);
    case MfdPage::Ag:
        return AirGroundLegend(osbOneBased, input);
    case MfdPage::Menu:
        return MenuLegend(osbOneBased, input);
    case MfdPage::GroundMap:
        return GroundMapLegend(osbOneBased, controls.groundMap);
    case MfdPage::NavControl:
        return HsdControlLegend(osbOneBased, controls.hsdLayers);
    case MfdPage::Tgp:
        return TgpLegend(osbOneBased, controls.tgp);
    case MfdPage::Wpn:
        return WeaponVideoLegend(osbOneBased, controls.weaponVideo);
    case MfdPage::Test:
        return TestLegend(osbOneBased);
    case MfdPage::Dte:
        return DteLegend(osbOneBased);
    case MfdPage::Blank:
        return {};
    }
    return {};
}
} // namespace lhld
