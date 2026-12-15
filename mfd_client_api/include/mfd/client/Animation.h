/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
#pragma once

/**
 * @file
 * @brief High-level client-side helpers used to animate authored pages.
 */

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "mfd/client/ClientExport.h"
#include "mfd/control/CommandTypes.h"
#include "mfd/control/StrobeFeedback.h"
#include "mfd/control/WindowFeedback.h"
#include "mfd/ipc/ExchangeChannel.h"
#include "mfd/model/PageName.h"
#include "mfd/model/PageDefinition.h"

namespace mfd::client
{
using LineStyle = mfd::LineStyle;

class MFD_CLIENT_API BlinkType
{
public:
    explicit BlinkType(std::string_view name, mfd::TransportId transportId = 0);

    const std::string& Name() const noexcept;
    mfd::TransportId GeneratedId() const noexcept;

private:
    std::string name_;
    mfd::TransportId transportId_ = 0;
};

class MFD_CLIENT_API ReticleBlink
{
public:
    ReticleBlink(mfd::ReticlePatch& patch, bool* dirty) noexcept;
    ReticleBlink(const ReticleBlink&) = delete;
    ReticleBlink& operator=(const ReticleBlink&) = delete;
    ReticleBlink(ReticleBlink&&) = delete;
    ReticleBlink& operator=(ReticleBlink&&) = delete;

    ReticleBlink& operator=(const BlinkType& blinkType);
    ReticleBlink& operator=(std::nullptr_t);

    void SetEnabled(bool enabled);
    void Set(bool enabled, const BlinkType& blinkType);
    void Use(const BlinkType& blinkType);
    void Disable();
    void ClearType();

private:
    void MarkDirty() noexcept;

    mfd::ReticlePatch* patch_ = nullptr;
    bool* dirty_ = nullptr;
};

/**
 * @brief Static strobe metadata exposed by the generated client API.
 */
struct StrobeInfo
{
    /** @brief Indicates whether the page actually exposes a strobe. */
    bool valid = false;
    /** @brief Authored capture configuration of the page strobe. */
    mfd::StrobeCaptureConfig capture {};
    /** @brief Authored magnetization configuration of the page strobe. */
    mfd::StrobeMagnetConfig magnet {};
};

/**
 * @brief One selectable authored strobe entry exposed by generated page APIs.
 *
 * @note This type stays page-scoped. Client code selects one of the generated
 * entries through `StrobeHandle`, without addressing transport labels directly.
 */
class MFD_CLIENT_API StrobeType
{
public:
    /**
     * @brief Builds one authored strobe catalog entry.
     * @param name User-facing strobe name emitted by the generator.
     * @param info Authored capture and magnet configuration of the strobe.
     * @param transportId Stable generated transport id of the strobe entry.
     * @param defaultActive Indicates whether this strobe is the authored default on its page.
     */
    explicit StrobeType(std::string_view name,
                        StrobeInfo info = {},
                        mfd::TransportId transportId = 0,
                        bool defaultActive = false);

    /**
     * @brief Returns the user-facing name of the strobe entry.
     * @return Stable name emitted by the generator.
     */
    const std::string& Name() const noexcept;

    /**
     * @brief Returns the generated transport id of the strobe entry.
     * @return Stable generated id, or `0` when the entry has no generated id.
     */
    mfd::TransportId GeneratedId() const noexcept;

    /**
     * @brief Returns the authored capture and magnet configuration of the strobe.
     * @return Immutable authored strobe metadata.
     */
    const StrobeInfo& Info() const noexcept;

    /**
     * @brief Returns whether the authored page selects this strobe by default.
     * @return `true` when this entry is the authored startup strobe.
     */
    bool IsDefaultActive() const noexcept;

private:
    std::string name_;
    StrobeInfo info_ {};
    mfd::TransportId transportId_ = 0;
    bool defaultActive_ = false;
};

/**
 * @brief Client-side runtime feedback tracker used by generated page and dynamic APIs.
 *
 * @note This tracker stores only the authoritative runtime state needed by the
 * generated API convenience queries such as `Page.IsActive()` and
 * `DynamicReticle.IsStrobeCaptured()`.
 */
class MFD_CLIENT_API RuntimeFeedbackState
{
public:
    /** @brief Applies a bounded stream observation, rejecting older sequence numbers. */
    bool Apply(const mfd::ExternalStreamFeedback& feedback);
    /** @brief Reject stale/duplicate widget observations; session monotonicity is scoped to one runtime host. */
    bool Apply(const mfd::api1::WidgetFeedback& feedback);
    /** @brief Drains typed requests and recovery snapshots, including private widget routes. */
    std::vector<mfd::api1::WidgetFeedback> TakeWidgetEvents();
    /** @brief Returns a cached stream observation, with freshness evaluated locally.
     * @param streamId Authored stream identifier.
     * @return Last observation, or an unavailable default before receiving feedback.
     */
    mfd::ExternalStreamStatus StreamStatus(std::string_view streamId) const;
    /**
     * @brief Applies one decoded strobe feedback payload.
     * @param feedback Runtime feedback emitted by the window.
     * @return `true` when the internal state changed.
     */
    bool Apply(const mfd::StrobeStatusFeedback& feedback);

    /**
     * @brief Applies one decoded active-page feedback payload.
     * @param feedback Runtime feedback emitted by the window.
     * @return `true` when the internal state changed.
     */
    bool Apply(const mfd::ActivePageFeedback& feedback);

    /**
     * @brief Applies one decoded window lifecycle feedback payload.
     * @param feedback Lifecycle heartbeat emitted by the window.
     * @return `true` when the reported lifecycle state changed.
     */
    bool Apply(const mfd::WindowLifecycleFeedback& feedback);

    /**
     * @brief Decodes and applies one binary runtime feedback payload.
     * @param payload Raw Protocol Buffers payload received from the window.
     * @param error Optional output string receiving the parsing error.
     * @return `true` when the payload was recognized and changed the state.
     */
    bool ApplyPayload(std::string_view payload, std::string* error = nullptr);

    /**
     * @brief Drains runtime feedback packets from a channel and applies them.
     * @param channel Receiver channel providing raw feedback packets.
     * @param maxMessages Maximum number of packets consumed during this call.
     * @param error Optional output string receiving the last decoding error.
     * @return Number of packets that changed the tracked runtime state.
     */
    std::size_t Poll(mfd::IExchangeChannel& channel,
                     std::size_t maxMessages = 64,
                     std::string* error = nullptr);

    /**
     * @brief Clears all tracked runtime feedback state.
     */
    void Reset() noexcept;

    /**
     * @brief Returns whether any active-page feedback has been received.
     * @return `true` once the runtime reported an authoritative active page.
     */
    bool HasActivePage() const noexcept;

    /**
     * @brief Returns the last authoritative active page transport id.
     * @return Zero when no active-page feedback has been received yet.
     */
    mfd::TransportId ActivePageId() const noexcept;

    /**
     * @brief Returns whether one generated page is currently active at render time.
     * @param pageId Generated transport id of the page to query.
     * @return `true` only when the runtime reported that page as active.
     */
    bool IsPageActive(mfd::TransportId pageId) const noexcept;

