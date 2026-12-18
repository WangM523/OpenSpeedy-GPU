// Concurrency monotonicity + continuity tests and micro-benchmark for
// seq_clock.h. Portable: g++ -O2 -std=c++17 -pthread seq_clock_test.cpp
#include "../src-bridge/speedpatch/seq_clock.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <thread>
#include <vector>

using openspeedy::SeqClock;
static int failures = 0;
#define CHECK(cond, msg) do { if (!(cond)) { ++failures; \
    std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, msg); } } while (0)

int main() {
    // 1) Basic mapping at 2x.
    {
        SeqClock<long long> c(2.0, 1000, 1000);
        auto sample = [] { return 2000LL; };
        CHECK(c.map(2000, 2.0, sample) == 3000, "2x mapping");
        CHECK(c.map(3000, 2.0, sample) == 5000, "2x mapping 2");
    }
    // 2) Continuity across factor change: value at switch instant unchanged.
    {
        SeqClock<long long> c(1.0, 0, 0);
        long long now = 10000;
        auto sample = [&] { return now; };
        CHECK(c.map(now, 1.0, sample) == 10000, "pre-switch");
        CHECK(c.map(now, 4.0, sample) == 10000, "continuous at switch");
        now = 11000;
        CHECK(c.map(now, 4.0, sample) == 14000, "4x after switch");
        CHECK(c.map(now, 0.5, sample) == 14000, "continuous slow-down");
        now = 13000;
        CHECK(c.map(now, 0.5, sample) == 15000, "0.5x after switch");
    }
    // 3) 32-bit wraparound.
    {
        SeqClock<uint32_t> c(1.0, 0xFFFFFFF0u, 0xFFFFFFF0u);
        auto sample = [] { return 0x10u; };
        CHECK(c.map(0x10u, 1.0, sample) == 0x10u, "wrap 1x");
        SeqClock<uint32_t> c2(2.0, 0xFFFFFFF0u, 0xFFFFFFF0u);
        CHECK(c2.map(0x10u, 2.0, sample) == 0x30u, "wrap 2x");
    }
    // 4) Concurrency: 8 readers, factor flipped 1x<->3x every 50us for 2s.
    //    Every thread's observed sequence must be non-decreasing.
    {
        SeqClock<long long> clock(1.0, 0, 0);
        std::atomic<long long> realNow{0};
        std::atomic<double> factor{1.0};
        std::atomic<bool> stop{false};
        std::thread ticker([&] {
            auto t0 = std::chrono::steady_clock::now();
            while (!stop.load()) {
                auto us = std::chrono::duration_cast<std::chrono::microseconds>(
                              std::chrono::steady_clock::now() - t0).count();
                realNow.store(us);
                std::this_thread::yield();
            }
        });
        std::thread flipper([&] {
            bool hi = false;
            while (!stop.load()) {
                hi = !hi;
                factor.store(hi ? 3.0 : 1.0);
                std::this_thread::sleep_for(std::chrono::microseconds(50));
            }
        });
        std::atomic<long long> regressions{0};
        std::vector<std::thread> readers;
        for (int i = 0; i < 8; ++i) readers.emplace_back([&] {
            long long last = -1;
            auto sample = [&] { return realNow.load(); };
            while (!stop.load()) {
                long long v = clock.map(realNow.load(), factor.load(), sample);
                if (v < last) regressions.fetch_add(1);
                last = v;
            }
        });
        std::this_thread::sleep_for(std::chrono::seconds(2));
        stop.store(true);
        ticker.join(); flipper.join();
        for (auto& t : readers) t.join();
        std::printf("concurrency regressions: %lld\n", regressions.load());
        CHECK(regressions.load() == 0, "no clock regression under concurrency");
    }
    // 4b) Reseed must not freeze on stale clamp; NaN factor falls back to 1x.
    {
        SeqClock<long long> c(1.0, 0, 0);
        auto sample = [] { return 0LL; };
        CHECK(c.map(1000000, 1.0, sample) == 1000000, "pre-reseed");
        c.seed(1.0, 0, 0);
        CHECK(c.map(10, 1.0, sample) == 10, "reseed not frozen");
        double nan = std::nan("");
        CHECK(c.map(20, nan, sample) == 20, "NaN factor -> 1x");
        SeqClock<uint32_t> c32(10.0, 0, 0);
        auto s32 = [] { return 500000000u; };
        CHECK(c32.map(500000000u, 10.0, s32) == (uint32_t)(5000000000LL), "32-bit high factor no UB");
    }
    // 5) Benchmark: single-thread map() cost, factor stable (fast path).
    {
        SeqClock<long long> c(2.0, 0, 0);
        long long now = 0;
        auto sample = [&] { return now; };
        const int N = 20'000'000;
        auto t0 = std::chrono::steady_clock::now();
        long long acc = 0;
        for (int i = 0; i < N; ++i) { now = i; acc += c.map(now, 2.0, sample); }
        auto t1 = std::chrono::steady_clock::now();
        double ns = std::chrono::duration<double, std::nano>(t1 - t0).count() / N;
        std::printf("map() fast path: %.2f ns/call (acc=%lld)\n", ns, acc);
    }
    std::printf(failures ? "TESTS FAILED: %d\n" : "ALL TESTS PASSED\n", failures);
    return failures ? 1 : 0;
}
