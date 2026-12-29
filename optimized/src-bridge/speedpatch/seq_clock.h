// seq_clock.h — lock-free anchored clock for OpenSpeedy time hooks.
//
// Replaces the shared_mutex read path: every hooked clock call used to take a
// shared_lock (atomic RMW on a contended cache line) and call SpeedFactor()
// several times. Here the anchor (factor, real, virt) lives in a seqlock
// snapshot: readers are lock-free on the fast path (retry while a rare
// rebase is in flight; sustained contention falls back to the writer mutex), the writer path (factor change) is serialized by a plain mutex.
//
// Semantics preserved from the original ClockBase/ensureClockBase:
//   virt_now = virt + factor * (real_now - real)
//   on factor change, rebase: virt += old_factor * (now - real); real = now;
//   factor = new_factor  (continuous: no jump at the switch instant)
//
// Extra guarantee vs. the locked version: per-thread monotonicity. A reader
// that sampled `now` just before a rebase but computes just after could
// otherwise return a value slightly below one another thread already saw.
// map() clamps against a thread_local last value (wrap-aware for 32-bit).
//
// GPL-3.0, same as OpenSpeedy. Header-only, C++17, no Windows dependency so
// the logic is unit-testable on any platform.
#pragma once

#include <atomic>
#include <cstdint>
#include <cmath>
#include <mutex>
#include <type_traits>

namespace openspeedy {

template <typename T>
class SeqClock {
    static_assert(std::is_integral<T>::value, "clock ticks are integral");

public:
    SeqClock() = default;
    SeqClock(double factor, T real, T virt) { seed(factor, real, virt); }

    // Call once before hooks go live (DllMain seeding).
    void seed(double factor, T real, T virt) {
        generation_.fetch_add(1, std::memory_order_relaxed);
        seq_.store(0, std::memory_order_relaxed);
        factor_.store(factor, std::memory_order_relaxed);
        real_.store(real, std::memory_order_relaxed);
        virt_.store(virt, std::memory_order_relaxed);
    }

    // Fast path. `now` is the freshly sampled real clock, `currentFactor`
    // the caller's single SpeedFactor() read. `sample` re-samples the real
    // clock and is only invoked on the rare rebase path.
    template <typename Sample>
    T map(T now, double currentFactor, Sample&& sample) {
        currentFactor = sane(currentFactor);
        double factor;
        T real, virt;
        if (snapshot(factor, real, virt) && factor == currentFactor) {
            return clamp(static_cast<T>(virt + scale(factor, diff(now, real))));
        }
        return rebaseAndMap(currentFactor, sample);
    }

private:
    // factor * delta -> T via int64 truncation (well-defined modulo 2^N);
    // direct double->unsigned cast is UB when negative or out of range.
    static T scale(double factor, double delta) {
        double v = factor * delta;
        if (!std::isfinite(v)) return 0;
        return static_cast<T>(static_cast<int64_t>(v));
    }
    static double sane(double f) {
        return (std::isfinite(f) && f > 0.0) ? f : 1.0;
    }

    // Signed tick difference; correct across 32-bit wraparound.
    static double diff(T a, T b) {
        using S = typename std::make_signed<T>::type;
        return static_cast<double>(static_cast<S>(a - b));
    }

    bool snapshot(double& factor, T& real, T& virt) const {
        for (int spin = 0; spin < 64; ++spin) {
            uint64_t s1 = seq_.load(std::memory_order_acquire);
            if (s1 & 1u) continue;  // writer in flight
            factor = factor_.load(std::memory_order_relaxed);
            real = real_.load(std::memory_order_relaxed);
            virt = virt_.load(std::memory_order_relaxed);
            std::atomic_thread_fence(std::memory_order_acquire);
            if (seq_.load(std::memory_order_relaxed) == s1) return true;
        }
        return false;  // contended: fall through to writer path
    }

    template <typename Sample>
    T rebaseAndMap(double currentFactor, Sample&& sample) {
        std::lock_guard<std::mutex> guard(writerMutex_);
        double factor = factor_.load(std::memory_order_relaxed);
        T real = real_.load(std::memory_order_relaxed);
        T virt = virt_.load(std::memory_order_relaxed);
        T now = sample();
        if (factor != currentFactor) {
            virt = static_cast<T>(virt + scale(factor, diff(now, real)));
            real = now;
            factor = currentFactor;
            // Publish as one generation.
            seq_.fetch_add(1, std::memory_order_acq_rel);  // odd: writing
            factor_.store(factor, std::memory_order_relaxed);
            real_.store(real, std::memory_order_relaxed);
            virt_.store(virt, std::memory_order_relaxed);
            seq_.fetch_add(1, std::memory_order_release);  // even: stable
        }
        return clamp(static_cast<T>(virt + scale(factor, diff(now, real))));
    }

    // Per-thread, per-clock monotonic clamp (wrap-aware). A thread may call
    // several clocks of the same tick type (e.g. timeGetTime + GetTickCount),
    // so keep a tiny thread_local table keyed by clock instance.
    T clamp(T value) {
        struct Slot { const SeqClock* clock; uint64_t generation; T last; };
        thread_local Slot slots[8] = {};
        Slot* slot = nullptr;
        uint64_t gen = generation_.load(std::memory_order_relaxed);
        for (auto& s : slots) {
            if (s.clock == this && s.generation == gen) { slot = &s; break; }
            if (!slot && (s.clock == nullptr || s.clock == this)) slot = &s;
        }
        if (!slot) return value;  // table full: skip clamp rather than corrupt
        if (slot->clock != this || slot->generation != gen) {
            slot->clock = this; slot->generation = gen; slot->last = value; return value;
        }
        using S = typename std::make_signed<T>::type;
        if (static_cast<S>(value - slot->last) < 0) return slot->last;
        slot->last = value;
        return value;
    }

    mutable std::atomic<uint64_t> seq_{0};
    std::atomic<uint64_t> generation_{0};
    std::atomic<double> factor_{1.0};
    std::atomic<T> real_{0};
    std::atomic<T> virt_{0};
    std::mutex writerMutex_;
};

}  // namespace openspeedy
