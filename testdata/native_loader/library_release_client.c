/* Libraries leave the process when nothing uses them any more: a program loads and frees two, of which one imports the other. Each writes
 * down in an environment variable when it starts (its letter) and when it is told to leave (the small one). The exit code of the program is
 * the line of the first check that failed. */
#include <windows.h>

#if defined(LOWER) || defined(UPPER)

static void note(char letter)
{
	char all[64] = "";
	DWORD length = GetEnvironmentVariableA("RELEASED", all, sizeof all - 2);
	all[length] = letter;
	all[length + 1] = 0;
	SetEnvironmentVariableA("RELEASED", all);
}

#ifdef LOWER
__declspec(dllexport) int lower_value(void) { return 42; }
#define LETTER 'L'
#else
__declspec(dllimport) int lower_value(void);
__declspec(dllexport) int upper_value(void) { return lower_value() + 1; }
#define LETTER 'U'
#endif

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved)
{
	if (reason == DLL_PROCESS_ATTACH)
		note(LETTER);
	else if (reason == DLL_PROCESS_DETACH)
		note(LETTER | 32);
	return TRUE;
}

#else

#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)

/* What was written down since the last time. */
static BOOL noted(const char *wanted)
{
	char all[64] = "";
	GetEnvironmentVariableA("RELEASED", all, sizeof all);
	SetEnvironmentVariableA("RELEASED", "");
	return !lstrcmpA(all, wanted);
}

static int run(void)
{
	HMODULE upper, lower, again;
	int (*value)(void);
	CHECK((upper = LoadLibraryW(L"release-upper.dll")) && noted("LU") && (lower = GetModuleHandleW(L"release-lower.dll")));
	CHECK((value = (int (*)(void))(void *)GetProcAddress(upper, "upper_value")) && value() == 43);
	/* The last user takes along what only it needed, and tells it later. */
	CHECK(FreeLibrary(upper) && noted("ul") && !GetModuleHandleW(L"release-upper.dll") && !GetModuleHandleW(L"release-lower.dll"));
	/* It starts afresh. */
	CHECK((upper = LoadLibraryW(L"release-upper.dll")) && noted("LU"));
	/* A library that another brought is held by who asks for it too. */
	CHECK((lower = LoadLibraryW(L"release-lower.dll")) && noted(""));
	CHECK(FreeLibrary(upper) && noted("u") && !GetModuleHandleW(L"release-upper.dll") && GetModuleHandleW(L"release-lower.dll") == lower);
	CHECK((value = (int (*)(void))(void *)GetProcAddress(lower, "lower_value")) && value() == 42);
	CHECK(FreeLibrary(lower) && noted("l") && !GetModuleHandleW(L"release-lower.dll"));
	/* Two references, one of them by GetModuleHandleEx, and one that does not count. */
	CHECK((lower = LoadLibraryW(L"release-lower.dll")) && GetModuleHandleExW(0, L"release-lower.dll", &again) && again == lower);
	CHECK(GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, L"release-lower.dll", &again) && again == lower);
	CHECK(noted("L") && FreeLibrary(lower) && noted("") && FreeLibrary(lower) && noted("l") && !GetModuleHandleW(L"release-lower.dll"));
	/* One that stays until the process ends. */
	CHECK((lower = LoadLibraryW(L"release-lower.dll")) && GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN, L"release-lower.dll", &again));
	CHECK(FreeLibrary(lower) && noted("L") && GetModuleHandleW(L"release-lower.dll") == lower);
	return 0;
}

int raven_entry(void)
{
	const int result = run();
	ExitProcess(result);
}

#endif
