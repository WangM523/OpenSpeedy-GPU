// netdisk_logic_test.cpp — host-side unit test for netdisk_logic.h.
// Build (any platform):  c++ -std=c++17 -I src-bridge/speedpatch
//                          optimized/tests/netdisk_logic_test.cpp -o t && ./t
// MSVC (CI): cl /std:c++17 /EHsc /I src-bridge\speedpatch
//              optimized\tests\netdisk_logic_test.cpp
#include "netdisk_logic.h"

#include <cstdio>

static int failures = 0;
#define CHECK(cond)                                                     \
    do {                                                                \
        if (!(cond)) {                                                  \
            std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                 \
        }                                                               \
    } while (0)

int main() {
    using namespace openspeedy::netdisk;

    // Mask presets: netdisk protects waits + wall clock + message time.
    CHECK(kMaskNetdisk == 0x0Du);
    CHECK((kMaskNetdisk & kHookWait) == 0);
    CHECK((kMaskNetdisk & kHookWall) == 0);
    CHECK((kMaskNetdisk & kHookMsg) == 0);
    CHECK(kMaskSleepOnly == 0x05u);
    CHECK(kMaskClockOnly == kHookMono);
    CHECK(kHookAll == 0x3Fu);

    // effective_factor: disabled or masked-out => real time.
    CHECK(effective_factor(true, kMaskNetdisk, kHookSleep, 3.0) == 3.0);
    CHECK(effective_factor(true, kMaskNetdisk, kHookWait, 3.0) == 1.0);
    CHECK(effective_factor(false, kHookAll, kHookSleep, 3.0) == 1.0);
    CHECK(effective_factor(true, kHookAll, kHookMono, -2.0) == 1.0);

    // scaled_ms: 0 / INFINITE passthrough, 1 ms floor, no INFINITE wrap.
    CHECK(scaled_ms(0, 10.0) == 0);
    CHECK(scaled_ms(0xFFFFFFFFu, 10.0) == 0xFFFFFFFFu);
    CHECK(scaled_ms(1, 10.0) == 1);      // not Sleep(0) busy-spin
    CHECK(scaled_ms(100, 4.0) == 25);
    CHECK(scaled_ms(100, 1.0) == 100);
    CHECK(scaled_ms(100, 0.5) == 200);   // slow-down still works
    CHECK(scaled_ms(0xFFFFFFFEu, 0.001) == 0xFFFFFFFEu);

    // Waitable timer: relative scaled, absolute untouched.
    CHECK(scaled_waitable_due(-10000000, 2.0) == -5000000);  // -1s -> -0.5s
    CHECK(scaled_waitable_due(133500000000000000LL, 10.0) ==
          133500000000000000LL);                              // absolute FILETIME
    CHECK(scaled_waitable_due(-1, 1000.0) == -1);
    CHECK(scaled_waitable_due(0, 10.0) == 0);

    // Factor clamping matches the UI range; garbage keeps previous.
    CHECK(clamp_factor(2.0, 1.0) == 2.0);
    CHECK(clamp_factor(1e9, 1.0) == 1000.0);
    CHECK(clamp_factor(1e-9, 1.0) == 0.001);
    CHECK(clamp_factor(0.0, 2.5) == 2.5);
    CHECK(clamp_factor(-3.0, 2.5) == 2.5);

    if (failures == 0) std::printf("netdisk_logic_test: all checks passed\n");
    return failures == 0 ? 0 : 1;
}
