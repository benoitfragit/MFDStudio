/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
#include "internal/application/EditorApplicationAuthoringSupport.h"

namespace editor::app
{
namespace
{
void SetGlyphStroke(mfd::Primitive& primitive, const bool enabled, const float thickness)
{
    if (auto* text = std::get_if<mfd::TextGeometry>(&primitive.geometry))
    {
        text->useStrokeThickness = enabled;
        primitive.style.thickness = thickness;
    }
    else if (auto* clock = std::get_if<mfd::TimeGeometry>(&primitive.geometry))
    {
        clock->useStrokeThickness = enabled;
        primitive.style.thickness = thickness;
    }
}

/** @brief Finds the materialized copy of one template primitive inside a page or strobe instance. */
mfd::Primitive* FindInstancePrimitive(mfd::ReticleGroup& instance, const mfd::ReticleGroup& source,
                                      const std::size_t index)
{
    if (instance.sourceTemplateId != source.id)
    {
        return nullptr;
    }
    const auto& authored = source.primitives[index];
    // Unnamed elements have only their position in the template as an identity.
    auto* target = index < instance.primitives.size() ? &instance.primitives[index] : nullptr;
    if (!authored.id.empty() && (target == nullptr || target->id != authored.id))
    {
        target = mfd::FindPrimitive(instance, authored.id);
    }
    return target != nullptr && target->id == authored.id && target->type == authored.type ? target : nullptr;
}

void UpdateInstance(mfd::ReticleGroup& instance, const mfd::ReticleGroup& source,
                    const std::size_t index, const bool enabled, const float thickness)
{
    if (mfd::Primitive* target = FindInstancePrimitive(instance, source, index))
    {
        SetGlyphStroke(*target, enabled, thickness);
    }
}

void SetTextDecoration(mfd::Primitive& primitive, const mfd::TextDecoration& decoration)
{
    if (auto* text = std::get_if<mfd::TextGeometry>(&primitive.geometry))
    {
        text->decoration = decoration;
    }
}

void UpdateInstanceDecoration(mfd::ReticleGroup& instance, const mfd::ReticleGroup& source,
                              const std::size_t index, const mfd::TextDecoration& decoration)
{
    if (mfd::Primitive* target = FindInstancePrimitive(instance, source, index))
    {
        SetTextDecoration(*target, decoration);
    }
}
} // namespace

void ApplyTemplateGlyphStroke(mfd::MfdDocument& document, mfd::ReticleGroup& source,
                             const std::size_t primitiveIndex, const bool enabled, const float thickness)
{
    SetGlyphStroke(source.primitives.at(primitiveIndex), enabled, thickness);
    for (auto& page : document.pages)
    {
        for (auto& instance : page.staticReticles)
        {
            UpdateInstance(instance, source, primitiveIndex, enabled, thickness);
        }
        for (auto& strobe : page.strobes)
        {
            UpdateInstance(strobe.reticle, source, primitiveIndex, enabled, thickness);
        }
    }
}

void ApplyTemplateTextDecoration(mfd::MfdDocument& document, mfd::ReticleGroup& source,
                                 const std::size_t primitiveIndex, const mfd::TextDecoration& decoration)
{
    SetTextDecoration(source.primitives.at(primitiveIndex), decoration);
    for (auto& page : document.pages)
    {
        for (auto& instance : page.staticReticles)
        {
            UpdateInstanceDecoration(instance, source, primitiveIndex, decoration);
        }
        for (auto& strobe : page.strobes)
        {
            UpdateInstanceDecoration(strobe.reticle, source, primitiveIndex, decoration);
        }
    }
}
} // namespace editor::app