    /**
     * @brief Returns whether one dynamic reticle instance is currently captured by its page strobe.
     * @param pageId Generated transport id of the page owning the reticle.
     * @param runtimeReticleId Runtime-scoped identifier of the dynamic reticle instance.
     * @return `true` only when the latest authoritative feedback for the
     * currently active page reports that exact runtime reticle instance as
     * captured.
     */
    bool IsDynamicReticleCaptured(mfd::TransportId pageId, mfd::RuntimeDynamicId runtimeReticleId) const noexcept;

    /**
     * @brief Returns the total number of feedback packets decoded since the last reset.
     *
     * @note This counter increases for every successfully decoded packet,
     * including unchanged heartbeats, so liveness logic can distinguish a silent
     * window from a window still emitting feedback. Use it to feed a
     * `WindowLivenessMonitor` from generated clients.
     *
     * @return Monotonic decoded-packet counter.
     */
    std::uint64_t TotalDecodedFeedbackPackets() const noexcept;

    /**
     * @brief Returns whether any window lifecycle feedback has been received.
     * @return `true` once the window reported a lifecycle heartbeat.
     */
    bool HasWindowLifecycle() const noexcept;

    /**
     * @brief Returns the last reported window lifecycle state.
     * @return Last lifecycle state, or `WindowLifecycleState::Alive` before any heartbeat.
     */
    mfd::WindowLifecycleState LastWindowLifecycleState() const noexcept;

    /**
     * @brief Returns whether the window reported a graceful shutdown.
     * @return `true` once a `Closing` lifecycle payload has been received.
     */
    bool WindowReportedClosing() const noexcept;

private:
    struct StreamObservation
    {
        mfd::ExternalStreamFeedback feedback;
        std::chrono::steady_clock::time_point received;
    };
    std::unordered_map<std::string, StreamObservation> streams_;
    std::uint64_t widgetSession_ = 0;
    std::uint64_t widgetSequenceFloor_ = 0;
    std::unordered_map<TransportId, std::uint64_t> widgetSequences_;
    std::vector<mfd::api1::WidgetFeedback> widgetEvents_;
    struct PageCaptureState
    {
        std::uint32_t lastStrobeSequence = 0;
        std::uint64_t accessOrdinal = 0;
        bool hasSequence = false;
        bool captured = false;
        mfd::RuntimeDynamicId capturedRuntimeReticleId = 0;
    };

    void MakeRoomForPageCapture();

    std::unordered_map<mfd::TransportId, PageCaptureState> pageCaptureById_ {};
    std::uint64_t pageCaptureAccessOrdinal_ = 0;
    mfd::TransportId activePageId_ = 0;
    std::uint32_t lastActivePageSequence_ = 0;
    bool hasActivePage_ = false;
    std::uint64_t decodedFeedbackPackets_ = 0;
    std::uint32_t lastLifecycleSequence_ = 0;
    mfd::WindowLifecycleState lastLifecycleState_ = mfd::WindowLifecycleState::Alive;
    bool hasLifecycle_ = false;
};

/**
 * @brief Authored baseline values for one primitive, resolved once at
 * generated-construction time from the source JSON (falling back to the
 * matching `mfd::model` geometry default when JSON does not define a field).
 *
 * @note Getters never read this struct directly; they consult it only when
 * no user override is staged for the corresponding field.
 */
struct PrimitiveBaseline
{
    bool visible = true;
    mfd::Vec2 position {};
    float rotationDegrees = 0.0f;
    mfd::Vec2 scale {1.0f, 1.0f};
    std::string text {};
    mfd::Vec2 lineStart {-0.0208f, 0.0f};
    mfd::Vec2 lineEnd {0.0208f, 0.0f};
    float radius = 0.0208f;
    float innerRadius = 0.0167f;
    float outerRadius = 0.0208f;
    float width = 0.0417f;
    float height = 0.0208f;
    std::vector<mfd::Vec2> points {};
    bool closed = false;
    int segments = 32;
    float startAngleDegrees = 0.0f;
    float endAngleDegrees = 180.0f;
    /** @brief Authored stream identity used only by ExternalStreamHandle. */
    std::string streamId;
};

/**
 * @brief Builds the baseline used when a `SquareHandle`/`DiamondHandle` is
 * constructed without an authored baseline.
 *
 * `SquareGeometry`/`DiamondGeometry`'s own model defaults are
 * `width = height = 0.0208f`, which differs from `PrimitiveBaseline`'s plain
 * `width`/`height` defaults (`0.0417f`/`0.0208f`, matching
 * `RectangleGeometry`/`EllipseGeometry` instead).
 */
inline PrimitiveBaseline MakeSquareDiamondPrimitiveBaseline() noexcept
{
    PrimitiveBaseline baseline {};
    baseline.width = 0.0208f;
    baseline.height = 0.0208f;
    return baseline;
}

/**
 * @brief Builds the baseline used when a `RingHandle` is constructed without an
 * authored baseline.
 *
 * `RingGeometry`'s own model default is `segments = 64`, which differs from
 * `PrimitiveBaseline`'s plain `segments` default (`32`, matching
 * `BezierGeometry`).
 */
inline PrimitiveBaseline MakeRingPrimitiveBaseline() noexcept
{
    PrimitiveBaseline baseline {};
    baseline.segments = 64;
    return baseline;
}

/**
 * @brief Builds the baseline used when an `ArcHandle` is constructed without an
 * authored baseline.
 *
 * `ArcGeometry`'s own model default is `segments = 48`, which differs from
 * `PrimitiveBaseline`'s plain `segments` default (`32`, matching
 * `BezierGeometry`).
 */
inline PrimitiveBaseline MakeArcPrimitiveBaseline() noexcept
{
    PrimitiveBaseline baseline {};
    baseline.segments = 48;
    return baseline;
}

/**
 * @brief Authored baseline values for a reticle's own transform/text fields,
 * resolved once at generated-construction time from the source JSON.
 */
struct ReticleBaseline
{
    bool visible = true;
    mfd::Vec2 position {};
    float rotationDegrees = 0.0f;
    mfd::Vec2 scale {1.0f, 1.0f};
    std::string text {};
};

/**
 * @brief Shared client-side handle mutating one named primitive inside a reticle patch.
 *
 * @note Fill controls are intentionally exposed only by fill-capable specialized
 * handles such as `RectangleHandle` or `ArcHandle`.
 */
class MFD_CLIENT_API PrimitiveHandle
{
public:
    PrimitiveHandle(mfd::ReticlePatch& patch,
                    bool* dirty,
                    std::string_view primitiveId,
                    mfd::TransportId transportId = 0,
                    std::unordered_map<std::string, mfd::TransportId>* primitiveTransportIds = nullptr,
                    PrimitiveBaseline baseline = {});

    const std::string& Id() const noexcept;
    mfd::TransportId GeneratedId() const noexcept;

