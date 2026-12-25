/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
#pragma once

/**
 * @file
 * @brief Semantic input and projected-frame types for the reusable LHLD core.
 *
 * The types here are the integration boundary for the MFD pages
 * (FCR, SMS, HSD, targeting pod, weapon video and format menu). External avionics fill @ref MfdInputSample once per
 * rendered frame and pass it to @ref MfdController::Populate. The bundled
 * @ref MfdRadarSimulation is only one possible producer of that sample.
 */

#include <array>
#include <cstddef>

namespace lhld
{
/**
 * @defgroup lhld_integration LHLD integration API
 * @brief Semantic API used to drive the generated LHLD pages.
 * @{
 */

/** @brief Maximum number of radar tracks published by the demo sensor. */
inline constexpr std::size_t kMaxRadarTracks = 12U;
/** @brief Maximum number of authored steerpoint slots shown on the HSD flight plan. */
inline constexpr std::size_t kSteerpointCount = 8U;
/** @brief Number of weapon stations on the SMS stores diagram. */
inline constexpr std::size_t kStationCount = 9U;
/** @brief Number of option-select-button legends around one MFD page. */
inline constexpr std::size_t kOsbCount = 20U;

/** @brief Lightweight 2D vector expressed in MFD logical coordinates ([-1, 1]). */
struct MfdVec2
{
    /** @brief Horizontal MFD-space coordinate. */
    float x = 0.0f;
    /** @brief Vertical MFD-space coordinate, positive up. */
    float y = 0.0f;
};

/** @brief Aircraft master mode shared by the three MFD pages, as on the real jet. */
enum class MasterMode
{
    /** @brief Navigation master mode. */
    Nav,
    /** @brief Air-to-air master mode. */
    AirToAir,
    /** @brief Air-to-ground master mode. */
    AirToGround,
    /** @brief Dogfight override master mode. */
    Dogfight
};

/** @brief Which MFD page currently owns the option-select buttons. */
enum class MfdPage
{
    /** @brief Fire-control radar (FCR) B-scope page. */
    Radar,
    /** @brief Stores management (SMS) page. */
    Sms,
    /** @brief Horizontal situation display (HSD/NAV) page. */
    Nav,
    /** @brief Air-to-ground delivery profile page. */
    Ag,
    /** @brief Format-selection menu page. */
    Menu,
    /** @brief FCR ground-map page. */
    GroundMap,
    /** @brief HSD declutter-option control page. */
    NavControl,
    /** @brief Targeting-pod page. */
    Tgp,
    /** @brief Electro-optical weapon video page. */
    Wpn,
    /** @brief Built-in-test page. */
    Test,
    /** @brief Data-transfer page. */
    Dte,
    /** @brief Page without any sensor or stores data. */
    Blank
};

/**
 * @brief Display format an operator can assign to one format-select button.
 *
 * A format is what the operator chooses; the page that presents it can depend
 * on the master mode. See @ref ResolveMfdPage.
 */
enum class MfdFormat
{
    /** @brief No format assigned. */
    Blank,
    /** @brief Fire-control radar: air-to-air scope or ground map. */
    Fcr,
    /** @brief Stores management: weapon, inventory or selective jettison. */
    Sms,
    /** @brief Horizontal situation display. */
    Hsd,
    /** @brief Targeting pod. */
    Tgp,
    /** @brief Electro-optical weapon video. */
    Wpn,
    /** @brief Built-in test. */
    Test,
    /** @brief Data transfer. */
    Dte
};

/** @brief Number of format-select buttons at the bottom of one MFD. */
inline constexpr std::size_t kFormatSlotCount = 3U;

/** @brief Formats assigned to one MFD and the slot currently displayed. */
struct MfdFormatSelection
{
    /** @brief Formats behind OSB 14, OSB 13 and OSB 12, in that order. */
    std::array<MfdFormat, kFormatSlotCount> slots {{MfdFormat::Fcr, MfdFormat::Sms, MfdFormat::Hsd}};
    /** @brief Index of the displayed slot in [0, kFormatSlotCount). */
    std::size_t activeSlot = 0U;
    /** @brief True while the format menu replaces the displayed format. */
    bool menuOpen = false;
};

/** @brief Fire-control radar search/track submode. */
enum class RadarSubmode
{
    /** @brief Range-while-search. */
    Rws,
    /** @brief Track-while-scan. */
    Tws,
    /** @brief Single-target-track (bugged target). */
    Stt
};

/** @brief Fire-control-radar power and RF-emission state. */
enum class RadarOperatingState
{
    /** @brief Radar powered and radiating normally. */
    Operating,
    /** @brief Radar powered but prevented from radiating by RF silence. */
    Silent,
    /** @brief Fire-control radar power is off. */
    Off
};

/** @brief Fire-control-radar air-to-air display field of view. */
enum class RadarFieldOfView
{
    /** @brief Unexpanded B-scope presentation. */
    Normal,
    /** @brief Documented 4:1 range/azimuth expansion about the ACQ cursor. */
    Expanded
};

/** @brief Pilot-selected antenna azimuth scan family. */
enum class RadarAzimuthScan
{
    /** @brief Widest mode-supported search volume. */
    Wide,
    /** @brief Intermediate mode-supported search volume. */
    Medium,
    /** @brief Narrowest mode-supported search volume. */
    Narrow
};

/** @brief IFF interrogation mnemonic published on the FCR format. */
enum class RadarIffMode
{
    /** @brief Combined interrogation mode, displayed as M+. */
    Combined,
    /** @brief Mode 1 interrogation. */
    Mode1,
    /** @brief Mode 2 interrogation. */
    Mode2,
    /** @brief Mode 3 interrogation. */
    Mode3,
    /** @brief Mode 4 interrogation. */
    Mode4,
    /** @brief IFF interrogation disabled. */
    Off
};

/** @brief Quality of the latest sensor update associated with one radar track. */
enum class RadarTrackQuality
{
    /** @brief Position is backed by a current radar measurement. */
    Measured,
    /** @brief Position is extrapolated from the last valid radar measurement. */
    Extrapolated
};

/** @brief Radar-owned lifecycle state controlling the FCR symbol family. */
enum class RadarTrackState
{
    /** @brief RWS search return. */
    Search,
    /** @brief TWS trackfile maintained by the radar. */
    Trackfile,
    /** @brief Designated system target (bugged track). */
    SystemTarget,
    /** @brief Track maintained in single-target-track mode. */
    SingleTargetTrack
};

/** @brief Air-to-ground delivery format selected on the stores profile. */
enum class AirGroundDeliveryMode
{
    /** @brief Continuously computed impact point style delivery. */
    Ccip,
    /** @brief Continuously computed release point style delivery. */
    Ccrp
};

/**
 * @brief Aircraft state shared by every MFD page.
 */
struct OwnshipState
{
    /** @brief True heading in degrees, wrapped to [0, 360). */
    float headingDeg = 270.0f;
    /** @brief True airspeed in knots. */
    float speedKts = 420.0f;
    /** @brief Mach number. */
    float mach = 0.72f;
    /** @brief Barometric altitude in feet MSL. */
    float altitudeFt = 22000.0f;
};

/**
 * @brief One fire-control-radar track in sensor-native semantic units.
 *
 * Range, azimuth and elevation form the natural radar measurement boundary.
 * The projection derives B-scope coordinates and target altitude; callers do
 * not need to know authored page coordinates or duplicate projection math.
 * Track presence and lifecycle are authoritative sensor outputs: downstream
 * page code must not infer detection or loss from measurement geometry.
 */
struct RadarTrack
{
    /**
     * @brief True when the radar source publishes this track to the FCR.
     * @note Detection volume, radar power and track-loss decisions belong to
     * the input source. The projection and controller trust this value.
     */
    bool active = false;
    /** @brief Radar-owned state selecting the corresponding FCR symbol family. */
    RadarTrackState state = RadarTrackState::Search;
    /** @brief Slant range to the track in nautical miles. */
    float rangeNm = 20.0f;
    /** @brief Azimuth relative to aircraft boresight in degrees, positive right. */
    float azimuthDeg = 0.0f;
    /** @brief Elevation relative to aircraft boresight in degrees, positive up. */
    float elevationDeg = 0.0f;
    /** @brief Track ground heading in degrees. */
    float headingDeg = 90.0f;
    /** @brief Closure in knots; positive means the range is decreasing. */
    float closureKts = 0.0f;
    /**
     * @brief Target aspect angle in degrees, [-180, 180].
     * Zero is seen from behind and 180 head-on; positive shows the right side.
     */
    float aspectDeg = 0.0f;
    /** @brief Track ground speed in knots. */
    float speedKts = 0.0f;
    /** @brief True when the track is classified hostile. */
    bool hostile = true;
    /** @brief Whether the current position is measured or extrapolated. */
    RadarTrackQuality quality = RadarTrackQuality::Measured;
};

/**
 * @brief Semantic radar controls and effective state shared with the source.
 *
 * The panel produces command intent. The input source validates it and may
 * normalize constrained state, such as forcing NORM when STT is commanded.
 * The bugged track is not part of it: it is commanded with
 * @ref MfdInputSource::BugTrack and published through @ref RadarTrack::state.
 */
struct RadarSettings
{
    /** @brief Radar power/RF state controlling FCR OFF and NO RAD presentation. */
    RadarOperatingState operatingState = RadarOperatingState::Operating;
    /** @brief Active search/track submode. */
    RadarSubmode submode = RadarSubmode::Rws;
    /** @brief Effective air-to-air display field of view published by the radar. */
    RadarFieldOfView fieldOfView = RadarFieldOfView::Normal;
    /** @brief Range scale in nautical miles (5/10/20/40/80/160). */
    float rangeScaleNm = 40.0f;
    /** @brief Pilot-selected azimuth family; the radar resolves mode constraints. */
    RadarAzimuthScan selectedAzimuthScan = RadarAzimuthScan::Wide;
    /** @brief Pilot-selected RWS bar count; TWS couples bars to azimuth. */
    int selectedScanBars = 4;
    /** @brief Radar-published total azimuth scan width in degrees. */
    float azimuthScanWidthDeg = 120.0f;
    /** @brief Radar-published elevation bars scanned (1/2/3/4). */
    int scanBars = 4;
    /** @brief Radar-published center of the azimuth scan volume in degrees. */
    float scanCenterAzimuthDeg = 0.0f;
    /** @brief IFF interrogation label presented on the FCR format. */
    RadarIffMode iffMode = RadarIffMode::Combined;
    /** @brief Acquisition cursor position in UI space, each axis in [-1, 1]. */
    MfdVec2 cursorPosition {};
    /** @brief Antenna elevation command in degrees, [-60, 60]. */
    float antennaElevationDeg = 0.0f;
    /** @brief Animated antenna azimuth in degrees, updated by the simulation. */
    float antennaAzimuthDeg = 0.0f;
};

/**
 * @brief Stores-management state used by the SMS page.
 */
struct StoresState
{
    /** @brief Selected weapon station, 1-based; 0 means none. */
    int selectedStation = 3;
    /** @brief True when a physical store is still carried on each 1-based station. */
    std::array<bool, kStationCount> stationLoaded {
        {true, true, true, true, true, true, true, true, true}};
    /** @brief Number of ready rounds for the selected weapon. */
    int readyCount = 4;
    /** @brief Ripple quantity for A-G profiles. */
    int rippleQuantity = 1;
    /** @brief Ripple pairs flag for A-G profiles. */
    int ripplePairs = 1;
    /** @brief Release/impact timer in seconds for the selected profile. */
    int releaseSeconds = 20;
    /** @brief Active delivery profile number. */
    int profile = 1;
    /** @brief Selected A-G delivery mode for the bomb profile page. */
    AirGroundDeliveryMode deliveryMode = AirGroundDeliveryMode::Ccrp;
    /** @brief Release interval between ripple weapons in seconds. */
    float releaseIntervalSeconds = 0.50f;
    /** @brief True when the jet is in SIM (simulated) release. */
    bool simulateMode = true;
    /** @brief True when MASTER ARM is set to ARM. */
    bool masterArm = false;
    /** @brief True while the demo release timer is counting down. */
    bool releaseInProgress = false;
    /** @brief Remaining impact countdown for the latest simulated release. */
    float impactTimeRemainingSeconds = 0.0f;
    /** @brief Station used by the latest simulated release. */
    int releasedStation = 0;
};

/**
 * @brief Returns whether a 1-based station carries the demo A-G weapon family.
 * @param station 1-based station number.
 * @return `true` for stations used by the A-G release page.
 */
inline bool IsAirGroundStoreStation(const int station) noexcept
{
    return station == 3 || station == 6 || station == 7;
}

/**
 * @brief Returns whether a 1-based station carries the demo air-to-air missile.
 * @param station 1-based station number.
 * @return `true` for the wing-tip and outboard missile stations.
 */
inline bool IsAirAirStoreStation(const int station) noexcept
{
    return station == 1 || station == 2 || station == 8 || station == 9;
}

/**
 * @brief Counts stations that still carry a store.
 * @param stores Stores-management state to inspect.
 * @return Number of loaded stations in [0, kStationCount].
 */
inline int CountLoadedStores(const StoresState& stores) noexcept
{
    int count = 0;
    for (const bool loaded : stores.stationLoaded)
    {
        if (loaded)
        {
            ++count;
        }
    }
    return count;
}

/**
 * @brief Returns whether one 1-based station currently carries a store.
 * @param stores Stores-management state to inspect.
 * @param station 1-based station number.
 * @return `true` when `station` is valid and loaded.
 */
inline bool IsStationLoaded(const StoresState& stores, const int station) noexcept
{
    if (station < 1 || station > static_cast<int>(kStationCount))
    {
        return false;
    }
    return stores.stationLoaded[static_cast<std::size_t>(station - 1)];
}

/**
 * @brief Counts loaded A-G release stations.
 * @param stores Stores-management state to inspect.
 * @return Number of loaded A-G stations.
 */
inline int CountReadyAirGroundStores(const StoresState& stores) noexcept
{
    int count = 0;
    for (int station = 1; station <= static_cast<int>(kStationCount); ++station)
    {
        if (IsAirGroundStoreStation(station) && IsStationLoaded(stores, station))
        {
            ++count;
        }
    }
    return count;
}

/**
 * @brief Clears every store from the SMS inventory, as after a full jettison.
 * @param stores Stores-management state to mutate.
 */
inline void JettisonAllStores(StoresState& stores) noexcept
{
    stores.stationLoaded.fill(false);
    stores.selectedStation = 0;
    stores.readyCount = 0;
    stores.rippleQuantity = 0;
    stores.ripplePairs = 0;
    stores.releaseSeconds = 0;
    stores.profile = 0;
    stores.masterArm = false;
    stores.releaseInProgress = false;
    stores.impactTimeRemainingSeconds = 0.0f;
    stores.releasedStation = 0;
}

/**
 * @brief One HSD steerpoint entry in polar form relative to ownship.
 */
struct Steerpoint
{
    /** @brief Steerpoint number label. */
    int number = 1;
    /** @brief Bearing from ownship to the steerpoint in degrees true. */
    float bearingDeg = 0.0f;
    /** @brief Range from ownship to the steerpoint in nautical miles. */
    float rangeNm = 0.0f;
};

/**
 * @brief Navigation state used by the HSD page.
 */
struct NavState
{
    /** @brief Currently selected steerpoint number. */
    int currentSteerpoint = 4;
    /** @brief Number of active steerpoints in the authored flight plan. */
    int waypointCount = 6;
    /** @brief HSD range scale in nautical miles (radius of the compass rose). */
    float rangeScaleNm = 80.0f;
    /** @brief True when the HSD display is centered on ownship. */
    bool centeredDisplay = true;
    /** @brief True when secondary HSD symbols are hidden. */
    bool declutterActive = false;
    /** @brief Bearing from ownship to bullseye in degrees true. */
    float bullseyeBearingDeg = 250.0f;
    /** @brief Range from ownship to bullseye in nautical miles. */
    float bullseyeRangeNm = 42.0f;
    /** @brief Flight-plan steerpoints. */
    std::array<Steerpoint, kSteerpointCount> steerpoints {};
};

/** @brief Maximum number of datalink tracks shown on the FCR and HSD. */
inline constexpr std::size_t kMaxDatalinkTracks = 16U;
/** @brief Maximum number of preplanned threat rings shown on the HSD. */
inline constexpr std::size_t kMaxThreatRings = 8U;
/** @brief Maximum number of ground-map radar returns. */
inline constexpr std::size_t kMaxGroundReturns = 32U;

/** @brief Sensor-of-interest cue presented by this MFD. */
enum class SensorOfInterest
{
    /** @brief No cue is drawn; this is the presentation of sources without SOI data. */
    NotPublished,
    /** @brief The displayed sensor page is the sensor of interest. */
    ThisDisplay,
    /** @brief Another display owns the sensor of interest. */
    OtherDisplay
};

/** @brief Air-combat-mode scan pattern. */
enum class AcmSubmode
{
    /** @brief Fixed HUD-sized scan. */
    Hud,
    /** @brief Tall and narrow vertical scan. */
    Vertical,
    /** @brief Single boresight beam. */
    Boresight,
    /** @brief Cursor-steered scan. */
    Slewable
};

/** @brief Stores presentation selected on the SMS format. */
enum class StoresView
{
    /** @brief Weapon data of the current master mode. */
    Weapon,
    /** @brief Loadout of every station. */
    Inventory,
    /** @brief Selective-jettison station selection. */
    SelectiveJettison
};

/** @brief Targeting-pod operating mode. */
enum class TgpMode
{
    /** @brief Pod powered without video. */
    Standby,
    /** @brief Air-to-ground video. */
    AirToGround
};

/** @brief Targeting-pod field of view. */
enum class TgpFieldOfView
{
    /** @brief Wide field of view; brackets show the narrow one. */
    Wide,
    /** @brief Narrow field of view. */
    Narrow
};

/** @brief Targeting-pod stabilization mode. */
enum class TgpTrackMode
{
    /** @brief Inertially stabilized, not tracking. */
    Inertial,
    /** @brief Scene track. */
    Area,
    /** @brief Object track; a box surrounds the target. */
    Point
};

/** @brief Imaging polarity shared by the targeting pod and weapon video. */
enum class VideoPolarity
{
    /** @brief Hot objects are bright. */
    WhiteHot,
    /** @brief Hot objects are dark. */
    BlackHot
};

/** @brief Weapon-video delivery submode. */
enum class WeaponVideoSubmode
{
    /** @brief Preplanned line of sight. */
    Preplanned,
    /** @brief Visual line of sight. */
    Visual,
    /** @brief Boresight line of sight. */
    Boresight
};

/** @brief Layers an operator can remove from the HSD. */
struct HsdLayers
{
    /** @brief Range rings. */
    bool rings = true;
    /** @brief FCR scan volume. */
    bool radarVolume = true;
    /** @brief Flight-plan steerpoints and legs. */
    bool route = true;
    /** @brief Preplanned threat rings. */
    bool threats = true;
    /** @brief Datalink tracks. */
    bool datalink = true;
};

/** @brief Ground-map controls. */
struct GroundMapControls
{
    /** @brief Range scale in nautical miles. */
    float rangeScaleNm = 40.0f;
    /** @brief Cursor position, each axis in [-1, 1]; y spans the range scale. */
    MfdVec2 cursorPosition {};
    /** @brief True when the source must hold the published returns; a silent radar still blanks them. */
    bool frozen = false;
};

/** @brief Targeting-pod controls. */
struct TgpControls
{
    /** @brief Operating mode. */
    TgpMode mode = TgpMode::Standby;
    /** @brief Field of view. */
    TgpFieldOfView fieldOfView = TgpFieldOfView::Wide;
    /** @brief Stabilization mode. */
    TgpTrackMode trackMode = TgpTrackMode::Inertial;
    /** @brief Video polarity. */
    VideoPolarity polarity = VideoPolarity::WhiteHot;
    /** @brief True while the laser is armed. */
    bool laserArmed = false;
};

/** @brief Weapon-video controls. */
struct WeaponVideoControls
{
    /** @brief True when the weapon is powered. */
    bool powered = false;
    /** @brief Delivery submode. */
    WeaponVideoSubmode submode = WeaponVideoSubmode::Preplanned;
    /** @brief True when the narrow seeker field of view is selected. */
    bool narrowFieldOfView = false;
    /** @brief Video polarity. */
    VideoPolarity polarity = VideoPolarity::WhiteHot;
};

/**
 * @brief Operator controls of the overlays and pages added around the FCR.
 *
 * Default values reproduce the presentation of a source that publishes none of
 * these data: no SOI cue and no air-combat mode.
 */
struct AvionicsControls
{
    /** @brief Sensor-of-interest cue of the displayed page. */
    SensorOfInterest sensorOfInterest = SensorOfInterest::NotPublished;
    /** @brief True when the FCR presents an air-combat mode instead of a search mode. */
    bool acmSelected = false;
    /** @brief Selected air-combat scan pattern. */
    AcmSubmode acmSubmode = AcmSubmode::Hud;
    /** @brief Stores presentation. */
    StoresView storesView = StoresView::Weapon;
    /** @brief True while the HSD control page replaces the HSD. */
    bool hsdControlOpen = false;
    /** @brief HSD layer selection. */
    HsdLayers hsdLayers {};
    /** @brief Ground-map controls. */
    GroundMapControls groundMap {};
    /** @brief Targeting-pod controls. */
    TgpControls tgp {};
    /** @brief Weapon-video controls. */
    WeaponVideoControls weaponVideo {};
};

/** @brief Identity of one datalink track. */
enum class DatalinkIdentity
{
    /** @brief Friendly aircraft outside the flight. */
    Friendly,
    /** @brief Member of the ownship flight. */
    Wingman,
    /** @brief Unidentified aircraft. */
    Unknown,
    /** @brief Hostile aircraft. */
    Hostile
};

/** @brief One datalink track relative to ownship. */
struct DatalinkTrack
{
    /** @brief True when the track is published. */
    bool active = false;
    /** @brief Track identity selecting the symbol. */
    DatalinkIdentity identity = DatalinkIdentity::Unknown;
    /** @brief True bearing from ownship in degrees. */
    float bearingDeg = 0.0f;
    /** @brief Range from ownship in nautical miles. */
    float rangeNm = 0.0f;
    /** @brief True heading in degrees. */
    float headingDeg = 0.0f;
    /** @brief Altitude in feet MSL. */
    float altitudeFt = 0.0f;
    /** @brief Position in the flight, used by @ref DatalinkIdentity::Wingman. */
    int flightNumber = 0;
    /** @brief True when ownship radar tracks the same aircraft; the symbol is filled. */
    bool radarCorrelated = false;
};

/** @brief One preplanned surface threat relative to ownship. */
struct ThreatRing
{
    /** @brief True when the threat is published. */
    bool active = false;
    /** @brief True bearing from ownship in degrees. */
    float bearingDeg = 0.0f;
    /** @brief Range from ownship in nautical miles. */
    float rangeNm = 0.0f;
    /** @brief Lethal radius in nautical miles. */
    float radiusNm = 0.0f;
    /** @brief Number drawn at the ring center. */
    int label = 0;
};

/** @brief One ground-map radar return. */
struct GroundReturn
{
    /** @brief True when the return is published. */
    bool active = false;
    /** @brief Range from ownship in nautical miles. */
    float rangeNm = 0.0f;
    /** @brief Azimuth relative to boresight in degrees, positive right. */
    float azimuthDeg = 0.0f;
};

/** @brief Missile launch zone against the designated FCR track. */
struct LaunchZone
{
    /** @brief True when the zone is computed. */
    bool valid = false;
    /** @brief Minimum launch range in nautical miles. */
    float minimumNm = 0.0f;
    /** @brief Shortest range of the no-escape zone in nautical miles. */
    float maneuverMinimumNm = 0.0f;
    /** @brief Longest range of the no-escape zone in nautical miles. */
    float maneuverMaximumNm = 0.0f;
    /** @brief Maximum launch range in nautical miles. */
    float maximumNm = 0.0f;
};

/** @brief Targeting-pod measurements. */
struct TgpTelemetry
{
    /** @brief Slant range to the line-of-sight point in nautical miles. */
    float slantRangeNm = 0.0f;
    /** @brief Time to release or impact in seconds. */
    float timeToGoSeconds = 0.0f;
    /** @brief Line-of-sight azimuth relative to boresight in degrees. */
    float azimuthDeg = 0.0f;
    /** @brief Line-of-sight depression below boresight in degrees. */
    float depressionDeg = 0.0f;
    /** @brief True while the laser fires. */
    bool laserFiring = false;
};

/** @brief Weapon-video measurements. */
struct WeaponVideoTelemetry
{
    /** @brief True once the seeker finished its spin-up. */
    bool timedOut = false;
    /** @brief True when the seeker line of sight allows a launch. */
    bool insideLaunchLimits = false;
    /** @brief Seeker line of sight relative to boresight in degrees. */
    MfdVec2 seekerAngleDeg {};
};

/** @brief Published state of the overlays and pages added around the FCR. */
struct AvionicsState
{
    /** @brief Effective operator controls. */
    AvionicsControls controls {};
    /** @brief Datalink tracks shared by the FCR and HSD. */
    std::array<DatalinkTrack, kMaxDatalinkTracks> datalink {};
    /** @brief Preplanned threat rings. */
    std::array<ThreatRing, kMaxThreatRings> threats {};
    /** @brief Ground-map returns. */
    std::array<GroundReturn, kMaxGroundReturns> groundReturns {};
    /** @brief Launch zone of the designated track. */
    LaunchZone launchZone {};
    /** @brief FCR track slot answering an IFF interrogation, or -1. */
    int iffReplyTrack = -1;
    /** @brief Targeting-pod measurements. */
    TgpTelemetry tgp {};
    /** @brief Weapon-video measurements. */
    WeaponVideoTelemetry weaponVideo {};
};

/**
 * @brief Complete semantic sample consumed by the MFD projection and controller.
 *
 * Fill this once per rendered frame. It is treated as a full snapshot: previous
 * values are not remembered by the stateless projection.
 */
struct MfdInputSample
{
    /** @brief Aircraft master mode shared by the pages. */
    MasterMode masterMode = MasterMode::AirToAir;
    /** @brief Page that currently owns the option-select buttons. */
    MfdPage activePage = MfdPage::Radar;
    /** @brief Ownship attitude and performance state. */
    OwnshipState ownship {};
    /** @brief Operator radar controls. */
    RadarSettings radar {};
    /** @brief Sensor-native fire-control-radar tracks. */
    std::array<RadarTrack, kMaxRadarTracks> tracks {};
    /** @brief Stores-management state. */
    StoresState stores {};
    /** @brief Navigation state. */
    NavState nav {};
    /**
     * @brief Formats assigned to this MFD, used for the bottom legend row.
     * @note Fill it from @ref MfdFormatManager::Selection when several pages are
     * shown; the default always marks the FCR as displayed.
     */
    MfdFormatSelection formats {};
    /** @brief FCR overlay, ground map, datalink, targeting-pod and weapon-video state. */
    AvionicsState avionics {};
};

/** @brief Projected B-scope presentation of one radar track. */
struct RadarTrackView
{
    /** @brief Direct projection of @ref RadarTrack::active. */
    bool visible = false;
    /** @brief Direct projection of the radar-owned track lifecycle state. */
    RadarTrackState state = RadarTrackState::Search;
    /** @brief B-scope position in MFD space. */
    MfdVec2 position {};
    /** @brief Counterclockwise rotation of the target heading relative to ownship. */
    float rotationDegrees = 0.0f;
    /** @brief Derived target altitude in thousands of feet MSL. */
    float altitudeThousandsFt = 0.0f;
    /** @brief True when the track is hostile. */
    bool hostile = true;
    /** @brief True when the displayed position is extrapolated. */
    bool extrapolated = false;
};

/**
 * @brief Projected FCR (Radar) page geometry.
 */
struct RadarFrame
{
    /** @brief Per-track projected B-scope symbology. */
    std::array<RadarTrackView, kMaxRadarTracks> tracks {};
    /** @brief True when live radar symbology should be rendered. */
    bool radarPresentationVisible = true;
    /** @brief True when the azimuth sweep line should be drawn (hidden in STT). */
    bool scanLineVisible = true;
    /** @brief Azimuth sweep line horizontal position in MFD space. */
    float scanLineX = 0.0f;
    /** @brief True when the two current azimuth-limit lines are displayed. */
    bool azimuthLimitsVisible = false;
    /** @brief Horizontal center of the current azimuth-limit lines. */
    float azimuthLimitsCenterX = 0.0f;
    /** @brief Half-separation of the current azimuth-limit lines. */
    float azimuthLimitsHalfWidth = 0.0f;
    /** @brief Antenna elevation caret vertical position in MFD space. */
    float elevationCaretY = 0.0f;
    /** @brief Acquisition cursor position in MFD space. */
    MfdVec2 cursorPosition {};
    /** @brief True when the Falcon-style cyan EXP reference frame is shown. */
    bool expandedReferenceVisible = false;
    /** @brief EXP reference-frame center, identical to the true ACQ cursor position. */
    MfdVec2 expandedReferencePosition {};
    /** @brief Maximum searched altitude at cursor range, in thousands of feet MSL. */
    float cursorMaximumAltitudeThousandsFt = 0.0f;
    /** @brief Minimum searched altitude at cursor range, in thousands of feet MSL. */
    float cursorMinimumAltitudeThousandsFt = 0.0f;
    /** @brief True when a bugged or STT target should be drawn. */
    bool buggedVisible = false;
    /** @brief Slot of the radar-published system target or STT track, or -1. */
    int designatedTrackIndex = -1;
    /** @brief Projected presentation of the bugged track. */
    RadarTrackView buggedTrack {};
    /** @brief True when the target data block should be drawn. */
    bool datablockVisible = false;
    /** @brief True when the STT collision-antenna-train-angle steering cross is valid. */
    bool sttInterceptVisible = false;
    /** @brief STT steering-cross position; its vertical coordinate matches target range. */
    MfdVec2 sttInterceptPosition {};
};

/** @brief Projected HSD symbol position (steerpoint or bullseye). */
struct NavSymbolView
{
    /** @brief True when the symbol should be drawn this frame. */
    bool visible = false;
    /** @brief Symbol position in MFD space. */
    MfdVec2 position {};
};

/** @brief Projected HSD line segment between two flight-plan steerpoints. */
struct FlightPlanLegView
{
    /** @brief True when both endpoints are visible on the HSD range scale. */
    bool visible = false;
    /** @brief Center of the line segment in MFD space. */
    MfdVec2 position {};
    /** @brief Segment rotation in degrees. */
    float rotationDegrees = 0.0f;
    /** @brief Segment length in MFD logical units. */
    float length = 0.0f;
};

/**
 * @brief Projected HSD (NAV) page geometry.
 */
struct NavFrame
{
    /** @brief Compass-rose rotation in degrees so ownship heading points up. */
    float compassRotationDegrees = 0.0f;
    /** @brief Per-steerpoint projected position. */
    std::array<NavSymbolView, kSteerpointCount> steerpoints {};
    /** @brief Visible HSD route legs connecting consecutive steerpoints. */
    std::array<FlightPlanLegView, kSteerpointCount - 1U> flightPlanLegs {};
    /** @brief Projected bullseye symbol. */
    NavSymbolView bullseye {};
};

/**
 * @brief Complete projected frame for all three MFD pages.
 */
struct MfdFrame
{
    /** @brief FCR page projection. */
    RadarFrame radar {};
    /** @brief HSD page projection. */
    NavFrame nav {};
};

/** @} */
} // namespace lhld
