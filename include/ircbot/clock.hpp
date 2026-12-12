#ifndef IRCBOT_CLOCK_HPP_
#define IRCBOT_CLOCK_HPP_

#include <chrono>
#include <memory>
#include <utility>
#include <variant>

#include <boost/asio/steady_timer.hpp>

#include "manual_clock.hpp"

namespace ircbot {
class Timer;

class Clock {
public:
    using TimePoint = ManualClock::TimePoint;
    Clock() = default;
    Clock(std::shared_ptr<ManualClock> manual) noexcept : manual_(std::move(manual)) {}
    TimePoint Now() const noexcept {
        return manual_ ? manual_->Now() : std::chrono::steady_clock::now();
    }
    bool IsManual() const noexcept {
        return bool(manual_);
    }
    /// For example, MakeTimer(ex, Now() + 1s) uses the same time domain as Now().
    Timer MakeTimer(boost::asio::any_io_executor executor,
                    TimePoint expiry = TimePoint::max()) const;

private:
    friend class Timer;
    std::shared_ptr<ManualClock> manual_;
};

class Timer {
public:
    using TimePoint = Clock::TimePoint;
    using executor_type = boost::asio::any_io_executor;
    Timer(executor_type executor, const Clock& clock = {}, TimePoint expiry = TimePoint::max());
    executor_type get_executor();
    TimePoint expiry() const;
    std::size_t cancel();
    std::size_t expires_at(TimePoint when);
    std::size_t expires_after(std::chrono::milliseconds delay);

    /// For example, async_wait(handler) delivers operation_aborted if cancel() wins.
    template <class Token>
    auto async_wait(Token&& token) {
        return boost::asio::async_initiate<Token, void(boost::system::error_code)>(
            [this](auto handler) {
                std::visit([&](auto& timer) { timer.async_wait(std::move(handler)); }, impl_);
            },
            token);
    }

private:
    using Backend = std::variant<boost::asio::steady_timer, ManualClock::Timer>;
    Backend impl_;
};
} // namespace ircbot
#endif // IRCBOT_CLOCK_HPP_
