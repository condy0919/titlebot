#include "ircbot/clock.hpp"

#include "common/deadline.hpp"

namespace ircbot {
Timer Clock::MakeTimer(boost::asio::any_io_executor executor, TimePoint expiry) const {
    return Timer(std::move(executor), *this, expiry);
}

Timer::Timer(executor_type executor, const Clock& clock, TimePoint expiry)
    : impl_(clock.manual_ ? Backend(clock.manual_->MakeTimer(std::move(executor), expiry))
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
    if (auto* manual = std::get_if<ManualClock::Timer>(&impl_)) {
        return manual->expires_after(delay);
    }
    return expires_at(tb::DeadlineAfter(std::chrono::steady_clock::now(), delay));
}
} // namespace ircbot
