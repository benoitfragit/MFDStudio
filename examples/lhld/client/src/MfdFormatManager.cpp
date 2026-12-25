/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
/**
 * @file
 * @brief Implementation of MFD format selection.
 */

#include "MfdFormatManager.h"

#include <utility>

namespace lhld
{
namespace
{
constexpr int kSwapOsb = 15;
constexpr int kFirstSlotOsb = 14;

struct MenuEntry
{
    int osb;
    MfdFormat format;
};

constexpr std::array<MenuEntry, 8> kMenuEntries {{
    {1, MfdFormat::Blank},
    {6, MfdFormat::Sms},
    {7, MfdFormat::Hsd},
    {8, MfdFormat::Dte},
    {9, MfdFormat::Test},
    {18, MfdFormat::Wpn},
    {19, MfdFormat::Tgp},
    {20, MfdFormat::Fcr}}};

std::size_t ModeIndex(const MasterMode mode) noexcept
{
    switch (mode)
    {
    case MasterMode::Nav:
        return 0U;
    case MasterMode::AirToAir:
        return 1U;
    case MasterMode::AirToGround:
        return 2U;
    case MasterMode::Dogfight:
        return 3U;
    }
    return 0U;
}

MfdFormatSelection MakeSelection(const MfdFormat osb14, const MfdFormat osb13, const MfdFormat osb12) noexcept
{
    MfdFormatSelection selection;
    selection.slots = {{osb14, osb13, osb12}};
    return selection;
}

MfdFormat DisplayedFormat(const MfdFormatSelection& selection) noexcept
{
    return selection.activeSlot < kFormatSlotCount ? selection.slots[selection.activeSlot] : MfdFormat::Blank;
}

MfdPage ResolveStoresPage(const MasterMode masterMode, const StoresView view) noexcept
{
    return masterMode == MasterMode::AirToGround && view == StoresView::Weapon ? MfdPage::Ag : MfdPage::Sms;
}
} // namespace

MfdPage ResolveMfdPage(const MfdFormatSelection& selection,
                       const MasterMode masterMode,
                       const AvionicsControls& controls) noexcept
{
    if (selection.menuOpen)
    {
        return MfdPage::Menu;
    }

    switch (DisplayedFormat(selection))
    {
    case MfdFormat::Blank:
        return MfdPage::Blank;
    case MfdFormat::Fcr:
        return masterMode == MasterMode::AirToGround ? MfdPage::GroundMap : MfdPage::Radar;
    case MfdFormat::Sms:
        return ResolveStoresPage(masterMode, controls.storesView);
    case MfdFormat::Hsd:
        return controls.hsdControlOpen ? MfdPage::NavControl : MfdPage::Nav;
    case MfdFormat::Tgp:
        return MfdPage::Tgp;
    case MfdFormat::Wpn:
        return MfdPage::Wpn;
    case MfdFormat::Test:
        return MfdPage::Test;
    case MfdFormat::Dte:
        return MfdPage::Dte;
    }
    return MfdPage::Blank;
}

const char* MfdPageName(const MfdPage page) noexcept
{
    switch (page)
    {
    case MfdPage::Radar:
        return "Radar";
    case MfdPage::Sms:
        return "Sms";
    case MfdPage::Nav:
        return "Nav";
    case MfdPage::Ag:
        return "Ag";
    case MfdPage::Menu:
        return "Menu";
    case MfdPage::GroundMap:
        return "GroundMap";
    case MfdPage::NavControl:
        return "NavControl";
    case MfdPage::Tgp:
        return "Tgp";
    case MfdPage::Wpn:
        return "Wpn";
    case MfdPage::Test:
        return "Test";
    case MfdPage::Dte:
        return "Dte";
    case MfdPage::Blank:
        return "Blank";
    }
    return "Blank";
}

const char* MfdFormatMnemonic(const MfdFormat format) noexcept
{
    switch (format)
    {
    case MfdFormat::Blank:
        return "";
    case MfdFormat::Fcr:
        return "FCR";
    case MfdFormat::Sms:
        return "SMS";
    case MfdFormat::Hsd:
        return "HSD";
    case MfdFormat::Tgp:
        return "TGP";
    case MfdFormat::Wpn:
        return "WPN";
    case MfdFormat::Test:
        return "TEST";
    case MfdFormat::Dte:
        return "DTE";
    }
    return "";
}

int MenuOsbForFormat(const MfdFormat format) noexcept
{
    for (const MenuEntry& entry : kMenuEntries)
    {
        if (entry.format == format)
        {
            return entry.osb;
        }
    }
    return kMenuEntries.front().osb;
}

bool TryGetMenuFormat(const int osbOneBased, MfdFormat& format) noexcept
{
    for (const MenuEntry& entry : kMenuEntries)
    {
        if (entry.osb == osbOneBased)
        {
            format = entry.format;
            return true;
        }
    }
    return false;
}

bool TryGetFormatSlot(const int osbOneBased, std::size_t& slot) noexcept
{
    const int offset = kFirstSlotOsb - osbOneBased;
    if (offset < 0 || offset >= static_cast<int>(kFormatSlotCount))
    {
        return false;
    }
    slot = static_cast<std::size_t>(offset);
    return true;
}

MfdFormatManager::MfdFormatManager() noexcept
{
    Reset();
}

void MfdFormatManager::Reset() noexcept
{
    masterMode_ = MasterMode::AirToAir;
    formats_ = {{
        MakeSelection(MfdFormat::Fcr, MfdFormat::Sms, MfdFormat::Hsd),
        MakeSelection(MfdFormat::Fcr, MfdFormat::Sms, MfdFormat::Hsd),
        MakeSelection(MfdFormat::Fcr, MfdFormat::Sms, MfdFormat::Hsd),
        MakeSelection(MfdFormat::Fcr, MfdFormat::Sms, MfdFormat::Hsd)}};
    oppositeFormats_ = {{
        MakeSelection(MfdFormat::Tgp, MfdFormat::Test, MfdFormat::Dte),
        MakeSelection(MfdFormat::Tgp, MfdFormat::Test, MfdFormat::Dte),
        MakeSelection(MfdFormat::Tgp, MfdFormat::Wpn, MfdFormat::Test),
        MakeSelection(MfdFormat::Tgp, MfdFormat::Test, MfdFormat::Blank)}};
}

void MfdFormatManager::SetMasterMode(const MasterMode mode) noexcept
{
    if (mode == masterMode_)
    {
        return;
    }
    Current().menuOpen = false;
    masterMode_ = mode;
}

bool MfdFormatManager::PressOsb(const int osbOneBased) noexcept
{
    if (osbOneBased == kSwapOsb)
    {
        Swap();
        return true;
    }

    MfdFormatSelection& selection = Current();
    std::size_t slot = 0U;
    if (TryGetFormatSlot(osbOneBased, slot))
    {
        const bool displayedSlot = slot == selection.activeSlot;
        selection.menuOpen = displayedSlot && !selection.menuOpen;
        selection.activeSlot = slot;
        return true;
    }

    if (!selection.menuOpen)
    {
        return false;
    }
    MfdFormat format = MfdFormat::Blank;
    if (TryGetMenuFormat(osbOneBased, format))
    {
        for (MfdFormat& assigned : selection.slots)
        {
            if (assigned == format)
            {
                assigned = MfdFormat::Blank;
            }
        }
        selection.slots[selection.activeSlot] = format;
        selection.menuOpen = false;
    }
    return true;
}

void MfdFormatManager::ShowFormat(const MfdFormat format) noexcept
{
    MfdFormatSelection& selection = Current();
    selection.menuOpen = false;
    for (std::size_t slot = 0; slot < kFormatSlotCount; ++slot)
    {
        if (selection.slots[slot] == format)
        {
            selection.activeSlot = slot;
            return;
        }
    }
    selection.slots[selection.activeSlot] = format;
}

void MfdFormatManager::Swap() noexcept
{
    Current().menuOpen = false;
    std::swap(formats_[ModeIndex(masterMode_)], oppositeFormats_[ModeIndex(masterMode_)]);
}

const MfdFormatSelection& MfdFormatManager::Selection() const noexcept
{
    return formats_[ModeIndex(masterMode_)];
}

MfdFormatSelection& MfdFormatManager::Current() noexcept
{
    return formats_[ModeIndex(masterMode_)];
}
} // namespace lhld
