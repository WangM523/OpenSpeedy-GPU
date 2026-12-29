/*
 * OpenSpeedy - Open Source Game Speed Controller
 * Copyright (C) 2025 Game1024
 *
 * This program is free software: you can redistribute it
 * and/or modify it under the terms of the GNU General
 * Public License as published by the Free Software
 * Foundation, either version 3 of the License, or (at your
 * option) any later version.
 *
 * This program is distributed in the hope that it will be
 * useful, but WITHOUT ANY WARRANTY; without even the
 * implied warranty of MERCHANTABILITY or FITNESS FOR A
 * PARTICULAR PURPOSE.  See the GNU General Public
 * License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program.  If not, see
 * <https://www.gnu.org/licenses/>.
 *
 * OpenSpeedy-GPU modification: clock hooks use the lock-free seqlock
 * anchored clock in seq_clock.h instead of a shared_mutex read path.
 * Each clock hook samples the real clock once and reads SpeedFactor()
 * once; rebasing on factor change keeps the same continuity semantics.
 * GetMessageTime keeps its original path unchanged.
 *
 * Netdisk patch 2026-12-29: per-category hook selectivity via a shared
 * hook mask (netdisk_logic.h). Default mask = ALL (legacy behaviour).
 * Download preset 0x0D scales Sleep/timers/monotonic clocks only, so
 * WaitFor* network timeouts and the wall clock stay real. Also fixes:
 * Sleep/SleepEx(INFINITE) passthrough, 1 ms floor instead of Sleep(0)
 * busy-spin, SetWaitableTimer absolute deadlines no longer divided and
 * its period now scaled, SP_SetSpeed rejects non-finite/non-positive.
 */
#include <windows.h>
#include <winternl.h>
#include "Minhook.h"
#include "speedpatch.h"
#include "seq_clock.h"
#include "netdisk_logic.h"
#include <atomic>
#include <mmsystem.h>
#include <shared_mutex>
#pragma comment(lib, "winmm.lib")
#pragma data_seg("shared")
static std::atomic<double> factor = 1.0;
static std::atomic<unsigned> hookFailures = 0;
static std::atomic<unsigned> hookMask = openspeedy::netdisk::kHookAll;
#pragma data_seg()
#pragma comment(linker, "/section:shared,RWS")

static std::shared_mutex mutex;
static std::atomic<double> pre_factor = 1.0;
static HANDLE hFileMap;
static bool*  pEnabled;

SPEEDPATCH_API void SP_SetSpeed(double factor_)
{
    factor.store(openspeedy::netdisk::clamp_factor(factor_, factor.load()));
}

SPEEDPATCH_API void SP_SetHookMask(unsigned mask)
{
    hookMask.store(mask & openspeedy::netdisk::kHookAll);
}

SPEEDPATCH_API unsigned SP_GetHookMask()
{
    return hookMask.load();
}

SPEEDPATCH_API double SP_GetSpeed()
{
    return factor.load();
}

SPEEDPATCH_API unsigned SP_GetHookFailures()
{
    return hookFailures.load();
}

void SP_Install()
{
    DWORD processId = GetCurrentProcessId();
    WCHAR filemapName[64];
    GetProcessFileMapName(processId, filemapName, 64);
    hFileMap = CreateFileMapping(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, sizeof (bool), filemapName);
    if (hFileMap == NULL)
    {
        return;
    }
    pEnabled = (bool*) MapViewOfFile(hFileMap, FILE_MAP_ALL_ACCESS, 0, 0, sizeof (bool));
    if (pEnabled == NULL)
    {
        CloseHandle(hFileMap);
        hFileMap = NULL;
        return;
    }
    *pEnabled = true;
}

void SP_Uninstall()
{
    if (hFileMap != NULL)
    {
        UnmapViewOfFile(pEnabled);
        CloseHandle(hFileMap);
    }
}

BOOL SP_IsEnabled()
{
    return pEnabled ? *pEnabled : FALSE;
}

