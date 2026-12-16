/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
/**
 * @file
 * @brief Measurement of the cost of one LatestBatchPublisher submission while the worker is busy.
 *
 * @details Not a test of behaviour: it prints measurements and fails only when it cannot run.
 * Registered with the `local` label, which the `*-ci` test presets exclude. Run it from the build
 * tree, built in Release:
 *
 *     client_api_publisher_benchmark [frame count]
 *
 * The first frame is held in its send, so every later frame merges into the waiting frame: each
 * submission merges 50 dynamic reticle upserts into a waiting frame of the same 50 reticles. The
 * figure is the shortest mean over five runs, wall-clock time on the submitting thread, which does
 * nothing else meanwhile. One run per addressing: the analysis of addressings depends on it.
 */

#include "mfd/client/LatestBatchPublisher.h"

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <vector>

namespace
{
constexpr std::size_t kReticleCount = 50U;
constexpr int kRuns = 5;

/** @brief Send function that holds the first send until released, and accepts every batch. */
class HeldTransport
{
public:
    bool Send(const mfd::CommandBatch&)
    {
        std::unique_lock<std::mutex> lock(mutex_);
        ++sends_;
        condition_.notify_all();
        condition_.wait(lock, [this]() { return released_; });
        return true;
    }

    void WaitUntilFirstSend()
    {
        std::unique_lock<std::mutex> lock(mutex_);
        condition_.wait(lock, [this]() { return sends_ > 0; });
    }

    void Release()
    {
        std::lock_guard<std::mutex> lock(mutex_);
        released_ = true;
        condition_.notify_all();
    }

private:
    std::mutex mutex_;
    std::condition_variable condition_;
    int sends_ = 0;
    bool released_ = false;
};

/** @brief How the frames address their dynamic reticles. */
enum class Addressing
{
    /** @brief Page name and reticle name, as a hand-written client may. */
    Named,
    /** @brief Page name, page id, reticle name and runtime id, as the generated UI does. */
    Generated,
    /** @brief Page name and runtime id. */
    RuntimeIdOnly,
    /** @brief The generated addressing, and one reticle on a page given by id only. */
    MixedShapes
};

const char* AddressingName(const Addressing addressing)
{
    switch (addressing)
    {
    case Addressing::Named:
        return "page name + name";
    case Addressing::Generated:
        return "generated (page, page id, name, runtime id)";
    case Addressing::RuntimeIdOnly:
        return "page name + runtime id";
    case Addressing::MixedShapes:
        return "generated + one name on a page id";
    }
    return "unknown";
}

mfd::DynamicReticleHandle TargetOf(const Addressing addressing, const std::size_t index)
{
    const mfd::RuntimeDynamicId runtimeId = (mfd::RuntimeDynamicId {1} << 63U) | (index + 1U);
    const std::string name = "track_" + std::to_string(index);
    switch (addressing)
    {
    case Addressing::Named:
        return mfd::DynamicReticleHandle {"Radar", name, 0U, 0U};
    case Addressing::Generated:
        return mfd::DynamicReticleHandle {"Radar", name, 12U, runtimeId};
    case Addressing::RuntimeIdOnly:
        return mfd::DynamicReticleHandle {"Radar", {}, 0U, runtimeId};
    case Addressing::MixedShapes:
        return index == 0U ? mfd::DynamicReticleHandle {{}, name, 12U, 0U}
                           : mfd::DynamicReticleHandle {"Radar", name, 12U, runtimeId};
    }
    return {};
}

mfd::CommandBatch MakeFrame(const Addressing addressing, const std::size_t frame)
{
    mfd::CommandBatch batch;
    batch.mappingHash = "benchmark";
    for (std::size_t index = 0U; index < kReticleCount; ++index)
    {
        mfd::UpsertDynamicReticleCommand upsert;
        upsert.target = TargetOf(addressing, index);
        upsert.templateId = "track";
        upsert.templateTransportId = 55U;
        upsert.patch.position = mfd::Vec2 {0.0001f * static_cast<float>(frame), 0.0f};
        batch.commands.emplace_back(std::move(upsert));
    }
    return batch;
}

/** @brief Mean cost of one submission, in microseconds, over @p frameCount frames. */
double MeasureSubmissions(const Addressing addressing, const std::size_t frameCount)
{
    HeldTransport transport;
    mfd::client::LatestBatchPublisher publisher([&transport](const mfd::CommandBatch& batch)
                                                { return transport.Send(batch); });
    publisher.SubmitLatest(MakeFrame(addressing, 0U));
    transport.WaitUntilFirstSend();
    std::vector<mfd::CommandBatch> frames;
    frames.reserve(frameCount);
    for (std::size_t frame = 1U; frame <= frameCount; ++frame)
    {
        frames.push_back(MakeFrame(addressing, frame));
    }
    const auto start = std::chrono::steady_clock::now();
    for (mfd::CommandBatch& frame : frames)
    {
        publisher.SubmitLatest(std::move(frame));
    }
    const std::chrono::duration<double, std::micro> elapsed = std::chrono::steady_clock::now() - start;
    transport.Release();
    publisher.Stop();
    return elapsed.count() / static_cast<double>(frameCount);
}
} // namespace

int main(int argc, char** argv)
{
    const long requested = argc > 1 ? std::strtol(argv[1], nullptr, 10) : 0L;
    const std::size_t frameCount = requested > 0 ? static_cast<std::size_t>(requested) : 2000U;
    std::printf("%-46s %s\n", "addressing", "us per submission (50 reticles waiting)");
    for (const Addressing addressing :
         {Addressing::Named, Addressing::Generated, Addressing::RuntimeIdOnly, Addressing::MixedShapes})
    {
        double shortest = 0.0;
        for (int run = 0; run < kRuns; ++run)
        {
            const double mean = MeasureSubmissions(addressing, frameCount);
            shortest = run == 0 ? mean : (mean < shortest ? mean : shortest);
        }
        std::printf("%-46s %8.1f\n", AddressingName(addressing), shortest);
    }
    return 0;
}