    void SetVisible(bool visible);
    void SetPosition(mfd::Vec2 position);
    void SetRotationDegrees(float rotationDegrees);
    /** @brief Stages one primitive-local non-uniform scale override. */
    void SetScale(mfd::Vec2 scale);
    void SetColor(mfd::ColorRgba color);
    /** @brief Stages a built-in color.
     * @param preset Built-in preset; Custom and unknown values throw std::invalid_argument without mutation.
     */
    void SetColor(mfd::ColorPreset preset);
    void SetThickness(float thickness);
    void SetLineStyle(LineStyle lineStyle);

    /**
     * @brief Reads the effective visibility: user override, else authored baseline.
     * @return `true` unless a setter or the authored JSON staged `false`.
     *
     * @note These four common transform/visibility getters are public so the
     * shared base handle stays symmetric with its public setters, including
     * when callers hold a generic `PrimitiveHandle`.
     */
    bool GetVisible() const noexcept;
    /**
     * @brief Reads the effective position: user override, else authored baseline.
     * @return Currently effective primitive-local position.
     */
    mfd::Vec2 GetPosition() const noexcept;
    /**
     * @brief Reads the effective rotation: user override, else authored baseline.
     * @return Currently effective rotation in degrees.
     */
    float GetRotationDegrees() const noexcept;
    /**
     * @brief Reads the effective scale: user override, else authored baseline.
     * @return Currently effective non-uniform scale.
     */
    mfd::Vec2 GetScale() const noexcept;

protected:
    mfd::PrimitivePatch& Patch() noexcept;
    /** @brief Read-only lookup; returns `nullptr` when no setter has staged a patch yet. */
    const mfd::PrimitivePatch* Patch() const noexcept;
    void MarkDirty() noexcept;
    /** @brief Stages one fill color override for fill-capable primitive handles. */
    void SetFillColorInternal(mfd::ColorRgba color);
    /** @brief Stages a built-in color.
     * @param preset Built-in preset; Custom and unknown values throw std::invalid_argument without mutation.
     */
    void SetFillColorInternal(mfd::ColorPreset preset);
    /** @brief Stages one fill toggle override for fill-capable primitive handles. */
    void SetFilledInternal(bool filled);

