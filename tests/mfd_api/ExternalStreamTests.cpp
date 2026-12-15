#include <gtest/gtest.h>
#include <algorithm>
#include <cstdarg>
#include <cstring>
#include <filesystem>
#include <limits>
#include <string>
#include <vector>
#include "mfd/control/CommandProcessor.h"
#include "mfd/control/WindowFeedback.h"
#include "mfd/io/JsonLoader.h"
#include "mfd/model/RuntimeBudgets.h"
#include "mfd/runtime/SceneRegistry.h"
#include "ExternalStreamRegistry.h"

namespace
{
std::filesystem::path StreamExample()
{
    return std::filesystem::path(__FILE__).parent_path().parent_path().parent_path() /
           "examples/external_stream/assets/windows/external_stream_window.json";
}
mfd::ExternalStreamGeometry StreamGeometry(const mfd::SceneRegistry& scene)
{
    for (const auto& view : scene.CollectActiveReticleViews())
        if (view.group && view.group->id == "left")
            return std::get<mfd::ExternalStreamGeometry>(view.group->primitives.front().geometry);
    throw std::runtime_error("Example stream not found");
}
mfd::ReticleGroup StreamReticle(const std::string& streamId)
{
    mfd::Primitive primitive;
    primitive.id = "stream";
    primitive.type = mfd::PrimitiveType::ExternalStream;
    mfd::ExternalStreamGeometry geometry;
    geometry.streamId = streamId;
    primitive.geometry = geometry;
    mfd::ReticleGroup reticle;
    reticle.id = streamId;
    reticle.primitives.push_back(primitive);
    return reticle;
}
std::vector<std::string> ActiveStreamIds(const mfd::ExternalStreamRegistry& registry)
{
    std::vector<std::string> ids;
    for (const auto& feedback : registry.Feedback()) ids.push_back(feedback.streamId);
    return ids;
}
bool Contains(const std::vector<std::string>& ids, const std::string& id)
{
    return std::find(ids.begin(), ids.end(), id) != ids.end();
}
TEST(ExternalStreamRegistry, VisibleStreamIsNotEvictedByHiddenStreamsAtTheLimit)
{
    mfd::ExternalStreamRegistry registry;
    for (int frame = 0; frame < 3; ++frame)
    {
        registry.BeginFrame();
        for (const char* hidden : {"h1", "h2", "h3", "h4"}) registry.Observe(StreamReticle(hidden), false);
        registry.Observe(StreamReticle("shown"), true);
        registry.Update();
        const auto active = ActiveStreamIds(registry);
        ASSERT_EQ(active.size(), 4U) << "frame " << frame;
        EXPECT_TRUE(Contains(active, "shown")) << "frame " << frame;
        registry.EndFrame();
    }
}
TEST(ExternalStreamRegistry, VisibleStreamSurvivesEveryObservationOrder)
{
    const std::vector<std::string> hidden {"h1", "h2", "h3", "h4", "h5", "h6", "h7"};
    for (std::size_t visiblePosition = 0; visiblePosition <= hidden.size(); ++visiblePosition)
    {
        mfd::ExternalStreamRegistry registry;
        for (int frame = 0; frame < 2; ++frame)
        {
            registry.BeginFrame();
            for (std::size_t index = 0; index <= hidden.size(); ++index)
            {
                if (index == visiblePosition) registry.Observe(StreamReticle("shown"), true);
                if (index < hidden.size()) registry.Observe(StreamReticle(hidden[index]), false);
            }
            registry.Update();
            EXPECT_TRUE(Contains(ActiveStreamIds(registry), "shown"))
                << "position " << visiblePosition << " frame " << frame;
            registry.EndFrame();
        }
    }
}
TEST(ExternalStreamRegistry, VisibleStreamInTheLastObservationSlotTakesAnEndpointFromHiddenStreams)
{
    // The registry tracks 64 stream ids per frame and hands out four endpoints.
    constexpr int kObservedIdsPerFrame = 64;
    constexpr int kHiddenOwners = 4;
    mfd::ExternalStreamRegistry registry;
    registry.BeginFrame();
    for (const char* hidden : {"a1", "a2", "a3", "a4"}) registry.Observe(StreamReticle(hidden), false);
    registry.Update();
    registry.EndFrame();

    // The four hidden endpoint owners, 59 other hidden ids and the visible stream fill the table
    // exactly: the visible stream is still tracked and takes the endpoint of the last hidden owner.
    registry.BeginFrame();
    for (const char* hidden : {"a1", "a2", "a3", "a4"}) registry.Observe(StreamReticle(hidden), false);
    for (int index = 0; index < kObservedIdsPerFrame - kHiddenOwners - 1; ++index)
        registry.Observe(StreamReticle("filler" + std::to_string(index)), false);
    registry.Observe(StreamReticle("shown"), true);
    registry.Update();
    const std::vector<std::string> withVisibleStream {"shown", "a1", "a2", "a3"};
    EXPECT_EQ(ActiveStreamIds(registry), withVisibleStream);
    registry.EndFrame();

    // One more hidden id ahead of it leaves no slot for the visible stream: it is not tracked in
    // that frame, loses its endpoint and the four hidden owners are active again.
    registry.BeginFrame();
    for (const char* hidden : {"a1", "a2", "a3", "a4"}) registry.Observe(StreamReticle(hidden), false);
    for (int index = 0; index < kObservedIdsPerFrame - kHiddenOwners; ++index)
        registry.Observe(StreamReticle("filler" + std::to_string(index)), false);
    registry.Observe(StreamReticle("shown"), true);
    registry.Update();
    const std::vector<std::string> withoutVisibleStream {"a1", "a2", "a3", "a4"};
    EXPECT_EQ(ActiveStreamIds(registry), withoutVisibleStream);
    registry.EndFrame();
}
TEST(ExternalStreamRegistry, SelectionBeyondFourVisibleStreamsIsDeterministicAndStable)
{
    mfd::ExternalStreamRegistry registry;
    const std::vector<std::string> expected {"v1", "v2", "v3", "v4"};
    for (int frame = 0; frame < 3; ++frame)
    {
        registry.BeginFrame();
        for (const char* visible : {"v1", "v2", "v3", "v4", "v5", "v6"}) registry.Observe(StreamReticle(visible), true);
        registry.Update();
        EXPECT_EQ(ActiveStreamIds(registry), expected) << "frame " << frame;
        registry.EndFrame();
    }

    // Hiding one active stream hands its endpoint to the next visible one, then showing it again
    // must not evict the streams that are still displayed.
    registry.BeginFrame();
    registry.Observe(StreamReticle("v1"), false);
    for (const char* visible : {"v2", "v3", "v4", "v5", "v6"}) registry.Observe(StreamReticle(visible), true);
    registry.Update();
    const std::vector<std::string> afterHide {"v2", "v3", "v4", "v5"};
    EXPECT_EQ(ActiveStreamIds(registry), afterHide);
    registry.EndFrame();

    registry.BeginFrame();
    for (const char* visible : {"v1", "v2", "v3", "v4", "v5", "v6"}) registry.Observe(StreamReticle(visible), true);
    registry.Update();
    EXPECT_EQ(ActiveStreamIds(registry), afterHide);
    registry.EndFrame();
}
TEST(ExternalStreamRegistry, DuplicateConsumersStillReportTheirDiagnostic)
{
    mfd::ExternalStreamRegistry registry;
    registry.BeginFrame();
    registry.Observe(StreamReticle("twice"), true);
    registry.Observe(StreamReticle("twice"), true);
    registry.Update();
    ASSERT_EQ(registry.Feedback().size(), 1U);
    EXPECT_EQ(registry.Feedback().front().status.result, mfd::StreamResult::Error);
    EXPECT_FALSE(registry.Feedback().front().status.hasImage);
    registry.EndFrame();
}
const mfd::ExternalStreamFeedback* FindFeedback(const mfd::ExternalStreamRegistry& registry, const std::string& id)
{
    for (const auto& feedback : registry.Feedback())
        if (feedback.streamId == id) return &feedback;
    return nullptr;
}
bool ReportsDuplicate(const mfd::ExternalStreamFeedback& feedback)
{
    return feedback.status.result == mfd::StreamResult::Error && !feedback.status.hasImage &&
           feedback.status.diagnostic.find("Duplicate streamId") != std::string::npos;
}
/** One observed primitive of a synthetic frame. */
struct Reference
{
    std::string streamId;
    bool visible = false;
};
void ObserveFrame(mfd::ExternalStreamRegistry& registry, const std::vector<Reference>& references)
{
    registry.BeginFrame();
    for (const Reference& reference : references) registry.Observe(StreamReticle(reference.streamId), reference.visible);
    registry.Update();
}
int receiverCreations = 0;
void CountReceiverCreation(int /*logLevel*/, const char* text, va_list /*arguments*/)
{
    // The registry logs this line exactly once per receiver it creates.
    constexpr char kCreationPrefix[] = "External stream: instance=";
    if (std::strncmp(text, kCreationPrefix, sizeof(kCreationPrefix) - 1U) == 0) ++receiverCreations;
}
/** Counts receivers created by registries while it is alive. */
class ReceiverCreationCounter
{
public:
    ReceiverCreationCounter() { receiverCreations = 0; SetTraceLogCallback(CountReceiverCreation); }
    ~ReceiverCreationCounter() { SetTraceLogCallback(nullptr); }
    ReceiverCreationCounter(const ReceiverCreationCounter&) = delete;
    ReceiverCreationCounter& operator=(const ReceiverCreationCounter&) = delete;
    int Count() const noexcept { return receiverCreations; }
};
TEST(ExternalStreamRegistry, DuplicateSplitAroundAFullObservationTableIsNeverASingleConsumer)
{
    // "dup" is referenced once hidden, then once visible, with nine other ids observed in between.
    const std::vector<Reference> frame {
        {"dup", false}, {"other", false}, {"v1", true}, {"v2", true}, {"v3", true}, {"v4", true},
        {"v5", true}, {"v6", true}, {"extra", true}, {"dup", true}};
    const std::vector<std::string> expected {"v1", "v2", "v3", "v4"};
    mfd::ExternalStreamRegistry registry;
    for (int frameIndex = 0; frameIndex < 4; ++frameIndex)
    {
        ObserveFrame(registry, frame);
        const mfd::ExternalStreamFeedback* duplicate = FindFeedback(registry, "dup");
        EXPECT_TRUE(duplicate == nullptr || ReportsDuplicate(*duplicate)) << "frame " << frameIndex;
        EXPECT_EQ(ActiveStreamIds(registry), expected) << "frame " << frameIndex;
        registry.EndFrame();
    }
}
TEST(ExternalStreamRegistry, DuplicateIsRejectedForEveryTraversalOrder)
{
    // Two references to "dup" and nine single consumers: wherever the two references are met,
    // "dup" must lose to the single consumers and can never be reported as a valid stream.
    const std::vector<std::string> singles {"s1", "s2", "s3", "s4", "s5", "s6", "s7", "s8", "s9"};
    for (std::size_t first = 0; first <= singles.size(); ++first)
    {
        for (std::size_t second = first; second <= singles.size(); ++second)
        {
            for (const bool hiddenFirst : {true, false})
            {
                std::vector<Reference> frame;
                for (std::size_t index = 0; index <= singles.size(); ++index)
                {
                    if (index == first) frame.push_back({"dup", !hiddenFirst});
                    if (index == second) frame.push_back({"dup", hiddenFirst});
                    if (index < singles.size()) frame.push_back({singles[index], true});
                }
                mfd::ExternalStreamRegistry registry;
                for (int frameIndex = 0; frameIndex < 2; ++frameIndex)
                {
                    ObserveFrame(registry, frame);
                    const std::vector<std::string> expected {"s1", "s2", "s3", "s4"};
                    EXPECT_EQ(ActiveStreamIds(registry), expected)
                        << "first " << first << " second " << second << " hiddenFirst " << hiddenFirst
                        << " frame " << frameIndex;
                    registry.EndFrame();
                }
            }
        }
    }
}
TEST(ExternalStreamRegistry, VisibilityIsAggregatedOverMixedReferencesInEitherOrder)
{
    // One visible and one hidden reference make a visible duplicate: it outranks hidden streams
    // and reports its diagnostic, whichever reference is observed last.
    for (const bool visibleFirst : {true, false})
    {
        mfd::ExternalStreamRegistry registry;
        ObserveFrame(registry, {{"h1", false}, {"h2", false}, {"h3", false}, {"h4", false},
                                {"mixed", visibleFirst}, {"mixed", !visibleFirst}});
        const mfd::ExternalStreamFeedback* mixed = FindFeedback(registry, "mixed");
        ASSERT_NE(mixed, nullptr) << "visibleFirst " << visibleFirst;
        EXPECT_TRUE(ReportsDuplicate(*mixed)) << "visibleFirst " << visibleFirst;
        EXPECT_EQ(ActiveStreamIds(registry).size(), 4U);
        registry.EndFrame();
    }
}
TEST(ExternalStreamRegistry, OnlyTheStreamReferencedTwiceReportsADuplicateAmongFourteenObservedIds)
{
    mfd::ExternalStreamRegistry registry;
    std::vector<Reference> frame;
    for (int index = 0; index < 12; ++index) frame.push_back({"hidden" + std::to_string(index), false});
    frame.push_back({"pair", true});
    frame.push_back({"solo", true});
    frame.push_back({"pair", true});
    for (int frameIndex = 0; frameIndex < 3; ++frameIndex)
    {
        ObserveFrame(registry, frame);
        const std::vector<std::string> expected {"solo", "pair", "hidden0", "hidden1"};
        EXPECT_EQ(ActiveStreamIds(registry), expected) << "frame " << frameIndex;
        const mfd::ExternalStreamFeedback* pair = FindFeedback(registry, "pair");
        const mfd::ExternalStreamFeedback* solo = FindFeedback(registry, "solo");
        ASSERT_NE(pair, nullptr);
        ASSERT_NE(solo, nullptr);
        EXPECT_TRUE(ReportsDuplicate(*pair)) << "frame " << frameIndex;
        EXPECT_FALSE(ReportsDuplicate(*solo)) << "frame " << frameIndex;
        registry.EndFrame();
    }
}
TEST(ExternalStreamRegistry, FourActiveStreamsKeepTheirReceiversWhileHiddenStreamsComeAndGo)
{
    ReceiverCreationCounter creations;
    mfd::ExternalStreamRegistry registry;
    const std::vector<Reference> active {{"a1", true}, {"a2", true}, {"a3", true}, {"a4", true}};
    const std::vector<std::string> expected {"a1", "a2", "a3", "a4"};

    ObserveFrame(registry, active);
    registry.EndFrame();
    ASSERT_EQ(creations.Count(), 4);

    // Hidden streams observed before, between and after the active ones never take an endpoint.
    std::vector<Reference> crowded;
    for (int index = 0; index < 5; ++index) crowded.push_back({"before" + std::to_string(index), false});
    crowded.push_back(active[0]);
    crowded.push_back({"between", false});
    crowded.insert(crowded.end(), active.begin() + 1, active.end());
    for (int index = 0; index < 5; ++index) crowded.push_back({"after" + std::to_string(index), false});
    for (int frameIndex = 0; frameIndex < 3; ++frameIndex)
    {
        ObserveFrame(registry, crowded);
        EXPECT_EQ(ActiveStreamIds(registry), expected) << "crowded frame " << frameIndex;
        registry.EndFrame();
    }
    ObserveFrame(registry, active);
    EXPECT_EQ(ActiveStreamIds(registry), expected);
    registry.EndFrame();
    EXPECT_EQ(creations.Count(), 4);
}
TEST(ExternalStreamRegistry, IdenticalFramesNeverRecreateReceivers)
{
    ReceiverCreationCounter creations;
    mfd::ExternalStreamRegistry registry;
    // The frame that used to evict "dup" while observing and to give it a fresh receiver afterwards.
    const std::vector<Reference> frame {
        {"dup", false}, {"other", false}, {"v1", true}, {"v2", true}, {"v3", true}, {"v4", true},
        {"v5", true}, {"v6", true}, {"extra", true}, {"dup", true}};
    for (int frameIndex = 0; frameIndex < 5; ++frameIndex)
    {
        ObserveFrame(registry, frame);
        registry.EndFrame();
        EXPECT_EQ(creations.Count(), 4) << "frame " << frameIndex;
    }
}
TEST(ExternalStreamRegistry, ConsumerCountTransitionsBetweenFramesAreReportedExactly)
{
    mfd::ExternalStreamRegistry registry;
    std::vector<Reference> single;
    for (int index = 0; index < 9; ++index) single.push_back({"hidden" + std::to_string(index), false});
    single.push_back({"stream", true});
    std::vector<Reference> duplicated = single;
    duplicated.insert(duplicated.begin(), Reference {"stream", false});

    for (int cycle = 0; cycle < 2; ++cycle)
    {
        ObserveFrame(registry, single);
        const mfd::ExternalStreamFeedback* alone = FindFeedback(registry, "stream");
        ASSERT_NE(alone, nullptr) << "cycle " << cycle;
        EXPECT_FALSE(ReportsDuplicate(*alone)) << "cycle " << cycle;
        registry.EndFrame();

        ObserveFrame(registry, duplicated);
        const mfd::ExternalStreamFeedback* shared = FindFeedback(registry, "stream");
        ASSERT_NE(shared, nullptr) << "cycle " << cycle;
        EXPECT_TRUE(ReportsDuplicate(*shared)) << "cycle " << cycle;
        registry.EndFrame();
    }
}
TEST(ExternalStreamRegistry, IdsBeyondTheObservationTableNeverGetAnEndpoint)
{
    // The table tracks 64 ids per frame. Ids met after it is full are ignored for the frame, so
    // a count the registry could not complete can never present a stream as a single consumer.
    mfd::ExternalStreamRegistry registry;
    std::vector<Reference> frame;
    frame.push_back({"tracked", true});
    for (int index = 0; index < 80; ++index) frame.push_back({"filler" + std::to_string(index), false});
    frame.push_back({"late", true});
    frame.push_back({"tracked", true});
    for (int frameIndex = 0; frameIndex < 2; ++frameIndex)
    {
        ObserveFrame(registry, frame);
        const std::vector<std::string> active = ActiveStreamIds(registry);
        EXPECT_EQ(active.size(), 4U) << "frame " << frameIndex;
        EXPECT_FALSE(Contains(active, "late")) << "frame " << frameIndex;
        const mfd::ExternalStreamFeedback* tracked = FindFeedback(registry, "tracked");
        ASSERT_NE(tracked, nullptr) << "frame " << frameIndex;
        EXPECT_TRUE(ReportsDuplicate(*tracked)) << "frame " << frameIndex;
        registry.EndFrame();
    }
}
TEST(ExternalStreamModel, LoadsExampleAndRejectsUnsafeGeometry)
{
    mfd::JsonLoader loader;
    const auto config = loader.LoadWindowConfiguration(StreamExample());
    ASSERT_EQ(config.document.pages.size(), 1U);
    auto primitive = config.document.pages.front().staticReticles.front().primitives.front();
    EXPECT_EQ(primitive.type, mfd::PrimitiveType::ExternalStream);
    EXPECT_TRUE(mfd::runtime_validation::IsValidPrimitiveForRuntime(primitive));
    auto& geometry = std::get<mfd::ExternalStreamGeometry>(primitive.geometry);
    geometry.width = std::numeric_limits<float>::quiet_NaN();
    EXPECT_FALSE(mfd::runtime_validation::IsValidPrimitiveForRuntime(primitive));
    geometry.width = 1; geometry.height = std::numeric_limits<float>::infinity();
    EXPECT_FALSE(mfd::runtime_validation::IsValidPrimitiveForRuntime(primitive));
    geometry.height = 1; geometry.streamId = "../invalid";
    EXPECT_FALSE(mfd::runtime_validation::IsValidPrimitiveForRuntime(primitive));
}
TEST(ExternalStreamModel, StopThenPlayRetainsInvalidationAndTransformsRemainAvailable)
{
    mfd::JsonLoader loader;
    auto config = loader.LoadWindowConfiguration(StreamExample());
    mfd::SceneRegistry scene; scene.LoadDocument(std::move(config.document));
    mfd::CommandProcessor processor(scene);
    mfd::UpdateReticleCommand update;
    update.target.page = "Streams"; update.target.reticle = "left";
    auto& patch = update.patch.primitivePatches["surface"];
    patch.streamPlayback = mfd::StreamPlayback::Stop;
    ASSERT_TRUE(processor.Submit(mfd::UserCommand {update}));
    EXPECT_EQ(StreamGeometry(scene).playback, mfd::StreamPlayback::Stop);
    const auto revision = StreamGeometry(scene).stopRevision;
    EXPECT_GT(revision, 0U);
    patch.streamPlayback = mfd::StreamPlayback::Play;
    patch.position = mfd::Vec2 {0.1f, 0.2f}; patch.size = mfd::Vec2 {0.8f, 0.6f};
    ASSERT_TRUE(processor.Submit(mfd::UserCommand {update}));
    EXPECT_EQ(StreamGeometry(scene).stopRevision, revision);
    EXPECT_EQ(StreamGeometry(scene).playback, mfd::StreamPlayback::Play);
    EXPECT_FLOAT_EQ(StreamGeometry(scene).width, 0.8f);
    patch.streamPlayback = static_cast<mfd::StreamPlayback>(99);
    EXPECT_FALSE(processor.Submit(mfd::UserCommand {update}));
    EXPECT_EQ(StreamGeometry(scene).playback, mfd::StreamPlayback::Play);
}
TEST(ExternalStreamModel, WirePatchRoundTripPreservesModeAndStopBarrier)
{
    mfd::UpdateReticleCommand update;
    update.target.pageId = 11; update.target.reticleId = 22;
    auto& patch = update.patch.primitivePatchesById[33];
    patch.streamPlayback = mfd::StreamPlayback::Play; patch.streamStopToken = 42;
    mfd::CommandBatch batch; batch.commands.emplace_back(update);
    const auto decoded = mfd::DeserializeCommandBatch(mfd::SerializeCommandBatch(batch));
    ASSERT_TRUE(decoded);
    const auto& actual = std::get<mfd::UpdateReticleCommand>(decoded->commands.front()).patch.primitivePatchesById.at(33);
    EXPECT_EQ(actual.streamPlayback, mfd::StreamPlayback::Play);
    EXPECT_EQ(actual.streamStopToken, 42U);
}
TEST(ExternalStreamModel, FeedbackRoundTripDistinguishesStillImageAndConnection)
{
    mfd::ExternalStreamFeedback feedback;
    feedback.streamId = "camera_a"; feedback.instance = "1234-1";
    feedback.status.producerConnected = false; feedback.status.hasImage = true;
    feedback.status.consumedFrame = 123; feedback.status.generation = 2;
    feedback.status.playback = mfd::StreamPlayback::Pause;
    const auto decoded = mfd::DeserializeFeedbackPayload(mfd::SerializeFeedbackPayload(feedback));
    ASSERT_TRUE(decoded);
    const auto& actual = std::get<mfd::ExternalStreamFeedback>(*decoded);
    EXPECT_TRUE(actual.status.hasImage); EXPECT_FALSE(actual.status.producerConnected);
    EXPECT_EQ(actual.status.consumedFrame, 123U); EXPECT_EQ(actual.status.playback, mfd::StreamPlayback::Pause);
    feedback.status.diagnostic.assign(513, 'x');
    EXPECT_THROW(mfd::SerializeFeedbackPayload(feedback), std::runtime_error);
}
}
