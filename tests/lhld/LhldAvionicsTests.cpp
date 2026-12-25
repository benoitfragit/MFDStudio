/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
/**
 * @file
 * @brief Regression tests for format selection, legends, overlay projections and demo data.
 */

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <set>

#include <gtest/gtest.h>

#include "MfdAvionicsControls.h"
#include "MfdAvionicsProjection.h"
#include "MfdFormatManager.h"
#include "MfdLegends.h"
#include "MfdProjection.h"
#include "MfdRadarControls.h"
#include "MfdRadarSimulation.h"

namespace
{
constexpr float kNan = std::numeric_limits<float>::quiet_NaN();
constexpr float kInfinity = std::numeric_limits<float>::infinity();
constexpr float kTolerance = 1.0e-4f;
constexpr int kMenuHsdOsb = 7;

constexpr std::array<lhld::MfdPage, 12> kPages {{
    lhld::MfdPage::Radar,
    lhld::MfdPage::Sms,
    lhld::MfdPage::Nav,
    lhld::MfdPage::Ag,
    lhld::MfdPage::Menu,
    lhld::MfdPage::GroundMap,
    lhld::MfdPage::NavControl,
    lhld::MfdPage::Tgp,
    lhld::MfdPage::Wpn,
    lhld::MfdPage::Test,
    lhld::MfdPage::Dte,
    lhld::MfdPage::Blank}};

int CountFormat(const lhld::MfdFormatSelection& selection, const lhld::MfdFormat format)
{
    int count = 0;
    for (const lhld::MfdFormat assigned : selection.slots)
    {
        count += assigned == format ? 1 : 0;
    }
    return count;
}

lhld::DatalinkTrack MakeDatalinkTrack(const float bearingDeg, const float rangeNm)
{
    lhld::DatalinkTrack track;
    track.active = true;
    track.bearingDeg = bearingDeg;
    track.rangeNm = rangeNm;
    return track;
}

bool IsFinite(const lhld::MfdVec2 value)
{
    return std::isfinite(value.x) && std::isfinite(value.y);
}

class SearchOnlySource final : public lhld::MfdInputSource
{
public:
    void Reset() noexcept override {}
    void ApplyRadarControls(const lhld::RadarSettings& controls) noexcept override { sample_.radar = controls; }
    void BugTrack(const int trackIndex) noexcept override { requestedTrack_ = trackIndex; }
    void UnbugTrack() noexcept override { requestedTrack_ = -1; }
    void SetMasterMode(const lhld::MasterMode mode) noexcept override { sample_.masterMode = mode; }
    void SetStores(const lhld::StoresState& stores) noexcept override { sample_.stores = stores; }
    void SetNavState(const lhld::NavState& nav) noexcept override { sample_.nav = nav; }
    void Step(const float deltaSeconds) noexcept override { elapsedSeconds_ += deltaSeconds; }
    const lhld::MfdInputSample& Inputs() const noexcept override { return sample_; }

private:
    lhld::MfdInputSample sample_ {};
    int requestedTrack_ = -1;
    float elapsedSeconds_ = 0.0f;
};
} // namespace

TEST(LhldFormatManager, FormatButtonsShowTheirSlot)
{
    lhld::MfdFormatManager manager;
    EXPECT_TRUE(manager.PressOsb(13));
    EXPECT_EQ(manager.Selection().activeSlot, 1U);
    EXPECT_TRUE(manager.PressOsb(12));
    EXPECT_EQ(manager.Selection().activeSlot, 2U);
    EXPECT_FALSE(manager.Selection().menuOpen);
}

TEST(LhldFormatManager, DisplayedFormatButtonTogglesTheMenu)
{
    lhld::MfdFormatManager manager;
    EXPECT_TRUE(manager.PressOsb(14));
    EXPECT_TRUE(manager.Selection().menuOpen);
    EXPECT_TRUE(manager.PressOsb(14));
    EXPECT_FALSE(manager.Selection().menuOpen);
}

TEST(LhldFormatManager, MenuAssignsAFormatToOneSlotOnly)
{
    lhld::MfdFormatManager manager;
    manager.PressOsb(14);
    ASSERT_TRUE(manager.PressOsb(kMenuHsdOsb));

    const lhld::MfdFormatSelection& selection = manager.Selection();
    EXPECT_FALSE(selection.menuOpen);
    EXPECT_EQ(selection.slots[0], lhld::MfdFormat::Hsd);
    EXPECT_EQ(selection.slots[2], lhld::MfdFormat::Blank);
    EXPECT_EQ(CountFormat(selection, lhld::MfdFormat::Hsd), 1);
}