    /** @brief Read-only access to the authored baseline for derived-type-specific getters. */
    const PrimitiveBaseline& Baseline() const noexcept;

private:
    mfd::ReticlePatch* patch_ = nullptr;
    bool* dirty_ = nullptr;
    std::string primitiveId_;
    mfd::TransportId transportId_ = 0;
    PrimitiveBaseline baseline_ {};
};

/**
 * @brief Primitive handle specialized for authored text primitives.
 */
class MFD_CLIENT_API TextHandle : public PrimitiveHandle
{
public:
    TextHandle(mfd::ReticlePatch& patch,
               bool* dirty,
               std::string_view primitiveId,
               mfd::TransportId transportId = 0,
               std::unordered_map<std::string, mfd::TransportId>* primitiveTransportIds = nullptr,
               PrimitiveBaseline baseline = {});
    void SetText(std::string value);
    void SetLetterSpacing(float letterSpacing);
    /**
     * @brief Draws or removes the rectangle surrounding the text.
     * @param boxed `true` to draw the box with the stroke color, thickness and line style of the primitive.
     * @note The four decoration setters are independent: each one leaves the other decorations as authored
     * or as last set.
     */
    void SetBoxed(bool boxed);
    /**
     * @brief Draws or removes both diagonals of the rectangle surrounding the text.
     * @param crossed `true` to draw the cross.
     */
    void SetCrossed(bool crossed);
    /**
     * @brief Draws or removes the line under each text line.
     * @param underlined `true` to underline the text.
     * @note A multi-line text is underlined on its first 16 lines only.
     */
    void SetUnderlined(bool underlined);
    /**
     * @brief Draws or removes the line through the middle of each text line.
     * @param struckThrough `true` to strike the text through.
     * @note A multi-line text is struck through on its first 16 lines only.
     */
    void SetStruckThrough(bool struckThrough);
    /**
     * @brief Reads the effective text content: user override, else authored baseline.
     * @return View over the currently effective text content.
     *
     * @note The returned view aliases storage owned by this handle (the staged
     * patch entry or the authored baseline); it stays valid until the next
     * mutating call on this handle.
     */
    std::string_view GetText() const noexcept;
};

/**
 * @brief Primitive handle specialized for authored time primitives.
 */
class MFD_CLIENT_API TimeHandle : public PrimitiveHandle
{
public:
    TimeHandle(mfd::ReticlePatch& patch,
               bool* dirty,
               std::string_view primitiveId,
               mfd::TransportId transportId = 0,
               std::unordered_map<std::string, mfd::TransportId>* primitiveTransportIds = nullptr,
               PrimitiveBaseline baseline = {});
    void SetLetterSpacing(float letterSpacing);
    /**
     * @brief Stages a numeric runtime value for this time primitive.
     *
     * @param value Calendar and clock fields to display.
     * @pre `value` must describe a valid date and time accepted by the runtime.
     * @note The value stays active until `ClearTimeValue()` or a later value update is sent.
     */
    void SetTimeValue(mfd::TimeValue value);
    /**
     * @brief Stages a command that stops the active numeric runtime value bypass.
     *
     * @note Structured field visibility and UTC/local overrides remain unchanged.
     */
    void ClearTimeValue();
    /**
     * @brief Stages the UTC/local rendering choice for this time primitive.
     *
     * @param utc `true` for UTC clock time, `false` for local clock time.
     */
    void SetUtc(bool utc);
    /**
     * @brief Stages the structured field visibility used to render this time primitive.
     *
     * @param fields Field selection to display.
     * @pre At least one field must be visible.
     */
    void SetFieldVisibility(mfd::TimeFieldVisibility fields);
    /**
     * @brief Reads the currently staged runtime value, if any.
     * @return The active value, or `std::nullopt` when no `SetTimeValue` is
     * currently staged (authored JSON never defines a runtime value, so this
     * never falls back to a baseline or model default).
     */
    std::optional<mfd::TimeValue> GetTimeValue() const noexcept;
};

/**
 * @brief Primitive handle specialized for authored line primitives.
 */
class MFD_CLIENT_API LineHandle : public PrimitiveHandle
{
public:
    LineHandle(mfd::ReticlePatch& patch,
               bool* dirty,
               std::string_view primitiveId,
               mfd::TransportId transportId = 0,
               std::unordered_map<std::string, mfd::TransportId>* primitiveTransportIds = nullptr,
               PrimitiveBaseline baseline = {});
    void SetStart(mfd::Vec2 start);
    void SetEnd(mfd::Vec2 end);
    /** @brief Reads the effective line start point: user override, else authored baseline. */
    mfd::Vec2 GetStart() const noexcept;
    /** @brief Reads the effective line end point: user override, else authored baseline. */
    mfd::Vec2 GetEnd() const noexcept;
};

/**
 * @brief Primitive handle specialized for authored circle primitives.
 */
class MFD_CLIENT_API CircleHandle : public PrimitiveHandle
{
public:
    CircleHandle(mfd::ReticlePatch& patch,
                 bool* dirty,
                 std::string_view primitiveId,
                 mfd::TransportId transportId = 0,
                 std::unordered_map<std::string, mfd::TransportId>* primitiveTransportIds = nullptr,
                 PrimitiveBaseline baseline = {});
    /** @brief Stages one fill color override for this circle. */
    void SetFillColor(mfd::ColorRgba color);
    /** @brief Stages a built-in color.
     * @param preset Built-in preset; Custom and unknown values throw std::invalid_argument without mutation.
     */
    void SetFillColor(mfd::ColorPreset preset);
    /** @brief Stages whether this circle is rendered filled. */
    void SetFilled(bool filled);
    void SetRadius(float radius);
    /** @brief Reads the effective radius: user override, else authored baseline. */
    float GetRadius() const noexcept;
};

/**
 * @brief Primitive handle specialized for authored ring primitives.
 */
class MFD_CLIENT_API RingHandle : public PrimitiveHandle
{
public:
    RingHandle(mfd::ReticlePatch& patch,
               bool* dirty,
               std::string_view primitiveId,
               mfd::TransportId transportId = 0,
               std::unordered_map<std::string, mfd::TransportId>* primitiveTransportIds = nullptr,
               PrimitiveBaseline baseline = MakeRingPrimitiveBaseline());
    /** @brief Stages one fill color override for this ring. */
    void SetFillColor(mfd::ColorRgba color);
    /** @brief Stages a built-in color.
     * @param preset Built-in preset; Custom and unknown values throw std::invalid_argument without mutation.
     */
    void SetFillColor(mfd::ColorPreset preset);
    /** @brief Stages whether this ring is rendered filled. */
    void SetFilled(bool filled);
    void SetInnerRadius(float radius);
    void SetOuterRadius(float radius);
    void SetSegments(int segments);
    /** @brief Reads the effective inner radius: user override, else authored baseline. */
    float GetInnerRadius() const noexcept;
    /** @brief Reads the effective outer radius: user override, else authored baseline. */
    float GetOuterRadius() const noexcept;
    /** @brief Reads the effective segment count: user override, else authored baseline. */
    int GetSegments() const noexcept;
};

/**
 * @brief Primitive handle specialized for authored rectangle primitives.
 */
class MFD_CLIENT_API RectangleHandle : public PrimitiveHandle
{
public:
    RectangleHandle(mfd::ReticlePatch& patch,
                    bool* dirty,
                    std::string_view primitiveId,
                    mfd::TransportId transportId = 0,
                    std::unordered_map<std::string, mfd::TransportId>* primitiveTransportIds = nullptr,
                    PrimitiveBaseline baseline = {});
    /** @brief Stages one fill color override for this rectangle. */
    void SetFillColor(mfd::ColorRgba color);
    /** @brief Stages a built-in color.
     * @param preset Built-in preset; Custom and unknown values throw std::invalid_argument without mutation.
     */
    void SetFillColor(mfd::ColorPreset preset);
    /** @brief Stages whether this rectangle is rendered filled. */
    void SetFilled(bool filled);
    void SetWidth(float width);
    void SetHeight(float height);
    void SetSize(mfd::Vec2 size);
    /**
     * @brief Reads the effective width.
     * @return `SetWidth` override, else the x of a `SetSize` override, else authored baseline.
     */
    float GetWidth() const noexcept;
    /**
     * @brief Reads the effective height.
     * @return `SetHeight` override, else the y of a `SetSize` override, else authored baseline.
     */
    float GetHeight() const noexcept;
    /**
     * @brief Reads the effective size.
     * @return `SetSize` override, else `{GetWidth(), GetHeight()}` when either is
     * individually overridden, else the authored baseline size.
     */
    mfd::Vec2 GetSize() const noexcept;
};

/**
 * @brief Primitive handle specialized for authored ellipse primitives.
 */
class MFD_CLIENT_API EllipseHandle : public PrimitiveHandle
{
public:
    EllipseHandle(mfd::ReticlePatch& patch,
                  bool* dirty,
                  std::string_view primitiveId,
                  mfd::TransportId transportId = 0,
                  std::unordered_map<std::string, mfd::TransportId>* primitiveTransportIds = nullptr,
                  PrimitiveBaseline baseline = {});
    /** @brief Stages one fill color override for this ellipse. */
    void SetFillColor(mfd::ColorRgba color);
    /** @brief Stages a built-in color.
     * @param preset Built-in preset; Custom and unknown values throw std::invalid_argument without mutation.
     */
    void SetFillColor(mfd::ColorPreset preset);
    /** @brief Stages whether this ellipse is rendered filled. */
    void SetFilled(bool filled);
    void SetWidth(float width);
    void SetHeight(float height);
    void SetSize(mfd::Vec2 size);
    /**
     * @brief Reads the effective width.
     * @return `SetWidth` override, else the x of a `SetSize` override, else authored baseline.
     */
    float GetWidth() const noexcept;
    /**
     * @brief Reads the effective height.
     * @return `SetHeight` override, else the y of a `SetSize` override, else authored baseline.
     */
    float GetHeight() const noexcept;
    /**
     * @brief Reads the effective size.
     * @return `SetSize` override, else `{GetWidth(), GetHeight()}` when either is
     * individually overridden, else the authored baseline size.
     */
    mfd::Vec2 GetSize() const noexcept;
};

/**
 * @brief Primitive handle specialized for authored square primitives.
 */
class MFD_CLIENT_API SquareHandle : public PrimitiveHandle
{
public:
    SquareHandle(mfd::ReticlePatch& patch,
                 bool* dirty,
                 std::string_view primitiveId,
                 mfd::TransportId transportId = 0,
                 std::unordered_map<std::string, mfd::TransportId>* primitiveTransportIds = nullptr,
                 PrimitiveBaseline baseline = MakeSquareDiamondPrimitiveBaseline());
    /** @brief Stages one fill color override for this square. */
    void SetFillColor(mfd::ColorRgba color);
    /** @brief Stages a built-in color.
     * @param preset Built-in preset; Custom and unknown values throw std::invalid_argument without mutation.
     */
    void SetFillColor(mfd::ColorPreset preset);
    /** @brief Stages whether this square is rendered filled. */
    void SetFilled(bool filled);
    /**
     * @brief Stages one uniform side length for this square.
     * @param side Logical side length applied to both width and height.
     *
     * @note A square is never deformable, so only a single side dimension is
     * exposed; it drives the square width and height together.
     */
    void SetSize(float side);
    /**
     * @brief Reads the effective uniform side length: user override, else authored baseline.
     * @return Currently effective side length applied to both width and height.
     */
    float GetSize() const noexcept;
};

/**
 * @brief Primitive handle specialized for authored diamond primitives.
 */
class MFD_CLIENT_API DiamondHandle : public PrimitiveHandle
{
public:
    DiamondHandle(mfd::ReticlePatch& patch,
                  bool* dirty,
                  std::string_view primitiveId,
                  mfd::TransportId transportId = 0,
                  std::unordered_map<std::string, mfd::TransportId>* primitiveTransportIds = nullptr,
                  PrimitiveBaseline baseline = MakeSquareDiamondPrimitiveBaseline());
    /** @brief Stages one fill color override for this diamond. */
    void SetFillColor(mfd::ColorRgba color);
    /** @brief Stages a built-in color.
     * @param preset Built-in preset; Custom and unknown values throw std::invalid_argument without mutation.
     */
    void SetFillColor(mfd::ColorPreset preset);
    /** @brief Stages whether this diamond is rendered filled. */
    void SetFilled(bool filled);
    void SetWidth(float width);
    void SetHeight(float height);
    void SetSize(mfd::Vec2 size);
    /**
     * @brief Reads the effective width.
     * @return `SetWidth` override, else the x of a `SetSize` override, else authored baseline.
     */
    float GetWidth() const noexcept;
    /**
     * @brief Reads the effective height.
     * @return `SetHeight` override, else the y of a `SetSize` override, else authored baseline.
     */
    float GetHeight() const noexcept;
    /**
     * @brief Reads the effective size.
     * @return `SetSize` override, else `{GetWidth(), GetHeight()}` when either is
     * individually overridden, else the authored baseline size.
     */
    mfd::Vec2 GetSize() const noexcept;
};

/**
 * @brief Primitive handle specialized for authored triangle primitives.
 */
class MFD_CLIENT_API TriangleHandle : public PrimitiveHandle
{
public:
    TriangleHandle(mfd::ReticlePatch& patch,
                   bool* dirty,
                   std::string_view primitiveId,
                   mfd::TransportId transportId = 0,
                   std::unordered_map<std::string, mfd::TransportId>* primitiveTransportIds = nullptr,
                   PrimitiveBaseline baseline = {});
    /** @brief Stages one fill color override for this triangle. */
    void SetFillColor(mfd::ColorRgba color);
    /** @brief Stages a built-in color.
     * @param preset Built-in preset; Custom and unknown values throw std::invalid_argument without mutation.
     */
    void SetFillColor(mfd::ColorPreset preset);
    /** @brief Stages whether this triangle is rendered filled. */
    void SetFilled(bool filled);
    void SetPoints(const std::array<mfd::Vec2, 3>& points);
    /** @brief Reads the effective triangle points: user override, else authored baseline. */
    std::array<mfd::Vec2, 3> GetPoints() const noexcept;
};

/**
 * @brief Primitive handle specialized for authored polyline primitives.
 */
class MFD_CLIENT_API PolylineHandle : public PrimitiveHandle
{
public:
    PolylineHandle(mfd::ReticlePatch& patch,
                   bool* dirty,
                   std::string_view primitiveId,
                   mfd::TransportId transportId = 0,
                   std::unordered_map<std::string, mfd::TransportId>* primitiveTransportIds = nullptr,
                   PrimitiveBaseline baseline = {});
    /** @brief Stages one fill color override for this polyline when it is closed. */
    void SetFillColor(mfd::ColorRgba color);
    /** @brief Stages a built-in color.
     * @param preset Built-in preset; Custom and unknown values throw std::invalid_argument without mutation.
     */
    void SetFillColor(mfd::ColorPreset preset);
    /** @brief Stages whether this polyline is rendered filled when it is closed. */
    void SetFilled(bool filled);
    void SetPoints(std::vector<mfd::Vec2> points);
    void SetClosed(bool closed);
    /**
     * @brief Reads the effective point list: user override, else authored baseline.
     * @return Reference to the currently effective point list.
     *
     * @note The reference aliases storage owned by this handle (the staged
     * patch entry or the authored baseline); it stays valid until the next
     * mutating call on this handle.
     */
    const std::vector<mfd::Vec2>& GetPoints() const noexcept;
    /** @brief Reads the effective closed flag: user override, else authored baseline. */
    bool GetClosed() const noexcept;
};

/**
 * @brief Primitive handle specialized for authored bezier primitives.
 */
class MFD_CLIENT_API BezierHandle : public PrimitiveHandle
{
public:
    BezierHandle(mfd::ReticlePatch& patch,
                 bool* dirty,
                 std::string_view primitiveId,
                 mfd::TransportId transportId = 0,
                 std::unordered_map<std::string, mfd::TransportId>* primitiveTransportIds = nullptr,
                 PrimitiveBaseline baseline = {});
    void SetControlPoints(std::vector<mfd::Vec2> controlPoints);
    void SetSegments(int segments);
    /**
     * @brief Reads the effective control point list: user override, else authored baseline.
     * @return Reference to the currently effective control point list.
     *
     * @note The reference aliases storage owned by this handle (the staged
     * patch entry or the authored baseline); it stays valid until the next
     * mutating call on this handle.
     */
    const std::vector<mfd::Vec2>& GetControlPoints() const noexcept;
    /** @brief Reads the effective segment count: user override, else authored baseline. */
    int GetSegments() const noexcept;
};

/**
 * @brief Primitive handle specialized for authored arc primitives.
 */
class MFD_CLIENT_API ArcHandle : public PrimitiveHandle
{
public:
    ArcHandle(mfd::ReticlePatch& patch,
              bool* dirty,
              std::string_view primitiveId,
              mfd::TransportId transportId = 0,
              std::unordered_map<std::string, mfd::TransportId>* primitiveTransportIds = nullptr,
              PrimitiveBaseline baseline = MakeArcPrimitiveBaseline());
    /** @brief Stages one fill color override for this arc sector. */
    void SetFillColor(mfd::ColorRgba color);
    /** @brief Stages a built-in color.
     * @param preset Built-in preset; Custom and unknown values throw std::invalid_argument without mutation.
     */
    void SetFillColor(mfd::ColorPreset preset);
    /** @brief Stages whether this arc is rendered as a filled sector. */
    void SetFilled(bool filled);
    void SetRadius(float radius);
    void SetStartAngleDegrees(float startAngleDegrees);
    void SetEndAngleDegrees(float endAngleDegrees);
    void SetSegments(int segments);
    /** @brief Reads the effective radius: user override, else authored baseline. */
    float GetRadius() const noexcept;
    /** @brief Reads the effective start angle in degrees: user override, else authored baseline. */
    float GetStartAngleDegrees() const noexcept;
    /** @brief Reads the effective end angle in degrees: user override, else authored baseline. */
    float GetEndAngleDegrees() const noexcept;
    /** @brief Reads the effective segment count: user override, else authored baseline. */
    int GetSegments() const noexcept;
};

/**
 * @brief Primitive handle specialized for authored image primitives.
 */
class MFD_CLIENT_API ImageHandle : public PrimitiveHandle
{
public:
    ImageHandle(mfd::ReticlePatch& patch,
                bool* dirty,
                std::string_view primitiveId,
                mfd::TransportId transportId = 0,
                std::unordered_map<std::string, mfd::TransportId>* primitiveTransportIds = nullptr,
                PrimitiveBaseline baseline = {});
};

/** @brief Generated external stream control; common transforms are inherited. */
class MFD_CLIENT_API ExternalStreamHandle : public PrimitiveHandle
{
public:
    using PrimitiveHandle::PrimitiveHandle;
    /** @brief Consumes subsequent completed frames. */
    void Play();
    /** @brief Retains the current image without consuming new frames. */
    void Pause();
    /** @brief Clears the image and invalidates pending publications. */
    void Stop();
    /** @brief Sets logical display size, independent of producer pixel resolution.
     * @param size Positive logical width and height.
     */
    void SetSize(mfd::Vec2 size);
    /** @brief Binds the generated UI's cached feedback owner.
     * @param feedback Owner that outlives this generated handle.
     */
    void BindFeedback(RuntimeFeedbackState* feedback) noexcept;
    /** @brief Reads cached status, without network or GPU calls. */
    mfd::ExternalStreamStatus GetStatus() const;
    /** @brief Returns the last consumed frame number; not a presentation counter. */
    std::uint64_t GetLastConsumedFrame() const;
private:
    RuntimeFeedbackState* feedback_ = nullptr;
    std::uint64_t stopToken_ = 0;
};

class MFD_CLIENT_API Reticle
{
public:
    Reticle(std::string_view pageName,
            std::string_view reticleId,
            mfd::TransportId pageTransportId = 0,
            mfd::TransportId reticleTransportId = 0,
            ReticleBaseline baseline = {});
    Reticle(const Reticle&) = delete;
    Reticle& operator=(const Reticle&) = delete;
    Reticle(Reticle&&) = delete;
    Reticle& operator=(Reticle&&) = delete;

