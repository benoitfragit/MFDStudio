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

#include <cstddef>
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
 * @note At most one unsent batch is kept. A newer batch of the same mapping hash is
 * merged into it, and an undelivered command is dropped only when the newer batch
 * supersedes it: reticle, container, window-display and strobe updates are deltas
 * merged field by field (the newer value wins), the latest page activation and the
 * latest view of each page spelling win, widget commands stay in order.
 *
 * @note Coalescing keeps values exact: every target ends with the values the accepted
 * batches give it when applied one by one, in submission order. Intermediate states
 * may be skipped. Commands are folded only where the publisher can prove the values
 * are the same; everything else keeps its submission order. Two pre-existing limits
 * remain. Dynamic reticles created in one unsent batch may be created in another order,
 * so reticles of one template may be drawn in another order. A strobe position update
 * reads the dynamic reticle positions of that moment (strobe magnet), and strobe
 * updates are sent after the dynamic reticle commands of the unsent batch.
 *
 * @note A batch submitted when nothing is unsent (nothing pending, nothing being sent)
 * is always accepted, whatever its size, and sent as consecutive batches of at most
 * 512 work units. A batch merged into a non-empty unsent batch is accepted only when
 * the merge stays within kMaxUnsentWorkUnits work units, the part being sent included,
 * and within 4096 widget commands. So the unsent batch holds at most the larger of
 * kMaxUnsentWorkUnits and the largest batch accepted while nothing was unsent, plus,
 * behind it, the batches built by BatchBuilder submissions that a limit refused (see
 * SubmitLatest()). Those are kept together as one batch; once one is kept, only the
 * builders already running can add theirs, so they are bounded by the concurrent builders.
 *
 * @note Dynamic reticle lifecycle actions (create/update from template and remove)
 * are preserved across pending-batch replacement to keep a coherent dynamic
 * reticle state between sends.
 *
 * @note Dynamic reticle upserts are deltas too: an undelivered upsert is merged
 * field by field into a newer upsert of the same reticle instance and template,
 * the newer value winning. Two upserts use another template only when both name it
 * differently or both give different generated ids; a template named in one and
 * identified by id only in the other is the same one.
 *
 * @note A removal is a lifecycle barrier. A removal followed by an upsert of the
 * same reticle is sent as the removal then the upsert, so the runtime recreates the
 * reticle from its template; deltas of the removed instance are dropped. When an
 * undelivered upsert is followed by a removal, an upsert of that reticle that only
 * hides it is kept ahead of the removal, so the removal finds an instance even if
 * the runtime never received the creation, and no part of a split batch shows it.
 * A reticle keeps at most one removal in the unsent batch: removal, recreation,
 * removal and recreation reduce to the removal and the last recreation.
 *
 * @note Commands are merged per addressing: same page name or page id, same target
 * name or generated id, names compared as the runtime compares them. Addressings the
 * publisher cannot prove distinct (see the handbook, "Generated API") keep their
 * submission order, however many changes of addressing the unsent batch holds: the
 * cap, not a fold, bounds them. Set-level commands and page views, which are
 * complete states, keep the latest command of each spelling, in the order of those
 * latest commands.
 */
class MFD_CLIENT_API LatestBatchPublisher
{
public:
    /** @brief Callback used by tests or custom integrations to send one batch. */
    using SendFunction = std::function<bool(const mfd::CommandBatch&)>;
    /** @brief Callback returning the last transport-specific error string. */
    using ErrorFunction = std::function<std::string()>;
    /**
     * @brief Callback building a batch, invoked only when the publisher takes submissions;
     * its batch is then never refused by a limit (see SubmitLatest(BatchBuilder)).
     */
    using BatchBuilder = std::function<mfd::CommandBatch()>;

    /**
     * @brief Most work units the unsent batch may hold: the pending batch plus the part being sent.
     * @note One work unit per command, one per entry of a bulk dynamic upsert (the runtime
     * work-unit contract). The value equals the reticle budget of one runtime document (16384
     * page reticles, strobes and templates) and four bulk upserts of 4096 dynamic reticles. It
     * bounds the growth of the unsent batch by merging, and the cost of one merge; it is not
     * an upper bound on what a client can address. A larger batch submitted when nothing is
     * unsent is accepted and sent whole.
     */
    static constexpr std::size_t kMaxUnsentWorkUnits = 16384U;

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
     * @brief Queues the latest realtime batch, merged with any older pending unsent batch.
     * @param batch Batch representing the newest known external state.
     * @return `true` when the batch was accepted by the publisher.
     * @note A batch submitted when nothing is unsent is always accepted. Merged into a non-empty
     * unsent batch, a batch is refused when the 4096 widget commands queued or in flight would be
     * exceeded, or when the merge would leave more than kMaxUnsentWorkUnits work units unsent.
     * A batch the unsent batch absorbs exactly, or one that replaces it (a window reset, another
     * mapping hash) and fits, is accepted at the cap. While a batch kept for a BatchBuilder
     * waits, every submission is refused. A refused batch leaves the unsent batch as it was:
     * nothing of it is kept, LastError() says why, and the caller still owns it: submitting it
     * again is accepted once nothing is unsent, that is once the unsent batch and any kept batch
     * are delivered and no other submission has been accepted meanwhile.
     * If a failed batch is then waiting for a submission, a refusal triggers one retry of it,
     * so the unsent batch drains once the transport recovers. Refusals from send/error callbacks
     * do not.
     */
    bool SubmitLatest(mfd::CommandBatch batch);

    /**
     * @brief Builds and queues the latest batch; a built batch is never refused by a limit.
     * @param batchBuilder Callback invoked synchronously after readiness and stop checks.
     * @return `true` when the callback was invoked and its batch was accepted.
     * @note Use this overload when building a batch commits local dirty-state bookkeeping.
     * A built batch that the widget limit or the unsent-batch cap would refuse is kept whole
     * behind the unsent batch and sent once that is delivered; until then, every submission is
     * refused, through this overload before its callback runs, so that the client's staged
     * changes stay unsent and are built again by a later submission, as long as the client does
     * not clear them: the generated UI keeps them across `Run()` after a refused submission.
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
    // Submission rules, defined with Impl in the implementation file.
    friend struct LatestBatchPublisherSubmission;
    std::unique_ptr<Impl> impl_ {};
};
} // namespace mfd::client
