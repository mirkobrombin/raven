/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* winnls32.dll: whether the input method of a window is on, as programs asked before imm32.dll told them. */
#include <windows.h>
#include <imm.h>

#define EXPORT __declspec(dllexport)

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, void *reserved) { return TRUE; }

EXPORT BOOL WINAPI WINNLS32GetEnableStatus(HWND window) { return ImmGetDefaultIMEWnd(window) != NULL; }
EXPORT BOOL WINAPI WINNLS32EnableIME(HWND window, BOOL enable) { return WINNLS32GetEnableStatus(window); }
