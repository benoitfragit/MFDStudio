#include "StreamGlErrors.h"
#include <stdexcept>

namespace mfd::stream::detail
{
namespace
{
constexpr unsigned int kGlContextLost = 0x0507;
/** @brief Clears the pending error flags and returns how many there were. */
unsigned int Drain(const GlErrorReader read)
{
    for (unsigned int count = 0; count < kMaxDrainedGlErrors; ++count)
    {
        const unsigned int error = read();
        if (error == 0) return count;
        if (error == kGlContextLost) throw std::runtime_error("OpenGL context lost");
    }
    throw std::runtime_error("OpenGL error queue does not drain; context lost or not current");
}
}
GlErrorBoundary::GlErrorBoundary(const GlErrorReader read, std::uint64_t& foreignErrors) : read_(read)
{
    foreignErrors += Drain(read_);
}
void GlErrorBoundary::Verify(const char* operation) const
{
    if (Drain(read_) != 0) throw std::runtime_error(operation);
}
} // namespace mfd::stream::detail
