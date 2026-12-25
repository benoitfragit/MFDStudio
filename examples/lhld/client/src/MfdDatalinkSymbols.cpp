/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
/**
 * @file
 * @brief Implementation of the datalink symbols.
 */

#include "MfdDatalinkSymbols.h"

namespace lhld
{
void MfdDatalinkSymbols::Reset() noexcept
{
    friendly_.fill(nullptr);
    wingman_.fill(nullptr);
    unknown_.fill(nullptr);
    hostile_.fill(nullptr);
}

mfd::ColorRgba MfdDatalinkSymbols::SymbolColor(const DatalinkIdentity identity) noexcept
{
    switch (identity)
    {
    case DatalinkIdentity::Friendly:
        return mfd::ColorRgba {0, 255, 102, 255};
    case DatalinkIdentity::Wingman:
        return mfd::ColorRgba {0, 216, 240, 255};
    case DatalinkIdentity::Unknown:
        return mfd::ColorRgba {255, 232, 0, 255};
    case DatalinkIdentity::Hostile:
        return mfd::ColorRgba {255, 74, 74, 255};
    }
    return mfd::ColorRgba {255, 232, 0, 255};
}
} // namespace lhld