TEST(LhldFormatManager, MenuConsumesUnusedButtonsWithoutClosing)
{
    lhld::MfdFormatManager manager;
    manager.PressOsb(14);
    EXPECT_TRUE(manager.PressOsb(3));
    EXPECT_TRUE(manager.Selection().menuOpen);
    EXPECT_EQ(manager.Selection().slots[0], lhld::MfdFormat::Fcr);
}

TEST(LhldFormatManager, PageButtonsAreNotConsumedOutsideTheMenu)
{
    lhld::MfdFormatManager manager;
    for (const int osb : {-1, 0, 1, 11, 16, 20, 21})
    {
        EXPECT_FALSE(manager.PressOsb(osb)) << osb;
    }
}

TEST(LhldFormatManager, MasterModesRememberTheirFormats)
{
    lhld::MfdFormatManager manager;
    manager.ShowFormat(lhld::MfdFormat::Tgp);
    manager.SetMasterMode(lhld::MasterMode::AirToGround);
    EXPECT_EQ(CountFormat(manager.Selection(), lhld::MfdFormat::Tgp), 0);
    manager.SetMasterMode(lhld::MasterMode::AirToAir);
    EXPECT_EQ(manager.Selection().slots[0], lhld::MfdFormat::Tgp);
}

TEST(LhldFormatManager, LeavingAMasterModeClosesItsMenu)
{
    lhld::MfdFormatManager manager;
    manager.PressOsb(14);
    manager.SetMasterMode(lhld::MasterMode::Nav);
    manager.SetMasterMode(lhld::MasterMode::AirToAir);
    EXPECT_FALSE(manager.Selection().menuOpen);
}

TEST(LhldFormatManager, SwapTwiceRestoresTheFormats)
{
    lhld::MfdFormatManager manager;
    const lhld::MfdFormatSelection before = manager.Selection();
    manager.PressOsb(15);
    EXPECT_NE(manager.Selection().slots, before.slots);
    manager.PressOsb(15);
    EXPECT_EQ(manager.Selection().slots, before.slots);
}

TEST(LhldFormatManager, PageFollowsMasterModeAndPageControls)
{
    lhld::MfdFormatSelection selection;
    lhld::AvionicsControls controls;
    using lhld::MasterMode;
    using lhld::MfdPage;

    EXPECT_EQ(lhld::ResolveMfdPage(selection, MasterMode::AirToAir, controls), MfdPage::Radar);
    EXPECT_EQ(lhld::ResolveMfdPage(selection, MasterMode::AirToGround, controls), MfdPage::GroundMap);
    selection.activeSlot = 1U;
    EXPECT_EQ(lhld::ResolveMfdPage(selection, MasterMode::AirToAir, controls), MfdPage::Sms);
    EXPECT_EQ(lhld::ResolveMfdPage(selection, MasterMode::AirToGround, controls), MfdPage::Ag);
    controls.storesView = lhld::StoresView::Inventory;
    EXPECT_EQ(lhld::ResolveMfdPage(selection, MasterMode::AirToGround, controls), MfdPage::Sms);
    selection.activeSlot = 2U;
    controls.hsdControlOpen = true;
    EXPECT_EQ(lhld::ResolveMfdPage(selection, MasterMode::Nav, controls), MfdPage::NavControl);
    selection.menuOpen = true;
    EXPECT_EQ(lhld::ResolveMfdPage(selection, MasterMode::Nav, controls), MfdPage::Menu);
    selection.menuOpen = false;
    selection.activeSlot = lhld::kFormatSlotCount;
    EXPECT_EQ(lhld::ResolveMfdPage(selection, MasterMode::Nav, controls), MfdPage::Blank);
}

TEST(LhldLegends, FormatRowIsIdenticalOnEveryPage)
{
    const lhld::MfdInputSample input;
    for (const lhld::MfdPage page : kPages)
    {
        EXPECT_EQ(lhld::BuildOsbLegend(page, 15, input).text, "SWAP");
        EXPECT_EQ(lhld::BuildOsbLegend(page, 14, input).text, "FCR");
        EXPECT_TRUE(lhld::BuildOsbLegend(page, 14, input).selected);
        EXPECT_FALSE(lhld::BuildOsbLegend(page, 13, input).selected);
    }
}

