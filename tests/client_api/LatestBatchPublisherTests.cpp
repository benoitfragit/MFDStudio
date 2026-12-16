/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
/**
 * @file
 * @brief GoogleTest coverage for LatestBatchPublisherTests.
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <atomic>
#include <cctype>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "GeneratedUiFixture.h"
#include "mfd/client/Animation.h"
#include "mfd/client/LatestBatchPublisher.h"
#include "mfd/control/CommandClient.h"
#include "mfd/control/CommandProcessor.h"
#include "mfd/control/internal/CommandWorkBudget.h"
#include "mfd/ipc/ExchangeChannel.h"
#include "mfd/model/PageDefinition.h"
#include "mfd/model/PageName.h"
#include "mfd/runtime/GeneratedTransportMap.h"
#include "mfd/runtime/SceneRegistry.h"

namespace
{
mfd::CommandBatch MakeBatch(const std::uint32_t sequence)
{
    mfd::CommandBatch batch;
    batch.sequence = sequence;
    return batch;
}

template <typename CommandType>
bool ContainsCommandType(const mfd::CommandBatch& batch)
{
    for (const mfd::UserCommand& command : batch.commands)
    {
        if (std::holds_alternative<CommandType>(command))
        {
            return true;
        }
    }

    return false;
}

const mfd::UpdateReticleCommand* FindStaticReticleUpdate(const mfd::CommandBatch& batch,
                                                         const std::string& page,
                                                         const std::string& reticle)
{
    for (const mfd::UserCommand& command : batch.commands)
    {
        const auto* update = std::get_if<mfd::UpdateReticleCommand>(&command);
        if (update != nullptr && update->target.page == page && update->target.reticle == reticle)
        {
            return update;
        }
    }

    return nullptr;
}

std::size_t CountStaticReticleUpdates(const mfd::CommandBatch& batch,
                                      const std::string& page,
                                      const std::string& reticle)
{
    std::size_t count = 0;
    for (const mfd::UserCommand& command : batch.commands)
    {
        const auto* update = std::get_if<mfd::UpdateReticleCommand>(&command);
        if (update != nullptr && update->target.page == page && update->target.reticle == reticle)
        {
            ++count;
        }
    }

    return count;
}

constexpr mfd::TransportId kTrackLabelPrimitiveId = 7U;

/** @brief Builds an empty upsert of the dynamic reticle `HUD/track1` created from the `track` template. */
mfd::UpsertDynamicReticleCommand MakeTrackUpsert()
{
    mfd::UpsertDynamicReticleCommand upsert;
    upsert.target = {"HUD", "track1"};
    upsert.templateId = "track";
    return upsert;
}

/** @brief Builds a bulk upsert of the `track` template on page `HUD` with one empty state per runtime id. */
mfd::UpsertDynamicReticlesCommand MakeTrackBulkUpsert(const std::vector<mfd::RuntimeDynamicId>& runtimeIds)
{
    mfd::UpsertDynamicReticlesCommand bulk;
    bulk.page = "HUD";
    bulk.templateId = "track";
    bulk.reticles.reserve(runtimeIds.size());
    for (const mfd::RuntimeDynamicId runtimeId : runtimeIds)
    {
        mfd::DynamicReticleState state;
        state.runtimeReticleId = runtimeId;
        bulk.reticles.push_back(std::move(state));
    }

    return bulk;
}

/** @brief Wraps one command into a batch carrying the given sequence. */
mfd::CommandBatch MakeBatchOf(const std::uint32_t sequence, mfd::UserCommand command)
{
    mfd::CommandBatch batch = MakeBatch(sequence);
    batch.commands.push_back(std::move(command));
    return batch;
}

/** @brief Lists the patch of every dynamic upsert of a batch in command order, bulk entries expanded. */
std::vector<mfd::ReticlePatch> ListDynamicUpsertPatches(const mfd::CommandBatch& batch)
{
    std::vector<mfd::ReticlePatch> patches;
    for (const mfd::UserCommand& command : batch.commands)
    {
        if (const auto* single = std::get_if<mfd::UpsertDynamicReticleCommand>(&command))
        {
            patches.push_back(single->patch);
        }
        if (const auto* bulk = std::get_if<mfd::UpsertDynamicReticlesCommand>(&command))
        {
            for (const mfd::DynamicReticleState& state : bulk->reticles)
            {
                patches.push_back(state.patch);
            }
        }
    }

    return patches;
}

/** @brief Returns the patch a bulk upsert of the batch carries for one runtime id, or nullptr. */
const mfd::ReticlePatch* FindBulkDynamicPatch(const mfd::CommandBatch& batch, const mfd::RuntimeDynamicId runtimeId)
{
    for (const mfd::UserCommand& command : batch.commands)
    {
        const auto* bulk = std::get_if<mfd::UpsertDynamicReticlesCommand>(&command);
        if (bulk == nullptr)
        {
            continue;
        }

        for (const mfd::DynamicReticleState& state : bulk->reticles)
        {
            if (state.runtimeReticleId == runtimeId)
            {
                return &state.patch;
            }
        }
    }

    return nullptr;
}

/** @brief Tells whether the label primitive of the patch, addressed by generated id, is crossed. */
bool HasCrossedTrackLabel(const mfd::ReticlePatch& patch)
{
    const auto label = patch.primitivePatchesById.find(kTrackLabelPrimitiveId);
    return label != patch.primitivePatchesById.end() &&
           label->second.textDecoration.crossed == std::optional<bool> {true};
}

// Guards a held send, or a wait for the worker, against a test that never releases or reaches
// it: expiry fails the test, it never releases anything on its own and is never a timing
// assertion. Long enough for the slowest Debug build (MSVC Debug runs these tests about 30 times
// slower than GCC Debug).
constexpr auto kHeldSendGuard = std::chrono::seconds {120};

/**
 * @brief Send callback double that can keep the worker inside its first send.
 *
 * Every offered batch is recorded. The first send blocks until ReleaseFirstSend() and then
 * reports the configured result; later sends succeed at once.
 */
class HeldFirstSendTransport
{
public:
    explicit HeldFirstSendTransport(const bool firstSendSucceeds) : firstSendSucceeds_(firstSendSucceeds) {}

    bool Send(const mfd::CommandBatch& batch)
    {
        std::unique_lock lock(mutex_);
        offered_.push_back(batch);
        if (offered_.size() > 1U)
        {
            return true;
        }

        condition_.notify_all();
        if (!condition_.wait_for(lock, kHeldSendGuard, [this]() { return released_; }))
        {
            ADD_FAILURE() << "the held first send was never released";
            return false;
        }
        return firstSendSucceeds_;
    }

    bool WaitUntilFirstSendStarted()
    {
        std::unique_lock lock(mutex_);
        return condition_.wait_for(lock, kHeldSendGuard, [this]() { return !offered_.empty(); });
    }

    void ReleaseFirstSend()
    {
        {
            std::lock_guard lock(mutex_);
            released_ = true;
        }
        condition_.notify_all();
    }

    std::vector<mfd::CommandBatch> Offered()
    {
        std::lock_guard lock(mutex_);
        return offered_;
    }

private:
    std::mutex mutex_;
    std::condition_variable condition_;
    const bool firstSendSucceeds_;
    bool released_ = false;
    std::vector<mfd::CommandBatch> offered_;
};

/** @brief Lists the commands of one type found in a batch, in batch order. */
template <typename CommandType>
std::vector<CommandType> ListCommands(const mfd::CommandBatch& batch)
{
    std::vector<CommandType> commands;
    for (const mfd::UserCommand& command : batch.commands)
    {
        if (const auto* typed = std::get_if<CommandType>(&command))
        {
            commands.push_back(*typed);
        }
    }

    return commands;
}

/** @brief Writes the label text of a patch through its authored name or through its generated id. */
void WriteLabelText(mfd::ReticlePatch& patch, const bool byName, std::string text)
{
    if (byName)
    {
        patch.primitivePatches["label"].text = std::move(text);
        return;
    }

    patch.primitivePatchesById[kTrackLabelPrimitiveId].text = std::move(text);
}

/**
 * @brief Lists, in command order, the label texts a batch writes on static reticles, each prefixed
 * by the addressing used (`name:` or `id:`). The order is the one the runtime applies.
 */
std::vector<std::string> ListStaticLabelWrites(const mfd::CommandBatch& batch)
{
    std::vector<std::string> writes;
    for (const mfd::UpdateReticleCommand& update : ListCommands<mfd::UpdateReticleCommand>(batch))
    {
        const auto byId = update.patch.primitivePatchesById.find(kTrackLabelPrimitiveId);
        if (byId != update.patch.primitivePatchesById.end() && byId->second.text.has_value())
        {
            writes.push_back("id:" + *byId->second.text);
        }
        const auto byName = update.patch.primitivePatches.find("label");
        if (byName != update.patch.primitivePatches.end() && byName->second.text.has_value())
        {
            writes.push_back("name:" + *byName->second.text);
        }
    }

    return writes;
}

/** @brief Returns the reticle visibility left by the static updates of a batch applied in order. */
std::optional<bool> LastStaticVisibility(const mfd::CommandBatch& batch)
{
    std::optional<bool> visible;
    for (const mfd::UpdateReticleCommand& update : ListCommands<mfd::UpdateReticleCommand>(batch))
    {
        if (update.patch.visible.has_value())
        {
            visible = update.patch.visible;
        }
    }

    return visible;
}

/**
 * @brief Builds a batch of single upserts, one work unit each, for consecutive runtime ids.
 *
 * The commands carry generated ids and the batch a mapping hash, so a CommandClient without a
 * transport map can send it.
 */
mfd::CommandBatch MakeSingleUpsertBatch(const std::uint32_t sequence,
                                        const mfd::RuntimeDynamicId firstRuntimeId,
                                        const std::size_t count)
{
    mfd::CommandBatch batch = MakeBatch(sequence);
    batch.mappingHash = "hash-alpha";
    batch.commands.reserve(count);
    for (std::size_t index = 0U; index < count; ++index)
    {
        mfd::UpsertDynamicReticleCommand upsert;
        upsert.target.page = "HUD";
        upsert.target.pageId = 11U;
        upsert.target.runtimeReticleId = firstRuntimeId + index;
        upsert.templateId = "track";
        upsert.templateTransportId = 77U;
        upsert.patch.position = mfd::Vec2 {0.3f, 0.4f};
        batch.commands.push_back(std::move(upsert));
    }

    return batch;
}

/** @brief Lists the runtime ids of every dynamic upsert of a batch in order, bulk entries expanded. */
std::vector<mfd::RuntimeDynamicId> ListUpsertedRuntimeIds(const mfd::CommandBatch& batch)
{
    std::vector<mfd::RuntimeDynamicId> runtimeIds;
    for (const mfd::UserCommand& command : batch.commands)
    {
        if (const auto* single = std::get_if<mfd::UpsertDynamicReticleCommand>(&command))
        {
            runtimeIds.push_back(single->target.runtimeReticleId);
        }
        if (const auto* bulk = std::get_if<mfd::UpsertDynamicReticlesCommand>(&command))
        {
            for (const mfd::DynamicReticleState& state : bulk->reticles)
            {
                runtimeIds.push_back(state.runtimeReticleId);
            }
        }
    }

    return runtimeIds;
}

/** @brief Exchange channel double recording every datagram a CommandClient sends. */
class RecordingChannel final : public mfd::IExchangeChannel
{
public:
    explicit RecordingChannel(std::vector<std::string>& payloads) : payloads_(payloads) {}

    bool IsReady() const noexcept override { return true; }

    bool Send(const mfd::ByteView buffer) override
    {
        std::string payload;
        payload.reserve(buffer.size());
        for (const std::byte value : buffer)
        {
            payload.push_back(static_cast<char>(std::to_integer<unsigned char>(value)));
        }
        payloads_.push_back(std::move(payload));
        return true;
    }

    std::optional<std::vector<std::byte>> TryReceive() override { return std::nullopt; }

    std::string LastError() const override { return {}; }

private:
    std::vector<std::string>& payloads_;
};

constexpr auto kShutdownSyncTimeout = std::chrono::seconds {1};
// Far above the attempts any correct scenario of this file needs.
constexpr std::size_t kRunawayAttemptLimit = 16U;
// Iteration bound of the spin waits below. Another thread's progress normally ends a wait
// after a few iterations; a broken implementation ends it here instead of at a timeout.
constexpr std::size_t kSpinIterationLimit = 1000000U;

/**
 * @brief Spins until Stop() has been requested on @p publisher, within kSpinIterationLimit yields.
 * @param publisher Publisher stopped by another thread.
 * @return `false` when the bound was reached first.
 */
bool WaitUntilStopRequested(const mfd::client::LatestBatchPublisher& publisher)
{
    for (std::size_t iteration = 0U; iteration < kSpinIterationLimit; ++iteration)
    {
        if (!publisher.IsReady())
        {
            return true;
        }
        std::this_thread::yield();
    }
    return !publisher.IsReady();
}

/**
 * @brief Always-failing send step: counts the attempt and requests Stop() at kRunawayAttemptLimit.
 * @param attempts Attempt counter of the test.
 * @param publisher Publisher to stop when the retries run away.
 * @return Always `false`.
 */
bool FailCountingAttemptsAndStopRunaway(std::size_t& attempts, mfd::client::LatestBatchPublisher* publisher)
{
    ++attempts;
    if (attempts >= kRunawayAttemptLimit && publisher != nullptr)
    {
        publisher->Stop();
    }
    return false;
}

// New shutdown tests run in a child process: even a broken join cannot hang
// the suite. CTest's existing per-test timeout remains the outer guard.
class PublisherShutdownDeadline
{
public:
    PublisherShutdownDeadline()
        : watchdog_([this]()
          {
              std::unique_lock lock(mutex_);
              if (!condition_.wait_for(lock, std::chrono::seconds {10},
                                       [this]() { return completed_; }))
              {
                  std::fputs("Publisher shutdown timed out\n", stderr);
                  std::_Exit(EXIT_FAILURE);
              }
          })
    {
    }

    ~PublisherShutdownDeadline()
    {
        {
            std::lock_guard lock(mutex_);
            completed_ = true;
        }
        condition_.notify_all();
        watchdog_.join();
    }

private:
    std::mutex mutex_;
    std::condition_variable condition_;
    bool completed_ = false;
    std::thread watchdog_;
};

enum class ShutdownSendResult
{
    Success,
    Failure,
    Exception,
    UnknownException
};

void CheckStopDuringSend(const ShutdownSendResult result, const bool flushConcurrently)
{
    PublisherShutdownDeadline deadline;
    std::mutex mutex;
    std::condition_variable condition;
    bool enteredSend = false;
    bool releaseSend = false;
    bool flushStarted = false;
    bool flushCompleted = false;
    bool stopCompleted = false;
    std::size_t sendCount = 0U;

    mfd::client::LatestBatchPublisher publisher(
        [&mutex, &condition, &enteredSend, &releaseSend, &sendCount, result](const mfd::CommandBatch&)
        {
            {
                std::unique_lock lock(mutex);
                ++sendCount;
                enteredSend = true;
                condition.notify_all();
                EXPECT_TRUE(condition.wait_for(lock, std::chrono::seconds {5},
                                               [&releaseSend]() { return releaseSend; }));
            }
            if (result == ShutdownSendResult::Exception)
            {
                throw std::runtime_error("shutdown send failure");
            }
            if (result == ShutdownSendResult::UnknownException)
            {
                throw 42;
            }
            return result == ShutdownSendResult::Success;
        },
        []() { return std::string {"shutdown transport failure"}; });

    EXPECT_TRUE(publisher.SubmitLatest(MakeBatch(1U)));
    {
        std::unique_lock lock(mutex);
        EXPECT_TRUE(condition.wait_for(lock, kShutdownSyncTimeout,
                                       [&enteredSend]() { return enteredSend; }));
    }
    // Leave a second batch pending to verify Stop abandons unsent work too.
    EXPECT_TRUE(publisher.SubmitLatest(MakeBatch(2U)));

    std::thread flusher;
    if (flushConcurrently)
    {
        flusher = std::thread([&publisher, &mutex, &condition, &flushStarted, &flushCompleted]()
        {
            {
                std::lock_guard lock(mutex);
                flushStarted = true;
            }
            condition.notify_all();
            publisher.Flush();
            {
                std::lock_guard lock(mutex);
                flushCompleted = true;
            }
            condition.notify_all();
        });
        std::unique_lock lock(mutex);
        EXPECT_TRUE(condition.wait_for(lock, kShutdownSyncTimeout,
                                       [&flushStarted]() { return flushStarted; }));
        EXPECT_FALSE(flushCompleted);
    }

    std::thread stopper([&publisher, &mutex, &condition, &stopCompleted]()
    {
        condition.notify_all();
        publisher.Stop();
        {
            std::lock_guard lock(mutex);
            stopCompleted = true;
        }
        condition.notify_all();
    });
    // IsReady observes stopRequested under the publisher mutex.
    EXPECT_TRUE(WaitUntilStopRequested(publisher));
    {
        std::unique_lock lock(mutex);
        EXPECT_FALSE(stopCompleted);
        if (flushConcurrently)
        {
            EXPECT_FALSE(flushCompleted);
        }
        releaseSend = true;
    }
    condition.notify_all();

    {
        std::unique_lock lock(mutex);
        EXPECT_TRUE(condition.wait_for(lock, kShutdownSyncTimeout,
                                       [&stopCompleted]() { return stopCompleted; }));
        if (flushConcurrently)
        {
            EXPECT_TRUE(condition.wait_for(lock, kShutdownSyncTimeout,
                                           [&flushCompleted]() { return flushCompleted; }));
        }
    }
    // No fatal assertions can bypass callback release or thread cleanup.
    stopper.join();
    if (flusher.joinable())
    {
        flusher.join();
    }

    EXPECT_EQ(sendCount, 1U);
    EXPECT_FALSE(publisher.IsReady());
    if (result == ShutdownSendResult::Success)
    {
        EXPECT_TRUE(publisher.LastError().empty());
    }
    else if (result == ShutdownSendResult::Failure)
    {
        EXPECT_EQ(publisher.LastError(), "shutdown transport failure");
    }
    else if (result == ShutdownSendResult::Exception)
    {
        EXPECT_EQ(publisher.LastError(), "shutdown send failure");
    }
    else
    {
        EXPECT_EQ(publisher.LastError(), "Unknown exception while sending the latest command batch");
    }
    EXPECT_FALSE(publisher.SubmitLatest(MakeBatch(3U)));
    publisher.Flush();
    EXPECT_EQ(sendCount, 1U);
}

void CheckStopWithBlockedRetry()
{
    PublisherShutdownDeadline deadline;
    std::size_t sendCount = 0U;
    mfd::client::LatestBatchPublisher* guardedPublisher = nullptr;
    mfd::client::LatestBatchPublisher publisher(
        [&sendCount, &guardedPublisher](const mfd::CommandBatch&)
        {
            return FailCountingAttemptsAndStopRunaway(sendCount, guardedPublisher);
        });
    guardedPublisher = &publisher;

    EXPECT_TRUE(publisher.SubmitLatest(MakeBatch(1U)));
    publisher.Flush(); // A retained failed batch is now blocked until a submission.
    EXPECT_EQ(sendCount, 1U);
    EXPECT_EQ(publisher.LastError(), "Unable to send the latest command batch");
    publisher.Stop();
    publisher.Flush();
    EXPECT_FALSE(publisher.IsReady());
    EXPECT_FALSE(publisher.SubmitLatest(MakeBatch(2U)));
    EXPECT_EQ(sendCount, 1U);
}

void CheckStopIsIdempotent()
{
    PublisherShutdownDeadline deadline;
    std::size_t sendCount = 0U;
    mfd::client::LatestBatchPublisher publisher(
        [&sendCount](const mfd::CommandBatch&)
        {
            ++sendCount;
            return true;
        });

    EXPECT_TRUE(publisher.SubmitLatest(MakeBatch(1U)));
    publisher.Flush();
    publisher.Stop();
    publisher.Stop();
    publisher.Flush();
    EXPECT_FALSE(publisher.IsReady());
    EXPECT_FALSE(publisher.SubmitLatest(MakeBatch(2U)));
    EXPECT_EQ(sendCount, 1U);
}

void CheckReentrantAndConcurrentStop(const bool throwAfterStop)
{
    PublisherShutdownDeadline deadline;
    std::mutex mutex;
    std::condition_variable condition;
    bool callbackEntered = false;
    bool allowSelfStop = false;
    std::atomic<unsigned int> sends {0};
    mfd::client::LatestBatchPublisher* callbackPublisher = nullptr;
    mfd::client::LatestBatchPublisher publisher(
        [&mutex, &condition, &callbackEntered, &allowSelfStop, &callbackPublisher, &sends, throwAfterStop]
        (const mfd::CommandBatch&)
        {
            ++sends;
            {
                std::unique_lock<std::mutex> lock(mutex);
                callbackEntered = true;
                condition.notify_all();
                condition.wait(lock, [&allowSelfStop]() { return allowSelfStop; });
            }
            callbackPublisher->Stop();
            callbackPublisher->Stop();
            if (throwAfterStop)
            {
                throw std::runtime_error("callback failed after self-stop");
            }
            return false;
        });
    callbackPublisher = &publisher;
    EXPECT_TRUE(publisher.SubmitLatest(MakeBatch(1U)));
    {
        std::unique_lock<std::mutex> lock(mutex);
        EXPECT_TRUE(condition.wait_for(lock, kShutdownSyncTimeout, [&callbackEntered]() { return callbackEntered; }));
    }
    std::thread firstStopper([&publisher]() { publisher.Stop(); });
    std::thread secondStopper([&publisher]() { publisher.Stop(); });
    // Wait until an external stopper has requested stop, before releasing the callback.
    EXPECT_TRUE(WaitUntilStopRequested(publisher));
    {
        std::lock_guard<std::mutex> lock(mutex);
        allowSelfStop = true;
    }
    condition.notify_all();
    firstStopper.join();
    secondStopper.join();
    publisher.Stop();
    publisher.Flush();
    EXPECT_EQ(sends.load(), 1U);
}

void CheckSelfStopThenDestruction()
{
    PublisherShutdownDeadline deadline;
    std::atomic<bool> callbackStopped {false};
    mfd::client::LatestBatchPublisher* callbackPublisher = nullptr;
    {
        mfd::client::LatestBatchPublisher publisher(
            [&callbackPublisher, &callbackStopped](const mfd::CommandBatch&)
            {
                callbackPublisher->Stop();
                callbackStopped = true;
                return true;
            });
        callbackPublisher = &publisher;
        EXPECT_TRUE(publisher.SubmitLatest(MakeBatch(1U)));
        publisher.Flush();
        EXPECT_TRUE(callbackStopped.load());
        EXPECT_FALSE(publisher.IsReady());
    }
}


enum class SendHold
{
    Immediate,
    UntilReleased
};

/** @brief Scripted behaviour of one transport attempt. */
struct SendStep
{
    SendHold hold = SendHold::Immediate;
    bool succeeds = true;
};

/**
 * @brief Transport double following a per-attempt script.
 *
 * An attempt can be held inside the send callback until the test releases it, so a
 * submission can be made deterministically while a batch is in flight. Every attempt is
 * recorded: tests count transport calls instead of measuring time. Once the runaway guard
 * is armed, reaching the attempt limit requests Stop() from the callback, so a retry loop
 * that never blocks ends with a failed count instead of a hang.
 */
class ScriptedTransport
{
public:
    /**
     * @brief Creates a transport double.
     * @param steps Behaviour of the first attempts, in attempt order.
     * @param laterAttemptsSucceed Result of every attempt beyond @p steps (never held).
     */
    ScriptedTransport(std::vector<SendStep> steps, const bool laterAttemptsSucceed)
        : steps_(std::move(steps)), released_(steps_.size(), false), laterAttemptsSucceed_(laterAttemptsSucceed)
    {
    }

    /**
     * @brief Requests stop of @p publisher from the callback once @p attemptLimit attempts were made.
     * @param publisher Publisher driven by this transport.
     * @param attemptLimit Attempt count that proves a runaway retry loop.
     */
    void ArmRunawayGuard(mfd::client::LatestBatchPublisher& publisher, const std::size_t attemptLimit)
    {
        std::lock_guard lock(mutex_);
        runawayPublisher_ = &publisher;
        runawayAttemptLimit_ = attemptLimit;
    }

    /**
     * @brief Send callback: records the batch, holds it if scripted, then reports the scripted result.
     * @param batch Batch handed over by the publisher worker.
     * @return The scripted transport result of this attempt.
     */
    bool Send(const mfd::CommandBatch& batch)
    {
        std::unique_lock lock(mutex_);
        const std::size_t attempt = attempts_.size();
        attempts_.push_back(batch);
        const SendStep step = StepFor(attempt);
        condition_.notify_all();
        if (step.hold == SendHold::UntilReleased)
        {
            EXPECT_TRUE(condition_.wait_for(lock, kHeldSendGuard,
                                            [this, attempt]() { return released_[attempt]; }));
        }

        mfd::client::LatestBatchPublisher* runawayPublisher =
            attempts_.size() >= runawayAttemptLimit_ ? runawayPublisher_ : nullptr;
        lock.unlock();
        if (runawayPublisher != nullptr)
        {
            runawayPublisher->Stop();
        }
        return step.succeeds;
    }

    /**
     * @brief Waits until attempt @p attempt has entered the send callback.
     * @param attempt Zero-based attempt index.
     * @return `false` when the attempt never started (the guard expired).
     */
    bool WaitUntilEntered(const std::size_t attempt)
    {
        std::unique_lock lock(mutex_);
        return condition_.wait_for(lock, kHeldSendGuard, [this, attempt]() { return attempts_.size() > attempt; });
    }

    /**
     * @brief Lets the held attempt @p attempt return its scripted result.
     * @param attempt Zero-based index of a scripted attempt.
     */
    void Release(const std::size_t attempt)
    {
        {
            std::lock_guard lock(mutex_);
            released_.at(attempt) = true;
        }
        condition_.notify_all();
    }

    /**
     * @brief Returns a copy of every batch handed to the transport, in attempt order.
     * @return Recorded attempts.
     */
    std::vector<mfd::CommandBatch> Attempts()
    {
        std::lock_guard lock(mutex_);
        return attempts_;
    }

private:
    SendStep StepFor(const std::size_t attempt) const
    {
        if (attempt < steps_.size())
        {
            return steps_[attempt];
        }
        return SendStep {SendHold::Immediate, laterAttemptsSucceed_};
    }

    std::mutex mutex_;
    std::condition_variable condition_;
    const std::vector<SendStep> steps_;
    std::vector<bool> released_;
    const bool laterAttemptsSucceed_;
    std::vector<mfd::CommandBatch> attempts_;
    mfd::client::LatestBatchPublisher* runawayPublisher_ = nullptr;
    std::size_t runawayAttemptLimit_ = 0U;
};

constexpr const char* kScriptedTransportError = "scripted transport failure";

mfd::CommandBatch LastAttempt(ScriptedTransport& transport)
{
    const std::vector<mfd::CommandBatch> attempts = transport.Attempts();
    EXPECT_FALSE(attempts.empty());
    return attempts.empty() ? mfd::CommandBatch {} : attempts.back();
}

std::string ScriptedTransportError()
{
    return kScriptedTransportError;
}

mfd::CommandBatch MakeVisibilityBatch(const std::uint32_t sequence, const std::string& reticle, const bool visible)
{
    mfd::CommandBatch batch = MakeBatch(sequence);
    mfd::ReticlePatch patch;
    patch.visible = visible;
    batch.commands.emplace_back(mfd::UpdateReticleCommand {mfd::StaticReticleHandle {"HUD", reticle}, patch});
    return batch;
}

// Reticle names of the static updates of `batch`, in command order: compared with the
// submitted names, it shows that no undelivered command was lost or reordered.
std::vector<std::string> StaticReticleNames(const mfd::CommandBatch& batch)
{
    std::vector<std::string> names;
    names.reserve(batch.commands.size());
    for (const mfd::UserCommand& command : batch.commands)
    {
        const auto* update = std::get_if<mfd::UpdateReticleCommand>(&command);
        if (update != nullptr)
        {
            names.push_back(update->target.reticle);
        }
    }
    return names;
}

// Mirrors the publisher's limit on queued plus in-flight widget commands.
constexpr std::size_t kWidgetQueueLimit = 4096U;

// Widget commands of the outage scenarios: four 1000-command frames, then 4000 pending.
constexpr std::size_t kOutageFrames = 4U;
constexpr std::size_t kOutageFrameWidgets = 1000U;
constexpr std::size_t kOutageWidgets = kOutageFrames * kOutageFrameWidgets;
// One widget command is one work unit, so the worker sends at most this many per attempt.
constexpr std::size_t kWidgetsPerAttempt = mfd::detail::kMaxAtomicCommandWorkUnits;
// Attempts needed to deliver the 4000 pending widget commands, 512 at a time: 8.
constexpr std::size_t kOutageDrainAttempts = (kOutageWidgets + kWidgetsPerAttempt - 1U) / kWidgetsPerAttempt;

// Builds `widgetCommands` widget updates whose ids continue the numbering at `firstOrdinal`
// ("w0", "w1", ...), so the delivered order can be compared with the submitted one.
mfd::CommandBatch MakeWidgetBatch(const std::uint32_t sequence,
                                  const std::size_t widgetCommands,
                                  const std::size_t firstOrdinal = 0U)
{
    mfd::CommandBatch batch = MakeBatch(sequence);
    batch.commands.reserve(widgetCommands);
    for (std::size_t index = 0U; index < widgetCommands; ++index)
    {
        mfd::api1::UpdateWidgetCommand widget;
        widget.target = {"nav", "w" + std::to_string(firstOrdinal + index)};
        widget.patch.checked = true;
        batch.commands.emplace_back(std::move(widget));
    }
    return batch;
}

std::size_t CountWidgetCommands(const mfd::CommandBatch& batch)
{
    std::size_t count = 0U;
    for (const mfd::UserCommand& command : batch.commands)
    {
        if (std::holds_alternative<mfd::api1::UpdateWidgetCommand>(command))
        {
            ++count;
        }
    }
    return count;
}

// Appends the widget ids of `batch` to `ids`, in command order.
void AppendWidgetIds(const mfd::CommandBatch& batch, std::vector<std::string>& ids)
{
    for (const mfd::UserCommand& command : batch.commands)
    {
        const auto* widget = std::get_if<mfd::api1::UpdateWidgetCommand>(&command);
        if (widget != nullptr)
        {
            ids.push_back(widget->target.widgetId);
        }
    }
}

// Widget ids "w<first>" .. "w<first + count - 1>".
std::vector<std::string> ExpectedWidgetIds(const std::size_t first, const std::size_t count)
{
    std::vector<std::string> ids;
    ids.reserve(count);
    for (std::size_t ordinal = first; ordinal < first + count; ++ordinal)
    {
        ids.push_back("w" + std::to_string(ordinal));
    }
    return ids;
}

// Widget ids delivered by the attempts from `firstAttempt` on, in delivery order.
std::vector<std::string> WidgetIdsSentFrom(ScriptedTransport& transport, const std::size_t firstAttempt)
{
    const std::vector<mfd::CommandBatch> attempts = transport.Attempts();
    std::vector<std::string> ids;
    for (std::size_t attempt = firstAttempt; attempt < attempts.size(); ++attempt)
    {
        EXPECT_LE(CountWidgetCommands(attempts[attempt]), kWidgetsPerAttempt);
        AppendWidgetIds(attempts[attempt], ids);
    }
    return ids;
}

// Fills the widget queue during an outage: four accepted 1000-command frames, one failed
// attempt each. The worker sends only the first 512 commands of the pending batch per
// attempt (atomic work limit); after each failure the whole batch is pending again, so
// 4000 widget commands, w0..w3999 in order, stay pending behind a blocked retry.
void FillWidgetQueueDuringOutage(mfd::client::LatestBatchPublisher& publisher, ScriptedTransport& transport)
{
    for (std::size_t frame = 0U; frame < kOutageFrames; ++frame)
    {
        EXPECT_TRUE(publisher.SubmitLatest(MakeWidgetBatch(static_cast<std::uint32_t>(frame + 1U),
                                                           kOutageFrameWidgets,
                                                           frame * kOutageFrameWidgets)));
        publisher.Flush();
        EXPECT_EQ(transport.Attempts().size(), frame + 1U);
        EXPECT_EQ(WidgetIdsSentFrom(transport, frame), ExpectedWidgetIds(0U, kWidgetsPerAttempt));
    }
}

// F02: Stop() and Flush() race with the retry that a submission made during a failed send
// schedules. Stop must drop the retried batch, release Flush, and allow no further attempt.
void CheckStopDuringRetryOfConcurrentSubmission()
{
    PublisherShutdownDeadline deadline;
    ScriptedTransport transport({SendStep {SendHold::UntilReleased, false}, SendStep {SendHold::UntilReleased, false}},
                                false);
    mfd::client::LatestBatchPublisher publisher(
        [&transport](const mfd::CommandBatch& batch) { return transport.Send(batch); }, ScriptedTransportError);
    transport.ArmRunawayGuard(publisher, kRunawayAttemptLimit);

    EXPECT_TRUE(publisher.SubmitLatest(MakeVisibilityBatch(1U, "a", true)));
    EXPECT_TRUE(transport.WaitUntilEntered(0U));
    EXPECT_TRUE(publisher.SubmitLatest(MakeVisibilityBatch(2U, "b", false)));
    transport.Release(0U);
    EXPECT_TRUE(transport.WaitUntilEntered(1U));

    std::thread flusher([&publisher]() { publisher.Flush(); });
    std::thread stopper([&publisher]() { publisher.Stop(); });
    EXPECT_TRUE(WaitUntilStopRequested(publisher));
    EXPECT_FALSE(publisher.SubmitLatest(MakeVisibilityBatch(3U, "c", true)));
    transport.Release(1U);
    stopper.join();
    flusher.join();
    publisher.Flush();

    const std::vector<mfd::CommandBatch> attempts = transport.Attempts();
    ASSERT_EQ(attempts.size(), 2U);
    EXPECT_EQ(StaticReticleNames(attempts[1]), (std::vector<std::string> {"a", "b"}));
    // The failed retry reports its transport error after the rejected submission.
    EXPECT_EQ(publisher.LastError(), kScriptedTransportError);
    EXPECT_FALSE(publisher.IsReady());
}

void ExitWithShutdownTestResult()
{
    std::_Exit(testing::Test::HasFailure() ? EXIT_FAILURE : EXIT_SUCCESS);
}
} // namespace

TEST(LatestBatchPublisherShutdownDeathTest, CallbackDestructionEnforcesLifetimeContract)
{
    EXPECT_DEATH(
        {
            std::unique_ptr<mfd::client::LatestBatchPublisher> publisher;
            publisher = std::make_unique<mfd::client::LatestBatchPublisher>(
                [&publisher](const mfd::CommandBatch&)
                {
                    publisher.reset();
                    return true;
                });
            publisher->SubmitLatest(MakeBatch(1U));
            std::this_thread::sleep_for(std::chrono::seconds {2});
            // The DLL may use a separate CRT terminate handler. Require a
            // failing process exit, without assuming the executable's handler.
            std::_Exit(EXIT_SUCCESS);
        },
        "");
}

TEST(LatestBatchPublisherShutdownDeathTest, StopDuringFailedSendDoesNotRetry)
{
    EXPECT_EXIT(
        {
            CheckStopDuringSend(ShutdownSendResult::Failure, false);
            ExitWithShutdownTestResult();
        },
        testing::ExitedWithCode(EXIT_SUCCESS), "");
}

TEST(LatestBatchPublisherShutdownDeathTest, StopDuringSuccessfulSendAbandonsPendingBatch)
{
    EXPECT_EXIT(
        {
            CheckStopDuringSend(ShutdownSendResult::Success, false);
            ExitWithShutdownTestResult();
        },
        testing::ExitedWithCode(EXIT_SUCCESS), "");
}

TEST(LatestBatchPublisherShutdownDeathTest, StopDuringThrowingSendDoesNotRetry)
{
    EXPECT_EXIT(
        {
            CheckStopDuringSend(ShutdownSendResult::Exception, false);
            ExitWithShutdownTestResult();
        },
        testing::ExitedWithCode(EXIT_SUCCESS), "");
}

TEST(LatestBatchPublisherShutdownDeathTest, StopDuringUnknownSendExceptionDoesNotRetry)
{
    EXPECT_EXIT(
        {
            CheckStopDuringSend(ShutdownSendResult::UnknownException, false);
            ExitWithShutdownTestResult();
        },
        testing::ExitedWithCode(EXIT_SUCCESS), "");
}

TEST(LatestBatchPublisherShutdownDeathTest, FlushIsReleasedWhenStopFinishesFailedSend)
{
    EXPECT_EXIT(
        {
            CheckStopDuringSend(ShutdownSendResult::Failure, true);
            ExitWithShutdownTestResult();
        },
        testing::ExitedWithCode(EXIT_SUCCESS), "");
}

TEST(LatestBatchPublisherShutdownDeathTest, StopAbandonsBlockedRetry)
{
    EXPECT_EXIT(
        {
            CheckStopWithBlockedRetry();
            ExitWithShutdownTestResult();
        },
        testing::ExitedWithCode(EXIT_SUCCESS), "");
}

TEST(LatestBatchPublisherShutdownDeathTest, StopIsIdempotent)
{
    EXPECT_EXIT(
        {
            CheckStopIsIdempotent();
            ExitWithShutdownTestResult();
        },
        testing::ExitedWithCode(EXIT_SUCCESS), "");
}

TEST(LatestBatchPublisherTests, FlushDeliversAcceptedBatch)
{
    std::mutex mutex;
    std::condition_variable condition;
    std::vector<std::uint32_t> deliveredSequences;

    mfd::client::LatestBatchPublisher publisher(
        [&mutex, &condition, &deliveredSequences](const mfd::CommandBatch& batch)
        {
            {
                std::lock_guard lock(mutex);
                deliveredSequences.push_back(batch.sequence);
            }
            condition.notify_all();
            return true;
        });

    ASSERT_TRUE(publisher.IsReady());
    EXPECT_TRUE(publisher.SubmitLatest(MakeBatch(42)));
    publisher.Flush();

    std::lock_guard lock(mutex);
    ASSERT_EQ(deliveredSequences.size(), 1U);
    EXPECT_EQ(deliveredSequences.front(), 42U);
    EXPECT_TRUE(publisher.LastError().empty());
}

TEST(LatestBatchPublisherTests, BatchBuilderCanQueryReadiness)
{
    std::uint32_t delivered = 0U;
    mfd::client::LatestBatchPublisher publisher(
        [&delivered](const mfd::CommandBatch& batch)
        {
            delivered = batch.sequence;
            return true;
        });

    EXPECT_TRUE(publisher.SubmitLatest([&publisher]()
    {
        EXPECT_TRUE(publisher.IsReady());
        return MakeBatch(41U);
    }));
    publisher.Flush();
    EXPECT_EQ(delivered, 41U);
}

TEST(LatestBatchPublisherTests, BatchBuilderCanReadTransportError)
{
    bool failNextSend = true;
    mfd::client::LatestBatchPublisher publisher(
        [&failNextSend](const mfd::CommandBatch&)
        {
            const bool failed = failNextSend;
            failNextSend = false;
            return !failed;
        },
        []() { return std::string {"transport failure"}; });
    ASSERT_TRUE(publisher.SubmitLatest(MakeBatch(1U)));
    publisher.Flush();

    EXPECT_TRUE(publisher.SubmitLatest([&publisher]()
    {
        EXPECT_EQ(publisher.LastError(), "transport failure");
        return MakeBatch(2U);
    }));
    publisher.Flush();
    EXPECT_TRUE(publisher.LastError().empty());
}

TEST(LatestBatchPublisherTests, StopDuringBatchConstructionRejectsPublication)
{
    std::atomic<std::size_t> sent {0U};
    mfd::client::LatestBatchPublisher publisher(
        [&sent](const mfd::CommandBatch&)
        {
            ++sent;
            return true;
        });
    std::mutex mutex;
    std::condition_variable condition;
    bool building = false;
    bool releaseBuilder = false;
    bool accepted = true;
    std::thread submission([&publisher, &mutex, &condition, &building, &releaseBuilder, &accepted]()
    {
        accepted = publisher.SubmitLatest([&mutex, &condition, &building, &releaseBuilder]()
        {
            std::unique_lock lock(mutex);
            building = true;
            condition.notify_all();
            condition.wait(lock, [&releaseBuilder]() { return releaseBuilder; });
            return MakeBatch(1U);
        });
    });
    {
        std::unique_lock lock(mutex);
        condition.wait(lock, [&building]() { return building; });
    }
    publisher.Stop();
    {
        std::lock_guard lock(mutex);
        releaseBuilder = true;
    }
    condition.notify_all();
    submission.join();

    EXPECT_FALSE(accepted);
    EXPECT_FALSE(publisher.IsReady());
    EXPECT_EQ(sent.load(), 0U);
    EXPECT_EQ(publisher.LastError(), "Latest batch publisher has been stopped");
}

TEST(LatestBatchPublisherTests, ConcurrentBuildersPreserveUndeliveredDeltas)
{
    // Block the sender so both submissions merge into the same pending batch.
    std::mutex mutex;
    std::condition_variable condition;
    bool sending = false;
    bool releaseSend = false;
    std::vector<mfd::CommandBatch> delivered;
    mfd::client::LatestBatchPublisher publisher(
        [&mutex, &condition, &sending, &releaseSend, &delivered](const mfd::CommandBatch& batch)
        {
            std::unique_lock lock(mutex);
            delivered.push_back(batch);
            sending = true;
            condition.notify_all();
            condition.wait(lock, [&releaseSend]() { return releaseSend; });
            return true;
        });
    ASSERT_TRUE(publisher.SubmitLatest(MakeBatch(0U)));
    {
        std::unique_lock lock(mutex);
        condition.wait(lock, [&sending]() { return sending; });
    }

    std::atomic<std::size_t> built {0U};
    std::atomic<std::size_t> accepted {0U};
    std::vector<std::thread> submissions;
    for (std::uint32_t index = 1U; index <= 2U; ++index)
    {
        submissions.emplace_back([&publisher, &built, &accepted, index]()
        {
            if (publisher.SubmitLatest([&built, index]()
            {
                ++built;
                for (std::size_t iteration = 0U; built.load() < 2U && iteration < kSpinIterationLimit; ++iteration)
                {
                    std::this_thread::yield();
                }
                EXPECT_EQ(built.load(), 2U);
                mfd::CommandBatch batch = MakeBatch(index);
                batch.commands.emplace_back(mfd::RemoveDynamicReticleCommand {
                    mfd::DynamicReticleHandle {"radar", "track_" + std::to_string(index)}});
                return batch;
            })) ++accepted;
        });
    }
    for (std::thread& submission : submissions) submission.join();
    {
        std::lock_guard lock(mutex);
        releaseSend = true;
    }
    condition.notify_all();
    publisher.Flush();
    EXPECT_EQ(accepted.load(), 2U);
    ASSERT_EQ(delivered.size(), 2U);
    ASSERT_EQ(delivered.back().commands.size(), 2U);
    EXPECT_NE(std::get<mfd::RemoveDynamicReticleCommand>(delivered.back().commands[0]).target.reticleId,
              std::get<mfd::RemoveDynamicReticleCommand>(delivered.back().commands[1]).target.reticleId);
}

TEST(LatestBatchPublisherTests, BatchBuilderExceptionsPropagateWithoutBlockingPublisher)
{
    mfd::client::LatestBatchPublisher publisher([](const mfd::CommandBatch&) { return true; });
    EXPECT_THROW(publisher.SubmitLatest([]() -> mfd::CommandBatch
    {
        throw std::runtime_error("builder failure");
    }), std::runtime_error);
    EXPECT_TRUE(publisher.IsReady());
    EXPECT_TRUE(publisher.SubmitLatest([]() { return MakeBatch(1U); }));
    publisher.Flush();
}

TEST(LatestBatchPublisherTests, KeepsOnlyNewestPendingBatchWhileBusy)
{
    std::mutex mutex;
    std::condition_variable condition;
    bool releaseFirstSend = false;
    std::size_t enteredSendCount = 0;
    std::vector<std::uint32_t> deliveredSequences;

    mfd::client::LatestBatchPublisher publisher(
        [&mutex, &condition, &releaseFirstSend, &enteredSendCount, &deliveredSequences](const mfd::CommandBatch& batch)
        {
            std::unique_lock lock(mutex);
            ++enteredSendCount;
            deliveredSequences.push_back(batch.sequence);
            condition.notify_all();

            if (enteredSendCount == 1U)
            {
                condition.wait(
                    lock,
                    [&releaseFirstSend]()
                    {
                        return releaseFirstSend;
                    });
            }

            return true;
        });

    ASSERT_TRUE(publisher.IsReady());
    ASSERT_TRUE(publisher.SubmitLatest(MakeBatch(1)));

    {
        std::unique_lock lock(mutex);
        ASSERT_TRUE(condition.wait_for(
            lock,
            std::chrono::seconds {1},
            [&enteredSendCount]()
            {
                return enteredSendCount >= 1U;
            }));
    }

    EXPECT_TRUE(publisher.SubmitLatest(MakeBatch(2)));
    EXPECT_TRUE(publisher.SubmitLatest(MakeBatch(3)));

    {
        std::lock_guard lock(mutex);
        releaseFirstSend = true;
    }
    condition.notify_all();

    publisher.Flush();

    std::lock_guard lock(mutex);
    ASSERT_EQ(deliveredSequences.size(), 2U);
    EXPECT_EQ(deliveredSequences[0], 1U);
    EXPECT_EQ(deliveredSequences[1], 3U);
}

TEST(LatestBatchPublisherTests, ReportsAndClearsTransportErrors)
{
    std::mutex mutex;
    bool failNextSend = true;

    mfd::client::LatestBatchPublisher publisher(
        [&mutex, &failNextSend](const mfd::CommandBatch&)
        {
            std::lock_guard lock(mutex);
            const bool shouldFail = failNextSend;
            failNextSend = false;
            return !shouldFail;
        },
        []()
        {
            return std::string {"transport failure"};
        });

    ASSERT_TRUE(publisher.SubmitLatest(MakeBatch(7)));
    publisher.Flush();
    EXPECT_EQ(publisher.LastError(), "transport failure");

    ASSERT_TRUE(publisher.SubmitLatest(MakeBatch(8)));
    publisher.Flush();
    EXPECT_TRUE(publisher.LastError().empty());
}

TEST(LatestBatchPublisherTests, RejectsSubmissionsAfterStop)
{
    mfd::client::LatestBatchPublisher publisher(
        [](const mfd::CommandBatch&)
        {
            return true;
        });

    publisher.Stop();
    EXPECT_FALSE(publisher.SubmitLatest(MakeBatch(9)));
    EXPECT_EQ(publisher.LastError(), "Latest batch publisher has been stopped");
}

TEST(LatestBatchPublisherTests, PreservesPendingDynamicReticleLifecycleCommands)
{
    std::mutex mutex;
    std::condition_variable condition;
    bool releaseFirstSend = false;
    std::size_t enteredSendCount = 0;
    std::vector<mfd::CommandBatch> deliveredBatches;

    mfd::client::LatestBatchPublisher publisher(
        [&mutex, &condition, &releaseFirstSend, &enteredSendCount, &deliveredBatches](const mfd::CommandBatch& batch)
        {
            std::unique_lock lock(mutex);
            ++enteredSendCount;
            deliveredBatches.push_back(batch);
            condition.notify_all();

            if (enteredSendCount == 1U)
            {
                condition.wait(
                    lock,
                    [&releaseFirstSend]()
                    {
                        return releaseFirstSend;
                    });
            }

            return true;
        });

    ASSERT_TRUE(publisher.IsReady());

    mfd::CommandBatch firstBatch;
    firstBatch.sequence = 1U;
    firstBatch.commands.push_back(mfd::SetPageViewCommand {"tactical", mfd::PageViewState {}});
    ASSERT_TRUE(publisher.SubmitLatest(std::move(firstBatch)));

    {
        std::unique_lock lock(mutex);
        ASSERT_TRUE(condition.wait_for(
            lock,
            std::chrono::seconds {1},
            [&enteredSendCount]()
            {
                return enteredSendCount >= 1U;
            }));
    }

    mfd::CommandBatch secondBatch;
    secondBatch.sequence = 2U;
    secondBatch.commands.push_back(
        mfd::RemoveDynamicReticleCommand {mfd::DynamicReticleHandle {"radar", "trk_01"}});
    ASSERT_TRUE(publisher.SubmitLatest(std::move(secondBatch)));

    mfd::CommandBatch thirdBatch;
    thirdBatch.sequence = 3U;
    thirdBatch.commands.push_back(mfd::ActivatePageCommand {"radar"});
    ASSERT_TRUE(publisher.SubmitLatest(std::move(thirdBatch)));

    {
        std::lock_guard lock(mutex);
        releaseFirstSend = true;
    }
    condition.notify_all();

    publisher.Flush();

    std::lock_guard lock(mutex);
    ASSERT_EQ(deliveredBatches.size(), 2U);
    EXPECT_EQ(deliveredBatches[1].sequence, 3U);
    EXPECT_TRUE(ContainsCommandType<mfd::RemoveDynamicReticleCommand>(deliveredBatches[1]));
    EXPECT_TRUE(ContainsCommandType<mfd::ActivatePageCommand>(deliveredBatches[1]));
    EXPECT_FALSE(ContainsCommandType<mfd::SetPageViewCommand>(deliveredBatches[1]));
}

TEST(LatestBatchPublisherTests, NumericAndTextDynamicIdentifiersDoNotCollideDuringMerge)
{
    std::mutex mutex;
    std::condition_variable condition;
    bool releaseFirstSend = false;
    std::size_t enteredSendCount = 0U;
    std::vector<mfd::CommandBatch> deliveredBatches;

    mfd::client::LatestBatchPublisher publisher(
        [&mutex, &condition, &releaseFirstSend, &enteredSendCount, &deliveredBatches](const mfd::CommandBatch& batch)
        {
            std::unique_lock lock(mutex);
            ++enteredSendCount;
            deliveredBatches.push_back(batch);
            condition.notify_all();
            if (enteredSendCount == 1U)
            {
                condition.wait(
                    lock,
                    [&releaseFirstSend]()
                    {
                        return releaseFirstSend;
                    });
            }
            return true;
        });

    ASSERT_TRUE(publisher.SubmitLatest(MakeBatch(1U)));
    {
        std::unique_lock lock(mutex);
        ASSERT_TRUE(condition.wait_for(
            lock,
            std::chrono::seconds {1},
            [&enteredSendCount]()
            {
                return enteredSendCount >= 1U;
            }));
    }

    mfd::DynamicReticleHandle numericHandle;
    numericHandle.page = "radar";
    numericHandle.runtimeReticleId = 1U;
    mfd::CommandBatch numericBatch;
    numericBatch.sequence = 2U;
    numericBatch.mappingHash = "hash-alpha";
    numericBatch.commands.push_back(mfd::RemoveDynamicReticleCommand {numericHandle});
    ASSERT_TRUE(publisher.SubmitLatest(std::move(numericBatch)));

    mfd::DynamicReticleHandle textualHandle;
    textualHandle.page = "radar";
    textualHandle.reticleId = "1";
    mfd::CommandBatch textualBatch;
    textualBatch.sequence = 3U;
    textualBatch.mappingHash = "hash-alpha";
    textualBatch.commands.push_back(mfd::RemoveDynamicReticleCommand {textualHandle});
    ASSERT_TRUE(publisher.SubmitLatest(std::move(textualBatch)));

    {
        std::lock_guard lock(mutex);
        releaseFirstSend = true;
    }
    condition.notify_all();
    publisher.Flush();

    std::lock_guard lock(mutex);
    ASSERT_EQ(deliveredBatches.size(), 2U);
    std::size_t numericRemovalCount = 0U;
    std::size_t textualRemovalCount = 0U;
    for (const mfd::UserCommand& command : deliveredBatches[1].commands)
    {
        const auto* removal = std::get_if<mfd::RemoveDynamicReticleCommand>(&command);
        if (removal == nullptr)
        {
            continue;
        }

        if (removal->target.runtimeReticleId == 1U)
        {
            ++numericRemovalCount;
        }
        if (removal->target.reticleId == "1")
        {
            ++textualRemovalCount;
        }
    }

    EXPECT_EQ(numericRemovalCount, 1U);
    EXPECT_EQ(textualRemovalCount, 1U);
}

TEST(LatestBatchPublisherTests, PreservesPendingResetWindowCommandWhenMergingNewerSameHashBatch)
{
    std::mutex mutex;
    std::condition_variable condition;
    bool releaseFirstSend = false;
    std::size_t enteredSendCount = 0;
    std::vector<mfd::CommandBatch> deliveredBatches;

    mfd::client::LatestBatchPublisher publisher(
        [&mutex, &condition, &releaseFirstSend, &enteredSendCount, &deliveredBatches](const mfd::CommandBatch& batch)
        {
            std::unique_lock lock(mutex);
            ++enteredSendCount;
            deliveredBatches.push_back(batch);
            condition.notify_all();

            if (enteredSendCount == 1U)
            {
                condition.wait(
                    lock,
                    [&releaseFirstSend]()
                    {
                        return releaseFirstSend;
                    });
            }

            return true;
        });

    ASSERT_TRUE(publisher.IsReady());
    ASSERT_TRUE(publisher.SubmitLatest(MakeBatch(1U)));

    {
        std::unique_lock lock(mutex);
        ASSERT_TRUE(condition.wait_for(
            lock,
            std::chrono::seconds {1},
            [&enteredSendCount]()
            {
                return enteredSendCount >= 1U;
            }));
    }

    mfd::CommandBatch secondBatch;
    secondBatch.sequence = 2U;
    secondBatch.mappingHash = "hash-alpha";
    secondBatch.commands.push_back(mfd::ResetWindowCommand {});
    ASSERT_TRUE(publisher.SubmitLatest(std::move(secondBatch)));

    mfd::CommandBatch thirdBatch;
    thirdBatch.sequence = 3U;
    thirdBatch.mappingHash = "hash-alpha";
    thirdBatch.commands.push_back(mfd::ActivatePageCommand {"nav"});
    ASSERT_TRUE(publisher.SubmitLatest(std::move(thirdBatch)));

    {
        std::lock_guard lock(mutex);
        releaseFirstSend = true;
    }
    condition.notify_all();

    publisher.Flush();

    std::lock_guard lock(mutex);
    ASSERT_EQ(deliveredBatches.size(), 2U);
    EXPECT_EQ(deliveredBatches[1].sequence, 3U);
    ASSERT_EQ(deliveredBatches[1].commands.size(), 2U);
    ASSERT_NE(std::get_if<mfd::ResetWindowCommand>(&deliveredBatches[1].commands[0]), nullptr);
    ASSERT_NE(std::get_if<mfd::ActivatePageCommand>(&deliveredBatches[1].commands[1]), nullptr);
}

TEST(LatestBatchPublisherTests, NewestResetWindowCommandDropsOlderPendingDynamicLifecycleState)
{
    std::mutex mutex;
    std::condition_variable condition;
    bool releaseFirstSend = false;
    std::size_t enteredSendCount = 0;
    std::vector<mfd::CommandBatch> deliveredBatches;

    mfd::client::LatestBatchPublisher publisher(
        [&mutex, &condition, &releaseFirstSend, &enteredSendCount, &deliveredBatches](const mfd::CommandBatch& batch)
        {
            std::unique_lock lock(mutex);
            ++enteredSendCount;
            deliveredBatches.push_back(batch);
            condition.notify_all();

            if (enteredSendCount == 1U)
            {
                condition.wait(
                    lock,
                    [&releaseFirstSend]()
                    {
                        return releaseFirstSend;
                    });
            }

            return true;
        });

    ASSERT_TRUE(publisher.IsReady());
    ASSERT_TRUE(publisher.SubmitLatest(MakeBatch(1U)));

    {
        std::unique_lock lock(mutex);
        ASSERT_TRUE(condition.wait_for(
            lock,
            std::chrono::seconds {1},
            [&enteredSendCount]()
            {
                return enteredSendCount >= 1U;
            }));
    }

    mfd::CommandBatch secondBatch;
    secondBatch.sequence = 2U;
    secondBatch.mappingHash = "hash-alpha";
    secondBatch.commands.push_back(
        mfd::RemoveDynamicReticleCommand {mfd::DynamicReticleHandle {"radar", "trk_91", 11U, 9001U}});
    ASSERT_TRUE(publisher.SubmitLatest(std::move(secondBatch)));

    mfd::CommandBatch thirdBatch;
    thirdBatch.sequence = 3U;
    thirdBatch.mappingHash = "hash-alpha";
    thirdBatch.commands.push_back(mfd::ResetWindowCommand {});
    thirdBatch.commands.push_back(mfd::ActivatePageCommand {"radar"});
    ASSERT_TRUE(publisher.SubmitLatest(std::move(thirdBatch)));

    {
        std::lock_guard lock(mutex);
        releaseFirstSend = true;
    }
    condition.notify_all();

    publisher.Flush();

    std::lock_guard lock(mutex);
    ASSERT_EQ(deliveredBatches.size(), 2U);
    EXPECT_EQ(deliveredBatches[1].sequence, 3U);
    EXPECT_TRUE(ContainsCommandType<mfd::ResetWindowCommand>(deliveredBatches[1]));
    EXPECT_TRUE(ContainsCommandType<mfd::ActivatePageCommand>(deliveredBatches[1]));
    EXPECT_FALSE(ContainsCommandType<mfd::RemoveDynamicReticleCommand>(deliveredBatches[1]));
}

/**
 * @brief F01: a pending removal followed by an upsert of the same reticle is a lifecycle barrier.
 *
 * Formerly `NewDynamicReticleLifecycleStateOverridesPendingState`, which asserted that the upsert
 * alone was sent: the runtime then patched the removed instance instead of recreating it from its
 * template.
 */
TEST(LatestBatchPublisherTests, PendingRemovalIsSentBeforeTheUpsertThatRecreatesTheReticle)
{
    std::mutex mutex;
    std::condition_variable condition;
    bool releaseFirstSend = false;
    std::size_t enteredSendCount = 0;
    std::vector<mfd::CommandBatch> deliveredBatches;

    mfd::client::LatestBatchPublisher publisher(
        [&mutex, &condition, &releaseFirstSend, &enteredSendCount, &deliveredBatches](const mfd::CommandBatch& batch)
        {
            std::unique_lock lock(mutex);
            ++enteredSendCount;
            deliveredBatches.push_back(batch);
            condition.notify_all();

            if (enteredSendCount == 1U)
            {
                condition.wait(
                    lock,
                    [&releaseFirstSend]()
                    {
                        return releaseFirstSend;
                    });
            }

            return true;
        });

    ASSERT_TRUE(publisher.IsReady());

    ASSERT_TRUE(publisher.SubmitLatest(MakeBatch(1U)));

    {
        std::unique_lock lock(mutex);
        ASSERT_TRUE(condition.wait_for(
            lock,
            std::chrono::seconds {1},
            [&enteredSendCount]()
            {
                return enteredSendCount >= 1U;
            }));
    }

    mfd::CommandBatch secondBatch;
    secondBatch.sequence = 2U;
    secondBatch.commands.push_back(
        mfd::RemoveDynamicReticleCommand {mfd::DynamicReticleHandle {"radar", "trk_02"}});
    ASSERT_TRUE(publisher.SubmitLatest(std::move(secondBatch)));

    mfd::ReticlePatch patch;
    patch.visible = true;
    mfd::CommandBatch thirdBatch;
    thirdBatch.sequence = 3U;
    mfd::UpsertDynamicReticleCommand command;
    command.target = mfd::DynamicReticleHandle {"radar", "trk_02"};
    command.templateId = "radar_track";
    command.patch = patch;
    thirdBatch.commands.push_back(std::move(command));
    ASSERT_TRUE(publisher.SubmitLatest(std::move(thirdBatch)));

    {
        std::lock_guard lock(mutex);
        releaseFirstSend = true;
    }
    condition.notify_all();

    publisher.Flush();

    std::lock_guard lock(mutex);
    ASSERT_EQ(deliveredBatches.size(), 2U);
    ASSERT_EQ(deliveredBatches[1].commands.size(), 2U) << "the pending removal is lost";
    EXPECT_TRUE(std::holds_alternative<mfd::RemoveDynamicReticleCommand>(deliveredBatches[1].commands[0]));
    EXPECT_TRUE(std::holds_alternative<mfd::UpsertDynamicReticleCommand>(deliveredBatches[1].commands[1]));
}

TEST(LatestBatchPublisherTests, DoesNotCarryPendingDynamicLifecycleAcrossDifferentMappingHashes)
{
    std::mutex mutex;
    std::condition_variable condition;
    bool releaseFirstSend = false;
    std::size_t enteredSendCount = 0;
    std::vector<mfd::CommandBatch> deliveredBatches;

    mfd::client::LatestBatchPublisher publisher(
        [&mutex, &condition, &releaseFirstSend, &enteredSendCount, &deliveredBatches](const mfd::CommandBatch& batch)
        {
            std::unique_lock lock(mutex);
            ++enteredSendCount;
            deliveredBatches.push_back(batch);
            condition.notify_all();

            if (enteredSendCount == 1U)
            {
                condition.wait(
                    lock,
                    [&releaseFirstSend]()
                    {
                        return releaseFirstSend;
                    });
            }

            return true;
        });

    ASSERT_TRUE(publisher.IsReady());

    mfd::CommandBatch firstBatch;
    firstBatch.sequence = 1U;
    firstBatch.mappingHash = "hash-alpha";
    ASSERT_TRUE(publisher.SubmitLatest(std::move(firstBatch)));

    {
        std::unique_lock lock(mutex);
        ASSERT_TRUE(condition.wait_for(
            lock,
            std::chrono::seconds {1},
            [&enteredSendCount]()
            {
                return enteredSendCount >= 1U;
            }));
    }

    mfd::CommandBatch secondBatch;
    secondBatch.sequence = 2U;
    secondBatch.mappingHash = "hash-alpha";
    secondBatch.commands.push_back(
        mfd::RemoveDynamicReticleCommand {mfd::DynamicReticleHandle {"radar", "trk_42", 11U, 9001U}});
    ASSERT_TRUE(publisher.SubmitLatest(std::move(secondBatch)));

    mfd::CommandBatch thirdBatch;
    thirdBatch.sequence = 3U;
    thirdBatch.mappingHash = "hash-beta";
    thirdBatch.commands.push_back(mfd::ActivatePageCommand {"nav"});
    ASSERT_TRUE(publisher.SubmitLatest(std::move(thirdBatch)));

    {
        std::lock_guard lock(mutex);
        releaseFirstSend = true;
    }
    condition.notify_all();

    publisher.Flush();

    std::lock_guard lock(mutex);
    ASSERT_EQ(deliveredBatches.size(), 2U);
    EXPECT_EQ(deliveredBatches[1].sequence, 3U);
    EXPECT_EQ(deliveredBatches[1].mappingHash, "hash-beta");
    EXPECT_TRUE(ContainsCommandType<mfd::ActivatePageCommand>(deliveredBatches[1]));
    EXPECT_FALSE(ContainsCommandType<mfd::RemoveDynamicReticleCommand>(deliveredBatches[1]));
}

TEST(LatestBatchPublisherTests, PreservesGeneratedIdentifiersWhenFlatteningBulkDynamicUpdates)
{
    std::mutex mutex;
    std::condition_variable condition;
    bool releaseFirstSend = false;
    std::size_t enteredSendCount = 0;
    std::vector<mfd::CommandBatch> deliveredBatches;

    mfd::client::LatestBatchPublisher publisher(
        [&mutex, &condition, &releaseFirstSend, &enteredSendCount, &deliveredBatches](const mfd::CommandBatch& batch)
        {
            std::unique_lock lock(mutex);
            ++enteredSendCount;
            deliveredBatches.push_back(batch);
            condition.notify_all();

            if (enteredSendCount == 1U)
            {
                condition.wait(
                    lock,
                    [&releaseFirstSend]()
                    {
                        return releaseFirstSend;
                    });
            }

            return true;
        });

    ASSERT_TRUE(publisher.IsReady());
    ASSERT_TRUE(publisher.SubmitLatest(MakeBatch(1U)));

    {
        std::unique_lock lock(mutex);
        ASSERT_TRUE(condition.wait_for(
            lock,
            std::chrono::seconds {1},
            [&enteredSendCount]()
            {
                return enteredSendCount >= 1U;
            }));
    }

    mfd::ReticlePatch patch;
    patch.visible = true;

    mfd::DynamicReticleState state;
    state.reticleId = "trk_01";
    state.runtimeReticleId = 9001U;
    state.patch = patch;

    mfd::CommandBatch secondBatch;
    secondBatch.sequence = 2U;
    mfd::UpsertDynamicReticlesCommand bulkUpsert;
    bulkUpsert.page = "radar";
    bulkUpsert.pageId = 11U;
    bulkUpsert.templateId = "radar_track";
    bulkUpsert.templateTransportId = 77U;
    bulkUpsert.reticles.push_back(std::move(state));
    secondBatch.commands.push_back(std::move(bulkUpsert));
    ASSERT_TRUE(publisher.SubmitLatest(std::move(secondBatch)));

    mfd::CommandBatch thirdBatch;
    thirdBatch.sequence = 3U;
    thirdBatch.commands.push_back(mfd::ActivatePageCommand {"radar"});
    ASSERT_TRUE(publisher.SubmitLatest(std::move(thirdBatch)));

    {
        std::lock_guard lock(mutex);
        releaseFirstSend = true;
    }
    condition.notify_all();

    publisher.Flush();

    std::lock_guard lock(mutex);
    ASSERT_EQ(deliveredBatches.size(), 2U);
    ASSERT_EQ(deliveredBatches[1].commands.size(), 2U);

    const auto* upsert = std::get_if<mfd::UpsertDynamicReticleCommand>(&deliveredBatches[1].commands[0]);
    ASSERT_NE(upsert, nullptr);
    EXPECT_EQ(upsert->target.page, "radar");
    EXPECT_EQ(upsert->target.pageId, 11U);
    EXPECT_EQ(upsert->target.runtimeReticleId, 9001U);
    EXPECT_EQ(upsert->templateId, "radar_track");
    EXPECT_EQ(upsert->templateTransportId, 77U);
}

TEST(LatestBatchPublisherTests, PreservesPendingStaticReticleVisibilityDeltaWhenNewestBatchDoesNotRewriteIt)
{
    std::mutex mutex;
    std::condition_variable condition;
    bool releaseFirstSend = false;
    std::size_t enteredSendCount = 0;
    std::vector<mfd::CommandBatch> deliveredBatches;

    mfd::client::LatestBatchPublisher publisher(
        [&mutex, &condition, &releaseFirstSend, &enteredSendCount, &deliveredBatches](const mfd::CommandBatch& batch)
        {
            std::unique_lock lock(mutex);
            ++enteredSendCount;
            deliveredBatches.push_back(batch);
            condition.notify_all();

            if (enteredSendCount == 1U)
            {
                condition.wait(
                    lock,
                    [&releaseFirstSend]()
                    {
                        return releaseFirstSend;
                    });
            }

            return true;
        });

    ASSERT_TRUE(publisher.IsReady());
    ASSERT_TRUE(publisher.SubmitLatest(MakeBatch(1U)));

    {
        std::unique_lock lock(mutex);
        ASSERT_TRUE(condition.wait_for(
            lock,
            std::chrono::seconds {1},
            [&enteredSendCount]()
            {
                return enteredSendCount >= 1U;
            }));
    }

    mfd::ReticlePatch hiddenPatch;
    hiddenPatch.visible = false;
    mfd::CommandBatch secondBatch;
    secondBatch.sequence = 2U;
    secondBatch.mappingHash = "hash-alpha";
    secondBatch.commands.push_back(
        mfd::UpdateReticleCommand {mfd::StaticReticleHandle {"HUD", "fpmLimitX"}, hiddenPatch});
    ASSERT_TRUE(publisher.SubmitLatest(std::move(secondBatch)));

    mfd::CommandBatch thirdBatch;
    thirdBatch.sequence = 3U;
    thirdBatch.mappingHash = "hash-alpha";
    thirdBatch.commands.push_back(mfd::ActivatePageCommand {"HUD"});
    ASSERT_TRUE(publisher.SubmitLatest(std::move(thirdBatch)));

    {
        std::lock_guard lock(mutex);
        releaseFirstSend = true;
    }
    condition.notify_all();

    publisher.Flush();

    std::lock_guard lock(mutex);
    ASSERT_EQ(deliveredBatches.size(), 2U);
    EXPECT_EQ(deliveredBatches[1].sequence, 3U);
    EXPECT_TRUE(ContainsCommandType<mfd::ActivatePageCommand>(deliveredBatches[1]));

    const mfd::UpdateReticleCommand* carried = FindStaticReticleUpdate(deliveredBatches[1], "HUD", "fpmLimitX");
    ASSERT_NE(carried, nullptr);
    ASSERT_TRUE(carried->patch.visible.has_value());
    EXPECT_FALSE(carried->patch.visible.value());
}

TEST(LatestBatchPublisherTests, NewestStaticReticleVisibilityOverridesPendingStaticVisibility)
{
    std::mutex mutex;
    std::condition_variable condition;
    bool releaseFirstSend = false;
    std::size_t enteredSendCount = 0;
    std::vector<mfd::CommandBatch> deliveredBatches;

    mfd::client::LatestBatchPublisher publisher(
        [&mutex, &condition, &releaseFirstSend, &enteredSendCount, &deliveredBatches](const mfd::CommandBatch& batch)
        {
            std::unique_lock lock(mutex);
            ++enteredSendCount;
            deliveredBatches.push_back(batch);
            condition.notify_all();

            if (enteredSendCount == 1U)
            {
                condition.wait(
                    lock,
                    [&releaseFirstSend]()
                    {
                        return releaseFirstSend;
                    });
            }

            return true;
        });

    ASSERT_TRUE(publisher.IsReady());
    ASSERT_TRUE(publisher.SubmitLatest(MakeBatch(1U)));

    {
        std::unique_lock lock(mutex);
        ASSERT_TRUE(condition.wait_for(
            lock,
            std::chrono::seconds {1},
            [&enteredSendCount]()
            {
                return enteredSendCount >= 1U;
            }));
    }

    mfd::ReticlePatch shownPatch;
    shownPatch.visible = true;
    mfd::CommandBatch secondBatch;
    secondBatch.sequence = 2U;
    secondBatch.mappingHash = "hash-alpha";
    secondBatch.commands.push_back(
        mfd::UpdateReticleCommand {mfd::StaticReticleHandle {"HUD", "fpmLimitX"}, shownPatch});
    ASSERT_TRUE(publisher.SubmitLatest(std::move(secondBatch)));

    mfd::ReticlePatch hiddenPatch;
    hiddenPatch.visible = false;
    mfd::CommandBatch thirdBatch;
    thirdBatch.sequence = 3U;
    thirdBatch.mappingHash = "hash-alpha";
    thirdBatch.commands.push_back(
        mfd::UpdateReticleCommand {mfd::StaticReticleHandle {"HUD", "fpmLimitX"}, hiddenPatch});
    ASSERT_TRUE(publisher.SubmitLatest(std::move(thirdBatch)));

    {
        std::lock_guard lock(mutex);
        releaseFirstSend = true;
    }
    condition.notify_all();

    publisher.Flush();

    std::lock_guard lock(mutex);
    ASSERT_EQ(deliveredBatches.size(), 2U);
    EXPECT_EQ(deliveredBatches[1].sequence, 3U);
    EXPECT_EQ(CountStaticReticleUpdates(deliveredBatches[1], "HUD", "fpmLimitX"), 1U);

    const mfd::UpdateReticleCommand* update = FindStaticReticleUpdate(deliveredBatches[1], "HUD", "fpmLimitX");
    ASSERT_NE(update, nullptr);
    ASSERT_TRUE(update->patch.visible.has_value());
    EXPECT_FALSE(update->patch.visible.value());
}

TEST(LatestBatchPublisherTests, MergesPendingStaticReticlePatchFieldsWithoutOverridingNewestFields)
{
    std::mutex mutex;
    std::condition_variable condition;
    bool releaseFirstSend = false;
    std::size_t enteredSendCount = 0;
    std::vector<mfd::CommandBatch> deliveredBatches;

    mfd::client::LatestBatchPublisher publisher(
        [&mutex, &condition, &releaseFirstSend, &enteredSendCount, &deliveredBatches](const mfd::CommandBatch& batch)
        {
            std::unique_lock lock(mutex);
            ++enteredSendCount;
            deliveredBatches.push_back(batch);
            condition.notify_all();

            if (enteredSendCount == 1U)
            {
                condition.wait(
                    lock,
                    [&releaseFirstSend]()
                    {
                        return releaseFirstSend;
                    });
            }

            return true;
        });

    ASSERT_TRUE(publisher.IsReady());
    ASSERT_TRUE(publisher.SubmitLatest(MakeBatch(1U)));

    {
        std::unique_lock lock(mutex);
        ASSERT_TRUE(condition.wait_for(
            lock,
            std::chrono::seconds {1},
            [&enteredSendCount]()
            {
                return enteredSendCount >= 1U;
            }));
    }

    mfd::ReticlePatch pendingPatch;
    pendingPatch.visible = false;
    pendingPatch.position = mfd::Vec2 {0.1f, 0.2f};
    pendingPatch.primitivePatchesById[31].streamPlayback = mfd::StreamPlayback::Stop;
    pendingPatch.primitivePatchesById[32].streamPlayback = mfd::StreamPlayback::Pause;
    mfd::CommandBatch secondBatch;
    secondBatch.sequence = 2U;
    secondBatch.mappingHash = "hash-alpha";
    secondBatch.commands.push_back(
        mfd::UpdateReticleCommand {mfd::StaticReticleHandle {"HUD", "fpmLimitX"}, pendingPatch});
    ASSERT_TRUE(publisher.SubmitLatest(std::move(secondBatch)));

    mfd::ReticlePatch newestPatch;
    newestPatch.position = mfd::Vec2 {0.3f, 0.4f};
    newestPatch.primitivePatchesById[31].streamPlayback = mfd::StreamPlayback::Play;
    newestPatch.primitivePatchesById[32].visible = false;
    mfd::CommandBatch thirdBatch;
    thirdBatch.sequence = 3U;
    thirdBatch.mappingHash = "hash-alpha";
    thirdBatch.commands.push_back(
        mfd::UpdateReticleCommand {mfd::StaticReticleHandle {"HUD", "fpmLimitX"}, newestPatch});
    ASSERT_TRUE(publisher.SubmitLatest(std::move(thirdBatch)));

    {
        std::lock_guard lock(mutex);
        releaseFirstSend = true;
    }
    condition.notify_all();

    publisher.Flush();

    std::lock_guard lock(mutex);
    ASSERT_EQ(deliveredBatches.size(), 2U);
    EXPECT_EQ(CountStaticReticleUpdates(deliveredBatches[1], "HUD", "fpmLimitX"), 1U);

    const mfd::UpdateReticleCommand* update = FindStaticReticleUpdate(deliveredBatches[1], "HUD", "fpmLimitX");
    ASSERT_NE(update, nullptr);
    ASSERT_TRUE(update->patch.visible.has_value());
    EXPECT_FALSE(update->patch.visible.value());
    ASSERT_TRUE(update->patch.position.has_value());
    EXPECT_FLOAT_EQ(update->patch.position->x, 0.3f);
    EXPECT_FLOAT_EQ(update->patch.position->y, 0.4f);
    const auto& resumed = update->patch.primitivePatchesById.at(31);
    EXPECT_EQ(resumed.streamPlayback, mfd::StreamPlayback::Play);
    EXPECT_TRUE(resumed.streamStopToken.has_value());
    EXPECT_EQ(update->patch.primitivePatchesById.at(32).streamPlayback, mfd::StreamPlayback::Pause);
}

TEST(LatestBatchPublisherTests, DoesNotCarryPendingStaticReticleUpdatesAcrossDifferentMappingHashes)
{
    std::mutex mutex;
    std::condition_variable condition;
    bool releaseFirstSend = false;
    std::size_t enteredSendCount = 0;
    std::vector<mfd::CommandBatch> deliveredBatches;

    mfd::client::LatestBatchPublisher publisher(
        [&mutex, &condition, &releaseFirstSend, &enteredSendCount, &deliveredBatches](const mfd::CommandBatch& batch)
        {
            std::unique_lock lock(mutex);
            ++enteredSendCount;
            deliveredBatches.push_back(batch);
            condition.notify_all();

            if (enteredSendCount == 1U)
            {
                condition.wait(
                    lock,
                    [&releaseFirstSend]()
                    {
                        return releaseFirstSend;
                    });
            }

            return true;
        });

    ASSERT_TRUE(publisher.IsReady());

    mfd::CommandBatch firstBatch;
    firstBatch.sequence = 1U;
    firstBatch.mappingHash = "hash-alpha";
    ASSERT_TRUE(publisher.SubmitLatest(std::move(firstBatch)));

    {
        std::unique_lock lock(mutex);
        ASSERT_TRUE(condition.wait_for(
            lock,
            std::chrono::seconds {1},
            [&enteredSendCount]()
            {
                return enteredSendCount >= 1U;
            }));
    }

    mfd::ReticlePatch hiddenPatch;
    hiddenPatch.visible = false;
    mfd::CommandBatch secondBatch;
    secondBatch.sequence = 2U;
    secondBatch.mappingHash = "hash-alpha";
    secondBatch.commands.push_back(
        mfd::UpdateReticleCommand {mfd::StaticReticleHandle {"HUD", "fpmLimitX"}, hiddenPatch});
    ASSERT_TRUE(publisher.SubmitLatest(std::move(secondBatch)));

    mfd::CommandBatch thirdBatch;
    thirdBatch.sequence = 3U;
    thirdBatch.mappingHash = "hash-beta";
    thirdBatch.commands.push_back(mfd::ActivatePageCommand {"HUD"});
    ASSERT_TRUE(publisher.SubmitLatest(std::move(thirdBatch)));

    {
        std::lock_guard lock(mutex);
        releaseFirstSend = true;
    }
    condition.notify_all();

    publisher.Flush();

    std::lock_guard lock(mutex);
    ASSERT_EQ(deliveredBatches.size(), 2U);
    EXPECT_EQ(deliveredBatches[1].sequence, 3U);
    EXPECT_EQ(deliveredBatches[1].mappingHash, "hash-beta");
    EXPECT_TRUE(ContainsCommandType<mfd::ActivatePageCommand>(deliveredBatches[1]));
    EXPECT_EQ(FindStaticReticleUpdate(deliveredBatches[1], "HUD", "fpmLimitX"), nullptr);
}

TEST(LatestBatchPublisherTests, NewestResetWindowCommandDropsOlderPendingStaticReticleUpdate)
{
    std::mutex mutex;
    std::condition_variable condition;
    bool releaseFirstSend = false;
    std::size_t enteredSendCount = 0;
    std::vector<mfd::CommandBatch> deliveredBatches;

    mfd::client::LatestBatchPublisher publisher(
        [&mutex, &condition, &releaseFirstSend, &enteredSendCount, &deliveredBatches](const mfd::CommandBatch& batch)
        {
            std::unique_lock lock(mutex);
            ++enteredSendCount;
            deliveredBatches.push_back(batch);
            condition.notify_all();

            if (enteredSendCount == 1U)
            {
                condition.wait(
                    lock,
                    [&releaseFirstSend]()
                    {
                        return releaseFirstSend;
                    });
            }

            return true;
        });

    ASSERT_TRUE(publisher.IsReady());
    ASSERT_TRUE(publisher.SubmitLatest(MakeBatch(1U)));

    {
        std::unique_lock lock(mutex);
        ASSERT_TRUE(condition.wait_for(
            lock,
            std::chrono::seconds {1},
            [&enteredSendCount]()
            {
                return enteredSendCount >= 1U;
            }));
    }

    mfd::ReticlePatch hiddenPatch;
    hiddenPatch.visible = false;
    mfd::CommandBatch secondBatch;
    secondBatch.sequence = 2U;
    secondBatch.mappingHash = "hash-alpha";
    secondBatch.commands.push_back(
        mfd::UpdateReticleCommand {mfd::StaticReticleHandle {"HUD", "fpmLimitX"}, hiddenPatch});
    ASSERT_TRUE(publisher.SubmitLatest(std::move(secondBatch)));

    mfd::CommandBatch thirdBatch;
    thirdBatch.sequence = 3U;
    thirdBatch.mappingHash = "hash-alpha";
    thirdBatch.commands.push_back(mfd::ResetWindowCommand {});
    ASSERT_TRUE(publisher.SubmitLatest(std::move(thirdBatch)));

    {
        std::lock_guard lock(mutex);
        releaseFirstSend = true;
    }
    condition.notify_all();

    publisher.Flush();

    std::lock_guard lock(mutex);
    ASSERT_EQ(deliveredBatches.size(), 2U);
    EXPECT_EQ(deliveredBatches[1].sequence, 3U);
    EXPECT_TRUE(ContainsCommandType<mfd::ResetWindowCommand>(deliveredBatches[1]));
    EXPECT_EQ(FindStaticReticleUpdate(deliveredBatches[1], "HUD", "fpmLimitX"), nullptr);
}

TEST(LatestBatchPublisherTests, NewestGeneratedPrimitivePatchOverridesPendingNamedPrimitivePatch)
{
    std::mutex mutex;
    std::condition_variable condition;
    bool releaseFirstSend = false;
    std::size_t enteredSendCount = 0;
    std::vector<mfd::CommandBatch> deliveredBatches;

    mfd::client::LatestBatchPublisher publisher(
        [&mutex, &condition, &releaseFirstSend, &enteredSendCount, &deliveredBatches](const mfd::CommandBatch& batch)
        {
            std::unique_lock lock(mutex);
            ++enteredSendCount;
            deliveredBatches.push_back(batch);
            condition.notify_all();

            if (enteredSendCount == 1U)
            {
                condition.wait(
                    lock,
                    [&releaseFirstSend]()
                    {
                        return releaseFirstSend;
                    });
            }

            return true;
        });

    ASSERT_TRUE(publisher.IsReady());
    ASSERT_TRUE(publisher.SubmitLatest(MakeBatch(1U)));

    {
        std::unique_lock lock(mutex);
        ASSERT_TRUE(condition.wait_for(
            lock,
            std::chrono::seconds {1},
            [&enteredSendCount]()
            {
                return enteredSendCount >= 1U;
            }));
    }

    mfd::PrimitivePatch namedPrimitive;
    namedPrimitive.visible = false;
    mfd::ReticlePatch pendingPatch;
    pendingPatch.primitivePatches.emplace("limitLine", namedPrimitive);
    mfd::CommandBatch secondBatch;
    secondBatch.sequence = 2U;
    secondBatch.mappingHash = "hash-alpha";
    secondBatch.commands.push_back(
        mfd::UpdateReticleCommand {mfd::StaticReticleHandle {"HUD", "fpmLimitX"}, pendingPatch});
    ASSERT_TRUE(publisher.SubmitLatest(std::move(secondBatch)));

    mfd::PrimitivePatch generatedPrimitive;
    generatedPrimitive.visible = true;
    mfd::ReticlePatch newestPatch;
    newestPatch.primitivePatchesById.emplace(42U, generatedPrimitive);
    mfd::CommandBatch thirdBatch;
    thirdBatch.sequence = 3U;
    thirdBatch.mappingHash = "hash-alpha";
    thirdBatch.commands.push_back(
        mfd::UpdateReticleCommand {mfd::StaticReticleHandle {"HUD", "fpmLimitX"}, newestPatch});
    ASSERT_TRUE(publisher.SubmitLatest(std::move(thirdBatch)));

    {
        std::lock_guard lock(mutex);
        releaseFirstSend = true;
    }
    condition.notify_all();

    publisher.Flush();

    std::lock_guard lock(mutex);
    ASSERT_EQ(deliveredBatches.size(), 2U);
    const mfd::CommandBatch& finalBatch = deliveredBatches[1];
    EXPECT_EQ(finalBatch.sequence, 3U);

    std::optional<std::size_t> namedIndex;
    std::optional<std::size_t> generatedIndex;
    for (std::size_t index = 0; index < finalBatch.commands.size(); ++index)
    {
        const auto* update = std::get_if<mfd::UpdateReticleCommand>(&finalBatch.commands[index]);
        if (update == nullptr || update->target.page != "HUD" || update->target.reticle != "fpmLimitX")
        {
            continue;
        }

        if (!update->patch.primitivePatches.empty())
        {
            namedIndex = index;
        }
        if (!update->patch.primitivePatchesById.empty())
        {
            generatedIndex = index;
        }
    }

    ASSERT_TRUE(namedIndex.has_value());
    ASSERT_TRUE(generatedIndex.has_value());
    // The pending named delta must never share a command with the newest generated-id
    // delta, and it must be applied strictly before it so "latest wins" survives
    // transport normalization.
    EXPECT_NE(*namedIndex, *generatedIndex);
    EXPECT_LT(*namedIndex, *generatedIndex);

    const auto& generatedCommand = std::get<mfd::UpdateReticleCommand>(finalBatch.commands[*generatedIndex]);
    EXPECT_TRUE(generatedCommand.patch.primitivePatches.empty());
    const auto generatedEntry = generatedCommand.patch.primitivePatchesById.find(42U);
    ASSERT_NE(generatedEntry, generatedCommand.patch.primitivePatchesById.end());
    ASSERT_TRUE(generatedEntry->second.visible.has_value());
    EXPECT_TRUE(generatedEntry->second.visible.value());

    const auto& namedCommand = std::get<mfd::UpdateReticleCommand>(finalBatch.commands[*namedIndex]);
    EXPECT_TRUE(namedCommand.patch.primitivePatchesById.empty());
    const auto namedEntry = namedCommand.patch.primitivePatches.find("limitLine");
    ASSERT_NE(namedEntry, namedCommand.patch.primitivePatches.end());
    ASSERT_TRUE(namedEntry->second.visible.has_value());
    EXPECT_FALSE(namedEntry->second.visible.value());
}

TEST(LatestBatchPublisherTests, NewestNamedPrimitivePatchOverridesPendingGeneratedPrimitivePatch)
{
    std::mutex mutex;
    std::condition_variable condition;
    bool releaseFirstSend = false;
    std::size_t enteredSendCount = 0;
    std::vector<mfd::CommandBatch> deliveredBatches;

    mfd::client::LatestBatchPublisher publisher(
        [&mutex, &condition, &releaseFirstSend, &enteredSendCount, &deliveredBatches](const mfd::CommandBatch& batch)
        {
            std::unique_lock lock(mutex);
            ++enteredSendCount;
            deliveredBatches.push_back(batch);
            condition.notify_all();

            if (enteredSendCount == 1U)
            {
                condition.wait(
                    lock,
                    [&releaseFirstSend]()
                    {
                        return releaseFirstSend;
                    });
            }

            return true;
        });

    ASSERT_TRUE(publisher.IsReady());
    ASSERT_TRUE(publisher.SubmitLatest(MakeBatch(1U)));

    {
        std::unique_lock lock(mutex);
        ASSERT_TRUE(condition.wait_for(
            lock,
            std::chrono::seconds {1},
            [&enteredSendCount]()
            {
                return enteredSendCount >= 1U;
            }));
    }

    mfd::PrimitivePatch generatedPrimitive;
    generatedPrimitive.visible = false;
    mfd::ReticlePatch pendingPatch;
    pendingPatch.primitivePatchesById.emplace(42U, generatedPrimitive);
    mfd::CommandBatch secondBatch;
    secondBatch.sequence = 2U;
    secondBatch.mappingHash = "hash-alpha";
    secondBatch.commands.push_back(
        mfd::UpdateReticleCommand {mfd::StaticReticleHandle {"HUD", "fpmLimitX"}, pendingPatch});
    ASSERT_TRUE(publisher.SubmitLatest(std::move(secondBatch)));

    mfd::PrimitivePatch namedPrimitive;
    namedPrimitive.visible = true;
    mfd::ReticlePatch newestPatch;
    newestPatch.primitivePatches.emplace("limitLine", namedPrimitive);
    mfd::CommandBatch thirdBatch;
    thirdBatch.sequence = 3U;
    thirdBatch.mappingHash = "hash-alpha";
    thirdBatch.commands.push_back(
        mfd::UpdateReticleCommand {mfd::StaticReticleHandle {"HUD", "fpmLimitX"}, newestPatch});
    ASSERT_TRUE(publisher.SubmitLatest(std::move(thirdBatch)));

    {
        std::lock_guard lock(mutex);
        releaseFirstSend = true;
    }
    condition.notify_all();

    publisher.Flush();

    std::lock_guard lock(mutex);
    ASSERT_EQ(deliveredBatches.size(), 2U);
    const mfd::CommandBatch& finalBatch = deliveredBatches[1];
    EXPECT_EQ(finalBatch.sequence, 3U);

    std::optional<std::size_t> namedIndex;
    std::optional<std::size_t> generatedIndex;
    for (std::size_t index = 0; index < finalBatch.commands.size(); ++index)
    {
        const auto* update = std::get_if<mfd::UpdateReticleCommand>(&finalBatch.commands[index]);
        if (update == nullptr || update->target.page != "HUD" || update->target.reticle != "fpmLimitX")
        {
            continue;
        }

        if (!update->patch.primitivePatches.empty())
        {
            namedIndex = index;
        }
        if (!update->patch.primitivePatchesById.empty())
        {
            generatedIndex = index;
        }
    }

    ASSERT_TRUE(namedIndex.has_value());
    ASSERT_TRUE(generatedIndex.has_value());
    // Symmetric case: the newest named delta must not be overridden by the pending
    // generated-id delta, so the pending generated-id command is applied before it.
    EXPECT_NE(*namedIndex, *generatedIndex);
    EXPECT_LT(*generatedIndex, *namedIndex);

    const auto& namedCommand = std::get<mfd::UpdateReticleCommand>(finalBatch.commands[*namedIndex]);
    EXPECT_TRUE(namedCommand.patch.primitivePatchesById.empty());
    const auto namedEntry = namedCommand.patch.primitivePatches.find("limitLine");
    ASSERT_NE(namedEntry, namedCommand.patch.primitivePatches.end());
    ASSERT_TRUE(namedEntry->second.visible.has_value());
    EXPECT_TRUE(namedEntry->second.visible.value());

    const auto& generatedCommand = std::get<mfd::UpdateReticleCommand>(finalBatch.commands[*generatedIndex]);
    EXPECT_TRUE(generatedCommand.patch.primitivePatches.empty());
    const auto generatedEntry = generatedCommand.patch.primitivePatchesById.find(42U);
    ASSERT_NE(generatedEntry, generatedCommand.patch.primitivePatchesById.end());
    ASSERT_TRUE(generatedEntry->second.visible.has_value());
    EXPECT_FALSE(generatedEntry->second.visible.value());
}

TEST(LatestBatchPublisherTests, PreservesPendingTrueHorizonVisibleDeltaWhenNewestBatchDoesNotRewriteIt)
{
    std::mutex mutex;
    std::condition_variable condition;
    bool releaseFirstSend = false;
    std::size_t enteredSendCount = 0;
    std::vector<mfd::CommandBatch> deliveredBatches;

    mfd::client::LatestBatchPublisher publisher(
        [&mutex, &condition, &releaseFirstSend, &enteredSendCount, &deliveredBatches](const mfd::CommandBatch& batch)
        {
            std::unique_lock lock(mutex);
            ++enteredSendCount;
            deliveredBatches.push_back(batch);
            condition.notify_all();

            if (enteredSendCount == 1U)
            {
                condition.wait(
                    lock,
                    [&releaseFirstSend]()
                    {
                        return releaseFirstSend;
                    });
            }

            return true;
        });

    ASSERT_TRUE(publisher.IsReady());
    ASSERT_TRUE(publisher.SubmitLatest(MakeBatch(1U)));

    {
        std::unique_lock lock(mutex);
        ASSERT_TRUE(condition.wait_for(
            lock,
            std::chrono::seconds {1},
            [&enteredSendCount]()
            {
                return enteredSendCount >= 1U;
            }));
    }

    mfd::ReticlePatch shownPatch;
    shownPatch.visible = true;
    mfd::CommandBatch secondBatch;
    secondBatch.sequence = 2U;
    secondBatch.mappingHash = "hash-alpha";
    secondBatch.commands.push_back(
        mfd::UpdateReticleCommand {mfd::StaticReticleHandle {"HUD", "trueHorizon"}, shownPatch});
    ASSERT_TRUE(publisher.SubmitLatest(std::move(secondBatch)));

    mfd::CommandBatch thirdBatch;
    thirdBatch.sequence = 3U;
    thirdBatch.mappingHash = "hash-alpha";
    thirdBatch.commands.push_back(mfd::ActivatePageCommand {"HUD"});
    ASSERT_TRUE(publisher.SubmitLatest(std::move(thirdBatch)));

    {
        std::lock_guard lock(mutex);
        releaseFirstSend = true;
    }
    condition.notify_all();

    publisher.Flush();

    std::lock_guard lock(mutex);
    ASSERT_EQ(deliveredBatches.size(), 2U);
    EXPECT_EQ(deliveredBatches[1].sequence, 3U);
    EXPECT_TRUE(ContainsCommandType<mfd::ActivatePageCommand>(deliveredBatches[1]));

    const mfd::UpdateReticleCommand* carried = FindStaticReticleUpdate(deliveredBatches[1], "HUD", "trueHorizon");
    ASSERT_NE(carried, nullptr);
    ASSERT_TRUE(carried->patch.visible.has_value());
    EXPECT_TRUE(carried->patch.visible.value());
}


/**
 * @brief Verifies the vector overload forwards both sequence and command payload unchanged.
 */
TEST(LatestBatchPublisherTests, SubmitLatestVectorOverloadPreservesSequenceAndCommands)
{
    std::mutex mutex;
    std::condition_variable condition;
    mfd::CommandBatch delivered;
    bool deliveredReady = false;

    mfd::client::LatestBatchPublisher publisher(
        [&mutex, &condition, &delivered, &deliveredReady](const mfd::CommandBatch& batch)
        {
            {
                std::lock_guard lock(mutex);
                delivered = batch;
                deliveredReady = true;
            }
            condition.notify_all();
            return true;
        });

    std::vector<mfd::UserCommand> commands;
    commands.push_back(mfd::ActivatePageCommand {"radar"});

    ASSERT_TRUE(publisher.SubmitLatest(std::move(commands), 77U));
    publisher.Flush();

    std::lock_guard lock(mutex);
    ASSERT_TRUE(deliveredReady);
    EXPECT_EQ(delivered.sequence, 77U);
    ASSERT_EQ(delivered.commands.size(), 1U);
    const auto* activate = std::get_if<mfd::ActivatePageCommand>(&delivered.commands.front());
    ASSERT_NE(activate, nullptr);
    EXPECT_EQ(activate->page, "radar");
}

/**
 * @brief Ensures construction without a send callback is rejected with a stable readiness error.
 */
TEST(LatestBatchPublisherTests, ReportsNotReadyWhenSendCallbackIsMissing)
{
    mfd::client::LatestBatchPublisher publisher({}, {});

    EXPECT_FALSE(publisher.IsReady());
    EXPECT_EQ(publisher.LastError(), "Latest batch publisher requires a valid send callback");

    EXPECT_FALSE(publisher.SubmitLatest(MakeBatch(1U)));
    EXPECT_EQ(publisher.LastError(), "Latest batch publisher requires a valid send callback");
}

/**
 * @brief Ensures a rejected submission cannot consume generator dirty state.
 */
TEST(LatestBatchPublisherTests, DoesNotInvokeBatchBuilderAfterStop)
{
    mfd::client::LatestBatchPublisher publisher(
        [](const mfd::CommandBatch&)
        {
            return true;
        });
    publisher.Stop();

    bool builderInvoked = false;
    EXPECT_FALSE(publisher.SubmitLatest(
        [&builderInvoked]()
        {
            builderInvoked = true;
            return MakeBatch(91U);
        }));

    EXPECT_FALSE(builderInvoked);
    EXPECT_EQ(publisher.LastError(), "Latest batch publisher has been stopped");
}

TEST(LatestBatchPublisherTests, DynamicStreamControlsSurviveBulkDeltasAndRepeatedRetries)
{
    ScriptedTransport transport({}, false);
    mfd::client::LatestBatchPublisher publisher(
        [&transport](const mfd::CommandBatch& batch) { return transport.Send(batch); });
    transport.ArmRunawayGuard(publisher, kRunawayAttemptLimit);
    mfd::UpsertDynamicReticlesCommand bulk;
    bulk.page = "HUD";
    bulk.templateId = "camera";
    mfd::DynamicReticleState state;
    state.runtimeReticleId = 123;
    state.patch.position = mfd::Vec2 {0.1f, 0.2f};
    state.patch.primitivePatchesById[31].streamPlayback = mfd::StreamPlayback::Stop;
    state.patch.primitivePatchesById[32].streamPlayback = mfd::StreamPlayback::Pause;
    bulk.reticles.push_back(state);
    auto batch = MakeBatch(1);
    batch.commands.push_back(bulk);
    ASSERT_TRUE(publisher.SubmitLatest(std::move(batch)));
    publisher.Flush();

    bulk.reticles[0].patch = {};
    bulk.reticles[0].patch.primitivePatchesById[31].streamPlayback = mfd::StreamPlayback::Play;
    batch = MakeBatch(2);
    batch.commands.push_back(bulk);
    ASSERT_TRUE(publisher.SubmitLatest(std::move(batch)));
    publisher.Flush();

    // The position of the failed batch is still undelivered and no newer one replaced it yet.
    const mfd::CommandBatch firstRetry = LastAttempt(transport);
    const mfd::ReticlePatch* retried = FindBulkDynamicPatch(firstRetry, 123U);
    ASSERT_NE(retried, nullptr);
    ASSERT_TRUE(retried->position.has_value());
    EXPECT_FLOAT_EQ(retried->position->x, 0.1f);

    bulk.reticles[0].patch = {};
    bulk.reticles[0].patch.position = mfd::Vec2 {0.8f, 0.9f};
    for (std::uint32_t sequence = 3; sequence < 10; ++sequence)
    {
        batch = MakeBatch(sequence);
        batch.commands.push_back(bulk);
        ASSERT_TRUE(publisher.SubmitLatest(std::move(batch)));
        publisher.Flush();
    }
    const mfd::CommandBatch attempted = LastAttempt(transport);
    // Stream controls and the newest delta travel in the same bulk entry: repeated retries
    // neither lose a control nor grow the batch.
    ASSERT_EQ(attempted.commands.size(), 1U);
    const auto* delta = std::get_if<mfd::UpsertDynamicReticlesCommand>(&attempted.commands.front());
    ASSERT_NE(delta, nullptr);
    ASSERT_EQ(delta->reticles.size(), 1U);
    const mfd::ReticlePatch& merged = delta->reticles[0].patch;
    EXPECT_EQ(merged.primitivePatchesById.at(31).streamPlayback, mfd::StreamPlayback::Play);
    EXPECT_TRUE(merged.primitivePatchesById.at(31).streamStopToken.has_value());
    EXPECT_EQ(merged.primitivePatchesById.at(32).streamPlayback, mfd::StreamPlayback::Pause);
    ASSERT_TRUE(merged.position.has_value());
    EXPECT_FLOAT_EQ(merged.position->x, 0.8f);
}

TEST(LatestBatchPublisherTests, DynamicStreamNameAndIdControlsKeepChronologicalOrder)
{
    ScriptedTransport transport({}, false);
    mfd::client::LatestBatchPublisher publisher(
        [&transport](const mfd::CommandBatch& batch) { return transport.Send(batch); });
    transport.ArmRunawayGuard(publisher, kRunawayAttemptLimit);
    mfd::UpsertDynamicReticleCommand update;
    update.target = {"HUD", "camera1"};
    update.templateId = "camera";
    update.patch.primitivePatches["screen"].streamPlayback = mfd::StreamPlayback::Stop;
    auto batch = MakeBatch(1);
    batch.commands.push_back(update);
    update.patch = {};
    update.patch.primitivePatchesById[31].streamPlayback = mfd::StreamPlayback::Play;
    batch.commands.push_back(update);
    ASSERT_TRUE(publisher.SubmitLatest(std::move(batch)));
    publisher.Flush();
    update.patch = {};
    update.patch.visible = false;
    batch = MakeBatch(2);
    batch.commands.push_back(update);
    ASSERT_TRUE(publisher.SubmitLatest(std::move(batch)));
    publisher.Flush();
    const mfd::CommandBatch attempted = LastAttempt(transport);
    ASSERT_EQ(attempted.commands.size(), 3U);
    const auto& stopped = std::get<mfd::UpsertDynamicReticleCommand>(attempted.commands[0]);
    const auto& resumed = std::get<mfd::UpsertDynamicReticleCommand>(attempted.commands[1]);
    EXPECT_EQ(stopped.patch.primitivePatches.at("screen").streamPlayback, mfd::StreamPlayback::Stop);
    EXPECT_EQ(resumed.patch.primitivePatchesById.at(31).streamPlayback, mfd::StreamPlayback::Play);
    EXPECT_EQ(std::get<mfd::UpsertDynamicReticleCommand>(attempted.commands[2]).patch.visible, false);
}

TEST(LatestBatchPublisherTests, DynamicStreamControlsDoNotCrossRemoveRecreateOrTemplateChange)
{
    for (const bool removeBeforeRecreate : {false, true})
    {
        ScriptedTransport transport({}, false);
        mfd::client::LatestBatchPublisher publisher(
            [&transport](const mfd::CommandBatch& batch) { return transport.Send(batch); });
        transport.ArmRunawayGuard(publisher, kRunawayAttemptLimit);
        mfd::UpsertDynamicReticleCommand update;
        update.target = {"HUD", "camera1"};
        update.templateId = "camera";
        update.patch.primitivePatchesById[31].streamPlayback = mfd::StreamPlayback::Stop;
        auto batch = MakeBatch(1);
        batch.commands.push_back(update);
        ASSERT_TRUE(publisher.SubmitLatest(std::move(batch)));
        publisher.Flush();
        batch = MakeBatch(2);
        if (removeBeforeRecreate)
            batch.commands.push_back(mfd::RemoveDynamicReticleCommand {update.target});
        else
            update.templateId = "otherCamera";
        update.patch = {};
        update.patch.visible = true;
        batch.commands.push_back(update);
        ASSERT_TRUE(publisher.SubmitLatest(std::move(batch)));
        publisher.Flush();
        const mfd::CommandBatch attempted = LastAttempt(transport);
        // F01: before the removal, a patch-less upsert keeps the instance the failed batch may
        // have created, so the removal finds it; it carries no stream control.
        ASSERT_EQ(attempted.commands.size(), removeBeforeRecreate ? 3U : 1U);
        for (const mfd::UpsertDynamicReticleCommand& sent : ListCommands<mfd::UpsertDynamicReticleCommand>(attempted))
        {
            EXPECT_TRUE(sent.patch.primitivePatchesById.empty());
        }
    }
}

/**
 * @brief A dynamic delta refused by the transport is delivered with the next delta of the same reticle.
 */
TEST(LatestBatchPublisherTests, PendingDynamicDecorationSurvivesAFailedSendFollowedByAMove)
{
    std::size_t sendCount = 0U;
    mfd::CommandBatch delivered;
    mfd::client::LatestBatchPublisher publisher([&sendCount, &delivered](const mfd::CommandBatch& batch)
    {
        ++sendCount;
        if (sendCount == 1U)
        {
            return false;
        }
        delivered = batch;
        return true;
    });

    mfd::UpsertDynamicReticleCommand upsert = MakeTrackUpsert();
    upsert.patch.primitivePatchesById[kTrackLabelPrimitiveId].textDecoration.crossed = true;
    ASSERT_TRUE(publisher.SubmitLatest(MakeBatchOf(1U, upsert)));
    publisher.Flush();

    upsert.patch = {};
    upsert.patch.position = mfd::Vec2 {0.3f, 0.4f};
    ASSERT_TRUE(publisher.SubmitLatest(MakeBatchOf(2U, upsert)));
    publisher.Flush();

    ASSERT_EQ(sendCount, 2U);
    EXPECT_EQ(delivered.sequence, 2U);
    const std::vector<mfd::ReticlePatch> patches = ListDynamicUpsertPatches(delivered);
    ASSERT_EQ(patches.size(), 1U) << "the pending delta is folded into the newest upsert, not sent beside it";
    ASSERT_TRUE(patches[0].position.has_value());
    EXPECT_FLOAT_EQ(patches[0].position->x, 0.3f);
    EXPECT_TRUE(HasCrossedTrackLabel(patches[0])) << "the pending decoration delta is lost";
}

/**
 * @brief The fold keeps every kind of field sent once: reticle scalars, primitive text and colour.
 */
TEST(LatestBatchPublisherTests, PendingDynamicTextColorAndVisibilitySurviveAFailedSend)
{
    mfd::CommandBatch attempted;
    mfd::client::LatestBatchPublisher publisher([&attempted](const mfd::CommandBatch& batch)
    {
        attempted = batch;
        return false;
    });

    mfd::UpsertDynamicReticleCommand upsert = MakeTrackUpsert();
    upsert.patch.visible = false;
    upsert.patch.colorPreset = mfd::ColorPreset::Green;
    upsert.patch.primitivePatchesById[kTrackLabelPrimitiveId].text = "A1";
    upsert.patch.primitivePatchesById[kTrackLabelPrimitiveId].color = mfd::ColorRgba {255, 0, 0, 255};
    ASSERT_TRUE(publisher.SubmitLatest(MakeBatchOf(1U, upsert)));
    publisher.Flush();

    upsert.patch = {};
    upsert.patch.position = mfd::Vec2 {0.3f, 0.4f};
    ASSERT_TRUE(publisher.SubmitLatest(MakeBatchOf(2U, upsert)));
    publisher.Flush();

    const std::vector<mfd::ReticlePatch> patches = ListDynamicUpsertPatches(attempted);
    ASSERT_EQ(patches.size(), 1U);
    EXPECT_TRUE(patches[0].position.has_value());
    EXPECT_EQ(patches[0].visible, std::optional<bool> {false}) << "the pending visibility delta is lost";
    EXPECT_EQ(patches[0].colorPreset, std::optional<mfd::ColorPreset> {mfd::ColorPreset::Green});
    const auto label = patches[0].primitivePatchesById.find(kTrackLabelPrimitiveId);
    ASSERT_NE(label, patches[0].primitivePatchesById.end()) << "the pending primitive delta is lost";
    EXPECT_EQ(label->second.text, std::optional<std::string> {"A1"});
    ASSERT_TRUE(label->second.color.has_value());
    EXPECT_EQ(label->second.color->r, 255);
}

/**
 * @brief Bulk upserts are reconciled reticle by reticle, whatever subset each batch lists.
 */
TEST(LatestBatchPublisherTests, PendingBulkDynamicDeltasAreFoldedPerReticle)
{
    mfd::CommandBatch attempted;
    mfd::client::LatestBatchPublisher publisher([&attempted](const mfd::CommandBatch& batch)
    {
        attempted = batch;
        return false;
    });

    mfd::UpsertDynamicReticlesCommand pending = MakeTrackBulkUpsert({101U, 103U});
    pending.reticles[0].patch.primitivePatchesById[kTrackLabelPrimitiveId].textDecoration.crossed = true;
    pending.reticles[1].patch.primitivePatchesById[kTrackLabelPrimitiveId].text = "C3";
    ASSERT_TRUE(publisher.SubmitLatest(MakeBatchOf(1U, pending)));
    publisher.Flush();

    mfd::UpsertDynamicReticlesCommand newest = MakeTrackBulkUpsert({102U, 101U});
    newest.reticles[0].patch.position = mfd::Vec2 {0.2f, 0.2f};
    newest.reticles[1].patch.position = mfd::Vec2 {0.1f, 0.1f};
    ASSERT_TRUE(publisher.SubmitLatest(MakeBatchOf(2U, newest)));
    publisher.Flush();

    ASSERT_EQ(attempted.commands.size(), 2U);
    const auto* carried = std::get_if<mfd::UpsertDynamicReticleCommand>(&attempted.commands[0]);
    ASSERT_NE(carried, nullptr) << "a reticle absent from the newest batch is carried before it";
    EXPECT_EQ(carried->target.runtimeReticleId, 103U);
    EXPECT_EQ(carried->patch.primitivePatchesById.at(kTrackLabelPrimitiveId).text, std::optional<std::string> {"C3"});

    const auto* merged = std::get_if<mfd::UpsertDynamicReticlesCommand>(&attempted.commands[1]);
    ASSERT_NE(merged, nullptr);
    ASSERT_EQ(merged->reticles.size(), 2U);
    const mfd::ReticlePatch* first = FindBulkDynamicPatch(attempted, 101U);
    ASSERT_NE(first, nullptr);
    EXPECT_TRUE(first->position.has_value());
    EXPECT_TRUE(HasCrossedTrackLabel(*first)) << "the pending decoration delta is lost";
    const mfd::ReticlePatch* second = FindBulkDynamicPatch(attempted, 102U);
    ASSERT_NE(second, nullptr);
    EXPECT_TRUE(second->position.has_value());
    EXPECT_TRUE(second->primitivePatchesById.empty()) << "a delta must not leak into another reticle";
}

/**
 * @brief No send fails here: a delta queued behind a busy worker survives the next submission.
 */
TEST(LatestBatchPublisherTests, PendingDynamicDeltaSurvivesWhileTheWorkerIsBusy)
{
    HeldFirstSendTransport transport(true);
    mfd::client::LatestBatchPublisher publisher(
        [&transport](const mfd::CommandBatch& batch) { return transport.Send(batch); });

    mfd::UpsertDynamicReticleCommand upsert = MakeTrackUpsert();
    upsert.patch.visible = true;
    ASSERT_TRUE(publisher.SubmitLatest(MakeBatchOf(1U, upsert)));
    ASSERT_TRUE(transport.WaitUntilFirstSendStarted());

    upsert.patch = {};
    upsert.patch.primitivePatchesById[kTrackLabelPrimitiveId].textDecoration.crossed = true;
    ASSERT_TRUE(publisher.SubmitLatest(MakeBatchOf(2U, upsert)));
    upsert.patch = {};
    upsert.patch.position = mfd::Vec2 {0.3f, 0.4f};
    ASSERT_TRUE(publisher.SubmitLatest(MakeBatchOf(3U, upsert)));

    transport.ReleaseFirstSend();
    publisher.Flush();

    const std::vector<mfd::CommandBatch> offered = transport.Offered();
    ASSERT_EQ(offered.size(), 2U);
    EXPECT_EQ(offered[1].sequence, 3U);
    const std::vector<mfd::ReticlePatch> patches = ListDynamicUpsertPatches(offered[1]);
    ASSERT_EQ(patches.size(), 1U);
    EXPECT_TRUE(patches[0].position.has_value());
    EXPECT_TRUE(HasCrossedTrackLabel(patches[0])) << "the pending decoration delta is lost";
    EXPECT_FALSE(patches[0].visible.has_value()) << "a delivered delta is not sent again";
}

/**
 * @brief Retry path of the worker: the batch whose send fails is merged with the one queued meanwhile.
 */
TEST(LatestBatchPublisherTests, FailedDynamicDeltaIsFoldedIntoTheBatchQueuedDuringItsSend)
{
    HeldFirstSendTransport transport(false);
    mfd::client::LatestBatchPublisher publisher(
        [&transport](const mfd::CommandBatch& batch) { return transport.Send(batch); });

    mfd::UpsertDynamicReticleCommand upsert = MakeTrackUpsert();
    upsert.patch.primitivePatchesById[kTrackLabelPrimitiveId].textDecoration.crossed = true;
    ASSERT_TRUE(publisher.SubmitLatest(MakeBatchOf(1U, upsert)));
    ASSERT_TRUE(transport.WaitUntilFirstSendStarted());

    upsert.patch = {};
    upsert.patch.position = mfd::Vec2 {0.3f, 0.4f};
    ASSERT_TRUE(publisher.SubmitLatest(MakeBatchOf(2U, upsert)));

    transport.ReleaseFirstSend();
    publisher.Flush();

    // R4-F02: a submission made during the failed send makes the merged batch sendable at once.
    const std::vector<mfd::CommandBatch> offered = transport.Offered();
    ASSERT_EQ(offered.size(), 2U) << "the failed batch is retried with the batch queued during its send";
    const std::vector<mfd::ReticlePatch> patches = ListDynamicUpsertPatches(offered[1]);
    ASSERT_EQ(patches.size(), 1U);
    EXPECT_TRUE(patches[0].position.has_value()) << "the delta queued during the failed send is lost";
    EXPECT_TRUE(HasCrossedTrackLabel(patches[0])) << "the delta of the failed send is lost";
}

/**
 * @brief The newest value of a field replaces the pending one; other pending fields are kept.
 */
TEST(LatestBatchPublisherTests, NewestDynamicValueWinsOverThePendingValueOfTheSameField)
{
    mfd::CommandBatch attempted;
    mfd::client::LatestBatchPublisher publisher([&attempted](const mfd::CommandBatch& batch)
    {
        attempted = batch;
        return false;
    });

    mfd::UpsertDynamicReticleCommand upsert = MakeTrackUpsert();
    upsert.patch.position = mfd::Vec2 {0.1f, 0.2f};
    upsert.patch.primitivePatchesById[kTrackLabelPrimitiveId].text = "OLD";
    upsert.patch.primitivePatchesById[kTrackLabelPrimitiveId].textDecoration.crossed = true;
    upsert.patch.primitivePatchesById[kTrackLabelPrimitiveId].textDecoration.boxed = true;
    ASSERT_TRUE(publisher.SubmitLatest(MakeBatchOf(1U, upsert)));
    publisher.Flush();

    upsert.patch = {};
    upsert.patch.position = mfd::Vec2 {0.8f, 0.9f};
    upsert.patch.primitivePatchesById[kTrackLabelPrimitiveId].text = "NEW";
    upsert.patch.primitivePatchesById[kTrackLabelPrimitiveId].textDecoration.crossed = false;
    ASSERT_TRUE(publisher.SubmitLatest(MakeBatchOf(2U, upsert)));
    publisher.Flush();

    const std::vector<mfd::ReticlePatch> patches = ListDynamicUpsertPatches(attempted);
    ASSERT_EQ(patches.size(), 1U);
    ASSERT_TRUE(patches[0].position.has_value());
    EXPECT_FLOAT_EQ(patches[0].position->x, 0.8f);
    const mfd::PrimitivePatch& label = patches[0].primitivePatchesById.at(kTrackLabelPrimitiveId);
    EXPECT_EQ(label.text, std::optional<std::string> {"NEW"});
    EXPECT_EQ(label.textDecoration.crossed, std::optional<bool> {false});
    EXPECT_EQ(label.textDecoration.boxed, std::optional<bool> {true}) << "the pending flag is lost";
}

/**
 * @brief When the newest batch upserts the reticle twice, the pending delta joins the first upsert
 * so every value of the newest batch is still applied after it.
 */
TEST(LatestBatchPublisherTests, PendingDynamicDeltaIsFoldedIntoTheFirstUpsertOfTheNewestBatch)
{
    mfd::CommandBatch attempted;
    mfd::client::LatestBatchPublisher publisher([&attempted](const mfd::CommandBatch& batch)
    {
        attempted = batch;
        return false;
    });

    mfd::UpsertDynamicReticleCommand upsert = MakeTrackUpsert();
    upsert.patch.primitivePatchesById[kTrackLabelPrimitiveId].text = "OLD";
    upsert.patch.primitivePatchesById[kTrackLabelPrimitiveId].textDecoration.crossed = true;
    ASSERT_TRUE(publisher.SubmitLatest(MakeBatchOf(1U, upsert)));
    publisher.Flush();

    upsert.patch = {};
    upsert.patch.primitivePatchesById[kTrackLabelPrimitiveId].text = "NEW";
    mfd::CommandBatch twoUpserts = MakeBatchOf(2U, upsert);
    upsert.patch = {};
    upsert.patch.position = mfd::Vec2 {0.3f, 0.4f};
    twoUpserts.commands.push_back(upsert);
    ASSERT_TRUE(publisher.SubmitLatest(std::move(twoUpserts)));
    publisher.Flush();

    const std::vector<mfd::ReticlePatch> patches = ListDynamicUpsertPatches(attempted);
    ASSERT_EQ(patches.size(), 2U);
    const auto firstLabel = patches[0].primitivePatchesById.find(kTrackLabelPrimitiveId);
    ASSERT_NE(firstLabel, patches[0].primitivePatchesById.end());
    EXPECT_EQ(firstLabel->second.text, std::optional<std::string> {"NEW"});
    EXPECT_TRUE(HasCrossedTrackLabel(patches[0])) << "the pending decoration delta is lost";
    EXPECT_TRUE(patches[1].position.has_value());
    EXPECT_TRUE(patches[1].primitivePatchesById.empty()) << "a pending value must not follow a newer one";
}

/**
 * @brief A pending delta belongs to the removed instance: it must not reach the recreated one.
 */
TEST(LatestBatchPublisherTests, PendingDynamicDeltaIsDroppedWhenTheNewestBatchRemovesAndRecreatesTheReticle)
{
    mfd::CommandBatch attempted;
    mfd::client::LatestBatchPublisher publisher([&attempted](const mfd::CommandBatch& batch)
    {
        attempted = batch;
        return false;
    });

    mfd::UpsertDynamicReticleCommand upsert = MakeTrackUpsert();
    upsert.patch.visible = false;
    upsert.patch.primitivePatchesById[kTrackLabelPrimitiveId].textDecoration.crossed = true;
    ASSERT_TRUE(publisher.SubmitLatest(MakeBatchOf(1U, upsert)));
    publisher.Flush();

    mfd::CommandBatch recreation = MakeBatchOf(2U, mfd::RemoveDynamicReticleCommand {upsert.target});
    upsert.patch = {};
    upsert.patch.position = mfd::Vec2 {0.3f, 0.4f};
    recreation.commands.push_back(upsert);
    ASSERT_TRUE(publisher.SubmitLatest(std::move(recreation)));
    publisher.Flush();

    // F01: the failed batch may have created the reticle, so a patch-less upsert stays ahead of
    // the removal for the removal to find an instance; the delta itself is dropped.
    ASSERT_EQ(attempted.commands.size(), 3U);
    EXPECT_TRUE(std::holds_alternative<mfd::RemoveDynamicReticleCommand>(attempted.commands[1]));
    const std::vector<mfd::ReticlePatch> patches = ListDynamicUpsertPatches(attempted);
    ASSERT_EQ(patches.size(), 2U);
    EXPECT_EQ(patches[0].visible, std::optional<bool> {false}) << "R4C-02: the kept instance is hidden";
    EXPECT_TRUE(patches[0].primitivePatchesById.empty());
    EXPECT_FALSE(patches[0].position.has_value());
    EXPECT_TRUE(patches[1].position.has_value());
    EXPECT_FALSE(patches[1].visible.has_value());
    EXPECT_TRUE(patches[1].primitivePatchesById.empty());
}

/**
 * @brief A pending delta of another template describes another instance and is dropped.
 */
TEST(LatestBatchPublisherTests, PendingDynamicDeltaIsDroppedWhenTheNewestBatchChangesTheTemplate)
{
    mfd::CommandBatch attempted;
    mfd::client::LatestBatchPublisher publisher([&attempted](const mfd::CommandBatch& batch)
    {
        attempted = batch;
        return false;
    });

    mfd::UpsertDynamicReticleCommand upsert = MakeTrackUpsert();
    upsert.patch.visible = false;
    upsert.patch.primitivePatchesById[kTrackLabelPrimitiveId].textDecoration.crossed = true;
    ASSERT_TRUE(publisher.SubmitLatest(MakeBatchOf(1U, upsert)));
    publisher.Flush();

    upsert.templateId = "otherTrack";
    upsert.patch = {};
    upsert.patch.position = mfd::Vec2 {0.3f, 0.4f};
    ASSERT_TRUE(publisher.SubmitLatest(MakeBatchOf(2U, upsert)));
    publisher.Flush();

    ASSERT_EQ(attempted.commands.size(), 1U);
    const auto& recreated = std::get<mfd::UpsertDynamicReticleCommand>(attempted.commands.front());
    EXPECT_EQ(recreated.templateId, "otherTrack");
    EXPECT_TRUE(recreated.patch.position.has_value());
    EXPECT_FALSE(recreated.patch.visible.has_value());
    EXPECT_TRUE(recreated.patch.primitivePatchesById.empty());
}

/**
 * @brief A delta sent once is still pending after several newer deltas replaced each other.
 */
TEST(LatestBatchPublisherTests, PendingDynamicDeltaSurvivesThreeMergesInARow)
{
    mfd::CommandBatch attempted;
    mfd::client::LatestBatchPublisher publisher([&attempted](const mfd::CommandBatch& batch)
    {
        attempted = batch;
        return false;
    });

    mfd::UpsertDynamicReticleCommand upsert = MakeTrackUpsert();
    upsert.patch.primitivePatchesById[kTrackLabelPrimitiveId].textDecoration.crossed = true;
    ASSERT_TRUE(publisher.SubmitLatest(MakeBatchOf(1U, upsert)));
    publisher.Flush();

    for (std::uint32_t sequence = 2U; sequence <= 4U; ++sequence)
    {
        upsert.patch = {};
        upsert.patch.position = mfd::Vec2 {0.1f * static_cast<float>(sequence), 0.5f};
        ASSERT_TRUE(publisher.SubmitLatest(MakeBatchOf(sequence, upsert)));
        publisher.Flush();
    }

    EXPECT_EQ(attempted.sequence, 4U);
    const std::vector<mfd::ReticlePatch> patches = ListDynamicUpsertPatches(attempted);
    ASSERT_EQ(patches.size(), 1U) << "repeated merges must not grow the batch";
    ASSERT_TRUE(patches[0].position.has_value());
    EXPECT_FLOAT_EQ(patches[0].position->x, 0.4f);
    EXPECT_TRUE(HasCrossedTrackLabel(patches[0])) << "the first delta is lost";
}

/**
 * @brief Name-addressed and id-addressed primitive writes may target the same primitive: they stay
 * in separate commands, oldest first, so ordering keeps the newest write winning after transport.
 */
TEST(LatestBatchPublisherTests, PendingDynamicNameAndIdWritesKeepChronologicalOrder)
{
    mfd::CommandBatch attempted;
    mfd::client::LatestBatchPublisher publisher([&attempted](const mfd::CommandBatch& batch)
    {
        attempted = batch;
        return false;
    });

    mfd::UpsertDynamicReticleCommand upsert = MakeTrackUpsert();
    upsert.patch.visible = false;
    upsert.patch.primitivePatches["label"].text = "OLD";
    ASSERT_TRUE(publisher.SubmitLatest(MakeBatchOf(1U, upsert)));
    publisher.Flush();

    upsert.patch = {};
    upsert.patch.primitivePatchesById[kTrackLabelPrimitiveId].text = "NEW";
    ASSERT_TRUE(publisher.SubmitLatest(MakeBatchOf(2U, upsert)));
    publisher.Flush();

    ASSERT_EQ(attempted.commands.size(), 2U) << "the pending name-addressed write is lost";
    const auto& carried = std::get<mfd::UpsertDynamicReticleCommand>(attempted.commands[0]);
    EXPECT_EQ(carried.target.reticleId, "track1");
    EXPECT_EQ(carried.templateId, "track");
    EXPECT_EQ(carried.patch.primitivePatches.at("label").text, std::optional<std::string> {"OLD"});
    EXPECT_TRUE(carried.patch.primitivePatchesById.empty());
    EXPECT_EQ(carried.patch.visible, std::optional<bool> {false});
    const auto& newest = std::get<mfd::UpsertDynamicReticleCommand>(attempted.commands[1]);
    EXPECT_EQ(newest.patch.primitivePatchesById.at(kTrackLabelPrimitiveId).text, std::optional<std::string> {"NEW"});
    EXPECT_TRUE(newest.patch.primitivePatches.empty());

    upsert.patch = {};
    upsert.patch.visible = true;
    ASSERT_TRUE(publisher.SubmitLatest(MakeBatchOf(3U, upsert)));
    publisher.Flush();

    ASSERT_EQ(attempted.commands.size(), 3U) << "writes kept in order stay in order through later merges";
    const auto& oldest = std::get<mfd::UpsertDynamicReticleCommand>(attempted.commands[0]);
    const auto& middle = std::get<mfd::UpsertDynamicReticleCommand>(attempted.commands[1]);
    const auto& latest = std::get<mfd::UpsertDynamicReticleCommand>(attempted.commands[2]);
    EXPECT_EQ(oldest.patch.primitivePatches.at("label").text, std::optional<std::string> {"OLD"});
    EXPECT_EQ(oldest.patch.visible, std::optional<bool> {false});
    EXPECT_EQ(middle.patch.primitivePatchesById.at(kTrackLabelPrimitiveId).text, std::optional<std::string> {"NEW"});
    EXPECT_TRUE(latest.patch.primitivePatches.empty());
    EXPECT_TRUE(latest.patch.primitivePatchesById.empty());
    EXPECT_EQ(latest.patch.visible, std::optional<bool> {true}) << "the last command carries the newest value";
}

/**
 * @brief A folded delta joins an existing bulk entry: the merged batch keeps the work units of the
 * newest one, so a batch at the 512-unit atomic limit of CommandClient::SendBatch stays sendable.
 */
TEST(LatestBatchPublisherTests, FoldedBulkDynamicDeltasAddNoWorkUnitToTheNewestBatch)
{
    constexpr std::size_t kAtomicWorkLimit = 512U;
    mfd::CommandBatch attempted;
    mfd::client::LatestBatchPublisher publisher([&attempted](const mfd::CommandBatch& batch)
    {
        attempted = batch;
        return false;
    });

    std::vector<mfd::RuntimeDynamicId> runtimeIds;
    runtimeIds.reserve(kAtomicWorkLimit);
    for (std::size_t index = 0U; index < kAtomicWorkLimit; ++index)
    {
        runtimeIds.push_back(static_cast<mfd::RuntimeDynamicId>(1000U + index));
    }

    mfd::UpsertDynamicReticlesCommand bulk = MakeTrackBulkUpsert(runtimeIds);
    for (mfd::DynamicReticleState& state : bulk.reticles)
    {
        state.patch.primitivePatchesById[kTrackLabelPrimitiveId].textDecoration.crossed = true;
    }
    ASSERT_TRUE(publisher.SubmitLatest(MakeBatchOf(1U, bulk)));
    publisher.Flush();

    for (mfd::DynamicReticleState& state : bulk.reticles)
    {
        state.patch = {};
        state.patch.position = mfd::Vec2 {0.3f, 0.4f};
    }
    ASSERT_TRUE(publisher.SubmitLatest(MakeBatchOf(2U, bulk)));
    publisher.Flush();

    ASSERT_EQ(attempted.commands.size(), 1U);
    const auto* merged = std::get_if<mfd::UpsertDynamicReticlesCommand>(&attempted.commands.front());
    ASSERT_NE(merged, nullptr);
    ASSERT_EQ(merged->reticles.size(), kAtomicWorkLimit);
    std::size_t completeEntries = 0U;
    for (const mfd::DynamicReticleState& state : merged->reticles)
    {
        if (state.patch.position.has_value() && HasCrossedTrackLabel(state.patch))
        {
            ++completeEntries;
        }
    }
    EXPECT_EQ(completeEntries, kAtomicWorkLimit) << "pending decoration deltas are lost";
}

/**
 * @brief Two deltas of the same reticle inside one pending batch are folded, the later one winning,
 * before that batch is carried in front of a newer one.
 */
TEST(LatestBatchPublisherTests, DynamicDeltasOfOnePendingBatchAreFoldedBeforeBeingCarried)
{
    mfd::CommandBatch attempted;
    mfd::client::LatestBatchPublisher publisher([&attempted](const mfd::CommandBatch& batch)
    {
        attempted = batch;
        return false;
    });

    mfd::UpsertDynamicReticleCommand upsert = MakeTrackUpsert();
    upsert.patch.visible = false;
    upsert.patch.primitivePatchesById[kTrackLabelPrimitiveId].textDecoration.crossed = true;
    mfd::CommandBatch twoDeltas = MakeBatchOf(1U, upsert);
    upsert.patch = {};
    upsert.patch.visible = true;
    upsert.patch.position = mfd::Vec2 {0.3f, 0.4f};
    twoDeltas.commands.push_back(upsert);
    ASSERT_TRUE(publisher.SubmitLatest(std::move(twoDeltas)));
    publisher.Flush();

    ASSERT_TRUE(publisher.SubmitLatest(MakeBatchOf(2U, mfd::ActivatePageCommand {"HUD"})));
    publisher.Flush();

    ASSERT_EQ(attempted.commands.size(), 2U);
    const auto* carried = std::get_if<mfd::UpsertDynamicReticleCommand>(&attempted.commands[0]);
    ASSERT_NE(carried, nullptr);
    EXPECT_TRUE(std::holds_alternative<mfd::ActivatePageCommand>(attempted.commands[1]));
    EXPECT_EQ(carried->patch.visible, std::optional<bool> {true});
    EXPECT_TRUE(carried->patch.position.has_value());
    EXPECT_TRUE(HasCrossedTrackLabel(carried->patch)) << "the earlier delta of the same batch is lost";
}

/**
 * @brief Ensures an asynchronously failed batch is retained until a later submission retries it.
 */
TEST(LatestBatchPublisherTests, RetriesFailedBatchWithNextSubmission)
{
    std::mutex mutex;
    std::vector<mfd::CommandBatch> deliveredBatches;
    std::size_t sendCount = 0U;
    mfd::client::LatestBatchPublisher publisher(
        [&mutex, &deliveredBatches, &sendCount](const mfd::CommandBatch& batch)
        {
            std::lock_guard lock(mutex);
            ++sendCount;
            deliveredBatches.push_back(batch);
            return sendCount > 1U;
        });

    mfd::CommandBatch failedBatch = MakeBatch(17U);
    mfd::ReticlePatch failedPatch;
    failedPatch.visible = true;
    failedBatch.commands.emplace_back(
        mfd::UpdateReticleCommand {mfd::StaticReticleHandle {"HUD", "retry"}, failedPatch});
    ASSERT_TRUE(publisher.SubmitLatest(std::move(failedBatch)));
    publisher.Flush();
    EXPECT_EQ(publisher.LastError(), "Unable to send the latest command batch");
    {
        std::lock_guard lock(mutex);
        ASSERT_EQ(deliveredBatches.size(), 1U);
    }

    ASSERT_TRUE(publisher.SubmitLatest(MakeBatch(18U)));
    publisher.Flush();

    std::lock_guard lock(mutex);
    ASSERT_EQ(deliveredBatches.size(), 2U);
    EXPECT_EQ(deliveredBatches[0].sequence, 17U);
    EXPECT_EQ(deliveredBatches[1].sequence, 18U);
    const mfd::UpdateReticleCommand* retryUpdate =
        FindStaticReticleUpdate(deliveredBatches[1], "HUD", "retry");
    ASSERT_NE(retryUpdate, nullptr);
    EXPECT_EQ(retryUpdate->patch.visible, std::optional<bool> {true});
    EXPECT_TRUE(publisher.LastError().empty());
}

/**
 * @brief Falls back to the default send-failure error when no transport-specific error callback exists.
 */
TEST(LatestBatchPublisherTests, TurnsSendFailureIntoDefaultErrorWhenNoErrorCallbackIsProvided)
{
    ScriptedTransport transport({}, false);
    mfd::client::LatestBatchPublisher publisher(
        [&transport](const mfd::CommandBatch& batch) { return transport.Send(batch); });
    transport.ArmRunawayGuard(publisher, kRunawayAttemptLimit);

    ASSERT_TRUE(publisher.SubmitLatest(MakeBatch(13U)));
    publisher.Flush();
    EXPECT_EQ(transport.Attempts().size(), 1U);

    EXPECT_EQ(publisher.LastError(), "Unable to send the latest command batch");
}

/**
 * @brief Propagates std::exception messages thrown by the send callback into LastError().
 */
TEST(LatestBatchPublisherTests, CapturesThrownExceptionsFromSendCallback)
{
    ScriptedTransport transport({}, false);
    mfd::client::LatestBatchPublisher publisher(
        [&transport](const mfd::CommandBatch& batch) -> bool
        {
            transport.Send(batch); // Counts the attempt and applies the runaway guard.
            throw std::runtime_error("simulated send crash");
        });
    transport.ArmRunawayGuard(publisher, kRunawayAttemptLimit);

    ASSERT_TRUE(publisher.SubmitLatest(MakeBatch(55U)));
    publisher.Flush();
    EXPECT_EQ(transport.Attempts().size(), 1U);

    EXPECT_EQ(publisher.LastError(), "simulated send crash");
}

TEST(LatestBatchPublisherTests, CoalescesPresetCustomTransitionsWithoutStaleColorFields)
{
    for (const bool olderPreset : {false, true})
    {
        for (const bool newerPreset : {false, true})
        {
            std::mutex mutex;
            std::condition_variable condition;
            bool entered = false;
            bool release = false;
            std::vector<mfd::CommandBatch> delivered;
            mfd::client::LatestBatchPublisher publisher(
                [&mutex, &condition, &entered, &release, &delivered](const mfd::CommandBatch& batch)
                {
                    std::unique_lock lock(mutex);
                    delivered.push_back(batch);
                    if (batch.sequence == 1)
                    {
                        entered = true;
                        condition.notify_all();
                        return condition.wait_for(lock, std::chrono::seconds(5), [&release]() { return release; });
                    }
                    return true;
                });
            EXPECT_TRUE(publisher.SubmitLatest(MakeBatch(1)));
            {
                std::unique_lock lock(mutex);
                EXPECT_TRUE(condition.wait_for(lock, std::chrono::seconds(2), [&entered]() { return entered; }));
            }
            mfd::UpdateReticleCommand older;
            older.target = {"Radar", "track"};
            if (olderPreset) older.patch.colorPreset = mfd::ColorPreset::Green;
            else older.patch.color = mfd::ColorRgba {10, 20, 30, 200};
            older.patch.primitivePatches["area"].color = mfd::ColorRgba {1, 2, 3, 4};
            older.patch.primitivePatches["area"].fillColorPreset = mfd::ColorPreset::Yellow;
            older.patch.primitivePatches["area"].textDecoration.boxed = true;
            older.patch.primitivePatches["area"].textDecoration.underlined = true;
            auto pending = MakeBatch(2);
            pending.commands.push_back(older);
            EXPECT_TRUE(publisher.SubmitLatest(std::move(pending)));
            mfd::UpdateReticleCommand newer;
            newer.target = older.target;
            if (newerPreset) newer.patch.colorPreset = mfd::ColorPreset::Blue;
            else
            {
                newer.patch.colorPreset = mfd::ColorPreset::Custom;
                newer.patch.color = mfd::ColorRgba {120, 50, 180, 150};
            }
            newer.patch.primitivePatches["area"].colorPreset = mfd::ColorPreset::Red;
            newer.patch.primitivePatches["area"].textDecoration.underlined = false;
            newer.patch.primitivePatches["area"].textDecoration.struckThrough = true;
            auto latest = MakeBatch(3);
            latest.commands.push_back(newer);
            EXPECT_TRUE(publisher.SubmitLatest(std::move(latest)));
            {
                std::lock_guard lock(mutex);
                release = true;
            }
            condition.notify_all();
            publisher.Flush();
            ASSERT_EQ(delivered.size(), 2U);
            const auto* command = FindStaticReticleUpdate(delivered.back(), "Radar", "track");
            ASSERT_NE(command, nullptr);
            EXPECT_EQ(command->patch.colorPreset, newer.patch.colorPreset);
            EXPECT_EQ(command->patch.color.has_value(), !newerPreset);
            if (command->patch.color) EXPECT_EQ(command->patch.color->a, 150);
            const auto& area = command->patch.primitivePatches.at("area");
            EXPECT_EQ(area.colorPreset, mfd::ColorPreset::Red);
            EXPECT_FALSE(area.color);
            EXPECT_EQ(area.fillColorPreset, mfd::ColorPreset::Yellow);
            EXPECT_EQ(area.textDecoration.boxed, true);
            EXPECT_EQ(area.textDecoration.underlined, false);
            EXPECT_EQ(area.textDecoration.struckThrough, true);
            EXPECT_FALSE(area.textDecoration.crossed.has_value());
        }
    }
}

TEST(LatestBatchPublisherTests, MergesPendingContainerPatchFieldsForTheSameTarget)
{
    std::mutex mutex;
    std::condition_variable condition;
    bool entered = false;
    bool release = false;
    std::vector<mfd::CommandBatch> delivered;
    mfd::client::LatestBatchPublisher publisher(
        [&mutex, &condition, &entered, &release, &delivered](const mfd::CommandBatch& batch)
        {
            std::unique_lock lock(mutex);
            delivered.push_back(batch);
            if (batch.sequence != 1U) return true;
            entered = true;
            condition.notify_all();
            return condition.wait_for(lock, std::chrono::seconds(5), [&release]() { return release; });
        });

    EXPECT_TRUE(publisher.SubmitLatest(MakeBatch(1U)));
    {
        std::unique_lock lock(mutex);
        ASSERT_TRUE(condition.wait_for(lock, std::chrono::seconds(2), [&entered]() { return entered; }));
    }

    mfd::api1::UpdateContainerCommand older;
    older.target = {"HUD", "main_panel", 7U, 19U};
    older.patch.visible = false;
    auto pending = MakeBatch(2U);
    pending.commands.emplace_back(older);
    EXPECT_TRUE(publisher.SubmitLatest(std::move(pending)));

    mfd::api1::UpdateContainerCommand newer;
    newer.target = older.target;
    newer.patch.enabled = false;
    auto latest = MakeBatch(3U);
    latest.commands.emplace_back(newer);
    EXPECT_TRUE(publisher.SubmitLatest(std::move(latest)));
    {
        std::lock_guard lock(mutex);
        release = true;
    }
    condition.notify_all();
    publisher.Flush();

    ASSERT_EQ(delivered.size(), 2U);
    ASSERT_EQ(delivered.back().commands.size(), 1U);
    const auto* merged = std::get_if<mfd::api1::UpdateContainerCommand>(&delivered.back().commands.front());
    ASSERT_NE(merged, nullptr);
    EXPECT_EQ(merged->patch.visible, false);
    EXPECT_EQ(merged->patch.enabled, false);
}

TEST(LatestBatchPublisherShutdownDeathTest, CallbackStopAndConcurrentJoinsComplete)
{
    EXPECT_EXIT({ CheckReentrantAndConcurrentStop(false); ExitWithShutdownTestResult(); },
                testing::ExitedWithCode(EXIT_SUCCESS), "");
}

TEST(LatestBatchPublisherShutdownDeathTest, ThrowAfterCallbackStopAndConcurrentJoinsComplete)
{
    EXPECT_EXIT({ CheckReentrantAndConcurrentStop(true); ExitWithShutdownTestResult(); },
                testing::ExitedWithCode(EXIT_SUCCESS), "");
}

TEST(LatestBatchPublisherShutdownDeathTest, DestructorJoinsAfterSelfStop)
{
    EXPECT_EXIT({ CheckSelfStopThenDestruction(); ExitWithShutdownTestResult(); },
                testing::ExitedWithCode(EXIT_SUCCESS), "");
}

TEST(LatestBatchPublisherTests, PreservesWidgetCommandsAfterPendingResetAndDropsEarlierOnes)
{
    std::mutex mutex;
    std::condition_variable condition;
    bool releaseFirstSend = false;
    std::size_t enteredSendCount = 0;
    std::vector<mfd::CommandBatch> deliveredBatches;

    mfd::client::LatestBatchPublisher publisher(
        [&mutex, &condition, &releaseFirstSend, &enteredSendCount, &deliveredBatches](const mfd::CommandBatch& batch)
        {
            std::unique_lock lock(mutex);
            ++enteredSendCount;
            deliveredBatches.push_back(batch);
            condition.notify_all();

            if (enteredSendCount == 1U)
            {
                EXPECT_TRUE(condition.wait_for(lock, std::chrono::seconds {5},
                    [&releaseFirstSend]() { return releaseFirstSend; }));
            }

            return true;
        });

    ASSERT_TRUE(publisher.IsReady());
    ASSERT_TRUE(publisher.SubmitLatest(MakeBatch(1U)));

    {
        std::unique_lock lock(mutex);
        ASSERT_TRUE(condition.wait_for(
            lock,
            std::chrono::seconds {1},
            [&enteredSendCount]()
            {
                return enteredSendCount >= 1U;
            }));
    }

    mfd::CommandBatch secondBatch;
    secondBatch.sequence = 2U;
    secondBatch.mappingHash = "hash-alpha";
    mfd::api1::UpdateWidgetCommand widget;
    widget.target = {"nav", "Toggle"};
    widget.patch.checked = true;
    secondBatch.commands.push_back(widget);
    secondBatch.commands.push_back(mfd::ResetWindowCommand {});
    widget.patch.checked = false;
    secondBatch.commands.push_back(widget);
    ASSERT_TRUE(publisher.SubmitLatest(std::move(secondBatch)));

    mfd::CommandBatch thirdBatch;
    thirdBatch.sequence = 3U;
    thirdBatch.mappingHash = "hash-alpha";
    widget.patch.checked = true;
    thirdBatch.commands.push_back(widget);
    ASSERT_TRUE(publisher.SubmitLatest(std::move(thirdBatch)));

    {
        std::lock_guard lock(mutex);
        releaseFirstSend = true;
    }
    condition.notify_all();

    publisher.Flush();

    std::lock_guard lock(mutex);
    ASSERT_EQ(deliveredBatches.size(), 2U);
    EXPECT_EQ(deliveredBatches[1].sequence, 3U);
    ASSERT_EQ(deliveredBatches[1].commands.size(), 3U);
    ASSERT_NE(std::get_if<mfd::ResetWindowCommand>(&deliveredBatches[1].commands[0]), nullptr);
    const auto* first = std::get_if<mfd::api1::UpdateWidgetCommand>(&deliveredBatches[1].commands[1]);
    const auto* second = std::get_if<mfd::api1::UpdateWidgetCommand>(&deliveredBatches[1].commands[2]);
    ASSERT_NE(first, nullptr);
    ASSERT_NE(second, nullptr);
    EXPECT_EQ(first->patch.checked, false);
    EXPECT_EQ(second->patch.checked, true);
}

/**
 * @brief F02: a batch submitted while a failing send is in flight is retried without a later submission.
 */
TEST(LatestBatchPublisherTests, FailedSendRetriesBatchSubmittedDuringItWithoutLaterSubmission)
{
    ScriptedTransport transport({SendStep {SendHold::UntilReleased, false}}, true);
    mfd::client::LatestBatchPublisher publisher(
        [&transport](const mfd::CommandBatch& batch) { return transport.Send(batch); }, ScriptedTransportError);
    transport.ArmRunawayGuard(publisher, kRunawayAttemptLimit);

    ASSERT_TRUE(publisher.SubmitLatest(MakeVisibilityBatch(1U, "a", true)));
    ASSERT_TRUE(transport.WaitUntilEntered(0U));
    ASSERT_TRUE(publisher.SubmitLatest(MakeVisibilityBatch(2U, "b", false)));
    transport.Release(0U);
    publisher.Flush();

    // Flush() waits for the retry: the merged batch was sendable when the failure was recorded.
    const std::vector<mfd::CommandBatch> attempts = transport.Attempts();
    ASSERT_EQ(attempts.size(), 2U);
    EXPECT_EQ(attempts[1].sequence, 2U);
    ASSERT_EQ(StaticReticleNames(attempts[1]), (std::vector<std::string> {"a", "b"}));
    EXPECT_EQ(FindStaticReticleUpdate(attempts[1], "HUD", "a")->patch.visible, std::optional<bool> {true});
    EXPECT_EQ(FindStaticReticleUpdate(attempts[1], "HUD", "b")->patch.visible, std::optional<bool> {false});
    EXPECT_TRUE(publisher.LastError().empty());
}

/**
 * @brief F02: Flush() called while the failing send is in flight returns only after the retry.
 */
TEST(LatestBatchPublisherTests, FlushConcurrentWithSubmissionDuringFailedSendWaitsForRetry)
{
    ScriptedTransport transport({SendStep {SendHold::UntilReleased, false}}, true);
    mfd::client::LatestBatchPublisher publisher(
        [&transport](const mfd::CommandBatch& batch) { return transport.Send(batch); }, ScriptedTransportError);
    transport.ArmRunawayGuard(publisher, kRunawayAttemptLimit);

    ASSERT_TRUE(publisher.SubmitLatest(MakeVisibilityBatch(1U, "a", true)));
    ASSERT_TRUE(transport.WaitUntilEntered(0U));
    // Flush cannot return before the held send ends, whenever this thread enters it.
    std::thread flusher([&publisher]() { publisher.Flush(); });
    const bool acceptedDuringSend = publisher.SubmitLatest(MakeVisibilityBatch(2U, "b", false));
    transport.Release(0U);
    flusher.join();

    EXPECT_TRUE(acceptedDuringSend);
    const std::vector<mfd::CommandBatch> attempts = transport.Attempts();
    ASSERT_EQ(attempts.size(), 2U);
    EXPECT_EQ(StaticReticleNames(attempts[1]), (std::vector<std::string> {"a", "b"}));
    EXPECT_TRUE(publisher.LastError().empty());
}

/**
 * @brief F02: each failed retry is retried again only when a submission arrived during it.
 */
TEST(LatestBatchPublisherTests, FailedRetriesKeepEveryUndeliveredCommandInSubmissionOrder)
{
    ScriptedTransport transport(
        {SendStep {SendHold::UntilReleased, false}, SendStep {SendHold::UntilReleased, false}}, true);
    mfd::client::LatestBatchPublisher publisher(
        [&transport](const mfd::CommandBatch& batch) { return transport.Send(batch); }, ScriptedTransportError);
    transport.ArmRunawayGuard(publisher, kRunawayAttemptLimit);

    ASSERT_TRUE(publisher.SubmitLatest(MakeVisibilityBatch(1U, "a", true)));
    ASSERT_TRUE(transport.WaitUntilEntered(0U));
    ASSERT_TRUE(publisher.SubmitLatest(MakeVisibilityBatch(2U, "b", false)));
    transport.Release(0U);
    ASSERT_TRUE(transport.WaitUntilEntered(1U));
    ASSERT_TRUE(publisher.SubmitLatest(MakeVisibilityBatch(3U, "c", true)));
    transport.Release(1U);
    publisher.Flush();

    const std::vector<mfd::CommandBatch> attempts = transport.Attempts();
    ASSERT_EQ(attempts.size(), 3U);
    EXPECT_EQ(StaticReticleNames(attempts[0]), (std::vector<std::string> {"a"}));
    EXPECT_EQ(StaticReticleNames(attempts[1]), (std::vector<std::string> {"a", "b"}));
    EXPECT_EQ(StaticReticleNames(attempts[2]), (std::vector<std::string> {"a", "b", "c"}));
    EXPECT_EQ(attempts[2].sequence, 3U);
    EXPECT_TRUE(publisher.LastError().empty());
}

/**
 * @brief A name-addressed and an id-addressed write may target the same primitive of a static
 * reticle: however many newer batches are merged, the older write stays ahead of the newer one.
 */
TEST(LatestBatchPublisherTests, PendingStaticNameAndIdWritesKeepChronologicalOrderOverLaterMerges)
{
    for (const bool nameFirst : {true, false})
    {
        mfd::CommandBatch attempted;
        mfd::client::LatestBatchPublisher publisher([&attempted](const mfd::CommandBatch& batch)
        {
            attempted = batch;
            return false;
        });
        const std::string olderSpace = nameFirst ? "name:" : "id:";
        const std::string newerSpace = nameFirst ? "id:" : "name:";

        mfd::UpdateReticleCommand update;
        update.target = {"HUD", "label"};
        WriteLabelText(update.patch, nameFirst, "OLD");
        update.patch.visible = false;
        ASSERT_TRUE(publisher.SubmitLatest(MakeBatchOf(1U, update)));
        publisher.Flush();

        update.patch = {};
        WriteLabelText(update.patch, !nameFirst, "NEW");
        update.patch.visible = true;
        ASSERT_TRUE(publisher.SubmitLatest(MakeBatchOf(2U, update)));
        publisher.Flush();
        const std::vector<std::string> oldThenNew {olderSpace + "OLD", newerSpace + "NEW"};
        EXPECT_EQ(ListStaticLabelWrites(attempted), oldThenNew) << "two frames";

        update.patch = {};
        update.patch.position = mfd::Vec2 {0.3f, 0.4f};
        ASSERT_TRUE(publisher.SubmitLatest(MakeBatchOf(3U, update)));
        publisher.Flush();
        EXPECT_EQ(ListStaticLabelWrites(attempted), oldThenNew) << "three frames: the stale write wins";
        EXPECT_EQ(LastStaticVisibility(attempted), std::optional<bool> {true});

        update.patch = {};
        update.patch.rotationDegrees = 45.0f;
        ASSERT_TRUE(publisher.SubmitLatest(MakeBatchOf(4U, update)));
        publisher.Flush();
        EXPECT_EQ(ListStaticLabelWrites(attempted), oldThenNew) << "four frames";
        EXPECT_EQ(LastStaticVisibility(attempted), std::optional<bool> {true});
        const mfd::UpdateReticleCommand* newest = &std::get<mfd::UpdateReticleCommand>(attempted.commands.back());
        EXPECT_TRUE(newest->patch.position.has_value()) << "the delta of the third frame is lost";
        EXPECT_TRUE(newest->patch.rotationDegrees.has_value());

        update.patch = {};
        WriteLabelText(update.patch, nameFirst, "NEWEST");
        ASSERT_TRUE(publisher.SubmitLatest(MakeBatchOf(5U, update)));
        publisher.Flush();
        const std::vector<std::string> threeWrites {olderSpace + "OLD", newerSpace + "NEW", olderSpace + "NEWEST"};
        EXPECT_EQ(ListStaticLabelWrites(attempted), threeWrites) << "five frames";
    }
}

/**
 * @brief Two static updates of one pending batch kept apart by a name/id conflict are not folded
 * one after the other into the newest update: the later reticle-level value must win.
 */
TEST(LatestBatchPublisherTests, OrderedStaticUpdatesOfOnePendingBatchKeepTheirLaterValue)
{
    mfd::CommandBatch attempted;
    mfd::client::LatestBatchPublisher publisher([&attempted](const mfd::CommandBatch& batch)
    {
        attempted = batch;
        return false;
    });

    mfd::UpdateReticleCommand update;
    update.target = {"HUD", "label"};
    WriteLabelText(update.patch, true, "OLD");
    update.patch.visible = false;
    mfd::CommandBatch twoUpdates = MakeBatchOf(1U, update);
    update.patch = {};
    WriteLabelText(update.patch, false, "NEW");
    update.patch.visible = true;
    twoUpdates.commands.push_back(update);
    ASSERT_TRUE(publisher.SubmitLatest(std::move(twoUpdates)));
    publisher.Flush();

    update.patch = {};
    update.patch.position = mfd::Vec2 {0.3f, 0.4f};
    ASSERT_TRUE(publisher.SubmitLatest(MakeBatchOf(2U, update)));
    publisher.Flush();

    const std::vector<std::string> oldThenNew {"name:OLD", "id:NEW"};
    EXPECT_EQ(ListStaticLabelWrites(attempted), oldThenNew);
    EXPECT_EQ(LastStaticVisibility(attempted), std::optional<bool> {true}) << "the stale visibility wins";
}

/**
 * @brief A window-display delta is carried until a newer one absorbs it, newest value winning.
 */
TEST(LatestBatchPublisherTests, PendingWindowDisplayDeltaSurvivesAndIsFoldedIntoANewerOne)
{
    mfd::CommandBatch attempted;
    mfd::client::LatestBatchPublisher publisher([&attempted](const mfd::CommandBatch& batch)
    {
        attempted = batch;
        return false;
    });

    mfd::UpdateWindowDisplayCommand display;
    display.patch.brightness = 0.5f;
    display.patch.invertColors = true;
    ASSERT_TRUE(publisher.SubmitLatest(MakeBatchOf(1U, display)));
    publisher.Flush();

    mfd::UpsertDynamicReticleCommand upsert = MakeTrackUpsert();
    upsert.patch.position = mfd::Vec2 {0.3f, 0.4f};
    ASSERT_TRUE(publisher.SubmitLatest(MakeBatchOf(2U, upsert)));
    publisher.Flush();
    std::vector<mfd::UpdateWindowDisplayCommand> displays = ListCommands<mfd::UpdateWindowDisplayCommand>(attempted);
    ASSERT_EQ(displays.size(), 1U) << "the pending window-display delta is lost";
    EXPECT_EQ(displays[0].patch.brightness, std::optional<float> {0.5f});
    EXPECT_EQ(displays[0].patch.invertColors, std::optional<bool> {true});
    EXPECT_EQ(ListDynamicUpsertPatches(attempted).size(), 1U);

    display.patch = {};
    display.patch.brightness = 0.8f;
    display.patch.disabled = false;
    ASSERT_TRUE(publisher.SubmitLatest(MakeBatchOf(3U, display)));
    publisher.Flush();
    displays = ListCommands<mfd::UpdateWindowDisplayCommand>(attempted);
    ASSERT_EQ(displays.size(), 1U) << "repeated merges must not grow the batch";
    EXPECT_EQ(displays[0].patch.brightness, std::optional<float> {0.8f});
    EXPECT_EQ(displays[0].patch.invertColors, std::optional<bool> {true}) << "the pending flag is lost";
    EXPECT_EQ(displays[0].patch.disabled, std::optional<bool> {false});
    EXPECT_EQ(ListDynamicUpsertPatches(attempted).size(), 1U);
}

/**
 * @brief A strobe delta is carried until a newer update of the same page absorbs it; strobes of
 * other pages are independent.
 */
TEST(LatestBatchPublisherTests, PendingStrobeDeltaSurvivesAndIsFoldedPerPage)
{
    mfd::CommandBatch attempted;
    mfd::client::LatestBatchPublisher publisher([&attempted](const mfd::CommandBatch& batch)
    {
        attempted = batch;
        return false;
    });

    mfd::UpdateStrobeCommand hudStrobe;
    hudStrobe.page = "HUD";
    hudStrobe.active = true;
    mfd::UpdateStrobeCommand navStrobe;
    navStrobe.page = "NAV";
    navStrobe.position = mfd::Vec2 {0.9f, 0.9f};
    mfd::CommandBatch first = MakeBatchOf(1U, hudStrobe);
    first.commands.push_back(navStrobe);
    ASSERT_TRUE(publisher.SubmitLatest(std::move(first)));
    publisher.Flush();

    ASSERT_TRUE(publisher.SubmitLatest(MakeBatchOf(2U, mfd::ActivatePageCommand {"HUD"})));
    publisher.Flush();
    ASSERT_EQ(ListCommands<mfd::UpdateStrobeCommand>(attempted).size(), 2U) << "pending strobe deltas are lost";

    hudStrobe.active.reset();
    hudStrobe.position = mfd::Vec2 {0.1f, 0.2f};
    ASSERT_TRUE(publisher.SubmitLatest(MakeBatchOf(3U, hudStrobe)));
    publisher.Flush();

    const std::vector<mfd::UpdateStrobeCommand> strobes = ListCommands<mfd::UpdateStrobeCommand>(attempted);
    ASSERT_EQ(strobes.size(), 2U);
    EXPECT_EQ(strobes[0].page, "NAV");
    ASSERT_TRUE(strobes[0].position.has_value());
    EXPECT_FLOAT_EQ(strobes[0].position->x, 0.9f);
    EXPECT_FALSE(strobes[0].active.has_value()) << "a delta must not leak into another page";
    EXPECT_EQ(strobes[1].page, "HUD");
    EXPECT_EQ(strobes[1].active, std::optional<bool> {true}) << "the pending activation is lost";
    ASSERT_TRUE(strobes[1].position.has_value());
    EXPECT_FLOAT_EQ(strobes[1].position->x, 0.1f);
}

/**
 * @brief Activation and position act on the strobe a command selects, or on the current one: a
 * strobe update is only merged with its direct neighbour of the same page and selection.
 */
TEST(LatestBatchPublisherTests, PendingStrobeUpdatesOfAnotherSelectionStayOrdered)
{
    mfd::CommandBatch attempted;
    mfd::client::LatestBatchPublisher publisher([&attempted](const mfd::CommandBatch& batch)
    {
        attempted = batch;
        return false;
    });

    mfd::UpdateStrobeCommand strobe;
    strobe.page = "HUD";
    strobe.active = false;
    ASSERT_TRUE(publisher.SubmitLatest(MakeBatchOf(1U, strobe)));
    publisher.Flush();

    strobe.active.reset();
    strobe.strobe = "Designator";
    ASSERT_TRUE(publisher.SubmitLatest(MakeBatchOf(2U, strobe)));
    publisher.Flush();

    strobe.strobe.clear();
    strobe.position = mfd::Vec2 {0.1f, 0.2f};
    ASSERT_TRUE(publisher.SubmitLatest(MakeBatchOf(3U, strobe)));
    publisher.Flush();

    std::vector<mfd::UpdateStrobeCommand> strobes = ListCommands<mfd::UpdateStrobeCommand>(attempted);
    ASSERT_EQ(strobes.size(), 3U) << "a pending strobe update is lost";
    EXPECT_EQ(strobes[0].active, std::optional<bool> {false});
    EXPECT_TRUE(strobes[0].strobe.empty());
    EXPECT_EQ(strobes[1].strobe, "Designator");
    EXPECT_TRUE(strobes[2].strobe.empty());
    EXPECT_TRUE(strobes[2].position.has_value());
    EXPECT_FALSE(strobes[2].active.has_value()) << "a value meant for the previous strobe reached the selected one";

    strobe.position = mfd::Vec2 {0.7f, 0.8f};
    strobe.active = true;
    ASSERT_TRUE(publisher.SubmitLatest(MakeBatchOf(4U, strobe)));
    publisher.Flush();

    strobes = ListCommands<mfd::UpdateStrobeCommand>(attempted);
    ASSERT_EQ(strobes.size(), 3U) << "neighbours of the same selection are merged";
    EXPECT_EQ(strobes[0].active, std::optional<bool> {false});
    EXPECT_FALSE(strobes[0].position.has_value()) << "a later value moved ahead of the selection change";
    EXPECT_EQ(strobes[1].strobe, "Designator");
    ASSERT_TRUE(strobes[2].position.has_value());
    EXPECT_FLOAT_EQ(strobes[2].position->x, 0.7f);
    EXPECT_EQ(strobes[2].active, std::optional<bool> {true});
}

/**
 * @brief The active page is a state: an undelivered activation survives batches that do not
 * activate a page and is replaced by a newer activation.
 */
TEST(LatestBatchPublisherTests, PendingPageActivationSurvivesUntilANewerActivation)
{
    mfd::CommandBatch attempted;
    mfd::client::LatestBatchPublisher publisher([&attempted](const mfd::CommandBatch& batch)
    {
        attempted = batch;
        return false;
    });

    ASSERT_TRUE(publisher.SubmitLatest(MakeBatchOf(1U, mfd::ActivatePageCommand {"NAV"})));
    publisher.Flush();

    mfd::UpsertDynamicReticleCommand upsert = MakeTrackUpsert();
    upsert.patch.position = mfd::Vec2 {0.3f, 0.4f};
    ASSERT_TRUE(publisher.SubmitLatest(MakeBatchOf(2U, upsert)));
    publisher.Flush();
    std::vector<mfd::ActivatePageCommand> activations = ListCommands<mfd::ActivatePageCommand>(attempted);
    ASSERT_EQ(activations.size(), 1U) << "the pending page activation is lost";
    EXPECT_EQ(activations[0].page, "NAV");

    ASSERT_TRUE(publisher.SubmitLatest(MakeBatchOf(3U, mfd::ActivatePageCommand {"HUD"})));
    publisher.Flush();
    activations = ListCommands<mfd::ActivatePageCommand>(attempted);
    ASSERT_EQ(activations.size(), 1U) << "only the latest activation is sent";
    EXPECT_EQ(activations[0].page, "HUD");
    EXPECT_EQ(ListDynamicUpsertPatches(attempted).size(), 1U);
}

/**
 * @brief A page view is a complete state per page: an undelivered one survives until a newer view
 * of the same page replaces it. Views that cannot be proven to target the same page stay ordered.
 */
TEST(LatestBatchPublisherTests, PendingPageViewSurvivesPerPageUntilReplaced)
{
    mfd::CommandBatch attempted;
    mfd::client::LatestBatchPublisher publisher([&attempted](const mfd::CommandBatch& batch)
    {
        attempted = batch;
        return false;
    });

    mfd::SetPageViewCommand hudView;
    hudView.page = "HUD";
    hudView.view.zoom = 2.0f;
    ASSERT_TRUE(publisher.SubmitLatest(MakeBatchOf(1U, hudView)));
    publisher.Flush();

    mfd::SetPageViewCommand navView;
    navView.page = "NAV";
    navView.view.zoom = 3.0f;
    ASSERT_TRUE(publisher.SubmitLatest(MakeBatchOf(2U, navView)));
    publisher.Flush();
    std::vector<mfd::SetPageViewCommand> views = ListCommands<mfd::SetPageViewCommand>(attempted);
    ASSERT_EQ(views.size(), 2U) << "the pending page view is lost";
    EXPECT_EQ(views[0].page, "HUD");
    EXPECT_EQ(views[1].page, "NAV");

    hudView.view.zoom = 4.0f;
    ASSERT_TRUE(publisher.SubmitLatest(MakeBatchOf(3U, hudView)));
    publisher.Flush();
    views = ListCommands<mfd::SetPageViewCommand>(attempted);
    ASSERT_EQ(views.size(), 2U) << "the newer view of the same page replaces the pending one";
    EXPECT_EQ(views[0].page, "NAV");
    EXPECT_FLOAT_EQ(views[0].view.zoom, 3.0f);
    EXPECT_EQ(views[1].page, "HUD");
    EXPECT_FLOAT_EQ(views[1].view.zoom, 4.0f);

    mfd::SetPageViewCommand viewById;
    viewById.pageId = 11U;
    viewById.view.zoom = 5.0f;
    ASSERT_TRUE(publisher.SubmitLatest(MakeBatchOf(4U, viewById)));
    publisher.Flush();
    views = ListCommands<mfd::SetPageViewCommand>(attempted);
    ASSERT_EQ(views.size(), 3U) << "a name and an id may be the same page: both views stay, oldest first";
    EXPECT_EQ(views[2].pageId, 11U);
}

/**
 * @brief A template addressed by name in one upsert and by name and generated id in the next is
 * the same template: the pending delta is kept. Without a shared identifier nothing proves it.
 */
TEST(LatestBatchPublisherTests, PendingDynamicDeltaSurvivesWhenBothUpsertsShareOneTemplateIdentifier)
{
    for (const bool pendingByName : {true, false})
    {
        mfd::CommandBatch attempted;
        mfd::client::LatestBatchPublisher publisher([&attempted](const mfd::CommandBatch& batch)
        {
            attempted = batch;
            return false;
        });

        mfd::UpsertDynamicReticleCommand upsert = MakeTrackUpsert();
        upsert.templateId = pendingByName ? "track" : "";
        upsert.templateTransportId = pendingByName ? 0U : 77U;
        upsert.patch.primitivePatchesById[kTrackLabelPrimitiveId].textDecoration.crossed = true;
        ASSERT_TRUE(publisher.SubmitLatest(MakeBatchOf(1U, upsert)));
        publisher.Flush();

        upsert.templateId = "track";
        upsert.templateTransportId = 77U;
        upsert.patch = {};
        upsert.patch.position = mfd::Vec2 {0.3f, 0.4f};
        ASSERT_TRUE(publisher.SubmitLatest(MakeBatchOf(2U, upsert)));
        publisher.Flush();

        const std::vector<mfd::ReticlePatch> patches = ListDynamicUpsertPatches(attempted);
        ASSERT_EQ(patches.size(), 1U);
        EXPECT_TRUE(patches[0].position.has_value());
        EXPECT_TRUE(HasCrossedTrackLabel(patches[0])) << "the pending delta of the same template is lost";
    }
}

/**
 * @brief R4F-04: a template named in one upsert and identified by generated id only in the next
 * cannot be proven to be the same template, nor another one. Within one instance lifecycle the
 * runtime refuses another template, so for valid frames it is the same: the pending delta is folded.
 */
TEST(LatestBatchPublisherTests, PendingDynamicDeltaIsFoldedWhenTemplatesShareNoIdentifier)
{
    mfd::CommandBatch attempted;
    mfd::client::LatestBatchPublisher publisher([&attempted](const mfd::CommandBatch& batch)
    {
        attempted = batch;
        return false;
    });

    mfd::UpsertDynamicReticleCommand upsert = MakeTrackUpsert();
    upsert.patch.primitivePatchesById[kTrackLabelPrimitiveId].textDecoration.crossed = true;
    ASSERT_TRUE(publisher.SubmitLatest(MakeBatchOf(1U, upsert)));
    publisher.Flush();

    upsert.templateId.clear();
    upsert.templateTransportId = 77U;
    upsert.patch = {};
    upsert.patch.position = mfd::Vec2 {0.3f, 0.4f};
    ASSERT_TRUE(publisher.SubmitLatest(MakeBatchOf(2U, upsert)));
    publisher.Flush();

    const std::vector<mfd::ReticlePatch> patches = ListDynamicUpsertPatches(attempted);
    ASSERT_EQ(patches.size(), 1U);
    EXPECT_TRUE(patches[0].position.has_value());
    EXPECT_TRUE(HasCrossedTrackLabel(patches[0])) << "the pending delta of the same instance is lost";
}

/**
 * @brief Pages addressed by generated id only are distinct targets: their dynamic reticles and
 * reticle sets must not be merged because the page name is empty on both sides.
 */
TEST(LatestBatchPublisherTests, DynamicTargetsOfPagesAddressedByIdOnlyDoNotCollide)
{
    mfd::CommandBatch attempted;
    mfd::client::LatestBatchPublisher publisher([&attempted](const mfd::CommandBatch& batch)
    {
        attempted = batch;
        return false;
    });

    mfd::UpsertDynamicReticleCommand upsert;
    upsert.target.pageId = 11U;
    upsert.target.runtimeReticleId = 9001U;
    upsert.templateTransportId = 77U;
    upsert.patch.primitivePatchesById[kTrackLabelPrimitiveId].textDecoration.crossed = true;
    mfd::SetDynamicReticleSetVisibilityCommand visibility;
    visibility.pageId = 11U;
    visibility.templateTransportId = 77U;
    visibility.visible = false;
    mfd::CommandBatch first = MakeBatchOf(1U, upsert);
    first.commands.push_back(visibility);
    ASSERT_TRUE(publisher.SubmitLatest(std::move(first)));
    publisher.Flush();

    upsert.target.pageId = 12U;
    upsert.patch = {};
    upsert.patch.position = mfd::Vec2 {0.3f, 0.4f};
    visibility.pageId = 12U;
    visibility.visible = true;
    mfd::CommandBatch second = MakeBatchOf(2U, upsert);
    second.commands.push_back(visibility);
    ASSERT_TRUE(publisher.SubmitLatest(std::move(second)));
    publisher.Flush();

    const std::vector<mfd::UpsertDynamicReticleCommand> upserts =
        ListCommands<mfd::UpsertDynamicReticleCommand>(attempted);
    ASSERT_EQ(upserts.size(), 2U) << "the reticle of page 11 is merged into the reticle of page 12";
    EXPECT_EQ(upserts[0].target.pageId, 11U);
    EXPECT_TRUE(HasCrossedTrackLabel(upserts[0].patch));
    EXPECT_FALSE(upserts[0].patch.position.has_value());
    EXPECT_EQ(upserts[1].target.pageId, 12U);
    EXPECT_TRUE(upserts[1].patch.position.has_value());
    EXPECT_TRUE(upserts[1].patch.primitivePatchesById.empty());

    const std::vector<mfd::SetDynamicReticleSetVisibilityCommand> visibilities =
        ListCommands<mfd::SetDynamicReticleSetVisibilityCommand>(attempted);
    ASSERT_EQ(visibilities.size(), 2U) << "the set of page 11 is replaced by the set of page 12";
    EXPECT_EQ(visibilities[0].pageId, 11U);
    EXPECT_FALSE(visibilities[0].visible);
    EXPECT_EQ(visibilities[1].pageId, 12U);
    EXPECT_TRUE(visibilities[1].visible);
}

/**
 * @brief Commands submitted together with a reset, after it, describe the state wanted after the
 * reset: they survive a newer batch like any other pending delta. Commands before it are void.
 */
TEST(LatestBatchPublisherTests, CommandsFollowingAPendingResetSurviveANewerBatch)
{
    mfd::CommandBatch attempted;
    mfd::client::LatestBatchPublisher publisher([&attempted](const mfd::CommandBatch& batch)
    {
        attempted = batch;
        return false;
    });

    mfd::UpdateReticleCommand voided;
    voided.target = {"HUD", "voided"};
    voided.patch.visible = false;
    mfd::UpdateReticleCommand status;
    status.target = {"HUD", "status"};
    status.patch.text = "SYNC";
    mfd::UpdateWindowDisplayCommand display;
    display.patch.brightness = 0.5f;
    mfd::UpsertDynamicReticleCommand upsert = MakeTrackUpsert();
    upsert.patch.primitivePatchesById[kTrackLabelPrimitiveId].text = "A1";

    mfd::CommandBatch resync = MakeBatchOf(1U, voided);
    resync.commands.push_back(mfd::ResetWindowCommand {});
    resync.commands.push_back(display);
    resync.commands.push_back(status);
    resync.commands.push_back(upsert);
    ASSERT_TRUE(publisher.SubmitLatest(std::move(resync)));
    publisher.Flush();

    upsert.patch = {};
    upsert.patch.position = mfd::Vec2 {0.3f, 0.4f};
    ASSERT_TRUE(publisher.SubmitLatest(MakeBatchOf(2U, upsert)));
    publisher.Flush();

    ASSERT_FALSE(attempted.commands.empty());
    EXPECT_TRUE(std::holds_alternative<mfd::ResetWindowCommand>(attempted.commands.front()));
    EXPECT_EQ(ListCommands<mfd::ResetWindowCommand>(attempted).size(), 1U);
    EXPECT_EQ(FindStaticReticleUpdate(attempted, "HUD", "voided"), nullptr) << "a command preceding the reset is void";
    const mfd::UpdateReticleCommand* keptStatus = FindStaticReticleUpdate(attempted, "HUD", "status");
    ASSERT_NE(keptStatus, nullptr) << "the static state submitted with the reset is lost";
    EXPECT_EQ(keptStatus->patch.text, std::optional<std::string> {"SYNC"});
    EXPECT_EQ(ListCommands<mfd::UpdateWindowDisplayCommand>(attempted).size(), 1U)
        << "the window display submitted with the reset is lost";
    const std::vector<mfd::ReticlePatch> patches = ListDynamicUpsertPatches(attempted);
    ASSERT_EQ(patches.size(), 1U);
    EXPECT_TRUE(patches[0].position.has_value());
    const auto label = patches[0].primitivePatchesById.find(kTrackLabelPrimitiveId);
    ASSERT_NE(label, patches[0].primitivePatchesById.end()) << "the dynamic state submitted with the reset is lost";
    EXPECT_EQ(label->second.text, std::optional<std::string> {"A1"});
}

/**
 * @brief A batch above the atomic work limit of the runtime is sent as consecutive batches of at
 * most 512 units that keep the command order, the sequence and the mapping hash.
 */
TEST(LatestBatchPublisherTests, OversizedBatchIsSentAsConsecutiveAtomicBatches)
{
    std::vector<mfd::CommandBatch> offered;
    mfd::client::LatestBatchPublisher publisher([&offered](const mfd::CommandBatch& batch)
    {
        offered.push_back(batch);
        return true;
    });

    mfd::CommandBatch oversized = MakeSingleUpsertBatch(7U, 1U, 300U);
    oversized.commands.push_back(mfd::ActivatePageCommand {"HUD"});
    std::vector<mfd::RuntimeDynamicId> bulkIds;
    for (mfd::RuntimeDynamicId runtimeId = 301U; runtimeId <= 600U; ++runtimeId)
    {
        bulkIds.push_back(runtimeId);
    }
    oversized.commands.push_back(MakeTrackBulkUpsert(bulkIds));
    const std::vector<mfd::RuntimeDynamicId> submittedIds = ListUpsertedRuntimeIds(oversized);
    ASSERT_EQ(mfd::detail::EstimateCommandWorkUnits(oversized), 601U);
    ASSERT_TRUE(publisher.SubmitLatest(std::move(oversized)));
    publisher.Flush();

    ASSERT_EQ(offered.size(), 2U) << "Flush returns once every part was sent";
    std::vector<mfd::RuntimeDynamicId> deliveredIds;
    for (const mfd::CommandBatch& batch : offered)
    {
        EXPECT_LE(mfd::detail::EstimateCommandWorkUnits(batch), mfd::detail::kMaxAtomicCommandWorkUnits);
        EXPECT_EQ(batch.sequence, 7U);
        EXPECT_EQ(batch.mappingHash, "hash-alpha");
        const std::vector<mfd::RuntimeDynamicId> ids = ListUpsertedRuntimeIds(batch);
        deliveredIds.insert(deliveredIds.end(), ids.begin(), ids.end());
    }
    EXPECT_EQ(mfd::detail::EstimateCommandWorkUnits(offered[0]), mfd::detail::kMaxAtomicCommandWorkUnits);
    EXPECT_EQ(deliveredIds, submittedIds) << "every upsert is sent once, in the submitted order";
    EXPECT_EQ(ListCommands<mfd::ActivatePageCommand>(offered[0]).size(), 1U);
    const std::vector<mfd::UpsertDynamicReticlesCommand> tail =
        ListCommands<mfd::UpsertDynamicReticlesCommand>(offered[1]);
    ASSERT_EQ(tail.size(), 1U);
    EXPECT_EQ(tail[0].page, "HUD");
    EXPECT_EQ(tail[0].templateId, "track");
    EXPECT_TRUE(publisher.LastError().empty());
}

/**
 * @brief F02: a persistent failure costs at most one attempt per accepted submission, never a busy loop.
 */
TEST(LatestBatchPublisherTests, PersistentFailureAttemptsAtMostOncePerSubmission)
{
    ScriptedTransport transport({SendStep {SendHold::UntilReleased, false}}, false);
    mfd::client::LatestBatchPublisher publisher(
        [&transport](const mfd::CommandBatch& batch) { return transport.Send(batch); }, ScriptedTransportError);
    transport.ArmRunawayGuard(publisher, kRunawayAttemptLimit);

    ASSERT_TRUE(publisher.SubmitLatest(MakeVisibilityBatch(1U, "a", true)));
    ASSERT_TRUE(transport.WaitUntilEntered(0U));
    ASSERT_TRUE(publisher.SubmitLatest(MakeVisibilityBatch(2U, "b", false)));
    ASSERT_TRUE(publisher.SubmitLatest(MakeVisibilityBatch(3U, "c", true)));
    transport.Release(0U);
    publisher.Flush();
    // Two submissions during the send coalesce into one retry; its failure blocks.
    EXPECT_EQ(transport.Attempts().size(), 2U);
    publisher.Flush();
    EXPECT_EQ(transport.Attempts().size(), 2U);
    EXPECT_TRUE(publisher.IsReady());
    EXPECT_EQ(publisher.LastError(), kScriptedTransportError);

    ASSERT_TRUE(publisher.SubmitLatest(MakeVisibilityBatch(4U, "d", false)));
    publisher.Flush();
    publisher.Flush();

    const std::vector<mfd::CommandBatch> attempts = transport.Attempts();
    ASSERT_EQ(attempts.size(), 3U);
    EXPECT_EQ(StaticReticleNames(attempts[1]), (std::vector<std::string> {"a", "b", "c"}));
    EXPECT_EQ(StaticReticleNames(attempts[2]), (std::vector<std::string> {"a", "b", "c", "d"}));
    EXPECT_TRUE(publisher.IsReady());
    EXPECT_EQ(publisher.LastError(), kScriptedTransportError);
}

TEST(LatestBatchPublisherShutdownDeathTest, StopDuringRetryOfConcurrentSubmissionDropsIt)
{
    EXPECT_EXIT({ CheckStopDuringRetryOfConcurrentSubmission(); ExitWithShutdownTestResult(); },
                testing::ExitedWithCode(EXIT_SUCCESS), "");
}

/**
 * @brief R4A-01: a failing send callback that submits on every attempt does not start a retry loop.
 *
 * The callback runs on the worker thread: its submission is kept and merged, but it does not
 * count as a batch accepted during the send, so the failure blocks until an external submission.
 */
TEST(LatestBatchPublisherTests, SubmissionFromFailingSendCallbackDoesNotLoopAndIsKept)
{
    ScriptedTransport transport({}, false);
    mfd::client::LatestBatchPublisher* callbackPublisher = nullptr;
    std::uint32_t callbackSequence = 100U;
    mfd::client::LatestBatchPublisher publisher(
        [&transport, &callbackPublisher, &callbackSequence](const mfd::CommandBatch& batch)
        {
            ++callbackSequence;
            EXPECT_TRUE(callbackPublisher->SubmitLatest(
                MakeVisibilityBatch(callbackSequence, "cb" + std::to_string(callbackSequence), true)));
            return transport.Send(batch);
        },
        ScriptedTransportError);
    callbackPublisher = &publisher;
    transport.ArmRunawayGuard(publisher, kRunawayAttemptLimit);

    ASSERT_TRUE(publisher.SubmitLatest(MakeVisibilityBatch(1U, "a", true)));
    publisher.Flush();
    EXPECT_EQ(transport.Attempts().size(), 1U);
    EXPECT_TRUE(publisher.IsReady());

    // The next external submission retries everything, the callback's submission included.
    ASSERT_TRUE(publisher.SubmitLatest(MakeVisibilityBatch(2U, "b", false)));
    publisher.Flush();

    const std::vector<mfd::CommandBatch> attempts = transport.Attempts();
    ASSERT_EQ(attempts.size(), 2U);
    EXPECT_EQ(StaticReticleNames(attempts[1]), (std::vector<std::string> {"a", "cb101", "b"}));
    EXPECT_TRUE(publisher.IsReady());
    EXPECT_EQ(publisher.LastError(), kScriptedTransportError);
}

/**
 * @brief R4A-01: the error callback also runs on the worker thread; its submission does not loop either.
 */
TEST(LatestBatchPublisherTests, SubmissionFromErrorCallbackDoesNotLoopAndIsKept)
{
    ScriptedTransport transport({}, false);
    mfd::client::LatestBatchPublisher* callbackPublisher = nullptr;
    mfd::client::LatestBatchPublisher publisher(
        [&transport](const mfd::CommandBatch& batch) { return transport.Send(batch); },
        [&callbackPublisher]()
        {
            EXPECT_TRUE(callbackPublisher->SubmitLatest(MakeVisibilityBatch(50U, "fromError", true)));
            return ScriptedTransportError();
        });
    callbackPublisher = &publisher;
    transport.ArmRunawayGuard(publisher, kRunawayAttemptLimit);

    ASSERT_TRUE(publisher.SubmitLatest(MakeVisibilityBatch(1U, "a", true)));
    publisher.Flush();
    EXPECT_EQ(transport.Attempts().size(), 1U);

    ASSERT_TRUE(publisher.SubmitLatest(MakeVisibilityBatch(2U, "b", false)));
    publisher.Flush();

    const std::vector<mfd::CommandBatch> attempts = transport.Attempts();
    ASSERT_EQ(attempts.size(), 2U);
    EXPECT_EQ(StaticReticleNames(attempts[1]), (std::vector<std::string> {"a", "fromError", "b"}));
    EXPECT_TRUE(publisher.IsReady());
}

/**
 * @brief R4D-01: a submission refused by the widget limit wakes the blocked retry; once the
 * transport has recovered, that one wake-up drains all 4000 pending widget commands, 512 per
 * attempt and in submission order, before Flush() returns.
 */
TEST(LatestBatchPublisherTests, WidgetQueueRefusalRetriesBlockedBatchAfterTransportRecovers)
{
    ScriptedTransport transport(std::vector<SendStep>(kOutageFrames, SendStep {SendHold::Immediate, false}), true);
    mfd::client::LatestBatchPublisher publisher(
        [&transport](const mfd::CommandBatch& batch) { return transport.Send(batch); }, ScriptedTransportError);
    transport.ArmRunawayGuard(publisher, kOutageFrames + kOutageDrainAttempts + kRunawayAttemptLimit);
    FillWidgetQueueDuringOutage(publisher, transport);

    // The transport has recovered. LastError() is not read right after the refusal: the woken
    // retry may already have cleared the refusal text.
    EXPECT_FALSE(publisher.SubmitLatest(MakeWidgetBatch(5U, 200U, kOutageWidgets)));
    publisher.Flush();
    EXPECT_EQ(transport.Attempts().size(), kOutageFrames + kOutageDrainAttempts);
    EXPECT_EQ(WidgetIdsSentFrom(transport, kOutageFrames), ExpectedWidgetIds(0U, kOutageWidgets));
    EXPECT_TRUE(publisher.LastError().empty());

    // The queue is empty again: the caller's retry of the refused batch is accepted and sent.
    ASSERT_TRUE(publisher.SubmitLatest(MakeWidgetBatch(5U, 200U, kOutageWidgets)));
    publisher.Flush();
    const std::vector<mfd::CommandBatch> attempts = transport.Attempts();
    ASSERT_EQ(attempts.size(), kOutageFrames + kOutageDrainAttempts + 1U);
    EXPECT_EQ(WidgetIdsSentFrom(transport, attempts.size() - 1U), ExpectedWidgetIds(kOutageWidgets, 200U));
    EXPECT_EQ(attempts.back().sequence, 5U);
}

/**
 * @brief R4D-01 with the 512-unit split: a refusal made while the recovered transport drains the
 * queue wakes nothing extra and starves nothing; the drain completes and the batch is accepted after.
 */
TEST(LatestBatchPublisherTests, WidgetQueueRefusalWhileDrainingDoesNotInterruptTheDrain)
{
    std::vector<SendStep> steps(kOutageFrames, SendStep {SendHold::Immediate, false});
    steps.push_back(SendStep {SendHold::UntilReleased, true}); // First chunk of the drain.
    ScriptedTransport transport(std::move(steps), true);
    mfd::client::LatestBatchPublisher publisher(
        [&transport](const mfd::CommandBatch& batch) { return transport.Send(batch); }, ScriptedTransportError);
    transport.ArmRunawayGuard(publisher, kOutageFrames + kOutageDrainAttempts + kRunawayAttemptLimit);
    FillWidgetQueueDuringOutage(publisher, transport);

    EXPECT_FALSE(publisher.SubmitLatest(MakeWidgetBatch(5U, 200U, kOutageWidgets)));
    ASSERT_TRUE(transport.WaitUntilEntered(kOutageFrames));
    // 512 in flight + 3488 pending + 200 > 4096: refused again, while nothing is blocked.
    const bool acceptedWhileDraining = publisher.SubmitLatest(MakeWidgetBatch(6U, 200U, kOutageWidgets));
    transport.Release(kOutageFrames);
    publisher.Flush();

    EXPECT_FALSE(acceptedWhileDraining);
    EXPECT_EQ(transport.Attempts().size(), kOutageFrames + kOutageDrainAttempts);
    EXPECT_EQ(WidgetIdsSentFrom(transport, kOutageFrames), ExpectedWidgetIds(0U, kOutageWidgets));

    ASSERT_TRUE(publisher.SubmitLatest(MakeWidgetBatch(6U, 200U, kOutageWidgets)));
    publisher.Flush();
    EXPECT_EQ(transport.Attempts().size(), kOutageFrames + kOutageDrainAttempts + 1U);
    EXPECT_EQ(WidgetIdsSentFrom(transport, kOutageFrames + kOutageDrainAttempts),
              ExpectedWidgetIds(kOutageWidgets, 200U));
}

/**
 * @brief R4D-01: during a persistent outage, each refusal makes the worker take exactly one batch
 * (the first 512 widget commands), never a busy loop; the 4000 pending commands stay intact and
 * are all delivered, in order, once the transport recovers.
 */
TEST(LatestBatchPublisherTests, WidgetQueueRefusalDuringPersistentFailureCostsOneAttemptEach)
{
    constexpr std::size_t kRefusals = 3U;
    ScriptedTransport transport(
        std::vector<SendStep>(kOutageFrames + kRefusals, SendStep {SendHold::Immediate, false}), true);
    mfd::client::LatestBatchPublisher publisher(
        [&transport](const mfd::CommandBatch& batch) { return transport.Send(batch); }, ScriptedTransportError);
    transport.ArmRunawayGuard(publisher, kOutageFrames + kRefusals + kOutageDrainAttempts + kRunawayAttemptLimit);
    FillWidgetQueueDuringOutage(publisher, transport);

    for (std::size_t refusal = 0U; refusal < kRefusals; ++refusal)
    {
        EXPECT_FALSE(publisher.SubmitLatest(MakeWidgetBatch(5U, kWidgetQueueLimit, kOutageWidgets)));
        publisher.Flush();
        publisher.Flush();
        EXPECT_EQ(transport.Attempts().size(), kOutageFrames + refusal + 1U);
        EXPECT_EQ(WidgetIdsSentFrom(transport, kOutageFrames + refusal), ExpectedWidgetIds(0U, kWidgetsPerAttempt));
    }
    EXPECT_EQ(transport.Attempts().back().sequence, kOutageFrames);
    EXPECT_TRUE(publisher.IsReady());
    EXPECT_EQ(publisher.LastError(), kScriptedTransportError);

    // The transport has recovered: one more refusal drains everything, in order.
    EXPECT_FALSE(publisher.SubmitLatest(MakeWidgetBatch(5U, kWidgetQueueLimit, kOutageWidgets)));
    publisher.Flush();
    EXPECT_EQ(transport.Attempts().size(), kOutageFrames + kRefusals + kOutageDrainAttempts);
    EXPECT_EQ(WidgetIdsSentFrom(transport, kOutageFrames + kRefusals), ExpectedWidgetIds(0U, kOutageWidgets));
    EXPECT_TRUE(publisher.LastError().empty());
}

/**
 * @brief R4D-01: a send callback whose submissions are refused by the full queue cannot start a retry loop.
 */
TEST(LatestBatchPublisherTests, WidgetQueueRefusalFromSendCallbackDoesNotLoop)
{
    ScriptedTransport transport({}, false);
    mfd::client::LatestBatchPublisher* callbackPublisher = nullptr;
    std::size_t callbackRefusals = 0U;
    mfd::client::LatestBatchPublisher publisher(
        [&transport, &callbackPublisher, &callbackRefusals](const mfd::CommandBatch& batch)
        {
            if (!callbackPublisher->SubmitLatest(MakeWidgetBatch(100U, kWidgetQueueLimit)))
            {
                ++callbackRefusals;
            }
            return transport.Send(batch);
        },
        ScriptedTransportError);
    callbackPublisher = &publisher;
    transport.ArmRunawayGuard(publisher, kRunawayAttemptLimit);
    FillWidgetQueueDuringOutage(publisher, transport);

    EXPECT_FALSE(publisher.SubmitLatest(MakeWidgetBatch(5U, 200U, kOutageWidgets)));
    publisher.Flush();

    // One attempt for the external refusal; the callback's own refusals wake nothing.
    EXPECT_EQ(transport.Attempts().size(), kOutageFrames + 1U);
    EXPECT_EQ(callbackRefusals, kOutageFrames + 1U);
    EXPECT_TRUE(publisher.IsReady());
}

/**
 * @brief Anti-freeze, with the real CommandClient: two valid frames whose merge exceeds 512 work
 * units must not leave the publisher with a batch that the client refuses for ever.
 */
TEST(LatestBatchPublisherTests, MergedBatchAboveTheAtomicWorkLimitDoesNotBlockThePublisher)
{
    std::vector<std::string> payloads;
    mfd::CommandClient client(std::make_unique<RecordingChannel>(payloads));
    std::size_t sendCount = 0U;
    mfd::client::LatestBatchPublisher publisher(
        [&client, &sendCount](const mfd::CommandBatch& batch)
        {
            ++sendCount;
            return sendCount > 1U && client.SendBatch(batch);
        },
        [&client]() { return client.LastError(); });

    ASSERT_TRUE(publisher.SubmitLatest(MakeSingleUpsertBatch(1U, 1U, 300U)));
    publisher.Flush();
    ASSERT_TRUE(payloads.empty()) << "the first frame is refused and waits for the next submission";

    ASSERT_TRUE(publisher.SubmitLatest(MakeSingleUpsertBatch(2U, 301U, 300U)));
    publisher.Flush();
    EXPECT_TRUE(publisher.LastError().empty()) << publisher.LastError();

    ASSERT_TRUE(publisher.SubmitLatest(MakeSingleUpsertBatch(3U, 601U, 10U)));
    publisher.Flush();
    EXPECT_TRUE(publisher.LastError().empty()) << "a later frame is still blocked: " << publisher.LastError();

    std::vector<bool> delivered(611U, false);
    std::size_t deliveredCount = 0U;
    for (const std::string& payload : payloads)
    {
        const std::optional<mfd::CommandBatch> decoded = mfd::DeserializeCommandBatch(payload);
        ASSERT_TRUE(decoded.has_value());
        for (const mfd::RuntimeDynamicId runtimeId : ListUpsertedRuntimeIds(*decoded))
        {
            ASSERT_LT(runtimeId, delivered.size());
            EXPECT_FALSE(delivered[runtimeId]) << "runtime id " << runtimeId << " is sent twice";
            delivered[runtimeId] = true;
            ++deliveredCount;
        }
    }
    EXPECT_EQ(deliveredCount, 610U) << "every reticle of the three frames reaches the transport";
}

/**
 * @brief When the first part of an oversized batch is refused, it is retried with the remainder:
 * nothing is lost and nothing is sent twice.
 */
TEST(LatestBatchPublisherTests, RefusedPartOfAnOversizedBatchIsRetriedWithItsRemainder)
{
    std::vector<mfd::CommandBatch> accepted;
    std::size_t sendCount = 0U;
    mfd::client::LatestBatchPublisher publisher([&accepted, &sendCount](const mfd::CommandBatch& batch)
    {
        ++sendCount;
        if (sendCount == 1U)
        {
            return false;
        }
        accepted.push_back(batch);
        return true;
    });

    mfd::CommandBatch oversized = MakeSingleUpsertBatch(1U, 1U, 600U);
    const std::vector<mfd::RuntimeDynamicId> submittedIds = ListUpsertedRuntimeIds(oversized);
    ASSERT_TRUE(publisher.SubmitLatest(std::move(oversized)));
    publisher.Flush();
    ASSERT_TRUE(accepted.empty()) << "the remainder must not overtake the refused part";

    mfd::CommandBatch activation = MakeBatchOf(2U, mfd::ActivatePageCommand {"HUD"});
    activation.mappingHash = "hash-alpha";
    ASSERT_TRUE(publisher.SubmitLatest(std::move(activation)));
    publisher.Flush();

    std::vector<mfd::RuntimeDynamicId> deliveredIds;
    std::size_t activations = 0U;
    for (const mfd::CommandBatch& batch : accepted)
    {
        EXPECT_LE(mfd::detail::EstimateCommandWorkUnits(batch), mfd::detail::kMaxAtomicCommandWorkUnits);
        const std::vector<mfd::RuntimeDynamicId> ids = ListUpsertedRuntimeIds(batch);
        deliveredIds.insert(deliveredIds.end(), ids.begin(), ids.end());
        activations += ListCommands<mfd::ActivatePageCommand>(batch).size();
    }
    EXPECT_EQ(deliveredIds, submittedIds);
    EXPECT_EQ(activations, 1U);
}

namespace
{
// F01: removal then recreation of a dynamic reticle. These tests apply the batches the publisher
// delivers to a real runtime and compare the result with the frames applied one after the other.

constexpr const char* kLifecyclePage = "Radar";
constexpr mfd::TransportId kLifecyclePageId = 11U;
constexpr const char* kLifecycleMappingHash = "lifecycle-map";

/** @brief One dynamic reticle template of the lifecycle scene, with its generated ids. */
struct LifecycleTemplate
{
    const char* name;
    mfd::TransportId transportId;
    mfd::TransportId labelId;
};

constexpr LifecycleTemplate kTrackTemplate {"track", 55U, 61U};
constexpr LifecycleTemplate kBoxTemplate {"box", 56U, 62U};
constexpr LifecycleTemplate kLifecycleTemplates[] = {kTrackTemplate, kBoxTemplate};

/** @brief Builds a template whose only primitive is the text primitive `label`. */
mfd::ReticleGroup MakeLabelTemplate(const std::string& name, std::string text, const bool underlined)
{
    mfd::TextGeometry geometry;
    geometry.text = std::move(text);
    geometry.decoration.underlined = underlined;

    mfd::Primitive label;
    label.id = "label";
    label.type = mfd::PrimitiveType::Text;
    label.geometry = std::move(geometry);

    mfd::ReticleGroup reticle;
    reticle.id = name;
    reticle.primitives.push_back(std::move(label));
    return reticle;
}

/** @brief One page binding two templates whose defaults differ in every field the tests patch. */
mfd::MfdDocument MakeLifecycleDocument()
{
    mfd::PageDefinition page;
    page.name = kLifecyclePage;
    page.normalizedName = "radar";
    page.title = kLifecyclePage;
    page.defaultPage = true;
    page.layers.push_back(mfd::PageLayerDefinition {std::string(mfd::kDefaultPageLayerId)});
    page.dynamicReticleBindings.push_back(
        mfd::DynamicReticleLayerBinding {kTrackTemplate.name, std::string(mfd::kDefaultPageLayerId), 0});
    page.dynamicReticleBindings.push_back(
        mfd::DynamicReticleLayerBinding {kBoxTemplate.name, std::string(mfd::kDefaultPageLayerId), 1});

    mfd::ReticleGroup box = MakeLabelTemplate(kBoxTemplate.name, "BOX", true);
    box.transform.scale = mfd::Vec2 {2.0f, 2.0f};
    box.overrides.color = mfd::ColorRgba {0, 0, 255, 255};

    mfd::MfdDocument document;
    document.pages.push_back(std::move(page));
    document.reticleLibrary.emplace(kTrackTemplate.name, MakeLabelTemplate(kTrackTemplate.name, "TRK", false));
    document.reticleLibrary.emplace(kBoxTemplate.name, std::move(box));
    return document;
}

mfd::GeneratedTransportMap MakeLifecycleTransportMap()
{
    mfd::GeneratedTransportMap map;
    map.mappingHash = kLifecycleMappingHash;
    map.pages.push_back({kLifecyclePageId, kLifecyclePage, "radar", false, true});
    for (const LifecycleTemplate& templ : kLifecycleTemplates)
    {
        map.templates.push_back({templ.transportId, templ.name, templ.name});
        map.primitives.push_back(
            {templ.labelId, mfd::TransportPrimitiveOwnerKind::Template, templ.transportId, "label", "label", "text", true});
    }
    return map;
}

/**
 * @brief Describes everything the lifecycle tests can change on a dynamic reticle instance. The id is
 * normalized: the runtime resolves reticle ids without case, whichever spelling created the instance.
 */
std::string DescribeDynamicReticle(const mfd::ReticleGroup& reticle)
{
    std::ostringstream text;
    text << mfd::NormalizePageName(reticle.id) << " template=" << reticle.sourceTemplateId << " visible=" << reticle.visible
         << " position=" << reticle.transform.position.x << ',' << reticle.transform.position.y
         << " rotation=" << reticle.transform.rotationDegrees << " scale=" << reticle.transform.scale.x << ','
         << reticle.transform.scale.y;
    if (reticle.overrides.color.has_value())
    {
        text << " color=" << static_cast<int>(reticle.overrides.color->r) << ','
             << static_cast<int>(reticle.overrides.color->g) << ',' << static_cast<int>(reticle.overrides.color->b);
    }
    for (const mfd::Primitive& primitive : reticle.primitives)
    {
        text << " [" << primitive.id << " visible=" << primitive.style.visible;
        if (const auto* geometry = std::get_if<mfd::TextGeometry>(&primitive.geometry))
        {
            text << " text=" << geometry->text << " decoration=" << geometry->decoration.boxed
                 << geometry->decoration.crossed << geometry->decoration.underlined
                 << geometry->decoration.struckThrough;
        }
        text << ']';
    }
    return text.str();
}

/** @brief Filler reticles of the property test are named `f<index>`. */
bool IsFillerReticleId(const std::string& reticleId)
{
    return !reticleId.empty() && (reticleId.front() == 'f' || reticleId.front() == 'F');
}

/** @brief Runtime scene and command processor of the lifecycle tests (transactional batches). */
class LifecycleRuntime
{
public:
    LifecycleRuntime() : scene_(MakeLifecycleDocument(), MakeLifecycleTransportMap()), processor_(scene_) {}

    bool Apply(const mfd::CommandBatch& batch) { return processor_.Submit(batch); }

    /** @brief Applies one datagram as the runtime receives it from CommandClient. */
    bool ApplyPayload(const std::string& payload) { return processor_.Submit(std::string_view(payload)); }

    bool ApplyAll(const std::vector<mfd::CommandBatch>& batches)
    {
        for (const mfd::CommandBatch& batch : batches)
        {
            if (!Apply(batch))
            {
                return false;
            }
        }
        return true;
    }

    std::string LastError() const { return processor_.LastError(); }

    const mfd::ReticleGroup* FindDynamicReticle(const std::string& reticleId) const
    {
        for (const mfd::ReticleGroup* reticle : scene_.CollectPageReticlePointers(kLifecyclePage))
        {
            if (reticle != nullptr && reticle->id == reticleId && scene_.HasDynamicReticle(kLifecyclePage, reticleId))
            {
                return reticle;
            }
        }
        return nullptr;
    }

    /**
     * @brief Dynamic reticles of the page, by normalized id, each with the visibility the runtime
     * renders (set-level visibility included). Creation order is not compared (see the report of F01).
     */
    std::map<std::string, std::string> DynamicReticles() const
    {
        std::map<std::string, std::string> descriptions = DescribeDynamicReticles(false);
        for (const mfd::ReticleGroup& rendered : scene_.CollectPageReticles(kLifecyclePage))
        {
            const auto description = descriptions.find(mfd::NormalizePageName(rendered.id));
            if (description != descriptions.end())
            {
                description->second += rendered.visible ? " rendered=1" : " rendered=0";
            }
        }
        return descriptions;
    }

    /**
     * @brief Same as DynamicReticles(), for the visible reticles only, filler reticles (ids starting
     * with `f`, only ever created and moved) left out.
     */
    std::map<std::string, std::string> VisibleDynamicReticles() const { return DescribeDynamicReticles(true); }

private:
    std::map<std::string, std::string> DescribeDynamicReticles(const bool visibleLifecycleOnly) const
    {
        std::map<std::string, std::string> descriptions;
        for (const mfd::ReticleGroup* reticle : scene_.CollectPageReticlePointers(kLifecyclePage))
        {
            const bool described = reticle != nullptr && (!visibleLifecycleOnly ||
                                                          (reticle->visible && !IsFillerReticleId(reticle->id)));
            if (described && scene_.HasDynamicReticle(kLifecyclePage, reticle->id))
            {
                descriptions.emplace(mfd::NormalizePageName(reticle->id), DescribeDynamicReticle(*reticle));
            }
        }
        return descriptions;
    }

    mfd::SceneRegistry scene_;
    mfd::CommandProcessor processor_;
};

mfd::DynamicReticleHandle NamedLifecycleTarget(const std::string& reticleId)
{
    return mfd::DynamicReticleHandle {kLifecyclePage, reticleId, 0U, 0U};
}

mfd::DynamicReticleHandle GeneratedLifecycleTarget(const mfd::RuntimeDynamicId runtimeReticleId)
{
    return mfd::DynamicReticleHandle {kLifecyclePage, {}, 0U, runtimeReticleId};
}

/** @brief Id of the runtime instance a target designates (a runtime id only becomes an alias). */
std::string RuntimeReticleId(const mfd::DynamicReticleHandle& target)
{
    return target.reticleId.empty() ? "__runtime_dynamic_" + std::to_string(target.runtimeReticleId)
                                    : target.reticleId;
}

mfd::CommandBatch MakeLifecycleBatch()
{
    mfd::CommandBatch batch;
    batch.mappingHash = kLifecycleMappingHash;
    return batch;
}

mfd::CommandBatch MakeLifecycleBatchOf(mfd::UserCommand command)
{
    mfd::CommandBatch batch = MakeLifecycleBatch();
    batch.commands.push_back(std::move(command));
    return batch;
}

mfd::UpsertDynamicReticleCommand MakeLifecycleUpsert(const mfd::DynamicReticleHandle& target,
                                                     const LifecycleTemplate& templ,
                                                     mfd::ReticlePatch patch)
{
    mfd::UpsertDynamicReticleCommand upsert;
    upsert.target = target;
    upsert.templateId = templ.name;
    upsert.templateTransportId = templ.transportId;
    upsert.patch = std::move(patch);
    return upsert;
}

mfd::UpsertDynamicReticlesCommand MakeLifecycleBulkUpsert(const LifecycleTemplate& templ)
{
    mfd::UpsertDynamicReticlesCommand bulk;
    bulk.page = kLifecyclePage;
    bulk.templateId = templ.name;
    bulk.templateTransportId = templ.transportId;
    return bulk;
}

/** @brief Sets every field whose template default a recreation must restore. */
mfd::ReticlePatch MakeObsoleteStatePatch()
{
    mfd::ReticlePatch patch;
    patch.visible = false;
    patch.color = mfd::ColorRgba {255, 0, 0, 255};
    patch.scale = mfd::Vec2 {3.0f, 3.0f};
    patch.text = "OLD";
    patch.primitivePatches["label"].textDecoration.crossed = true;
    patch.primitivePatches["label"].textDecoration.underlined = false;
    return patch;
}

mfd::ReticlePatch MakeMovePatch()
{
    mfd::ReticlePatch patch;
    patch.position = mfd::Vec2 {0.25f, -0.5f};
    return patch;
}

/** @brief Position-only patch at `x`. */
mfd::ReticlePatch MakePositionPatch(const float x)
{
    mfd::ReticlePatch patch;
    patch.position = mfd::Vec2 {x, 0.0f};
    return patch;
}

/** @brief Expects the recreated instance to equal the instance a fresh runtime builds from @p creation. */
void ExpectFreshInstance(const LifecycleRuntime& runtime,
                         const mfd::CommandBatch& creation,
                         const mfd::DynamicReticleHandle& target)
{
    LifecycleRuntime fresh;
    ASSERT_TRUE(fresh.Apply(creation)) << fresh.LastError();
    const std::string reticleId = RuntimeReticleId(target);
    const mfd::ReticleGroup* expected = fresh.FindDynamicReticle(reticleId);
    const mfd::ReticleGroup* recreated = runtime.FindDynamicReticle(reticleId);
    ASSERT_NE(expected, nullptr);
    ASSERT_NE(recreated, nullptr) << "the recreated reticle is missing";
    EXPECT_EQ(recreated->sourceTemplateId, expected->sourceTemplateId);
    EXPECT_EQ(recreated->visible, expected->visible) << "visibility of the removed instance kept";
    EXPECT_EQ(recreated->overrides.color.has_value(), expected->overrides.color.has_value())
        << "colour of the removed instance kept";
    EXPECT_FLOAT_EQ(recreated->transform.scale.x, expected->transform.scale.x) << "scale of the removed instance kept";
    EXPECT_EQ(DescribeDynamicReticle(*recreated), DescribeDynamicReticle(*expected))
        << "text or decorations of the removed instance kept";
}

/** @brief Applies the submitted frames one after the other and the delivered batches, and compares. */
void ExpectSequentialRuntimeState(const std::vector<mfd::CommandBatch>& submitted,
                                  const std::vector<mfd::CommandBatch>& delivered,
                                  LifecycleRuntime& coalesced)
{
    LifecycleRuntime sequential;
    ASSERT_TRUE(sequential.ApplyAll(submitted)) << "invalid test frames: " << sequential.LastError();
    EXPECT_TRUE(coalesced.ApplyAll(delivered)) << "the runtime refused a coalesced batch: " << coalesced.LastError();
    EXPECT_EQ(coalesced.DynamicReticles(), sequential.DynamicReticles());
}

/** @brief Kinds of the dynamic commands of a batch, in order: `R` removal, `U` upsert, `B` bulk upsert. */
std::string DynamicCommandKinds(const mfd::CommandBatch& batch)
{
    std::string kinds;
    for (const mfd::UserCommand& command : batch.commands)
    {
        if (std::holds_alternative<mfd::RemoveDynamicReticleCommand>(command))
        {
            kinds.push_back('R');
        }
        else if (std::holds_alternative<mfd::UpsertDynamicReticleCommand>(command))
        {
            kinds.push_back('U');
        }
        else if (std::holds_alternative<mfd::UpsertDynamicReticlesCommand>(command))
        {
            kinds.push_back('B');
        }
    }
    return kinds;
}

/**
 * @brief Delivers a creation, then submits a removal and a recreation while the worker is busy.
 * @param target Reticle addressed by authored name or by runtime id.
 * @param recreated Template of the recreation.
 */
void CheckRecreationBehindABusyWorker(const mfd::DynamicReticleHandle& target, const LifecycleTemplate& recreated)
{
    HeldFirstSendTransport transport(true);
    mfd::client::LatestBatchPublisher publisher(
        [&transport](const mfd::CommandBatch& batch) { return transport.Send(batch); });

    std::vector<mfd::CommandBatch> submitted;
    submitted.push_back(MakeLifecycleBatchOf(MakeLifecycleUpsert(target, kTrackTemplate, MakeObsoleteStatePatch())));
    submitted.push_back(MakeLifecycleBatchOf(mfd::RemoveDynamicReticleCommand {target}));
    submitted.push_back(MakeLifecycleBatchOf(MakeLifecycleUpsert(target, recreated, MakeMovePatch())));

    ASSERT_TRUE(publisher.SubmitLatest(submitted[0]));
    ASSERT_TRUE(transport.WaitUntilFirstSendStarted());
    ASSERT_TRUE(publisher.SubmitLatest(submitted[1]));
    ASSERT_TRUE(publisher.SubmitLatest(submitted[2]));
    transport.ReleaseFirstSend();
    publisher.Flush();

    const std::vector<mfd::CommandBatch> offered = transport.Offered();
    ASSERT_EQ(offered.size(), 2U);
    EXPECT_EQ(DynamicCommandKinds(offered[1]), "RU") << "the removal must be sent, before the recreation";

    LifecycleRuntime coalesced;
    ExpectSequentialRuntimeState(submitted, offered, coalesced);
    ExpectFreshInstance(coalesced, submitted[2], target);
}
} // namespace

/**
 * @brief F01: a reticle removed and recreated from the same template gets the template defaults back.
 */
TEST(LatestBatchPublisherTests, RemovedAndRecreatedDynamicReticleRestoresTemplateDefaults)
{
    {
        SCOPED_TRACE("addressed by name");
        CheckRecreationBehindABusyWorker(NamedLifecycleTarget("trk_a"), kTrackTemplate);
    }
    {
        SCOPED_TRACE("addressed by runtime id");
        CheckRecreationBehindABusyWorker(GeneratedLifecycleTarget(7U), kTrackTemplate);
    }
}

/**
 * @brief F01: a reticle removed and recreated from another template causes no template conflict.
 */
TEST(LatestBatchPublisherTests, DynamicReticleRecreatedFromAnotherTemplateCausesNoTemplateConflict)
{
    {
        SCOPED_TRACE("addressed by name");
        CheckRecreationBehindABusyWorker(NamedLifecycleTarget("trk_a"), kBoxTemplate);
    }
    {
        SCOPED_TRACE("addressed by runtime id");
        CheckRecreationBehindABusyWorker(GeneratedLifecycleTarget(7U), kBoxTemplate);
    }
}

/**
 * @brief F01, retry path: the removal is the batch whose send fails and the recreation is
 * submitted during that send; the retried batch keeps the removal ahead of the recreation.
 */
TEST(LatestBatchPublisherTests, RecreationSubmittedDuringAFailedSendKeepsTheRemovalAheadOfIt)
{
    for (const mfd::DynamicReticleHandle& target : {NamedLifecycleTarget("trk_a"), GeneratedLifecycleTarget(7U)})
    {
        SCOPED_TRACE(RuntimeReticleId(target));
        ScriptedTransport transport({SendStep {SendHold::Immediate, true}, SendStep {SendHold::UntilReleased, false}},
                                    true);
        mfd::client::LatestBatchPublisher publisher(
            [&transport](const mfd::CommandBatch& batch) { return transport.Send(batch); }, ScriptedTransportError);
        transport.ArmRunawayGuard(publisher, kRunawayAttemptLimit);

        std::vector<mfd::CommandBatch> submitted;
        submitted.push_back(MakeLifecycleBatchOf(MakeLifecycleUpsert(target, kTrackTemplate, MakeObsoleteStatePatch())));
        submitted.push_back(MakeLifecycleBatchOf(mfd::RemoveDynamicReticleCommand {target}));
        submitted.push_back(MakeLifecycleBatchOf(MakeLifecycleUpsert(target, kBoxTemplate, MakeMovePatch())));

        ASSERT_TRUE(publisher.SubmitLatest(submitted[0]));
        ASSERT_TRUE(transport.WaitUntilEntered(0U));
        publisher.Flush();
        ASSERT_TRUE(publisher.SubmitLatest(submitted[1]));
        ASSERT_TRUE(transport.WaitUntilEntered(1U));
        ASSERT_TRUE(publisher.SubmitLatest(submitted[2]));
        transport.Release(1U);
        publisher.Flush();

        const std::vector<mfd::CommandBatch> attempts = transport.Attempts();
        ASSERT_EQ(attempts.size(), 3U) << "the failed removal is retried with the recreation";
        EXPECT_EQ(DynamicCommandKinds(attempts[2]), "RU");

        LifecycleRuntime coalesced;
        ExpectSequentialRuntimeState(submitted, {attempts[0], attempts[2]}, coalesced);
        ExpectFreshInstance(coalesced, submitted[2], target);
    }
}

/**
 * @brief F01, bulk upserts: a pending removal stays ahead of a newer bulk upsert that recreates the
 * reticle, and the other entries of the bulk keep their latest-state folding.
 */
TEST(LatestBatchPublisherTests, PendingRemovalStaysAheadOfABulkUpsertThatRecreatesTheReticle)
{
    // Both by name: a reticle by name and one by runtime id only may be one reticle on the wire
    // (R4C-01), which keeps their commands in submission order instead.
    const mfd::DynamicReticleHandle removed = NamedLifecycleTarget("trk_a");
    const mfd::DynamicReticleHandle kept = NamedLifecycleTarget("trk_b");
    HeldFirstSendTransport transport(true);
    mfd::client::LatestBatchPublisher publisher(
        [&transport](const mfd::CommandBatch& batch) { return transport.Send(batch); });

    mfd::UpsertDynamicReticlesCommand creation = MakeLifecycleBulkUpsert(kTrackTemplate);
    creation.reticles.push_back(mfd::DynamicReticleState {removed.reticleId, 0U, MakeObsoleteStatePatch()});
    creation.reticles.push_back(mfd::DynamicReticleState {kept.reticleId, 0U, MakeObsoleteStatePatch()});
    mfd::UpsertDynamicReticlesCommand move = MakeLifecycleBulkUpsert(kTrackTemplate);
    move.reticles.push_back(mfd::DynamicReticleState {kept.reticleId, 0U, MakeMovePatch()});
    move.reticles.push_back(mfd::DynamicReticleState {removed.reticleId, 0U, MakeMovePatch()});

    std::vector<mfd::CommandBatch> submitted;
    submitted.push_back(MakeLifecycleBatchOf(creation));
    mfd::ReticlePatch keptDelta;
    keptDelta.rotationDegrees = 30.0f;
    submitted.push_back(MakeLifecycleBatchOf(MakeLifecycleUpsert(kept, kTrackTemplate, keptDelta)));
    submitted.back().commands.push_back(mfd::RemoveDynamicReticleCommand {removed});
    submitted.push_back(MakeLifecycleBatchOf(move));

    ASSERT_TRUE(publisher.SubmitLatest(submitted[0]));
    ASSERT_TRUE(transport.WaitUntilFirstSendStarted());
    ASSERT_TRUE(publisher.SubmitLatest(submitted[1]));
    ASSERT_TRUE(publisher.SubmitLatest(submitted[2]));
    transport.ReleaseFirstSend();
    publisher.Flush();

    const std::vector<mfd::CommandBatch> offered = transport.Offered();
    ASSERT_EQ(offered.size(), 2U);
    EXPECT_EQ(DynamicCommandKinds(offered[1]), "RB") << "the delta of the kept reticle is folded into the bulk";

    LifecycleRuntime coalesced;
    ExpectSequentialRuntimeState(submitted, offered, coalesced);
    LifecycleRuntime fresh;
    ASSERT_TRUE(fresh.Apply(submitted[2])) << fresh.LastError();
    const mfd::ReticleGroup* recreated = coalesced.FindDynamicReticle(removed.reticleId);
    const mfd::ReticleGroup* expected = fresh.FindDynamicReticle(removed.reticleId);
    ASSERT_NE(recreated, nullptr);
    ASSERT_NE(expected, nullptr);
    EXPECT_EQ(DescribeDynamicReticle(*recreated), DescribeDynamicReticle(*expected));
}

/**
 * @brief F01: a pending batch holding a removal and a bulk recreation of the same reticle carries
 * both, in order, in front of a newer batch that does not name that reticle.
 */
TEST(LatestBatchPublisherTests, PendingRemovalAndRecreationOfOneBatchAreCarriedInOrder)
{
    const mfd::DynamicReticleHandle recreated = GeneratedLifecycleTarget(7U);
    const mfd::DynamicReticleHandle other = NamedLifecycleTarget("trk_b");
    HeldFirstSendTransport transport(true);
    mfd::client::LatestBatchPublisher publisher(
        [&transport](const mfd::CommandBatch& batch) { return transport.Send(batch); });

    std::vector<mfd::CommandBatch> submitted;
    submitted.push_back(MakeLifecycleBatchOf(MakeLifecycleUpsert(recreated, kTrackTemplate, MakeObsoleteStatePatch())));
    submitted.push_back(MakeLifecycleBatchOf(mfd::RemoveDynamicReticleCommand {recreated}));
    mfd::UpsertDynamicReticlesCommand recreation = MakeLifecycleBulkUpsert(kBoxTemplate);
    recreation.reticles.push_back(mfd::DynamicReticleState {{}, recreated.runtimeReticleId, MakeMovePatch()});
    submitted.back().commands.push_back(recreation);
    submitted.push_back(MakeLifecycleBatchOf(MakeLifecycleUpsert(other, kTrackTemplate, MakeMovePatch())));

    ASSERT_TRUE(publisher.SubmitLatest(submitted[0]));
    ASSERT_TRUE(transport.WaitUntilFirstSendStarted());
    ASSERT_TRUE(publisher.SubmitLatest(submitted[1]));
    ASSERT_TRUE(publisher.SubmitLatest(submitted[2]));
    transport.ReleaseFirstSend();
    publisher.Flush();

    const std::vector<mfd::CommandBatch> offered = transport.Offered();
    ASSERT_EQ(offered.size(), 2U);
    EXPECT_EQ(DynamicCommandKinds(offered[1]), "RUU");

    LifecycleRuntime coalesced;
    ExpectSequentialRuntimeState(submitted, offered, coalesced);
}

/**
 * @brief F01: a removal, recreation, removal and recreation of one reticle waiting together are
 * reduced to one removal and the last recreation.
 */
TEST(LatestBatchPublisherTests, RepeatedRemovalAndRecreationKeepOneBarrierPerReticle)
{
    const mfd::DynamicReticleHandle target = NamedLifecycleTarget("trk_a");
    HeldFirstSendTransport transport(true);
    mfd::client::LatestBatchPublisher publisher(
        [&transport](const mfd::CommandBatch& batch) { return transport.Send(batch); });

    std::vector<mfd::CommandBatch> submitted;
    submitted.push_back(MakeLifecycleBatchOf(MakeLifecycleUpsert(target, kTrackTemplate, MakeObsoleteStatePatch())));
    for (std::size_t round = 0U; round < 3U; ++round)
    {
        submitted.push_back(MakeLifecycleBatchOf(mfd::RemoveDynamicReticleCommand {target}));
        mfd::ReticlePatch patch = round == 2U ? MakeMovePatch() : MakeObsoleteStatePatch();
        submitted.push_back(
            MakeLifecycleBatchOf(MakeLifecycleUpsert(target, round == 1U ? kBoxTemplate : kTrackTemplate, patch)));
    }

    ASSERT_TRUE(publisher.SubmitLatest(submitted[0]));
    ASSERT_TRUE(transport.WaitUntilFirstSendStarted());
    for (std::size_t index = 1U; index < submitted.size(); ++index)
    {
        ASSERT_TRUE(publisher.SubmitLatest(submitted[index]));
    }
    transport.ReleaseFirstSend();
    publisher.Flush();

    const std::vector<mfd::CommandBatch> offered = transport.Offered();
    ASSERT_EQ(offered.size(), 2U);
    EXPECT_EQ(DynamicCommandKinds(offered[1]), "RU") << "one barrier per reticle, whatever the number of rounds";

    LifecycleRuntime coalesced;
    ExpectSequentialRuntimeState(submitted, offered, coalesced);
    ExpectFreshInstance(coalesced, submitted.back(), target);
}

/**
 * @brief F01: a creation followed by its removal while both wait, in two frames or in one: the
 * removal must find an instance even when the runtime never had one, so a patch-less upsert stays
 * ahead of it.
 */
TEST(LatestBatchPublisherTests, PendingCreationThenRemovalKeepsAPatchlessUpsertAheadOfTheRemoval)
{
    const mfd::DynamicReticleHandle target = GeneratedLifecycleTarget(7U);
    for (const bool sameFrame : {false, true})
    {
        SCOPED_TRACE(sameFrame ? "creation and removal in one frame" : "creation and removal in two frames");
        HeldFirstSendTransport transport(true);
        mfd::client::LatestBatchPublisher publisher(
            [&transport](const mfd::CommandBatch& batch) { return transport.Send(batch); });

        const mfd::DynamicReticleHandle other = NamedLifecycleTarget("trk_b");
        std::vector<mfd::CommandBatch> submitted;
        submitted.push_back(MakeLifecycleBatchOf(MakeLifecycleUpsert(other, kTrackTemplate, {})));
        submitted.push_back(MakeLifecycleBatchOf(MakeLifecycleUpsert(target, kBoxTemplate, MakeObsoleteStatePatch())));
        if (sameFrame)
        {
            submitted.back().commands.push_back(mfd::RemoveDynamicReticleCommand {target});
            submitted.push_back(MakeLifecycleBatchOf(MakeLifecycleUpsert(other, kTrackTemplate, MakeMovePatch())));
        }
        else
        {
            submitted.push_back(MakeLifecycleBatchOf(mfd::RemoveDynamicReticleCommand {target}));
        }

        ASSERT_TRUE(publisher.SubmitLatest(submitted[0]));
        ASSERT_TRUE(transport.WaitUntilFirstSendStarted());
        ASSERT_TRUE(publisher.SubmitLatest(submitted[1]));
        ASSERT_TRUE(publisher.SubmitLatest(submitted[2]));
        transport.ReleaseFirstSend();
        publisher.Flush();

        const std::vector<mfd::CommandBatch> offered = transport.Offered();
        ASSERT_EQ(offered.size(), 2U);
        ASSERT_EQ(DynamicCommandKinds(offered[1]), sameFrame ? "URU" : "UR");
        const auto& existence = std::get<mfd::UpsertDynamicReticleCommand>(offered[1].commands[0]);
        EXPECT_EQ(existence.target.runtimeReticleId, target.runtimeReticleId);
        EXPECT_EQ(existence.patch.visible, std::optional<bool> {false}) << "R4C-02: the kept instance is hidden";
        EXPECT_FALSE(existence.patch.scale.has_value()) << "deltas of the removed instance are discarded";
        EXPECT_TRUE(existence.patch.primitivePatches.empty());

        LifecycleRuntime coalesced;
        ExpectSequentialRuntimeState(submitted, offered, coalesced);
    }
}

namespace
{
/**
 * @brief R4C-01: one reticle created through one addressing and removed through another, while the
 * worker is busy. The runtime resolves both to one instance, so the removal stays a barrier.
 * @param created Addressing of the creation and of the recreation.
 * @param removed Addressing of the removal.
 * @param oneFrame Whether creation, removal and recreation are submitted in one frame.
 */
void CheckMixedAddressingKeepsTheLifecycleOrder(const mfd::DynamicReticleHandle& created,
                                                const mfd::DynamicReticleHandle& removed,
                                                const bool oneFrame)
{
    HeldFirstSendTransport transport(true);
    mfd::client::LatestBatchPublisher publisher(
        [&transport](const mfd::CommandBatch& batch) { return transport.Send(batch); });

    const mfd::DynamicReticleHandle other = NamedLifecycleTarget("other");
    std::vector<mfd::CommandBatch> submitted;
    submitted.push_back(MakeLifecycleBatchOf(MakeLifecycleUpsert(other, kTrackTemplate, {})));
    submitted.push_back(MakeLifecycleBatchOf(MakeLifecycleUpsert(created, kTrackTemplate, MakeObsoleteStatePatch())));
    if (oneFrame)
    {
        submitted.back().commands.push_back(mfd::RemoveDynamicReticleCommand {removed});
        submitted.back().commands.push_back(MakeLifecycleUpsert(created, kTrackTemplate, MakeMovePatch()));
        submitted.push_back(MakeLifecycleBatchOf(MakeLifecycleUpsert(other, kTrackTemplate, MakeMovePatch())));
    }
    else
    {
        submitted.push_back(MakeLifecycleBatchOf(mfd::RemoveDynamicReticleCommand {removed}));
        submitted.push_back(MakeLifecycleBatchOf(MakeLifecycleUpsert(created, kTrackTemplate, MakeMovePatch())));
    }

    ASSERT_TRUE(publisher.SubmitLatest(submitted[0]));
    ASSERT_TRUE(transport.WaitUntilFirstSendStarted());
    for (std::size_t index = 1U; index < submitted.size(); ++index)
    {
        ASSERT_TRUE(publisher.SubmitLatest(submitted[index]));
    }
    transport.ReleaseFirstSend();
    publisher.Flush();

    LifecycleRuntime coalesced;
    ExpectSequentialRuntimeState(submitted, transport.Offered(), coalesced);
}

/** @brief Sends @p batch through a CommandClient holding the lifecycle transport map; returns its datagrams. */
std::vector<std::string> SerializeThroughCommandClient(const mfd::CommandBatch& batch)
{
    std::vector<std::string> payloads;
    mfd::CommandClient client(std::make_unique<RecordingChannel>(payloads), MakeLifecycleTransportMap());
    EXPECT_TRUE(client.SendBatch(batch)) << client.LastError();
    return payloads;
}

/** @brief Runtime id CommandClient puts on the wire for a dynamic reticle addressed by name only. */
mfd::RuntimeDynamicId WireRuntimeIdOf(const mfd::DynamicReticleHandle& namedTarget)
{
    const std::vector<std::string> payloads =
        SerializeThroughCommandClient(MakeLifecycleBatchOf(mfd::RemoveDynamicReticleCommand {namedTarget}));
    if (payloads.size() != 1U)
    {
        return 0U;
    }
    const std::optional<mfd::CommandBatch> decoded = mfd::DeserializeCommandBatch(payloads.front());
    const auto* removal =
        decoded.has_value() && decoded->commands.size() == 1U
            ? std::get_if<mfd::RemoveDynamicReticleCommand>(&decoded->commands.front())
            : nullptr;
    return removal == nullptr ? 0U : removal->target.runtimeReticleId;
}
} // namespace

/**
 * @brief R4C-01: page by name, then by generated page id, in two frames.
 */
TEST(LatestBatchPublisherTests, ReticleRemovedThroughItsPageIdInAnotherFrameKeepsItsLifecycleOrder)
{
    CheckMixedAddressingKeepsTheLifecycleOrder(mfd::DynamicReticleHandle {kLifecyclePage, "trk", 0U, 0U},
                                               mfd::DynamicReticleHandle {{}, "trk", kLifecyclePageId, 0U},
                                               false);
}

/**
 * @brief R4C-01: page by name, then by generated page id, in one frame.
 */
TEST(LatestBatchPublisherTests, ReticleRemovedThroughItsPageIdInTheSameFrameKeepsItsLifecycleOrder)
{
    CheckMixedAddressingKeepsTheLifecycleOrder(mfd::DynamicReticleHandle {kLifecyclePage, "trk", 0U, 0U},
                                               mfd::DynamicReticleHandle {{}, "trk", kLifecyclePageId, 0U},
                                               true);
}

/**
 * @brief R4C-01: page and reticle names in another letter case. The runtime compares them without
 * case, so this is one reticle.
 */
TEST(LatestBatchPublisherTests, ReticleRemovedThroughAnotherLetterCaseKeepsItsLifecycleOrder)
{
    CheckMixedAddressingKeepsTheLifecycleOrder(mfd::DynamicReticleHandle {kLifecyclePage, "trk", 0U, 0U},
                                               mfd::DynamicReticleHandle {"RADAR", "TRK", 0U, 0U},
                                               true);
}

/**
 * @brief R4C-01, on the wire: CommandClient sends a reticle addressed by name under a runtime id
 * derived from the page and the name. A removal addressed by that runtime id is the same reticle.
 */
TEST(LatestBatchPublisherTests, ReticleRemovedThroughItsWireRuntimeIdKeepsItsLifecycleOrder)
{
    const mfd::DynamicReticleHandle named {kLifecyclePage, "trk", 0U, 0U};
    const mfd::RuntimeDynamicId wireId = WireRuntimeIdOf(named);
    ASSERT_NE(wireId, 0U);
    const mfd::DynamicReticleHandle byId {kLifecyclePage, {}, 0U, wireId};

    std::vector<mfd::CommandBatch> submitted;
    submitted.push_back(MakeLifecycleBatchOf(MakeLifecycleUpsert(NamedLifecycleTarget("other"), kTrackTemplate, {})));
    submitted.push_back(MakeLifecycleBatchOf(MakeLifecycleUpsert(named, kTrackTemplate, MakeObsoleteStatePatch())));
    submitted.push_back(MakeLifecycleBatchOf(mfd::RemoveDynamicReticleCommand {byId}));
    submitted.push_back(MakeLifecycleBatchOf(MakeLifecycleUpsert(named, kTrackTemplate, MakeMovePatch())));

    HeldFirstSendTransport transport(true);
    mfd::client::LatestBatchPublisher publisher(
        [&transport](const mfd::CommandBatch& batch) { return transport.Send(batch); });
    ASSERT_TRUE(publisher.SubmitLatest(submitted[0]));
    ASSERT_TRUE(transport.WaitUntilFirstSendStarted());
    for (std::size_t index = 1U; index < submitted.size(); ++index)
    {
        ASSERT_TRUE(publisher.SubmitLatest(submitted[index]));
    }
    transport.ReleaseFirstSend();
    publisher.Flush();

    LifecycleRuntime sequential;
    for (const mfd::CommandBatch& frame : submitted)
    {
        for (const std::string& payload : SerializeThroughCommandClient(frame))
        {
            ASSERT_TRUE(sequential.ApplyPayload(payload)) << "invalid test frames: " << sequential.LastError();
        }
    }
    LifecycleRuntime coalesced;
    for (const mfd::CommandBatch& batch : transport.Offered())
    {
        for (const std::string& payload : SerializeThroughCommandClient(batch))
        {
            EXPECT_TRUE(coalesced.ApplyPayload(payload)) << "the runtime refused a coalesced batch: " << coalesced.LastError();
        }
    }
    EXPECT_EQ(coalesced.DynamicReticles(), sequential.DynamicReticles());
}

/**
 * @brief R4C-02: the 512-unit split cuts a merged batch between the patch-less upsert kept for a
 * removal and that removal. The part sent first must not show the reticle the client hid and removed.
 */
TEST(LatestBatchPublisherTests, SplitNeverShowsAReticleBetweenItsPatchlessUpsertAndItsRemoval)
{
    const mfd::DynamicReticleHandle target = NamedLifecycleTarget("trk_k");
    ScriptedTransport transport({SendStep {SendHold::UntilReleased, true}}, true);
    mfd::client::LatestBatchPublisher publisher(
        [&transport](const mfd::CommandBatch& batch) { return transport.Send(batch); }, ScriptedTransportError);
    transport.ArmRunawayGuard(publisher, kRunawayAttemptLimit);

    std::vector<mfd::CommandBatch> submitted;
    submitted.push_back(MakeLifecycleBatchOf(MakeLifecycleUpsert(NamedLifecycleTarget("other"), kTrackTemplate, {})));
    mfd::ReticlePatch hidden;
    hidden.visible = false;
    submitted.push_back(MakeLifecycleBatchOf(MakeLifecycleUpsert(target, kTrackTemplate, hidden)));
    mfd::UpsertDynamicReticlesCommand bulk = MakeLifecycleBulkUpsert(kTrackTemplate);
    for (std::size_t index = 0U; index < 511U; ++index)
    {
        bulk.reticles.push_back(mfd::DynamicReticleState {"f" + std::to_string(index), 0U, MakeMovePatch()});
    }
    submitted.push_back(MakeLifecycleBatchOf(bulk));
    submitted.back().commands.push_back(mfd::RemoveDynamicReticleCommand {target});

    ASSERT_TRUE(publisher.SubmitLatest(submitted[0]));
    ASSERT_TRUE(transport.WaitUntilEntered(0U));
    ASSERT_TRUE(publisher.SubmitLatest(submitted[1]));
    ASSERT_TRUE(publisher.SubmitLatest(submitted[2]));
    transport.Release(0U);
    publisher.Flush();

    const std::vector<mfd::CommandBatch> attempts = transport.Attempts();
    ASSERT_EQ(attempts.size(), 3U) << "the merged batch is above 512 units and is sent in two parts";
    LifecycleRuntime coalesced;
    for (const mfd::CommandBatch& part : attempts)
    {
        ASSERT_TRUE(coalesced.Apply(part)) << coalesced.LastError();
        EXPECT_EQ(coalesced.VisibleDynamicReticles().count("trk_k"), 0U)
            << "a reticle that was never visible is shown between two parts";
    }
    LifecycleRuntime sequential;
    ASSERT_TRUE(sequential.ApplyAll(submitted)) << sequential.LastError();
    EXPECT_EQ(coalesced.DynamicReticles(), sequential.DynamicReticles());
}

namespace
{
/** @brief Set-level visibility of one dynamic reticle set, page and template spelled as given. */
mfd::SetDynamicReticleSetVisibilityCommand MakeSetVisibility(const char* page,
                                                             const mfd::TransportId pageId,
                                                             const LifecycleTemplate& templ,
                                                             const bool byTemplateName,
                                                             const bool visible)
{
    mfd::SetDynamicReticleSetVisibilityCommand command;
    command.page = page;
    command.pageId = pageId;
    if (byTemplateName)
    {
        command.templateId = templ.name;
    }
    else
    {
        command.templateTransportId = templ.transportId;
    }
    command.visible = visible;
    return command;
}

/**
 * @brief Submits @p warmup, holds its send, submits @p frames, then delivers everything. Returns the
 * batches offered to the transport.
 */
std::vector<mfd::CommandBatch> PublishBehindAHeldSend(const mfd::CommandBatch& warmup,
                                                      const std::vector<mfd::CommandBatch>& frames)
{
    HeldFirstSendTransport transport(true);
    mfd::client::LatestBatchPublisher publisher(
        [&transport](const mfd::CommandBatch& batch) { return transport.Send(batch); });
    EXPECT_TRUE(publisher.SubmitLatest(warmup));
    EXPECT_TRUE(transport.WaitUntilFirstSendStarted());
    for (const mfd::CommandBatch& frame : frames)
    {
        EXPECT_TRUE(publisher.SubmitLatest(frame));
    }
    transport.ReleaseFirstSend();
    publisher.Flush();
    return transport.Offered();
}

/** @brief Applies @p warmup then @p frames one by one, and the offered batches, and compares. */
void ExpectSequentialStateBehindAHeldSend(const mfd::CommandBatch& warmup, const std::vector<mfd::CommandBatch>& frames)
{
    std::vector<mfd::CommandBatch> submitted {warmup};
    submitted.insert(submitted.end(), frames.begin(), frames.end());
    LifecycleRuntime coalesced;
    ExpectSequentialRuntimeState(submitted, PublishBehindAHeldSend(warmup, frames), coalesced);
}

/** @brief Sums the commands of every batch offered after the first one (the held warm-up). */
std::size_t CountCommandsAfterTheFirstBatch(const std::vector<mfd::CommandBatch>& offered)
{
    std::size_t commands = 0U;
    for (std::size_t index = 1U; index < offered.size(); ++index)
    {
        commands += offered[index].commands.size();
    }
    return commands;
}

/**
 * @brief Streams @p frameCount position frames for 50 tracks addressed by page and reticle name
 * plus one of @p extra in turn, then @p quietFrames frames without @p extra, while the first send is
 * held; returns the submitted frames and the offered batches.
 */
std::vector<mfd::CommandBatch> StreamPositionsBehindAHeldSend(const std::vector<mfd::DynamicReticleHandle>& extra,
                                                              const std::size_t frameCount,
                                                              std::vector<mfd::CommandBatch>& submitted,
                                                              const std::size_t quietFrames = 0U)
{
    HeldFirstSendTransport transport(true);
    mfd::client::LatestBatchPublisher publisher(
        [&transport](const mfd::CommandBatch& batch) { return transport.Send(batch); });
    std::vector<mfd::DynamicReticleHandle> targets;
    for (std::size_t index = 0U; index < 50U; ++index)
    {
        targets.push_back(NamedLifecycleTarget("r" + std::to_string(index)));
    }
    mfd::CommandBatch creation = MakeLifecycleBatch();
    for (const mfd::DynamicReticleHandle& target : targets)
    {
        creation.commands.push_back(MakeLifecycleUpsert(target, kTrackTemplate, {}));
    }
    creation.commands.push_back(MakeLifecycleUpsert(extra.front(), kTrackTemplate, {}));
    submitted.push_back(creation);
    EXPECT_TRUE(publisher.SubmitLatest(creation));
    EXPECT_TRUE(transport.WaitUntilFirstSendStarted());

    for (std::size_t frameIndex = 0U; frameIndex < frameCount + quietFrames; ++frameIndex)
    {
        mfd::ReticlePatch move;
        move.position = mfd::Vec2 {0.0001f * static_cast<float>(frameIndex), 0.0f};
        mfd::CommandBatch frame = MakeLifecycleBatch();
        for (const mfd::DynamicReticleHandle& target : targets)
        {
            frame.commands.push_back(MakeLifecycleUpsert(target, kTrackTemplate, move));
        }
        if (frameIndex < frameCount)
        {
            frame.commands.push_back(MakeLifecycleUpsert(extra[frameIndex % extra.size()], kTrackTemplate, move));
        }
        submitted.push_back(frame);
        EXPECT_TRUE(publisher.SubmitLatest(std::move(frame)));
    }
    transport.ReleaseFirstSend();
    publisher.Flush();
    return transport.Offered();
}
} // namespace

/**
 * @brief R4F-02: tracks addressed by name and one reticle addressed by runtime id on the same page
 * are provably distinct (CommandClient derives the runtime id of a named reticle from its page and
 * name): position frames keep folding while the worker is busy.
 */
TEST(LatestBatchPublisherTests, NameAndRuntimeIdAddressingOnOnePageKeepPositionStreamsCoalesced)
{
    std::vector<mfd::CommandBatch> submitted;
    const std::vector<mfd::CommandBatch> offered =
        StreamPositionsBehindAHeldSend({GeneratedLifecycleTarget(77U)}, 200U, submitted);
    EXPECT_LE(CountCommandsAfterTheFirstBatch(offered), 51U) << "the pending batch grew with the frames";
    LifecycleRuntime coalesced;
    ExpectSequentialRuntimeState(submitted, offered, coalesced);
}

/**
 * @brief R4F-02: same with a reticle addressed by page id and runtime id only.
 */
TEST(LatestBatchPublisherTests, DisjointAddressingShapesKeepPositionStreamsCoalesced)
{
    std::vector<mfd::CommandBatch> submitted;
    const std::vector<mfd::CommandBatch> offered = StreamPositionsBehindAHeldSend(
        {mfd::DynamicReticleHandle {{}, {}, kLifecyclePageId, 77U}}, 200U, submitted);
    EXPECT_LE(CountCommandsAfterTheFirstBatch(offered), 51U) << "the pending batch grew with the frames";
    LifecycleRuntime coalesced;
    ExpectSequentialRuntimeState(submitted, offered, coalesced);
}

/**
 * @brief R4F-02, F01e: one reticle addressed alternately by page name and by page id, which the
 * publisher cannot prove to be one reticle. Its writes keep their submission order (the cap, not
 * a fold, bounds them), the 50 other tracks keep folding, and the position written last, through
 * the spelling that was used first, still wins.
 */
TEST(LatestBatchPublisherTests, UnprovableAddressingOfOneReticleKeepsItsSubmissionOrder)
{
    std::vector<mfd::CommandBatch> submitted;
    const std::vector<mfd::CommandBatch> offered = StreamPositionsBehindAHeldSend(
        {NamedLifecycleTarget("trk"), mfd::DynamicReticleHandle {{}, "trk", kLifecyclePageId, 0U}}, 101U, submitted, 3U);
    // 50 tracks, one entry per frame for the alternating spellings, then the newest frame.
    EXPECT_LE(CountCommandsAfterTheFirstBatch(offered), 50U + 101U + 51U);
    LifecycleRuntime coalesced;
    ExpectSequentialRuntimeState(submitted, offered, coalesced);
}

namespace
{
/**
 * @brief Removes and recreates one reticle through alternating spellings (page name, page id) at
 * every frame while the first send is held; returns the commands sent after it.
 */
std::size_t CountCommandsAfterAlternatingRecreations(const std::size_t frameCount)
{
    HeldFirstSendTransport transport(true);
    mfd::client::LatestBatchPublisher publisher(
        [&transport](const mfd::CommandBatch& batch) { return transport.Send(batch); });
    const mfd::DynamicReticleHandle byName = NamedLifecycleTarget("trk");
    const mfd::DynamicReticleHandle byPageId {{}, "trk", kLifecyclePageId, 0U};
    std::vector<mfd::CommandBatch> submitted {MakeLifecycleBatchOf(MakeLifecycleUpsert(byName, kTrackTemplate, {}))};
    EXPECT_TRUE(publisher.SubmitLatest(submitted.front()));
    EXPECT_TRUE(transport.WaitUntilFirstSendStarted());
    for (std::size_t frameIndex = 0U; frameIndex < frameCount; ++frameIndex)
    {
        const bool even = frameIndex % 2U == 0U;
        mfd::CommandBatch frame = MakeLifecycleBatchOf(mfd::RemoveDynamicReticleCommand {even ? byPageId : byName});
        frame.commands.push_back(MakeLifecycleUpsert(
            even ? byName : byPageId, kTrackTemplate, MakePositionPatch(0.001f * static_cast<float>(frameIndex))));
        submitted.push_back(frame);
        EXPECT_TRUE(publisher.SubmitLatest(std::move(frame)));
    }
    transport.ReleaseFirstSend();
    publisher.Flush();
    LifecycleRuntime coalesced;
    ExpectSequentialRuntimeState(submitted, transport.Offered(), coalesced);
    return CountCommandsAfterTheFirstBatch(transport.Offered());
}
} // namespace

/**
 * @brief R4F-02, F01e: the same reticle is removed and recreated through alternating spellings at
 * every frame. Nothing is folded across the two spellings: every removal and recreation is sent,
 * in order, and the runtime accepts every delivered batch.
 */
TEST(LatestBatchPublisherTests, AlternatingRemovalsThroughUnprovableSpellingsKeepTheirOrder)
{
    // Per frame: the removal and the recreation, the first one also an existence-only upsert.
    EXPECT_LE(CountCommandsAfterAlternatingRecreations(300U), 3U * 300U);
}

/**
 * @brief R4F-04: set-level visibility spelled with two letter cases of the page in one frame.
 */
TEST(LatestBatchPublisherTests, SetVisibilityThroughTwoPageSpellingsKeepsTheLatestValue)
{
    mfd::CommandBatch frame = MakeLifecycleBatch();
    frame.commands.push_back(MakeSetVisibility("Radar", 0U, kTrackTemplate, true, false));
    frame.commands.push_back(MakeSetVisibility("RADAR", 0U, kTrackTemplate, true, true));
    frame.commands.push_back(MakeSetVisibility("Radar", 0U, kTrackTemplate, true, false));
    ExpectSequentialStateBehindAHeldSend(
        MakeLifecycleBatchOf(MakeLifecycleUpsert(NamedLifecycleTarget("t1"), kTrackTemplate, {})),
        {frame, MakeLifecycleBatch()});
}

/**
 * @brief R4F-04: set-level visibility by page name, then page id, then page name; and by template
 * name then template id.
 */
TEST(LatestBatchPublisherTests, SetVisibilityThroughUnprovableSpellingsKeepsTheLatestValue)
{
    mfd::CommandBatch byPage = MakeLifecycleBatch();
    byPage.commands.push_back(MakeSetVisibility("Radar", 0U, kTrackTemplate, true, false));
    byPage.commands.push_back(MakeSetVisibility("", kLifecyclePageId, kTrackTemplate, true, true));
    byPage.commands.push_back(MakeSetVisibility("Radar", 0U, kTrackTemplate, true, false));
    mfd::CommandBatch byTemplate = MakeLifecycleBatch();
    byTemplate.commands.push_back(MakeSetVisibility("Radar", 0U, kTrackTemplate, true, true));
    byTemplate.commands.push_back(MakeSetVisibility("Radar", 0U, kTrackTemplate, false, false));
    byTemplate.commands.push_back(MakeSetVisibility("Radar", 0U, kTrackTemplate, true, true));
    for (const mfd::CommandBatch& frame : {byPage, byTemplate})
    {
        ExpectSequentialStateBehindAHeldSend(
            MakeLifecycleBatchOf(MakeLifecycleUpsert(NamedLifecycleTarget("t1"), kTrackTemplate, {})),
            {frame, MakeLifecycleBatch()});
    }
}

/**
 * @brief R4F-04: the same template named in one upsert and identified by generated id only in the
 * next: the pending delta reaches the runtime.
 */
TEST(LatestBatchPublisherTests, TemplateNamedThenIdentifiedByIdKeepsThePendingDelta)
{
    const mfd::DynamicReticleHandle target = NamedLifecycleTarget("t1");
    mfd::UpsertDynamicReticleCommand byName = MakeLifecycleUpsert(target, kTrackTemplate, {});
    byName.templateTransportId = 0U;
    byName.patch.text = "NEW";
    byName.patch.color = mfd::ColorRgba {255, 0, 0, 255};
    mfd::UpsertDynamicReticleCommand byId = MakeLifecycleUpsert(target, kTrackTemplate, MakeMovePatch());
    byId.templateId.clear();
    ExpectSequentialStateBehindAHeldSend(MakeLifecycleBatchOf(MakeLifecycleUpsert(target, kTrackTemplate, {})),
                                         {MakeLifecycleBatchOf(byName), MakeLifecycleBatchOf(byId)});
}

namespace
{
/** @brief Publishes `frames` behind a held send and returns the commands sent after it. */
std::size_t CountCommandsSentAfterAHeldSend(const mfd::CommandBatch& warmup,
                                            const std::vector<mfd::CommandBatch>& frames,
                                            LifecycleRuntime* coalesced = nullptr)
{
    const std::vector<mfd::CommandBatch> offered = PublishBehindAHeldSend(warmup, frames);
    if (coalesced != nullptr)
    {
        std::vector<mfd::CommandBatch> submitted {warmup};
        submitted.insert(submitted.end(), frames.begin(), frames.end());
        ExpectSequentialRuntimeState(submitted, offered, *coalesced);
    }
    return CountCommandsAfterTheFirstBatch(offered);
}

/** @brief Frames writing the label of one reticle by primitive name and by generated id in turn. */
std::vector<mfd::CommandBatch> MakeAlternatingPrimitiveSpaceFrames(const std::size_t frameCount, const bool bothInEachFrame)
{
    std::vector<mfd::CommandBatch> frames;
    frames.reserve(frameCount);
    for (std::size_t index = 0U; index < frameCount; ++index)
    {
        mfd::ReticlePatch patch = MakePositionPatch(0.0001f * static_cast<float>(index));
        if (bothInEachFrame || index % 2U == 0U)
        {
            patch.texts["label"] = "N" + std::to_string(index);
        }
        if (bothInEachFrame)
        {
            // Another field of the label: one command may not write one field through both spaces.
            patch.letterSpacingsById[kTrackTemplate.labelId] = 0.001f * static_cast<float>(index);
        }
        else if (index % 2U == 1U)
        {
            patch.textsById[kTrackTemplate.labelId] = "I" + std::to_string(index);
        }
        frames.push_back(MakeLifecycleBatchOf(MakeLifecycleUpsert(NamedLifecycleTarget("trk"), kTrackTemplate, patch)));
    }
    return frames;
}
} // namespace

/**
 * @brief N1, F01e: one reticle whose label is written by primitive name and by generated id in
 * turn. Writes through the two spaces keep their order (the cap, not a fold, bounds them), and
 * the runtime ends as with one-by-one execution.
 */
TEST(LatestBatchPublisherTests, AlternatingPrimitiveNameAndIdKeepsTheWriteOrder)
{
    const mfd::CommandBatch warmup =
        MakeLifecycleBatchOf(MakeLifecycleUpsert(NamedLifecycleTarget("trk"), kTrackTemplate, {}));
    for (const bool bothInEachFrame : {false, true})
    {
        SCOPED_TRACE(bothInEachFrame ? "both spaces in each frame" : "one space per frame");
        LifecycleRuntime coalesced;
        const std::size_t commands =
            CountCommandsSentAfterAHeldSend(warmup, MakeAlternatingPrimitiveSpaceFrames(301U, bothInEachFrame), &coalesced);
        EXPECT_LE(commands, 301U);
    }
}

/**
 * @brief N1, F01e, static reticles: the same alternation on a static update keeps its order and the
 * label written last wins; another reticle spelled the same way (by name) keeps one entry whatever
 * the number of frames.
 */
TEST(LatestBatchPublisherTests, StaticPrimitiveNameAndIdAlternationKeepsTheWriteOrder)
{
    for (const std::size_t frameCount : {30U, 300U})
    {
        HeldFirstSendTransport transport(true);
        mfd::client::LatestBatchPublisher publisher(
            [&transport](const mfd::CommandBatch& batch) { return transport.Send(batch); });
        ASSERT_TRUE(publisher.SubmitLatest(MakeBatch(1U)));
        ASSERT_TRUE(transport.WaitUntilFirstSendStarted());
        for (std::size_t index = 0U; index < frameCount; ++index)
        {
            mfd::ReticlePatch patch;
            WriteLabelText(patch, index % 2U == 0U, "T" + std::to_string(index));
            mfd::CommandBatch frame = MakeBatch(2U);
            frame.commands.emplace_back(mfd::UpdateReticleCommand {mfd::StaticReticleHandle {"HUD", "box"}, patch});
            mfd::StaticReticleHandle gauge {"HUD", "gauge"};
            frame.commands.emplace_back(mfd::UpdateReticleCommand {gauge, MakePositionPatch(0.001f * static_cast<float>(index))});
            ASSERT_TRUE(publisher.SubmitLatest(std::move(frame)));
        }
        transport.ReleaseFirstSend();
        publisher.Flush();
        const std::vector<mfd::CommandBatch> offered = transport.Offered();
        std::size_t gaugeUpdates = 0U;
        for (std::size_t index = 1U; index < offered.size(); ++index)
        {
            for (const mfd::UpdateReticleCommand& update : ListCommands<mfd::UpdateReticleCommand>(offered[index]))
            {
                gaugeUpdates += update.target.reticle == "gauge" ? 1U : 0U;
            }
        }
        // The pending entry of `gauge` folds into the newest one.
        EXPECT_EQ(gaugeUpdates, 1U) << frameCount << " frames";
        EXPECT_LE(CountCommandsAfterTheFirstBatch(offered), frameCount + 2U);
        const std::vector<std::string> writes = ListStaticLabelWrites(offered.back());
        ASSERT_FALSE(writes.empty());
        EXPECT_EQ(writes.back(), "id:T" + std::to_string(frameCount - 1U)) << "the label written last must win";
    }
}

/**
 * @brief N2, F01e: after any number of removals and recreations through two addressings the
 * publisher cannot prove equal, a final removal through an addressing that already holds one is
 * still sent: no removed reticle stays displayed.
 */
TEST(LatestBatchPublisherTests, FinalRemovalThroughAnUnprovableAddressingIsNeverDropped)
{
    const mfd::DynamicReticleHandle byName = NamedLifecycleTarget("trk");
    const mfd::DynamicReticleHandle byPageId {{}, "trk", kLifecyclePageId, 0U};
    for (const std::size_t pairs : {4U, 7U, 8U, 9U, 12U, 40U, 200U})
    {
        SCOPED_TRACE(std::to_string(pairs) + " removal and recreation pairs");
        std::vector<mfd::CommandBatch> frames;
        for (std::size_t index = 0U; index < pairs; ++index)
        {
            frames.push_back(MakeLifecycleBatchOf(mfd::RemoveDynamicReticleCommand {byPageId}));
            frames.push_back(MakeLifecycleBatchOf(
                MakeLifecycleUpsert(byName, kTrackTemplate, MakePositionPatch(0.1f * static_cast<float>(index)))));
        }
        frames.push_back(MakeLifecycleBatchOf(mfd::RemoveDynamicReticleCommand {byPageId}));
        frames.push_back(MakeLifecycleBatch());
        LifecycleRuntime coalesced;
        CountCommandsSentAfterAHeldSend(MakeLifecycleBatchOf(MakeLifecycleUpsert(byName, kTrackTemplate, {})), frames, &coalesced);
        EXPECT_TRUE(coalesced.DynamicReticles().empty()) << "a removed reticle stays displayed";
    }
}

namespace
{
/** @brief One spelling of the lifecycle page: by name, in another letter case, by generated id, or both. */
struct PageAddressing
{
    const char* name;
    mfd::TransportId id;
};

constexpr PageAddressing kPageAddressings[] = {
    {"Radar", 0U}, {"RADAR", 0U}, {"", kLifecyclePageId}, {"radar", kLifecyclePageId}};

/** @brief What the client knows of one dynamic reticle: the generator emits only valid frames. */
struct ModelReticle
{
    // Authored name; empty for a reticle addressed by runtime id only.
    std::string name;
    mfd::RuntimeDynamicId runtimeId = 0U;
    // Addressed through any page spelling, any letter case and, when it has both, with or without
    // its runtime id: every spelling names one instance for the runtime.
    bool mixedAddressing = false;
    bool exists = false;
    std::size_t templateIndex = 0U;
};

/** @brief Upper-case copy of an ASCII name. */
std::string UpperCaseName(std::string name)
{
    for (char& character : name)
    {
        character = static_cast<char>(std::toupper(static_cast<unsigned char>(character)));
    }
    return name;
}

/**
 * @brief Generates random frames of upserts, deltas, removals and recreations over four reticles:
 * one addressed by name, one by runtime id, one by name and runtime id, one always spelled alike.
 * Some cases add frames with a bulk of filler reticles above the 512-unit atomic limit. Every frame
 * is valid when the frames are applied in order.
 */
class LifecycleFrameGenerator
{
public:
    explicit LifecycleFrameGenerator(const std::uint32_t seed)
        : random_(seed),
          reticles_ {ModelReticle {"trk_a", 0U, true},
                     ModelReticle {"trk_b", 0U, false},
                     ModelReticle {"", 7U, true},
                     ModelReticle {"trk_c", 9U, true}}
    {
    }

    /** @brief Starts a case on a fresh runtime: no reticle exists. */
    void StartCase()
    {
        for (ModelReticle& reticle : reticles_)
        {
            reticle.exists = false;
        }
        largeFrames_ = Below(24U) == 0U;
    }

    /** @brief Returns a value in [0, bound). The engine output is fixed by the standard. */
    std::uint32_t Below(const std::uint32_t bound) { return static_cast<std::uint32_t>(random_() % bound); }

    mfd::CommandBatch NextFrame()
    {
        mfd::CommandBatch frame = MakeLifecycleBatch();
        const std::uint32_t operations = 1U + Below(3U);
        for (std::uint32_t operation = 0U; operation < operations; ++operation)
        {
            if (Below(4U) == 0U)
            {
                AppendBulkUpsert(frame);
            }
            else
            {
                AppendSingleOperation(frame, reticles_[Below(4U)]);
            }
        }
        if (Below(5U) == 0U)
        {
            // Set-level visibility through any page spelling, the template by name or by id.
            // One random draw per statement: the order of a call's arguments is unspecified.
            const PageAddressing& page = kPageAddressings[Below(4U)];
            const LifecycleTemplate& templ = kLifecycleTemplates[Below(2U)];
            const bool byTemplateName = Below(2U) == 0U;
            const bool visible = Below(3U) != 0U;
            frame.commands.push_back(MakeSetVisibility(page.name, page.id, templ, byTemplateName, visible));
        }
        if (largeFrames_ && Below(3U) == 0U)
        {
            AppendFillerBulk(frame);
        }
        return frame;
    }

private:
    mfd::DynamicReticleHandle Address(const ModelReticle& reticle, const PageAddressing& page)
    {
        mfd::DynamicReticleHandle target {page.name, reticle.name, page.id, reticle.runtimeId};
        if (!reticle.mixedAddressing)
        {
            return target;
        }
        if (Below(2U) == 0U)
        {
            target.reticleId = UpperCaseName(target.reticleId);
        }
        if (!target.reticleId.empty() && Below(2U) == 0U)
        {
            target.runtimeReticleId = 0U;
        }
        return target;
    }

    // The template of an upsert is named, identified by generated id, or both. Primitives addressed
    // by generated id need the generated template id to be resolved.
    void SpellTemplate(std::string& templateId, mfd::TransportId& templateTransportId, const bool needsTemplateId)
    {
        const std::uint32_t spelling = Below(3U);
        if (spelling == 1U && !needsTemplateId)
        {
            templateTransportId = 0U;
        }
        else if (spelling == 2U)
        {
            templateId.clear();
        }
    }

    mfd::UpsertDynamicReticleCommand SpelledUpsert(const mfd::DynamicReticleHandle& target, const LifecycleTemplate& templ)
    {
        mfd::UpsertDynamicReticleCommand upsert = MakeLifecycleUpsert(target, templ, RandomPatch(templ));
        SpellTemplate(upsert.templateId, upsert.templateTransportId, !upsert.patch.primitivePatchesById.empty());
        return upsert;
    }

    const PageAddressing& PageOf(const ModelReticle& reticle)
    {
        return reticle.mixedAddressing ? kPageAddressings[Below(4U)] : kPageAddressings[0];
    }

    mfd::ReticlePatch RandomPatch(const LifecycleTemplate& templ)
    {
        mfd::ReticlePatch patch;
        if (Below(3U) == 0U)
        {
            patch.visible = Below(2U) == 0U;
        }
        if (Below(2U) == 0U)
        {
            const float x = 0.1f * static_cast<float>(Below(5U));
            const float y = -0.1f * static_cast<float>(Below(5U));
            patch.position = mfd::Vec2 {x, y};
        }
        if (Below(4U) == 0U)
        {
            const float scale = 0.5f + static_cast<float>(Below(3U));
            patch.scale = mfd::Vec2 {scale, scale};
        }
        if (Below(4U) == 0U)
        {
            patch.color = mfd::ColorRgba {static_cast<std::uint8_t>(100U * Below(3U)), 10, 20, 255};
        }
        if (Below(4U) == 0U)
        {
            patch.text = std::string(1U, static_cast<char>('A' + Below(3U)));
        }
        if (Below(3U) == 0U)
        {
            // Name and generated-id addressing of one primitive alternate between frames.
            mfd::PrimitivePatch& label =
                Below(2U) == 0U ? patch.primitivePatches["label"] : patch.primitivePatchesById[templ.labelId];
            label.textDecoration.crossed = Below(2U) == 0U;
            if (Below(2U) == 0U)
            {
                label.textDecoration.boxed = Below(2U) == 0U;
            }
        }
        return patch;
    }

    void AppendSingleOperation(mfd::CommandBatch& frame, ModelReticle& reticle)
    {
        const std::uint32_t choice = reticle.exists ? Below(4U) : 3U;
        if (choice <= 1U)
        {
            const LifecycleTemplate& templ = kLifecycleTemplates[reticle.templateIndex];
            frame.commands.push_back(SpelledUpsert(Address(reticle, PageOf(reticle)), templ));
            return;
        }

        if (reticle.exists)
        {
            frame.commands.push_back(mfd::RemoveDynamicReticleCommand {Address(reticle, PageOf(reticle))});
            reticle.exists = false;
        }
        if (choice == 3U)
        {
            reticle.templateIndex = Below(2U);
            const LifecycleTemplate& templ = kLifecycleTemplates[reticle.templateIndex];
            frame.commands.push_back(SpelledUpsert(Address(reticle, PageOf(reticle)), templ));
            reticle.exists = true;
        }
    }

    void AppendBulkUpsert(mfd::CommandBatch& frame)
    {
        const std::size_t templateIndex = Below(2U);
        const LifecycleTemplate& templ = kLifecycleTemplates[templateIndex];
        const PageAddressing& page = kPageAddressings[Below(4U)];
        mfd::UpsertDynamicReticlesCommand bulk = MakeLifecycleBulkUpsert(templ);
        bulk.page = page.name;
        bulk.pageId = page.id;
        SpellTemplate(bulk.templateId, bulk.templateTransportId, true);
        for (ModelReticle& reticle : reticles_)
        {
            const bool compatible = !reticle.exists || reticle.templateIndex == templateIndex;
            const bool usualSpelling = std::string_view(page.name) == kLifecyclePage && page.id == 0U;
            if (compatible && (reticle.mixedAddressing || usualSpelling) && Below(2U) == 0U)
            {
                const mfd::DynamicReticleHandle target = Address(reticle, page);
                bulk.reticles.push_back(
                    mfd::DynamicReticleState {target.reticleId, target.runtimeReticleId, RandomPatch(templ)});
                reticle.exists = true;
                reticle.templateIndex = templateIndex;
            }
        }
        if (!bulk.reticles.empty())
        {
            frame.commands.push_back(std::move(bulk));
        }
    }

    // Creates or moves 505 to 512 filler reticles, first or last in the frame: with the other
    // commands of the window, the merged batch goes above the 512-unit atomic limit and is sent in
    // parts, cut before or after the lifecycle commands of the frame.
    void AppendFillerBulk(mfd::CommandBatch& frame)
    {
        mfd::UpsertDynamicReticlesCommand bulk = MakeLifecycleBulkUpsert(kTrackTemplate);
        const std::uint32_t count = 505U + Below(8U);
        bulk.reticles.reserve(count);
        for (std::uint32_t index = 0U; index < count; ++index)
        {
            mfd::ReticlePatch patch;
            patch.position = mfd::Vec2 {0.01f * static_cast<float>(Below(50U)), 0.0f};
            bulk.reticles.push_back(mfd::DynamicReticleState {"f" + std::to_string(index), 0U, std::move(patch)});
        }
        const auto position = Below(2U) == 0U ? frame.commands.begin() : frame.commands.end();
        frame.commands.insert(position, mfd::UserCommand {std::move(bulk)});
    }

    std::mt19937 random_;
    std::vector<ModelReticle> reticles_;
    bool largeFrames_ = false;
};

/** @brief Outcome of the wait that follows the end of a held send. */
enum class WorkerAfterSend
{
    EnteredNextSend,
    Idle,
    Stalled
};

/**
 * @brief Transport of the property test: every attempt is recorded and held until the driver ends
 * it with a pre-drawn result. The driver also learns when Flush() returns, which tells an idle
 * worker from a worker that took the remainder of a split batch.
 */
class InterleavedTransport
{
public:
    explicit InterleavedTransport(std::vector<bool> results) : results_(std::move(results)) {}

    bool Send(const mfd::CommandBatch& batch)
    {
        std::unique_lock lock(mutex_);
        const std::size_t attempt = attempts_.size();
        attempts_.push_back(batch);
        condition_.notify_all();
        if (!condition_.wait_for(lock, kHeldSendGuard, [this, attempt]() { return released_ > attempt; }))
        {
            ADD_FAILURE() << "held send " << attempt << " was never released";
            return false;
        }
        return attempt < results_.size() && results_[attempt];
    }

    bool WaitUntilEntered(const std::size_t attempt)
    {
        std::unique_lock lock(mutex_);
        return condition_.wait_for(lock, kHeldSendGuard, [this, attempt]() { return attempts_.size() > attempt; });
    }

    /** @brief Ends attempt @p attempt with its pre-drawn result; returns that result. */
    bool Release(const std::size_t attempt)
    {
        {
            std::lock_guard lock(mutex_);
            released_ = attempt + 1U;
        }
        condition_.notify_all();
        return attempt < results_.size() && results_[attempt];
    }

    void StartFlushWait()
    {
        std::lock_guard lock(mutex_);
        flushReturned_ = false;
    }

    void MarkFlushReturned()
    {
        {
            std::lock_guard lock(mutex_);
            flushReturned_ = true;
        }
        condition_.notify_all();
    }

    WorkerAfterSend WaitForAttemptOrFlush(const std::size_t attempt)
    {
        std::unique_lock lock(mutex_);
        if (!condition_.wait_for(lock, kHeldSendGuard,
                                 [this, attempt]() { return attempts_.size() > attempt || flushReturned_; }))
        {
            return WorkerAfterSend::Stalled;
        }
        return attempts_.size() > attempt ? WorkerAfterSend::EnteredNextSend : WorkerAfterSend::Idle;
    }

    std::vector<mfd::CommandBatch> Attempts()
    {
        std::lock_guard lock(mutex_);
        return attempts_;
    }

private:
    std::mutex mutex_;
    std::condition_variable condition_;
    const std::vector<bool> results_;
    std::vector<mfd::CommandBatch> attempts_;
    std::size_t released_ = 0U;
    bool flushReturned_ = false;
};

/**
 * @brief Drives one publisher through a random interleaving of submissions and of busy, failing and
 * succeeding sends, the parts of split batches included. Every send is held until the driver ends
 * it, then the driver waits until the worker either enters another send or becomes idle, which a
 * concurrent Flush() reveals.
 */
class PublisherInterleavingDriver
{
public:
    PublisherInterleavingDriver(LifecycleFrameGenerator& generator, const std::size_t frameCount)
        : generator_(generator),
          frameCount_(frameCount),
          transport_(MakeResults(generator, frameCount)),
          publisher_([this](const mfd::CommandBatch& batch) { return transport_.Send(batch); }, ScriptedTransportError)
    {
    }

    ~PublisherInterleavingDriver()
    {
        publisher_.Stop();
        JoinFlusher();
    }

    PublisherInterleavingDriver(const PublisherInterleavingDriver&) = delete;
    PublisherInterleavingDriver& operator=(const PublisherInterleavingDriver&) = delete;

    /** @brief Submits every frame and drains the publisher; returns false when the worker stalled. */
    bool Run()
    {
        for (std::size_t frame = 0U; frame < frameCount_; ++frame)
        {
            while (sending_ && generator_.Below(2U) == 0U)
            {
                if (!EndHeldSend())
                {
                    return false;
                }
            }
            if (!Submit(generator_.NextFrame()))
            {
                return false;
            }
        }

        for (std::size_t guard = 0U; guard < kMaxAttempts && (sending_ || retryBlocked_); ++guard)
        {
            const bool progressed = sending_ ? EndHeldSend() : Submit(MakeLifecycleBatch());
            if (!progressed)
            {
                return false;
            }
        }
        publisher_.Flush();
        return !sending_ && !retryBlocked_ && transport_.Attempts().size() == attempt_;
    }

    const std::vector<mfd::CommandBatch>& Submitted() const { return submitted_; }

    /** @brief Batches whose send succeeded, in delivery order. */
    const std::vector<mfd::CommandBatch>& Delivered() const { return delivered_; }

private:
    static constexpr std::size_t kMaxAttempts = 256U;

    static std::vector<bool> MakeResults(LifecycleFrameGenerator& generator, const std::size_t frameCount)
    {
        // Attempts after the first ones succeed, so that the drain ends.
        std::vector<bool> results(kMaxAttempts, true);
        for (std::size_t index = 0U; index < 2U * frameCount; ++index)
        {
            results[index] = generator.Below(3U) != 0U;
        }
        return results;
    }

    void RunFlush()
    {
        publisher_.Flush();
        transport_.MarkFlushReturned();
    }

    void JoinFlusher()
    {
        if (flusher_.joinable())
        {
            flusher_.join();
        }
    }

    bool Submit(mfd::CommandBatch frame)
    {
        submitted_.push_back(frame);
        if (!publisher_.SubmitLatest(std::move(frame)))
        {
            return false;
        }
        if (sending_)
        {
            return true;
        }
        // An idle worker always sends what a submission leaves pending.
        retryBlocked_ = false;
        sending_ = true;
        return transport_.WaitUntilEntered(attempt_);
    }

    bool EndHeldSend()
    {
        if (attempt_ >= kMaxAttempts)
        {
            return false;
        }
        const std::vector<mfd::CommandBatch> attempts = transport_.Attempts();
        const bool succeeded = transport_.Release(attempt_);
        if (succeeded)
        {
            delivered_.push_back(attempts.at(attempt_));
        }
        ++attempt_;

        if (!flusher_.joinable())
        {
            transport_.StartFlushWait();
            flusher_ = std::thread(&PublisherInterleavingDriver::RunFlush, this);
        }
        const WorkerAfterSend next = transport_.WaitForAttemptOrFlush(attempt_);
        if (next == WorkerAfterSend::Stalled)
        {
            return false;
        }
        if (next == WorkerAfterSend::Idle)
        {
            JoinFlusher();
        }
        sending_ = next == WorkerAfterSend::EnteredNextSend;
        retryBlocked_ = !sending_ && !succeeded;
        return true;
    }

    LifecycleFrameGenerator& generator_;
    const std::size_t frameCount_;
    InterleavedTransport transport_;
    mfd::client::LatestBatchPublisher publisher_;
    std::thread flusher_;
    std::vector<mfd::CommandBatch> submitted_;
    std::vector<mfd::CommandBatch> delivered_;
    std::size_t attempt_ = 0U;
    bool sending_ = false;
    bool retryBlocked_ = false;
};

/** @brief Every visible state of each lifecycle reticle, after each submitted command applied alone. */
using VisibleStateSets = std::map<std::string, std::set<std::string>>;

void RecordVisibleStates(const LifecycleRuntime& runtime, VisibleStateSets& states)
{
    for (const auto& [reticleId, description] : runtime.VisibleDynamicReticles())
    {
        states[reticleId].insert(description);
    }
}

/** @brief Name of the first visible lifecycle reticle whose state no sequential step shows, or empty. */
std::string FindUnexpectedVisibleState(const LifecycleRuntime& runtime, const VisibleStateSets& states)
{
    for (const auto& [reticleId, description] : runtime.VisibleDynamicReticles())
    {
        const auto known = states.find(reticleId);
        if (known == states.end() || known->second.count(description) == 0U)
        {
            return description;
        }
    }
    return {};
}
} // namespace

/**
 * @brief F01 property: whatever the coalescing, the split into atomic parts and the addressing, the
 * runtime ends in the state of the frames applied one after the other, and no delivered part shows
 * a lifecycle reticle in a visible state that one-by-one execution never shows. Fixed seed, bounded
 * number of cases, frames and attempts.
 */
TEST(LatestBatchPublisherTests, CoalescedDynamicLifecycleMatchesSequentialExecution)
{
    constexpr std::uint32_t kSeed = 20261215U;
    constexpr std::size_t kCaseCount = 200U;
    LifecycleFrameGenerator generator(kSeed);
    std::size_t submittedFrames = 0U;
    std::size_t deliveredBatches = 0U;
    std::size_t deliveredBarriers = 0U;
    std::size_t splitBatches = 0U;
    for (std::size_t caseIndex = 0U; caseIndex < kCaseCount && !testing::Test::HasFailure(); ++caseIndex)
    {
        SCOPED_TRACE("case " + std::to_string(caseIndex) + " of seed " + std::to_string(kSeed));
        generator.StartCase();
        PublisherInterleavingDriver driver(generator, 3U + generator.Below(8U));
        ASSERT_TRUE(driver.Run()) << "the publisher stalled";

        LifecycleRuntime sequential;
        VisibleStateSets visibleStates;
        for (const mfd::CommandBatch& frame : driver.Submitted())
        {
            for (const mfd::UserCommand& command : frame.commands)
            {
                ASSERT_TRUE(sequential.Apply(MakeLifecycleBatchOf(command)))
                    << "invalid test frames: " << sequential.LastError();
                RecordVisibleStates(sequential, visibleStates);
            }
        }

        LifecycleRuntime coalesced;
        for (const mfd::CommandBatch& batch : driver.Delivered())
        {
            ASSERT_TRUE(coalesced.Apply(batch)) << "the runtime refused a coalesced batch: " << coalesced.LastError();
            EXPECT_EQ(FindUnexpectedVisibleState(coalesced, visibleStates), "")
                << "a delivered part shows a state that one-by-one execution never shows";
        }
        EXPECT_EQ(coalesced.DynamicReticles(), sequential.DynamicReticles());

        submittedFrames += driver.Submitted().size();
        deliveredBatches += driver.Delivered().size();
        for (const mfd::CommandBatch& batch : driver.Delivered())
        {
            const std::string kinds = DynamicCommandKinds(batch);
            const std::size_t removal = kinds.find('R');
            if (removal != std::string::npos && kinds.find_first_of("UB", removal) != std::string::npos)
            {
                ++deliveredBarriers;
            }
            if (mfd::detail::EstimateCommandWorkUnits(batch) == mfd::detail::kMaxAtomicCommandWorkUnits)
            {
                ++splitBatches;
            }
        }
    }

    EXPECT_LT(deliveredBatches, submittedFrames) << "the interleavings never coalesced anything";
    EXPECT_GT(deliveredBarriers, 0U) << "no delivered batch held a removal followed by an upsert";
    EXPECT_GT(splitBatches, 0U) << "no batch was cut at the atomic work limit";
}

namespace
{
// ---------------------------------------------------------------------------------------------
// F01e: exact coalescing only, and one cap on the unsent batch.
// ---------------------------------------------------------------------------------------------

// The cap on the unsent batch, written out so that a change of it is a visible test change.
constexpr std::size_t kUnsentWorkUnitLimit = 16384U;
static_assert(kUnsentWorkUnitLimit == mfd::client::LatestBatchPublisher::kMaxUnsentWorkUnits, "cap changed");
static_assert(kUnsentWorkUnitLimit % mfd::detail::kMaxAtomicCommandWorkUnits == 0U, "the drain tests send full parts");

constexpr const char* kMapPage = "Map";
constexpr mfd::TransportId kMapPageId = 12U;
// Page of the filler moves that bring the unsent batch close to the cap. No generated frame
// addresses it, so the at-cap fuzz strips its commands before applying a delivered batch.
constexpr const char* kFillerPage = "Fill";
constexpr mfd::TransportId kFillerPageId = 13U;

/** @brief Generated id of the `label` primitive of a static reticle of the fuzz scene. */
constexpr mfd::TransportId kRadarBox0LabelId = 30U;
constexpr mfd::TransportId kRadarBox1LabelId = 31U;
constexpr mfd::TransportId kMapBox0LabelId = 35U;

mfd::ReticleGroup MakeStaticLabelReticle(const std::string& id, std::string text)
{
    mfd::ReticleGroup reticle = MakeLabelTemplate(id, std::move(text), false);
    reticle.layerId = std::string(mfd::kDefaultPageLayerId);
    return reticle;
}

// No magnet: a magnet snaps a strobe to the dynamic reticle nearest at that moment, which the
// handbook lists as the one order the publisher does not keep across command kinds.
mfd::PageStrobeDefinition MakeFuzzStrobe(const char* name, const char* normalizedName, const char* reticleId)
{
    mfd::PageStrobeDefinition strobe;
    strobe.name = name;
    strobe.normalizedName = normalizedName;
    strobe.reticle.id = reticleId;
    strobe.capture.shape = mfd::StrobeCaptureShape::Circle;
    strobe.capture.radius = 0.1f;
    strobe.magnet.enabled = false;
    return strobe;
}

mfd::api1::ContainerDefinition MakeFuzzContainer()
{
    mfd::api1::ContainerDefinition container;
    container.id = "panel";
    container.exposed = true;
    return container;
}

/**
 * @brief Lifecycle scene plus every other command target: static reticles `box0` and `box1`, strobes
 * `S1` and `S2` and container `panel` on `Radar`; a second page `Map` (id 12) with its own `box0`,
 * strobe `S1` and container `panel`.
 */
mfd::MfdDocument MakeFuzzDocument()
{
    mfd::MfdDocument document = MakeLifecycleDocument();
    mfd::PageDefinition& radar = document.pages.front();
    radar.staticReticles.push_back(MakeStaticLabelReticle("box0", "B0"));
    radar.staticReticles.push_back(MakeStaticLabelReticle("box1", "B1"));
    radar.strobes.push_back(MakeFuzzStrobe("S1", "s1", "strobe_s1"));
    radar.strobes.push_back(MakeFuzzStrobe("S2", "s2", "strobe_s2"));
    radar.activeStrobeName = "S1";
    radar.normalizedActiveStrobeName = "s1";
    radar.containers.push_back(MakeFuzzContainer());

    mfd::PageDefinition map;
    map.name = kMapPage;
    map.normalizedName = "map";
    map.title = kMapPage;
    map.layers.push_back(mfd::PageLayerDefinition {std::string(mfd::kDefaultPageLayerId)});
    map.staticReticles.push_back(MakeStaticLabelReticle("box0", "M0"));
    map.strobes.push_back(MakeFuzzStrobe("S1", "s1", "strobe_m1"));
    map.activeStrobeName = "S1";
    map.normalizedActiveStrobeName = "s1";
    map.containers.push_back(MakeFuzzContainer());
    document.pages.push_back(std::move(map));

    mfd::PageDefinition filler;
    filler.name = kFillerPage;
    filler.normalizedName = "fill";
    filler.title = kFillerPage;
    filler.layers.push_back(mfd::PageLayerDefinition {std::string(mfd::kDefaultPageLayerId)});
    filler.dynamicReticleBindings.push_back(
        mfd::DynamicReticleLayerBinding {kTrackTemplate.name, std::string(mfd::kDefaultPageLayerId), 0});
    document.pages.push_back(std::move(filler));
    return document;
}

mfd::GeneratedTransportMap MakeFuzzTransportMap()
{
    mfd::GeneratedTransportMap map = MakeLifecycleTransportMap();
    map.pages.front().hasStrobe = true;
    map.pages.push_back({kMapPageId, kMapPage, "map", true, false});
    map.pages.push_back({kFillerPageId, kFillerPage, "fill", false, false});
    map.reticles.push_back({20U, kLifecyclePageId, "box0", "box0", "static"});
    map.reticles.push_back({21U, kLifecyclePageId, "box1", "box1", "static"});
    map.reticles.push_back({25U, kMapPageId, "box0", "box0", "static"});
    map.primitives.push_back({kRadarBox0LabelId, mfd::TransportPrimitiveOwnerKind::Reticle, 20U, "label", "label", "text", true});
    map.primitives.push_back({kRadarBox1LabelId, mfd::TransportPrimitiveOwnerKind::Reticle, 21U, "label", "label", "text", true});
    map.primitives.push_back({kMapBox0LabelId, mfd::TransportPrimitiveOwnerKind::Reticle, 25U, "label", "label", "text", true});
    map.strobes.push_back({71U, kLifecyclePageId, "S1", "s1", "strobe_s1", true});
    map.strobes.push_back({72U, kLifecyclePageId, "S2", "s2", "strobe_s2", false});
    map.strobes.push_back({73U, kMapPageId, "S1", "s1", "strobe_m1", true});
    map.containers.push_back({91U, kLifecyclePageId, "panel", "panel"});
    map.containers.push_back({92U, kMapPageId, "panel", "panel"});
    return map;
}

/** @brief One reticle of the fuzz scene: the lifecycle description plus letter spacing. */
std::string DescribeFuzzReticle(const mfd::ReticleGroup& reticle)
{
    std::ostringstream text;
    text << DescribeDynamicReticle(reticle) << " thickness=" << reticle.overrides.thickness.value_or(-1.0f);
    for (const mfd::Primitive& primitive : reticle.primitives)
    {
        if (const auto* geometry = std::get_if<mfd::TextGeometry>(&primitive.geometry))
        {
            text << " spacing=" << geometry->letterSpacing;
        }
    }
    return text.str();
}

/** @brief Runtime of the fuzz scene, with a description of everything the fuzz can change. */
class FuzzRuntime
{
public:
    FuzzRuntime() : scene_(MakeFuzzDocument(), MakeFuzzTransportMap()), processor_(scene_) {}

    bool Apply(const mfd::CommandBatch& batch) { return processor_.Submit(batch); }

    std::string LastError() const { return processor_.LastError(); }

    /**
     * @brief Active page, window display, page views, the reticles each page draws (static,
     * dynamic and current strobe, with the visibility rendered) and the containers of the active page.
     */
    std::string Describe() const
    {
        std::ostringstream text;
        const mfd::WindowDisplayState display = scene_.WindowDisplay();
        text << "active=" << mfd::NormalizePageName(scene_.ActivePageName()) << " window=" << display.invertColors << ','
             << display.brightness << ',' << display.disabled << '\n';
        for (const char* page : {kLifecyclePage, kMapPage})
        {
            const std::optional<mfd::PageViewState> view = scene_.ViewForPage(page);
            text << page << " view=";
            if (view.has_value())
            {
                text << view->zoom << '@' << view->center.x << ',' << view->center.y;
            }
            text << '\n';
            std::map<std::string, std::string> reticles;
            for (const mfd::ReticleGroup& reticle : scene_.CollectPageReticles(page))
            {
                reticles.emplace(mfd::NormalizePageName(reticle.id),
                                 DescribeFuzzReticle(reticle) + (reticle.visible ? " rendered=1" : " rendered=0"));
            }
            for (const auto& [id, description] : reticles)
            {
                text << "  " << description << '\n';
            }
        }
        std::vector<mfd::api1::ContainerDefinition> containers;
        scene_.CollectActiveContainerDefinitions(containers);
        for (const mfd::api1::ContainerDefinition& container : containers)
        {
            text << "container " << container.id << " visible=" << container.visible << " enabled=" << container.enabled
                 << " scroll=" << container.scrolling.offset.x << ',' << container.scrolling.offset.y << '\n';
        }
        return text.str();
    }

    /**
     * @brief Describe(), then the same after selecting every strobe and activating every page in
     * turn, which shows the state of strobes and containers that are not current. Changes the
     * state: call it last, on every runtime compared.
     */
    std::string DescribeEverything()
    {
        std::string text = Describe();
        const std::pair<const char*, const char*> strobes[] = {{kLifecyclePage, "S1"}, {kLifecyclePage, "S2"}, {kMapPage, "S1"}};
        for (const auto& [page, strobe] : strobes)
        {
            mfd::UpdateStrobeCommand select;
            select.page = page;
            select.strobe = strobe;
            text += Apply(MakeLifecycleBatchOf(select)) ? Describe() : "select failed\n";
        }
        for (const char* page : {kMapPage, kLifecyclePage})
        {
            text += Apply(MakeLifecycleBatchOf(mfd::ActivatePageCommand {page})) ? Describe() : "activation failed\n";
        }
        return text;
    }

private:
    mfd::SceneRegistry scene_;
    mfd::CommandProcessor processor_;
};

/** @brief Applies @p frames one after the other to a fresh runtime; returns its whole description. */
std::string DescribeSequentialExecution(const std::vector<mfd::CommandBatch>& frames)
{
    FuzzRuntime runtime;
    for (const mfd::CommandBatch& frame : frames)
    {
        EXPECT_TRUE(runtime.Apply(frame)) << "invalid test frame: " << runtime.LastError();
    }
    return runtime.DescribeEverything();
}

/** @brief Work units of every batch offered after the first one (the held warm-up). */
std::size_t CountUnitsAfterTheFirstBatch(const std::vector<mfd::CommandBatch>& offered)
{
    std::size_t units = 0U;
    for (std::size_t index = 1U; index < offered.size(); ++index)
    {
        units += mfd::detail::EstimateCommandWorkUnits(offered[index]);
    }
    return units;
}

/**
 * @brief Publishes @p frames behind a held warm-up and expects the delivered batches to leave the
 * fuzz scene as the frames applied one by one; returns the work units sent after the warm-up.
 */
std::size_t ExpectFuzzSceneStateBehindAHeldSend(const std::vector<mfd::CommandBatch>& frames)
{
    const std::vector<mfd::CommandBatch> offered = PublishBehindAHeldSend(MakeLifecycleBatch(), frames);
    FuzzRuntime coalesced;
    for (const mfd::CommandBatch& batch : offered)
    {
        EXPECT_TRUE(coalesced.Apply(batch)) << "the runtime refused a coalesced batch: " << coalesced.LastError();
    }
    EXPECT_EQ(coalesced.DescribeEverything(), DescribeSequentialExecution(frames));
    return CountUnitsAfterTheFirstBatch(offered);
}

/**
 * @brief Applies @p warmup then @p frames one by one, and the batches the publisher delivers, in
 * process and over the wire through CommandClient, and compares the dynamic reticles.
 */
void ExpectSequentialStateInProcessAndOverTheWire(const mfd::CommandBatch& warmup, const std::vector<mfd::CommandBatch>& frames)
{
    std::vector<mfd::CommandBatch> submitted {warmup};
    submitted.insert(submitted.end(), frames.begin(), frames.end());
    const std::vector<mfd::CommandBatch> offered = PublishBehindAHeldSend(warmup, frames);
    LifecycleRuntime sequential;
    ASSERT_TRUE(sequential.ApplyAll(submitted)) << "invalid test frames: " << sequential.LastError();
    LifecycleRuntime sequentialOverTheWire;
    for (const mfd::CommandBatch& frame : submitted)
    {
        for (const std::string& payload : SerializeThroughCommandClient(frame))
        {
            ASSERT_TRUE(sequentialOverTheWire.ApplyPayload(payload)) << sequentialOverTheWire.LastError();
        }
    }
    LifecycleRuntime inProcess;
    LifecycleRuntime overTheWire;
    for (const mfd::CommandBatch& batch : offered)
    {
        EXPECT_TRUE(inProcess.Apply(batch)) << "the runtime refused a coalesced batch: " << inProcess.LastError();
        for (const std::string& payload : SerializeThroughCommandClient(batch))
        {
            EXPECT_TRUE(overTheWire.ApplyPayload(payload)) << "the runtime refused a datagram: " << overTheWire.LastError();
        }
    }
    EXPECT_EQ(inProcess.DynamicReticles(), sequential.DynamicReticles());
    EXPECT_EQ(overTheWire.DynamicReticles(), sequentialOverTheWire.DynamicReticles());
}

/** @brief A batch selecting strobe `S1` of a page, with the given activation and position. */
mfd::CommandBatch MakeStrobeS1Batch(const char* page,
                                    const mfd::TransportId pageId,
                                    const std::optional<bool> active,
                                    const std::optional<float> x)
{
    mfd::UpdateStrobeCommand update;
    update.page = page;
    update.pageId = pageId;
    update.strobe = "S1";
    update.active = active;
    if (x.has_value())
    {
        update.position = mfd::Vec2 {*x, 0.0f};
    }
    return MakeLifecycleBatchOf(update);
}

mfd::ReticlePatch MakeLabelPatch(const float x, const char* name, const mfd::TransportId id, const std::string& text)
{
    mfd::ReticlePatch patch = MakePositionPatch(x);
    if (name != nullptr)
    {
        patch.texts[name] = text;
    }
    else
    {
        patch.textsById[id] = text;
    }
    return patch;
}
} // namespace

/**
 * @brief V2-01: three addressings of one reticle that the publisher cannot prove equal, past any
 * number of ordered segments: `R(K3) U(K2) R(K1) U(K2)`, with an unrelated reticle created and
 * another removed in the same unsent batch. Nothing moves past a removal: every delivered batch
 * is accepted and the runtime ends as with one-by-one execution.
 */
TEST(LatestBatchPublisherTests, UnprovableAddressingsNeverMoveAnUpsertPastARemoval)
{
    const mfd::DynamicReticleHandle k1 {"Radar", "trk", 0U, 0U};
    const mfd::DynamicReticleHandle k2 {{}, "trk", kLifecyclePageId, 0U};
    const mfd::DynamicReticleHandle k3 {"radar", "trk", kLifecyclePageId, 0U};
    for (const std::size_t pairs : {0U, 4U, 7U, 8U, 9U, 17U, 40U})
    {
        SCOPED_TRACE(std::to_string(pairs) + " pairs of upserts before the removals");
        mfd::CommandBatch warmup = MakeLifecycleBatchOf(MakeLifecycleUpsert(k1, kTrackTemplate, {}));
        warmup.commands.emplace_back(MakeLifecycleUpsert(NamedLifecycleTarget("gone"), kBoxTemplate, MakePositionPatch(0.3f)));
        std::vector<mfd::CommandBatch> frames;
        float x = 0.0f;
        for (std::size_t index = 0U; index < pairs; ++index)
        {
            x += 0.01f;
            frames.push_back(MakeLifecycleBatchOf(MakeLifecycleUpsert(k1, kTrackTemplate, MakePositionPatch(x))));
            x += 0.01f;
            frames.push_back(MakeLifecycleBatchOf(MakeLifecycleUpsert(k2, kTrackTemplate, MakePositionPatch(x))));
        }
        frames.push_back(MakeLifecycleBatchOf(MakeLifecycleUpsert(NamedLifecycleTarget("other"), kBoxTemplate, MakePositionPatch(0.5f))));
        frames.push_back(MakeLifecycleBatchOf(mfd::RemoveDynamicReticleCommand {NamedLifecycleTarget("gone")}));
        frames.push_back(MakeLifecycleBatchOf(mfd::RemoveDynamicReticleCommand {k3}));
        frames.push_back(MakeLifecycleBatchOf(MakeLifecycleUpsert(k2, kTrackTemplate, MakePositionPatch(0.7f))));
        frames.push_back(MakeLifecycleBatchOf(mfd::RemoveDynamicReticleCommand {k1}));
        frames.push_back(MakeLifecycleBatchOf(MakeLifecycleUpsert(k2, kTrackTemplate, MakePositionPatch(0.9f))));
        frames.push_back(MakeLifecycleBatch());
        ExpectSequentialStateInProcessAndOverTheWire(warmup, frames);
    }
}

namespace
{
/**
 * @brief Where a publisher's batches go: in process, or through a CommandClient with or without
 * transport map. LatestBatchPublisher(config) and the generated UDP transport use a client without
 * map, which resolves the page by generated id alone.
 */
enum class DeliveryPath
{
    InProcess,
    MappedWire,
    MaplessWire
};

const char* DeliveryPathName(const DeliveryPath path)
{
    switch (path)
    {
    case DeliveryPath::InProcess:
        return "in process";
    case DeliveryPath::MappedWire:
        return "over the wire, client with transport map";
    case DeliveryPath::MaplessWire:
        return "over the wire, client without transport map";
    }
    return "unknown path";
}

/** @brief Datagrams a CommandClient sends for @p batch, or nothing when it refuses the batch. */
std::optional<std::vector<std::string>> TrySerializeThroughCommandClient(const mfd::CommandBatch& batch,
                                                                         const bool withTransportMap)
{
    std::vector<std::string> payloads;
    std::unique_ptr<mfd::CommandClient> client =
        withTransportMap ? std::make_unique<mfd::CommandClient>(std::make_unique<RecordingChannel>(payloads),
                                                                MakeLifecycleTransportMap())
                         : std::make_unique<mfd::CommandClient>(std::make_unique<RecordingChannel>(payloads));
    if (!client->SendBatch(batch))
    {
        return std::nullopt;
    }
    return payloads;
}

/** @brief Applies @p batch to @p runtime through @p path; false when the client or the runtime refuses it. */
bool ApplyThroughPath(LifecycleRuntime& runtime, const mfd::CommandBatch& batch, const DeliveryPath path)
{
    if (path == DeliveryPath::InProcess)
    {
        return runtime.Apply(batch);
    }
    const std::optional<std::vector<std::string>> payloads =
        TrySerializeThroughCommandClient(batch, path == DeliveryPath::MappedWire);
    if (!payloads.has_value())
    {
        return false;
    }
    for (const std::string& payload : *payloads)
    {
        if (!runtime.ApplyPayload(payload))
        {
            return false;
        }
    }
    return true;
}

/**
 * @brief Applies @p warmup then @p frames one by one, and the batches the publisher delivers behind
 * a held send, through each of @p paths, and compares the dynamic reticles per path.
 */
void ExpectSequentialStateThroughPaths(const mfd::CommandBatch& warmup,
                                       const std::vector<mfd::CommandBatch>& frames,
                                       const std::vector<DeliveryPath>& paths)
{
    std::vector<mfd::CommandBatch> submitted {warmup};
    submitted.insert(submitted.end(), frames.begin(), frames.end());
    const std::vector<mfd::CommandBatch> offered = PublishBehindAHeldSend(warmup, frames);
    for (const DeliveryPath path : paths)
    {
        SCOPED_TRACE(DeliveryPathName(path));
        LifecycleRuntime sequential;
        for (const mfd::CommandBatch& frame : submitted)
        {
            ASSERT_TRUE(ApplyThroughPath(sequential, frame, path)) << "invalid test frames: " << sequential.LastError();
        }
        LifecycleRuntime coalesced;
        for (const mfd::CommandBatch& batch : offered)
        {
            EXPECT_TRUE(ApplyThroughPath(coalesced, batch, path)) << "a delivered batch was refused: " << coalesced.LastError();
        }
        EXPECT_EQ(coalesced.DynamicReticles(), sequential.DynamicReticles());
    }
}

/** @brief Every path a target on a page given by @p pageId can take: none without map lacks a page id. */
std::vector<DeliveryPath> PathsForPageId(const mfd::TransportId pageId)
{
    if (pageId == 0U)
    {
        return {DeliveryPath::InProcess, DeliveryPath::MappedWire};
    }
    return {DeliveryPath::InProcess, DeliveryPath::MappedWire, DeliveryPath::MaplessWire};
}

/** @brief A dynamic reticle target of the lifecycle page with a name and a runtime id, as generated clients give. */
mfd::DynamicReticleHandle FullLifecycleTarget(const mfd::TransportId pageId,
                                              const std::string& reticleId,
                                              const mfd::RuntimeDynamicId runtimeReticleId)
{
    return mfd::DynamicReticleHandle {kLifecyclePage, reticleId, pageId, runtimeReticleId};
}

/**
 * @brief Sets fields whose template default a recreation must restore, none addressed by primitive
 * name: a client without transport map refuses primitive names.
 */
mfd::ReticlePatch MakeHiddenRecolouredPatch()
{
    mfd::ReticlePatch patch;
    patch.visible = false;
    patch.color = mfd::ColorRgba {255, 0, 0, 255};
    patch.scale = mfd::Vec2 {3.0f, 3.0f};
    return patch;
}

/**
 * @brief Upsert, upsert, removal and recreation of two addressings @p first and @p second of one
 * addressing shape, behind a held send, through @p paths. The warmup uses the same shape, so every
 * key of the unsent batch has one shape.
 */
void ExpectOrderOfTwoAddressingsOfOneShape(const mfd::DynamicReticleHandle& first,
                                           const mfd::DynamicReticleHandle& second,
                                           const mfd::DynamicReticleHandle& warmupTarget,
                                           const std::vector<DeliveryPath>& paths)
{
    const mfd::CommandBatch warmup =
        MakeLifecycleBatchOf(MakeLifecycleUpsert(warmupTarget, kBoxTemplate, MakePositionPatch(0.3f)));
    std::vector<mfd::CommandBatch> frames;
    frames.push_back(MakeLifecycleBatchOf(MakeLifecycleUpsert(first, kTrackTemplate, MakeHiddenRecolouredPatch())));
    frames.push_back(MakeLifecycleBatchOf(MakeLifecycleUpsert(second, kTrackTemplate, MakePositionPatch(0.4f))));
    frames.push_back(MakeLifecycleBatchOf(mfd::RemoveDynamicReticleCommand {second}));
    frames.push_back(MakeLifecycleBatchOf(MakeLifecycleUpsert(first, kTrackTemplate, MakeMovePatch())));
    frames.push_back(MakeLifecycleBatch());
    ExpectSequentialStateThroughPaths(warmup, frames, paths);
}
} // namespace

/**
 * @brief F04 (round 5): two names sharing one runtime id on one page are one reticle over the wire,
 * where CommandClient sends the runtime id. Upsert of `a`, upsert of `b`, removal of `b`, then
 * recreation through `a`: the removal stays a barrier between the two upserts of `a`. Every key has
 * one addressing shape (page, name and runtime id; with and without the page id of generated
 * clients). In process, and through clients with and without transport map.
 */
TEST(LatestBatchPublisherTests, TwoNamesSharingOneRuntimeIdKeepTheirLifecycleOrder)
{
    for (const mfd::TransportId pageId : {mfd::TransportId {0U}, kLifecyclePageId})
    {
        SCOPED_TRACE(pageId == 0U ? "page by name" : "page by name and generated id");
        ExpectOrderOfTwoAddressingsOfOneShape(FullLifecycleTarget(pageId, "a", 7U),
                                              FullLifecycleTarget(pageId, "b", 7U),
                                              FullLifecycleTarget(pageId, "warm", 900U),
                                              PathsForPageId(pageId));
    }
}

/**
 * @brief F04 (round 5), the frames of the finding: upsert through `a`, removal through `b`, then
 * recreation through `a`, both names on one runtime id. Over the wire this is one reticle created,
 * removed and created again; in process `b` names no reticle, so only the wire paths apply them.
 */
TEST(LatestBatchPublisherTests, RemovalThroughAnotherNameOfOneRuntimeIdIsABarrierOverTheWire)
{
    for (const mfd::TransportId pageId : {mfd::TransportId {0U}, kLifecyclePageId})
    {
        SCOPED_TRACE(pageId == 0U ? "page by name" : "page by name and generated id");
        std::vector<mfd::CommandBatch> frames;
        frames.push_back(MakeLifecycleBatchOf(
            MakeLifecycleUpsert(FullLifecycleTarget(pageId, "a", 7U), kTrackTemplate, MakeHiddenRecolouredPatch())));
        frames.push_back(MakeLifecycleBatchOf(mfd::RemoveDynamicReticleCommand {FullLifecycleTarget(pageId, "b", 7U)}));
        frames.push_back(MakeLifecycleBatchOf(
            MakeLifecycleUpsert(FullLifecycleTarget(pageId, "a", 7U), kTrackTemplate, MakeMovePatch())));
        frames.push_back(MakeLifecycleBatch());
        std::vector<DeliveryPath> paths {DeliveryPath::MappedWire};
        if (pageId != 0U)
        {
            paths.push_back(DeliveryPath::MaplessWire);
        }
        ExpectSequentialStateThroughPaths(
            MakeLifecycleBatchOf(MakeLifecycleUpsert(FullLifecycleTarget(pageId, "warm", 900U), kBoxTemplate, {})),
            frames,
            paths);
    }
}

/**
 * @brief F04 (round 5): one name with two runtime ids on one page is one reticle in process, where
 * CommandProcessor resolves the name. Upsert through runtime id 5, upsert and removal through
 * runtime id 6, then recreation through runtime id 5: the removal stays a barrier. In process, and
 * through clients with and without transport map.
 */
TEST(LatestBatchPublisherTests, OneNameWithTwoRuntimeIdsKeepsItsLifecycleOrder)
{
    for (const mfd::TransportId pageId : {mfd::TransportId {0U}, kLifecyclePageId})
    {
        SCOPED_TRACE(pageId == 0U ? "page by name" : "page by name and generated id");
        ExpectOrderOfTwoAddressingsOfOneShape(FullLifecycleTarget(pageId, "a", 5U),
                                              FullLifecycleTarget(pageId, "a", 6U),
                                              FullLifecycleTarget(pageId, "warm", 900U),
                                              PathsForPageId(pageId));
    }
}

/**
 * @brief R5-P1-1: a client without transport map resolves the page by generated id alone and never
 * checks the page name, so two addressings that differ only by the page name on one page id are one
 * reticle. Upsert through `Radar`, removal through `Elsewhere` on the same page id and runtime id,
 * recreation through `Radar`: the removal stays a barrier. Both the shape without reticle name and
 * the generated shape (here with two names). In process and with a transport map the page name
 * `Elsewhere` is refused, so only that path applies the frames.
 */
TEST(LatestBatchPublisherTests, PageNamesOfOnePageIdAreOnePageWithoutTransportMap)
{
    const mfd::DynamicReticleHandle shapes[][2] = {
        {{kLifecyclePage, {}, kLifecyclePageId, 7U}, {"Elsewhere", {}, kLifecyclePageId, 7U}},
        {{kLifecyclePage, "a", kLifecyclePageId, 7U}, {"Elsewhere", "b", kLifecyclePageId, 7U}}};
    for (const auto& addressings : shapes)
    {
        SCOPED_TRACE(addressings[0].reticleId.empty() ? "page and runtime id" : "page, name and runtime id");
        const mfd::DynamicReticleHandle& radar = addressings[0];
        const mfd::DynamicReticleHandle& elsewhere = addressings[1];
        mfd::DynamicReticleHandle warm = radar;
        warm.runtimeReticleId = 900U;
        if (!warm.reticleId.empty())
        {
            warm.reticleId = "warm";
        }
        std::vector<mfd::CommandBatch> frames;
        frames.push_back(MakeLifecycleBatchOf(MakeLifecycleUpsert(radar, kTrackTemplate, MakeHiddenRecolouredPatch())));
        frames.push_back(MakeLifecycleBatchOf(mfd::RemoveDynamicReticleCommand {elsewhere}));
        frames.push_back(MakeLifecycleBatchOf(MakeLifecycleUpsert(radar, kTrackTemplate, MakeMovePatch())));
        frames.push_back(MakeLifecycleBatch());
        ExpectSequentialStateThroughPaths(MakeLifecycleBatchOf(MakeLifecycleUpsert(warm, kBoxTemplate, {})),
                                          frames,
                                          {DeliveryPath::MaplessWire});
    }
}

/**
 * @brief R5 (review): in process, a name that spells the alias of a runtime id (in any letter case)
 * is the reticle of that runtime id. Upsert through runtime id 7, removal through the name
 * `__runtime_dynamic_7` or ` __RUNTIME_DYNAMIC_7`, recreation through runtime id 7: the removal stays
 * a barrier. Over the wire the name derives another runtime id, so only the in-process path applies
 * the frames. The alias spelling is CommandProcessor's own (`mfd/control/internal/DynamicReticleAlias.h`).
 */
TEST(LatestBatchPublisherTests, RemovalThroughTheAliasNameOfARuntimeIdIsABarrierInProcess)
{
    for (const char* aliasName : {"__runtime_dynamic_7", " __RUNTIME_DYNAMIC_7"})
    {
        SCOPED_TRACE(aliasName);
        const mfd::DynamicReticleHandle byRuntimeId = GeneratedLifecycleTarget(7U);
        std::vector<mfd::CommandBatch> frames;
        frames.push_back(MakeLifecycleBatchOf(MakeLifecycleUpsert(byRuntimeId, kTrackTemplate, MakeHiddenRecolouredPatch())));
        frames.push_back(MakeLifecycleBatchOf(mfd::RemoveDynamicReticleCommand {NamedLifecycleTarget(aliasName)}));
        frames.push_back(MakeLifecycleBatchOf(MakeLifecycleUpsert(byRuntimeId, kTrackTemplate, MakeMovePatch())));
        frames.push_back(MakeLifecycleBatch());
        ExpectSequentialStateThroughPaths(
            MakeLifecycleBatchOf(MakeLifecycleUpsert(GeneratedLifecycleTarget(900U), kBoxTemplate, {})),
            frames,
            {DeliveryPath::InProcess});
    }
}

/**
 * @brief R5 (review): two names whose 63-bit wire ids collide (found by a cycle search) are one
 * reticle over the wire: CommandClient derives the same runtime id for both. Upsert through one,
 * removal through the other, recreation through the first: the removal stays a barrier. In process
 * the second name names no reticle, so only the wire paths apply the frames.
 */
TEST(LatestBatchPublisherTests, NamesSharingAWireIdKeepTheirLifecycleOrderOverTheWire)
{
    for (const mfd::TransportId pageId : {mfd::TransportId {0U}, kLifecyclePageId})
    {
        SCOPED_TRACE(pageId == 0U ? "page by name" : "page by name and generated id");
        const mfd::DynamicReticleHandle first {kLifecyclePage, "n20xfmy3jga5a", pageId, 0U};
        const mfd::DynamicReticleHandle second {kLifecyclePage, "igzjejqelsn0c", pageId, 0U};
        ASSERT_EQ(WireRuntimeIdOf(NamedLifecycleTarget(first.reticleId)), WireRuntimeIdOf(NamedLifecycleTarget(second.reticleId)));
        std::vector<mfd::CommandBatch> frames;
        frames.push_back(MakeLifecycleBatchOf(MakeLifecycleUpsert(first, kTrackTemplate, MakeHiddenRecolouredPatch())));
        frames.push_back(MakeLifecycleBatchOf(mfd::RemoveDynamicReticleCommand {second}));
        frames.push_back(MakeLifecycleBatchOf(MakeLifecycleUpsert(first, kTrackTemplate, MakeMovePatch())));
        frames.push_back(MakeLifecycleBatch());
        std::vector<DeliveryPath> paths {DeliveryPath::MappedWire};
        if (pageId != 0U)
        {
            paths.push_back(DeliveryPath::MaplessWire);
        }
        const mfd::DynamicReticleHandle warm {kLifecyclePage, "warm", pageId, 0U};
        ExpectSequentialStateThroughPaths(MakeLifecycleBatchOf(MakeLifecycleUpsert(warm, kBoxTemplate, {})), frames, paths);
    }
}

/**
 * @brief R5 (verification): through a mapped client, a name on a page given by id only (no page name
 * in the waiting frames) gets the wire id derived from the page name of the map. Two colliding names,
 * one on the page by id only and one on the page by name only, are one reticle. Created through one
 * spelling, removed through the other, created again: the removal stays a barrier, and the merged
 * batch is never refused. The same two names both on the page by id only are a documented residual:
 * without the map, the publisher cannot know the page name they collide under, so it does not
 * group them (see the handbook, "Generated API").
 */
TEST(LatestBatchPublisherTests, NamesCollidingUnderTheMapPageNameKeepTheirLifecycleOrder)
{
    const mfd::DynamicReticleHandle byPageId {"", "n20xfmy3jga5a", kLifecyclePageId, 0U};
    const mfd::DynamicReticleHandle byPageName {kLifecyclePage, "igzjejqelsn0c", 0U, 0U};
    const std::pair<mfd::DynamicReticleHandle, mfd::DynamicReticleHandle> spellings[] = {{byPageId, byPageName},
                                                                                         {byPageName, byPageId}};
    for (const auto& [created, removed] : spellings)
    {
        SCOPED_TRACE(created.pageId == 0U ? "created by page name" : "created by page id");
        std::vector<mfd::CommandBatch> frames;
        frames.push_back(MakeLifecycleBatchOf(MakeLifecycleUpsert(created, kTrackTemplate, MakeHiddenRecolouredPatch())));
        frames.push_back(MakeLifecycleBatchOf(mfd::RemoveDynamicReticleCommand {removed}));
        frames.push_back(MakeLifecycleBatchOf(MakeLifecycleUpsert(created, kTrackTemplate, MakeMovePatch())));
        frames.push_back(MakeLifecycleBatch());
        const mfd::DynamicReticleHandle warm {"", "warm", kLifecyclePageId, 0U};
        ExpectSequentialStateThroughPaths(MakeLifecycleBatchOf(MakeLifecycleUpsert(warm, kBoxTemplate, {})),
                                          frames,
                                          {DeliveryPath::MappedWire});
    }

    // Both names on the page given by id only: detected when a waiting frame gives the page name
    // `Radar` (here through another reticle; the held warmup is no waiting frame).
    const mfd::DynamicReticleHandle otherByPageId {"", "igzjejqelsn0c", kLifecyclePageId, 0U};
    std::vector<mfd::CommandBatch> frames;
    frames.push_back(MakeLifecycleBatchOf(MakeLifecycleUpsert(NamedLifecycleTarget("x"), kBoxTemplate, {})));
    frames.push_back(MakeLifecycleBatchOf(MakeLifecycleUpsert(byPageId, kTrackTemplate, MakeHiddenRecolouredPatch())));
    frames.push_back(MakeLifecycleBatchOf(mfd::RemoveDynamicReticleCommand {otherByPageId}));
    frames.push_back(MakeLifecycleBatchOf(MakeLifecycleUpsert(byPageId, kTrackTemplate, MakeMovePatch())));
    frames.push_back(MakeLifecycleBatch());
    ExpectSequentialStateThroughPaths(
        MakeLifecycleBatchOf(MakeLifecycleUpsert(NamedLifecycleTarget("warm"), kBoxTemplate, {})), frames, {DeliveryPath::MappedWire});
}

namespace
{
/**
 * @brief One frame moving one reticle on each of @p pageNames pages given by name only, and
 * @p idOnlyNames reticles on the lifecycle page given by generated id only.
 */
mfd::CommandBatch MakePagesByNameAndByIdFrame(const std::size_t pageNames, const std::size_t idOnlyNames, const std::size_t frame)
{
    mfd::CommandBatch batch = MakeLifecycleBatch();
    const float x = 0.001f * static_cast<float>(frame);
    for (std::size_t page = 0U; page < pageNames; ++page)
    {
        const mfd::DynamicReticleHandle target {"page" + std::to_string(page), "k" + std::to_string(page), 0U, 0U};
        batch.commands.push_back(MakeLifecycleUpsert(target, kTrackTemplate, MakePositionPatch(x)));
    }
    for (std::size_t name = 0U; name < idOnlyNames; ++name)
    {
        const mfd::DynamicReticleHandle target {"", "u" + std::to_string(name), kLifecyclePageId, 0U};
        batch.commands.push_back(MakeLifecycleUpsert(target, kTrackTemplate, MakePositionPatch(x)));
    }
    return batch;
}
} // namespace

/**
 * @brief R5-V-B: names on a page given by id only (no page name in the waiting frames) are compared
 * under each page name the frames give, within a budget linear in the reticles that real layouts stay
 * far below. 10 pages by name and 50 names by page id, 40 frames behind a held send: every reticle
 * still folds, the waiting frame stays one frame. Past the budget (not reached here) such reticles
 * keep their submission order and the waiting frame grows until the cap (handbook, "Generated API").
 */
TEST(LatestBatchPublisherTests, NamesOnPagesByIdOnlyStillFoldBesideManyPagesByName)
{
    for (const std::size_t pageNames : {2U, 10U, 60U})
    {
        SCOPED_TRACE(std::to_string(pageNames) + " page names");
        std::vector<mfd::CommandBatch> frames;
        for (std::size_t frame = 1U; frame <= 40U; ++frame)
        {
            frames.push_back(MakePagesByNameAndByIdFrame(pageNames, 50U, frame));
        }
        const std::vector<mfd::CommandBatch> offered =
            PublishBehindAHeldSend(MakePagesByNameAndByIdFrame(pageNames, 50U, 0U), frames);
        EXPECT_LE(CountUnitsAfterTheFirstBatch(offered), pageNames + 50U) << "the waiting frame grew with the frames";
    }
}

namespace
{
/**
 * @brief Draws lifecycle frames over the addressings of F04: names sharing a runtime id, one name on
 * two runtime ids, a name spelling the alias of a runtime id, runtime ids and names alone, on pages
 * spelled by name, by id, by both, and by a page name that disagrees with the id. One value per draw
 * from the raw `std::mt19937` output: the same frames on every compiler (R4V4-05).
 */
class SharedIdentityFrameDraw
{
public:
    explicit SharedIdentityFrameDraw(const std::uint32_t seed) : generator_(seed) {}

    std::size_t Next(const std::size_t bound) { return static_cast<std::size_t>(generator_() % bound); }

    mfd::CommandBatch Frame()
    {
        mfd::CommandBatch frame = MakeLifecycleBatch();
        const std::size_t commandCount = 1U + Next(2U);
        for (std::size_t command = 0U; command < commandCount; ++command)
        {
            frame.commands.push_back(Command());
        }
        return frame;
    }

private:
    struct PageSpelling
    {
        const char* page;
        mfd::TransportId pageId;
    };
    struct Reticle
    {
        const char* name;
        mfd::RuntimeDynamicId runtimeReticleId;
    };

    mfd::UserCommand Command()
    {
        static const PageSpelling kPages[] = {
            {kLifecyclePage, 0U}, {kLifecyclePage, kLifecyclePageId}, {"", kLifecyclePageId}, {" radar ", kLifecyclePageId},
            {"Elsewhere", kLifecyclePageId}};
        static const Reticle kReticles[] = {
            {"a", 7U}, {"b", 7U}, {"a", 8U}, {"c", 9U}, {"__runtime_dynamic_9", 10U}, {"", 9U}, {"d", 0U}, {"A", 7U}};
        const PageSpelling page = kPages[Next(std::size(kPages))];
        const std::size_t kind = Next(5U);
        if (kind == 4U)
        {
            mfd::UpsertDynamicReticlesCommand bulk = MakeLifecycleBulkUpsert(kTrackTemplate);
            bulk.page = page.page;
            bulk.pageId = page.pageId;
            for (std::size_t entry = 0U; entry < 2U; ++entry)
            {
                const Reticle reticle = kReticles[Next(std::size(kReticles))];
                bulk.reticles.push_back(mfd::DynamicReticleState {reticle.name, reticle.runtimeReticleId, Patch()});
            }
            return bulk;
        }
        const Reticle reticle = kReticles[Next(std::size(kReticles))];
        const mfd::DynamicReticleHandle target {page.page, reticle.name, page.pageId, reticle.runtimeReticleId};
        if (kind == 3U)
        {
            return mfd::RemoveDynamicReticleCommand {target};
        }
        return MakeLifecycleUpsert(target, kTrackTemplate, Patch());
    }

    mfd::ReticlePatch Patch()
    {
        mfd::ReticlePatch patch;
        const std::size_t step = Next(20U);
        patch.position = mfd::Vec2 {0.01f * static_cast<float>(step), 0.0f};
        if (Next(4U) == 0U)
        {
            patch.visible = false;
        }
        return patch;
    }

    std::mt19937 generator_;
};
} // namespace

/**
 * @brief R5 (review), property: random lifecycle frames over the addressings of F04 and R5-P1-1,
 * bulks included. For each path (in process, client with map, client without map), the frames that
 * path accepts one by one are published behind a held send, and the delivered batches end in the
 * state of one-by-one execution on that path. Fixed seed and sizes.
 */
TEST(LatestBatchPublisherTests, SharedIdentitiesKeepTheLifecycleOrderOnEveryPath)
{
    SharedIdentityFrameDraw draw(20261216U);
    const mfd::CommandBatch warmup =
        MakeLifecycleBatchOf(MakeLifecycleUpsert(FullLifecycleTarget(kLifecyclePageId, "warm", 900U), kBoxTemplate, {}));
    std::size_t acceptedFrames = 0U;
    for (std::size_t caseIndex = 0U; caseIndex < 40U && !testing::Test::HasFailure(); ++caseIndex)
    {
        std::vector<mfd::CommandBatch> drawn;
        for (std::size_t frame = 0U; frame < 14U; ++frame)
        {
            drawn.push_back(draw.Frame());
        }
        for (const DeliveryPath path : {DeliveryPath::InProcess, DeliveryPath::MappedWire, DeliveryPath::MaplessWire})
        {
            SCOPED_TRACE("case " + std::to_string(caseIndex) + ", " + DeliveryPathName(path));
            LifecycleRuntime sequential;
            ASSERT_TRUE(ApplyThroughPath(sequential, warmup, path));
            std::vector<mfd::CommandBatch> accepted;
            for (const mfd::CommandBatch& frame : drawn)
            {
                if (ApplyThroughPath(sequential, frame, path))
                {
                    accepted.push_back(frame);
                }
            }
            acceptedFrames += accepted.size();
            LifecycleRuntime coalesced;
            for (const mfd::CommandBatch& batch : PublishBehindAHeldSend(warmup, accepted))
            {
                EXPECT_TRUE(ApplyThroughPath(coalesced, batch, path)) << "a delivered batch was refused: " << coalesced.LastError();
            }
            EXPECT_EQ(coalesced.DynamicReticles(), sequential.DynamicReticles());
        }
    }
    // Each path must accept enough frames for the property to mean something.
    EXPECT_GT(acceptedFrames, 600U);
}

/**
 * @brief V2-02: one addressing; the first upsert names its template only, the next ones also give
 * its generated id; the label is written by name, by generated id, then by name. The generated-id
 * write never lands in an upsert whose template has no generated id.
 */
TEST(LatestBatchPublisherTests, FirstUpsertNamingItsTemplateOnlyReceivesNoGeneratedIdWrite)
{
    const mfd::DynamicReticleHandle trk = NamedLifecycleTarget("trk");
    mfd::UpsertDynamicReticleCommand first = MakeLifecycleUpsert(trk, kTrackTemplate, MakeLabelPatch(0.1f, "label", 0U, "A"));
    first.templateTransportId = 0U;
    std::vector<mfd::CommandBatch> frames;
    frames.push_back(MakeLifecycleBatchOf(first));
    frames.push_back(MakeLifecycleBatchOf(MakeLifecycleUpsert(trk, kTrackTemplate, MakeLabelPatch(0.2f, nullptr, kTrackTemplate.labelId, "B"))));
    frames.push_back(MakeLifecycleBatchOf(mfd::RemoveDynamicReticleCommand {NamedLifecycleTarget("gone")}));
    frames.push_back(MakeLifecycleBatchOf(MakeLifecycleUpsert(trk, kTrackTemplate, MakeLabelPatch(0.3f, "label", 0U, "C"))));
    frames.push_back(MakeLifecycleBatch());
    ExpectSequentialStateInProcessAndOverTheWire(
        MakeLifecycleBatchOf(MakeLifecycleUpsert(NamedLifecycleTarget("gone"), kBoxTemplate, MakePositionPatch(0.3f))), frames);
}

/**
 * @brief V2-03: page views of one page through every spelling (letter case, generated id, both)
 * and of a second page, several per frame. A page view is a complete state: the latest per page
 * spelling is kept, so the unsent batch does not grow with the frames, and the view written last
 * wins.
 */
TEST(LatestBatchPublisherTests, PageViewsKeepTheLatestViewPerSpellingWithoutGrowing)
{
    const std::pair<const char*, mfd::TransportId> spellings[] = {
        {"Radar", 0U}, {"RADAR", 0U}, {"", kLifecyclePageId}, {" radar ", kLifecyclePageId}, {"Map", 0U}, {"", kMapPageId}};
    std::size_t fewFramesUnits = 0U;
    // The last frame writes two spellings of `Radar`: by name and by generated id.
    for (const std::size_t frameCount : {62U, 602U})
    {
        SCOPED_TRACE(std::to_string(frameCount) + " frames");
        std::vector<mfd::CommandBatch> frames;
        for (std::size_t index = 0U; index < frameCount; ++index)
        {
            // A spelling, the next one, then the first again: two spellings of one page in one frame.
            mfd::CommandBatch frame = MakeLifecycleBatch();
            for (const std::size_t offset : {0U, 1U, 0U})
            {
                const auto& [page, pageId] = spellings[(index + offset) % std::size(spellings)];
                mfd::SetPageViewCommand view;
                view.page = page;
                view.pageId = pageId;
                view.view.zoom = 1.0f + 0.01f * static_cast<float>(frame.commands.size() + 3U * index);
                frame.commands.emplace_back(view);
            }
            frames.push_back(std::move(frame));
        }
        frames.push_back(MakeLifecycleBatch());
        const std::size_t units = ExpectFuzzSceneStateBehindAHeldSend(frames);
        // The latest view of each of the four page keys (name or id, per page).
        EXPECT_LE(units, 4U);
        fewFramesUnits = fewFramesUnits == 0U ? units : fewFramesUnits;
        EXPECT_EQ(units, fewFramesUnits) << "the unsent batch grew with the frames";
    }
}

/**
 * @brief V2-03: two strobes of one page selected in turn at every frame, with updates of the
 * current strobe in between, one addressing. Updates fold per strobe: the unsent batch does not
 * grow with the frames, and every strobe and the current selection end as with one-by-one
 * execution.
 */
TEST(LatestBatchPublisherTests, StrobeSelectionsOfOnePageFoldPerStrobeWithoutGrowing)
{
    std::size_t fewFramesUnits = 0U;
    // An odd count: the strobe selected last is not the one created last in the unsent batch.
    for (const std::size_t frameCount : {61U, 601U})
    {
        SCOPED_TRACE(std::to_string(frameCount) + " frames");
        std::vector<mfd::CommandBatch> frames;
        mfd::UpdateStrobeCommand leading;
        leading.page = kLifecyclePage;
        leading.position = mfd::Vec2 {0.05f, 0.05f};
        frames.push_back(MakeLifecycleBatchOf(leading));
        for (std::size_t index = 0U; index < frameCount; ++index)
        {
            mfd::CommandBatch frame = MakeLifecycleBatch();
            mfd::UpdateStrobeCommand selection;
            selection.page = kLifecyclePage;
            selection.strobe = index % 2U == 0U ? "S1" : "s2";
            selection.active = index % 3U != 0U;
            frame.commands.emplace_back(selection);
            mfd::UpdateStrobeCommand current;
            current.page = kLifecyclePage;
            current.position = mfd::Vec2 {0.001f * static_cast<float>(index), 0.0f};
            frame.commands.emplace_back(current);
            mfd::UpdateStrobeCommand otherPage;
            otherPage.page = kMapPage;
            otherPage.active = index % 2U == 0U;
            frame.commands.emplace_back(otherPage);
            frames.push_back(std::move(frame));
        }
        frames.push_back(MakeLifecycleBatch());
        const std::size_t units = ExpectFuzzSceneStateBehindAHeldSend(frames);
        // Leading update of the current strobe, one entry per strobe, one for the other page.
        EXPECT_LE(units, 4U);
        fewFramesUnits = fewFramesUnits == 0U ? units : fewFramesUnits;
        EXPECT_EQ(units, fewFramesUnits) << "the unsent batch grew with the frames";
    }
}

/**
 * @brief Strobe updates whose page spellings the publisher cannot prove distinct (by name and by
 * generated id) or whose strobe spellings mix name and generated id keep their order.
 */
TEST(LatestBatchPublisherTests, StrobeUpdatesThroughUnprovableSpellingsKeepTheirOrder)
{
    std::vector<mfd::CommandBatch> frames;
    for (std::size_t index = 0U; index < 40U; ++index)
    {
        mfd::UpdateStrobeCommand update;
        switch (index % 4U)
        {
        case 0U:
            update.page = kLifecyclePage;
            update.strobe = "S1";
            break;
        case 1U:
            update.pageId = kLifecyclePageId;
            update.strobeId = 72U;
            break;
        case 2U:
            update.page = "RADAR";
            update.strobeId = 71U;
            break;
        default:
            update.pageId = kLifecyclePageId;
            break;
        }
        update.active = index % 3U != 0U;
        update.position = mfd::Vec2 {0.01f * static_cast<float>(index), 0.0f};
        frames.push_back(MakeLifecycleBatchOf(update));
    }
    ExpectFuzzSceneStateBehindAHeldSend(frames);
}

/**
 * @brief Strobe updates of one page spelled in two letter cases, and with and without its
 * generated id, while another page is spelled by id only: the value written last wins.
 */
TEST(LatestBatchPublisherTests, StrobeUpdatesThroughPageLetterCasesKeepTheLatestValue)
{
    std::vector<mfd::CommandBatch> frames;
    frames.push_back(MakeStrobeS1Batch("", kMapPageId, true, std::nullopt));
    frames.push_back(MakeStrobeS1Batch("Radar", kLifecyclePageId, std::nullopt, 0.02f));
    frames.push_back(MakeStrobeS1Batch("RADAR", 0U, std::nullopt, 0.37f));
    frames.push_back(MakeStrobeS1Batch("Radar", 0U, false, std::nullopt));
    frames.push_back(MakeLifecycleBatch());
    ExpectFuzzSceneStateBehindAHeldSend(frames);
}

/**
 * @brief V2-03: static and container updates that address no target: the runtime refuses a batch
 * holding one, whatever their number, so only the newest is kept.
 */
TEST(LatestBatchPublisherTests, UpdatesAddressingNoTargetKeepOnlyTheNewest)
{
    std::size_t fewFramesUnits = 0U;
    for (const std::size_t frameCount : {60U, 600U})
    {
        std::vector<mfd::CommandBatch> frames;
        for (std::size_t index = 0U; index < frameCount; ++index)
        {
            mfd::CommandBatch frame = MakeLifecycleBatch();
            frame.commands.emplace_back(mfd::UpdateReticleCommand {mfd::StaticReticleHandle {kLifecyclePage, {}, 0U, 0U},
                                                                   MakePositionPatch(0.001f * static_cast<float>(index))});
            mfd::api1::UpdateContainerCommand container;
            container.target = mfd::api1::ContainerHandle {kLifecyclePage, {}, 0U, 0U};
            container.patch.visible = index % 2U == 0U;
            frame.commands.emplace_back(container);
            frames.push_back(std::move(frame));
        }
        const std::vector<mfd::CommandBatch> offered = PublishBehindAHeldSend(MakeLifecycleBatch(), frames);
        const std::size_t units = CountUnitsAfterTheFirstBatch(offered);
        EXPECT_LE(units, 2U + 2U) << frameCount << " frames";
        fewFramesUnits = fewFramesUnits == 0U ? units : fewFramesUnits;
        EXPECT_EQ(units, fewFramesUnits) << "the unsent batch grew with the frames";
        ASSERT_FALSE(offered.empty());
        const std::vector<mfd::UpdateReticleCommand> updates = ListCommands<mfd::UpdateReticleCommand>(offered.back());
        ASSERT_FALSE(updates.empty());
        ASSERT_TRUE(updates.back().patch.position.has_value());
        EXPECT_FLOAT_EQ(updates.back().patch.position->x, 0.001f * static_cast<float>(frameCount - 1U));
    }
}

/**
 * @brief Static reticle and container updates through every spelling of one target (letter case,
 * generated ids, a page by name and the target by id, and the reverse) keep the value written
 * last: spellings the publisher cannot prove equal are never folded across each other.
 */
TEST(LatestBatchPublisherTests, StaticAndContainerUpdatesThroughUnprovableSpellingsKeepTheLatestValue)
{
    const mfd::StaticReticleHandle statics[] = {
        {kLifecyclePage, "box0", 0U, 0U}, {"RADAR", "BOX0", 0U, 0U}, {{}, {}, kLifecyclePageId, 20U},
        {kLifecyclePage, {}, 0U, 20U},     {" radar ", "Box0", kLifecyclePageId, 0U}};
    const mfd::api1::ContainerHandle containers[] = {
        {kLifecyclePage, "panel", 0U, 0U}, {" RADAR ", "panel", kLifecyclePageId, 0U}, {{}, {}, kLifecyclePageId, 91U}, {kLifecyclePage, {}, 0U, 91U}};
    std::vector<mfd::CommandBatch> frames;
    for (std::size_t index = 0U; index < 60U; ++index)
    {
        mfd::CommandBatch frame = MakeLifecycleBatch();
        mfd::ReticlePatch patch = MakePositionPatch(0.01f * static_cast<float>(index));
        if (index % 3U == 0U)
        {
            patch.color = mfd::ColorRgba {static_cast<std::uint8_t>(index), 0, 0, 255};
        }
        if (index % 4U == 1U)
        {
            patch.visible = index % 8U == 1U;
        }
        frame.commands.emplace_back(mfd::UpdateReticleCommand {statics[index % std::size(statics)], patch});
        mfd::api1::UpdateContainerCommand container;
        container.target = containers[index % std::size(containers)];
        if (index % 2U == 0U)
        {
            container.patch.visible = index % 4U == 0U;
        }
        else
        {
            container.patch.enabled = index % 3U == 0U;
        }
        frame.commands.emplace_back(container);
        frames.push_back(std::move(frame));
    }
    ExpectFuzzSceneStateBehindAHeldSend(frames);
}

/**
 * @brief A container addressed by generated id, its page spelled by name in one update and by id
 * in the next: two keys the publisher cannot prove distinct, so a frame writing A, B, then A again
 * is not folded into A then B.
 */
TEST(LatestBatchPublisherTests, ContainerUpdatesThroughPageNameAndIdKeepTheirOrder)
{
    const mfd::api1::ContainerHandle byPageName {kLifecyclePage, {}, 0U, 91U};
    const mfd::api1::ContainerHandle byPageId {{}, {}, kLifecyclePageId, 91U};
    mfd::CommandBatch frame = MakeLifecycleBatch();
    for (const bool first : {true, false, true})
    {
        mfd::api1::UpdateContainerCommand update;
        update.target = first ? byPageName : byPageId;
        update.patch.visible = !first;
        frame.commands.emplace_back(update);
    }
    ExpectFuzzSceneStateBehindAHeldSend({frame, MakeLifecycleBatch()});
}

namespace
{
/** @brief One command of every kind, each naming a target of its own (ordinal @p ordinal). */
struct CapKind
{
    const char* name;
    mfd::UserCommand (*make)(std::size_t ordinal);
};

mfd::UserCommand MakeCapStaticUpdate(const std::size_t ordinal)
{
    return mfd::UpdateReticleCommand {mfd::StaticReticleHandle {"HUD", "k" + std::to_string(ordinal)}, MakePositionPatch(0.5f)};
}

mfd::UserCommand MakeCapDynamicUpsert(const std::size_t ordinal)
{
    return MakeLifecycleUpsert(NamedLifecycleTarget("k" + std::to_string(ordinal)), kTrackTemplate, MakePositionPatch(0.5f));
}

mfd::UserCommand MakeCapBulkUpsert(const std::size_t ordinal)
{
    mfd::UpsertDynamicReticlesCommand bulk = MakeLifecycleBulkUpsert(kTrackTemplate);
    bulk.reticles.push_back(mfd::DynamicReticleState {"k" + std::to_string(ordinal), 0U, MakePositionPatch(0.5f)});
    return bulk;
}

mfd::UserCommand MakeCapRemoval(const std::size_t ordinal)
{
    return mfd::RemoveDynamicReticleCommand {NamedLifecycleTarget("k" + std::to_string(ordinal))};
}

mfd::UserCommand MakeCapSetVisibility(const std::size_t ordinal)
{
    mfd::SetDynamicReticleSetVisibilityCommand command;
    command.page = "P" + std::to_string(ordinal);
    command.templateId = kTrackTemplate.name;
    command.visible = false;
    return command;
}

mfd::UserCommand MakeCapMagnet(const std::size_t ordinal)
{
    mfd::SetDynamicReticleSetStrobeMagnetEnabledCommand command;
    command.page = "P" + std::to_string(ordinal);
    command.templateId = kTrackTemplate.name;
    command.enabled = true;
    return command;
}

mfd::UserCommand MakeCapActivation(const std::size_t ordinal)
{
    return mfd::ActivatePageCommand {"P" + std::to_string(ordinal)};
}

mfd::UserCommand MakeCapPageView(const std::size_t ordinal)
{
    mfd::SetPageViewCommand command;
    command.page = "P" + std::to_string(ordinal);
    command.view.zoom = 2.0f;
    return command;
}

mfd::UserCommand MakeCapWindowDisplay(const std::size_t)
{
    mfd::UpdateWindowDisplayCommand command;
    command.patch.brightness = 0.5f;
    return command;
}

mfd::UserCommand MakeCapStrobe(const std::size_t ordinal)
{
    mfd::UpdateStrobeCommand command;
    command.page = "P" + std::to_string(ordinal);
    command.active = true;
    return command;
}

mfd::UserCommand MakeCapContainer(const std::size_t ordinal)
{
    mfd::api1::UpdateContainerCommand command;
    command.target = mfd::api1::ContainerHandle {"HUD", "k" + std::to_string(ordinal)};
    command.patch.visible = false;
    return command;
}

mfd::UserCommand MakeCapWidget(const std::size_t ordinal)
{
    mfd::api1::UpdateWidgetCommand command;
    command.target = {"nav", "k" + std::to_string(ordinal)};
    command.patch.checked = true;
    return command;
}

constexpr CapKind kCapKinds[] = {
    {"static reticle update", MakeCapStaticUpdate}, {"dynamic upsert", MakeCapDynamicUpsert},
    {"bulk dynamic upsert", MakeCapBulkUpsert},     {"dynamic removal", MakeCapRemoval},
    {"set visibility", MakeCapSetVisibility},       {"set strobe magnet", MakeCapMagnet},
    {"page activation", MakeCapActivation},         {"page view", MakeCapPageView},
    {"window display", MakeCapWindowDisplay},       {"strobe update", MakeCapStrobe},
    {"container update", MakeCapContainer},         {"widget update", MakeCapWidget}};

/** @brief A view of page @p page: one work unit that no other page's view folds into. */
mfd::SetPageViewCommand MakeFillerView(std::string page)
{
    mfd::SetPageViewCommand view;
    view.page = std::move(page);
    view.view.zoom = 2.0f;
    return view;
}

/**
 * @brief Views of pages `f<first>` .. `f<first + count - 1>`, one work unit each. Page views of
 * distinct pages never fold, and they are the cheapest command to merge, so the tests that fill
 * the unsent batch to the cap stay fast in Debug builds.
 */
mfd::CommandBatch MakeFillerBatch(const std::uint32_t sequence, const std::size_t first, const std::size_t count)
{
    mfd::CommandBatch batch = MakeBatch(sequence);
    batch.commands.reserve(count);
    for (std::size_t ordinal = first; ordinal < first + count; ++ordinal)
    {
        batch.commands.emplace_back(MakeFillerView("f" + std::to_string(ordinal)));
    }
    return batch;
}

/** @brief The warm-up of the cap tests: a view of page `w`, which the filler never folds. */
mfd::CommandBatch MakeWarmupView(const std::uint32_t sequence)
{
    return MakeBatchOf(sequence, MakeFillerView("w"));
}

/** @brief Pages of the page views of @p batch, in command order. */
std::vector<std::string> PageViewNames(const mfd::CommandBatch& batch)
{
    std::vector<std::string> names;
    for (const mfd::SetPageViewCommand& view : ListCommands<mfd::SetPageViewCommand>(batch))
    {
        names.push_back(view.page);
    }
    return names;
}

/** @brief Page view pages of every batch offered from attempt @p firstAttempt on, in order. */
std::vector<std::string> FillerNamesSentFrom(ScriptedTransport& transport, const std::size_t firstAttempt)
{
    const std::vector<mfd::CommandBatch> attempts = transport.Attempts();
    std::vector<std::string> names;
    for (std::size_t attempt = firstAttempt; attempt < attempts.size(); ++attempt)
    {
        EXPECT_LE(mfd::detail::EstimateCommandWorkUnits(attempts[attempt]), mfd::detail::kMaxAtomicCommandWorkUnits);
        const std::vector<std::string> batchNames = PageViewNames(attempts[attempt]);
        names.insert(names.end(), batchNames.begin(), batchNames.end());
    }
    return names;
}

/** @brief `w`, then `f0` .. `f<count - 1>`: the pages of the warm-up and of the filler. */
std::vector<std::string> ExpectedFillerNames(const std::size_t count)
{
    std::vector<std::string> names {"w"};
    for (std::size_t ordinal = 0U; ordinal < count; ++ordinal)
    {
        names.push_back("f" + std::to_string(ordinal));
    }
    return names;
}

/**
 * @brief Command kind as the cap test compares it: a pending bulk upsert is sent as single upserts
 * (the merge flattens it per reticle), so both count as one kind.
 */
std::size_t CapKindIndex(const mfd::UserCommand& command)
{
    if (std::holds_alternative<mfd::UpsertDynamicReticlesCommand>(command))
    {
        return mfd::UserCommand {mfd::UpsertDynamicReticleCommand {}}.index();
    }
    return command.index();
}

// Attempts needed to deliver a full unsent batch, 512 work units at a time.
constexpr std::size_t kFullCapDrainAttempts = kUnsentWorkUnitLimit / mfd::detail::kMaxAtomicCommandWorkUnits;
} // namespace

/**
 * @brief The cap, for every command kind. One batch fills the unsent batch to exactly the cap; its
 * first part is sent and fails, and the worker waits for a submission. A command of each kind,
 * which the full unsent batch cannot absorb, is refused with an explicit error: nothing of it is
 * kept and the unsent batch is untouched. The first refusal wakes the blocked retry once (held
 * until every kind is checked; the refusals made meanwhile wake nothing more). The recovered
 * transport delivers the whole unsent batch, in order, and the refused commands are then accepted.
 */
TEST(LatestBatchPublisherTests, UnsentBatchCapRefusesEveryCommandKindAndKeepsTheUnsentBatch)
{
    ScriptedTransport transport({SendStep {SendHold::UntilReleased, false}, SendStep {SendHold::UntilReleased, true}}, true);
    mfd::client::LatestBatchPublisher publisher(
        [&transport](const mfd::CommandBatch& batch) { return transport.Send(batch); }, ScriptedTransportError);
    transport.ArmRunawayGuard(publisher, 1U + kFullCapDrainAttempts + std::size(kCapKinds) + kRunawayAttemptLimit);
    mfd::CommandBatch full = MakeFillerBatch(1U, 0U, kUnsentWorkUnitLimit - 1U);
    full.commands.insert(full.commands.begin(), MakeWarmupView(1U).commands.front());
    ASSERT_TRUE(publisher.SubmitLatest(std::move(full)));
    ASSERT_TRUE(transport.WaitUntilEntered(0U));
    transport.Release(0U);
    publisher.Flush();
    ASSERT_EQ(transport.Attempts().size(), 1U) << "a failed send retried without a submission";

    // The transport has recovered. The first refusal wakes the blocked retry, held until checked.
    bool firstRefusal = true;
    for (const CapKind& kind : kCapKinds)
    {
        SCOPED_TRACE(kind.name);
        EXPECT_FALSE(publisher.SubmitLatest(MakeBatchOf(2U, kind.make(1U))));
        if (firstRefusal)
        {
            ASSERT_TRUE(transport.WaitUntilEntered(1U));
            firstRefusal = false;
        }
        EXPECT_NE(publisher.LastError().find("Unsent batch is full"), std::string::npos) << publisher.LastError();
        EXPECT_EQ(transport.Attempts().size(), 2U) << "a refusal made while a send is in flight woke another";
    }
    transport.Release(1U);
    publisher.Flush();

    // The whole unsent batch is delivered, in order, without any refused command.
    ASSERT_EQ(transport.Attempts().size(), 1U + kFullCapDrainAttempts);
    EXPECT_EQ(FillerNamesSentFrom(transport, 1U), ExpectedFillerNames(kUnsentWorkUnitLimit - 1U));
    for (const mfd::CommandBatch& attempt : transport.Attempts())
    {
        EXPECT_EQ(attempt.commands.size(), PageViewNames(attempt).size()) << "a refused command was sent";
    }
    EXPECT_TRUE(publisher.LastError().empty()) << publisher.LastError();

    // Room again: the caller's retries are accepted and sent (one target per kind, so none folds).
    std::size_t ordinal = 100U;
    for (const CapKind& kind : kCapKinds)
    {
        SCOPED_TRACE(kind.name);
        EXPECT_TRUE(publisher.SubmitLatest(MakeBatchOf(3U, kind.make(ordinal++)))) << publisher.LastError();
    }
    publisher.Flush();
    const std::vector<mfd::CommandBatch> attempts = transport.Attempts();
    std::vector<std::size_t> retriedKinds;
    for (std::size_t attempt = 1U + kFullCapDrainAttempts; attempt < attempts.size(); ++attempt)
    {
        for (const mfd::UserCommand& command : attempts[attempt].commands)
        {
            retriedKinds.push_back(CapKindIndex(command));
        }
    }
    std::vector<std::size_t> submittedKinds;
    for (const CapKind& kind : kCapKinds)
    {
        submittedKinds.push_back(CapKindIndex(kind.make(1U)));
    }
    std::sort(retriedKinds.begin(), retriedKinds.end());
    std::sort(submittedKinds.begin(), submittedKinds.end());
    EXPECT_EQ(retriedKinds, submittedKinds) << "a retried command was lost or sent twice";
}

/**
 * @brief At the cap, a batch the unsent batch absorbs exactly is accepted, and so is a batch that
 * replaces it (a window reset, or another mapping hash), which leaves nothing of what it replaces.
 */
TEST(LatestBatchPublisherTests, AbsorbedOrReplacingBatchesAreAcceptedAtTheCap)
{
    for (const int replacement : {0, 1, 2})
    {
        SCOPED_TRACE(replacement == 0 ? "absorbed update" : (replacement == 1 ? "window reset" : "new mapping hash"));
        HeldFirstSendTransport transport(true);
        mfd::client::LatestBatchPublisher publisher([&transport](const mfd::CommandBatch& batch) { return transport.Send(batch); });
        ASSERT_TRUE(publisher.SubmitLatest(MakeVisibilityBatch(1U, "w", true)));
        ASSERT_TRUE(transport.WaitUntilFirstSendStarted());
        // One unit in flight plus `cap - 1` pending: the unsent batch is full.
        ASSERT_TRUE(publisher.SubmitLatest(MakeFillerBatch(2U, 0U, kUnsentWorkUnitLimit - 1U)));
        ASSERT_FALSE(publisher.SubmitLatest(MakeFillerBatch(3U, kUnsentWorkUnitLimit, 1U)));

        mfd::CommandBatch batch = MakeFillerBatch(4U, kUnsentWorkUnitLimit - 2U, 1U);
        if (replacement == 1)
        {
            batch = MakeBatchOf(4U, mfd::ResetWindowCommand {});
        }
        else if (replacement == 2)
        {
            batch.mappingHash = "another-map";
        }
        EXPECT_TRUE(publisher.SubmitLatest(batch));
        transport.ReleaseFirstSend();
        publisher.Flush();
        const std::vector<mfd::CommandBatch> offered = transport.Offered();
        if (replacement != 0)
        {
            ASSERT_EQ(offered.size(), 2U);
            EXPECT_EQ(offered.back().commands.size(), 1U);
            continue;
        }
        std::vector<std::string> names;
        for (std::size_t index = 1U; index < offered.size(); ++index)
        {
            const std::vector<std::string> batchNames = PageViewNames(offered[index]);
            names.insert(names.end(), batchNames.begin(), batchNames.end());
        }
        std::vector<std::string> expected = ExpectedFillerNames(kUnsentWorkUnitLimit - 1U);
        expected.erase(expected.begin()); // `w` was the held send.
        EXPECT_EQ(names, expected);
    }
}

/**
 * @brief The cap and the widget limit together: widgets are refused by the cap before the widget
 * limit when the unsent batch is full of other commands, and by the widget limit, with its own
 * error, when the unsent batch has room.
 */
TEST(LatestBatchPublisherTests, UnsentBatchCapAndWidgetLimitRefuseIndependently)
{
    HeldFirstSendTransport transport(true);
    mfd::client::LatestBatchPublisher publisher([&transport](const mfd::CommandBatch& batch) { return transport.Send(batch); });
    ASSERT_TRUE(publisher.SubmitLatest(MakeVisibilityBatch(1U, "w", true)));
    ASSERT_TRUE(transport.WaitUntilFirstSendStarted());

    ASSERT_TRUE(publisher.SubmitLatest(MakeWidgetBatch(2U, kWidgetQueueLimit - 10U)));
    EXPECT_FALSE(publisher.SubmitLatest(MakeWidgetBatch(3U, 20U, kWidgetQueueLimit)));
    EXPECT_NE(publisher.LastError().find("Widget confirmation queue is full"), std::string::npos) << publisher.LastError();

    const std::size_t room = kUnsentWorkUnitLimit - 1U - (kWidgetQueueLimit - 10U);
    ASSERT_TRUE(publisher.SubmitLatest(MakeFillerBatch(4U, 0U, room - 5U)));
    EXPECT_FALSE(publisher.SubmitLatest(MakeWidgetBatch(5U, 6U, kWidgetQueueLimit)));
    EXPECT_NE(publisher.LastError().find("Unsent batch is full"), std::string::npos) << publisher.LastError();
    EXPECT_TRUE(publisher.SubmitLatest(MakeWidgetBatch(6U, 5U, kWidgetQueueLimit)));
    EXPECT_FALSE(publisher.SubmitLatest(MakeWidgetBatch(7U, 1U, kWidgetQueueLimit + 5U)));

    transport.ReleaseFirstSend();
    publisher.Flush();
    std::vector<std::string> widgetIds;
    for (const mfd::CommandBatch& batch : transport.Offered())
    {
        AppendWidgetIds(batch, widgetIds);
    }
    std::vector<std::string> expected = ExpectedWidgetIds(0U, kWidgetQueueLimit - 10U);
    const std::vector<std::string> accepted = ExpectedWidgetIds(kWidgetQueueLimit, 5U);
    expected.insert(expected.end(), accepted.begin(), accepted.end());
    EXPECT_EQ(widgetIds, expected);
}

namespace
{
/**
 * @brief Frames of every command kind over a few targets of the fuzz scene, through every spelling
 * the API accepts. One random draw per statement, so a seed gives the same frames with every
 * compiler. Frames may be invalid; the fuzz test submits only the valid ones.
 */
class CoalescingFuzzGenerator
{
public:
    explicit CoalescingFuzzGenerator(const std::uint32_t seed) : random_(seed)
    {
        for (std::size_t reticle = 0U; reticle < kDynamicReticles; ++reticle)
        {
            wireIds_.push_back(WireRuntimeIdOf(NamedLifecycleTarget("trk" + std::to_string(reticle))));
        }
    }

    static constexpr std::size_t kDynamicReticles = 3U;

    std::uint32_t Below(const std::uint32_t bound) { return static_cast<std::uint32_t>(random_() % bound); }

    mfd::CommandBatch NextFrame()
    {
        mfd::CommandBatch frame = MakeLifecycleBatch();
        const std::uint32_t operations = 1U + Below(3U);
        for (std::uint32_t operation = 0U; operation < operations; ++operation)
        {
            const std::uint32_t kind = Below(14U);
            if (kind == 13U)
            {
                // Set-level commands come alone: the runtime does not undo them in a refused
                // batch, which would make an invalid frame change the reference state.
                if (frame.commands.empty())
                {
                    frame.commands.push_back(SetLevel());
                }
                return frame;
            }
            frame.commands.push_back(Operation(kind));
        }
        return frame;
    }

private:
    mfd::UserCommand Operation(const std::uint32_t kind)
    {
        switch (kind)
        {
        case 0U:
        case 1U:
            return DynamicUpsert();
        case 2U:
            return DynamicBulk();
        case 3U:
            return DynamicRemoval();
        case 4U:
        case 5U:
            return StaticUpdate();
        case 6U:
            return Activation();
        case 7U:
            return PageView();
        case 8U:
            return WindowDisplay();
        case 9U:
        case 10U:
            return Strobe();
        default:
            return Container();
        }
    }

    /** @brief Radar or Map, through any spelling: name, other case, padded, id, both. */
    std::pair<std::string, mfd::TransportId> AnyPage()
    {
        const bool map = Below(3U) == 0U;
        const std::uint32_t spelling = Below(5U);
        const std::string name = map ? kMapPage : kLifecyclePage;
        const mfd::TransportId id = map ? kMapPageId : kLifecyclePageId;
        switch (spelling)
        {
        case 0U:
            return {name, 0U};
        case 1U:
            return {UpperCaseName(name), 0U};
        case 2U:
            return {" " + name + " ", 0U};
        case 3U:
            return {std::string {}, id};
        default:
            return {name, id};
        }
    }

    const PageAddressing& RadarPage() { return kPageAddressings[Below(static_cast<std::uint32_t>(std::size(kPageAddressings)))]; }

    mfd::DynamicReticleHandle DynamicSpelling(const std::size_t reticle)
    {
        const PageAddressing& page = RadarPage();
        const std::string name = "trk" + std::to_string(reticle);
        const std::uint32_t spelling = Below(6U);
        switch (spelling)
        {
        case 0U:
            return {page.name, name, page.id, 0U};
        case 1U:
            return {page.name, UpperCaseName(name), page.id, 0U};
        case 2U:
            return {page.name, {}, page.id, wireIds_[reticle]};
        case 3U:
            return {page.name, name, page.id, wireIds_[reticle]};
        case 4U:
            return {page.name, " " + name + " ", page.id, 0U};
        default:
            return {page.name, {}, page.id, 100U + reticle};
        }
    }

    /**
     * @brief Position, sometimes visibility and colour, and the label written through one
     * identification space, or two different fields through the two.
     */
    mfd::ReticlePatch Patch(const mfd::TransportId labelId)
    {
        mfd::ReticlePatch patch = MakePositionPatch(0.01f * static_cast<float>(Below(100U)));
        const std::uint32_t visibility = Below(4U);
        if (visibility < 2U)
        {
            patch.visible = visibility == 0U;
        }
        const std::uint32_t red = Below(6U);
        if (red < 2U)
        {
            patch.color = mfd::ColorRgba {static_cast<std::uint8_t>(100U * red), 0, 0, 255};
        }
        const std::uint32_t primitive = Below(6U);
        const std::uint32_t value = Below(10U);
        switch (primitive)
        {
        case 0U:
            patch.texts["label"] = "N" + std::to_string(value);
            break;
        case 1U:
            patch.textsById[labelId] = "I" + std::to_string(value);
            break;
        case 2U:
            patch.primitivePatches["label"].textDecoration.crossed = value % 2U == 0U;
            patch.letterSpacingsById[labelId] = 0.1f * static_cast<float>(value % 5U);
            break;
        case 3U:
            patch.primitivePatchesById[labelId].textDecoration.boxed = value % 2U == 0U;
            patch.letterSpacings["label"] = 0.1f * static_cast<float>(value % 5U);
            break;
        case 4U:
            patch.primitivePatches["label"].visible = value % 2U == 0U;
            break;
        default:
            break;
        }
        return patch;
    }

    const LifecycleTemplate& AnyTemplate() { return kLifecycleTemplates[Below(2U)]; }

    mfd::UserCommand DynamicUpsert()
    {
        const std::size_t reticle = Below(kDynamicReticles);
        const LifecycleTemplate& templ = AnyTemplate();
        const mfd::DynamicReticleHandle target = DynamicSpelling(reticle);
        mfd::UpsertDynamicReticleCommand upsert = MakeLifecycleUpsert(target, templ, Patch(templ.labelId));
        const std::uint32_t templateSpelling = Below(4U);
        if (templateSpelling == 0U)
        {
            upsert.templateId.clear();
        }
        else if (templateSpelling == 1U)
        {
            upsert.templateTransportId = 0U;
            upsert.patch.textsById.clear();
            upsert.patch.letterSpacingsById.clear();
            upsert.patch.primitivePatchesById.clear();
        }
        return upsert;
    }

    mfd::UserCommand DynamicBulk()
    {
        const LifecycleTemplate& templ = AnyTemplate();
        const PageAddressing& page = RadarPage();
        mfd::UpsertDynamicReticlesCommand bulk = MakeLifecycleBulkUpsert(templ);
        bulk.page = page.name;
        bulk.pageId = page.id;
        for (std::size_t reticle = 0U; reticle < kDynamicReticles; ++reticle)
        {
            const bool included = Below(2U) == 0U;
            if (included)
            {
                const mfd::DynamicReticleHandle target = DynamicSpelling(reticle);
                bulk.reticles.push_back(mfd::DynamicReticleState {target.reticleId, target.runtimeReticleId, Patch(templ.labelId)});
            }
        }
        return bulk;
    }

    mfd::UserCommand DynamicRemoval()
    {
        const std::size_t reticle = Below(kDynamicReticles);
        return mfd::RemoveDynamicReticleCommand {DynamicSpelling(reticle)};
    }

    mfd::UserCommand SetLevel()
    {
        const PageAddressing& page = RadarPage();
        const LifecycleTemplate& templ = AnyTemplate();
        const bool byTemplateName = Below(2U) == 0U;
        const bool value = Below(2U) == 0U;
        const bool visibility = Below(2U) == 0U;
        if (visibility)
        {
            return MakeSetVisibility(page.name, page.id, templ, byTemplateName, value);
        }
        mfd::SetDynamicReticleSetStrobeMagnetEnabledCommand magnet;
        magnet.page = page.name;
        magnet.pageId = page.id;
        magnet.templateId = byTemplateName ? templ.name : "";
        magnet.templateTransportId = byTemplateName ? 0U : templ.transportId;
        magnet.enabled = value;
        return magnet;
    }

    mfd::UserCommand StaticUpdate()
    {
        const std::uint32_t reticle = Below(3U);
        const std::string name = reticle == 1U ? "box1" : "box0";
        const bool map = reticle == 2U;
        const std::string page = map ? kMapPage : kLifecyclePage;
        const mfd::TransportId pageId = map ? kMapPageId : kLifecyclePageId;
        const mfd::TransportId reticleId = map ? 25U : (reticle == 1U ? 21U : 20U);
        const mfd::TransportId labelId = map ? kMapBox0LabelId : (reticle == 1U ? kRadarBox1LabelId : kRadarBox0LabelId);
        const std::uint32_t spelling = Below(6U);
        mfd::StaticReticleHandle target;
        switch (spelling)
        {
        case 0U:
            target = {page, name, 0U, 0U};
            break;
        case 1U:
            target = {UpperCaseName(page), UpperCaseName(name), 0U, 0U};
            break;
        case 2U:
            target = {{}, {}, pageId, reticleId};
            break;
        case 3U:
            target = {page, {}, 0U, reticleId};
            break;
        case 4U:
            target = {page, " " + name + " ", pageId, 0U};
            break;
        default:
            target = {page, name, pageId, reticleId};
            break;
        }
        return mfd::UpdateReticleCommand {target, Patch(labelId)};
    }

    mfd::UserCommand Activation()
    {
        const auto [page, pageId] = AnyPage();
        return mfd::ActivatePageCommand {page, pageId};
    }

    mfd::UserCommand PageView()
    {
        const auto [page, pageId] = AnyPage();
        mfd::SetPageViewCommand view;
        view.page = page;
        view.pageId = pageId;
        view.view.zoom = 1.0f + 0.01f * static_cast<float>(Below(100U));
        return view;
    }

    mfd::UserCommand WindowDisplay()
    {
        mfd::UpdateWindowDisplayCommand display;
        const std::uint32_t fields = Below(8U);
        const std::uint32_t value = Below(100U);
        if ((fields & 1U) != 0U)
        {
            display.patch.brightness = 0.01f * static_cast<float>(value);
        }
        if ((fields & 2U) != 0U)
        {
            display.patch.invertColors = value % 2U == 0U;
        }
        if ((fields & 4U) != 0U)
        {
            display.patch.disabled = value % 3U == 0U;
        }
        return display;
    }

    mfd::UserCommand Strobe()
    {
        const auto [page, pageId] = AnyPage();
        mfd::UpdateStrobeCommand update;
        update.page = page;
        update.pageId = pageId;
        const std::uint32_t selection = Below(7U);
        switch (selection)
        {
        case 0U:
        case 1U:
            break;
        case 2U:
            update.strobe = "S1";
            break;
        case 3U:
            update.strobe = "s2";
            break;
        case 4U:
            update.strobeId = page == kMapPage || pageId == kMapPageId ? 73U : 71U;
            break;
        case 5U:
            update.strobe = "S2";
            update.strobeId = 72U;
            break;
        default:
            update.strobe = "S1";
            break;
        }
        const std::uint32_t fields = Below(3U);
        const std::uint32_t value = Below(100U);
        if (fields != 1U)
        {
            update.active = value % 2U == 0U;
        }
        if (fields != 0U)
        {
            update.position = mfd::Vec2 {0.01f * static_cast<float>(value), 0.0f};
        }
        return update;
    }

    mfd::UserCommand Container()
    {
        const auto [page, pageId] = AnyPage();
        const bool map = page == kMapPage || pageId == kMapPageId || UpperCaseName(page) == "MAP" || page == " Map ";
        mfd::api1::UpdateContainerCommand update;
        const std::uint32_t spelling = Below(4U);
        switch (spelling)
        {
        case 0U:
            update.target = {page, "panel", pageId, 0U};
            break;
        case 1U:
            update.target = {std::string {}, "panel", map ? kMapPageId : kLifecyclePageId, 0U};
            break;
        case 2U:
            update.target = {page, {}, pageId, map ? 92U : 91U};
            break;
        default:
            update.target = {page, "panel", pageId, map ? 92U : 91U};
            break;
        }
        const std::uint32_t field = Below(2U);
        const bool value = Below(2U) == 0U;
        if (field == 0U)
        {
            update.patch.visible = value;
        }
        else
        {
            update.patch.enabled = value;
        }
        return update;
    }

    std::mt19937 random_;
    std::vector<mfd::RuntimeDynamicId> wireIds_;
};

/** @brief Transport whose every send is held until the test ends it with the result it chooses. */
class HeldDecidedTransport
{
public:
    bool Send(const mfd::CommandBatch& batch)
    {
        std::unique_lock lock(mutex_);
        const std::size_t attempt = attempts_.size();
        attempts_.push_back(batch);
        condition_.notify_all();
        if (!condition_.wait_for(lock, kHeldSendGuard, [this, attempt]() { return results_.size() > attempt; }))
        {
            ADD_FAILURE() << "held send " << attempt << " was never ended";
            return false;
        }
        return results_[attempt];
    }

    WorkerAfterSend WaitForAttemptOrFlush(const std::size_t attempt)
    {
        std::unique_lock lock(mutex_);
        if (!condition_.wait_for(lock, kHeldSendGuard, [this, attempt]() { return attempts_.size() > attempt || flushReturned_; }))
        {
            return WorkerAfterSend::Stalled;
        }
        return attempts_.size() > attempt ? WorkerAfterSend::EnteredNextSend : WorkerAfterSend::Idle;
    }

    bool WaitUntilEntered(const std::size_t attempt)
    {
        std::unique_lock lock(mutex_);
        return condition_.wait_for(lock, kHeldSendGuard, [this, attempt]() { return attempts_.size() > attempt; });
    }

    /** @brief Ends the oldest held attempt with @p succeeds; returns the batch it carried. */
    mfd::CommandBatch Release(const bool succeeds)
    {
        mfd::CommandBatch batch;
        {
            std::lock_guard lock(mutex_);
            batch = attempts_.at(results_.size());
            results_.push_back(succeeds);
        }
        condition_.notify_all();
        return batch;
    }

    void StartFlushWait()
    {
        std::lock_guard lock(mutex_);
        flushReturned_ = false;
    }

    void MarkFlushReturned()
    {
        {
            std::lock_guard lock(mutex_);
            flushReturned_ = true;
        }
        condition_.notify_all();
    }

private:
    std::mutex mutex_;
    std::condition_variable condition_;
    std::vector<mfd::CommandBatch> attempts_;
    std::vector<bool> results_;
    bool flushReturned_ = false;
};

/**
 * @brief Drives the real publisher with sends held until the test ends them, failed or delivered.
 * After ending a send it waits until the worker enters another send or becomes idle, which a
 * concurrent Flush() reveals.
 */
class CappedPublisherDriver
{
public:
    CappedPublisherDriver()
        : publisher_([this](const mfd::CommandBatch& batch) { return transport_.Send(batch); }, ScriptedTransportError)
    {
    }

    ~CappedPublisherDriver()
    {
        publisher_.Stop();
        JoinFlusher();
    }

    CappedPublisherDriver(const CappedPublisherDriver&) = delete;
    CappedPublisherDriver& operator=(const CappedPublisherDriver&) = delete;

    /** @brief Submits; false when refused. Fails the test when the worker stalls. */
    bool Submit(mfd::CommandBatch frame)
    {
        if (!publisher_.SubmitLatest(std::move(frame)))
        {
            return false;
        }
        if (!sending_)
        {
            // An idle or blocked worker sends what a submission leaves pending.
            sending_ = true;
            EXPECT_TRUE(transport_.WaitUntilEntered(attempt_)) << "the worker stalled";
        }
        return true;
    }

    /** @brief A refusal wakes a blocked retry: the worker then enters one send. */
    void AfterRefusal()
    {
        if (!sending_ && retryBlocked_)
        {
            sending_ = true;
            retryBlocked_ = false;
            EXPECT_TRUE(transport_.WaitUntilEntered(attempt_)) << "a refusal did not wake the blocked retry";
        }
    }

    bool Sending() const { return sending_; }

    std::string LastError() const { return publisher_.LastError(); }

    /** @brief Ends the held send; returns false when the worker stalled. */
    bool EndHeldSend(const bool succeeds)
    {
        const mfd::CommandBatch batch = transport_.Release(succeeds);
        EXPECT_LE(mfd::detail::EstimateCommandWorkUnits(batch), mfd::detail::kMaxAtomicCommandWorkUnits);
        if (succeeds)
        {
            delivered_.push_back(batch);
        }
        ++attempt_;
        // One Flush() at a time: it returns once the worker is idle or waits for a submission.
        if (!flusher_.joinable())
        {
            transport_.StartFlushWait();
            flusher_ = std::thread(&CappedPublisherDriver::RunFlush, this);
        }
        const WorkerAfterSend next = transport_.WaitForAttemptOrFlush(attempt_);
        if (next == WorkerAfterSend::Stalled)
        {
            return false;
        }
        sending_ = next == WorkerAfterSend::EnteredNextSend;
        retryBlocked_ = !sending_ && !succeeds;
        if (!sending_)
        {
            JoinFlusher();
        }
        return true;
    }

    /**
     * @brief Delivers everything unsent, with no submission meanwhile; returns its work units,
     * which is the size of the unsent batch when it starts.
     */
    std::size_t Drain()
    {
        if (!sending_ && retryBlocked_)
        {
            EXPECT_TRUE(Submit(MakeLifecycleBatch()));
        }
        std::size_t units = 0U;
        for (std::size_t guard = 0U; sending_ && guard < 1000U; ++guard)
        {
            const std::size_t before = delivered_.size();
            if (!EndHeldSend(true))
            {
                ADD_FAILURE() << "the worker stalled";
                break;
            }
            units += mfd::detail::EstimateCommandWorkUnits(delivered_.at(before));
        }
        EXPECT_FALSE(sending_);
        return units;
    }

    const std::vector<mfd::CommandBatch>& Delivered() const { return delivered_; }

private:
    void RunFlush()
    {
        publisher_.Flush();
        transport_.MarkFlushReturned();
    }

    void JoinFlusher()
    {
        if (flusher_.joinable())
        {
            flusher_.join();
        }
    }

    HeldDecidedTransport transport_;
    mfd::client::LatestBatchPublisher publisher_;
    std::thread flusher_;
    std::vector<mfd::CommandBatch> delivered_;
    std::size_t attempt_ = 0U;
    bool sending_ = false;
    bool retryBlocked_ = false;
};

/** @brief Totals of one fuzz run. */
struct CoalescingFuzzResult
{
    std::size_t validFrames = 0U;
    std::size_t refusedFrames = 0U;
    std::size_t deliveredBatches = 0U;
    std::size_t largestUnsentBatch = 0U;
};

/**
 * @brief One frame of @p count moves of the filler reticle `f` of page `Fill`, its page spelled by
 * name and by generated id in turn: addressings the publisher cannot prove equal, so none folds.
 */
mfd::CommandBatch MakeFillerFrame(const std::size_t count)
{
    mfd::CommandBatch frame = MakeLifecycleBatch();
    frame.commands.reserve(count);
    for (std::size_t index = 0U; index < count; ++index)
    {
        const bool byName = index % 2U == 0U;
        const mfd::DynamicReticleHandle target {byName ? kFillerPage : "", "f", byName ? 0U : kFillerPageId, 0U};
        frame.commands.push_back(
            MakeLifecycleUpsert(target, kTrackTemplate, MakePositionPatch(0.0001f * static_cast<float>(index))));
    }
    return frame;
}

/** @brief @p batch without its commands of the filler page, which only the publisher sees. */
mfd::CommandBatch WithoutFillerCommands(const mfd::CommandBatch& batch)
{
    mfd::CommandBatch kept = batch;
    kept.commands.clear();
    for (const mfd::UserCommand& command : batch.commands)
    {
        const auto* upsert = std::get_if<mfd::UpsertDynamicReticleCommand>(&command);
        const bool filler = upsert != nullptr && (upsert->target.page == kFillerPage || upsert->target.pageId == kFillerPageId);
        if (!filler)
        {
            kept.commands.push_back(command);
        }
    }
    return kept;
}

/**
 * @brief Submits the valid frames of @p generator while sends are held, fail or succeed at random,
 * then checks that every delivered batch is accepted and that the runtime ends as the accepted
 * frames applied one by one, and that the unsent batch never exceeds the cap (measured whenever
 * a frame is refused, and at the end, by delivering it whole). With @p filler, a first frame
 * of that many filler moves brings the unsent batch close to the cap, and sends fail until the cap
 * refuses a frame. The filler (page `Fill`, which no generated frame addresses) is left out of
 * both runtimes: the oracle checks the accepted frames, and applying 16 000 filler moves several
 * times would dominate the run time of a Debug build.
 */
CoalescingFuzzResult RunCoalescingFuzz(CoalescingFuzzGenerator& generator,
                                       const std::size_t frameCount,
                                       const std::size_t filler,
                                       const std::uint32_t framesPerSendEnd)
{
    CoalescingFuzzResult result;
    CappedPublisherDriver driver;
    auto reference = std::make_unique<FuzzRuntime>();
    std::vector<mfd::CommandBatch> accepted;
    bool failUntilRefused = false;
    if (filler > 0U)
    {
        EXPECT_TRUE(driver.Submit(MakeFillerFrame(filler)));
        failUntilRefused = true;
    }

    for (std::size_t frameIndex = 0U; frameIndex < frameCount && !testing::Test::HasFailure(); ++frameIndex)
    {
        mfd::CommandBatch frame = generator.NextFrame();
        // Set-level commands, which a refused batch does not undo, come alone in valid frames:
        // an invalid frame leaves the reference unchanged.
        if (!reference->Apply(frame))
        {
            continue;
        }
        ++result.validFrames;
        if (driver.Submit(frame))
        {
            accepted.push_back(std::move(frame));
        }
        else
        {
            ++result.refusedFrames;
            if (driver.Sending())
            {
                EXPECT_NE(driver.LastError().find("Unsent batch is full"), std::string::npos) << driver.LastError();
            }
            driver.AfterRefusal();
            reference = std::make_unique<FuzzRuntime>();
            for (const mfd::CommandBatch& acceptedFrame : accepted)
            {
                EXPECT_TRUE(reference->Apply(acceptedFrame)) << reference->LastError();
            }
            const std::size_t unsent = driver.Drain();
            EXPECT_LE(unsent, kUnsentWorkUnitLimit);
            result.largestUnsentBatch = std::max(result.largestUnsentBatch, unsent);
            failUntilRefused = false;
        }

        // On average every `framesPerSendEnd` frames, up to two held sends end.
        const std::uint32_t endRoll = generator.Below(framesPerSendEnd);
        const std::uint32_t endSends = endRoll == 0U ? 2U : 0U;
        for (std::uint32_t end = 0U; end < endSends && driver.Sending(); ++end)
        {
            const bool succeeds = generator.Below(3U) != 0U;
            if (!driver.EndHeldSend(succeeds && !failUntilRefused))
            {
                ADD_FAILURE() << "the worker stalled";
                return result;
            }
        }
    }

    const std::size_t unsent = driver.Drain();
    EXPECT_LE(unsent, kUnsentWorkUnitLimit);
    result.largestUnsentBatch = std::max(result.largestUnsentBatch, unsent);
    result.deliveredBatches = driver.Delivered().size();

    FuzzRuntime coalesced;
    for (const mfd::CommandBatch& batch : driver.Delivered())
    {
        EXPECT_TRUE(coalesced.Apply(WithoutFillerCommands(batch)))
            << "the runtime refused a coalesced batch: " << coalesced.LastError();
    }
    // The truth is a fresh replay of the accepted frames only.
    EXPECT_EQ(coalesced.DescribeEverything(), DescribeSequentialExecution(accepted));

    return result;
}
} // namespace

/**
 * @brief F01e fuzz: frames of every command kind through every spelling, submitted while sends are
 * held, fail or succeed at random. Every delivered batch is accepted by the runtime, which ends as
 * the accepted frames applied one by one; the unsent batch never exceeds the cap, and frames are
 * refused only by the cap. Fixed seeds; one random draw per statement.
 */
TEST(LatestBatchPublisherTests, CoalescingFuzzMatchesSequentialExecutionWithinTheCap)
{
    constexpr std::uint32_t kSeed = 20261216U;
    CoalescingFuzzGenerator generator(kSeed);
    std::size_t validFrames = 0U;
    std::size_t deliveredBatches = 0U;
    std::size_t largestUnsentBatch = 0U;
    constexpr std::uint32_t kFramesPerSendEnd[] = {1U, 3U, 8U, 30U};
    for (std::size_t run = 0U; run < 40U && !testing::Test::HasFailure(); ++run)
    {
        SCOPED_TRACE("run " + std::to_string(run) + " of seed " + std::to_string(kSeed));
        const CoalescingFuzzResult result =
            RunCoalescingFuzz(generator, 60U, 0U, kFramesPerSendEnd[run % std::size(kFramesPerSendEnd)]);
        EXPECT_EQ(result.refusedFrames, 0U) << "a frame was refused far below the cap";
        validFrames += result.validFrames;
        deliveredBatches += result.deliveredBatches;
        largestUnsentBatch = std::max(largestUnsentBatch, result.largestUnsentBatch);
    }
    EXPECT_LT(deliveredBatches, validFrames) << "the interleavings never coalesced anything";
    std::printf("fuzz: %zu valid frames, %zu delivered batches, largest unsent batch %zu units\n", validFrames,
                deliveredBatches, largestUnsentBatch);
}

/**
 * @brief Same fuzz with filler reticles that keep the unsent batch close to the cap: frames are then
 * refused by the cap, and the accepted ones still end as their one-by-one execution.
 */
TEST(LatestBatchPublisherTests, CoalescingFuzzAtTheCapRefusesFramesAndKeepsTheAcceptedExact)
{
    constexpr std::uint32_t kSeed = 20261217U;
    CoalescingFuzzGenerator generator(kSeed);
    const CoalescingFuzzResult result = RunCoalescingFuzz(generator, 80U, kUnsentWorkUnitLimit - 2U, 3U);
    EXPECT_GT(result.refusedFrames, 0U) << "the fuzz never reached the cap";
    EXPECT_LE(result.largestUnsentBatch, kUnsentWorkUnitLimit);
    std::printf("fuzz at the cap: %zu valid frames, %zu refused, largest unsent batch %zu units\n", result.validFrames,
                result.refusedFrames, result.largestUnsentBatch);
}

namespace
{
// ---------------------------------------------------------------------------------------------
// F01f: a frame submitted when nothing is unsent is always accepted, and a frame built by a
// BatchBuilder is never lost.
// ---------------------------------------------------------------------------------------------

/** @brief Transport recording every batch it receives; every send succeeds. */
class RecordingTransport
{
public:
    bool Send(const mfd::CommandBatch& batch)
    {
        std::lock_guard lock(mutex_);
        batches_.push_back(batch);
        return true;
    }

    std::vector<mfd::CommandBatch> Batches()
    {
        std::lock_guard lock(mutex_);
        return batches_;
    }

private:
    std::mutex mutex_;
    std::vector<mfd::CommandBatch> batches_;
};

/** @brief Static reticle names of @p batches, in order; each batch holds at most 512 units. */
std::vector<std::string> FillerNamesOf(const std::vector<mfd::CommandBatch>& batches, const std::size_t first = 0U)
{
    std::vector<std::string> names;
    for (std::size_t index = first; index < batches.size(); ++index)
    {
        EXPECT_LE(mfd::detail::EstimateCommandWorkUnits(batches[index]), mfd::detail::kMaxAtomicCommandWorkUnits);
        const std::vector<std::string> batchNames = PageViewNames(batches[index]);
        names.insert(names.end(), batchNames.begin(), batchNames.end());
    }
    return names;
}

/** @brief `f<first>` .. `f<first + count - 1>`. */
std::vector<std::string> FillerNames(const std::size_t first, const std::size_t count)
{
    std::vector<std::string> names;
    for (std::size_t ordinal = first; ordinal < first + count; ++ordinal)
    {
        names.push_back("f" + std::to_string(ordinal));
    }
    return names;
}

/** @brief Work units of every batch from index @p first on. */
std::size_t CountUnitsFrom(const std::vector<mfd::CommandBatch>& batches, const std::size_t first)
{
    std::size_t units = 0U;
    for (std::size_t index = first; index < batches.size(); ++index)
    {
        units += mfd::detail::EstimateCommandWorkUnits(batches[index]);
    }
    return units;
}

/** @brief The batch built by @p sets for one frame: every staged change of every set. */
mfd::CommandBatch BuildDynamicSetsBatch(std::vector<std::unique_ptr<mfd::client::DynamicReticleSet>>& sets)
{
    mfd::CommandBatch batch;
    for (const std::unique_ptr<mfd::client::DynamicReticleSet>& set : sets)
    {
        set->AppendCommands(batch.commands);
    }
    return batch;
}

/** @brief Moves every reticle `r0` .. `r4095` of every set to @p x. */
void MoveEveryDynamicReticle(std::vector<std::unique_ptr<mfd::client::DynamicReticleSet>>& sets, const float x)
{
    for (const std::unique_ptr<mfd::client::DynamicReticleSet>& set : sets)
    {
        for (std::size_t index = 0U; index < 4096U; ++index)
        {
            set->Upsert("r" + std::to_string(index)).SetPosition(mfd::Vec2 {x, 0.0f});
        }
    }
}

/** @brief Runtime ids of the dynamic upserts of @p batches, bulk entries included, in order. */
std::vector<mfd::RuntimeDynamicId> UpsertedRuntimeIdsOf(const std::vector<mfd::CommandBatch>& batches, const std::size_t first)
{
    std::vector<mfd::RuntimeDynamicId> ids;
    for (std::size_t index = first; index < batches.size(); ++index)
    {
        const std::vector<mfd::RuntimeDynamicId> batchIds = ListUpsertedRuntimeIds(batches[index]);
        ids.insert(ids.end(), batchIds.begin(), batchIds.end());
    }
    return ids;
}
} // namespace

/**
 * @brief N3-1: a frame above the cap, submitted when nothing is unsent, is accepted and sent whole as
 * consecutive batches of at most 512 units. Submitted while something is unsent, it is refused,
 * and accepted again once the unsent batch is delivered.
 */
TEST(LatestBatchPublisherTests, FrameAboveTheCapIsAcceptedWhenNothingIsUnsent)
{
    constexpr std::size_t kUnits = kUnsentWorkUnitLimit + 1U;
    constexpr std::size_t kParts = (kUnits + mfd::detail::kMaxAtomicCommandWorkUnits - 1U) / mfd::detail::kMaxAtomicCommandWorkUnits;
    {
        RecordingTransport transport;
        mfd::client::LatestBatchPublisher publisher([&transport](const mfd::CommandBatch& batch) { return transport.Send(batch); });
        ASSERT_TRUE(publisher.SubmitLatest(MakeFillerBatch(1U, 0U, kUnits))) << publisher.LastError();
        publisher.Flush();
        EXPECT_EQ(transport.Batches().size(), kParts);
        EXPECT_EQ(FillerNamesOf(transport.Batches()), FillerNames(0U, kUnits));

        // Through the builder overload too, and with more widgets than the widget limit.
        mfd::CommandBatch widgets = MakeWidgetBatch(2U, kWidgetQueueLimit + 1U);
        ASSERT_TRUE(publisher.SubmitLatest([&widgets]() { return widgets; })) << publisher.LastError();
        publisher.Flush();
        EXPECT_EQ(CountUnitsFrom(transport.Batches(), kParts), kWidgetQueueLimit + 1U);
    }

    HeldFirstSendTransport transport(true);
    mfd::client::LatestBatchPublisher publisher([&transport](const mfd::CommandBatch& batch) { return transport.Send(batch); });
    ASSERT_TRUE(publisher.SubmitLatest(MakeVisibilityBatch(1U, "w", true)));
    ASSERT_TRUE(transport.WaitUntilFirstSendStarted());
    EXPECT_FALSE(publisher.SubmitLatest(MakeFillerBatch(2U, 0U, kUnits)));
    EXPECT_NE(publisher.LastError().find("Unsent batch is full"), std::string::npos) << publisher.LastError();
    transport.ReleaseFirstSend();
    publisher.Flush();
    ASSERT_TRUE(publisher.SubmitLatest(MakeFillerBatch(3U, 0U, kUnits))) << "a retry once the unsent batch is delivered";
    publisher.Flush();
    EXPECT_EQ(FillerNamesOf(transport.Offered(), 1U), FillerNames(0U, kUnits));
}

/**
 * @brief N3-1, the reviewer's probe through the client API: five dynamic sets of 4096 reticles,
 * built by a BatchBuilder that commits the sets' last-sent state, then the same unchanged state.
 * All 20480 creations reach the transport, once.
 */
TEST(LatestBatchPublisherTests, ClientApiFrameAboveTheCapIsDeliveredWhole)
{
    std::vector<std::unique_ptr<mfd::client::DynamicReticleSet>> sets;
    for (std::size_t index = 0U; index < 5U; ++index)
    {
        sets.push_back(std::make_unique<mfd::client::DynamicReticleSet>("Radar", "tpl" + std::to_string(index)));
    }
    RecordingTransport transport;
    mfd::client::LatestBatchPublisher publisher([&transport](const mfd::CommandBatch& batch) { return transport.Send(batch); });
    for (const int frame : {1, 2})
    {
        MoveEveryDynamicReticle(sets, 0.5f);
        EXPECT_TRUE(publisher.SubmitLatest([&sets]() { return BuildDynamicSetsBatch(sets); })) << "frame " << frame;
        publisher.Flush();
    }
    EXPECT_EQ(CountUnitsFrom(transport.Batches(), 0U), 5U * 4096U) << "creations lost, or sent twice";
}

/**
 * @brief N3-1, no loss through the generated API: while a part is sent, a generated frame whose merge
 * would exceed the cap is accepted and kept whole behind the unsent batch; the next generated
 * submission is refused before its batch is built, so its changes stay staged. Everything reaches
 * the transport, in submission order, with a held send that succeeds and with a failed send whose
 * retry waits for a submission.
 */
TEST(LatestBatchPublisherTests, GeneratedFrameAboveTheCapIsNeverLost)
{
    constexpr std::size_t kTracks = 200U;
    constexpr std::size_t kFiller = kUnsentWorkUnitLimit - 1U - kTracks / 2U;
    const std::string mappingHash = generated_ui_fixture::GeneratedUiFixture {}.BuildCommandBatch(0U).mappingHash;
    for (const bool failedSendBlocks : {false, true})
    {
        SCOPED_TRACE(failedSendBlocks ? "the first send fails and its retry waits" : "the first send is held");
        // Held: the first send succeeds. Blocked: it fails, and the retry the generated frame wakes
        // is held until the refusals are checked.
        std::vector<SendStep> steps {SendStep {SendHold::UntilReleased, !failedSendBlocks}};
        if (failedSendBlocks)
        {
            steps.push_back(SendStep {SendHold::UntilReleased, true});
        }
        ScriptedTransport transport(steps, true);
        mfd::client::LatestBatchPublisher publisher(
            [&transport](const mfd::CommandBatch& batch) { return transport.Send(batch); }, ScriptedTransportError);
        transport.ArmRunawayGuard(publisher, 64U + kRunawayAttemptLimit);
        mfd::CommandBatch warmup = MakeWarmupView(1U);
        warmup.mappingHash = mappingHash;
        mfd::CommandBatch filler = MakeFillerBatch(2U, 0U, kFiller);
        filler.mappingHash = mappingHash;
        if (failedSendBlocks)
        {
            filler.commands.insert(filler.commands.begin(), warmup.commands.front());
            ASSERT_TRUE(publisher.SubmitLatest(filler));
            ASSERT_TRUE(transport.WaitUntilEntered(0U));
            transport.Release(0U);
            publisher.Flush();
            ASSERT_EQ(transport.Attempts().size(), 1U) << "the failed send must wait for a submission";
        }
        else
        {
            ASSERT_TRUE(publisher.SubmitLatest(warmup));
            ASSERT_TRUE(transport.WaitUntilEntered(0U));
            ASSERT_TRUE(publisher.SubmitLatest(filler));
        }

        generated_ui_fixture::GeneratedUiFixture ui;
        for (std::size_t index = 0U; index < kTracks; ++index)
        {
            ui.Radar().DynamicGeometryTemplate().Create().SetPosition({0.1f, 0.1f});
        }
        EXPECT_TRUE(ui.SubmitLatest(publisher, 3U)) << publisher.LastError();
        const std::size_t heldAttempt = failedSendBlocks ? 1U : 0U;
        ASSERT_TRUE(transport.WaitUntilEntered(heldAttempt));
        ui.Radar().DynamicGeometryTemplate().Create().SetPosition({0.7f, 0.7f});
        EXPECT_FALSE(ui.SubmitLatest(publisher, 4U)) << "a frame behind a kept frame is refused before it is built";
        mfd::CommandBatch plain = MakeVisibilityBatch(5U, "x", true);
        plain.mappingHash = mappingHash;
        EXPECT_FALSE(publisher.SubmitLatest(plain)) << "nothing overtakes the kept frame";

        transport.Release(heldAttempt);
        publisher.Flush();
        ASSERT_TRUE(ui.SubmitLatest(publisher, 6U)) << publisher.LastError();
        publisher.Flush();

        const std::vector<mfd::CommandBatch> attempts = transport.Attempts();
        std::vector<std::string> expectedNames {"w"};
        const std::vector<std::string> fillerNames = FillerNames(0U, kFiller);
        expectedNames.insert(expectedNames.end(), fillerNames.begin(), fillerNames.end());
        EXPECT_EQ(FillerNamesOf(attempts, heldAttempt), expectedNames);
        const std::vector<mfd::RuntimeDynamicId> ids = UpsertedRuntimeIdsOf(attempts, heldAttempt);
        EXPECT_EQ(std::set<mfd::RuntimeDynamicId>(ids.begin(), ids.end()).size(), kTracks + 1U)
            << "a created track never reached the transport";
        EXPECT_EQ(ids.size(), kTracks + 1U) << "a track was sent twice";
        ASSERT_FALSE(attempts.empty());
        EXPECT_EQ(attempts.back().sequence, 6U) << "the refused frame's changes are sent by the next submission";
        EXPECT_FALSE(ListUpsertedRuntimeIds(attempts.back()).empty());
    }
}

/**
 * @brief A builder whose batch a limit refuses while another builder's batch is kept (they raced:
 * the second submission started while the first was building) is merged behind the kept batch:
 * nothing built is lost, and the earlier-kept content goes first.
 */
TEST(LatestBatchPublisherTests, RacingBuilderBatchIsKeptBehindTheKeptBatch)
{
    HeldFirstSendTransport transport(true);
    mfd::client::LatestBatchPublisher publisher([&transport](const mfd::CommandBatch& batch) { return transport.Send(batch); });
    ASSERT_TRUE(publisher.SubmitLatest(MakeVisibilityBatch(1U, "w", true)));
    ASSERT_TRUE(transport.WaitUntilFirstSendStarted());
    ASSERT_TRUE(publisher.SubmitLatest(MakeFillerBatch(2U, 0U, kUnsentWorkUnitLimit - 11U)));

    bool innerAccepted = false;
    const bool outerAccepted = publisher.SubmitLatest(
        [&publisher, &innerAccepted]()
        {
            // Submitted while this builder runs, after its check: its batch is kept first.
            innerAccepted = publisher.SubmitLatest([]() { return MakeFillerBatch(3U, 100000U, 20U); });
            return MakeFillerBatch(4U, 200000U, 20U);
        });
    EXPECT_TRUE(innerAccepted);
    EXPECT_TRUE(outerAccepted);
    transport.ReleaseFirstSend();
    publisher.Flush();

    std::vector<std::string> expected = FillerNames(0U, kUnsentWorkUnitLimit - 11U);
    const std::vector<std::string> inner = FillerNames(100000U, 20U);
    const std::vector<std::string> outer = FillerNames(200000U, 20U);
    expected.insert(expected.end(), inner.begin(), inner.end());
    expected.insert(expected.end(), outer.begin(), outer.end());
    EXPECT_EQ(FillerNamesOf(transport.Offered(), 1U), expected);
}

namespace
{
// N4-1: a change staged in a generated frame refused before building, under the documented
// `ui.Run()` -> stage -> `ui.SubmitLatest()` loop.

using GeneratedTrack = generated_ui_fixture::GeometryTemplateDynamicReticle;

/**
 * @brief Keeps a generated frame of 200 created tracks behind an unsent batch close to the cap,
 * moves the static reticle `radarStatus` (x 0.37), the strobe (x 0.41) and the first track (x 0.73)
 * in the next frame, which is refused before it is built, then lets the send succeed and submits
 * an unchanged frame. With @p callRun, each frame starts with `ui.Run()`. Returns every batch
 * offered to the transport.
 */
std::vector<mfd::CommandBatch> PublishChangesOfARefusedGeneratedFrame(const bool callRun)
{
    const std::string mappingHash = generated_ui_fixture::GeneratedUiFixture {}.BuildCommandBatch(0U).mappingHash;
    ScriptedTransport transport({SendStep {SendHold::UntilReleased, true}}, true);
    mfd::client::LatestBatchPublisher publisher(
        [&transport](const mfd::CommandBatch& batch) { return transport.Send(batch); }, ScriptedTransportError);
    mfd::CommandBatch warmup = MakeVisibilityBatch(1U, "w", true);
    warmup.mappingHash = mappingHash;
    mfd::CommandBatch filler = MakeFillerBatch(2U, 0U, kUnsentWorkUnitLimit - 100U);
    filler.mappingHash = mappingHash;
    EXPECT_TRUE(publisher.SubmitLatest(warmup));
    EXPECT_TRUE(transport.WaitUntilEntered(0U));
    EXPECT_TRUE(publisher.SubmitLatest(filler));

    generated_ui_fixture::GeneratedUiFixture ui;
    ui.Run();
    GeneratedTrack& firstTrack = ui.Radar().DynamicGeometryTemplate().Create();
    firstTrack.SetPosition({0.1f, 0.1f});
    for (std::size_t index = 1U; index < 200U; ++index)
    {
        ui.Radar().DynamicGeometryTemplate().Create().SetPosition({0.1f, 0.1f});
    }
    EXPECT_TRUE(ui.SubmitLatest(publisher, 3U)) << "the built frame is kept";

    if (callRun)
    {
        ui.Run();
    }
    ui.Radar().radarStatus.SetPosition({0.37f, 0.0f});
    ui.Radar().strobe.SetPosition({0.41f, 0.0f});
    firstTrack.SetPosition({0.73f, 0.0f});
    EXPECT_FALSE(ui.SubmitLatest(publisher, 4U)) << "refused before it is built";
    transport.Release(0U);
    publisher.Flush();

    if (callRun)
    {
        ui.Run();
    }
    EXPECT_TRUE(ui.SubmitLatest(publisher, 5U)) << publisher.LastError();
    publisher.Flush();
    return transport.Attempts();
}

bool HasPositionX(const std::optional<mfd::Vec2>& position, const float x)
{
    return position.has_value() && position->x == x;
}

/** @brief Static reticle updates, strobe updates and dynamic upserts of @p batches that set x to @p x. */
std::size_t CountPositionWrites(const std::vector<mfd::CommandBatch>& batches, const float x)
{
    std::size_t writes = 0U;
    for (const mfd::CommandBatch& batch : batches)
    {
        for (const mfd::UpdateReticleCommand& update : ListCommands<mfd::UpdateReticleCommand>(batch))
        {
            writes += HasPositionX(update.patch.position, x) ? 1U : 0U;
        }
        for (const mfd::UpdateStrobeCommand& update : ListCommands<mfd::UpdateStrobeCommand>(batch))
        {
            writes += HasPositionX(update.position, x) ? 1U : 0U;
        }
        for (const mfd::ReticlePatch& patch : ListDynamicUpsertPatches(batch))
        {
            writes += HasPositionX(patch.position, x) ? 1U : 0U;
        }
    }
    return writes;
}
} // namespace

/**
 * @brief N4-1: a static reticle, a strobe and a dynamic reticle changed in a generated frame that is
 * refused before it is built reach the transport once, with and without `ui.Run()` between frames
 * (the reviewer's probe, extended).
 */
TEST(LatestBatchPublisherTests, ChangesOfARefusedGeneratedFrameSurviveUiRun)
{
    for (const bool callRun : {false, true})
    {
        SCOPED_TRACE(callRun ? "with ui.Run()" : "without ui.Run()");
        const std::vector<mfd::CommandBatch> offered = PublishChangesOfARefusedGeneratedFrame(callRun);
        EXPECT_EQ(CountPositionWrites(offered, 0.37f), 1U) << "the static reticle move is lost, or sent twice";
        EXPECT_EQ(CountPositionWrites(offered, 0.41f), 1U) << "the strobe move is lost, or sent twice";
        EXPECT_EQ(CountPositionWrites(offered, 0.73f), 1U) << "the dynamic reticle move is lost, or sent twice";
    }
}