SPEEDPATCH_API BOOL SP_IsEnabledById(DWORD processId)
{
    WCHAR filemapName[64];
    GetProcessFileMapName(processId, filemapName, 64);
    HANDLE hFileMap_ = OpenFileMapping(FILE_MAP_READ, FALSE, filemapName);
    if (hFileMap_ == NULL)
    {
        return FALSE;
    }
    bool* pStatus = (bool*) MapViewOfFile(hFileMap_, FILE_MAP_READ, 0, 0, sizeof (bool));
    if (pStatus == NULL)
    {
        CloseHandle(hFileMap_);
        return FALSE;
    }
    BOOL enabled = (*pStatus) ? TRUE : FALSE;
    UnmapViewOfFile(pStatus);
    CloseHandle(hFileMap_);
    return enabled;
}

void SP_Enable(DWORD processId)
{
    WCHAR filemapName[64];
    GetProcessFileMapName(processId, filemapName, 64);
    HANDLE hFileMap_ = OpenFileMapping(FILE_MAP_ALL_ACCESS, FALSE, filemapName);
    if (hFileMap_ == NULL)
    {
        return;
    }
    bool* pStatus = (bool*) MapViewOfFile(hFileMap_, FILE_MAP_ALL_ACCESS, 0, 0, sizeof (bool));
    if (pStatus == NULL)
    {
        CloseHandle(hFileMap_);
        return;
    }
    *pStatus = true;
    UnmapViewOfFile(pStatus);
    CloseHandle(hFileMap_);
}

void SP_Disable(DWORD processId)
{
    WCHAR filemapName[64];
    GetProcessFileMapName(processId, filemapName, 64);
    HANDLE hFileMap_ = OpenFileMapping(FILE_MAP_ALL_ACCESS, FALSE, filemapName);
    if (hFileMap_ == NULL)
    {
        return;
    }
    bool* pStatus = (bool*) MapViewOfFile(hFileMap_, FILE_MAP_ALL_ACCESS, 0, 0, sizeof (bool));
    if (pStatus == NULL)
    {
        CloseHandle(hFileMap_);
        return;
    }
    *pStatus = false;
    UnmapViewOfFile(pStatus);
    CloseHandle(hFileMap_);
}

VOID GetProcessFileMapName(DWORD processId, WCHAR* buf, DWORD bufSize)
{
    wsprintfW(buf, L"OpenSpeedy.%lu", processId);
}

double SpeedFactor()
{
    if (SP_IsEnabled())
    {
        return factor.load();
    }
    else
    {
        return 1.0;
    }
}

// Effective factor for one hook category (netdisk_logic.h). Masked-out
// categories run at exactly 1.0 = real time for that API.
static double SpeedFactorFor(unsigned bit)
{
    return openspeedy::netdisk::effective_factor(
        SP_IsEnabled() != FALSE, hookMask.load(), bit, factor.load());
}

typedef VOID (WINAPI* SLEEP) (DWORD);
static SLEEP Real_Sleep = NULL;
VOID WINAPI Hook_Sleep(DWORD dwMilliseconds)
{
    Real_Sleep(openspeedy::netdisk::scaled_ms(
        dwMilliseconds, SpeedFactorFor(openspeedy::netdisk::kHookSleep)));
}

typedef DWORD (WINAPI* SLEEPEX) (DWORD, BOOL);
static SLEEPEX Real_SleepEx = NULL;
DWORD WINAPI Hook_SleepEx(DWORD dwMilliseconds, BOOL bAlertable)
{
    return Real_SleepEx(openspeedy::netdisk::scaled_ms(
        dwMilliseconds, SpeedFactorFor(openspeedy::netdisk::kHookSleep)), bAlertable);
}

typedef DWORD (WINAPI* WAITFORSINGLEOBJECT) (HANDLE, DWORD);
static WAITFORSINGLEOBJECT Real_WaitForSingleObject = NULL;
DWORD WINAPI Hook_WaitForSingleObject(HANDLE hHandle, DWORD dwMilliseconds)
{
    return Real_WaitForSingleObject(hHandle, openspeedy::netdisk::scaled_ms(
        dwMilliseconds, SpeedFactorFor(openspeedy::netdisk::kHookWait)));
}