TEST(LhldLegends, OutOfRangeButtonsHaveNoLegend)
{
    const lhld::MfdInputSample input;
    for (const lhld::MfdPage page : kPages)
    {
        EXPECT_TRUE(lhld::BuildOsbLegend(page, 0, input).text.empty());
        EXPECT_TRUE(lhld::BuildOsbLegend(page, 21, input).text.empty());
    }
}

TEST(LhldLegends, FormattingAcceptsNonFiniteAndHugeValues)
{
    EXPECT_EQ(lhld::FormatMfdInteger(kNan), "0");
    EXPECT_EQ(lhld::FormatMfdInteger(-0.2f), "0");
    EXPECT_EQ(lhld::FormatMfdInteger(1.0e30f), "999999");
    EXPECT_EQ(lhld::FormatMfdFixed(-kInfinity, 1), "0.0");
    EXPECT_EQ(lhld::FormatMfdHeading(-1.0f), "359");
    EXPECT_EQ(lhld::FormatMfdHeading(359.7f), "000");
    EXPECT_EQ(lhld::FormatMfdHeading(kInfinity), "000");
}

TEST(LhldLegends, DefaultSampleKeepsTheSearchPresentation)
{
    const lhld::MfdInputSample input;
    EXPECT_EQ(lhld::BuildOsbLegend(lhld::MfdPage::Radar, 1, input).text, "CRM");
    EXPECT_STREQ(lhld::RadarStatusMnemonic(input), "RWS");
    EXPECT_EQ(input.avionics.controls.sensorOfInterest, lhld::SensorOfInterest::NotPublished);
}

TEST(LhldAvionicsControls, UnownedButtonLeavesControlsUnchanged)
{
    lhld::AvionicsControls controls;
    EXPECT_FALSE(lhld::ApplyAvionicsOsb(controls, lhld::MfdPage::Radar, 2));
    EXPECT_FALSE(lhld::ApplyAvionicsOsb(controls, lhld::MfdPage::Blank, 1));
    EXPECT_EQ(controls.acmSubmode, lhld::AcmSubmode::Hud);
}

TEST(LhldAvionicsControls, StoresViewsToggleBackToTheWeapon)
{
    lhld::AvionicsControls controls;
    EXPECT_TRUE(lhld::ApplyAvionicsOsb(controls, lhld::MfdPage::Ag, 4));
    EXPECT_EQ(controls.storesView, lhld::StoresView::Inventory);
    EXPECT_TRUE(lhld::ApplyAvionicsOsb(controls, lhld::MfdPage::Sms, 11));
    EXPECT_EQ(controls.storesView, lhld::StoresView::SelectiveJettison);
    EXPECT_TRUE(lhld::ApplyAvionicsOsb(controls, lhld::MfdPage::Sms, 11));
    EXPECT_EQ(controls.storesView, lhld::StoresView::Weapon);
}

TEST(LhldAvionicsControls, PodStandbyDisarmsTheLaser)
{
    lhld::AvionicsControls controls;
    controls.tgp.mode = lhld::TgpMode::AirToGround;
    controls.tgp.laserArmed = true;
    EXPECT_TRUE(lhld::ApplyAvionicsOsb(controls, lhld::MfdPage::Tgp, 1));
    EXPECT_FALSE(controls.tgp.laserArmed);
}

TEST(LhldAvionicsControls, WeaponStationSkipsEmptyAndUnsuitableStations)
{
    lhld::StoresState stores;
    stores.selectedStation = 3;
    stores.stationLoaded[7] = false;
    EXPECT_EQ(lhld::NextWeaponStation(stores, lhld::MasterMode::AirToAir), 9);
    lhld::SelectWeaponForMasterMode(stores, lhld::MasterMode::AirToGround);
    EXPECT_EQ(stores.selectedStation, 3);
    stores.stationLoaded.fill(false);
    lhld::SelectWeaponForMasterMode(stores, lhld::MasterMode::AirToAir);
    EXPECT_EQ(stores.selectedStation, 0);
}

