// netdisk_logic.h — hook-selectivity + scaling rules for download clients
// (Baidu Netdisk / Thunder style token-bucket pacing), OpenSpeedy-GPU
// netdisk patch 2026-12-29.
//
// Why selectivity: the legacy DLL scales EVERY time API by the same factor.
// For a download client that is a bad trade:
//   * WaitFor* timeouts fire early in real time  -> spurious disconnects.
//   * Wall clock (GetSystemTimeAsFileTime) races into the future ->
//     TLS certificate / token expiry checks can fail, log & file times lie.
//   * Monotonic clocks (QPC / GetTickCount) are shared between the local
//     token-bucket refill, network timeouts AND the displayed speed, so
//     scaling them cannot be separated from distorting stats/timeouts.
//     That trade-off is inherent; the masks below let the user choose.
//
// Header-only, C++17, no Windows dependency: unit-testable anywhere
// (optimized/tests/netdisk_logic_test.cpp). GPL-3.0, same as OpenSpeedy.
#pragma once

#include <cmath>
#include <cstdint>

namespace openspeedy {
namespace netdisk {

// Hook categories (bitmask shared via SP_SetHookMask).
constexpr unsigned kHookSleep = 0x01u;  // Sleep / SleepEx
constexpr unsigned kHookWait  = 0x02u;  // WaitForSingle/MultipleObjects(+Ex)
constexpr unsigned kHookTimer = 0x04u;  // SetTimer / timeSetEvent / SetWaitableTimer(+Ex)
constexpr unsigned kHookMono  = 0x08u;  // QPC / GetTickCount(64) / timeGetTime
constexpr unsigned kHookWall  = 0x10u;  // GetSystemTime(Precise)AsFileTime
constexpr unsigned kHookMsg   = 0x20u;  // GetMessageTime
constexpr unsigned kHookAll   = 0x3Fu;  // legacy behaviour (default)

// Recommended for download clients: pace sleeps/timers and the monotonic
// clock a token bucket refills from, but leave wait timeouts, the wall
// clock and message time at real speed.
constexpr unsigned kMaskNetdisk   = kHookSleep | kHookTimer | kHookMono;  // 0x0D
// Lowest disconnect risk: only shorten pacing sleeps/timers. All clocks
// stay real, so displayed speed stays honest; a purely clock-refilled
// token bucket will NOT be lifted by this mask.
constexpr unsigned kMaskSleepOnly = kHookSleep | kHookTimer;              // 0x05
// Only the monotonic clock races; sleeps/waits stay real.
constexpr unsigned kMaskClockOnly = kHookMono;                            // 0x08

// UI range is 0.001..1000 (SpeedPanel). Reject non-finite / non-positive
// by returning the previous value; clamp the rest into range.
inline double clamp_factor(double f, double previous) {
    if (!std::isfinite(f) || f <= 0.0) return previous;
    if (f < 0.001) return 0.001;
    if (f > 1000.0) return 1000.0;
    return f;
}

// Effective factor for one hook category. Disabled process or masked-out
// category => exactly 1.0 (real time for that API).
inline double effective_factor(bool enabled, unsigned mask, unsigned bit,
                               double factor) {
    if (!enabled || (mask & bit) == 0) return 1.0;
    return (std::isfinite(factor) && factor > 0.0) ? factor : 1.0;
}

// Scale a millisecond duration (Sleep / Wait / timer period).
// 0 (yield / poll) and INFINITE (0xFFFFFFFF) pass through untouched —
// dividing INFINITE would turn "wait forever" into a finite wait.
// Non-zero results floor at 1 ms: Sleep(1) at 10x must not become
// Sleep(0), which busy-spins a core and can starve the network threads.
inline uint32_t scaled_ms(uint32_t ms, double factor) {
    if (ms == 0 || ms == 0xFFFFFFFFu) return ms;
    if (!std::isfinite(factor) || factor <= 0.0) return ms;
    double v = static_cast<double>(ms) / factor;
    if (v < 1.0) return 1;
    if (v > 4294967294.0) return 0xFFFFFFFEu;  // never wrap into INFINITE
    return static_cast<uint32_t>(v);
}

// SetWaitableTimer due time, in 100 ns units: negative = relative,
// positive = absolute FILETIME. Only relative due times may be scaled;
// dividing an absolute wall-clock deadline (legacy behaviour) moves it
// to a meaningless date.
inline int64_t scaled_waitable_due(int64_t due, double factor) {
    if (due >= 0) return due;
    if (!std::isfinite(factor) || factor <= 0.0) return due;
    int64_t v = static_cast<int64_t>(static_cast<double>(due) / factor);
    return v == 0 ? -1 : v;  // keep it relative & in the future-ish
}

}  // namespace netdisk
}  // namespace openspeedy
