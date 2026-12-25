/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
/**
 * @file
 * @brief Implementation of the overlay and added-page button actions.
 */

#include "MfdAvionicsControls.h"

#include <algorithm>

#include "MfdRadarControls.h"

namespace lhld
{
namespace
{
AcmSubmode NextAcmSubmode(const AcmSubmode current) noexcept
{
    switch (current)
    {
    case AcmSubmode::Hud:
        return AcmSubmode::Vertical;
    case AcmSubmode::Vertical:
        return AcmSubmode::Boresight;
    case AcmSubmode::Boresight:
        return AcmSubmode::Slewable;
    case AcmSubmode::Slewable:
        return AcmSubmode::Hud;
    }
    return AcmSubmode::Hud;
}

WeaponVideoSubmode NextWeaponVideoSubmode(const WeaponVideoSubmode current) noexcept
{
    switch (current)
    {
    case WeaponVideoSubmode::Preplanned:
        return WeaponVideoSubmode::Visual;
    case WeaponVideoSubmode::Visual:
        return WeaponVideoSubmode::Boresight;
    case WeaponVideoSubmode::Boresight:
        return WeaponVideoSubmode::Preplanned;
    }
    return WeaponVideoSubmode::Preplanned;
}

VideoPolarity OppositePolarity(const VideoPolarity current) noexcept
{
    return current == VideoPolarity::WhiteHot ? VideoPolarity::BlackHot : VideoPolarity::WhiteHot;
}

bool CarriesWeaponFor(const MasterMode masterMode, const int station) noexcept
{
    switch (masterMode)
    {
    case MasterMode::AirToAir:
    case MasterMode::Dogfight:
        return IsAirAirStoreStation(station);
    case MasterMode::AirToGround:
        return IsAirGroundStoreStation(station);
    case MasterMode::Nav:
        return false;
    }
    return false;
}

StoresView ToggleStoresView(const StoresView current, const StoresView requested) noexcept
{
    return current == requested ? StoresView::Weapon : requested;
}

bool ApplyRadarOsb(AvionicsControls& controls, const int osb) noexcept
{
    if (osb == 1)
    {
        controls.acmSelected = !controls.acmSelected;
        return true;
    }
    if (osb == 2 && controls.acmSelected)
    {
        controls.acmSubmode = NextAcmSubmode(controls.acmSubmode);
        return true;
    }
    return false;
}

bool ApplyStoresOsb(AvionicsControls& controls, const int osb) noexcept
{
    switch (osb)
    {
    case 4:
        controls.storesView = ToggleStoresView(controls.storesView, StoresView::Inventory);
        return true;
    case 11:
        controls.storesView = ToggleStoresView(controls.storesView, StoresView::SelectiveJettison);
        return true;
    default:
        return false;
    }
}

bool ApplyHsdControlOsb(AvionicsControls& controls, const int osb) noexcept
{
    HsdLayers& layers = controls.hsdLayers;
    switch (osb)
    {
    case 1:
        layers.radarVolume = !layers.radarVolume;
        return true;
    case 2:
        layers.threats = !layers.threats;
        return true;
    case 5:
        controls.hsdControlOpen = false;
        return true;
    case 10:
        layers.rings = !layers.rings;
        return true;
    case 18:
        layers.route = !layers.route;
        return true;
    case 20:
        layers.datalink = !layers.datalink;
        return true;
    default:
        return false;
    }
}

bool ApplyGroundMapOsb(GroundMapControls& controls, const int osb) noexcept
{
    switch (osb)
    {
    case 7:
        controls.frozen = !controls.frozen;
        return true;
    case 9:
        controls.cursorPosition = MfdVec2 {};
        return true;
    case 19:
        controls.rangeScaleNm = StepRadarRangeScale(controls.rangeScaleNm, RadarRangeStep::Decrease);
        return true;
    case 20:
        controls.rangeScaleNm = StepRadarRangeScale(controls.rangeScaleNm, RadarRangeStep::Increase);
        return true;
    default:
        return false;
    }
}

bool ApplyTgpOsb(TgpControls& controls, const int osb) noexcept
{
    if (controls.mode == TgpMode::Standby && osb != 1)
    {
        return false;
    }
    switch (osb)
    {
    case 1:
        controls.mode = controls.mode == TgpMode::Standby ? TgpMode::AirToGround : TgpMode::Standby;
        controls.laserArmed = controls.laserArmed && controls.mode != TgpMode::Standby;
        return true;
    case 3:
        controls.fieldOfView =
            controls.fieldOfView == TgpFieldOfView::Wide ? TgpFieldOfView::Narrow : TgpFieldOfView::Wide;
        return true;
    case 6:
        controls.polarity = OppositePolarity(controls.polarity);
        return true;
    default:
        return false;
    }
}

bool ApplyWeaponVideoOsb(WeaponVideoControls& controls, const int osb) noexcept
{
    switch (osb)
    {
    case 1:
        controls.powered = !controls.powered;
        return true;
    case 2:
        controls.submode = NextWeaponVideoSubmode(controls.submode);
        return true;
    case 3:
        controls.narrowFieldOfView = !controls.narrowFieldOfView;
        return true;
    case 7:
        controls.polarity = OppositePolarity(controls.polarity);
        return true;
    default:
        return false;
    }
}
} // namespace

bool ApplyAvionicsOsb(AvionicsControls& controls, const MfdPage page, const int osbOneBased) noexcept
{
    switch (page)
    {
    case MfdPage::Radar:
        return ApplyRadarOsb(controls, osbOneBased);
    case MfdPage::Sms:
    case MfdPage::Ag:
        return ApplyStoresOsb(controls, osbOneBased);
    case MfdPage::Nav:
        if (osbOneBased == 5)
        {
            controls.hsdControlOpen = true;
            return true;
        }
        return false;
    case MfdPage::NavControl:
        return ApplyHsdControlOsb(controls, osbOneBased);
    case MfdPage::GroundMap:
        return ApplyGroundMapOsb(controls.groundMap, osbOneBased);
    case MfdPage::Tgp:
        return ApplyTgpOsb(controls.tgp, osbOneBased);
    case MfdPage::Wpn:
        return ApplyWeaponVideoOsb(controls.weaponVideo, osbOneBased);
    case MfdPage::Menu:
    case MfdPage::Test:
    case MfdPage::Dte:
    case MfdPage::Blank:
        return false;
    }
    return false;
}

StoresView EffectiveStoresView(const MasterMode masterMode, const StoresView requested) noexcept
{
    return masterMode == MasterMode::Nav && requested == StoresView::Weapon ? StoresView::Inventory : requested;
}

void ResetSecondaryViews(AvionicsControls& controls) noexcept
{
    controls.storesView = StoresView::Weapon;
    controls.hsdControlOpen = false;
}

int NextWeaponStation(const StoresState& stores, const MasterMode masterMode) noexcept
{
    const int count = static_cast<int>(kStationCount);
    const int current = std::clamp(stores.selectedStation, 0, count);
    for (int offset = 1; offset <= count; ++offset)
    {
        const int station = (current + offset - 1) % count + 1;
        if (CarriesWeaponFor(masterMode, station) && IsStationLoaded(stores, station))
        {
            return station;
        }
    }
    return 0;
}

void SelectWeaponForMasterMode(StoresState& stores, const MasterMode masterMode) noexcept
{
    const bool suitable =
        CarriesWeaponFor(masterMode, stores.selectedStation) && IsStationLoaded(stores, stores.selectedStation);
    if (masterMode != MasterMode::Nav && !suitable)
    {
        stores.selectedStation = NextWeaponStation(stores, masterMode);
    }
}
} // namespace lhld
