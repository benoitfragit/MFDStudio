#pragma once
#include <cstdint>
#include <stdexcept>

namespace mfd::stream::detail
{
constexpr std::uint64_t kStreamMemoryBudget = 128ULL * 1024 * 1024;
/** @brief Recoverable reservation refusal; never a device or protocol failure. */
class BudgetUnavailable final : public std::runtime_error
{
public:
    /** @param shortfall Bytes the budget lacked for the refused reservation; zero when only contention refused it. */
    explicit BudgetUnavailable(std::uint64_t shortfall);
    /** @brief Bytes that had to be released for the refused reservation to fit, measured at the refusal.
     * @return The missing bytes, the maximum value for a request larger than the budget, or zero for contention.
     */
    std::uint64_t Shortfall() const noexcept { return shortfall_; }
private:
    std::uint64_t shortfall_;
};
/** @brief Accounts for texture payloads before allocation, including staging and GL copies.
 * @note Declare before the owned resources so destruction releases the reservation last.
 */
class MemoryReservation
{
public:
    explicit MemoryReservation(std::uint64_t bytes);
    ~MemoryReservation();
    MemoryReservation(const MemoryReservation&) = delete;
    MemoryReservation& operator=(const MemoryReservation&) = delete;
    /** @brief Returns the bytes this reservation holds in the shared budget. */
    std::uint64_t Bytes() const noexcept { return bytes_; }
private:
    std::uint64_t bytes_;
};
/** @brief Shared accounting observation for internal diagnostics and regression tests. */
std::uint64_t ReservedStreamBytes() noexcept;

/** @brief Limits allocation retries even if the producer changes its request serial.
 * @note All timestamps are monotonic milliseconds; no waiting or allocation occurs here.
 */
class ConfigurationRetry
{
public:
    bool Ready(std::uint64_t now) const noexcept;
    void Defer(std::uint64_t now) noexcept;
    void Reset() noexcept;
    bool Deferred() const noexcept;
private:
    std::uint64_t lastAttempt_ = 0;
    bool deferred_ = false;
};
} // namespace mfd::stream::detail