    /** @brief Clears the local dirty flag without discarding the staged patch. */
    void ClearDirty() noexcept;
    /**
     * @brief Legacy alias preserving the historical local-only reset behavior.
     *
     * @note Prefer `ClearDirty()` for new code, or generated-UI `Initialize()`
     * when the intent is to restore the runtime window to its authored state.
     */
    void Reset() noexcept;
    /**
     * @brief Realigns the local reticle baseline with the authored document state.
     *
     * @note This helper updates only the client-side baseline. Generated UI
     * roots pair it with `ResetWindowCommand` to reset the runtime window.
     */
    void ResetToAuthored() noexcept;

    void SetVisible(bool visible);
    void SetBlinkEnabled(bool enabled);
    void SetBlink(bool enabled, const BlinkType& blinkType);
    void SetBlinkType(const BlinkType& blinkType);
    void ClearBlinkType();
    void SetPosition(mfd::Vec2 position);
    void SetRotationDegrees(float rotationDegrees);
    /** @brief Stages one reticle-level non-uniform scale override. */
    void SetScale(mfd::Vec2 scale);
    void SetColor(mfd::ColorRgba color);
    /** @brief Stages a built-in color.
     * @param preset Built-in preset; Custom and unknown values throw std::invalid_argument without mutation.
     */
    void SetColor(mfd::ColorPreset preset);
    void SetThickness(float thickness);
    void SetText(std::string value);
    void SetText(std::string_view primitiveId, std::string value);
    void SetLetterSpacing(float letterSpacing);
    void SetLetterSpacing(std::string_view primitiveId, float letterSpacing);

