#ifndef IRCBOT_NET_DEADLINE_HPP_
#define IRCBOT_NET_DEADLINE_HPP_

#include <chrono>
#include <memory>
#include <utility>

#include <boost/asio/any_io_executor.hpp>
#include <boost/asio/awaitable.hpp>
#include <boost/asio/redirect_error.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/asio/use_awaitable.hpp>
#include <boost/system/error_code.hpp>

namespace ircbot {
namespace net {

/// For example, adding 10ms to time_point::max() - 1ms yields time_point::max().
inline std::chrono::steady_clock::time_point
DeadlineAfter(std::chrono::steady_clock::time_point now, std::chrono::milliseconds delay) {
    using Clock = std::chrono::steady_clock;
    if (delay <= delay.zero()) {
        return now;
    }
    if (delay > std::chrono::duration_cast<std::chrono::milliseconds>(Clock::duration::max())) {
        return Clock::time_point::max();
    }
    const auto delta = std::chrono::duration_cast<Clock::duration>(delay);
    return now > Clock::time_point::max() - delta ? Clock::time_point::max() : now + delta;
}

/// A one-shot deadline for operations on the same single-threaded executor.
/// Wait() returns true on expiry. For example, cancelling the registration deadline
/// on IRC 001 makes its pending Wait() return false and keeps the socket open.
template <class Timer>
class BasicDeadline {
public:
    template <class... Args>
    explicit BasicDeadline(Args&&... args)
        : state_(std::make_shared<State>(Timer(std::forward<Args>(args)...))) {}

    BasicDeadline(const BasicDeadline&) = delete;
    BasicDeadline& operator=(const BasicDeadline&) = delete;
    ~BasicDeadline() {
        Cancel();
    }

    void Cancel() {
        if (!state_->cancelled) {
            state_->cancelled = true;
            state_->timer.cancel();
        }
    }

    boost::asio::awaitable<bool> Wait() const {
        return Wait(state_);
    }

private:
    struct State {
        Timer timer;
        bool cancelled = false;
    };

    static boost::asio::awaitable<bool> Wait(std::shared_ptr<State> state) {
        // The owner may cancel before co_spawn starts this coroutine.
        if (state->cancelled) {
            co_return false;
        }
        boost::system::error_code ec;
        co_await state->timer.async_wait(
            boost::asio::redirect_error(boost::asio::use_awaitable, ec));
        co_return !ec && !state->cancelled;
    }

    std::shared_ptr<State> state_;
};

using Deadline = BasicDeadline<boost::asio::steady_timer>;

} // namespace net
} // namespace ircbot

#endif // IRCBOT_NET_DEADLINE_HPP_
