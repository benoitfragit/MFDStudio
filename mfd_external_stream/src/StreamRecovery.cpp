#include "StreamRecovery.h"
#include <mutex>
#include <vector>

namespace mfd::stream::detail
{
namespace
{
/** @brief One starving stream and the time of its latest refusal that only other streams can cure. */
struct StarvingMark
{
    const ReservationRecovery* owner = nullptr;
    std::uint64_t refusal = 0;
};
/** @brief Marks of every starving stream of the process; read by other receivers, so guarded. */
std::mutex marksMutex;
std::vector<StarvingMark> starvingMarks;
/** @brief A mark counts until kStarvingMarkLifetime after its refusal; a refusal stamped later than
 * @p now (another thread's clock read) still counts.
 */
bool Fresh(const StarvingMark& mark, const std::uint64_t now) noexcept
{
    return mark.refusal > now || now - mark.refusal <= kStarvingMarkLifetime;
}
/** @brief Counts fresh marks at @p now, ignoring the one of @p excluded. @pre marksMutex is held. */
std::uint32_t CountFreshMarks(const ReservationRecovery* excluded, const std::uint64_t now) noexcept
{
    std::uint32_t count = 0;
    for (const StarvingMark& mark : starvingMarks)
        if (mark.owner != excluded && Fresh(mark, now)) ++count;
    return count;
}
/** @brief Performs the reservation once; a refusal reports its shortfall instead of propagating. */
bool TryReserve(SupersedingReservation& reservation, std::uint64_t& shortfall)
{
    try
    {
        reservation.Reserve();
        return true;
    }
    catch (const BudgetUnavailable& refusal)
    {
        shortfall = refusal.Shortfall();
        return false;
    }
}
/** @brief A refusal is curable when releasing the given superseded bytes alone covers what was missing. */
bool CurableByRelease(const std::uint64_t shortfall, const std::uint64_t releasableBytes) noexcept
{
    return shortfall != 0 && shortfall <= releasableBytes;
}
} // namespace

bool operator==(const ReservationKey& left, const ReservationKey& right) noexcept
{
    return left.kind == right.kind && left.request == right.request;
}
bool operator!=(const ReservationKey& left, const ReservationKey& right) noexcept { return !(left == right); }

ReservationRecovery::~ReservationRecovery() { ClearStarving(); }
void ReservationRecovery::MarkStarving(const std::uint64_t refusal)
{
    const std::lock_guard<std::mutex> lock(marksMutex);
    for (StarvingMark& mark : starvingMarks)
    {
        if (mark.owner != this) continue;
        mark.refusal = refusal;
        return;
    }
    starvingMarks.push_back({this, refusal});
    marked_ = true;
}
void ReservationRecovery::ClearStarving()
{
    if (!marked_) return;
    const std::lock_guard<std::mutex> lock(marksMutex);
    for (std::size_t index = 0; index < starvingMarks.size(); ++index)
    {
        if (starvingMarks[index].owner != this) continue;
        starvingMarks[index] = starvingMarks.back();
        starvingMarks.pop_back();
        break;
    }
    marked_ = false;
}
bool ReservationRecovery::Starving(const std::uint64_t now) const
{
    if (!marked_) return false;
    const std::lock_guard<std::mutex> lock(marksMutex);
    for (const StarvingMark& mark : starvingMarks)
        if (mark.owner == this) return Fresh(mark, now);
    return false;
}
std::uint32_t StarvingStreams(const std::uint64_t now)
{
    const std::lock_guard<std::mutex> lock(marksMutex);
    return CountFreshMarks(nullptr, now);
}
void ReservationRecovery::ObserveWaiting(const bool reservationPending)
{
    if (!reservationPending) ClearStarving();
}
void ReservationRecovery::StopWaiting() { ClearStarving(); }
bool ReservationRecovery::Attempt(SupersedingReservation& reservation, ConfigurationRetry& retry,
                                  const std::uint64_t now)
{
    const ReservationKey key = reservation.Key();
    if (key != key_)
    {
        key_ = key;
        curableRefusals_ = 0;
    }
    std::uint64_t shortfall = 0;
    bool reserved = TryReserve(reservation, shortfall);
    // Undisplayed resources are discarded on success anyway: release them at once when that can help.
    const std::uint64_t undisplayedBytes = reservation.UndisplayedBytes();
    if (!reserved && undisplayedBytes != 0 &&
        CurableByRelease(shortfall, undisplayedBytes + reservation.DisplayedBytes()))
    {
        reservation.ReleaseUndisplayed();
        reserved = TryReserve(reservation, shortfall);
    }
    // The displayed image goes only after a persistent shortage, and never while the GPU may still use it.
    if (!reserved && RecordRefusal(shortfall, reservation.DisplayedBytes(), now) && reservation.DisplayedIdle())
    {
        reservation.RetireDisplayed();
        curableRefusals_ = 0;
        imageReleased_ = true;
        reserved = TryReserve(reservation, shortfall);
    }
    if (!reserved)
    {
        // Contention (zero shortfall) is transient and asks nothing of other streams.
        if (shortfall != 0 &&
            !CurableByRelease(shortfall, reservation.UndisplayedBytes() + reservation.DisplayedBytes()))
            MarkStarving(now);
        else ClearStarving();
        retry.Defer(now);
        return false;
    }
    ClearStarving();
    curableRefusals_ = 0;
    imageReleased_ = false;
    retry.Reset();
    return true;
}
bool ReservationRecovery::RecordRefusal(const std::uint64_t shortfall, const std::uint64_t displayedBytes,
                                        const std::uint64_t now) noexcept
{
    if (!CurableByRelease(shortfall, displayedBytes))
    {
        curableRefusals_ = 0;
        return false;
    }
    if (curableRefusals_ != 0 && now - lastRefusal_ > kRefusalStreakMaximumGap) curableRefusals_ = 0;
    lastRefusal_ = now;
    if (curableRefusals_ < kRetireSupersededAfterRefusals) ++curableRefusals_;
    return curableRefusals_ == kRetireSupersededAfterRefusals;
}

NextGenerationReservation::NextGenerationReservation(ReceiverGenerations& generations,
                                                     const std::uint64_t requestSerial) noexcept
    : generations_(generations), requestSerial_(requestSerial) {}
ReservationKey NextGenerationReservation::Key() const noexcept
{
    return {ReservationKind::Configuration, requestSerial_};
}
void NextGenerationReservation::Reserve() { generations_.CreateNext(); }
std::uint64_t NextGenerationReservation::UndisplayedBytes() const noexcept
{
    // A current generation that is not displayed has not been drawn since the fence that released its
    // display completed; a pending copy still reads it.
    if (generations_.DisplaysCurrent() || generations_.CopyPending()) return 0;
    return generations_.CurrentBytes();
}
void NextGenerationReservation::ReleaseUndisplayed()
{
    generations_.DestroyCurrent();
    generations_.WithdrawSharedHandles();
}
std::uint64_t NextGenerationReservation::DisplayedBytes() const noexcept
{
    const std::uint64_t retained = generations_.DisplaysRetained() ? generations_.RetainedBytes() : 0;
    return retained + (generations_.DisplaysCurrent() ? generations_.CurrentBytes() : 0);
}
bool NextGenerationReservation::DisplayedIdle()
{
    return !generations_.CopyPending() && generations_.DrawsCompleted();
}
void NextGenerationReservation::RetireDisplayed()
{
    const bool currentDisplayed = generations_.DisplaysCurrent();
    generations_.ReleaseDisplay();
    if (!currentDisplayed) return;
    generations_.DestroyCurrent();
    generations_.WithdrawSharedHandles();
}

FrameReservation::FrameReservation(ReceiverGenerations& generations, const std::uint32_t slot) noexcept
    : generations_(generations), slot_(slot) {}
ReservationKey FrameReservation::Key() const noexcept
{
    return {ReservationKind::FrameAcquisition, generations_.CurrentNumber()};
}
void FrameReservation::Reserve() { generations_.AcquireFrame(slot_); }
std::uint64_t FrameReservation::UndisplayedBytes() const noexcept { return 0; }
void FrameReservation::ReleaseUndisplayed() {}
std::uint64_t FrameReservation::DisplayedBytes() const noexcept
{
    return generations_.DisplaysRetained() ? generations_.RetainedBytes() : 0;
}
bool FrameReservation::DisplayedIdle() { return !generations_.CopyPending() && generations_.DrawsCompleted(); }
void FrameReservation::RetireDisplayed() { generations_.ReleaseDisplay(); }

bool YieldSupersededGeneration(ReceiverGenerations& generations, const ReservationRecovery& own, const bool visible,
                               const std::uint64_t now)
{
    if (visible || !generations.DisplaysRetained()) return false;
    std::uint32_t othersStarving = 0;
    {
        const std::lock_guard<std::mutex> lock(marksMutex);
        othersStarving = CountFreshMarks(&own, now);
    }
    if (othersStarving == 0) return false;
    if (generations.CopyPending() || !generations.DrawsCompleted()) return false;
    generations.ReleaseDisplay();
    return true;
}

const char* BudgetShortageDiagnostic(const bool hasImage, const bool imageReleased) noexcept
{
    if (hasImage)
        return "Temporary resource budget shortage (128 MiB); retry at most every 250 ms; retained image remains valid";
    if (imageReleased)
        return "Temporary resource budget shortage (128 MiB); retry at most every 250 ms; "
               "superseded image released to make room, waiting for memory";
    return "Temporary resource budget shortage (128 MiB); retry at most every 250 ms; no image is shown";
}
} // namespace mfd::stream::detail
