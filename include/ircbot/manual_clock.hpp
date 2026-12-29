#ifndef IRCBOT_MANUAL_CLOCK_HPP_
#define IRCBOT_MANUAL_CLOCK_HPP_

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <utility>

#include <boost/asio/any_completion_handler.hpp>
#include <boost/asio/any_io_executor.hpp>
#include <boost/asio/associated_executor.hpp>
#include <boost/asio/async_result.hpp>
#include <boost/system/error_code.hpp>

namespace ircbot {
enum class ClockError : std::uint8_t {
    kInvalidAdvance,
};

// Each instance owns an independent time domain. Use the clock, its timers and their
// cancellation signals on one serialized executor.
class ManualClock {
    struct Domain;

public:
    using TimePoint = std::chrono::steady_clock::time_point;

    class Timer {
        friend struct Domain;
        struct State;

    public:
        using executor_type = boost::asio::any_io_executor;

        /// Share the clock's time domain. For example, Timer(ex, clock, clock.Now() + 1s)
        /// becomes due when clock.Advance(1s) advances virtual time to the deadline.
        Timer(executor_type executor, const ManualClock& clock,
              TimePoint expiry = TimePoint::max());

        Timer(Timer&&) noexcept;
        Timer& operator=(Timer&&) noexcept;

        ~Timer();

        executor_type get_executor() const noexcept;

        TimePoint expiry() const noexcept;

        /// For example, with two pending waits, cancel() returns 2 and both handlers
        /// receive operation_aborted. The expiry is preserved for subsequent waits.
        std::size_t cancel();

        /// Changing the expiry cancels existing waits.
        ///
        /// For example, timer.expires_at(clock.Now() + 1s) on a timer with one pending wait returns
        /// 1; the next wait uses the new deadline.
        std::size_t expires_at(TimePoint when);

        std::size_t expires_after(std::chrono::milliseconds delay);

        /// For example, a wait due now succeeds asynchronously when the executor runs.
        template <typename Token>
        auto async_wait(Token&& token) {
            return boost::asio::async_initiate<Token, void(boost::system::error_code)>(
                [this](auto handler) {
                    executor_type ex =
                        boost::asio::get_associated_executor(handler, get_executor());
                    Start(std::move(handler), std::move(ex));
                },
                token);
        }

    private:
        void Start(boost::asio::any_completion_handler<void(boost::system::error_code)> handler,
                   executor_type executor);

        std::unique_ptr<State> state_;
    };

    ManualClock();

    ManualClock(const ManualClock&) = delete;
    ManualClock& operator=(const ManualClock&) = delete;

    TimePoint Now() const noexcept;

    /// A negative or overflowing step leaves both the time and pending waits unchanged.
    /// For example, Advance(10s) queues waits due within the step by deadline, then by
    /// registration order. Callbacks run later and read the clock at execution time.
    std::expected<void, ClockError> Advance(std::chrono::steady_clock::duration elapsed);

private:
    std::shared_ptr<Domain> domain_;
};
} // namespace ircbot

#endif // IRCBOT_MANUAL_CLOCK_HPP_
