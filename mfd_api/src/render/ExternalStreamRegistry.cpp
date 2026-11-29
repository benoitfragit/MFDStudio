#include "ExternalStreamRegistry.h"
#include <algorithm>
#include <rlgl.h>

namespace mfd
{
ExternalStreamRegistry::ExternalStreamRegistry() : instance_(stream::NewStreamInstance())
{ entries_.reserve(kObservedStreamCapacity); feedback_.reserve(kActiveStreamLimit); }
void ExternalStreamRegistry::Clear() { entries_.clear(); feedback_.clear(); }
void ExternalStreamRegistry::BeginFrame()
{
    for (Entry& entry : entries_) { entry.references = 0; entry.visible = false; }
}
void ExternalStreamRegistry::Observe(const ReticleGroup& reticle, const bool visible)
{
    for (const Primitive& primitive : reticle.primitives)
    {
        const auto* geometry = std::get_if<ExternalStreamGeometry>(&primitive.geometry);
        if (!geometry) continue;
        const bool primitiveVisible = visible && primitive.style.visible;
        auto position = std::find_if(entries_.begin(), entries_.end(), [geometry](const Entry& entry)
                                    { return entry.id == geometry->streamId; });
        if (position == entries_.end())
        {
            // Four old entries may coexist with four newly observed IDs until Update retires them.
            if (entries_.size() == kObservedStreamCapacity)
            {
                if (!limitReported_) TraceLog(LOG_WARNING, "External stream limit (4) reached");
                limitReported_ = true;
                position = primitiveVisible ? FindReplaceableHiddenEntry() : entries_.end();
                if (position == entries_.end()) continue;
                *position = Entry {};
            }
            else
            {
                entries_.emplace_back();
                position = entries_.end() - 1;
            }
            position->id = geometry->streamId;
        }
        ++position->references;
        position->visible = primitiveVisible;
        position->playback = geometry->playback;
        position->stopRevision = geometry->stopRevision;
    }
}
auto ExternalStreamRegistry::FindReplaceableHiddenEntry() -> std::vector<Entry>::iterator
{
    // Entries not observed yet this frame may still turn out visible, so they are never candidates.
    auto candidate = entries_.end();
    for (auto entry = entries_.begin(); entry != entries_.end(); ++entry)
    {
        if (entry->references == 0 || entry->visible) continue;
        if (!entry->receiver) return entry;
        if (candidate == entries_.end()) candidate = entry;
    }
    return candidate;
}
int ExternalStreamRegistry::SelectionRank(const Entry& entry) noexcept
{
    if (!entry.visible) return 2;
    return entry.references == 1 ? 0 : 1;
}
void ExternalStreamRegistry::Update()
{
    feedback_.clear();
    entries_.erase(std::remove_if(entries_.begin(), entries_.end(), [](const Entry& entry)
                                  { return entry.references == 0; }), entries_.end());
    if (entries_.size() > kActiveStreamLimit)
    {
        if (!limitReported_) TraceLog(LOG_WARNING, "External stream limit (4) reached; additional streams use their replacement color");
        limitReported_ = true;
        // Drawable streams keep the four endpoints; ties keep observation order, so receivers are not churned.
        std::stable_sort(entries_.begin(), entries_.end(), [](const Entry& lhs, const Entry& rhs)
                         { return SelectionRank(lhs) < SelectionRank(rhs); });
        entries_.resize(kActiveStreamLimit);
    }
    else if (entries_.size() < kActiveStreamLimit) limitReported_ = false;
    for (Entry& entry : entries_)
    {
        if (!entry.receiver)
        {
            entry.receiver = std::make_unique<stream::StreamReceiver>(instance_, entry.id);
            TraceLog(LOG_INFO, "External stream: instance=%s stream=%s", instance_.c_str(), entry.id.c_str());
        }
        entry.receiver->Update(entry.playback, entry.stopRevision, entry.visible && entry.references == 1);
        ExternalStreamFeedback feedback;
        feedback.streamId = entry.id; feedback.instance = instance_; feedback.status = entry.receiver->Status();
        if (entry.references > 1)
        {
            feedback.status.result = StreamResult::Error;
            feedback.status.hasImage = false;
            feedback.status.diagnostic = "Duplicate streamId: one consumer per stream required";
        }
        feedback_.push_back(std::move(feedback));
    }
}
void ExternalStreamRegistry::EndFrame()
{
    const bool hasDrawnStream = std::any_of(entries_.begin(), entries_.end(), [](const Entry& entry)
    {
        return entry.visible && entry.references == 1U && entry.receiver != nullptr &&
               entry.receiver->Texture() != 0U;
    });
    if (!hasDrawnStream) return;

    rlDrawRenderBatchActive();
    for (Entry& entry : entries_)
        if (entry.visible && entry.references == 1U) entry.receiver->EndFrame();
}
Texture2D ExternalStreamRegistry::Resolve(const ExternalStreamGeometry& geometry) const
{
    for (const Entry& entry : entries_)
        if (entry.id == geometry.streamId && entry.references == 1)
            return Texture2D {entry.receiver->Texture(), static_cast<int>(entry.receiver->Width()),
                              static_cast<int>(entry.receiver->Height()), 1, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8};
    return {};
}
ExternalStreamFrame::ExternalStreamFrame(ExternalStreamRegistry& registry,
                                       const std::vector<ReticleRenderView>& reticles, const bool visible,
                                       const std::vector<ReticleGroup>* widgetVisuals)
    : registry_(registry)
{
    registry_.BeginFrame();
    for (const auto& reticle : reticles)
        if (reticle.group) registry_.Observe(*reticle.group, visible && reticle.visible);
    if (widgetVisuals) for (const auto& visual : *widgetVisuals) registry_.Observe(visual, visible && visual.visible);
    registry_.Update();
}
ExternalStreamFrame::~ExternalStreamFrame() { registry_.EndFrame(); }
} // namespace mfd
