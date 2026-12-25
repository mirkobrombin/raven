/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven hh component: the program that shows a help file; all of it is in hhctrl.ocx. */
#include <windows.h>
#include <shlwapi.h>

void WINAPI start(void)
{
	const HMODULE help = LoadLibraryW(L"hhctrl.ocx");
	int (WINAPI *const run)(HINSTANCE, LPSTR) = help ? (int (WINAPI *)(HINSTANCE, LPSTR))(void *)GetProcAddress(help, "doWinMain") : NULL;
	ExitProcess(run ? run(GetModuleHandleW(NULL), PathGetArgsA(GetCommandLineA())) : -1);
}
