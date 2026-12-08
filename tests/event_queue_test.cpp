// Tests for the thread-safe EventQueue (app/core/EventQueue.h).
#include "../app/core/EventQueue.h"

#include <gtest/gtest.h>

#include <thread>

using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

TEST(EventQueue, FifoAndUrgent) {
    EventQueue<int> q;
    q.push(1);
    q.push(2);
    q.pushUrgent(99);
    EXPECT_EQ(q.tryPop(), 99);
    EXPECT_EQ(q.tryPop(), 1);
    EXPECT_EQ(q.tryPop(), 2);
    EXPECT_FALSE(q.tryPop());
}

TEST(EventQueue, TimesOut) {
    EventQueue<int> q;
    const auto t0 = Clock::now();
    EXPECT_FALSE(q.popUntil(t0 + 50ms));
    EXPECT_GE(Clock::now() - t0, 45ms);
}

TEST(EventQueue, WakesWaiterFromOtherThread) {
    EventQueue<int> q;
    std::thread producer([&] {
        std::this_thread::sleep_for(20ms);
        q.push(7);
    });
    const auto t0 = Clock::now();
    auto v = q.popUntil(t0 + 2s);
    producer.join();
    ASSERT_TRUE(v);
    EXPECT_EQ(*v, 7);
    EXPECT_LT(Clock::now() - t0, 1s);   // woke up early, did not wait 2 s
}

TEST(EventQueue, ManyProducersNothingLost) {
    EventQueue<int> q;
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t) threads.emplace_back([&] { for (int i = 0; i < 1000; ++i) q.push(1); });
    for (auto& t : threads) t.join();
    int sum = 0;
    while (auto v = q.tryPop()) sum += *v;
    EXPECT_EQ(sum, 4000);
}

TEST(EventQueue, CloseWakesWaiter) {
    EventQueue<int> q;
    std::thread closer([&] { std::this_thread::sleep_for(20ms); q.close(); });
    EXPECT_FALSE(q.popUntil(Clock::now() + 5s));
    closer.join();
}
