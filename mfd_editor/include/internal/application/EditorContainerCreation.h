/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
#pragma once

/**
 * @file
 * @brief Editor-only catalogue of the container kinds offered when a container is created.
 */

#include <array>

#include "mfd/apilevel1/ContainerTypes.h"

namespace editor::app
{
/** @brief One container kind as presented to the author before the container exists. */
struct ContainerTypeChoice
{
    /** @brief Layout kind passed unchanged to the container model. */
    mfd::api1::ContainerType type = mfd::api1::ContainerType::Canvas;
    /** @brief Short author-facing name. */
    const char* label = "";
    /** @brief One sentence telling how children are placed. */
    const char* description = "";
};

/**
 * @brief Returns the container kinds in the order shown by every creation menu.
 * @return One entry per `mfd::api1::ContainerType` value, each with a label and a description.
 */
[[nodiscard]] inline const std::array<ContainerTypeChoice, 4>& ContainerTypeChoices() noexcept
{
    static constexpr std::array<ContainerTypeChoice, 4> kChoices {{
        {mfd::api1::ContainerType::Canvas, "Canvas", "Children keep the position you give them."},
        {mfd::api1::ContainerType::Linear, "Horizontal / vertical layout",
         "Children are placed one after another in a row or a column."},
        {mfd::api1::ContainerType::Grid, "Grid", "Children are placed in rows and columns."},
        {mfd::api1::ContainerType::Overlay, "Overlay", "Children are stacked on top of each other."}}};
    return kChoices;
}
} // namespace editor::app
