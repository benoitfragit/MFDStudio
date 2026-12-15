#pragma once
#include "StreamBudget.h"
#include <cstdint>

namespace mfd::stream::detail
{
/** @brief Consecutive refusals, each curable by releasing the displayed superseded resources, after which
 * those resources are retired: about one second at the 250 ms retry cadence. A shorter shortage keeps
 * the displayed image.
 */
constexpr std::uint32_t kRetireSupersededAfterRefusals = 4;
/** @brief A refusal arriving longer than this after the previous one starts a new streak (milliseconds):
 * four retry cadences, so a pause, a hidden period or an idle producer never completes an old streak.
 */
constexpr std::uint64_t kRefusalStreakMaximumGap = 1000;
/** @brief A starving mark counts for this long after the refusal that set it (milliseconds). A waiting stream
 * refreshes it at every 250 ms retry cadence, so four cadences without a refusal mean it stopped waiting;
 * readers apply the limit, so a stream that is no longer updated stops counting too.
 */
constexpr std::uint64_t kStarvingMarkLifetime = 1000;

/** @brief What a reservation allocates; a refusal streak never carries from one reservation to another. */
enum class ReservationKind : std::uint32_t { Configuration, FrameAcquisition };
/** @brief Identity of one reservation: its kind and the request (or generation) it serves. */
struct ReservationKey
{
    ReservationKind kind = ReservationKind::Configuration;
    std::uint64_t request = 0;
};
bool operator==(const ReservationKey& left, const ReservationKey& right) noexcept;
bool operator!=(const ReservationKey& left, const ReservationKey& right) noexcept;

/** @brief One reservation a receiver retries, and the superseded resources it may give back for it.
 * @note Superseded resources are discarded anyway once the reservation succeeds. Undisplayed ones are
 * never drawn and can go at once; displayed ones bridge the display and go only after a persistent shortage.
 */
class SupersedingReservation
{
public:
    virtual ~SupersedingReservation() = default;
    /** @brief Identifies the reservation across attempts. */
    virtual ReservationKey Key() const noexcept = 0;
    /** @brief Performs the allocation; throws BudgetUnavailable when the budget refuses it. */
    virtual void Reserve() = 0;
    /** @brief Returns the bytes ReleaseUndisplayed() would give back now: resources no draw and no copy uses. */
    virtual std::uint64_t UndisplayedBytes() const noexcept = 0;
    /** @brief Releases the undisplayed superseded resources. @pre UndisplayedBytes() is not zero. */
    virtual void ReleaseUndisplayed() = 0;
    /** @brief Returns the bytes RetireDisplayed() would give back now, or zero. */
    virtual std::uint64_t DisplayedBytes() const noexcept = 0;
    /** @brief Polls, without waiting, whether OpenGL and D3D11 work can still use the displayed resources.
     * @return True only when retiring them now cannot release a surface still in use.
     */
    virtual bool DisplayedIdle() = 0;
    /** @brief Releases the displayed superseded resources and the image they show. @pre DisplayedIdle(). */
    virtual void RetireDisplayed() = 0;
};

/** @brief Restores forward progress when a stream's own superseded resources block their replacement.
 * @note A refusal is curable when releasing superseded resources covers its shortfall. Undisplayed ones
 * are released at once. Displayed ones are retired after kRetireSupersededAfterRefusals consecutive
 * curable refusals of the same reservation, no further apart than kRefusalStreakMaximumGap, and only when
 * idle. Each release is followed by one retry within the same throttled attempt. Refusals that releasing
 * would not cure release nothing, and nothing waits for the GPU.
 */
class ReservationRecovery
{
public:
    ReservationRecovery() = default;
    /** @brief Withdraws this stream from the starving count. */
    ~ReservationRecovery();
    ReservationRecovery(const ReservationRecovery&) = delete;
    ReservationRecovery& operator=(const ReservationRecovery&) = delete;
    /** @brief Runs one throttled attempt and records its outcome in @p retry.
     * @param reservation Reservation to perform, with the resources it supersedes.
     * @param retry Throttle of the receiver; reset on success, deferred from @p now on refusal.
     * @param now Monotonic milliseconds of this attempt.
     * @return True when the reservation succeeded; false when the caller must wait for @p retry.
     * @pre retry.Ready(now).
     */
    bool Attempt(SupersedingReservation& reservation, ConfigurationRetry& retry, std::uint64_t now);
    /** @brief True after the displayed image was retired and the retry still failed, until a success. */
    bool ImageReleasedWithoutProgress() const noexcept { return imageReleased_; }
    /** @brief True when this stream holds a starving mark younger than kStarvingMarkLifetime at @p now.
     * @note A refusal that this stream's own superseded resources cannot cure sets or refreshes the mark;
     * a success, StopWaiting() or ObserveWaiting(false) and the destructor clear it.
     */
    bool Starving(std::uint64_t now) const;
    /** @brief Records, once per update, whether the stream still has a reservation to make.
     * @param reservationPending A producer request is outstanding, or the stream consumes frames.
     * @note Clears the starving mark when nothing is pending.
     */
    void ObserveWaiting(bool reservationPending);
    /** @brief Clears the starving mark: the stream will not attempt again (for example a failed endpoint). */
    void StopWaiting();
private:
    /** @brief Sets or refreshes this stream's starving mark with the time of the refusal. */
    void MarkStarving(std::uint64_t refusal);
    /** @brief Removes this stream's starving mark, if any. */
    void ClearStarving();
    /** @brief Counts one refusal of the displayed level.
     * @return True when the shortage is persistent and curable: the bound of consecutive curable refusals is reached.
     */
    bool RecordRefusal(std::uint64_t shortfall, std::uint64_t displayedBytes, std::uint64_t now) noexcept;
    ReservationKey key_;
    std::uint64_t lastRefusal_ = 0;
    std::uint32_t curableRefusals_ = 0;
    bool imageReleased_ = false;
    /** @brief This stream has an entry in the process-wide mark list; only its own thread changes it. */
    bool marked_ = false;
};

/** @brief Number of streams of this process holding a starving mark younger than kStarvingMarkLifetime at
 * @p now. Shared accounting observation, like ReservedStreamBytes().
 * @param now Monotonic milliseconds of the caller, on the same clock as the refusals.
 */
std::uint32_t StarvingStreams(std::uint64_t now);

/** @brief The receiver state that the reservation adapters read and change.
 * @note Implemented by the receiver with one-line forwards, so the choices below stay testable without a GPU.
 */
class ReceiverGenerations
{
public:
    virtual ~ReceiverGenerations() = default;
    /** @brief Returns the bytes the current generation holds in the budget, CPU fallback included, or zero. */
    virtual std::uint64_t CurrentBytes() const noexcept = 0;
    /** @brief Returns the bytes the retained generation holds in the budget, or zero. */
    virtual std::uint64_t RetainedBytes() const noexcept = 0;
    /** @brief Returns the number of the current generation, or zero without one. */
    virtual std::uint64_t CurrentNumber() const noexcept = 0;
    /** @brief True when the displayed image comes from the current generation. */
    virtual bool DisplaysCurrent() const noexcept = 0;
    /** @brief True when the displayed image comes from the retained generation. */
    virtual bool DisplaysRetained() const noexcept = 0;
    /** @brief True while a D3D11 copy of the current generation is pending. */
    virtual bool CopyPending() const noexcept = 0;
    /** @brief Polls, without waiting, the fence of the last frame that drew the displayed image. */
    virtual bool DrawsCompleted() = 0;
    /** @brief Builds the generation the producer requests and keeps it aside; throws BudgetUnavailable. */
    virtual void CreateNext() = 0;
    /** @brief Acquires the given slot of the current generation; throws BudgetUnavailable. */
    virtual void AcquireFrame(std::uint32_t slot) = 0;
    /** @brief Releases the displayed surface and the retained generation, if any. */
    virtual void ReleaseDisplay() = 0;
    /** @brief Destroys the current generation. @pre It is not displayed. */
    virtual void DestroyCurrent() = 0;
    /** @brief Stops advertising the share handles of the published (current) generation. */
    virtual void WithdrawSharedHandles() = 0;
};

/** @brief Construction of the generation a producer request needs. It supersedes the current generation
 * (undisplayed, or displayed) and the retained one.
 */
class NextGenerationReservation final : public SupersedingReservation
{
public:
    /** @param generations Receiver state. @param requestSerial Producer request this generation serves. */
    NextGenerationReservation(ReceiverGenerations& generations, std::uint64_t requestSerial) noexcept;
    ReservationKey Key() const noexcept override;
    void Reserve() override;
    std::uint64_t UndisplayedBytes() const noexcept override;
    void ReleaseUndisplayed() override;
    std::uint64_t DisplayedBytes() const noexcept override;
    bool DisplayedIdle() override;
    void RetireDisplayed() override;
private:
    ReceiverGenerations& generations_;
    std::uint64_t requestSerial_;
};

/** @brief Acquisition of the newest frame of the current generation; it supersedes the retained one. */
class FrameReservation final : public SupersedingReservation
{
public:
    /** @param generations Receiver state. @param slot Completed slot of the current generation to acquire. */
    FrameReservation(ReceiverGenerations& generations, std::uint32_t slot) noexcept;
    ReservationKey Key() const noexcept override;
    void Reserve() override;
    /** @brief Always zero: a frame acquisition never supersedes an undisplayed generation. */
    std::uint64_t UndisplayedBytes() const noexcept override;
    /** @brief Never called, since UndisplayedBytes() is zero; releases nothing. */
    void ReleaseUndisplayed() override;
    std::uint64_t DisplayedBytes() const noexcept override;
    bool DisplayedIdle() override;
    void RetireDisplayed() override;
private:
    ReceiverGenerations& generations_;
    std::uint32_t slot_;
};

/** @brief Lets a hidden stream give back the superseded generation it keeps for display while another
 * stream starves: only the retained generation (a newer current one exists), only while hidden (nothing
 * draws it), and only once idle (draw fence completed, no copy pending). Never waits for the GPU.
 * @param generations Receiver state of the hidden stream.
 * @param own Recovery of the same stream; its own starvation does not count as another stream's.
 * @param visible False when the stream is hidden; a visible stream, paused or not, keeps its image.
 * @param now Monotonic milliseconds of this update; marks older than kStarvingMarkLifetime do not count.
 * @return True when the retained generation was released.
 */
bool YieldSupersededGeneration(ReceiverGenerations& generations, const ReservationRecovery& own, bool visible,
                               std::uint64_t now);

/** @brief Status text of a stream waiting for budget, true to what is on screen.
 * @param hasImage The stream still shows an image.
 * @param imageReleased The displayed image was retired to make room and the retry still failed.
 * @return A static diagnostic string.
 */
const char* BudgetShortageDiagnostic(bool hasImage, bool imageReleased) noexcept;
} // namespace mfd::stream::detail
