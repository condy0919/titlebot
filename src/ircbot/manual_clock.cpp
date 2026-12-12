#include "ircbot/manual_clock.hpp"

#include <list>
#include <map>

#include <boost/asio.hpp>

#include "common/deadline.hpp"

namespace ircbot {
namespace asio = boost::asio;
using Error = boost::system::error_code;

struct ManualClock::Domain {
    struct Wait;
    // Each timer owns its waits in a list so their addresses stay stable. The shared queue
    // indexes those same waits by deadline; equivalent keys retain insertion order.
    using Queue = std::multimap<TimePoint, Wait*>;
    using Pending = std::list<Wait>;

    struct Wait {
        asio::any_completion_handler<void(Error)> handler;
        asio::executor_work_guard<asio::any_io_executor> timer_work;
        asio::executor_work_guard<asio::any_io_executor> handler_work;
        Queue& queue;
        Pending& pending;
        Queue::iterator deadline;
        Pending::iterator owner;

        void Finish(Error ec) {
            // Disconnect the slot before posting the result: its callback refers to this wait.
            handler.get_cancellation_slot().clear();
            auto executor = handler_work.get_executor();
            // Keep both executors alive until the posted completion owns the work.
            asio::post(executor, [h = std::move(handler), ec]() mutable { std::move(h)(ec); });
            queue.erase(deadline);
            pending.erase(owner); // Destroys this Wait; keep this as the last operation.
        }
    };

    TimePoint now;
    Queue queue;
};

struct ManualClock::Timer::State {
    executor_type executor;
    std::shared_ptr<Domain> domain;
    TimePoint expiry;
    Domain::Pending waits;

    ~State() {
        Cancel();
    }

    std::size_t Cancel() {
        const auto count = waits.size();
        while (!waits.empty()) {
            waits.front().Finish(asio::error::operation_aborted);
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
        queue.begin()->second->Finish({});
    }
    return {};
}

ManualClock::Timer ManualClock::MakeTimer(Timer::executor_type executor, TimePoint expiry) const {
    return {std::move(executor), domain_, expiry};
}

ManualClock::Timer::Timer(executor_type executor, std::shared_ptr<Domain> domain, TimePoint expiry)
    : state_(new State{
          .executor = std::move(executor),
          .domain = std::move(domain),
          .expiry = expiry,
          .waits = {},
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
    return expires_at(tb::DeadlineAfter(state_->domain->now, delay));
}

void ManualClock::Timer::Start(asio::any_completion_handler<void(Error)> handler,
                               executor_type executor) {
    // An already-due wait has succeeded at registration. Only handler delivery is deferred.
    if (expiry() <= state_->domain->now) {
        asio::post(executor, [h = std::move(handler)]() mutable { std::move(h)(Error{}); });
        return;
    }
    auto slot = handler.get_cancellation_slot();
    auto& waits = state_->waits;
    auto& queue = state_->domain->queue;
    // Either executor could otherwise run out of work while virtual time stands still.
    auto& wait =
        waits.emplace_back(std::move(handler), asio::make_work_guard(state_->executor),
                           asio::make_work_guard(executor), queue, waits, queue.end(), waits.end());
    wait.owner = std::prev(waits.end());
    try {
        wait.deadline = queue.emplace(expiry(), &wait);
        if (slot.is_connected()) {
            slot.assign([&wait](asio::cancellation_type type) {
                if (type != asio::cancellation_type::none) {
                    wait.Finish(asio::error::operation_aborted);
                }
            });
        }
    } catch (...) {
        if (wait.deadline != queue.end()) {
            queue.erase(wait.deadline);
        }
        waits.pop_back();
        throw;
    }
}
} // namespace ircbot
