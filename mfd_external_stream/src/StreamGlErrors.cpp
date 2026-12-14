#include "StreamGlErrors.h"

namespace mfd::stream::detail
{
namespace
{
/** @brief Flags read by one bounded drain of the context error queue. */
struct DrainedGlErrors
{
    unsigned int count = 0;
    unsigned int first = kGlNoError;
    bool contextLost = false;
    /** @brief The bound was reached while the context still reported errors. */
    bool stuck = false;
};
DrainedGlErrors Drain(const GlErrorReader read) noexcept
{
    DrainedGlErrors drained;
    for (unsigned int attempt = 0; attempt < kMaxDrainedGlErrors; ++attempt)
    {
        const unsigned int code = read();
        if (code == kGlNoError) return drained;
        if (drained.count == 0) drained.first = code;
        if (code == kGlContextLost) drained.contextLost = true;
        ++drained.count;
    }
    drained.stuck = true;
    return drained;
}
void RequireUsableContext(const DrainedGlErrors& drained)
{
    if (drained.contextLost) throw GlContextUnusable("OpenGL context lost");
    if (drained.stuck)
        throw GlContextUnusable(std::string("OpenGL error queue does not drain (") + GlErrorName(drained.first) +
                                "); context lost or not current");
}
}
const char* GlErrorName(const unsigned int code) noexcept
{
    switch (code)
    {
    case kGlNoError: return "GL_NO_ERROR";
    case 0x0500: return "GL_INVALID_ENUM";
    case 0x0501: return "GL_INVALID_VALUE";
    case 0x0502: return "GL_INVALID_OPERATION";
    case 0x0503: return "GL_STACK_OVERFLOW";
    case 0x0504: return "GL_STACK_UNDERFLOW";
    case kGlOutOfMemory: return "GL_OUT_OF_MEMORY";
    case 0x0506: return "GL_INVALID_FRAMEBUFFER_OPERATION";
    case kGlContextLost: return "GL_CONTEXT_LOST";
    default: return "unknown OpenGL error";
    }
}
void AppendForeignGlErrors(std::string& diagnostic, const ForeignGlErrors& foreign)
{
    if (foreign.count == 0) return;
    diagnostic += "; ignored " + std::to_string(foreign.count) +
                  " unrelated OpenGL error(s) raised by other rendering code, latest " +
                  GlErrorName(foreign.latest);
}
GlErrorBoundary::GlErrorBoundary(const GlErrorReader read, ForeignGlErrors& foreign) : read_(read)
{
    const DrainedGlErrors pending = Drain(read_);
    RequireUsableContext(pending);
    if (pending.count == 0) return;
    foreign.count += pending.count;
    foreign.latest = pending.first;
}
void GlErrorBoundary::Verify(const char* operation) const
{
    const DrainedGlErrors raised = Drain(read_);
    RequireUsableContext(raised);
    if (raised.count != 0)
        throw std::runtime_error(std::string(operation) + " (" + GlErrorName(raised.first) + ")");
}
} // namespace mfd::stream::detail