TEST(LhldAvionicsProjection, DatalinkFollowsOwnshipHeadingOnBothPages)
{
    lhld::OwnshipState ownship;
    ownship.headingDeg = 90.0f;
    lhld::RadarSettings radar;
    lhld::NavState nav;
    nav.rangeScaleNm = 40.0f;
    lhld::DatalinkTrack track = MakeDatalinkTrack(90.0f, 20.0f);
    track.headingDeg = 180.0f;

    const lhld::DatalinkTrackView onRadar = lhld::ProjectDatalinkOnRadar(track, radar, ownship);
    const lhld::DatalinkTrackView onHsd = lhld::ProjectDatalinkOnHsd(track, nav, ownship);
    ASSERT_TRUE(onRadar.visible);
    ASSERT_TRUE(onHsd.visible);
    EXPECT_NEAR(onRadar.position.x, 0.0f, kTolerance);
    EXPECT_NEAR(onHsd.position.x, 0.0f, kTolerance);
    EXPECT_GT(onHsd.position.y, 0.0f);
    // The target flies to the right, a clockwise and therefore negative rotation.
    EXPECT_NEAR(onHsd.headingRotationDegrees, -90.0f, kTolerance);
}

TEST(LhldAvionicsProjection, DatalinkOutsideTheFcrVideoIsHidden)
{
    lhld::OwnshipState ownship;
    ownship.headingDeg = 0.0f;
    const lhld::RadarSettings radar;
    EXPECT_FALSE(lhld::ProjectDatalinkOnRadar(MakeDatalinkTrack(61.0f, 20.0f), radar, ownship).visible);
    EXPECT_FALSE(lhld::ProjectDatalinkOnRadar(MakeDatalinkTrack(0.0f, 41.0f), radar, ownship).visible);
    EXPECT_FALSE(lhld::ProjectDatalinkOnRadar(lhld::DatalinkTrack {}, radar, ownship).visible);
}

TEST(LhldAvionicsProjection, HsdCompassTurnsWithTheSteerpoints)
{
    // North must lie on the bearing 000 symbol, whatever the ownship heading.
    for (const float heading : {0.0f, 15.0f, 90.0f, 200.0f, 270.0f})
    {
        lhld::MfdInputSample input;
        input.ownship.headingDeg = heading;
        input.nav.rangeScaleNm = 80.0f;
        input.nav.steerpoints[0].bearingDeg = 0.0f;
        input.nav.steerpoints[0].rangeNm = 80.0f;
        const lhld::MfdFrame frame = lhld::BuildMfdFrame(input);
        const float rotation = frame.nav.compassRotationDegrees * 0.01745329252f;
        const float radius = lhld::HsdOuterRingRadius(input.nav);
        EXPECT_NEAR(frame.nav.steerpoints[0].position.x, -radius * std::sin(rotation), 1.0e-3f) << heading;
        EXPECT_NEAR(frame.nav.steerpoints[0].position.y, radius * std::cos(rotation), 1.0e-3f) << heading;
    }
}

TEST(LhldAvionicsProjection, DepressedHsdKeepsSymbolsOnItsRings)
{
    lhld::NavState nav;
    nav.centeredDisplay = false;
    nav.rangeScaleNm = 80.0f;
    lhld::OwnshipState ownship;
    ownship.headingDeg = 0.0f;
    const lhld::NavSymbolView symbol = lhld::ProjectHsdSymbol(0.0f, 80.0f, nav, ownship);
    EXPECT_NEAR(symbol.position.y, lhld::HsdOwnshipPosition(nav).y + lhld::HsdOuterRingRadius(nav), kTolerance);
}

TEST(LhldAvionicsProjection, LaunchZoneStaysOrderedForUnorderedInput)
{
    lhld::MfdInputSample input;
    input.avionics.launchZone = lhld::LaunchZone {true, 30.0f, 25.0f, 5.0f, 10.0f};
    const lhld::LaunchZoneView view = lhld::ProjectLaunchZone(input, 0);
    ASSERT_TRUE(view.visible);
    EXPECT_LE(view.minimumY, view.maneuverMinimumY);
    EXPECT_LE(view.maneuverMinimumY, view.maneuverMaximumY);
    EXPECT_LE(view.maneuverMaximumY, view.maximumY);
    EXPECT_FALSE(lhld::ProjectLaunchZone(input, -1).visible);
    EXPECT_FALSE(lhld::ProjectLaunchZone(input, static_cast<int>(lhld::kMaxRadarTracks)).visible);
}