typedef DWORD (WINAPI* WAITFORSINGLEOBJECTEX) (HANDLE, DWORD, BOOL);
static WAITFORSINGLEOBJECTEX Real_WaitForSingleObjectEx = NULL;
DWORD WINAPI Hook_WaitForSingleObjectEx(HANDLE hHandle, DWORD dwMilliseconds, BOOL bAlertable)
{
    return Real_WaitForSingleObjectEx(hHandle, openspeedy::netdisk::scaled_ms(
        dwMilliseconds, SpeedFactorFor(openspeedy::netdisk::kHookWait)), bAlertable);
}

typedef DWORD (WINAPI* WAITFORMULTIPLEOBJECTS) (DWORD, const HANDLE*, BOOL, DWORD);
static WAITFORMULTIPLEOBJECTS Real_WaitForMultipleObjects = NULL;
DWORD WINAPI Hook_WaitForMultipleObjects(DWORD nCount, const HANDLE* lpHandles, BOOL bWaitAll, DWORD dwMilliseconds)
{
    return Real_WaitForMultipleObjects(nCount, lpHandles, bWaitAll,
        openspeedy::netdisk::scaled_ms(
            dwMilliseconds, SpeedFactorFor(openspeedy::netdisk::kHookWait)));
}

typedef DWORD (WINAPI* WAITFORMULTIPLEOBJECTSEX) (DWORD, const HANDLE*, BOOL, DWORD, BOOL);
static WAITFORMULTIPLEOBJECTSEX Real_WaitForMultipleObjectsEx = NULL;
DWORD WINAPI Hook_WaitForMultipleObjectsEx(DWORD nCount, const HANDLE* lpHandles, BOOL bWaitAll, DWORD dwMilliseconds, BOOL bAlertable)
{
    return Real_WaitForMultipleObjectsEx(nCount, lpHandles, bWaitAll,
        openspeedy::netdisk::scaled_ms(
            dwMilliseconds, SpeedFactorFor(openspeedy::netdisk::kHookWait)), bAlertable);
}

typedef UINT_PTR (WINAPI* SETTIMER) (HWND, UINT_PTR, UINT, TIMERPROC);
static SETTIMER Real_SetTimer = NULL;
UINT_PTR WINAPI Hook_SetTimer(HWND hWnd, UINT_PTR nIDEvent, UINT uElapse, TIMERPROC lpTimerFunc)
{
    return Real_SetTimer(hWnd, nIDEvent, openspeedy::netdisk::scaled_ms(
        uElapse, SpeedFactorFor(openspeedy::netdisk::kHookTimer)), lpTimerFunc);
}

static openspeedy::SeqClock<DWORD> clock_TimeGetTime;
typedef DWORD (WINAPI* TIMEGETTIME) (VOID);
static TIMEGETTIME Real_TimeGetTime = NULL;
DWORD WINAPI Hook_TimeGetTime(VOID)
{
    DWORD now = Real_TimeGetTime();
    double f = SpeedFactorFor(openspeedy::netdisk::kHookMono);
    return clock_TimeGetTime.map(now, f, [] { return Real_TimeGetTime(); });
}

typedef MMRESULT (WINAPI* TIMESETEVENT) (UINT, UINT, LPTIMECALLBACK, DWORD_PTR, UINT);
static TIMESETEVENT Real_TimeSetEvent = NULL;
MMRESULT WINAPI Hook_TimeSetEvent(UINT uDelay, UINT uResolution, LPTIMECALLBACK lpTimeProc, DWORD_PTR dwUser, UINT fuEvent)
{
    return Real_TimeSetEvent(openspeedy::netdisk::scaled_ms(
        uDelay, SpeedFactorFor(openspeedy::netdisk::kHookTimer)),
        uResolution, lpTimeProc, dwUser, fuEvent);
}

