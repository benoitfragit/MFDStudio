/** @file @brief Forward progress of stream reservations that their own superseded resources block (RS-04).
 * @note The production adapters (NextGenerationReservation, FrameReservation) and ReservationRecovery run
 * against a budget model of the receiver: every generation is a real budget reservation, only the GPU
 * objects are modelled.
 */
#include "StreamRecovery.h"
#include "StreamProtocol.h"
#include <gtest/gtest.h>
#include <memory>
#include <string>
#include <vector>

namespace
{
using mfd::stream::detail::BudgetShortageDiagnostic;
using mfd::stream::detail::BudgetUnavailable;
using mfd::stream::detail::ConfigurationRetry;
using mfd::stream::detail::FrameReservation;
using mfd::stream::detail::MemoryReservation;
using mfd::stream::detail::NextGenerationReservation;
using mfd::stream::detail::ReceiverGenerations;
using mfd::stream::detail::ReservationKey;
using mfd::stream::detail::ReservationKind;
using mfd::stream::detail::ReservationRecovery;
using mfd::stream::detail::ReservedStreamBytes;
using mfd::stream::detail::StarvingStreams;
using mfd::stream::detail::SupersedingReservation;
using mfd::stream::detail::YieldSupersededGeneration;
using mfd::stream::detail::kRefusalStreakMaximumGap;
using mfd::stream::detail::kStarvingMarkLifetime;
using mfd::stream::detail::kRetireSupersededAfterRefusals;
using mfd::stream::detail::kStreamMemoryBudget;

/** @brief Three shared 1920 x 1080 surfaces: one direct generation, or one CPU readback. */
constexpr std::uint64_t kFullHdSurfaces = 1920ULL * 1080 * 4 * mfd::stream::detail::kSlotCount;
/** @brief Three shared 640 x 360 surfaces. */
constexpr std::uint64_t kSmallSurfaces = 640ULL * 360 * 4 * mfd::stream::detail::kSlotCount;
constexpr std::uint64_t kFrameMilliseconds = 16;
/** @brief Ten seconds of frames: forty throttled attempts, ten times the recovery bound. */
constexpr std::uint64_t kScenarioMilliseconds = 10000;
constexpr std::uint64_t kRequestSerial = 7;
constexpr std::uint32_t kLatestSlot = 1;

std::unique_ptr<MemoryReservation> ReserveOrNothing(const std::uint64_t bytes)
{
    return bytes ? std::make_unique<MemoryReservation>(bytes) : nullptr;
}

/** @brief Which generation supplies the displayed image. */
enum class Shown { Nothing, Current, Retained };
/** @brief What the receiver is waiting for: a producer request, or the newest frame. */
enum class Pending { Configuration, Frame };

/** @brief Budget model of one receiver, driven like StreamReceiver::Impl drives its generations.
 * @note Tick() mirrors the two production call sites: the throttle check, then one
 * ReservationRecovery::Attempt with the production adapter of the pending operation.
 */
class ReceiverModel final : public ReceiverGenerations
{
public:
    ReceiverModel(const Pending pending, const std::uint64_t currentBytes, const std::uint64_t retainedBytes,
                  const Shown shown)
        : current_(ReserveOrNothing(currentBytes)), retained_(ReserveOrNothing(retainedBytes)),
          pending_(pending), shown_(shown) {}
    /** @brief Bytes the pending operation allocates: generation then readback, or one readback. */
    void Request(const std::uint64_t firstBytes, const std::uint64_t secondBytes = 0)
    {
        firstBytes_ = firstBytes;
        secondBytes_ = secondBytes;
    }
    void SetCopyPending(const bool pending) noexcept { copyPending_ = pending; }
    void SetDrawsCompleted(const bool completed) noexcept { drawsCompleted_ = completed; }
    void SetVisible(const bool visible) noexcept { visible_ = visible; }
    /** @brief False once the receiver has nothing left to reserve: producer gone, not consuming. */
    void SetWaiting(const bool waiting) noexcept { waiting_ = waiting; }
    /** @brief End of the receiver's update: mirrors the production call of every update. */
    void Yield(const std::uint64_t now) { YieldSupersededGeneration(*this, recovery_, visible_, now); }
    /** @brief One rendered frame of the receiver: the throttled attempt, then whether it still waits. */
    void Tick(const std::uint64_t now)
    {
        // As in StreamReceiver::Update: an outstanding request is read before the attempt, and a stream
        // waiting for frames keeps consuming after a successful acquisition.
        const bool reservationPending = waiting_ && (pending_ == Pending::Frame || !granted_);
        if (waiting_ && !granted_ && retry_.Ready(now)) Attempt(now);
        recovery_.ObserveWaiting(reservationPending);
    }
    /** @brief Mirrors the production call site of the pending operation. */
    void Attempt(const std::uint64_t now)
    {
        now_ = now;
        ++attempts_;
        if (pending_ == Pending::Configuration)
        {
            NextGenerationReservation reservation(*this, kRequestSerial);
            granted_ = recovery_.Attempt(reservation, retry_, now);
        }
        else
        {
            FrameReservation reservation(*this, kLatestSlot);
            granted_ = recovery_.Attempt(reservation, retry_, now);
        }
    }
    /** @brief Mirrors StreamReceiver::Impl::Fail: a failed endpoint waits for nothing. */
    void Fail() noexcept { recovery_.StopWaiting(); }
    std::string Diagnostic() const
    { return BudgetShortageDiagnostic(ShowsImage(), recovery_.ImageReleasedWithoutProgress()); }

