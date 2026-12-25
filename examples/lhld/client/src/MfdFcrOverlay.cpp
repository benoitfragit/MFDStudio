/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
/**
 * @file
 * @brief Implementation of the FCR overlay.
 */

#include "MfdFcrOverlay.h"

#include <algorithm>

#include "MfdAvionicsProjection.h"
#include "MfdPageChrome.h"
#include "MfdRadarControls.h"

namespace lhld
{
namespace
{
constexpr int kFirstBottomOsb = 11;
constexpr int kLastBottomOsb = 15;
constexpr mfd::ColorRgba kIffReply {0, 255, 102, 255};

// Horizontal extent of the authored launch-zone column.
constexpr float kColumnX = 0.68f;
constexpr float kBarLeftX = 0.65f;
constexpr float kBarRightX = 0.71f;
constexpr float kZoneX = 0.695f;
constexpr float kMinimumZoneHeight = 0.005f;

void ApplyLaunchZone(lhld_ui::RadarMockupPage& radar, const LaunchZoneView& view)
{
    auto& zone = radar.radarLaunchZone;
    zone.SetVisible(view.visible);
    if (!view.visible)
    {
        return;
    }
    zone.Column().SetStart(mfd::Vec2 {kColumnX, view.minimumY});
    zone.Column().SetEnd(mfd::Vec2 {kColumnX, view.maximumY});
    zone.Minimum().SetStart(mfd::Vec2 {kBarLeftX, view.minimumY});
    zone.Minimum().SetEnd(mfd::Vec2 {kBarRightX, view.minimumY});
    zone.Maximum().SetStart(mfd::Vec2 {kBarLeftX, view.maximumY});
    zone.Maximum().SetEnd(mfd::Vec2 {kBarRightX, view.maximumY});
    zone.ManeuverZone().SetPosition(mfd::Vec2 {kZoneX, 0.5f * (view.maneuverMinimumY + view.maneuverMaximumY)});
    zone.ManeuverZone().SetHeight(std::max(kMinimumZoneHeight, view.maneuverMaximumY - view.maneuverMinimumY));
    zone.TargetCaret().SetPosition(mfd::Vec2 {0.0f, view.targetY});
}
} // namespace

void MfdFcrOverlay::Reset() noexcept
{
    datalink_.Reset();
    iffReply_ = nullptr;
}

void MfdFcrOverlay::Populate(lhld_ui::RadarMockupPage& radar, const MfdInputSample& input, const RadarFrame& frame)
{
    // The FCR authors its own top row, so only the format-select row is shared.
    ApplyLegends(radar, MfdPage::Radar, input, kFirstBottomOsb, kLastBottomOsb);
    ApplySensorOfInterest(radar, input.avionics.controls.sensorOfInterest);

    DatalinkViews views {};
    if (frame.radarPresentationVisible)
    {
        for (std::size_t index = 0; index < kMaxDatalinkTracks; ++index)
        {
            DatalinkTrackView& view = views[index];
            view = ProjectDatalinkOnRadar(input.avionics.datalink[index], input.radar, input.ownship);
            view.visible = view.visible && !OverlayYieldsToRadarTrack(view.position, frame);
        }
    }
    datalink_.Populate(radar, input.avionics.datalink, views);

    LaunchZoneView launchZone;
    if (frame.radarPresentationVisible && frame.buggedVisible)
    {
        launchZone = ProjectLaunchZone(input, frame.designatedTrackIndex);
    }
    ApplyLaunchZone(radar, launchZone);
    PopulateIffReply(radar, input, frame);
}

void MfdFcrOverlay::PopulateIffReply(lhld_ui::RadarMockupPage& radar,
                                     const MfdInputSample& input,
                                     const RadarFrame& frame)
{
    const int slot = input.avionics.iffReplyTrack;
    const bool validSlot = slot >= 0 && slot < static_cast<int>(kMaxRadarTracks);
    const RadarTrackView replyingTrack = validSlot ? frame.tracks[static_cast<std::size_t>(slot)] : RadarTrackView {};
    const bool visible = frame.radarPresentationVisible && replyingTrack.visible &&
        !OverlayYieldsToRadarTrack(replyingTrack.position, frame);
    if (visible && iffReply_ == nullptr)
    {
        iffReply_ = &radar.DynamicRadarIffReply().Create();
    }
    if (iffReply_ == nullptr)
    {
        return;
    }
    iffReply_->SetVisible(visible);
    if (visible)
    {
        iffReply_->SetPosition(mfd::Vec2 {replyingTrack.position.x, replyingTrack.position.y});
        iffReply_->SetColor(kIffReply);
        iffReply_->Mode().SetText(RadarIffMnemonic(input.radar.iffMode));
    }
}
} // namespace lhld
