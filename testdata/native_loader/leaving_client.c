/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What libraries hear at the end of their process: one the program imports, one it loads, and one it loads and frees; with another thread still
 * running but when the program returns. ENDING is 0 to return, 1 to exit and 2 to terminate. */
#include <windows.h>

__declspec(dllimport) extern int library_number;

static void say(const char *text)
{
	DWORD done;
	WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), text, lstrlenA(text), &done, NULL);
}

#if ENDING
static DWORD WINAPI wait_long(void *argument)
{
	(void)argument;
	Sleep(INFINITE);
	return 0;
}
#endif

int raven_entry(void)
{
	if (library_number != 1)
		return 1;
#if ENDING
	CloseHandle(CreateThread(NULL, 0, wait_long, NULL, 0, NULL));
	Sleep(20);
#endif
	const HMODULE freed = LoadLibraryA("leaving3.dll");
	if (!LoadLibraryA("leaving2.dll") || !freed)
		return 2;
	FreeLibrary(freed);
	say("the program ends\n");
#if ENDING == 1
	ExitProcess(0);
#elif ENDING == 2
	TerminateProcess(GetCurrentProcess(), 0);
#endif
	return 0;
}