    /** @brief Reads the effective visibility: user override, else authored baseline. */
    bool GetVisible() const noexcept;
    /** @brief Reads the effective position: user override, else authored baseline. */
    mfd::Vec2 GetPosition() const noexcept;
    /** @brief Reads the effective rotation: user override, else authored baseline. */
    float GetRotationDegrees() const noexcept;
    /** @brief Reads the effective scale: user override, else authored baseline. */
    mfd::Vec2 GetScale() const noexcept;
    /**
     * @brief Reads the effective reticle-level text: user override, else authored baseline.
     * @return View over the currently effective reticle-level text.
     *
     * @note The returned view aliases storage owned by this reticle; it stays
     * valid until the next mutating call on this reticle.
     */
    std::string_view GetText() const noexcept;

    bool AppendCommands(std::vector<mfd::UserCommand>& commands);

protected:
    const mfd::ReticlePatch& DesiredPatch() const noexcept;
    mfd::ReticlePatch& MutableDesiredPatch() noexcept;
    bool* DirtyFlag() noexcept;
    std::unordered_map<std::string, mfd::TransportId>* PrimitiveTransportIds() noexcept;

private:
    void PopulateGeneratedIdentifiers(mfd::UpdateReticleCommand& command) const;

    std::string pageName_;
    std::string reticleId_;
    mfd::TransportId pageTransportId_ = 0;
    mfd::TransportId reticleTransportId_ = 0;
    std::unordered_map<std::string, mfd::TransportId> primitiveTransportIds_ {};
    mfd::ReticlePatch desiredPatch_ {};
    mfd::ReticlePatch lastSentPatch_ {};
    bool dirty_ = false;
    ReticleBaseline baseline_ {};

public:
    ReticleBlink Blink;
};

/**
 * @brief Page-scoped optional strobe control surface emitted by generated APIs.
 */
class MFD_CLIENT_API StrobeHandle
{
public:
    /**
     * @brief Builds one page-scoped strobe handle for one legacy single-strobe page.
     * @param pageName Owning authored page name.
     * @param info Authored strobe metadata.
     * @param pageTransportId Optional generated transport id of the owning page.
     */
    explicit StrobeHandle(std::string_view pageName,
                          StrobeInfo info = {},
                          mfd::TransportId pageTransportId = 0);
    /**
     * @brief Builds one page-scoped strobe handle over an authored strobe catalog.
     * @param pageName Owning authored page name.
     * @param strobes Named selectable strobes exposed by the generated page.
     * @param pageTransportId Optional generated transport id of the owning page.
     *
     * @note When `strobes` contains at least one default-active entry, that
     * selection becomes the initial authored active strobe. Otherwise the first
     * provided entry becomes the authored active strobe.
     */
    StrobeHandle(std::string_view pageName,
                 std::initializer_list<StrobeType> strobes,
                 mfd::TransportId pageTransportId = 0);

    /** @brief Clears the local dirty flag without discarding staged strobe values. */
    void ClearDirty() noexcept;
    /**
     * @brief Legacy alias preserving the historical local-only reset behavior.
     *
     * @note Prefer `ClearDirty()` for new code, or generated-UI `Initialize()`
     * when the intent is to restore the runtime window to its authored state.
     */
    void Reset() noexcept;
    /**
     * @brief Restores the authored default strobe selection and clears local overrides.
     *
     * @note This helper updates only the client-side baseline.
     */
    void ResetToAuthored() noexcept;

    /**
     * @brief Reports whether this handle can address at least one authored strobe.
     * @return `true` when the page exposes one valid strobe entry.
     */
    bool IsValid() const noexcept;
    /**
     * @brief Returns the owning authored page name.
     * @return Page name used by generated and raw helper paths.
     */
    std::string_view PageName() const noexcept;
    /**
     * @brief Returns the currently selected authored strobe entry.
     * @return Pointer to the current entry, or `nullptr` when the page has no strobe.
     */
    const StrobeType* SelectedType() const noexcept;
    /**
     * @brief Returns the authored metadata of the currently selected strobe.
     * @return Metadata of the selected entry, or an invalid default metadata block.
     */
    const StrobeInfo& Info() const noexcept;
    /**
     * @brief Selects one authored strobe entry on the page.
     * @param strobeType Generated strobe entry emitted by the page API.
     */
    StrobeHandle& operator=(const StrobeType& strobeType);
    /**
     * @brief Selects one authored strobe entry on the page.
     * @param strobeType Generated strobe entry emitted by the page API.
     */
    void Use(const StrobeType& strobeType);
    /**
     * @brief Reports whether one generated strobe entry is currently selected.
     * @param strobeType Generated strobe entry emitted by the page API.
     * @return `true` when the handle currently targets that entry.
     */
    bool IsSelected(const StrobeType& strobeType) const noexcept;

