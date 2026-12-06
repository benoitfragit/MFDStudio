#include "ExternalStreamRegistry.h"
#include <algorithm>
#include <rlgl.h>

namespace mfd
{
ExternalStreamRegistry::ExternalStreamRegistry() : instance_(stream::NewStreamInstance())
{
    observations_.resize(kObservedStreamCapacity);
    entries_.reserve(kActiveStreamLimit);
    feedback_.reserve(kActiveStreamLimit);
}
void ExternalStreamRegistry::Clear() { entries_.clear(); feedback_.clear(); observedCount_ = 0; }
void ExternalStreamRegistry::BeginFrame()
{
    observedCount_ = 0;
    observationOverflowed_ = false;
    // Until Update runs, no endpoint may be drawn from the counts of the previous frame.
    for (Entry& entry : entries_) { entry.observation = kNotObserved; entry.references = 0; entry.visible = false; }
}
std::size_t ExternalStreamRegistry::FindObservation(const std::string& streamId) const noexcept
{
    for (std::size_t index = 0; index < observedCount_; ++index)
        if (observations_[index].id == streamId) return index;
    return kNotObserved;
}
std::size_t ExternalStreamRegistry::TrackObservation(const std::string& streamId)
{
    // An id that owns an endpoint is resolved through it, so the steady state scans four entries
    // at most; only the other ids search the table.
    const auto owner = std::find_if(entries_.begin(), entries_.end(), [&streamId](const Entry& entry)
                                    { return entry.id == streamId; });
    if (owner != entries_.end() && owner->observation != kNotObserved) return owner->observation;
    if (owner == entries_.end())
    {
        const std::size_t tracked = FindObservation(streamId);
        if (tracked != kNotObserved) return tracked;
    }
    if (observedCount_ == kObservedStreamCapacity) return kNotObserved;

    Observation& observation = observations_[observedCount_];
    observation.id.assign(streamId);
    observation.references = 0;
    observation.visible = false;
    observation.endpoint = kNoEndpoint;
    if (owner != entries_.end())
    {
        observation.endpoint = static_cast<std::size_t>(owner - entries_.begin());
        owner->observation = observedCount_;
    }
    return observedCount_++;
}
void ExternalStreamRegistry::Observe(const ReticleGroup& reticle, const bool visible)
{
    for (const Primitive& primitive : reticle.primitives)
    {
        const auto* geometry = std::get_if<ExternalStreamGeometry>(&primitive.geometry);
        if (!geometry) continue;
        const std::size_t tracked = TrackObservation(geometry->streamId);
        if (tracked == kNotObserved)
        {
            // Never make room by forgetting an id: its later references would restart from zero
            // and a duplicated stream could pass for a single consumer.
            observationOverflowed_ = true;
            continue;
        }
        Observation& observation = observations_[tracked];
        ++observation.references;
        observation.visible = observation.visible || (visible && primitive.style.visible);
        observation.playback = geometry->playback;
        observation.stopRevision = geometry->stopRevision;
    }
}
int ExternalStreamRegistry::SelectionRank(const Observation& observation) noexcept
{
    if (!observation.visible) return 2;
    return observation.references == 1 ? 0 : 1;
}
bool ExternalStreamRegistry::HasRank(const Observation& observation, const int rank) noexcept
{
    return rank == kAnyRank || SelectionRank(observation) == rank;
}
void ExternalStreamRegistry::AppendCandidates(const int rank, Selection& selection, std::size_t& count) const noexcept
{
    // Streams that already own an endpoint come first, in endpoint order, so receivers are not churned.
    for (const Entry& entry : entries_)
    {
        if (count == kActiveStreamLimit) return;
        if (entry.observation != kNotObserved && HasRank(observations_[entry.observation], rank))
            selection[count++] = entry.observation;
    }
    // Then the other ids, in first-observation order.
    for (std::size_t index = 0; index < observedCount_ && count < kActiveStreamLimit; ++index)
    {
        if (observations_[index].endpoint == kNoEndpoint && HasRank(observations_[index], rank))
            selection[count++] = index;
    }
}
std::size_t ExternalStreamRegistry::SelectEndpoints(Selection& selection) const noexcept
{
    constexpr int kRankCount = 3;
    std::size_t count = 0;
    if (observedCount_ <= kActiveStreamLimit)
    {
        // Every observed stream fits: endpoints keep their order whatever their priority.
        AppendCandidates(kAnyRank, selection, count);
        return count;
    }
    for (int rank = 0; rank < kRankCount && count < kActiveStreamLimit; ++rank)
        AppendCandidates(rank, selection, count);
    return count;
}
bool ExternalStreamRegistry::KeepsEndpoints(const Selection& selection, const std::size_t count) const noexcept
{
    if (count != entries_.size()) return false;
    for (std::size_t index = 0; index < count; ++index)
        if (observations_[selection[index]].endpoint != index) return false;
    return true;
}
void ExternalStreamRegistry::AssignEndpoints(const Selection& selection, const std::size_t count)
{
    // Endpoints follow the selection order. Moving the kept ones out first leaves in entries_ only
    // the streams that vanished or lost their endpoint: clearing it is the single place where
    // receivers are destroyed.
    std::array<Entry, kActiveStreamLimit> assigned;
    for (std::size_t index = 0; index < count; ++index)
    {
        const Observation& observation = observations_[selection[index]];
        if (observation.endpoint != kNoEndpoint) assigned[index] = std::move(entries_[observation.endpoint]);
        else assigned[index].id = observation.id;
    }
    entries_.clear();
    for (std::size_t index = 0; index < count; ++index) entries_.push_back(std::move(assigned[index]));
}
void ExternalStreamRegistry::Update()
{
    feedback_.clear();
    if (observationOverflowed_ && !observationOverflowReported_)
        TraceLog(LOG_WARNING, "External stream observation limit (%d ids per frame) reached; further ids are ignored",
                 static_cast<int>(kObservedStreamCapacity));
    observationOverflowReported_ = observationOverflowed_;
    if (observedCount_ > kActiveStreamLimit)
    {
        if (!limitReported_) TraceLog(LOG_WARNING, "External stream limit (4) reached; additional streams use their replacement color");
        limitReported_ = true;
    }
    else if (observedCount_ < kActiveStreamLimit) limitReported_ = false;

    Selection selection {};
    const std::size_t selectedCount = SelectEndpoints(selection);
    // Steady state: the same streams keep the same endpoints and nothing is moved.
    if (!KeepsEndpoints(selection, selectedCount)) AssignEndpoints(selection, selectedCount);
    for (std::size_t index = 0; index < selectedCount; ++index)
    {
        Observation& observation = observations_[selection[index]];
        Entry& entry = entries_[index];
        // Keep both links valid after a reassignment, should Update run again before BeginFrame.
        observation.endpoint = index;
        entry.observation = selection[index];
        entry.playback = observation.playback;
        entry.stopRevision = observation.stopRevision;
        entry.references = observation.references;
        entry.visible = observation.visible;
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