/* GetMessageTime: original path, unchanged. */
static std::atomic<LONG> baseReal_GetMessageTime = 0;
static std::atomic<LONG> baseHook_GetMessageTime = 0;
static std::atomic<LONG> lastReal_GetMessageTime = 0;
static std::atomic<LONG> lastHook_GetMessageTime = 0;
static std::atomic<bool> shouldUpdateGetMessageTime = false;
typedef LONG (WINAPI* GETMESSAGETIME) (VOID);
static GETMESSAGETIME Real_GetMessageTime = NULL;
LONG WINAPI Hook_GetMessageTime(VOID)
{
    if (pre_factor != SpeedFactorFor(openspeedy::netdisk::kHookMsg))
    {
        pre_factor = SpeedFactorFor(openspeedy::netdisk::kHookMsg);
        shouldUpdateGetMessageTime = true;
    }
    bool expected = true;
    if (shouldUpdateGetMessageTime.compare_exchange_weak(expected, false))
    {
        baseReal_GetMessageTime.store(lastReal_GetMessageTime.load());
        baseHook_GetMessageTime.store(lastHook_GetMessageTime.load());
    }
    LONG now = Real_GetMessageTime();
    lastReal_GetMessageTime.store(now);
    LONG baseReal = baseReal_GetMessageTime.load();
    DWORD delta = (DWORD)(SpeedFactorFor(openspeedy::netdisk::kHookMsg) * (now - baseReal));
    LONG baseHook = baseHook_GetMessageTime.load();
    lastHook_GetMessageTime.store(baseHook + delta);
    return baseHook + delta;
}

static openspeedy::SeqClock<DWORD> clock_GetTickCount;
typedef DWORD (WINAPI* GETTICKCOUNT) (VOID);
static GETTICKCOUNT Real_GetTickCount = NULL;
DWORD WINAPI Hook_GetTickCount(VOID)
{
    DWORD now = Real_GetTickCount();
    double f = SpeedFactorFor(openspeedy::netdisk::kHookMono);
    return clock_GetTickCount.map(now, f, [] { return Real_GetTickCount(); });
}

static openspeedy::SeqClock<ULONGLONG> clock_GetTickCount64;
typedef ULONGLONG (WINAPI* GETTICKCOUNT64) (VOID);
static GETTICKCOUNT64 Real_GetTickCount64 = NULL;
ULONGLONG WINAPI Hook_GetTickCount64(VOID)
{
    ULONGLONG now = Real_GetTickCount64();
    double f = SpeedFactorFor(openspeedy::netdisk::kHookMono);
    return clock_GetTickCount64.map(now, f, [] { return Real_GetTickCount64(); });
}

static openspeedy::SeqClock<LONGLONG> clock_QueryPerformanceCounter;
typedef BOOL (WINAPI* QUERYPERFORMANCECOUNTER) (LARGE_INTEGER*);
static QUERYPERFORMANCECOUNTER Real_QueryPerformanceCounter = NULL;
BOOL WINAPI Hook_QueryPerformanceCounter(LARGE_INTEGER* lpPerformanceCount)
{
    if (lpPerformanceCount == NULL)
    {
        return FALSE;
    }
    LARGE_INTEGER now;
    BOOL rtncode = Real_QueryPerformanceCounter(&now);
    double f = SpeedFactorFor(openspeedy::netdisk::kHookMono);
    lpPerformanceCount->QuadPart = clock_QueryPerformanceCounter.map(
        now.QuadPart, f, [] {
            LARGE_INTEGER n;
            Real_QueryPerformanceCounter(&n);
            return n.QuadPart;
        });
    return rtncode;
}

static openspeedy::SeqClock<ULONGLONG> clock_GetSystemTimeAsFileTime;
typedef VOID (WINAPI* GETSYSTEMTIMEASFILETIME) (LPFILETIME);
static GETSYSTEMTIMEASFILETIME Real_GetSystemTimeAsFileTime = NULL;
VOID WINAPI Hook_GetSystemTimeAsFileTime(LPFILETIME lpSystemTimeAsFileTime)
{
    if (lpSystemTimeAsFileTime == NULL)
    {
        return;
    }
    FILETIME ftNow = { 0 };
    Real_GetSystemTimeAsFileTime(&ftNow);
    ULARGE_INTEGER ulNow = { ftNow.dwLowDateTime, ftNow.dwHighDateTime };
    double f = SpeedFactorFor(openspeedy::netdisk::kHookWall);
    ULARGE_INTEGER ulRtn = { 0 };
    ulRtn.QuadPart = clock_GetSystemTimeAsFileTime.map(ulNow.QuadPart, f, [] {
        FILETIME now = { 0 };
        Real_GetSystemTimeAsFileTime(&now);
        ULARGE_INTEGER value = { now.dwLowDateTime, now.dwHighDateTime };
        return value.QuadPart;
    });
    (*lpSystemTimeAsFileTime) = { ulRtn.LowPart, ulRtn.HighPart };
}