    /**
     * @brief Stages the active flag of the currently selected strobe entry.
     * @param active Desired active state.
     */
    void SetActive(bool active);
    /**
     * @brief Stages the requested logical position of the currently selected strobe entry.
     * @param position Desired page-space strobe position.
     */
    void SetPosition(mfd::Vec2 position);

    /**
     * @brief Appends one `UpdateStrobeCommand` when the staged state changed.
     * @param commands Destination command list.
     * @return `true` when one command was appended.
     *
     * @note The emitted command keeps the page-scoped mutation model but may
     * carry the generated id of the selected authored strobe entry when
     * available.
     */
    bool AppendCommands(std::vector<mfd::UserCommand>& commands);

private:
    const StrobeType* ResolveSelectedType() const noexcept;
    void SelectDefaultStrobe() noexcept;

    std::string pageName_;
    mfd::TransportId pageTransportId_ = 0;
    std::vector<StrobeType> strobes_ {};
    mfd::TransportId desiredStrobeId_ = 0;
    std::string desiredStrobeNameNormalized_ {};
    mfd::TransportId lastSentStrobeId_ = 0;
    std::string lastSentStrobeNameNormalized_ {};
    std::optional<bool> desiredActive_ {};
    std::optional<bool> lastSentActive_ {};
    std::optional<mfd::Vec2> desiredPosition_ {};
    std::optional<mfd::Vec2> lastSentPosition_ {};
    bool dirty_ = false;
};

class MFD_CLIENT_API TextReticle final : public Reticle
{
public:
    TextReticle(std::string_view pageName,
                std::string_view reticleId,
                std::string_view primitiveId,
                mfd::TransportId pageTransportId = 0,
                mfd::TransportId reticleTransportId = 0,
                mfd::TransportId primitiveTransportId = 0);

    void SetValue(std::string value);
    /**
     * @brief Reads back the value previously staged by `SetValue`.
     * @return View over the staged value, or an empty view when none was staged.
     *
     * @note This is the symmetric read of `SetValue`: it targets the same text
     * primitive `SetValue` writes to, not the reticle-level `GetText`. The
     * hand-written `TextReticle` carries no authored primitive baseline, so
     * before any `SetValue` the view is empty. Generated wrappers that expose
     * `SetValue` instead resolve through their typed primitive handle and so
     * also report the authored JSON text and the C++ model default.
     */
    std::string_view GetValue() const noexcept;

private:
    std::string primitiveId_;
};

class MFD_CLIENT_API DynamicReticle
{
public:
    explicit DynamicReticle(std::string_view reticleId, ReticleBaseline baseline = {});
    virtual ~DynamicReticle() = default;
    DynamicReticle(const DynamicReticle&) = delete;
    DynamicReticle& operator=(const DynamicReticle&) = delete;
    DynamicReticle(DynamicReticle&&) = delete;
    DynamicReticle& operator=(DynamicReticle&&) = delete;

    /** @brief Clears the local dirty flag without discarding the staged patch. */
    void ClearDirty() noexcept;
    /**
     * @brief Marks this reticle unseen for the next raw `DynamicReticleSet` cycle.
     *
     * @note Generated APIs do not expose this helper because their reset model
     * is authored-state based rather than presence-cycle based.
     */
    void Reset() noexcept;

    const std::string& Id() const noexcept;
    bool IsAlive() const noexcept;
    bool IsStrobeCaptured() const noexcept;

    void SetVisible(bool visible);
    void SetBlinkEnabled(bool enabled);
    void SetBlink(bool enabled, const BlinkType& blinkType);
    void SetBlinkType(const BlinkType& blinkType);
    void ClearBlinkType();
    void SetPosition(mfd::Vec2 position);
    void SetRotationDegrees(float rotationDegrees);
    /** @brief Stages one dynamic-reticle non-uniform scale override. */
    void SetScale(mfd::Vec2 scale);
    void SetColor(mfd::ColorRgba color);
    /** @brief Stages a built-in color.
     * @param preset Built-in preset; Custom and unknown values throw std::invalid_argument without mutation.
     */
    void SetColor(mfd::ColorPreset preset);
    void SetThickness(float thickness);
    void SetText(std::string value);
    void SetText(std::string_view primitiveId, std::string value);
    void SetLetterSpacing(float letterSpacing);
    void SetLetterSpacing(std::string_view primitiveId, float letterSpacing);

    /** @brief Reads the effective visibility: user override, else authored baseline. */
    bool GetVisible() const noexcept;
    /** @brief Reads the effective position: user override, else authored baseline. */
    mfd::Vec2 GetPosition() const noexcept;
    /** @brief Reads the effective rotation: user override, else authored baseline. */
    float GetRotationDegrees() const noexcept;
    /** @brief Reads the effective scale: user override, else authored baseline. */
    mfd::Vec2 GetScale() const noexcept;
    /**
     * @brief Reads the effective reticle-level text: user override, else authored baseline.
     * @return View over the currently effective reticle-level text.
     *
     * @note The returned view aliases storage owned by this reticle; it stays
     * valid until the next mutating call on this reticle.
     */
    std::string_view GetText() const noexcept;

protected:
    mfd::ReticlePatch& MutableDesiredPatch() noexcept;
    bool* DirtyFlag() noexcept;
    std::unordered_map<std::string, mfd::TransportId>* PrimitiveTransportIds() noexcept;

private:
    friend class DynamicReticleSet;
    friend class GeneratedDynamicReticleSet;

    const mfd::ReticlePatch& DesiredPatch() const noexcept;
    void PopulateGeneratedIdentifiers(mfd::ReticlePatch& patch, bool useGeneratedBlinkTypeId) const;
    void BindRuntimeFeedback(mfd::TransportId pageTransportId, RuntimeFeedbackState* feedbackState) noexcept;
    void ResetToAuthored() noexcept;
    void MarkDead() noexcept;

