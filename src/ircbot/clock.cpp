#include "ircbot/clock.hpp"

namespace ircbot {
Timer::Timer(executor_type executor, const Clock& clock, TimePoint expiry)
    : impl_(clock.manual_ ? Backend(std::in_place_type<ManualClock::Timer>, std::move(executor),
                                    *clock.manual_, expiry)
                          : Backend(std::in_place_type<boost::asio::steady_timer>,
                                    std::move(executor), expiry)) {}

Timer::executor_type Timer::get_executor() {
    return std::visit([](auto& timer) { return timer.get_executor(); }, impl_);
}

Timer::TimePoint Timer::expiry() const {
    return std::visit([](const auto& timer) { return timer.expiry(); }, impl_);
}

std::size_t Timer::cancel() {
    return std::visit([](auto& timer) { return timer.cancel(); }, impl_);
}

std::size_t Timer::expires_at(TimePoint when) {
    return std::visit([&](auto& timer) { return timer.expires_at(when); }, impl_);
}

std::size_t Timer::expires_after(std::chrono::milliseconds delay) {
    return std::visit([delay](auto& timer) { return timer.expires_after(delay); }, impl_);
}

} // namespace ircbot