    std::uint64_t CurrentBytes() const noexcept override
    { return (current_ ? current_->Bytes() : 0) + (currentReadback_ ? currentReadback_->Bytes() : 0); }
    std::uint64_t RetainedBytes() const noexcept override { return retained_ ? retained_->Bytes() : 0; }
    std::uint64_t CurrentNumber() const noexcept override { return current_ ? 2 : 0; }
    bool DisplaysCurrent() const noexcept override { return shown_ == Shown::Current && current_; }
    bool DisplaysRetained() const noexcept override { return shown_ == Shown::Retained && retained_; }
    bool CopyPending() const noexcept override { return copyPending_; }
    bool DrawsCompleted() override
    {
        ++drawPolls_;
        return drawsCompleted_;
    }
    void CreateNext() override
    {
        auto generation = std::make_unique<MemoryReservation>(firstBytes_);
        auto readback = ReserveOrNothing(secondBytes_);
        next_ = std::move(generation);
        nextReadback_ = std::move(readback);
    }
    void AcquireFrame(const std::uint32_t slot) override
    {
        currentReadback_ = std::make_unique<MemoryReservation>(firstBytes_);
        acquiredSlot_ = slot;
    }
    void ReleaseDisplay() override
    {
        if (shown_ == Shown::Nothing) return;
        ++displayReleases_;
        shown_ = Shown::Nothing;
        retained_.reset();
    }
    void DestroyCurrent() override
    {
        if (DisplaysCurrent()) destroyedWhileDisplayed_ = true;
        current_.reset();
        currentReadback_.reset();
    }
    void WithdrawSharedHandles() override { handlesPublished_ = false; }

