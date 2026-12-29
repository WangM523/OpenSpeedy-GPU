// gpu_monitor.h — read-only GPU utilization via PDH performance counters.
//
// Why: time-hook speed scaling cannot use the GPU (scalar multiply-add;
// a GPU round-trip is ~1000x slower, estimate). What the GPU side *can*
// add is visibility: when a game is sped up, users want to see whether
// the GPU became the bottleneck. This reads GPU Engine utilization from
// the bridge process — no injection, no render-path hook. FPS is NOT
// provided: accurate FPS needs a Present hook or ETW, out of scope.
//
// PDH wildcard note (per Microsoft docs): PdhAddEnglishCounter does NOT
// expand wildcards. Correct flow: expand the localized wildcard path with
// PdhExpandWildCardPathW, add each instance counter individually, and
// re-expand periodically because new per-process GPU Engine instances
// appear when a game starts. This class re-expands on every sample call
// (UI rate <= 4 Hz) and adds counters for newly seen instances.
//
// Aggregation follows Task Manager's approach: sum per engine type
// (engtype_3D, engtype_Copy, ...), report the busiest engine type,
// clamped to 100. Summing all engines would overstate utilization.
//
// Windows-only. NOT verified on a real Windows machine yet — compile and
// compare against Task Manager before shipping. Link pdh.lib.
// Not thread-safe: call from one UI/bridge thread. GPL-3.0.
#pragma once

#ifdef _WIN32
#include <windows.h>
#include <pdh.h>
#include <pdhmsg.h>  // PDH_CSTATUS_* / PDH_MORE_DATA status constants
#include <map>
#include <string>
#include <vector>

namespace openspeedy {

class GpuMonitor {
public:
    GpuMonitor() = default;
    ~GpuMonitor() { close(); }
    GpuMonitor(const GpuMonitor&) = delete;
    GpuMonitor& operator=(const GpuMonitor&) = delete;

    // Busiest-engine-type GPU utilization, 0..100. -1 when unavailable.
    // First call primes rate counters and may return -1; subsequent
    // calls at UI refresh rate return data.
    double utilizationPercent() {
        if (!query_) {
            if (PdhOpenQueryW(nullptr, 0, &query_) != ERROR_SUCCESS) {
                query_ = nullptr;
                return -1.0;
            }
        }
        refreshInstances();
        if (counters_.empty()) return -1.0;
        if (PdhCollectQueryData(query_) != ERROR_SUCCESS) return -1.0;

        std::map<std::wstring, double> byEngineType;
        bool anyValid = false;
        for (auto& [path, counter] : counters_) {
            PDH_FMT_COUNTERVALUE value{};
            if (PdhGetFormattedCounterValue(counter, PDH_FMT_DOUBLE,
                                            nullptr, &value) != ERROR_SUCCESS)
                continue;
            if (value.CStatus != PDH_CSTATUS_VALID_DATA &&
                value.CStatus != PDH_CSTATUS_NEW_DATA)
                continue;
            anyValid = true;
            byEngineType[engineTypeOf(path)] += value.doubleValue;
        }
        if (!anyValid) return -1.0;
        double busiest = 0.0;
        for (auto& [type, sum] : byEngineType)
            if (sum > busiest) busiest = sum;
        return busiest > 100.0 ? 100.0 : busiest;
    }

    void close() {
        if (query_) PdhCloseQuery(query_);  // closes counters too
        query_ = nullptr;
        counters_.clear();
    }

private:
    // Expand the wildcard and add counters for instances not yet tracked.
    void refreshInstances() {
        DWORD size = 0;
        const wchar_t* pattern = L"\\GPU Engine(*)\\Utilization Percentage";
        PDH_STATUS st = PdhExpandWildCardPathW(nullptr, pattern, nullptr,
                                               &size, 0);
        if (st != PDH_MORE_DATA || size == 0) return;
        std::vector<wchar_t> buf(size);
        st = PdhExpandWildCardPathW(nullptr, pattern, buf.data(), &size, 0);
        if (st != ERROR_SUCCESS) return;
        for (const wchar_t* p = buf.data(); *p; p += wcslen(p) + 1) {
            std::wstring path(p);
            if (counters_.count(path)) continue;
            PDH_HCOUNTER counter = nullptr;
            // Paths from ExpandWildCardPath are already localized.
            if (PdhAddCounterW(query_, path.c_str(), 0, &counter) ==
                ERROR_SUCCESS)
                counters_[path] = counter;
        }
    }

    static std::wstring engineTypeOf(const std::wstring& path) {
        auto pos = path.find(L"engtype_");
        if (pos == std::wstring::npos) return L"unknown";
        auto end = path.find(L')', pos);
        return path.substr(pos, end == std::wstring::npos
                                    ? std::wstring::npos
                                    : end - pos);
    }

    PDH_HQUERY query_ = nullptr;
    std::map<std::wstring, PDH_HCOUNTER> counters_;
};

}  // namespace openspeedy
#endif  // _WIN32