static openspeedy::SeqClock<ULONGLONG> clock_GetSystemTimePreciseAsFileTime;
typedef VOID (WINAPI* GETSYSTEMTIMEPRECISEASFILETIME) (LPFILETIME);
static GETSYSTEMTIMEPRECISEASFILETIME Real_GetSystemTimePreciseAsFileTime = NULL;
VOID WINAPI Hook_GetSystemTimePreciseAsFileTime(LPFILETIME lpSystemTimeAsFileTime)
{
    if (lpSystemTimeAsFileTime == NULL)
    {
        return;
    }
    FILETIME ftNow = { 0 };
    Real_GetSystemTimePreciseAsFileTime(&ftNow);
    ULARGE_INTEGER ulNow = { ftNow.dwLowDateTime, ftNow.dwHighDateTime };
    double f = SpeedFactorFor(openspeedy::netdisk::kHookWall);
    ULARGE_INTEGER ulRtn = { 0 };
    ulRtn.QuadPart = clock_GetSystemTimePreciseAsFileTime.map(ulNow.QuadPart, f, [] {
        FILETIME now = { 0 };
        Real_GetSystemTimePreciseAsFileTime(&now);
        ULARGE_INTEGER value = { now.dwLowDateTime, now.dwHighDateTime };
        return value.QuadPart;
    });
    (*lpSystemTimeAsFileTime) = { ulRtn.LowPart, ulRtn.HighPart };
}

typedef BOOL (WINAPI* SETWAITABLETIMER) (HANDLE, const LARGE_INTEGER*, LONG, PTIMERAPCROUTINE, LPVOID, BOOL);
static SETWAITABLETIMER Real_SetWaitableTimer = NULL;
BOOL WINAPI Hook_SetWaitableTimer(HANDLE hTimer, const LARGE_INTEGER* lpDueTime, LONG lPeriod, PTIMERAPCROUTINE pfnCompletionRoutine, LPVOID lpArgToCompletionRoutine, BOOL fResume)
{
    if (lpDueTime == NULL)
    {
        return FALSE;
    }
    double f = SpeedFactorFor(openspeedy::netdisk::kHookTimer);
    LARGE_INTEGER dueTime = {0};
    dueTime.QuadPart = openspeedy::netdisk::scaled_waitable_due(lpDueTime->QuadPart, f);
    LONG period = lPeriod > 0
        ? (LONG)openspeedy::netdisk::scaled_ms((DWORD)lPeriod, f) : lPeriod;
    return Real_SetWaitableTimer(hTimer, &dueTime, period, pfnCompletionRoutine, lpArgToCompletionRoutine, fResume);
}

typedef BOOL (WINAPI* SETWAITABLETIMEREX) (HANDLE, const LARGE_INTEGER*, LONG, PTIMERAPCROUTINE, LPVOID, PREASON_CONTEXT, ULONG);
static SETWAITABLETIMEREX Real_SetWaitableTimerEx = NULL;
BOOL WINAPI Hook_SetWaitableTimerEx(HANDLE hTimer, const LARGE_INTEGER* lpDueTime, LONG lPeriod, PTIMERAPCROUTINE pfnCompletionRoutine, LPVOID lpArgToCompletionRoutine, PREASON_CONTEXT WakeContext, ULONG TolerableDelay)
{
    if (lpDueTime == NULL)
    {
        return FALSE;
    }
    double f = SpeedFactorFor(openspeedy::netdisk::kHookTimer);
    LARGE_INTEGER dueTime = {0};
    dueTime.QuadPart = openspeedy::netdisk::scaled_waitable_due(lpDueTime->QuadPart, f);
    LONG period = lPeriod > 0
        ? (LONG)openspeedy::netdisk::scaled_ms((DWORD)lPeriod, f) : lPeriod;
    return Real_SetWaitableTimerEx(hTimer, &dueTime, period, pfnCompletionRoutine, lpArgToCompletionRoutine, WakeContext, TolerableDelay);
}

