/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * A program, and with LIBRARY a library it loads, that import a function no system library has. Both start; calling the function raises
 * an exception that names it. The exit status is the line that failed. */
#include <windows.h>

__declspec(dllimport) int RavenNeverThere(void);

#ifdef LIBRARY
__declspec(dllexport) int raven_probe(void)
{
	return RavenNeverThere();
}
#else
#define CHECK(condition) do { if (!(condition)) ExitProcess(__LINE__); } while (0)

static const char *library;

static LONG WINAPI caught(EXCEPTION_POINTERS *exception)
{
	const EXCEPTION_RECORD *const record = exception->ExceptionRecord;
	if (record->ExceptionCode != 0x80000100)
		return EXCEPTION_CONTINUE_SEARCH;
	CHECK(record->ExceptionFlags & EXCEPTION_NONCONTINUABLE);
	CHECK(record->NumberParameters == 2 && !lstrcmpiA((const char *)record->ExceptionInformation[0], library));
	CHECK(!lstrcmpA((const char *)record->ExceptionInformation[1], "RavenNeverThere"));
	ExitThread(7);
	return EXCEPTION_CONTINUE_SEARCH;
}

static DWORD WINAPI call(void *function)
{
	((int (*)(void))function)();
	return 0;
}

static void raises(const char *from, void *function)
{
	DWORD status = 0;
	HANDLE thread;
	library = from;
	thread = CreateThread(NULL, 0, call, function, 0, NULL);
	CHECK(thread);
	CHECK(!WaitForSingleObject(thread, 10000));
	CHECK(GetExitCodeThread(thread, &status) && status == 7);
	CloseHandle(thread);
}

static int own_import(void)
{
	return RavenNeverThere();
}

int raven_entry(void)
{
	HMODULE loaded;
	CHECK(AddVectoredExceptionHandler(1, caught));
	CHECK(GetModuleHandleA("version.dll") && !GetProcAddress(GetModuleHandleA("version.dll"), "RavenNeverThere"));
	raises("version.dll", own_import);
	loaded = LoadLibraryA(ABSENT_LIBRARY);
	CHECK(loaded);
	raises("cabinet.dll", GetProcAddress(loaded, "raven_probe"));
	CHECK(FreeLibrary(loaded));
	ExitProcess(0);
}
#endif
