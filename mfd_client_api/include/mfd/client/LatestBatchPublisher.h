/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
#pragma once

/**
 * @file
 * @brief Generic realtime publisher keeping only the latest pending command batch.
 */

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "mfd/client/ClientExport.h"
#include "mfd/control/CommandTransport.h"
#include "mfd/control/CommandTypes.h"

namespace mfd::client
{
/**
 * @brief Asynchronously publishes realtime command batches while coalescing stale pending states.
 *
 * @note This helper is intended for state-streaming workloads such as radar or
 * cockpit mockups where only the latest state matters.
 *
 * @note Dynamic reticle lifecycle actions (create/update from template and remove)
 * are preserved across pending-batch replacement to keep a coherent dynamic
 * reticle state between sends.
 *
 * @note Static reticle deltas (`UpdateReticleCommand`) are likewise preserved:
 * their per-field patches are merged into the newest batch so an undelivered
 * delta is never dropped when a newer same-mapping batch does not rewrite it.
 */
class MFD_CLIENT_API LatestBatchPublisher
{
public:
    /** @brief Callback used by tests or custom integrations to send one batch. */
    using SendFunction = std::function<bool(const mfd::CommandBatch&)>;
    /** @brief Callback returning the last transport-specific error string. */
    using ErrorFunction = std::function<std::string()>;
    /** @brief Callback building a batch only after the publisher accepts the submission. */
    using BatchBuilder = std::function<mfd::CommandBatch()>;

    /**
     * @brief Creates a publisher owning its own command client from a window transport configuration.
     * @param config Command transport configuration copied from the target window JSON.
     */
    explicit LatestBatchPublisher(const mfd::WindowCommandTransportConfig& config);

    /**
     * @brief Creates a publisher owning its own UDP command client.
     * @param config UDP transport configuration copied from the target window JSON.
     */
    explicit LatestBatchPublisher(const mfd::WindowUdpCommandTransport& config);

    /**
     * @brief Creates a publisher from custom send and error callbacks.
     * @param sendFunction Callback sending one batch.
     * @param errorFunction Optional callback exposing the last send error.
     */
    explicit LatestBatchPublisher(SendFunction sendFunction, ErrorFunction errorFunction = {});

    /**
     * @brief Requests stop and joins the worker before releasing its state.
     * @pre Destruction occurs outside send/error callbacks, after other API callers finish.
     * @note Destruction from a worker callback terminates the process to prevent use-after-free.
     */
    ~LatestBatchPublisher();

    LatestBatchPublisher(const LatestBatchPublisher&) = delete;
    LatestBatchPublisher& operator=(const LatestBatchPublisher&) = delete;
    LatestBatchPublisher(LatestBatchPublisher&&) = delete;
    LatestBatchPublisher& operator=(LatestBatchPublisher&&) = delete;

    /**
     * @brief Indicates whether the publisher is ready to accept realtime batches.
     * @return `true` when the worker thread and transport are ready.
     */
    bool IsReady() const noexcept;

    /**
     * @brief Queues the latest realtime batch and replaces any older pending unsent batch.
     * @param batch Batch representing the newest known external state.
     * @return `true` when the batch was accepted by the publisher.
     * @note A batch that would exceed the 4096 widget commands queued or in flight is refused.
     * If a failed batch is then waiting for a submission, the refusal triggers one retry of it,
     * so the queue drains once the transport recovers. Refusals from send/error callbacks do not.
     */
    bool SubmitLatest(mfd::CommandBatch batch);

    /**
     * @brief Builds and queues the latest batch only when the publisher can accept it.
     * @param batchBuilder Callback invoked synchronously after readiness and stop checks.
     * @return `true` when the callback was invoked and its batch was accepted.
     * @note Use this overload when building a batch commits local dirty-state bookkeeping.
     * @note The callback runs without the publisher mutex and may query the publisher.
     * Readiness is checked again before queuing; if Stop() runs during construction,
     * the callback may have run even though this method returns `false`.
     */
    bool SubmitLatest(BatchBuilder batchBuilder);

    /**
     * @brief Convenience overload building the command batch in place.
     * @param commands Commands representing the newest known external state.
     * @param sequence Optional caller-managed sequence identifier.
     * @return `true` when the batch was accepted by the publisher.
     */
    bool SubmitLatest(std::vector<mfd::UserCommand> commands, std::uint32_t sequence = 0);

    /**
     * @brief Blocks until the current send finishes and no immediately sendable batch remains.
     * @pre Must not be called from a send/error callback.
     * @note Flush waits for send attempts, not for delivery. When a send fails, its undelivered
     * commands are kept and merged with any batch accepted meanwhile. If a batch was accepted
     * while the failed send was in flight, the merged batch is sent again at once and Flush
     * waits for that attempt too. Otherwise the failed batch is retained, without retry, until
     * the next accepted submission; inspect LastError() after flushing.
     * @note A submission made from a send/error callback is merged and kept, but does not count
     * as accepted during the failed send: it waits for the next submission made outside the
     * callbacks, so a callback that submits on every failure cannot cause a retry loop.
     */
    void Flush();

    /**
     * @brief Requests worker shutdown and drops any unsent pending batch.
     * @note Concurrent/repeated calls are safe while the publisher remains alive.
     * From a send/error callback this only requests stop; an external Stop() or
     * the destructor joins the worker. Other callers wait for finalization.
     */
    void Stop();

    /**
     * @brief Returns the last initialization or send error observed by the publisher.
     * @return Human-readable error string, or an empty string when healthy.
     */
    std::string LastError() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_ {};
};
} // namespace mfd::client
