// gpu_monitor_cli.cpp — wires the previously unwired PDH GPU monitor
// (optimized/src-bridge/gpu-monitor/gpu_monitor.h) into a standalone
// read-only utilization printer. This is visibility only: the GPU does
// not and cannot accelerate download bandwidth or time-hook scaling
// (scalar multiply-add; GPU round-trip is orders of magnitude slower).
//
// Build (MSVC): cl /std:c++17 /EHsc /I optimized\src-bridge\gpu-monitor
//                 tools\gpu_monitor_cli.cpp /link pdh.lib
// Usage: gpu_monitor_cli.exe [seconds]   (default: run until Ctrl+C)
#include "gpu_monitor.h"

#include <cstdio>
#include <cstdlib>

int main(int argc, char** argv) {
    int seconds = argc > 1 ? std::atoi(argv[1]) : 0;
    openspeedy::GpuMonitor monitor;
    std::printf("GPU utilization (busiest engine type, PDH). Ctrl+C to stop.\n");
    for (int i = 0; seconds == 0 || i < seconds; ++i) {
        double pct = monitor.utilizationPercent();
        if (pct < 0)
            std::printf("[%3ds] GPU: n/a (priming or no GPU Engine counters)\n", i);
        else
            std::printf("[%3ds] GPU: %.1f%%\n", i, pct);
        std::fflush(stdout);
        Sleep(1000);
    }
    return 0;
}
