/** @file @brief Injected-error tests of the OpenGL error boundary; no GPU or OpenGL context involved. */
#include "StreamGlErrors.h"
#include <gtest/gtest.h>
#include <stdexcept>
#include <string>
#include <vector>

namespace
{
using mfd::stream::detail::GlErrorBoundary;
using mfd::stream::detail::kMaxDrainedGlErrors;

constexpr unsigned int kInvalidEnum = 0x0500;
constexpr unsigned int kInvalidOperation = 0x0502;
constexpr unsigned int kOutOfMemory = 0x0505;
constexpr unsigned int kContextLost = 0x0507;

/** @brief Scripted context error queue behind the plain function pointer the boundary reads. */
struct ScriptedContext
{
    std::vector<unsigned int> pending;
    /** @brief When nonzero, every read reports this error: a lost, stuck or non-current context. */
    unsigned int persistent = 0;
    unsigned int reads = 0;
};
ScriptedContext context;

unsigned int ReadScriptedError()
{
    ++context.reads;
    if (context.persistent != 0) return context.persistent;
    if (context.pending.empty()) return 0;
    const unsigned int error = context.pending.front();
    context.pending.erase(context.pending.begin());
    return error;
}

class GlErrorBoundaryTests : public ::testing::Test
{
protected:
    void SetUp() override { context = ScriptedContext {}; }
    std::uint64_t foreignErrors = 0;
};

std::string VerifyFailure(const GlErrorBoundary& boundary, const char* operation)
{
    try { boundary.Verify(operation); }
    catch (const std::runtime_error& error) { return error.what(); }
    return {};
}

TEST_F(GlErrorBoundaryTests, CleanContextCostsOneReadPerSide)
{
    const GlErrorBoundary boundary(ReadScriptedError, foreignErrors);
    EXPECT_EQ(context.reads, 1U);
    EXPECT_NO_THROW(boundary.Verify("CPU fallback OpenGL upload failed"));
    EXPECT_EQ(context.reads, 2U);
    EXPECT_EQ(foreignErrors, 0U);
}

TEST_F(GlErrorBoundaryTests, PreExistingUnrelatedErrorsDoNotFailAValidOperation)
{
    context.pending = {kInvalidEnum, kInvalidOperation, kOutOfMemory};
    const GlErrorBoundary boundary(ReadScriptedError, foreignErrors);
    EXPECT_TRUE(context.pending.empty());
    EXPECT_NO_THROW(boundary.Verify("CPU fallback OpenGL upload failed"));
    EXPECT_EQ(foreignErrors, 3U);
}

TEST_F(GlErrorBoundaryTests, GenuineFailureOfTheOperationIsReportedEvenAfterForeignErrors)
{
    context.pending = {kInvalidEnum};
    const GlErrorBoundary initialization(ReadScriptedError, foreignErrors);
    context.pending = {kOutOfMemory};
    EXPECT_EQ(VerifyFailure(initialization, "Cannot allocate CPU fallback OpenGL texture"),
              "Cannot allocate CPU fallback OpenGL texture");

    const GlErrorBoundary upload(ReadScriptedError, foreignErrors);
    context.pending = {kInvalidOperation, kInvalidEnum};
    EXPECT_EQ(VerifyFailure(upload, "CPU fallback OpenGL upload failed"), "CPU fallback OpenGL upload failed");
    // The failed operations' own flags are consumed and never counted as foreign.
    EXPECT_TRUE(context.pending.empty());
    EXPECT_EQ(foreignErrors, 1U);
}

TEST_F(GlErrorBoundaryTests, PersistentErrorIsFatalAfterABoundedDrain)
{
    context.persistent = kInvalidOperation;
    EXPECT_THROW(GlErrorBoundary(ReadScriptedError, foreignErrors), std::runtime_error);
    EXPECT_EQ(context.reads, kMaxDrainedGlErrors);

    context = ScriptedContext {};
    const GlErrorBoundary boundary(ReadScriptedError, foreignErrors);
    context.persistent = kInvalidOperation;
    EXPECT_THROW(boundary.Verify("CPU fallback OpenGL upload failed"), std::runtime_error);
    EXPECT_EQ(context.reads, 1U + kMaxDrainedGlErrors);
    EXPECT_EQ(foreignErrors, 0U);
}

TEST_F(GlErrorBoundaryTests, ContextLossIsFatalAndNamedBeforeAndDuringTheOperation)
{
    context.pending = {kInvalidEnum, kContextLost};
    try
    {
        const GlErrorBoundary boundary(ReadScriptedError, foreignErrors);
        FAIL() << "a lost context was accepted";
    }
    catch (const std::runtime_error& error)
    {
        EXPECT_EQ(std::string(error.what()), "OpenGL context lost");
    }
    EXPECT_EQ(foreignErrors, 0U);

    context = ScriptedContext {};
    const GlErrorBoundary boundary(ReadScriptedError, foreignErrors);
    context.pending = {kContextLost};
    EXPECT_EQ(VerifyFailure(boundary, "CPU fallback OpenGL upload failed"), "OpenGL context lost");
}
} // namespace