TEST(LhldAvionicsProjection, NonFiniteInputsNeverReachThePage)
{
    for (const float bad : {kNan, kInfinity, -kInfinity})
    {
        lhld::OwnshipState ownship;
        ownship.headingDeg = bad;
        lhld::NavState nav;
        nav.rangeScaleNm = bad;
        lhld::RadarSettings radar;
        radar.rangeScaleNm = bad;
        lhld::DatalinkTrack track = MakeDatalinkTrack(bad, bad);
        track.headingDeg = bad;
        const lhld::DatalinkTrackView onHsd = lhld::ProjectDatalinkOnHsd(track, nav, ownship);
        const lhld::DatalinkTrackView onRadar = lhld::ProjectDatalinkOnRadar(track, radar, ownship);
        EXPECT_TRUE(IsFinite(onHsd.position));
        EXPECT_TRUE(std::isfinite(onHsd.headingRotationDegrees));
        EXPECT_TRUE(IsFinite(onRadar.position));
        EXPECT_TRUE(IsFinite(lhld::ProjectThreatRing(lhld::ThreatRing {true, bad, bad, bad, 2}, nav, ownship).position));
        EXPECT_FALSE(lhld::ProjectGroundMapPoint(bad, 0.0f, 40.0f).visible);
        EXPECT_FALSE(lhld::ProjectGroundMapPoint(10.0f, bad, 40.0f).visible);
        EXPECT_TRUE(IsFinite(lhld::ProjectGroundMapPoint(10.0f, 0.0f, bad).position));
        EXPECT_TRUE(IsFinite(lhld::ProjectSeekerAngle(lhld::MfdVec2 {bad, bad})));
        lhld::GroundMapControls groundMap;
        groundMap.cursorPosition = lhld::MfdVec2 {bad, bad};
        EXPECT_TRUE(IsFinite(lhld::GroundMapCursorPosition(groundMap)));
        lhld::TgpTelemetry telemetry;
        telemetry.azimuthDeg = bad;
        telemetry.depressionDeg = bad;
        EXPECT_TRUE(IsFinite(lhld::ProjectTgpLineOfSight(telemetry)));
    }
}

TEST(LhldAvionicsSimulation, AirCombatAcquiresOneTrackWithoutSearchReturns)
{
    lhld::MfdRadarSimulation simulation;
    lhld::AvionicsControls controls;
    controls.acmSelected = true;
    simulation.ApplyAvionicsControls(controls);
    simulation.Step(0.02f);

    int active = 0;
    for (const lhld::RadarTrack& track : simulation.Inputs().tracks)
    {
        active += track.active ? 1 : 0;
    }
    EXPECT_EQ(active, 1);
    EXPECT_GE(lhld::FindDesignatedTrack(simulation.Inputs().tracks), 0);
    EXPECT_TRUE(simulation.Inputs().avionics.launchZone.valid);
}

TEST(LhldAvionicsSimulation, WeaponTimesOutOnlyWhilePowered)
{
    lhld::MfdRadarSimulation simulation;
    lhld::AvionicsControls controls;
    controls.weaponVideo.powered = true;
    simulation.ApplyAvionicsControls(controls);
    simulation.Step(0.1f);
    EXPECT_FALSE(simulation.Inputs().avionics.weaponVideo.timedOut);
    for (int step = 0; step < 60; ++step)
    {
        simulation.Step(0.1f);
    }
    EXPECT_TRUE(simulation.Inputs().avionics.weaponVideo.timedOut);
    controls.weaponVideo.powered = false;
    simulation.ApplyAvionicsControls(controls);
    EXPECT_FALSE(simulation.Inputs().avionics.weaponVideo.timedOut);
}

TEST(LhldAvionicsSimulation, SilentRadarPublishesNoGroundReturns)
{
    lhld::MfdRadarSimulation simulation;
    lhld::RadarSettings radar = simulation.Inputs().radar;
    radar.operatingState = lhld::RadarOperatingState::Silent;
    simulation.ApplyRadarControls(radar);
    for (const lhld::GroundReturn& groundReturn : simulation.Inputs().avionics.groundReturns)
    {
        EXPECT_FALSE(groundReturn.active);
    }
}

TEST(LhldAvionicsControls, SecondaryViewsDoNotSurviveAnotherFormat)
{
    lhld::AvionicsControls controls;
    controls.storesView = lhld::StoresView::SelectiveJettison;
    controls.hsdControlOpen = true;
    lhld::ResetSecondaryViews(controls);
    EXPECT_EQ(controls.storesView, lhld::StoresView::Weapon);
    EXPECT_FALSE(controls.hsdControlOpen);
}

