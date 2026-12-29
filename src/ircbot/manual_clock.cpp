#include "ircbot/manual_clock.hpp"

#include <map>

#include <boost/asio.hpp>

#include "net/deadline.hpp"

namespace ircbot {
namespace asio = boost::asio;
using Error = boost::system::error_code;

struct ManualClock::Domain {
    struct Wait {
        // Moving a Timer transfers its unique_ptr without changing the State's address.
        const Timer::State* owner;
        asio::any_completion_handler<void(Error)> handler;
        // Keep work registered on the timer executor for this Wait's lifetime, even when the
        // handler is bound to a different executor. Asio cannot see our in-memory queue.
        asio::executor_work_guard<asio::any_io_executor> timer_work;
        asio::executor_work_guard<asio::any_io_executor> handler_work;
    };

    // Equal deadlines retain wait registration order across all timers in this domain.
    using Queue = std::multimap<TimePoint, Wait>;
    TimePoint now;
    Queue queue;

    void Finish(Queue::iterator entry, Error ec) {
        auto& wait = entry->second;
        // The cancellation slot captures this iterator. Disconnect it before erasing the node.
        wait.handler.get_cancellation_slot().clear();
        auto executor = wait.handler_work.get_executor();
        asio::post(executor, [h = std::move(wait.handler), ec]() mutable { std::move(h)(ec); });
        queue.erase(entry);
    }
};

struct ManualClock::Timer::State {
    executor_type executor;
    std::shared_ptr<Domain> domain;
    TimePoint expiry;

    ~State() {
        Cancel();
    }

    std::size_t Cancel() {
        // Rearming cancels the old waits before changing expiry, so all our waits share a key.
        auto [it, end] = domain->queue.equal_range(expiry);
        std::size_t count = 0;
        while (it != end) {
            auto current = it++;
            if (current->second.owner == this) {
                domain->Finish(current, asio::error::operation_aborted);
                ++count;
            }
        }
        return count;
    }
};

ManualClock::ManualClock() : domain_(std::make_shared<Domain>()) {}

ManualClock::TimePoint ManualClock::Now() const noexcept {
    return domain_->now;
}

std::expected<void, ClockError> ManualClock::Advance(std::chrono::steady_clock::duration elapsed) {
    if (elapsed < elapsed.zero() || elapsed > TimePoint::max() - Now()) {
        return std::unexpected(ClockError::kInvalidAdvance);
    }
    // Move directly to the target, then post all due waits in order. Finish removes the head.
    domain_->now += elapsed;
    auto& queue = domain_->queue;
    while (!queue.empty() && queue.begin()->first <= Now()) {
        domain_->Finish(queue.begin(), {});
    }
    return {};
}

ManualClock::Timer::Timer(executor_type executor, const ManualClock& clock, TimePoint expiry)
    : state_(new State{
          .executor = std::move(executor),
          .domain = clock.domain_,
          .expiry = expiry,
      }) {}

ManualClock::Timer::Timer(Timer&&) noexcept = default;

ManualClock::Timer& ManualClock::Timer::operator=(Timer&&) noexcept = default;

ManualClock::Timer::~Timer() = default;

ManualClock::Timer::executor_type ManualClock::Timer::get_executor() const noexcept {
    return state_->executor;
}

ManualClock::TimePoint ManualClock::Timer::expiry() const noexcept {
    return state_->expiry;
}

std::size_t ManualClock::Timer::cancel() {
    return state_->Cancel();
}

std::size_t ManualClock::Timer::expires_at(TimePoint when) {
    const auto count = cancel();
    state_->expiry = when;
    return count;
}

std::size_t ManualClock::Timer::expires_after(std::chrono::milliseconds delay) {
    return expires_at(net::DeadlineAfter(state_->domain->now, delay));
}

void ManualClock::Timer::Start(asio::any_completion_handler<void(Error)> handler,
                               executor_type executor) {
    // An already-due wait has succeeded at registration. Only handler delivery is deferred.
    if (expiry() <= state_->domain->now) {
        asio::post(executor, [h = std::move(handler)]() mutable { std::move(h)(Error{}); });
        return;
    }
    auto slot = handler.get_cancellation_slot();
    auto& domain = *state_->domain;
    auto entry =
        domain.queue.emplace(expiry(), Domain::Wait{
                                           .owner = state_.get(),
                                           .handler = std::move(handler),
                                           .timer_work = asio::make_work_guard(state_->executor),
                                           .handler_work = asio::make_work_guard(executor),
                                       });
    try {
        if (slot.is_connected()) {
            slot.assign([&domain, entry](asio::cancellation_type type) {
                if (type != asio::cancellation_type::none) {
                    domain.Finish(entry, asio::error::operation_aborted);
                }
            });
        }
    } catch (...) {
        domain.queue.erase(entry);
        throw;
    }
}
} // namespace ircbot