    std::string reticleId_;
    mfd::TransportId feedbackPageTransportId_ = 0;
    RuntimeFeedbackState* feedbackState_ = nullptr;
    mfd::RuntimeDynamicId runtimeReticleId_ = 0;
    std::unordered_map<std::string, mfd::TransportId> primitiveTransportIds_ {};
    mfd::ReticlePatch desiredPatch_ {};
    mfd::ReticlePatch lastSentPatch_ {};
    bool dirty_ = false;
    bool seenThisCycle_ = false;
    bool published_ = false;
    bool alive_ = true;
    ReticleBaseline baseline_ {};

public:
    ReticleBlink Blink;
};

/**
 * @brief Generated high-level dynamic-reticle set hiding internal instance identifiers.
 */
class MFD_CLIENT_API GeneratedDynamicReticleSet
{
public:
    GeneratedDynamicReticleSet(std::string_view pageName,
                               std::string_view templateId,
                               mfd::TransportId pageTransportId = 0,
                               mfd::TransportId templateTransportId = 0,
                               RuntimeFeedbackState* feedbackState = nullptr);
    virtual ~GeneratedDynamicReticleSet() = default;
    GeneratedDynamicReticleSet(const GeneratedDynamicReticleSet&) = delete;
    GeneratedDynamicReticleSet& operator=(const GeneratedDynamicReticleSet&) = delete;
    GeneratedDynamicReticleSet(GeneratedDynamicReticleSet&&) = delete;
    GeneratedDynamicReticleSet& operator=(GeneratedDynamicReticleSet&&) = delete;

    /** @brief Clears local dirty flags without changing current generated-reticle lifetime intent. */
    void ClearDirty() noexcept;
    /**
     * @brief Resets the generated set to the authored baseline and invalidates created handles.
     *
     * @note Published runtime instances are expected to be removed by an
     * enclosing `ResetWindowCommand`.
     */
    void ResetToAuthored() noexcept;
    /**
     * @brief Legacy alias kept for generated callers that previously used `Reset()`.
     *
     * @note This now maps to `ResetToAuthored()`.
     */
    void Reset() noexcept;
    /** @brief Enables or disables all generated dynamic reticles of this page/template set at runtime. */
    void SetVisible(bool visible);
    /** @brief Enables or disables strobe-magnet eligibility for all generated dynamic reticles of this page/template set.
     *  @note Dynamic sets are non-magnetized by default until this opt-in is enabled.
     */
    void SetStrobeMagnetEnabled(bool enabled);
    /**
     * @brief Creates one generated dynamic reticle with stable reference lifetime.
     * @return Reference remaining valid until this set is destroyed.
     * @throws std::length_error When 4096 retained references have already been created.
     * @note Removed entries remain as invalid tombstones because reclaiming their storage
     * would make previously returned references dangle or alias a newer instance.
     */
    DynamicReticle& Create();
    void Remove(DynamicReticle& reticle);
    std::size_t AppendCommands(std::vector<mfd::UserCommand>& commands);
    std::size_t AppendRemovalCommands(std::vector<mfd::UserCommand>& commands);

protected:
    virtual std::unique_ptr<DynamicReticle> CreateReticle(std::string_view reticleId) = 0;

private:
    struct DynamicEntry
    {
        std::unique_ptr<DynamicReticle> reticle {};
        bool removeRequested = false;
    };

    void BindReticleRuntimeFeedback(DynamicReticle& reticle) noexcept;
    std::string NextReticleId();
    mfd::RuntimeDynamicId NextRuntimeReticleId();
    DynamicEntry* FindEntry(const DynamicReticle& reticle) noexcept;

    std::string pageName_;
    std::string templateId_;
    mfd::TransportId pageTransportId_ = 0;
    mfd::TransportId templateTransportId_ = 0;
    RuntimeFeedbackState* feedbackState_ = nullptr;
    std::vector<DynamicEntry> reticles_ {};
    std::unordered_map<const DynamicReticle*, std::size_t> reticleIndexByAddress_ {};
    bool desiredVisible_ = true;
    bool lastSentVisible_ = true;
    bool visibilityDirty_ = false;
    bool desiredStrobeMagnetEnabled_ = false;
    bool lastSentStrobeMagnetEnabled_ = false;
    bool strobeMagnetDirty_ = false;
    std::uint32_t runtimeIdSessionNonce_ = 0;
    std::uint64_t nextReticleSequence_ = 1;
};

class MFD_CLIENT_API DynamicReticleSet
{
public:
    DynamicReticleSet(std::string_view pageName,
                      std::string_view templateId,
                      mfd::TransportId pageTransportId = 0,
                      mfd::TransportId templateTransportId = 0,
                      RuntimeFeedbackState* feedbackState = nullptr);
    DynamicReticleSet(const DynamicReticleSet&) = delete;
    DynamicReticleSet& operator=(const DynamicReticleSet&) = delete;
    DynamicReticleSet(DynamicReticleSet&&) = delete;
    DynamicReticleSet& operator=(DynamicReticleSet&&) = delete;

    void Reset() noexcept;
    /** @brief Enables or disables all dynamic reticles of this page/template set at runtime. */
    void SetVisible(bool visible);
    /** @brief Enables or disables strobe-magnet eligibility for all dynamic reticles of this page/template set.
     *  @note Dynamic sets are non-magnetized by default until this opt-in is enabled.
     */
    void SetStrobeMagnetEnabled(bool enabled);
    /**
     * @brief Finds or creates one named dynamic reticle with stable reference lifetime.
     * @param reticleId Caller-owned identifier of the dynamic reticle.
     * @return Reference remaining valid until this set is destroyed.
     * @throws std::length_error When 4096 distinct identifiers are already retained.
     */
    DynamicReticle& Upsert(std::string_view reticleId);
    std::size_t AppendCommands(std::vector<mfd::UserCommand>& commands);
    std::size_t AppendRemovalCommands(std::vector<mfd::UserCommand>& commands);

private:
    void BindReticleRuntimeFeedback(DynamicReticle& reticle) noexcept;
    DynamicReticle* Find(std::string_view reticleId) noexcept;

    std::string pageName_;
    std::string templateId_;
    mfd::TransportId pageTransportId_ = 0;
    mfd::TransportId templateTransportId_ = 0;
    RuntimeFeedbackState* feedbackState_ = nullptr;
    std::vector<std::unique_ptr<DynamicReticle>> reticles_ {};
    std::unordered_map<std::string_view, DynamicReticle*> reticlesById_ {};
    bool desiredVisible_ = true;
    bool lastSentVisible_ = true;
    bool visibilityDirty_ = false;
    bool desiredStrobeMagnetEnabled_ = false;
    bool lastSentStrobeMagnetEnabled_ = false;
    bool strobeMagnetDirty_ = false;
};

class MFD_CLIENT_API WindowDisplay
{
public:
    /** @brief Clears the local dirty flag without discarding the staged display patch. */
    void ClearDirty() noexcept;
    /**
     * @brief Legacy alias preserving the historical local-only reset behavior.
     *
     * @note Prefer `ClearDirty()` for new code, or generated-UI `Initialize()`
     * when the intent is to restore the runtime window to its authored state.
     */
    void Reset() noexcept;
    /**
     * @brief Restores the local display baseline to the authored window defaults.
     *
     * @note This helper updates only the client-side baseline.
     */
    void ResetToAuthored() noexcept;

    void SetColorInverted(bool invertColors);
    void SetBrightness(float brightness);
    void SetDisabled(bool disabled);

    bool AppendCommands(std::vector<mfd::UserCommand>& commands);

private:
    mfd::WindowDisplayPatch desiredPatch_ {};
    mfd::WindowDisplayPatch lastSentPatch_ {};
    bool dirty_ = false;
};
} // namespace mfd::client
