/** @file @brief Injected-error tests of the OpenGL error boundary; no GPU or OpenGL context involved. */
#include "StreamGlErrors.h"
#include <gtest/gtest.h>
#include <string>
#include <vector>

namespace
{
using mfd::stream::detail::AppendForeignGlErrors;
using mfd::stream::detail::ForeignGlErrors;
using mfd::stream::detail::GlContextUnusable;
using mfd::stream::detail::GlErrorBoundary;
using mfd::stream::detail::kGlContextLost;
using mfd::stream::detail::kGlNoError;
using mfd::stream::detail::kGlOutOfMemory;
using mfd::stream::detail::kMaxDrainedGlErrors;

constexpr unsigned int kInvalidEnum = 0x0500;
constexpr unsigned int kInvalidValue = 0x0501;
constexpr unsigned int kInvalidOperation = 0x0502;

/** @brief Scripted context error queue behind the plain function pointer the boundary reads. */
struct ScriptedContext
{
    std::vector<unsigned int> pending;
    /** @brief When set, every read reports this error: a lost, stuck or non-current context. */
    unsigned int persistent = kGlNoError;
    unsigned int reads = 0;
};
ScriptedContext context;

unsigned int ReadScriptedError()
{
    ++context.reads;
    if (context.persistent != kGlNoError) return context.persistent;
    if (context.pending.empty()) return kGlNoError;
    const unsigned int error = context.pending.front();
    context.pending.erase(context.pending.begin());
    return error;
}

/** @brief Stands for the GL calls of one stream operation raising the given errors. */
void RaiseDuringOperation(const std::vector<unsigned int>& errors)
{
    context.pending.insert(context.pending.end(), errors.begin(), errors.end());
}

class GlErrorBoundaryTests : public ::testing::Test
{
protected:
    void SetUp() override { context = ScriptedContext {}; }
    ForeignGlErrors foreign;
};

std::string VerifyFailure(const GlErrorBoundary& boundary, const char* operation)
{
    try { boundary.Verify(operation); }
    catch (const std::runtime_error& error) { return error.what(); }
    return {};
}

TEST_F(GlErrorBoundaryTests, CleanContextCostsOneReadPerSideAndReportsNothing)
{
    const GlErrorBoundary boundary(ReadScriptedError, foreign);
    EXPECT_EQ(context.reads, 1U);
    EXPECT_NO_THROW(boundary.Verify("CPU fallback OpenGL upload failed"));
    EXPECT_EQ(context.reads, 2U);
    EXPECT_EQ(foreign.count, 0U);
    EXPECT_EQ(foreign.latest, kGlNoError);
}

TEST_F(GlErrorBoundaryTests, PreExistingUnrelatedErrorDoesNotFailAValidOperation)
{
    context.pending = {kInvalidEnum};
    const GlErrorBoundary boundary(ReadScriptedError, foreign);
    EXPECT_NO_THROW(boundary.Verify("CPU fallback OpenGL upload failed"));
    EXPECT_EQ(foreign.count, 1U);
    EXPECT_EQ(foreign.latest, kInvalidEnum);
}

TEST_F(GlErrorBoundaryTests, MultiplePendingErrorsAreAllDrainedBeforeTheOperation)
{
    context.pending = {kInvalidValue, kInvalidEnum, kInvalidOperation};
    const GlErrorBoundary boundary(ReadScriptedError, foreign);
    EXPECT_TRUE(context.pending.empty());
    EXPECT_NO_THROW(boundary.Verify("Cannot allocate CPU fallback OpenGL texture"));
    EXPECT_EQ(foreign.count, 3U);
    EXPECT_EQ(foreign.latest, kInvalidValue);
}

TEST_F(GlErrorBoundaryTests, GenuineTextureInitializationFailureIsReported)
{
    const GlErrorBoundary boundary(ReadScriptedError, foreign);
    RaiseDuringOperation({kGlOutOfMemory});
    EXPECT_EQ(VerifyFailure(boundary, "Cannot allocate CPU fallback OpenGL texture"),
              "Cannot allocate CPU fallback OpenGL texture (GL_OUT_OF_MEMORY)");
    EXPECT_EQ(foreign.count, 0U);
}

TEST_F(GlErrorBoundaryTests, GenuineUploadFailureIsReportedEvenAfterForeignErrors)
{
    context.pending = {kInvalidEnum};
    const GlErrorBoundary boundary(ReadScriptedError, foreign);
    RaiseDuringOperation({kInvalidOperation, kInvalidValue});
    EXPECT_EQ(VerifyFailure(boundary, "CPU fallback OpenGL upload failed"),
              "CPU fallback OpenGL upload failed (GL_INVALID_OPERATION)");
    // The failed operation's own flags are consumed and never counted as foreign.
    EXPECT_TRUE(context.pending.empty());
    EXPECT_EQ(foreign.count, 1U);
    EXPECT_EQ(foreign.latest, kInvalidEnum);
}

TEST_F(GlErrorBoundaryTests, ForeignErrorsAccumulateAcrossOperations)
{
    for (int upload = 0; upload < 3; ++upload)
    {
        context.pending = {kInvalidEnum, kInvalidValue};
        const GlErrorBoundary boundary(ReadScriptedError, foreign);
        EXPECT_NO_THROW(boundary.Verify("CPU fallback OpenGL upload failed"));
    }
    EXPECT_EQ(foreign.count, 6U);
}

TEST_F(GlErrorBoundaryTests, PersistentErrorBeforeTheOperationIsFatalAfterABoundedDrain)
{
    context.persistent = kInvalidOperation;
    EXPECT_THROW(GlErrorBoundary(ReadScriptedError, foreign), GlContextUnusable);
    EXPECT_EQ(context.reads, kMaxDrainedGlErrors);
    EXPECT_EQ(foreign.count, 0U);
}

TEST_F(GlErrorBoundaryTests, PersistentErrorAfterTheOperationIsFatalAfterABoundedDrain)
{
    const GlErrorBoundary boundary(ReadScriptedError, foreign);
    context.persistent = kInvalidOperation;
    context.reads = 0;
    EXPECT_THROW(boundary.Verify("CPU fallback OpenGL upload failed"), GlContextUnusable);
    EXPECT_EQ(context.reads, kMaxDrainedGlErrors);
}

TEST_F(GlErrorBoundaryTests, ContextLostBeforeTheOperationIsFatalAndNamed)
{
    context.pending = {kInvalidEnum, kGlContextLost};
    try
    {
        const GlErrorBoundary boundary(ReadScriptedError, foreign);
        FAIL() << "a lost context was accepted";
    }
    catch (const GlContextUnusable& error)
    {
        EXPECT_EQ(std::string(error.what()), "OpenGL context lost");
    }
    EXPECT_EQ(foreign.count, 0U);
}

TEST_F(GlErrorBoundaryTests, ContextLostDuringTheOperationIsFatalNotAnOrdinaryFailure)
{
    const GlErrorBoundary boundary(ReadScriptedError, foreign);
    RaiseDuringOperation({kGlContextLost});
    EXPECT_THROW(boundary.Verify("CPU fallback OpenGL upload failed"), GlContextUnusable);
}

TEST_F(GlErrorBoundaryTests, RepeatedContextLostReportsStayBounded)
{
    context.persistent = kGlContextLost;
    EXPECT_THROW(GlErrorBoundary(ReadScriptedError, foreign), GlContextUnusable);
    EXPECT_EQ(context.reads, kMaxDrainedGlErrors);
}

TEST_F(GlErrorBoundaryTests, ForeignErrorNoteIsAppendedOnlyWhenThereIsSomethingToReport)
{
    std::string diagnostic = "CPU fallback: WGL_NV_DX_interop2 unavailable; Connected";
    AppendForeignGlErrors(diagnostic, foreign);
    EXPECT_EQ(diagnostic, "CPU fallback: WGL_NV_DX_interop2 unavailable; Connected");

    foreign.count = 2;
    foreign.latest = kInvalidEnum;
    AppendForeignGlErrors(diagnostic, foreign);
    EXPECT_EQ(diagnostic, "CPU fallback: WGL_NV_DX_interop2 unavailable; Connected; ignored 2 unrelated OpenGL "
                          "error(s) raised by other rendering code, latest GL_INVALID_ENUM");
}
} // namespace
