#pragma once
#include <cstdint>

namespace mfd::stream::detail
{
/** @brief Reads and clears one error flag of the current context, with the `glGetError` contract. */
using GlErrorReader = unsigned int (*)();
/** @brief Flags read per drain before the queue is declared stuck; a context holds far fewer. */
constexpr unsigned int kMaxDrainedGlErrors = 16;

/**
 * @brief Attributes OpenGL errors to one stream operation.
 *
 * @details `glGetError` reports flags raised by any earlier call on the context, so a single read cannot
 * tell a failed upload from an error another renderer component left behind. Construction drains those
 * earlier flags and counts them as foreign instead of failing the stream; @ref Verify then throws only
 * for flags raised since construction. Both drains are bounded by @ref kMaxDrainedGlErrors.
 * @note A clean context costs one read per side. Keep boundaries outside per-primitive loops.
 */
class GlErrorBoundary
{
public:
    /**
     * @param read Error reader of the current context.
     * @param foreignErrors Incremented by the number of flags found pending before the operation.
     * @throws std::runtime_error When the context is lost or its error queue does not drain.
     */
    GlErrorBoundary(GlErrorReader read, std::uint64_t& foreignErrors);

    /** @throws std::runtime_error Naming @p operation when it raised an error, or when the context is lost. */
    void Verify(const char* operation) const;

private:
    GlErrorReader read_;
};
} // namespace mfd::stream::detail