TEST(LhldAvionicsProjection, RadarAndDatalinkVectorsAgree)
{
    lhld::OwnshipState ownship;
    ownship.headingDeg = 15.0f;
    lhld::RadarTrack radarTrack;
    radarTrack.active = true;
    radarTrack.headingDeg = 250.0f;
    lhld::DatalinkTrack datalinkTrack = MakeDatalinkTrack(15.0f, 20.0f);
    datalinkTrack.headingDeg = radarTrack.headingDeg;
    const lhld::RadarSettings radar;
    EXPECT_NEAR(lhld::ProjectRadarTrack(radarTrack, radar, ownship).rotationDegrees,
                lhld::ProjectDatalinkOnRadar(datalinkTrack, radar, ownship).headingRotationDegrees,
                1.0e-3f);
}

TEST(LhldAvionicsProjection, OverlaySymbolLeavesTheCursorToARadarTrack)
{
    lhld::RadarFrame frame;
    frame.cursorPosition = lhld::MfdVec2 {0.1f, 0.2f};
    EXPECT_FALSE(lhld::OverlayYieldsToRadarTrack(frame.cursorPosition, frame));
    frame.tracks[0].visible = true;
    frame.tracks[0].position = lhld::MfdVec2 {0.12f, 0.22f};
    EXPECT_TRUE(lhld::OverlayYieldsToRadarTrack(frame.cursorPosition, frame));
    EXPECT_FALSE(lhld::OverlayYieldsToRadarTrack(lhld::MfdVec2 {0.4f, 0.2f}, frame));
    // The strobe of radar.json captures up to 0.09 beside the cursor.
    EXPECT_TRUE(lhld::OverlayYieldsToRadarTrack(lhld::MfdVec2 {0.1f + 0.09f, 0.2f}, frame));
    frame.tracks[0].state = lhld::RadarTrackState::SystemTarget;
    EXPECT_FALSE(lhld::OverlayYieldsToRadarTrack(frame.cursorPosition, frame));
}

TEST(LhldAvionicsProjection, RadarVolumeFollowsScanAndRanges)
{
    lhld::RadarSettings radar;
    radar.azimuthScanWidthDeg = 60.0f;
    radar.rangeScaleNm = 40.0f;
    lhld::NavState nav;
    nav.rangeScaleNm = 80.0f;
    const lhld::RadarVolumeView view = lhld::ProjectRadarVolume(radar, nav);
    EXPECT_NEAR(view.radius, 0.5f * lhld::HsdOuterRingRadius(nav), kTolerance);
    EXPECT_NEAR(view.startAngleDegrees, 60.0f, kTolerance);
    EXPECT_NEAR(view.endAngleDegrees, 120.0f, kTolerance);
    EXPECT_NEAR(view.leftEnd.x, -view.rightEnd.x, kTolerance);
    EXPECT_LT(view.leftEnd.x, 0.0f);
    radar.rangeScaleNm = 160.0f;
    EXPECT_NEAR(lhld::ProjectRadarVolume(radar, nav).radius, lhld::HsdOuterRingRadius(nav), kTolerance);
}

TEST(LhldAvionicsProjection, HiddenRouteLayerRemovesSteerpointsAndLegs)
{
    lhld::MfdInputSample input = lhld::MfdRadarSimulation().Inputs();
    input.avionics.controls.hsdLayers.route = false;
    const lhld::MfdFrame frame = lhld::BuildMfdFrame(input);
    for (const lhld::NavSymbolView& steerpoint : frame.nav.steerpoints)
    {
        EXPECT_FALSE(steerpoint.visible);
    }
    for (const lhld::FlightPlanLegView& leg : frame.nav.flightPlanLegs)
    {
        EXPECT_FALSE(leg.visible);
    }
}

TEST(LhldProjection, PointedCursorIsDrawnUnderThePointer)
{
    lhld::MfdInputSample input;
    const lhld::MfdVec2 pointer {0.2f, -0.3f};
    input.radar.cursorPosition = lhld::RadarCursorFromDisplay(pointer);
    const lhld::MfdVec2 drawn = lhld::BuildMfdFrame(input).radar.cursorPosition;
    EXPECT_NEAR(drawn.x, pointer.x, kTolerance);
    EXPECT_NEAR(drawn.y, pointer.y, kTolerance);
}

