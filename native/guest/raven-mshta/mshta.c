/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven mshta component: the program that runs an HTML application; all of it is in mshtml.dll. */
#include <windows.h>
#include <shlwapi.h>

typedef DWORD (WINAPI *run_application)(HINSTANCE instance, HINSTANCE before, LPSTR line, int show);

void WINAPI start(void)
{
	STARTUPINFOA about = {sizeof about};
	const HMODULE pages = LoadLibraryW(L"mshtml.dll");
	const run_application run = pages ? (run_application)(void *)GetProcAddress(pages, "RunHTMLApplication") : NULL;
	GetStartupInfoA(&about);
	ExitProcess(run ? run(GetModuleHandleW(NULL), NULL, PathGetArgsA(GetCommandLineA()), about.dwFlags & STARTF_USESHOWWINDOW ? about.wShowWindow : SW_SHOWNORMAL) : 1);
}