    bool Granted() const noexcept { return granted_; }
    /** @brief Starving at the time of the last attempt. */
    bool Starving() const { return recovery_.Starving(now_); }
    bool ShowsImage() const noexcept { return DisplaysCurrent() || DisplaysRetained(); }
    bool HoldsCurrent() const noexcept { return current_ != nullptr; }
    bool HandlesPublished() const noexcept { return handlesPublished_; }
    bool DestroyedWhileDisplayed() const noexcept { return destroyedWhileDisplayed_; }
    unsigned int Attempts() const noexcept { return attempts_; }
    unsigned int DisplayReleases() const noexcept { return displayReleases_; }
    unsigned int DrawPolls() const noexcept { return drawPolls_; }
    std::uint32_t AcquiredSlot() const noexcept { return acquiredSlot_; }
private:
    std::unique_ptr<MemoryReservation> current_;
    std::unique_ptr<MemoryReservation> currentReadback_;
    std::unique_ptr<MemoryReservation> retained_;
    std::unique_ptr<MemoryReservation> next_;
    std::unique_ptr<MemoryReservation> nextReadback_;
    ConfigurationRetry retry_;
    ReservationRecovery recovery_;
    Pending pending_;
    Shown shown_;
    std::uint64_t now_ = 0;
    std::uint64_t firstBytes_ = 0;
    std::uint64_t secondBytes_ = 0;
    std::uint32_t acquiredSlot_ = mfd::stream::detail::kNoSlot;
    unsigned int attempts_ = 0;
    unsigned int displayReleases_ = 0;
    unsigned int drawPolls_ = 0;
    bool copyPending_ = false;
    bool drawsCompleted_ = true;
    bool visible_ = true;
    bool waiting_ = true;
    bool granted_ = false;
    bool handlesPublished_ = true;
    bool destroyedWhileDisplayed_ = false;
};

/** @brief Renders frames from @p first (inclusive) to @p last (exclusive), updating every receiver in order. */
void RunFrames(const std::vector<ReceiverModel*>& receivers, const std::uint64_t first, const std::uint64_t last)
{
    for (std::uint64_t now = first; now < last; now += kFrameMilliseconds)
        for (ReceiverModel* receiver : receivers) receiver->Tick(now);
}
/** @brief Renders frames: the growing stream retries, then the passive one ends its update. */
void RunWithPassiveStream(ReceiverModel& growing, ReceiverModel& passive, const std::uint64_t first,
                          const std::uint64_t last)
{
    for (std::uint64_t now = first; now < last; now += kFrameMilliseconds)
    {
        growing.Tick(now);
        passive.Yield(now);
    }
}
/** @brief Renders frames of one receiver until it has made @p attempts attempts or the scenario time is over.
 * @return The time of the next frame.
 */
std::uint64_t RunUntilAttempts(ReceiverModel& receiver, const unsigned int attempts)
{
    std::uint64_t now = 0;
    for (; now < kScenarioMilliseconds && receiver.Attempts() < attempts; now += kFrameMilliseconds)
        receiver.Tick(now);
    return now;
}

// RS-04: four 1080p direct streams; stream A was reconfigured, so it holds its displayed old generation
// and its new one, whose first WGL lock fails. The CPU readback fits only once the old generation goes.
TEST(ExternalStreamBudgetRecovery, ReadbackBlockedOnlyByTheRetainedGenerationRetiresItAndProgresses)
{
    ASSERT_EQ(ReservedStreamBytes(), 0U);
    {
        const MemoryReservation streamB(kFullHdSurfaces);
        const MemoryReservation streamC(kFullHdSurfaces);
        const MemoryReservation streamD(kFullHdSurfaces);
        ReceiverModel streamA(Pending::Frame, kFullHdSurfaces, kFullHdSurfaces, Shown::Retained);
        streamA.Request(kFullHdSurfaces);
        ASSERT_EQ(ReservedStreamBytes(), 5 * kFullHdSurfaces);
        ASSERT_GT(ReservedStreamBytes() + kFullHdSurfaces, kStreamMemoryBudget);

        RunFrames({&streamA}, 0, kScenarioMilliseconds);

        EXPECT_TRUE(streamA.Granted()) << "still refused after " << streamA.Attempts() << " throttled attempts";
        EXPECT_EQ(streamA.Attempts(), kRetireSupersededAfterRefusals);
        EXPECT_EQ(streamA.DisplayReleases(), 1U);
        EXPECT_EQ(streamA.AcquiredSlot(), kLatestSlot);
        EXPECT_TRUE(streamA.HoldsCurrent());
        EXPECT_TRUE(streamA.HandlesPublished());
        EXPECT_EQ(ReservedStreamBytes(), 5 * kFullHdSurfaces);
    }
    EXPECT_EQ(ReservedStreamBytes(), 0U);
}

// Stream A waits for its CPU readback behind a retained generation while stream B is reconfigured behind
// its displayed current generation. Both recover within the bound; C and D are never touched.
TEST(ExternalStreamBudgetRecovery, SeveralStreamsWithRetainedGenerationsAllReachTheirFinalConfiguration)
{
    ASSERT_EQ(ReservedStreamBytes(), 0U);
    {
        ReceiverModel streamA(Pending::Frame, kFullHdSurfaces, kFullHdSurfaces, Shown::Retained);
        streamA.Request(kFullHdSurfaces);
        ReceiverModel streamB(Pending::Configuration, kFullHdSurfaces, 0, Shown::Current);
        streamB.Request(kFullHdSurfaces);
        const MemoryReservation streamC(kFullHdSurfaces);
        const MemoryReservation streamD(kFullHdSurfaces);
        ASSERT_EQ(ReservedStreamBytes(), 5 * kFullHdSurfaces);

        RunFrames({&streamA, &streamB}, 0, kScenarioMilliseconds);

        EXPECT_TRUE(streamA.Granted()) << "A still refused after " << streamA.Attempts() << " attempts";
        EXPECT_TRUE(streamB.Granted()) << "B still refused after " << streamB.Attempts() << " attempts";
        EXPECT_EQ(streamA.Attempts(), kRetireSupersededAfterRefusals);
        EXPECT_EQ(streamB.Attempts(), kRetireSupersededAfterRefusals);
        EXPECT_EQ(streamB.DisplayReleases(), 1U);
        EXPECT_FALSE(streamB.HoldsCurrent());
        EXPECT_FALSE(streamB.DestroyedWhileDisplayed());
        EXPECT_FALSE(streamB.HandlesPublished());
        // Final configuration: A direct surfaces + readback, B new generation, C, D.
        EXPECT_EQ(ReservedStreamBytes(), 5 * kFullHdSurfaces);
    }
    EXPECT_EQ(ReservedStreamBytes(), 0U);
}

// R4A-03: the undisplayed current generation alone covers the shortfall. It is released at once and the
// retained generation keeps the image on screen.
TEST(ExternalStreamBudgetRecovery, ReconfigurationReleasesTheUndisplayedGenerationBeforeTheDisplayedOne)
{
    ASSERT_EQ(ReservedStreamBytes(), 0U);
    {
        ReceiverModel stream(Pending::Configuration, kFullHdSurfaces, kFullHdSurfaces, Shown::Retained);
        stream.Request(kFullHdSurfaces);
        const MemoryReservation pressure(kStreamMemoryBudget - 2 * kFullHdSurfaces - kFullHdSurfaces / 2);

        RunFrames({&stream}, 0, kScenarioMilliseconds);

        EXPECT_TRUE(stream.Granted());
        EXPECT_EQ(stream.Attempts(), 1U);
        EXPECT_EQ(stream.DisplayReleases(), 0U);
        EXPECT_TRUE(stream.ShowsImage());
        EXPECT_FALSE(stream.HoldsCurrent());
        EXPECT_FALSE(stream.HandlesPublished());
        EXPECT_EQ(stream.DrawPolls(), 0U);
    }
    EXPECT_EQ(ReservedStreamBytes(), 0U);
}

// An undisplayed generation that a D3D11 copy still reads is not released, and neither is a displayed one.
TEST(ExternalStreamBudgetRecovery, PendingCopyBlocksEveryReleaseOfAReconfiguration)
{
    ASSERT_EQ(ReservedStreamBytes(), 0U);
    {
        ReceiverModel undisplayed(Pending::Configuration, kFullHdSurfaces, kFullHdSurfaces, Shown::Retained);
        undisplayed.Request(kFullHdSurfaces);
        ReceiverModel displayed(Pending::Configuration, kFullHdSurfaces, 0, Shown::Current);
        displayed.Request(kFullHdSurfaces);
        const MemoryReservation pressure(kStreamMemoryBudget - ReservedStreamBytes() - kFullHdSurfaces / 2);
        undisplayed.SetCopyPending(true);
        displayed.SetCopyPending(true);

        RunFrames({&undisplayed, &displayed}, 0, kScenarioMilliseconds);

        EXPECT_FALSE(undisplayed.Granted());
        EXPECT_TRUE(undisplayed.HoldsCurrent());
        EXPECT_EQ(undisplayed.DisplayReleases(), 0U);
        EXPECT_FALSE(displayed.Granted());
        EXPECT_TRUE(displayed.HoldsCurrent());
        EXPECT_EQ(displayed.DisplayReleases(), 0U);
        EXPECT_TRUE(displayed.HandlesPublished());
    }
    EXPECT_EQ(ReservedStreamBytes(), 0U);
}

// The displayed frame belongs to the current generation itself: releasing nothing can make room, so the
// image stays, retries keep their cadence, and the readback succeeds as soon as other memory is released.
TEST(ExternalStreamBudgetRecovery, SustainedPressureWithNothingToRetireKeepsTheImageAndRecoversWhenItFits)
{
    ASSERT_EQ(ReservedStreamBytes(), 0U);
    {
        ReceiverModel stream(Pending::Frame, kFullHdSurfaces, 0, Shown::Current);
        stream.Request(kFullHdSurfaces);
        auto pressure = std::make_unique<MemoryReservation>(kStreamMemoryBudget - kFullHdSurfaces - kFullHdSurfaces / 2);

        RunFrames({&stream}, 0, kScenarioMilliseconds);

        EXPECT_FALSE(stream.Granted());
        EXPECT_EQ(stream.DisplayReleases(), 0U);
        EXPECT_EQ(stream.DrawPolls(), 0U);
        // 16 ms frames and a 250 ms cadence: attempts at 0, 256, 512, ... 9984 ms.
        EXPECT_EQ(stream.Attempts(), 40U);
        EXPECT_EQ(stream.Diagnostic(), BudgetShortageDiagnostic(true, false));

        pressure.reset();
        RunFrames({&stream}, kScenarioMilliseconds, 2 * kScenarioMilliseconds);
        EXPECT_TRUE(stream.Granted());
        EXPECT_EQ(stream.Attempts(), 41U);
    }
    EXPECT_EQ(ReservedStreamBytes(), 0U);
}

// A retained generation smaller than the shortfall would be released for nothing: it is kept.
TEST(ExternalStreamBudgetRecovery, RetainedGenerationThatCannotCoverTheShortfallIsKept)
{
    ASSERT_EQ(ReservedStreamBytes(), 0U);
    {
        ReceiverModel stream(Pending::Frame, 0, kSmallSurfaces, Shown::Retained);
        stream.Request(kFullHdSurfaces);
        auto pressure = std::make_unique<MemoryReservation>(
            kStreamMemoryBudget - kSmallSurfaces - (kFullHdSurfaces - kSmallSurfaces - 1));

        RunFrames({&stream}, 0, kScenarioMilliseconds);

        EXPECT_FALSE(stream.Granted());
        EXPECT_EQ(stream.DisplayReleases(), 0U);
        EXPECT_TRUE(stream.ShowsImage());

        pressure.reset();
        RunFrames({&stream}, kScenarioMilliseconds, 2 * kScenarioMilliseconds);
        EXPECT_TRUE(stream.Granted());
        EXPECT_EQ(stream.DisplayReleases(), 0U);
    }
    EXPECT_EQ(ReservedStreamBytes(), 0U);
}

// A shortage that clears before the bound never costs the displayed image.
TEST(ExternalStreamBudgetRecovery, TemporaryShortageKeepsTheDisplayedImage)
{
    ASSERT_EQ(ReservedStreamBytes(), 0U);
    {
        ReceiverModel stream(Pending::Frame, kFullHdSurfaces, kFullHdSurfaces, Shown::Retained);
        stream.Request(kFullHdSurfaces);
        auto pressure = std::make_unique<MemoryReservation>(kStreamMemoryBudget - 3 * kFullHdSurfaces + kFullHdSurfaces / 2);
        const std::uint64_t now = RunUntilAttempts(stream, kRetireSupersededAfterRefusals - 1);
        ASSERT_EQ(stream.Attempts(), kRetireSupersededAfterRefusals - 1);
        pressure.reset();

        RunFrames({&stream}, now, now + kScenarioMilliseconds);

        EXPECT_TRUE(stream.Granted());
        EXPECT_EQ(stream.Attempts(), kRetireSupersededAfterRefusals);
        EXPECT_EQ(stream.DisplayReleases(), 0U);
        EXPECT_TRUE(stream.ShowsImage());
    }
    EXPECT_EQ(ReservedStreamBytes(), 0U);
}

// The last draw of the image is not proven complete (GL fence pending): nothing is released and nothing
// waits; the first attempt that finds the fence complete retires the image and succeeds.
TEST(ExternalStreamBudgetRecovery, SupersededImageStillInUseIsRetiredOnlyOnceIdle)
{
    ASSERT_EQ(ReservedStreamBytes(), 0U);
    {
        ReceiverModel stream(Pending::Frame, kFullHdSurfaces, kFullHdSurfaces, Shown::Retained);
        stream.Request(kFullHdSurfaces);
        const MemoryReservation pressure(kStreamMemoryBudget - 3 * kFullHdSurfaces + kFullHdSurfaces / 2);
        stream.SetDrawsCompleted(false);
        const std::uint64_t now = RunUntilAttempts(stream, kRetireSupersededAfterRefusals + 2);
        EXPECT_FALSE(stream.Granted());
        EXPECT_EQ(stream.DisplayReleases(), 0U);
        EXPECT_TRUE(stream.ShowsImage());
        EXPECT_EQ(stream.DrawPolls(), 3U);

        stream.SetDrawsCompleted(true);
        RunFrames({&stream}, now, now + kScenarioMilliseconds);

        EXPECT_TRUE(stream.Granted());
        EXPECT_EQ(stream.DisplayReleases(), 1U);
        EXPECT_EQ(stream.Attempts(), kRetireSupersededAfterRefusals + 3);
    }
    EXPECT_EQ(ReservedStreamBytes(), 0U);
}

// R4A-05: the generation step fits once the displayed generation is retired, its CPU readback does not.
// The status must say the image was released, not that it remains valid; a success clears that state.
TEST(ExternalStreamBudgetRecovery, ReleasedImageWithAFailedRetryIsReportedAsReleased)
{
    ASSERT_EQ(ReservedStreamBytes(), 0U);
    {
        ReceiverModel stream(Pending::Configuration, kFullHdSurfaces, 0, Shown::Current);
        stream.Request(kFullHdSurfaces, kFullHdSurfaces);
        auto pressure = std::make_unique<MemoryReservation>(kStreamMemoryBudget - kFullHdSurfaces - kFullHdSurfaces / 2);
        const std::uint64_t now = RunUntilAttempts(stream, kRetireSupersededAfterRefusals);

        EXPECT_FALSE(stream.Granted());
        EXPECT_EQ(stream.DisplayReleases(), 1U);
        EXPECT_FALSE(stream.ShowsImage());
        EXPECT_EQ(stream.Diagnostic(), BudgetShortageDiagnostic(false, true));
        EXPECT_EQ(stream.Diagnostic().find("remains valid"), std::string::npos) << stream.Diagnostic();

        pressure.reset();
        RunFrames({&stream}, now, now + kScenarioMilliseconds);
        EXPECT_TRUE(stream.Granted());
        EXPECT_EQ(stream.Diagnostic(), BudgetShortageDiagnostic(false, false));
    }
    EXPECT_EQ(ReservedStreamBytes(), 0U);
}

// R4D-03: a shortfall that neither level can cover releases nothing, not even the undisplayed generation.
TEST(ExternalStreamBudgetRecovery, IncurableShortfallKeepsTheUndisplayedGenerationAndItsHandles)
{
    ASSERT_EQ(ReservedStreamBytes(), 0U);
    {
        ReceiverModel stream(Pending::Configuration, kSmallSurfaces, kSmallSurfaces, Shown::Retained);
        stream.Request(kFullHdSurfaces);
        const MemoryReservation pressure(kStreamMemoryBudget - ReservedStreamBytes());

        RunFrames({&stream}, 0, kScenarioMilliseconds);

        EXPECT_FALSE(stream.Granted());
        EXPECT_EQ(stream.Attempts(), 40U);
        EXPECT_TRUE(stream.HoldsCurrent());
        EXPECT_TRUE(stream.HandlesPublished());
        EXPECT_EQ(stream.DisplayReleases(), 0U);
        EXPECT_TRUE(stream.Starving());
    }
    EXPECT_EQ(ReservedStreamBytes(), 0U);
    EXPECT_EQ(StarvingStreams(0), 0U);
}

// R4D-03: a shortfall between the undisplayed bytes and both levels: the undisplayed generation goes at
// once, the displayed one only after the bound.
TEST(ExternalStreamBudgetRecovery, ShortfallBeyondTheUndisplayedLevelReleasesItFirstThenWaitsForTheBound)
{
    ASSERT_EQ(ReservedStreamBytes(), 0U);
    {
        ReceiverModel stream(Pending::Configuration, kSmallSurfaces, kFullHdSurfaces, Shown::Retained);
        stream.Request(kFullHdSurfaces);
        const MemoryReservation pressure(kStreamMemoryBudget - ReservedStreamBytes() - kFullHdSurfaces / 2);
        const std::uint64_t now = RunUntilAttempts(stream, 1);
        EXPECT_FALSE(stream.Granted());
        EXPECT_FALSE(stream.HoldsCurrent());
        EXPECT_TRUE(stream.ShowsImage());
        EXPECT_FALSE(stream.Starving());

        RunFrames({&stream}, now, kScenarioMilliseconds);

        EXPECT_TRUE(stream.Granted());
        EXPECT_EQ(stream.Attempts(), kRetireSupersededAfterRefusals);
        EXPECT_EQ(stream.DisplayReleases(), 1U);
    }
    EXPECT_EQ(ReservedStreamBytes(), 0U);
}

// R4D-02 (review scenario, four streams): A was resized while hidden and keeps its old generation; B grows
// from 640 x 360 to 1080p and its own release cannot cure the shortage. A gives the old generation back,
// B progresses, and the final configuration fits.
TEST(ExternalStreamBudgetRecovery, HiddenStreamGivesBackItsRetainedGenerationToAStarvingStream)
{
    ASSERT_EQ(ReservedStreamBytes(), 0U);
    ASSERT_EQ(StarvingStreams(0), 0U);
    {
        ReceiverModel streamA(Pending::Frame, kFullHdSurfaces, kFullHdSurfaces, Shown::Retained);
        streamA.SetVisible(false);
        ReceiverModel streamB(Pending::Configuration, kSmallSurfaces, 0, Shown::Current);
        streamB.Request(kFullHdSurfaces);
        const MemoryReservation streamC(kFullHdSurfaces);
        const MemoryReservation streamD(2 * kFullHdSurfaces);
        ASSERT_GT(ReservedStreamBytes() + kFullHdSurfaces - kSmallSurfaces, kStreamMemoryBudget);

        RunWithPassiveStream(streamB, streamA, 0, kScenarioMilliseconds);

        EXPECT_TRUE(streamB.Granted()) << "B still refused after " << streamB.Attempts() << " attempts";
        EXPECT_EQ(streamB.Attempts(), 2U);
        EXPECT_EQ(streamA.DisplayReleases(), 1U);
        EXPECT_TRUE(streamA.HoldsCurrent());
        EXPECT_EQ(StarvingStreams(0), 0U);
        EXPECT_LE(ReservedStreamBytes(), kStreamMemoryBudget);
    }
    EXPECT_EQ(ReservedStreamBytes(), 0U);
}

// R4D-02: the same hidden stream keeps its generation while its last draw is not proven complete, and
// while no other stream starves.
TEST(ExternalStreamBudgetRecovery, HiddenStreamYieldsOnlyWhenIdleAndAnotherStreamStarves)
{
    ASSERT_EQ(ReservedStreamBytes(), 0U);
    {
        ReceiverModel streamA(Pending::Frame, kFullHdSurfaces, kFullHdSurfaces, Shown::Retained);
        streamA.SetVisible(false);
        for (int update = 0; update < 100; ++update) streamA.Yield(0);
        EXPECT_EQ(streamA.DisplayReleases(), 0U) << "released although nobody starves";

        ReceiverModel streamB(Pending::Configuration, kSmallSurfaces, 0, Shown::Current);
        streamB.Request(kFullHdSurfaces);
        const MemoryReservation pressure(kStreamMemoryBudget - ReservedStreamBytes() - kFullHdSurfaces / 2);
        streamA.SetDrawsCompleted(false);
        RunWithPassiveStream(streamB, streamA, 0, kScenarioMilliseconds);
        EXPECT_FALSE(streamB.Granted());
        EXPECT_EQ(streamA.DisplayReleases(), 0U);
        EXPECT_GT(streamA.DrawPolls(), 0U);

        streamA.SetDrawsCompleted(true);
        RunWithPassiveStream(streamB, streamA, kScenarioMilliseconds, 2 * kScenarioMilliseconds);
        EXPECT_TRUE(streamB.Granted());
        EXPECT_EQ(streamA.DisplayReleases(), 1U);
    }
    EXPECT_EQ(ReservedStreamBytes(), 0U);
    EXPECT_EQ(StarvingStreams(0), 0U);
}

// R4D-02: a visible stream, paused or playing, never gives its image away, and a starving stream does not
// release its own retained image as if another stream were waiting.
TEST(ExternalStreamBudgetRecovery, VisibleOrSelfStarvingStreamsKeepTheirRetainedImage)
{
    ASSERT_EQ(ReservedStreamBytes(), 0U);
    {
        ReceiverModel paused(Pending::Frame, kFullHdSurfaces, kFullHdSurfaces, Shown::Retained);
        ReceiverModel growing(Pending::Configuration, kSmallSurfaces, 0, Shown::Current);
        growing.Request(kFullHdSurfaces);
        const MemoryReservation pressure(kStreamMemoryBudget - ReservedStreamBytes() - kFullHdSurfaces / 2);

        RunWithPassiveStream(growing, paused, 0, kScenarioMilliseconds);

        EXPECT_FALSE(growing.Granted());
        EXPECT_EQ(paused.DisplayReleases(), 0U);
        EXPECT_TRUE(paused.ShowsImage());
        EXPECT_EQ(StarvingStreams(kScenarioMilliseconds), 1U);
    }
    {
        ReceiverModel selfStarving(Pending::Frame, kFullHdSurfaces, kSmallSurfaces, Shown::Retained);
        selfStarving.Request(kFullHdSurfaces);
        selfStarving.SetVisible(false);
        const MemoryReservation pressure(kStreamMemoryBudget - ReservedStreamBytes());
        RunWithPassiveStream(selfStarving, selfStarving, 0, kScenarioMilliseconds);
        EXPECT_TRUE(selfStarving.Starving());
        EXPECT_EQ(selfStarving.DisplayReleases(), 0U);
    }
    EXPECT_EQ(ReservedStreamBytes(), 0U);
    EXPECT_EQ(StarvingStreams(0), 0U);
}

/** @brief A hidden stream holding a retained generation, and a growing stream B that starves on its first
 * attempt (its own 640 x 360 generation cannot cover 1080p while the budget is nearly full).
 */
class StarvationAftermath : public ::testing::Test
{
protected:
    void SetUp() override
    {
        ASSERT_EQ(ReservedStreamBytes(), 0U);
        ASSERT_EQ(StarvingStreams(0), 0U);
        hidden_ = std::make_unique<ReceiverModel>(Pending::Frame, kFullHdSurfaces, kFullHdSurfaces, Shown::Retained);
        hidden_->SetVisible(false);
        growing_ = std::make_unique<ReceiverModel>(Pending::Configuration, kSmallSurfaces, 0, Shown::Current);
        growing_->Request(kFullHdSurfaces);
        pressure_ = std::make_unique<MemoryReservation>(kStreamMemoryBudget - ReservedStreamBytes() - kFullHdSurfaces / 2);
        growing_->Attempt(0);
        ASSERT_TRUE(growing_->Starving());
        ASSERT_EQ(StarvingStreams(0), 1U);
        pressure_.reset();
    }
    void TearDown() override
    {
        growing_.reset();
        hidden_.reset();
        EXPECT_EQ(ReservedStreamBytes(), 0U);
        EXPECT_EQ(StarvingStreams(0), 0U);
    }
    /** @brief Frames from @p first to @p last: B updates without attempting, then A ends its update. */
    void RunIdleFrames(const std::uint64_t first, const std::uint64_t last)
    {
        for (std::uint64_t now = first; now < last; now += kFrameMilliseconds)
        {
            growing_->Tick(now);
            hidden_->Yield(now);
        }
    }
    std::unique_ptr<ReceiverModel> hidden_;
    std::unique_ptr<ReceiverModel> growing_;
    std::unique_ptr<MemoryReservation> pressure_;
};

// R4V-01 (review probe): B stops waiting (producer gone, or hidden/paused while starving on a frame):
// it no longer counts, and the hidden stream keeps its image through 1,000 updates.
TEST_F(StarvationAftermath, AStreamThatStopsWaitingNoLongerStarves)
{
    growing_->SetWaiting(false);
    RunIdleFrames(kFrameMilliseconds, 1001 * kFrameMilliseconds);
    EXPECT_FALSE(growing_->Starving());
    EXPECT_EQ(StarvingStreams(0), 0U);
    EXPECT_EQ(hidden_->DisplayReleases(), 0U);
    EXPECT_TRUE(hidden_->ShowsImage());
}
// R4V-01: a failed endpoint waits for nothing.
TEST_F(StarvationAftermath, AFailedStreamNoLongerStarves)
{
    growing_->Fail();
    // Within the lifetime of B's mark: only the eager clear keeps the image.
    for (int update = 0; update < 1000; ++update) hidden_->Yield(kFrameMilliseconds);
    EXPECT_EQ(StarvingStreams(0), 0U);
    EXPECT_EQ(hidden_->DisplayReleases(), 0U);
}
// R4V2-01 (review probe): B starves at t = 0 and is never updated again (surface without an active page,
// control mutex held by a hung producer). Its mark counts for the lifetime only, evaluated by the reader.
TEST_F(StarvationAftermath, AStreamNoLongerUpdatedStopsCountingAfterTheLifetime)
{
    EXPECT_EQ(StarvingStreams(kStarvingMarkLifetime), 1U);
    EXPECT_EQ(StarvingStreams(kStarvingMarkLifetime + 1), 0U);
    for (std::uint64_t now = kStarvingMarkLifetime + 1; now < kStarvingMarkLifetime + 600 * kFrameMilliseconds;
         now += kFrameMilliseconds)
        hidden_->Yield(now);
    EXPECT_EQ(hidden_->DisplayReleases(), 0U);
    EXPECT_TRUE(hidden_->ShowsImage());
}
// R4V2-01: while the mark is young, the hidden stream does give its image to B.
TEST_F(StarvationAftermath, AYoungMarkOfAStreamNoLongerUpdatedStillCounts)
{
    hidden_->Yield(kStarvingMarkLifetime);
    EXPECT_EQ(hidden_->DisplayReleases(), 1U);
}

// R4V-02 (S11): a hidden stream that shows its current generation has nothing superseded to give.
TEST(ExternalStreamBudgetRecovery, HiddenStreamShowingItsCurrentGenerationKeepsIt)
{
    ASSERT_EQ(ReservedStreamBytes(), 0U);
    {
        ReceiverModel hidden(Pending::Frame, kFullHdSurfaces, 0, Shown::Current);
        hidden.SetVisible(false);
        ReceiverModel growing(Pending::Configuration, kSmallSurfaces, 0, Shown::Current);
        growing.Request(kFullHdSurfaces);
        const MemoryReservation pressure(kStreamMemoryBudget - ReservedStreamBytes() - kFullHdSurfaces / 2);
        RunWithPassiveStream(growing, hidden, 0, kScenarioMilliseconds);
        EXPECT_TRUE(growing.Starving());
        EXPECT_EQ(hidden.DisplayReleases(), 0U);
        EXPECT_TRUE(hidden.ShowsImage());
    }
    EXPECT_EQ(ReservedStreamBytes(), 0U);
}
// R4V-02 (S5): a hidden stream whose current generation is still being copied keeps its retained one.
TEST(ExternalStreamBudgetRecovery, HiddenStreamWithAPendingCopyKeepsItsRetainedGeneration)
{
    ASSERT_EQ(ReservedStreamBytes(), 0U);
    {
        ReceiverModel hidden(Pending::Frame, kFullHdSurfaces, kFullHdSurfaces, Shown::Retained);
        hidden.SetVisible(false);
        hidden.SetCopyPending(true);
        ReceiverModel growing(Pending::Configuration, kSmallSurfaces, 0, Shown::Current);
        growing.Request(kFullHdSurfaces);
        const MemoryReservation pressure(kStreamMemoryBudget - ReservedStreamBytes() - kFullHdSurfaces / 2);
        RunWithPassiveStream(growing, hidden, 0, kScenarioMilliseconds);
        EXPECT_TRUE(growing.Starving());
        EXPECT_EQ(hidden.DisplayReleases(), 0U);
    }
    EXPECT_EQ(ReservedStreamBytes(), 0U);
}

TEST(ExternalStreamBudgetRecovery, ShortageDiagnosticDescribesWhatIsOnScreen)
{
    const std::string kept = BudgetShortageDiagnostic(true, false);
    const std::string released = BudgetShortageDiagnostic(false, true);
    const std::string none = BudgetShortageDiagnostic(false, false);
    EXPECT_NE(kept.find("retained image remains valid"), std::string::npos);
    EXPECT_EQ(BudgetShortageDiagnostic(true, true), kept);
    EXPECT_NE(released.find("superseded image released"), std::string::npos);
    EXPECT_NE(none.find("no image is shown"), std::string::npos);
    // A stopped stream has no image either, and memory alone will not bring one back.
    EXPECT_EQ(none.find("until memory"), std::string::npos);
    EXPECT_EQ(released.find("remains valid"), std::string::npos);
    EXPECT_EQ(none.find("remains valid"), std::string::npos);
    const std::string prefix = "Temporary resource budget shortage (128 MiB); retry at most every 250 ms; ";
    EXPECT_EQ(kept.rfind(prefix, 0), 0U);
    EXPECT_EQ(released.rfind(prefix, 0), 0U);
    EXPECT_EQ(none.rfind(prefix, 0), 0U);
}

/** @brief A reservation with a scripted outcome, to test the streak of ReservationRecovery alone. */
class ScriptedReservation final : public SupersedingReservation
{
public:
    explicit ScriptedReservation(const ReservationKey key) noexcept : key_(key) {}
    /** @brief Next outcome of Reserve(): success with zero, otherwise a refusal with this shortfall. */
    void SetShortfall(const std::uint64_t shortfall) noexcept
    {
        shortfall_ = shortfall;
        contention_ = false;
    }
    /** @brief Next outcome of Reserve(): a refusal caused by contention only (zero shortfall). */
    void SetContention() noexcept { contention_ = true; }
    ReservationKey Key() const noexcept override { return key_; }
    void Reserve() override
    {
        if (contention_ || shortfall_ != 0) throw BudgetUnavailable(contention_ ? 0 : shortfall_);
    }
    std::uint64_t UndisplayedBytes() const noexcept override { return 0; }
    void ReleaseUndisplayed() override {}
    std::uint64_t DisplayedBytes() const noexcept override { return kFullHdSurfaces; }
    bool DisplayedIdle() override { return true; }
    void RetireDisplayed() override { ++retirements_; }
    unsigned int Retirements() const noexcept { return retirements_; }
private:
    ReservationKey key_;
    std::uint64_t shortfall_ = 0;
    unsigned int retirements_ = 0;
    bool contention_ = false;
};
constexpr std::uint64_t kCurableShortfall = kFullHdSurfaces / 2;
constexpr std::uint64_t kIncurableShortfall = kFullHdSurfaces + 1;
constexpr std::uint64_t kCadence = 250;
constexpr ReservationKey kFrameOfGeneration2 {ReservationKind::FrameAcquisition, 2};
constexpr ReservationKey kConfigurationRequest3 {ReservationKind::Configuration, 3};

/** @brief Runs @p count throttled attempts of @p reservation with @p shortfall, one cadence apart. */
void AttemptRepeatedly(ReservationRecovery& recovery, ScriptedReservation& reservation, const std::uint64_t shortfall,
                       const unsigned int count, std::uint64_t& now)
{
    ConfigurationRetry retry;
    reservation.SetShortfall(shortfall);
    for (unsigned int attempt = 0; attempt < count; ++attempt, now += kCadence)
        recovery.Attempt(reservation, retry, now);
}

// R4A-04: each reset of the streak, removed alone, retires the image on the first refusal after it.
TEST(ExternalStreamBudgetRecoveryStreak, ASuccessRestartsTheStreak)
{
    ReservationRecovery recovery;
    ScriptedReservation reservation(kFrameOfGeneration2);
    std::uint64_t now = 0;
    AttemptRepeatedly(recovery, reservation, kCurableShortfall, kRetireSupersededAfterRefusals - 1, now);
    AttemptRepeatedly(recovery, reservation, 0, 1, now);
    AttemptRepeatedly(recovery, reservation, kCurableShortfall, kRetireSupersededAfterRefusals - 1, now);
    EXPECT_EQ(reservation.Retirements(), 0U);
    AttemptRepeatedly(recovery, reservation, kCurableShortfall, 1, now);
    EXPECT_EQ(reservation.Retirements(), 1U);
}
TEST(ExternalStreamBudgetRecoveryStreak, ARefusalThatReleaseCannotCureRestartsTheStreak)
{
    ReservationRecovery recovery;
    ScriptedReservation reservation(kFrameOfGeneration2);
    std::uint64_t now = 0;
    AttemptRepeatedly(recovery, reservation, kCurableShortfall, kRetireSupersededAfterRefusals - 1, now);
    AttemptRepeatedly(recovery, reservation, kIncurableShortfall, 1, now);
    AttemptRepeatedly(recovery, reservation, kCurableShortfall, kRetireSupersededAfterRefusals - 1, now);
    EXPECT_EQ(reservation.Retirements(), 0U);
    AttemptRepeatedly(recovery, reservation, kCurableShortfall, 1, now);
    EXPECT_EQ(reservation.Retirements(), 1U);
}
TEST(ExternalStreamBudgetRecoveryStreak, AStreakNeverCarriesToAnotherReservation)
{
    ReservationRecovery recovery;
    ScriptedReservation frame(kFrameOfGeneration2);
    ScriptedReservation configuration(kConfigurationRequest3);
    std::uint64_t now = 0;
    AttemptRepeatedly(recovery, frame, kCurableShortfall, kRetireSupersededAfterRefusals - 1, now);
    AttemptRepeatedly(recovery, configuration, kCurableShortfall, kRetireSupersededAfterRefusals - 1, now);
    EXPECT_EQ(frame.Retirements() + configuration.Retirements(), 0U);
    AttemptRepeatedly(recovery, configuration, kCurableShortfall, 1, now);
    EXPECT_EQ(configuration.Retirements(), 1U);
    EXPECT_EQ(frame.Retirements(), 0U);
}
// R4V2-02 (S10): a success ends the mark at once, without any update observing that nothing is pending
// (production keeps reporting a pending reservation while the stream consumes frames).
TEST(ExternalStreamBudgetRecoveryStreak, ASuccessEndsTheStarvingMarkAtOnce)
{
    ReservationRecovery recovery;
    ScriptedReservation reservation(kFrameOfGeneration2);
    ConfigurationRetry retry;
    reservation.SetShortfall(kIncurableShortfall);
    recovery.Attempt(reservation, retry, 0);
    ASSERT_TRUE(recovery.Starving(0));
    ASSERT_EQ(StarvingStreams(0), 1U);
    reservation.SetShortfall(0);
    ASSERT_TRUE(recovery.Attempt(reservation, retry, kCadence));
    EXPECT_FALSE(recovery.Starving(kCadence));
    EXPECT_EQ(StarvingStreams(kCadence), 0U);
}
// R4V-02 (S9): contention (shortfall 0) is transient and never asks other streams for memory.
TEST(ExternalStreamBudgetRecoveryStreak, ContentionIsNotStarvation)
{
    ReservationRecovery recovery;
    ScriptedReservation reservation(kFrameOfGeneration2);
    ConfigurationRetry retry;
    reservation.SetShortfall(kIncurableShortfall);
    recovery.Attempt(reservation, retry, 0);
    ASSERT_TRUE(recovery.Starving(0));
    reservation.SetContention();
    recovery.Attempt(reservation, retry, kCadence);
    EXPECT_FALSE(recovery.Starving(kCadence));
    EXPECT_EQ(StarvingStreams(kCadence), 0U);
}
TEST(ExternalStreamBudgetRecoveryStreak, AGapLongerThanTheLimitRestartsTheStreak)
{
    ReservationRecovery recovery;
    ScriptedReservation reservation(kFrameOfGeneration2);
    std::uint64_t now = 0;
    AttemptRepeatedly(recovery, reservation, kCurableShortfall, kRetireSupersededAfterRefusals - 1, now);
    now += kRefusalStreakMaximumGap;
    AttemptRepeatedly(recovery, reservation, kCurableShortfall, kRetireSupersededAfterRefusals - 1, now);
    EXPECT_EQ(reservation.Retirements(), 0U);
    AttemptRepeatedly(recovery, reservation, kCurableShortfall, 1, now);
    EXPECT_EQ(reservation.Retirements(), 1U);
}
} // namespace