TEST(LhldAvionicsSimulation, AirCombatLeavesTheExpandedDisplay)
{
    lhld::MfdRadarSimulation simulation;
    lhld::RadarSettings radar = simulation.Inputs().radar;
    radar.fieldOfView = lhld::RadarFieldOfView::Expanded;
    radar.cursorPosition = lhld::MfdVec2 {-0.9f, -0.9f};
    simulation.ApplyRadarControls(radar);
    lhld::AvionicsControls controls;
    controls.acmSelected = true;
    simulation.ApplyAvionicsControls(controls);
    simulation.Step(0.02f);

    EXPECT_EQ(simulation.Inputs().radar.fieldOfView, lhld::RadarFieldOfView::Normal);
    EXPECT_GE(lhld::FindDesignatedTrack(simulation.Inputs().tracks), 0);
}

TEST(LhldAvionicsSimulation, ControlsTakeEffectWithoutAStep)
{
    lhld::MfdRadarSimulation simulation;
    lhld::AvionicsControls controls;
    controls.acmSelected = true;
    simulation.ApplyAvionicsControls(controls);
    for (const lhld::RadarTrack& track : simulation.Inputs().tracks)
    {
        EXPECT_FALSE(track.active);
    }
}

TEST(LhldAvionicsSimulation, FrozenGroundMapHoldsItsReturns)
{
    lhld::MfdRadarSimulation simulation;
    lhld::AvionicsControls controls;
    controls.groundMap.frozen = true;
    simulation.ApplyAvionicsControls(controls);
    const float before = simulation.Inputs().avionics.groundReturns[0].rangeNm;
    for (int step = 0; step < 50; ++step)
    {
        simulation.Step(0.1f);
    }
    EXPECT_FLOAT_EQ(simulation.Inputs().avionics.groundReturns[0].rangeNm, before);
    controls.groundMap.frozen = false;
    simulation.ApplyAvionicsControls(controls);
    simulation.Step(0.1f);
    EXPECT_LT(simulation.Inputs().avionics.groundReturns[0].rangeNm, before);
}

TEST(LhldInputSource, AvionicsControlsAreOptionalForASource)
{
    SearchOnlySource source;
    lhld::AvionicsControls controls;
    controls.acmSelected = true;
    source.ApplyAvionicsControls(controls);
    EXPECT_FALSE(source.Inputs().avionics.controls.acmSelected);
}

TEST(LhldAvionicsSimulation, GroundReturnsMoveWithoutJumping)
{
    constexpr float kMapDepthNm = 40.0f;
    constexpr float kLargestStepNm = 0.2f;
    lhld::MfdRadarSimulation simulation;
    float previous = simulation.Inputs().avionics.groundReturns[0].rangeNm;
    for (int step = 0; step < 700; ++step)
    {
        simulation.Step(1.0f);
        const float current = simulation.Inputs().avionics.groundReturns[0].rangeNm;
        const float moved = std::fabs(previous - current);
        // An overflown return comes back at the far edge.
        EXPECT_LT(std::min(moved, kMapDepthNm - moved), kLargestStepNm) << "second " << step;
        previous = current;
    }
}

TEST(LhldAvionicsSimulation, AspectIsHighForAClosingTarget)
{
    const lhld::MfdRadarSimulation simulation;
    int closing = 0;
    for (const lhld::RadarTrack& track : simulation.Inputs().tracks)
    {
        const float headOnDeg = simulation.Inputs().ownship.headingDeg + track.azimuthDeg + 180.0f;
        const float offsetDeg = std::remainder(track.headingDeg - headOnDeg, 360.0f);
        if (!track.active || std::fabs(offsetDeg) > 60.0f)
        {
            continue;
        }
        ++closing;
        EXPECT_NEAR(std::fabs(track.aspectDeg), 180.0f - std::fabs(offsetDeg), 0.5f);
        if (std::fabs(offsetDeg) > 1.0f)
        {
            // A target turned clockwise from head-on shows its left side.
            EXPECT_EQ(track.aspectDeg < 0.0f, offsetDeg > 0.0f);
        }
    }
    EXPECT_GT(closing, 0);
}

TEST(LhldAvionicsSimulation, SharedDatalinkTrackSitsOnItsRadarTrack)
{
    const lhld::MfdRadarSimulation simulation;
    const lhld::MfdInputSample& sample = simulation.Inputs();
    int correlated = 0;
    for (const lhld::DatalinkTrack& shared : sample.avionics.datalink)
    {
        if (!shared.radarCorrelated)
        {
            continue;
        }
        ++correlated;
        EXPECT_TRUE(std::any_of(sample.tracks.begin(),
                                sample.tracks.end(),
                                [&](const lhld::RadarTrack& track)
                                { return track.active && track.rangeNm == shared.rangeNm; }));
    }
    EXPECT_EQ(correlated, 1);
}

