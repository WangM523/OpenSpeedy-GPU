/*
 * OpenSpeedy - Open Source Game Speed Controller
 * Copyright (C) 2025 Game1024
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */
#ifndef SPEEDPATCH_H
#define SPEEDPATCH_H
#include <windows.h>

#if defined(SPEEDPATCH_LIBRARY)
#define SPEEDPATCH_API __declspec(dllexport)
#else
#define SPEEDPATCH_API __declspec(dllimport)
#endif

VOID
GetProcessFileMapName(DWORD processId, WCHAR* buf, DWORD bufSize);

extern "C"
{
SPEEDPATCH_API void SP_Install();
SPEEDPATCH_API void SP_Uninstall();
SPEEDPATCH_API BOOL SP_IsEnabled();
SPEEDPATCH_API BOOL SP_IsEnabledById(DWORD processId);
SPEEDPATCH_API void SP_Enable(DWORD processId);
SPEEDPATCH_API void SP_Disable(DWORD processId);
SPEEDPATCH_API void SP_SetSpeed(double factor_);
SPEEDPATCH_API double SP_GetSpeed();
// Number of time-API hooks this DLL failed to install. Shared across every
// process mapping the DLL, so the bridge can read out failures recorded by the
// copy injected into a game.
SPEEDPATCH_API unsigned SP_GetHookFailures();
// Hook-category selectivity (netdisk patch 2026-12-29). Bitmask of
// openspeedy::netdisk::kHook* (netdisk_logic.h): SLEEP=0x01 WAIT=0x02
// TIMER=0x04 MONO=0x08 WALL=0x10 MSG=0x20. Default 0x3F = legacy
// scale-everything. Download-client preset = 0x0D (SLEEP|TIMER|MONO):
// wait timeouts and the wall clock stay at real speed. The mask lives in
// the DLL shared section, so it is global across injected processes of
// the same bitness, exactly like SP_SetSpeed. Changing the mask does not
// rewind a virtual clock that already raced ahead; restart the target
// process for a clean clock.
SPEEDPATCH_API void SP_SetHookMask(unsigned mask);
SPEEDPATCH_API unsigned SP_GetHookMask();
}

#endif // SPEEDPATCH_H
