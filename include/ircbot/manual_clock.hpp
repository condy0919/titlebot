#ifndef IRCBOT_MANUAL_CLOCK_HPP_
#define IRCBOT_MANUAL_CLOCK_HPP_

#include <chrono>
#include <cstdint>
#include <expected>
#include <map>
#include <memory>

namespace ircbot {
namespace detail {
class SessionTimer;
}

enum class ClockError : std::uint8_t {
    kInvalidAdvance,
};

// Each instance is an independent time domain. Use it on the client's serialized executor.
class ManualClock {
public:
    using TimePoint = std::chrono::steady_clock::time_point;

    ManualClock() = default;

    ManualClock(const ManualClock&) = delete;
    ManualClock& operator=(const ManualClock&) = delete;

    TimePoint Now() const {
        return now_;
    }

    /// For example, Advance(10s) moves Now() to the target and queues waits due within the step
    /// by deadline, then by wait registration order. Callbacks run when their executor is driven.
    std::expected<void, ClockError> Advance(std::chrono::steady_clock::duration elapsed);

private:
    friend class detail::SessionTimer;

    struct Alarm {
        virtual ~Alarm() = default;
        virtual void Expire() = 0;
    };

    std::multimap<TimePoint, std::weak_ptr<Alarm>> alarms_;
    TimePoint now_;
};
} // namespace ircbot

#endif // IRCBOT_MANUAL_CLOCK_HPP_
