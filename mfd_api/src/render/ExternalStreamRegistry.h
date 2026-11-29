#pragma once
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
 * @note When more than four stream ids are authored, the endpoints go first to visible streams with a
 *       single consumer, then to visible duplicates, then to hidden streams. Inside one priority the
 *       observation order decides, so the selection is deterministic and stable across frames.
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
    struct Entry
    {
        std::string id;
        std::unique_ptr<stream::StreamReceiver> receiver;
        StreamPlayback playback = StreamPlayback::Play;
        std::uint64_t stopRevision = 0;
        std::size_t references = 0;
        bool visible = false;
    };
    static constexpr std::size_t kActiveStreamLimit = 4;
    static constexpr std::size_t kObservedStreamCapacity = 2 * kActiveStreamLimit;
    /** @brief Returns a hidden entry already observed this frame, preferring one without endpoint. */
    std::vector<Entry>::iterator FindReplaceableHiddenEntry();
    /** @brief Endpoint priority: 0 visible single consumer, 1 visible duplicate, 2 hidden. */
    static int SelectionRank(const Entry& entry) noexcept;
    std::string instance_;
    std::vector<Entry> entries_;
    std::vector<ExternalStreamFeedback> feedback_;
    bool limitReported_ = false;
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
