/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
/**
 * @file
 * @brief Implementation of the shared page chrome.
 */

#include "MfdPageChrome.h"

#include "MfdFormatManager.h"

namespace lhld
{
namespace
{
// Metrics of the authored 0.09 legend text in ShareTechMono, whose advance is
// 540/1127 of the line height, plus the 0.004 letter spacing.
constexpr float kLegendCharacterAdvance = 0.09f * 540.0f / 1127.0f + 0.004f;
constexpr float kBoxPadding = 0.03f;
constexpr float kAuthoredBoxWidth = 0.1f;
constexpr float kFormatRowY = -0.895f;
constexpr float kFirstSlotX = -0.3f;
constexpr float kSlotSpacing = 0.3f;
} // namespace

ActiveFormatBox BuildActiveFormatBox(const MfdFormatSelection& formats)
{
    ActiveFormatBox box;
    if (formats.activeSlot >= kFormatSlotCount)
    {
        return box;
    }
    box.mnemonic = MfdFormatMnemonic(formats.slots[formats.activeSlot]);
    box.visible = !box.mnemonic.empty();
    box.position = MfdVec2 {kFirstSlotX + kSlotSpacing * static_cast<float>(formats.activeSlot), kFormatRowY};
    box.horizontalScale =
        (static_cast<float>(box.mnemonic.size()) * kLegendCharacterAdvance + kBoxPadding) / kAuthoredBoxWidth;
    return box;
}
} // namespace lhld