static void ReportHookFailure(const char* stage, MH_STATUS status)
{
    char buf[160];
    wsprintfA(buf, "[speedpatch] %s failed (status %d) - hook skipped\n", stage, (int)status);
    OutputDebugStringA(buf);
    hookFailures.fetch_add(1);
}

template <typename S, typename T>
inline BOOL MH_HOOK(S* pTarget, S* pDetour, T** ppOriginal)
{
    MH_STATUS status = MH_CreateHook(reinterpret_cast<LPVOID> (pTarget), reinterpret_cast<LPVOID> (pDetour), reinterpret_cast<LPVOID*> (ppOriginal));
    if (status != MH_OK)
    {
        ReportHookFailure("MH_CreateHook", status);
        return FALSE;
    }
    status = MH_EnableHook(reinterpret_cast<LPVOID> (pTarget));
    if (status != MH_OK)
    {
        ReportHookFailure("MH_EnableHook", status);
        return FALSE;
    }
    return TRUE;
}

template <typename T>
VOID MH_UNHOOK(T* pTarget)
{
    MH_RemoveHook(reinterpret_cast<LPVOID> (pTarget));
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID lpReserved)
{
    FILETIME now = { 0 };
    switch (ul_reason_for_call)
    {
    case DLL_PROCESS_ATTACH:
        if (MH_Initialize() != MH_OK)
        {
            OutputDebugStringA("[speedpatch] MH_Initialize failed - DLL not loaded\n");
            return FALSE;
        }
        SP_Install();
        {
            /* Seed every seqlock anchor at 1x BEFORE installing hooks.
               If a factor is already set, the first call to each hook
               rebases against the real clock before returning a value.
               GetMessageTime keeps its own original path. */
            DWORD tgt = timeGetTime();
            clock_TimeGetTime.seed(1.0, tgt, tgt);

            LONG gmt = GetMessageTime();
            baseReal_GetMessageTime.store(gmt);
            lastReal_GetMessageTime.store(gmt);
            baseHook_GetMessageTime.store(gmt);
            lastHook_GetMessageTime.store(gmt);

            DWORD tck = GetTickCount();
            clock_GetTickCount.seed(1.0, tck, tck);

            ULONGLONG tck64 = GetTickCount64();
            clock_GetTickCount64.seed(1.0, tck64, tck64);

            LARGE_INTEGER qpc;
            QueryPerformanceCounter(&qpc);
            clock_QueryPerformanceCounter.seed(1.0, qpc.QuadPart, qpc.QuadPart);

            GetSystemTimeAsFileTime(&now);
            ULARGE_INTEGER ftNow = { now.dwLowDateTime, now.dwHighDateTime };
            clock_GetSystemTimeAsFileTime.seed(1.0, ftNow.QuadPart, ftNow.QuadPart);

            GetSystemTimePreciseAsFileTime(&now);
            ULARGE_INTEGER ftPrecise = { now.dwLowDateTime, now.dwHighDateTime };
            clock_GetSystemTimePreciseAsFileTime.seed(1.0, ftPrecise.QuadPart, ftPrecise.QuadPart);
        }

        MH_HOOK(&Sleep, &Hook_Sleep, reinterpret_cast<LPVOID*> (&Real_Sleep));
        MH_HOOK(&SleepEx, &Hook_SleepEx, reinterpret_cast<LPVOID*>(&Real_SleepEx));
        MH_HOOK(&WaitForSingleObject, &Hook_WaitForSingleObject, reinterpret_cast<LPVOID*>(&Real_WaitForSingleObject));
        MH_HOOK(&WaitForSingleObjectEx, &Hook_WaitForSingleObjectEx, reinterpret_cast<LPVOID*>(&Real_WaitForSingleObjectEx));
        MH_HOOK(&WaitForMultipleObjects, &Hook_WaitForMultipleObjects, reinterpret_cast<LPVOID*>(&Real_WaitForMultipleObjects));
        MH_HOOK(&WaitForMultipleObjectsEx, &Hook_WaitForMultipleObjectsEx, reinterpret_cast<LPVOID*>(&Real_WaitForMultipleObjectsEx));
        MH_HOOK(&SetWaitableTimer, &Hook_SetWaitableTimer, reinterpret_cast<LPVOID*>(&Real_SetWaitableTimer));
        MH_HOOK(&SetWaitableTimerEx, &Hook_SetWaitableTimerEx, reinterpret_cast<LPVOID*>(&Real_SetWaitableTimerEx));
        MH_HOOK(&SetTimer, &Hook_SetTimer, reinterpret_cast<LPVOID*> (&Real_SetTimer));
        MH_HOOK(&timeGetTime, &Hook_TimeGetTime, reinterpret_cast<LPVOID*> (&Real_TimeGetTime));
        MH_HOOK(&timeSetEvent, &Hook_TimeSetEvent, reinterpret_cast<LPVOID*>(&Real_TimeSetEvent));
        MH_HOOK(&GetMessageTime, &Hook_GetMessageTime, reinterpret_cast<LPVOID*>(&Real_GetMessageTime));
        MH_HOOK(&GetTickCount, &Hook_GetTickCount, reinterpret_cast<LPVOID*> (&Real_GetTickCount));
        MH_HOOK(&GetTickCount64, &Hook_GetTickCount64, reinterpret_cast<LPVOID*> (&Real_GetTickCount64));
        MH_HOOK(&QueryPerformanceCounter, &Hook_QueryPerformanceCounter, reinterpret_cast<LPVOID*> (&Real_QueryPerformanceCounter));
        MH_HOOK(&GetSystemTimeAsFileTime, &Hook_GetSystemTimeAsFileTime, reinterpret_cast<LPVOID*> (&Real_GetSystemTimeAsFileTime));
        MH_HOOK(&GetSystemTimePreciseAsFileTime, &Hook_GetSystemTimePreciseAsFileTime, reinterpret_cast<LPVOID*> (&Real_GetSystemTimePreciseAsFileTime));
        break;
    case DLL_THREAD_ATTACH:
        break;
    case DLL_THREAD_DETACH:
        break;
    case DLL_PROCESS_DETACH:
    {
        {
            std::unique_lock<std::shared_mutex> lock(mutex);
            MH_DisableHook(MH_ALL_HOOKS);
        }
        {
            std::unique_lock<std::shared_mutex> lock(mutex);
            MH_UNHOOK(Real_Sleep);
            MH_UNHOOK(Real_SleepEx);
            MH_UNHOOK(Real_WaitForSingleObject);
            MH_UNHOOK(Real_WaitForSingleObjectEx);
            MH_UNHOOK(Real_WaitForMultipleObjects);
            MH_UNHOOK(Real_WaitForMultipleObjectsEx);
            MH_UNHOOK(Real_SetWaitableTimer);
            MH_UNHOOK(Real_SetWaitableTimerEx);
            MH_UNHOOK(Real_SetTimer);
            MH_UNHOOK(Real_TimeGetTime);
            MH_UNHOOK(Real_TimeSetEvent);
            MH_UNHOOK(Real_GetTickCount);
            MH_UNHOOK(Real_GetTickCount64);
            MH_UNHOOK(Real_QueryPerformanceCounter);
            MH_UNHOOK(Real_GetSystemTimeAsFileTime);
            MH_UNHOOK(Real_GetSystemTimePreciseAsFileTime);
        }
        Sleep(1000);
        {
            std::unique_lock<std::shared_mutex> lock(mutex);
            if (MH_Uninitialize() != MH_OK)
            {
                OutputDebugStringA("[speedpatch] MH_Uninitialize failed\n");
            }
        }
        SP_Uninstall();
        break;
    }
    }
    return TRUE;
}
