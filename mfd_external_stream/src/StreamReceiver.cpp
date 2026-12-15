#include "mfd/stream/StreamReceiver.h"
#include "NativeStream.h"
#include "StreamGeneration.h"
#include "StreamRecovery.h"
#include <atomic>
#include <stdexcept>
#include <utility>
#if defined(_WIN32)
#include <GL/gl.h>
#endif

namespace mfd::stream
{
namespace
{
std::atomic<std::uint32_t> instanceSequence {0};
#if defined(_WIN32)
/** @brief Bytes a generation holds in the stream budget; zero without a generation. */
std::uint64_t HeldBytes(const detail::Generation* generation) noexcept
{
    return generation ? generation->ReservedBytes() : 0;
}
#endif
} // namespace
std::string NewStreamInstance()
{
#if defined(_WIN32)
    return std::to_string(GetCurrentProcessId()) + "-" + std::to_string(++instanceSequence);
#else
    return "unsupported-" + std::to_string(++instanceSequence);
#endif
}
struct StreamReceiver::Impl
{
    ExternalStreamStatus status;
#if defined(_WIN32)
    detail::Endpoint endpoint;
    detail::ComPtr<ID3D11Device> device;
    detail::ComPtr<ID3D11DeviceContext> context;
    detail::GlInterop api;
    std::unique_ptr<detail::Generation> current;
    std::unique_ptr<detail::Generation> retained;
    detail::Generation* display = nullptr;
    void* fence = nullptr;
    std::uint64_t appliedRequest = 0;
    std::uint64_t stopRevision = 0;
    std::uint32_t copyingSlot = detail::kNoSlot;
    detail::ConfigurationRetry retry;
    detail::ReservationRecovery recovery;
    bool clearDisplay = false;
    bool invalidateEpoch = false;
    bool failed = false;
    StreamPlayback previousPlayback = StreamPlayback::Play;
    /** @brief The receiver state seen by the portable reservation adapters; every member only forwards. */
    class Generations final : public detail::ReceiverGenerations
    {
    public:
        Generations(Impl& owner, detail::WireHeader& header) : owner_(owner), header_(header) {}
        std::uint64_t CurrentBytes() const noexcept override { return HeldBytes(owner_.current.get()); }
        std::uint64_t RetainedBytes() const noexcept override { return HeldBytes(owner_.retained.get()); }
        std::uint64_t CurrentNumber() const noexcept override
        { return owner_.current ? owner_.current->Number() : 0; }
        bool DisplaysCurrent() const noexcept override
        { return owner_.display && owner_.display == owner_.current.get(); }
        bool DisplaysRetained() const noexcept override
        { return owner_.display && owner_.display == owner_.retained.get(); }
        bool CopyPending() const noexcept override { return owner_.copyingSlot != detail::kNoSlot; }
        bool DrawsCompleted() override { return owner_.ReadCompleted(); }
        void CreateNext() override
        {
            next_ = std::make_unique<detail::Generation>(owner_.api, owner_.device.Get(), header_.requestedWidth,
                        header_.requestedHeight, header_.requestedFormat, header_.generation + 1);
        }
        void AcquireFrame(const std::uint32_t slot) override { owner_.current->Acquire(slot, owner_.device.Get()); }
        void ReleaseDisplay() override { owner_.ReleaseDisplay(header_); }
        void DestroyCurrent() override { owner_.current.reset(); }
        void WithdrawSharedHandles() override { for (auto& slot : header_.slots) slot = {}; }
        std::unique_ptr<detail::Generation> TakeNext() noexcept { return std::move(next_); }
    private:
        Impl& owner_;
        detail::WireHeader& header_;
        std::unique_ptr<detail::Generation> next_;
    };
    ~Impl()
    {
        if (endpoint.Ready())
        {
            detail::TryLock lock(endpoint.Mutex());
            if (lock.Acquired()) endpoint.Header().hostPid = 0;
        }
        if (fence) api.deleteFence(fence);
        // WGL unlock synchronizes outstanding reads on teardown; ordinary frame updates poll fences first.
        retained.reset(); current.reset();
    }
    bool ReadCompleted()
    {
        if (!fence) return true;
        const GLenum result = api.wait(fence, 0, 0);
        if (result == 0x911D) throw std::runtime_error("OpenGL stream fence failed");
        return result == 0x911A || result == 0x911C;
    }
    void ReleaseDisplay(detail::WireHeader& header)
    {
        if (!display) return;
        const auto index = display->Slot();
        display->Unlock();
        if (display == current.get() && index < detail::kSlotCount)
            header.slots[index].state = static_cast<std::uint32_t>(detail::SlotState::Free);
        display = nullptr;
        status.hasImage = false;
        retained.reset();
        if (fence) { api.deleteFence(fence); fence = nullptr; }
    }
    /** @brief Lets a hidden stream give back its retained generation while another stream starves. */
    void YieldSuperseded(detail::WireHeader& header, const bool visible)
    {
        Generations generations(*this, header);
        detail::YieldSupersededGeneration(generations, recovery, visible, header.hostHeartbeat);
    }
    /** @brief Completes a successful acquisition by retiring what the new frame supersedes.
     * @param replacedSlot Slot of the current generation displayed before the acquisition, or kNoSlot.
     * @note A retained generation stays displayed while a CPU copy is pending; PollCopy retires it.
     */
    void RetireReplacedDisplay(detail::WireHeader& header, const std::uint32_t replacedSlot)
    {
        if (replacedSlot < detail::kSlotCount)
            header.slots[replacedSlot].state = static_cast<std::uint32_t>(detail::SlotState::Free);
        if (display != current.get())
        {
            if (!current->UsesCpu()) ReleaseDisplay(header);
            return;
        }
        // Switching to the CPU path destroyed the direct surfaces: nothing is drawable until the first copy.
        if (current->UsesCpu()) { display = nullptr; status.hasImage = false; }
        if (fence) { api.deleteFence(fence); fence = nullptr; }
    }
    /** @brief Latches playback intent even if this tick cannot acquire the control mutex. */
    void ObservePlayback(const StreamPlayback playback, const std::uint64_t revision)
    {
        const bool enteringStop = playback == StreamPlayback::Stop && previousPlayback != StreamPlayback::Stop;
        const bool restarting = playback == StreamPlayback::Play && previousPlayback == StreamPlayback::Stop;
        if (revision != stopRevision || enteringStop || restarting) invalidateEpoch = true;
        if (revision != stopRevision || playback == StreamPlayback::Stop)
        {
            clearDisplay = true;
            status.hasImage = false;
        }
        previousPlayback = playback;
    }
    void ApplyPlayback(detail::WireHeader& header, const StreamPlayback playback, const std::uint64_t revision)
    {
        if (invalidateEpoch)
        {
            ++header.epoch;
            detail::InvalidateReady(header);
            invalidateEpoch = false;
        }
        if (revision != stopRevision || playback == StreamPlayback::Stop) detail::InvalidateReady(header);
        stopRevision = revision;
        if (clearDisplay && ReadCompleted()) { ReleaseDisplay(header); clearDisplay = false; }
    }
    void Configure(detail::WireHeader& header)
    {
        if (!IsValidStreamConfiguration(header.requestedWidth, header.requestedHeight,
                                        static_cast<StreamPixelFormat>(header.requestedFormat)))
            throw std::runtime_error("Rejected stream dimensions/format (maximum 1920x1080)");
        if (copyingSlot != detail::kNoSlot || !retry.Ready(header.hostHeartbeat)) return;
        if (!device) detail::CreateDevice(device, context);
        const LUID adapter = detail::AdapterOf(device.Get());
        Generations generations(*this, header);
        detail::NextGenerationReservation reservation(generations, header.requestSerial);
        if (!recovery.Attempt(reservation, retry, header.hostHeartbeat))
        {
            header.result = static_cast<std::uint32_t>(StreamResult::Unavailable);
            return;
        }
        std::unique_ptr<detail::Generation> next = generations.TakeNext();
        // Commit only after every allocation and adapter query has succeeded.
        if (display == current.get()) retained = std::move(current);
        current = std::move(next);
        header.width = header.requestedWidth; header.height = header.requestedHeight;
        header.format = header.requestedFormat; ++header.generation;
        header.adapterLow = adapter.LowPart; header.adapterHigh = adapter.HighPart;
        for (std::size_t index = 0; index < detail::kSlotCount; ++index)
        { header.slots[index] = {}; header.slots[index].handle = current->Handle(index); }
        appliedRequest = header.requestSerial;
        header.result = static_cast<std::uint32_t>(StreamResult::Ok);
    }
    void Adopt(const detail::WireHeader& header, const std::uint32_t index)
    {
        display = current.get();
        status.hasImage = true;
        status.consumedFrame = header.slots[index].frame;
        status.generation = current->Number();
    }
    /** @brief Retires completed copies even while hidden, without mapping discarded pixels. */
    void PollCopy(detail::WireHeader& header, const bool consume)
    {
        if (copyingSlot == detail::kNoSlot || !current->CopyReady(context.Get())) return;
        const auto& slot = header.slots[copyingSlot];
        if (consume && slot.epoch == header.epoch)
        {
            if (!ReadCompleted() || !current->UploadCopy(context.Get())) return;
            ReleaseDisplay(header);
            Adopt(header, copyingSlot);
        }
        header.slots[copyingSlot].state = static_cast<std::uint32_t>(detail::SlotState::Free);
        copyingSlot = detail::kNoSlot;
    }
    void Consume(detail::WireHeader& header)
    {
        if (copyingSlot != detail::kNoSlot || !ReadCompleted()) return;
        const auto latest = detail::FindLatest(header);
        if (latest == detail::kNoSlot) return;
        if (!current->UsesCpu())
        {
            if (!retry.Ready(header.hostHeartbeat)) return;
            const std::uint32_t replacedSlot = display == current.get() ? current->Slot() : detail::kNoSlot;
            // Acquire before releasing: a refused reservation leaves the displayed frame and its slot untouched,
            // until a persistent shortage that only the retained generation causes retires it (RS-04).
            Generations generations(*this, header);
            detail::FrameReservation acquisition(generations, latest);
            if (!recovery.Attempt(acquisition, retry, header.hostHeartbeat)) return;
            RetireReplacedDisplay(header, replacedSlot);
        }
        header.slots[latest].state = static_cast<std::uint32_t>(detail::SlotState::Reading);
        if (current->UsesCpu())
        {
            current->BeginCopy(context.Get(), latest);
            copyingSlot = latest;
        }
        else Adopt(header, latest);
        detail::InvalidateReady(header);
    }
    void RefreshStatus()
    {
        status.result = status.producerConnected ? StreamResult::Ok : StreamResult::Disconnected;
        status.diagnostic = current ? current->Diagnostic() + "; " : "";
        if (retry.Deferred())
        {
            if (status.producerConnected) status.result = StreamResult::Unavailable;
            status.diagnostic += detail::BudgetShortageDiagnostic(status.hasImage, recovery.ImageReleasedWithoutProgress());
        }
        else status.diagnostic += status.producerConnected ?
            (status.fresh ? "Connected" : "Producer heartbeat stale; retained image remains valid") :
            "Waiting for producer; last valid image is retained";
        if (current) detail::AppendForeignGlErrors(status.diagnostic, current->ForeignErrors());
    }
    void Fail(const StreamResult result, const char* diagnostic)
    {
        status.diagnostic = diagnostic;
        status.result = result;
        failed = true;
        recovery.StopWaiting();
        status.hasImage = false;
        status.fresh = false;
        detail::TryLock lock(endpoint.Mutex());
        if (lock.Acquired()) endpoint.Header().result = static_cast<std::uint32_t>(result);
    }
#endif
};
StreamReceiver::StreamReceiver(const std::string& instance, const std::string& streamId)
    : impl_(std::make_unique<Impl>())
{
#if defined(_WIN32)
    try { impl_->endpoint.Open(instance, streamId, true); }
    catch (const std::exception& error)
    {
        impl_->endpoint.Close();
        impl_->status.result = StreamResult::Error;
        impl_->status.diagnostic = error.what();
        impl_->failed = true;
    }
#else
    impl_->status.result = StreamResult::Unsupported;
    impl_->status.diagnostic = "External streams require Windows D3D11/WGL";
#endif
}
StreamReceiver::~StreamReceiver() = default;
void StreamReceiver::Update(const StreamPlayback playback, const std::uint64_t stopRevision, const bool visible)
{
    auto& state = *impl_;
    state.status.playback = playback;
#if defined(_WIN32)
    if (state.failed || !state.endpoint.Ready()) return;
    state.ObservePlayback(playback, stopRevision);
    try
    {
        detail::TryLock lock(state.endpoint.Mutex());
        if (lock.Abandoned()) throw std::runtime_error("Abandoned stream control mutex; restart endpoint");
        if (!lock.Acquired()) { state.status.fresh = false; return; }
        auto& header = state.endpoint.Header();
        if (!detail::ValidHeader(header)) throw std::runtime_error("Invalid stream control metadata");
        header.hostHeartbeat = GetTickCount64();
        detail::TryLock producerLease(state.endpoint.ProducerLease());
        state.status.producerConnected = !producerLease.Acquired() && !producerLease.Abandoned() &&
                                         detail::ProcessAlive(header.producerPid);
        if (!state.status.producerConnected) { header.producerPid = 0; header.requestedWidth = 0; }
        state.status.fresh = state.status.producerConnected &&
                             header.hostHeartbeat - header.producerHeartbeat < 2000;
        state.ApplyPlayback(header, playback, stopRevision);
        if (state.device) detail::CheckHr(state.device->GetDeviceRemovedReason(), "Fatal stream D3D11 device loss");
        const bool consume = visible && playback == StreamPlayback::Play && !state.clearDisplay;
        state.PollCopy(header, consume);
        const bool configurationPending =
            header.producerPid && header.requestedWidth && header.requestSerial != state.appliedRequest;
        if (configurationPending) state.Configure(header);
        if (consume && state.current) state.Consume(header);
        state.recovery.ObserveWaiting(configurationPending || consume);
        state.YieldSuperseded(header, visible);
        state.RefreshStatus();
    }
    catch (const detail::UnsupportedDisplay& error)
    { state.Fail(StreamResult::Unsupported, error.what()); }
    catch (const std::exception& error)
    { state.Fail(StreamResult::Error, error.what()); }
#endif
}
void StreamReceiver::EndFrame()
{
#if defined(_WIN32)
    if (impl_->failed || !impl_->display || !impl_->status.hasImage) return;
    if (impl_->fence) impl_->api.deleteFence(impl_->fence);
    impl_->fence = impl_->api.fence(0x9117, 0);
    glFlush();
    if (!impl_->fence)
        impl_->Fail(StreamResult::Error, "Cannot fence stream draw");
#endif
}
unsigned int StreamReceiver::Texture() const noexcept
{
#if defined(_WIN32)
    return impl_->status.hasImage && impl_->display ? impl_->display->Texture() : 0;
#else
    return 0;
#endif
}
std::uint32_t StreamReceiver::Width() const noexcept
{
#if defined(_WIN32)
    return impl_->display ? impl_->display->Width() : 0;
#else
    return 0;
#endif
}
std::uint32_t StreamReceiver::Height() const noexcept
{
#if defined(_WIN32)
    return impl_->display ? impl_->display->Height() : 0;
#else
    return 0;
#endif
}
const ExternalStreamStatus& StreamReceiver::Status() const noexcept { return impl_->status; }
} // namespace mfd::stream
