/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
#pragma once

/**
 * @file
 * @brief Writes the legends, active-format box and SOI cue shared by the generated pages.
 *
 * Every authored page instantiates the same templates, but the generator emits
 * one reticle class per page. These helpers are templates only for that reason:
 * the page type is always a generated `lhld_ui::*MockupPage`.
 */

#include <string>

#include "LhldUi.h"
#include "MfdLegends.h"
#include "MfdTypes.h"

namespace lhld
{
/** @brief Placement of the box drawn over the mnemonic of the displayed format. */
struct ActiveFormatBox
{
    /** @brief True when a mnemonic is displayed. */
    bool visible = false;
    /** @brief Box center in MFD space. */
    MfdVec2 position {};
    /** @brief Horizontal scale of the authored box. */
    float horizontalScale = 1.0f;
    /** @brief Mnemonic drawn inside the box. */
    std::string mnemonic {};
};

/**
 * @brief Computes the active-format box.
 * @param formats Formats assigned to the MFD.
 */
ActiveFormatBox BuildActiveFormatBox(const MfdFormatSelection& formats);

/**
 * @brief Returns the text handle of one legend.
 * @param legends Generated instance of `osb_legends_tpl`.
 * @param osbOneBased Button number; an out-of-range value returns OSB 20.
 */
template <typename LegendReticle>
lhld_ui::TextHandle& OsbText(LegendReticle& legends, const int osbOneBased) noexcept
{
    switch (osbOneBased)
    {
    case 1: return legends.Osb01();
    case 2: return legends.Osb02();
    case 3: return legends.Osb03();
    case 4: return legends.Osb04();
    case 5: return legends.Osb05();
    case 6: return legends.Osb06();
    case 7: return legends.Osb07();
    case 8: return legends.Osb08();
    case 9: return legends.Osb09();
    case 10: return legends.Osb10();
    case 11: return legends.Osb11();
    case 12: return legends.Osb12();
    case 13: return legends.Osb13();
    case 14: return legends.Osb14();
    case 15: return legends.Osb15();
    case 16: return legends.Osb16();
    case 17: return legends.Osb17();
    case 18: return legends.Osb18();
    case 19: return legends.Osb19();
    default: return legends.Osb20();
    }
}

/**
 * @brief Writes legends [firstOsb, lastOsb] and the active-format box of one page.
 * @param page Generated page.
 * @param semanticPage Page identity used to build the legends.
 * @param input Complete semantic sample.
 * @param firstOsb First legend to write.
 * @param lastOsb Last legend to write.
 */
template <typename Page>
void ApplyLegends(Page& page,
                  const MfdPage semanticPage,
                  const MfdInputSample& input,
                  const int firstOsb = 1,
                  const int lastOsb = static_cast<int>(kOsbCount))
{
    for (int osb = firstOsb; osb <= lastOsb; ++osb)
    {
        const OsbLegendView legend = BuildOsbLegend(semanticPage, osb, input);
        lhld_ui::TextHandle& text = OsbText(page.osbLegends, osb);
        const bool formatSelect = osb >= 12 && osb <= 14;
        text.SetText(legend.text);
        text.SetBoxed(legend.selected && !formatSelect && !legend.text.empty());
    }

    const ActiveFormatBox box = BuildActiveFormatBox(input.formats);
    page.osbHighlight.SetVisible(box.visible);
    if (box.visible)
    {
        page.osbHighlight.SetPosition(mfd::Vec2 {box.position.x, box.position.y});
        page.osbHighlight.SetScale(mfd::Vec2 {box.horizontalScale, 1.0f});
        page.osbHighlight.Label().SetText(box.mnemonic);
    }
}

/**
 * @brief Writes the sensor-of-interest cue of one sensor page.
 * @param page Generated sensor page.
 * @param cue Published cue.
 */
template <typename Page>
void ApplySensorOfInterest(Page& page, const SensorOfInterest cue)
{
    page.soiBorder.SetVisible(cue == SensorOfInterest::ThisDisplay);
    page.notSoi.SetVisible(cue == SensorOfInterest::OtherDisplay);
}
} // namespace lhld
