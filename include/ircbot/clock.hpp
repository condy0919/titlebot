#ifndef IRCBOT_CLOCK_HPP_
#define IRCBOT_CLOCK_HPP_

#include <chrono>
#include <memory>
#include <utility>
#include <variant>

#include <boost/asio/steady_timer.hpp>

#include "manual_clock.hpp"

namespace ircbot {
class Clock {
    friend class Timer;

public:
    using TimePoint = ManualClock::TimePoint;

    /// Read time from the system steady clock.
    Clock() = default;

    /// Share the supplied time domain. For example, after manual->Advance(1s),
    /// Clock{manual}.Now() observes the advanced time. A null pointer selects system time.
    Clock(std::shared_ptr<ManualClock> manual) noexcept : manual_(std::move(manual)) {}

    /// Return the current time in the domain used by timers created from this clock.
    TimePoint Now() const noexcept {
        return manual_ ? manual_->Now() : std::chrono::steady_clock::now();
    }

    /// Return true when time advances through ManualClock::Advance().
    bool IsManual() const noexcept {
        return static_cast<bool>(manual_);
    }

private:
    std::shared_ptr<ManualClock> manual_;
};

class Timer {
public:
    using TimePoint = Clock::TimePoint;
    using executor_type = boost::asio::any_io_executor;

    /// Create a timer on the given executor. For example, Timer(ex) uses system time
    /// and starts with its expiry set to TimePoint::max().
    Timer(executor_type executor, const Clock& clock = {}, TimePoint expiry = TimePoint::max());

    /// Return the timer executor, used by default for wait handlers.
    executor_type get_executor();

    /// Return the absolute deadline in the time domain selected at construction.
    TimePoint expiry() const;

    /// Cancel pending waits and preserve the deadline. For example, cancel() returns 2
    /// if it cancels two waits; each completes with operation_aborted.
    std::size_t cancel();

    /// Set an absolute deadline and return the number of pending waits cancelled.
    /// For example, expires_at(clock.Now() + 1s) cancels an existing pending wait;
    /// the next async_wait uses the new deadline.
    std::size_t expires_at(TimePoint when);

    /// Set the deadline relative to this timer's clock and return the number of waits cancelled.
    /// For example, expires_after(500ms) on a manual timer uses 500ms of virtual time.
    /// Expected delays range from 0ms (due immediately) through 120s.
    std::size_t expires_after(std::chrono::milliseconds delay);

    /// Initiate one asynchronous wait for the current deadline. For example,
    /// async_wait(handler) calls handler with a clear error code on expiry or with
    /// operation_aborted if the wait is cancelled before it becomes ready.
    template <typename Token>
    auto async_wait(Token&& token) {
        return std::visit([&](auto& timer) { return timer.async_wait(std::forward<Token>(token)); },
                          impl_);
    }

private:
    using Backend = std::variant<boost::asio::steady_timer, ManualClock::Timer>;
    Backend impl_;
};
} // namespace ircbot

#endif // IRCBOT_CLOCK_HPP_
