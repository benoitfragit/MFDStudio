#pragma once
#include <cstdint>
#include <stdexcept>
#include <string>

namespace mfd::stream::detail
{
/** @brief Reads and clears one error flag of the current context, with the `glGetError` contract. */
using GlErrorReader = unsigned int (*)();

constexpr unsigned int kGlNoError = 0;
constexpr unsigned int kGlOutOfMemory = 0x0505;
constexpr unsigned int kGlContextLost = 0x0507;
/** @brief Flags read per drain before the queue is declared stuck; a context holds far fewer. */
constexpr unsigned int kMaxDrainedGlErrors = 16;

/** @brief The context cannot report errors any more: lost, not current, or stuck. Always fatal. */
class GlContextUnusable final : public std::runtime_error
{
public:
    explicit GlContextUnusable(const std::string& reason) : std::runtime_error(reason) {}
};

/** @brief Errors left in the context by unrelated renderer code before a stream operation. */
struct ForeignGlErrors
{
    std::uint64_t count = 0;
    /** @brief First code of the most recent batch of foreign errors; kGlNoError while @ref count is zero. */
    unsigned int latest = kGlNoError;
};

/** @brief Returns the symbolic name of an OpenGL error code, for diagnostics. */
const char* GlErrorName(unsigned int code) noexcept;

/** @brief Appends a note about ignored foreign errors to a stream diagnostic; no-op when there are none. */
void AppendForeignGlErrors(std::string& diagnostic, const ForeignGlErrors& foreign);

/**
 * @brief Attributes OpenGL errors to one stream operation.
 *
 * @details `glGetError` reports flags raised by any earlier call on the context, so a single read cannot
 * tell a failed upload from an error another renderer component left behind. Construction drains those
 * earlier flags and records them as foreign instead of failing the stream; @ref Verify then throws only
 * for flags raised since construction. Both drains are bounded by @ref kMaxDrainedGlErrors.
 *
 * @note A clean context costs one `glGetError` per side, exactly like an unconditional check. Draining
 * consumes the foreign flags: they are surfaced through @ref ForeignGlErrors rather than lost.
 * @pre The OpenGL context is current on the calling thread. Keep boundaries outside per-primitive loops.
 */
class GlErrorBoundary
{
public:
    /**
     * @param read Error reader of the current context.
     * @param foreign Receives the flags found pending before the operation; must outlive the boundary.
     * @throws GlContextUnusable When the context is lost or its error queue does not drain.
     */
    GlErrorBoundary(GlErrorReader read, ForeignGlErrors& foreign);

    /**
     * @brief Throws when the operation since construction raised an OpenGL error.
     * @param operation Failure description used as the exception message prefix.
     * @throws GlContextUnusable When the context was lost or its error queue does not drain.
     * @throws std::runtime_error For any other error raised by the operation.
     */
    void Verify(const char* operation) const;

private:
    GlErrorReader read_;
};
} // namespace mfd::stream::detail
