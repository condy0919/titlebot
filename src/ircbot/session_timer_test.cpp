#include "session_timer.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <memory>
#include <vector>

namespace {
namespace asio = boost::asio;
using namespace std::chrono_literals;
using ircbot::detail::SessionTimer;
using Error = boost::system::error_code;

class ManualTimers : public ::testing::Test {
protected:
    asio::io_context io;
    std::shared_ptr<ircbot::ManualClock> clock = std::make_shared<ircbot::ManualClock>();
};

TEST_F(ManualTimers, CompletesByDeadlineThenByWaitRegistration) {
    SessionTimer late(io.get_executor(), clock, clock->Now() + 5s);
    SessionTimer a(io.get_executor(), clock, clock->Now() + 3s);
    SessionTimer b(io.get_executor(), clock, clock->Now() + 3s);
    SessionTimer early(io.get_executor(), clock, clock->Now() + 1s);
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

TEST_F(ManualTimers, CancellationAndExpiryKeepTheFirstOutcome) {
    SessionTimer timer(io.get_executor(), clock, clock->Now() + 1s);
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
    SessionTimer timer(io.get_executor(), clock, clock->Now() + 1s);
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
        SessionTimer timer(io.get_executor(), clock, clock->Now());
        timer.async_wait(record);
        timer.expires_after(1s);
        timer.async_wait(record);
        EXPECT_TRUE(results.empty());
    }
    ASSERT_TRUE(clock->Advance(1s));
    io.poll();
    EXPECT_EQ(results, (std::vector<Error>{Error{}, asio::error::operation_aborted}));
}
} // namespace