TEST(LhldAvionicsSimulation, SilentInterrogatorGetsNoReply)
{
    const auto replies = [](const lhld::RadarIffMode mode)
    {
        lhld::MfdRadarSimulation simulation;
        lhld::RadarSettings radar = simulation.Inputs().radar;
        radar.iffMode = mode;
        simulation.ApplyRadarControls(radar);
        int count = 0;
        for (int slot = 0; slot < static_cast<int>(lhld::kMaxRadarTracks); ++slot)
        {
            simulation.BugTrack(slot);
            for (int step = 0; step < 200; ++step)
            {
                simulation.Step(0.1f);
                count += simulation.Inputs().avionics.iffReplyTrack >= 0 ? 1 : 0;
            }
        }
        return count;
    };
    EXPECT_GT(replies(lhld::RadarIffMode::Mode4), 0);
    EXPECT_EQ(replies(lhld::RadarIffMode::Off), 0);
}

TEST(LhldRadarControls, IffCycleVisitsEveryMode)
{
    std::set<lhld::RadarIffMode> visited;
    lhld::RadarIffMode mode = lhld::RadarIffMode::Combined;
    do
    {
        visited.insert(mode);
        mode = lhld::NextRadarIffMode(mode);
    } while (visited.count(mode) == 0);
    EXPECT_EQ(mode, lhld::RadarIffMode::Combined);
    EXPECT_EQ(visited.size(), 6U);
}

TEST(LhldLegends, ButtonsWithoutLegendDoNothing)
{
    lhld::MfdInputSample input;
    input.masterMode = lhld::MasterMode::Nav;
    lhld::AvionicsControls& controls = input.avionics.controls;
    EXPECT_TRUE(lhld::BuildOsbLegend(lhld::MfdPage::Sms, 4, input).text.empty());
    lhld::ApplyAvionicsOsb(controls, lhld::MfdPage::Sms, 4);
    EXPECT_TRUE(lhld::BuildOsbLegend(lhld::MfdPage::Sms, 4, input).text.empty());

    controls.tgp.mode = lhld::TgpMode::Standby;
    EXPECT_FALSE(lhld::ApplyAvionicsOsb(controls, lhld::MfdPage::Tgp, 3));
    EXPECT_FALSE(lhld::ApplyAvionicsOsb(controls, lhld::MfdPage::Tgp, 6));
    const bool powered = controls.weaponVideo.powered;
    EXPECT_TRUE(lhld::ApplyAvionicsOsb(controls, lhld::MfdPage::Wpn, 1));
    EXPECT_NE(controls.weaponVideo.powered, powered);
}

TEST(LhldRadarSource, BugIsACommandAndTheTrackStateItsResult)
{
    lhld::MfdRadarSimulation simulation;
    simulation.BugTrack(1);
    EXPECT_EQ(lhld::FindDesignatedTrack(simulation.Inputs().tracks), 1);
    EXPECT_EQ(simulation.Inputs().tracks[1].state, lhld::RadarTrackState::SystemTarget);

    // Radar controls resent on every frame neither repeat nor cancel the command.
    simulation.ApplyRadarControls(simulation.Inputs().radar);
    simulation.Step(0.02f);
    EXPECT_EQ(lhld::FindDesignatedTrack(simulation.Inputs().tracks), 1);

    simulation.UnbugTrack();
    EXPECT_EQ(lhld::FindDesignatedTrack(simulation.Inputs().tracks), -1);
}

TEST(LhldRadarSource, RefusedBugKeepsTheCurrentTrack)
{
    // Seed 0 starts beyond the 40 NM search scale, so the radar does not publish it.
    constexpr int kUndetectedTrack = 0;
    lhld::MfdRadarSimulation simulation;
    ASSERT_FALSE(simulation.Inputs().tracks[kUndetectedTrack].active);
    simulation.BugTrack(1);
    for (const int refused : {kUndetectedTrack, -1, static_cast<int>(lhld::kMaxRadarTracks)})
    {
        simulation.BugTrack(refused);
        EXPECT_EQ(lhld::FindDesignatedTrack(simulation.Inputs().tracks), 1);
    }
}
