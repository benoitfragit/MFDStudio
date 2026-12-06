#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>
#include <raylib.h>
#include "mfd/control/WindowFeedback.h"
#include "mfd/model/Reticle.h"
#include "mfd/runtime/SceneRegistry.h"
#include "mfd/stream/StreamReceiver.h"

namespace mfd
{
/**
 * @brief Renderer-owned resources: four active endpoints, 128 MiB per linked native library.
 * @note Observation and endpoints are separate. Every reference met between BeginFrame and Update
 *       is counted in a per-frame table that owns no resource and never forgets an id, so the
 *       consumer count and the visibility of a stream do not depend on the traversal order. Update
 *       then hands the endpoints out and is the only place where receivers are created or retired.
 * @note When more than four stream ids are observed, the endpoints go first to visible streams with a
 *       single consumer, then to visible duplicates, then to hidden streams. Inside one priority a
 *       stream that already owns an endpoint wins, then the first observation decides, so the
 *       selection is deterministic and identical frames never recreate a receiver.
 * @note The table tracks kObservedStreamCapacity ids per frame. Ids met after it is full are ignored
 *       for that frame and draw their replacement color: a stream is never given an endpoint on a
 *       reference count that could not be completed.
 */
class ExternalStreamRegistry
{
public:
    ExternalStreamRegistry();
    void Clear();
    void BeginFrame();
    void Observe(const ReticleGroup& reticle, bool visible);
    void Update();
    void EndFrame();
    Texture2D Resolve(const ExternalStreamGeometry& geometry) const;
    const std::vector<ExternalStreamFeedback>& Feedback() const noexcept { return feedback_; }
    const std::string& Instance() const noexcept { return instance_; }
private:
    static constexpr std::size_t kActiveStreamLimit = 4;
    static constexpr std::size_t kObservedStreamCapacity = 16 * kActiveStreamLimit;
    static constexpr std::size_t kNotObserved = kObservedStreamCapacity;
    static constexpr std::size_t kNoEndpoint = kActiveStreamLimit;
    static constexpr int kAnyRank = -1;
    /** @brief What one frame says about one stream id; owns no GPU resource. */
    struct Observation
    {
        std::string id;
        StreamPlayback playback = StreamPlayback::Play;
        std::uint64_t stopRevision = 0;
        std::size_t references = 0;
        /** @brief Index in entries_ of the endpoint owned by this id, or kNoEndpoint. */
        std::size_t endpoint = kNoEndpoint;
        bool visible = false;
    };
    /** @brief One active endpoint and the frame state its receiver was last updated with. */
    struct Entry
    {
        std::string id;
        std::unique_ptr<stream::StreamReceiver> receiver;
        StreamPlayback playback = StreamPlayback::Play;
        std::uint64_t stopRevision = 0;
        std::size_t references = 0;
        /** @brief Slot of observations_ tracking this id in the current frame, or kNotObserved. */
        std::size_t observation = kNotObserved;
        bool visible = false;
    };
    using Selection = std::array<std::size_t, kActiveStreamLimit>;
    /** @brief Searches the table for the slot tracking @p streamId this frame; kNotObserved when absent. */
    std::size_t FindObservation(const std::string& streamId) const noexcept;
    /** @brief Returns the slot tracking @p streamId, claiming a free one if needed; kNotObserved when full. */
    std::size_t TrackObservation(const std::string& streamId);
    /** @brief Endpoint priority: 0 visible single consumer, 1 visible duplicate, 2 hidden. */
    static int SelectionRank(const Observation& observation) noexcept;
    static bool HasRank(const Observation& observation, int rank) noexcept;
    /** @brief Appends to @p selection, up to the endpoint limit, the observation slots of priority @p rank. */
    void AppendCandidates(int rank, Selection& selection, std::size_t& count) const noexcept;
    /** @brief Fills @p selection with the observation slots that get an endpoint; returns their count. */
    std::size_t SelectEndpoints(Selection& selection) const noexcept;
    /** @brief Tells whether entries_ already holds exactly the streams of @p selection, in the same order. */
    bool KeepsEndpoints(const Selection& selection, std::size_t count) const noexcept;
    /** @brief Retires the endpoints left out of @p selection and orders entries_ like it. */
    void AssignEndpoints(const Selection& selection, std::size_t count);
    std::string instance_;
    /** @brief Slots reused every frame so that tracking an id does not allocate; the first observedCount_ are live. */
    std::vector<Observation> observations_;
    std::size_t observedCount_ = 0;
    std::vector<Entry> entries_;
    std::vector<ExternalStreamFeedback> feedback_;
    bool limitReported_ = false;
    bool observationOverflowed_ = false;
    bool observationOverflowReported_ = false;
};
/** @brief Flushes draw batches before recording GPU fences, including early host returns. */
class ExternalStreamFrame
{
public:
    ExternalStreamFrame(ExternalStreamRegistry& registry, const std::vector<ReticleRenderView>& reticles,
                        bool visible = true, const std::vector<ReticleGroup>* widgetVisuals = nullptr);
    ~ExternalStreamFrame();
    ExternalStreamFrame(const ExternalStreamFrame&) = delete;
    ExternalStreamFrame& operator=(const ExternalStreamFrame&) = delete;
private:
    ExternalStreamRegistry& registry_;
};
} // namespace mfd
