// Reproducible benchmark: seqlock fast path vs old shared_lock path.
// g++ -O2 -std=c++17 -pthread bench_compare.cpp && ./a.out
// Numbers are aggregate throughput per call on the build machine; they
// exclude SpeedFactor() reads and real-clock sampling (same for both).
#include "../src-bridge/speedpatch/seq_clock.h"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <shared_mutex>
#include <thread>
#include <vector>

static double run(int threads, bool seqlock) {
    openspeedy::SeqClock<long long> clock(2.0, 0, 0);
    std::shared_mutex m;
    double factor = 2.0; long long real0 = 0, virt0 = 0;
    std::atomic<long long> acc{0};
    std::vector<std::thread> ts;
    auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < threads; ++i) ts.emplace_back([&] {
        long long a = 0, now = 0;
        auto sample = [&] { return now; };
        for (int j = 0; j < 5000000; ++j) {
            now = j;
            if (seqlock) a += clock.map(now, 2.0, sample);
            else {
                std::shared_lock<std::shared_mutex> g(m);
                a += virt0 + (long long)(factor * (now - real0));
            }
        }
        acc += a;
    });
    for (auto& t : ts) t.join();
    auto t1 = std::chrono::steady_clock::now();
    std::printf("%s %d threads: %.2f ns/call (acc=%lld)\n",
                seqlock ? "seqlock    " : "shared_lock", threads,
                std::chrono::duration<double, std::nano>(t1 - t0).count() /
                    (5000000.0 * threads),
                acc.load());
    return 0;
}
int main() {
    for (int t : {1, 4, 8}) { run(t, true); run(t, false); }
}
