#include "ircbot/manual_clock.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <memory>
#include <vector>

#include <boost/asio.hpp>

#include "ircbot/clock.hpp"
#include "net/deadline.hpp"

namespace {
namespace asio = boost::asio;
using namespace std::chrono_literals;
using ircbot::Timer;
using Error = boost::system::error_code;

class ManualTimers : public ::testing::Test {
protected:
    asio::io_context io;
    std::shared_ptr<ircbot::ManualClock> clock = std::make_shared<ircbot::ManualClock>();
};

TEST_F(ManualTimers, CompletesByDeadlineThenByWaitRegistration) {
    Timer late(io.get_executor(), clock, clock->Now() + 5s);
    Timer a(io.get_executor(), clock, clock->Now() + 3s);
    Timer b(io.get_executor(), clock, clock->Now() + 3s);
    Timer early(io.get_executor(), clock, clock->Now() + 1s);
    std::vector<int> order;
    auto record = [&](int id) {
        return [&, id](Error ec) {
            EXPECT_FALSE(ec);
            order.push_back(id);
        };
    };
    late.async_wait(record(5));
    b.async_wait(record(2));
    early.async_wait(record(1));
    a.async_wait(record(3));
    b.async_wait(record(4));
    ASSERT_TRUE(clock->Advance(10s));
    EXPECT_TRUE(order.empty());
    io.poll();
    EXPECT_EQ(order, (std::vector<int>{1, 2, 3, 4, 5}));
}

TEST_F(ManualTimers, RearmingCancelsOnlyItsOwnWaitsAtASharedDeadline) {
    const auto deadline = clock->Now() + 1s;
    Timer a(io.get_executor(), clock, deadline);
    Timer b(io.get_executor(), clock, deadline);
    std::vector<Error> cancelled, expired;
    auto record = [&](Error ec) { cancelled.push_back(ec); };
    a.async_wait(record);
    b.async_wait([&](Error ec) { expired.push_back(ec); });
    a.async_wait(record);

    EXPECT_EQ(a.expires_after(2s), 2u);
    EXPECT_EQ(a.cancel(), 0u);
    ASSERT_TRUE(clock->Advance(1s));
    io.poll();
    EXPECT_EQ(cancelled, (std::vector<Error>(2, asio::error::operation_aborted)));
    EXPECT_EQ(expired, (std::vector<Error>{Error{}}));
}

TEST_F(ManualTimers, CancellationAndExpiryKeepTheFirstOutcome) {
    Timer timer(io.get_executor(), clock, clock->Now() + 1s);
    asio::cancellation_signal before, after;
    std::vector<Error> cancelled, expired;
    timer.async_wait(
        asio::bind_cancellation_slot(before.slot(), [&](Error ec) { cancelled.push_back(ec); }));
    timer.async_wait(
        asio::bind_cancellation_slot(after.slot(), [&](Error ec) { expired.push_back(ec); }));
    before.emit(asio::cancellation_type::terminal);
    ASSERT_TRUE(clock->Advance(1s));
    after.emit(asio::cancellation_type::terminal);
    io.poll();
    EXPECT_EQ(cancelled, (std::vector<Error>{asio::error::operation_aborted}));
    EXPECT_EQ(expired, (std::vector<Error>{Error{}}));
}
TEST_F(ManualTimers, RearmingOnlyCancelsPendingWaitsAcrossSteps) {
    Timer timer(io.get_executor(), clock, clock->Now() + 1s);
    std::vector<Error> results;
    auto record = [&](Error ec) { results.push_back(ec); };
    timer.async_wait(record);
    ASSERT_TRUE(clock->Advance(1s));
    timer.expires_after(2s);
    timer.async_wait(record);
    timer.expires_after(3s);
    timer.async_wait(record);
    io.poll();
    EXPECT_EQ(results, (std::vector<Error>{Error{}, asio::error::operation_aborted}));

    ASSERT_TRUE(clock->Advance(2s));
    io.poll();
    EXPECT_EQ(results.size(), 2u);
    ASSERT_TRUE(clock->Advance(1s));
    io.poll();
    EXPECT_EQ(results, (std::vector<Error>{Error{}, asio::error::operation_aborted, Error{}}));
}

TEST_F(ManualTimers, ImmediateExpiryIsDeferredAndDestructionCancelsOnlyPendingWaits) {
    std::vector<Error> results;
    auto record = [&](Error ec) { results.push_back(ec); };
    {
        Timer timer(io.get_executor(), clock, clock->Now());
        timer.async_wait(record);
        timer.expires_after(1s);
        timer.async_wait(record);
        EXPECT_TRUE(results.empty());
    }
    ASSERT_TRUE(clock->Advance(1s));
    io.poll();
    EXPECT_EQ(results, (std::vector<Error>{Error{}, asio::error::operation_aborted}));
}

TEST_F(ManualTimers, RelativeExpiryUsesTheSelectedClock) {
    for (const auto& source : {ircbot::Clock{}, ircbot::Clock{clock}}) {
        Timer timer(io.get_executor(), source);
        for (const auto delay : {0ms, 120000ms}) {
            const auto before = source.Now();
            EXPECT_EQ(timer.expires_after(delay), 0u);
            EXPECT_GE(timer.expiry(), before + delay);
            EXPECT_LE(timer.expiry(), source.Now() + delay);
        }
    }
}

TEST_F(ManualTimers, RejectsInvalidStepsAndSaturatesRelativeDeadlines) {
    using TimePoint = ircbot::ManualClock::TimePoint;
    ircbot::ManualClock::Timer timer(io.get_executor(), *clock);
    EXPECT_EQ(clock->Advance(-1ms).error(), ircbot::ClockError::kInvalidAdvance);
    ASSERT_TRUE(clock->Advance(TimePoint::max() - clock->Now() - 5ms));
    auto before = clock->Now();
    EXPECT_EQ(clock->Advance(6ms).error(), ircbot::ClockError::kInvalidAdvance);
    EXPECT_EQ(clock->Now(), before);
    timer.expires_after(120s);
    EXPECT_EQ(timer.expiry(), TimePoint::max());
}

TEST_F(ManualTimers, DomainsStayIndependentAndMovedTimersKeepPendingWaits) {
    ircbot::ManualClock other;
    ircbot::ManualClock::Timer timer(io.get_executor(), *clock, clock->Now() + 1s);
    ircbot::ManualClock::Timer replacement(io.get_executor(), other, other.Now() + 1s);
    std::vector<Error> first, second;
    timer.async_wait([&](Error ec) { first.push_back(ec); });
    replacement.async_wait([&](Error ec) { second.push_back(ec); });
    ASSERT_TRUE(other.Advance(500ms));
    replacement = std::move(timer);
    auto moved = std::move(replacement);
    ASSERT_TRUE(other.Advance(1s));
    io.poll();
    EXPECT_TRUE(first.empty());
    EXPECT_EQ(second, (std::vector<Error>{asio::error::operation_aborted}));
    clock.reset();
    EXPECT_EQ(moved.cancel(), 1u);
    EXPECT_EQ(moved.cancel(), 0u);
    io.poll();
    EXPECT_EQ(first, (std::vector<Error>{asio::error::operation_aborted}));
}

TEST_F(ManualTimers, PendingWaitKeepsExecutorsAliveAndUsesBoundExecutor) {
    asio::io_context completion;
    ircbot::ManualClock::Timer timer(io.get_executor(), *clock, clock->Now() + 1s);
    std::vector<Error> results;
    timer.async_wait(
        asio::bind_executor(completion.get_executor(), [&](Error ec) { results.push_back(ec); }));
    io.poll();
    completion.poll();
    EXPECT_FALSE(io.stopped());
    EXPECT_FALSE(completion.stopped());
    ASSERT_TRUE(clock->Advance(1s));
    io.poll();
    EXPECT_TRUE(results.empty());
    completion.run();
    EXPECT_EQ(results, (std::vector<Error>{Error{}}));
}

TEST_F(ManualTimers, SlotCancellationResumesCoroutineAndRearmCountsRemainingWaits) {
    ircbot::ManualClock::Timer timer(io.get_executor(), *clock, clock->Now() + 1s);
    asio::cancellation_signal signal;
    auto wait = [&]() -> asio::awaitable<Error> {
        Error ec;
        co_await timer.async_wait(asio::redirect_error(asio::use_awaitable, ec));
        co_return ec;
    };
    auto result =
        asio::co_spawn(io, wait(), asio::bind_cancellation_slot(signal.slot(), asio::use_future));
    io.poll();
    signal.emit(asio::cancellation_type::terminal);
    // co_spawn forwards cancellation through the coroutine executor.
    io.poll();
    io.restart();
    std::vector<Error> errors;
    for (int i = 0; i < 2; ++i) {
        timer.async_wait([&](Error ec) { errors.push_back(ec); });
    }
    EXPECT_EQ(timer.expires_after(2s), 2u);
    EXPECT_EQ(timer.cancel(), 0u);
    ASSERT_TRUE(clock->Advance(3s));
    io.run();
    EXPECT_EQ(result.get(), asio::error::operation_aborted);
    EXPECT_EQ(errors, (std::vector<Error>(2, asio::error::operation_aborted)));
}

TEST_F(ManualTimers, BothClockModesSupportDeadlineExpiryAndCancellation) {
    for (const auto& source : {ircbot::Clock{}, ircbot::Clock{clock}}) {
        for (bool cancel : {false, true}) {
            io.restart();
            ircbot::net::BasicDeadline<Timer> deadline(
                io.get_executor(), source, cancel ? ircbot::Clock::TimePoint::max() : source.Now());
            auto result = asio::co_spawn(io, deadline.Wait(), asio::use_future);
            if (cancel) {
                io.poll();
                deadline.Cancel();
            }
            io.run();
            EXPECT_EQ(result.get(), !cancel);
        }
    }
}
} // namespace
