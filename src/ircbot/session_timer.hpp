#ifndef IRCBOT_SESSION_TIMER_HPP_
#define IRCBOT_SESSION_TIMER_HPP_

#include <algorithm>
#include <chrono>
#include <memory>
#include <utility>
#include <vector>

#include <boost/asio.hpp>
#include <boost/asio/experimental/channel.hpp>

#include "common/deadline.hpp"
#include "ircbot/manual_clock.hpp"

namespace ircbot::detail {
using TimePoint = std::chrono::steady_clock::time_point;

inline TimePoint Now(const std::shared_ptr<ManualClock>& clock) {
    return clock ? clock->Now() : std::chrono::steady_clock::now();
}

class SessionTimer {
    // Each wait has its own channel. Asio removes a cancelled receive immediately, so a later
    // expiry cannot turn that wait's cancellation into success (or vice versa).
    struct Wait final : ManualClock::Alarm {
        explicit Wait(boost::asio::any_io_executor executor) : ready(std::move(executor), 1) {}
        boost::asio::experimental::channel<void(boost::system::error_code, bool)> ready;

        void Expire() override {
            ready.try_send(boost::system::error_code{}, true);
        }
    };

    struct State {
        explicit State(boost::asio::any_io_executor executor) : timer(std::move(executor)) {}
        boost::asio::steady_timer timer;
        TimePoint expiry = TimePoint::max();
        std::vector<std::weak_ptr<Wait>> waits;

        void CancelWaits() {
            for (const auto& weak : waits) {
                if (auto wait = weak.lock()) {
                    wait->ready.cancel();
                }
            }
            waits.clear();
        }
    };

public:
    SessionTimer(boost::asio::any_io_executor executor, std::shared_ptr<ManualClock> clock,
                 TimePoint expiry = TimePoint::max())
        : state_(std::make_shared<State>(std::move(executor))), clock_(std::move(clock)) {
        expires_at(expiry);
    }
    SessionTimer(SessionTimer&&) = default;
    ~SessionTimer() {
        if (state_) {
            cancel();
        }
    }

    void cancel() {
        if (clock_) {
            state_->CancelWaits();
            state_->expiry = TimePoint::max();
        } else {
            state_->timer.cancel();
        }
    }
    void expires_at(TimePoint when) {
        if (clock_) {
            state_->CancelWaits();
            state_->expiry = when;
        } else {
            state_->timer.expires_at(when);
        }
    }
    void expires_after(std::chrono::milliseconds duration) {
        expires_at(tb::DeadlineAfter(Now(clock_), duration));
    }

    template <class Token>
    auto async_wait(Token&& token) {
        namespace asio = boost::asio;
        if (!clock_) {
            return state_->timer.async_wait(std::forward<Token>(token));
        }
        return asio::async_compose<Token, void(boost::system::error_code)>(
            [state = state_, clock = clock_, wait = std::shared_ptr<Wait>{}](
                auto& self, boost::system::error_code ec = {}, bool = false) mutable {
                if (!wait) {
                    wait = std::make_shared<Wait>(state->timer.get_executor());
                    if (state->expiry <= clock->Now()) {
                        wait->Expire();
                    } else {
                        std::erase_if(state->waits, [](const auto& w) { return w.expired(); });
                        state->waits.push_back(wait);
                        std::erase_if(clock->alarms_,
                                      [](const auto& e) { return e.second.expired(); });
                        clock->alarms_.emplace(state->expiry, wait);
                    }
                    auto& ready = wait->ready;
                    ready.async_receive(std::move(self));
                    return;
                }
                if (ec == asio::experimental::error::channel_cancelled) {
                    ec = asio::error::operation_aborted;
                }
                self.complete(ec);
            },
            token, state_->timer);
    }

private:
    std::shared_ptr<State> state_;
    std::shared_ptr<ManualClock> clock_;
};

} // namespace ircbot::detail
#endif // IRCBOT_SESSION_TIMER_HPP_
