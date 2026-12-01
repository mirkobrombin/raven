#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdarg.h>

/* The msvcrt.dll entry points the games of Windows 7 import (Mahjong, Purble Place): the secure wide formats, the length of a wide
   format, the C++ forms of _set_new_mode and _set_new_handler and, for 32-bit programs, _ftol2 and _ftol2_sse. Each is resolved by
   name and answers as msvcrt does. XInputGetState of XINPUT9_1_0.dll, which they also import, finds no controller. The exit code
   names the first check that failed; 100 and up names an export msvcrt.dll does not have. */

#ifdef _WIN64
#define NEW_HANDLER "?_set_new_handler@@YAP6AH_K@ZP6AH_K@Z@Z"
#else
#define NEW_HANDLER "?_set_new_handler@@YAP6AHI@ZP6AHI@Z@Z"
#endif

static const char *const names[] = {
	"_vsnwprintf_s", "_snwprintf_s", "swprintf_s", "_vscwprintf", "?_set_new_mode@@YAHH@Z", NEW_HANDLER,
#ifndef _WIN64
	"_ftol2", "_ftol2_sse",
#endif
};

static HMODULE crt;
static FARPROC find(const char *name) { return GetProcAddress(crt, name); }
static int same(const wchar_t *a, const wchar_t *b) { return lstrcmpW(a, b) == 0; }

static int length(const wchar_t *text, ...)
{
	int (__cdecl *measure)(const wchar_t *, va_list) = (void *)find("_vscwprintf");
	va_list arguments;
	va_start(arguments, text);
	const int result = measure(text, arguments);
	va_end(arguments);
	return result;
}

static int formats(void)
{
	int (__cdecl *bounded)(wchar_t *, size_t, size_t, const wchar_t *, ...) = (void *)find("_snwprintf_s");
	int (__cdecl *sized)(wchar_t *, size_t, const wchar_t *, ...) = (void *)find("swprintf_s");
	wchar_t text[8];
	/* %s in msvcrt's wide functions is a wide string. */
	if (bounded(text, 8, (size_t)-1, L"%s-%d", L"ab", 7) != 4 || !same(text, L"ab-7"))
		return 1;
	/* _TRUNCATE keeps what fits and answers -1. */
	if (bounded(text, 4, (size_t)-1, L"%d", 123456) != -1 || !same(text, L"123"))
		return 2;
	/* A count shorter than the buffer stops there. */
	if (bounded(text, 8, 2, L"%s", L"abcd") != -1 || !same(text, L"ab"))
		return 3;
	if (sized(text, 8, L"%d%s", 42, L"x") != 3 || !same(text, L"42x"))
		return 4;
	if (length(L"%d-%s", 12345, L"abc") != 9)
		return 5;
	return 0;
}

static int __cdecl refuse(size_t size) { return 0; }

static int allocation(void)
{
	int (__cdecl *mode)(int) = (void *)find("?_set_new_mode@@YAHH@Z");
	typedef int (__cdecl *handler)(size_t);
	handler (__cdecl *set_handler)(handler) = (void *)find(NEW_HANDLER);
	/* Each answers the setting it replaces. */
	mode(1);
	if (mode(0) != 1)
		return 10;
	set_handler(refuse);
	if (set_handler(NULL) != refuse)
		return 11;
	return 0;
}

#ifndef _WIN64
/* _ftol2 and _ftol2_sse take the value on the floating point stack and leave it truncated towards zero in edx:eax. */
static long long truncate(const char *name, double value)
{
	long long result;
	void *function = (void *)find(name);
	__asm__ volatile("fldl %1\n\tcall *%2" : "=A"(result) : "m"(value), "r"(function) : "ecx", "memory", "st");
	return result;
}

static int conversions(void)
{
	if (truncate("_ftol2", 2.75) != 2 || truncate("_ftol2", -2.75) != -2 || truncate("_ftol2", 5e9) != 5000000000LL)
		return 20;
	if (truncate("_ftol2_sse", 7.9) != 7 || truncate("_ftol2_sse", -7.9) != -7)
		return 21;
	return 0;
}
#endif

/* No controller is connected: the four player slots answer ERROR_DEVICE_NOT_CONNECTED, and a fifth is a bad argument. */
static int controllers(void)
{
	HMODULE xinput = LoadLibraryA("XINPUT9_1_0.dll");
	if (!xinput)
		return 30;
	DWORD (WINAPI *state)(DWORD, void *) = (void *)GetProcAddress(xinput, "XInputGetState");
	unsigned char buffer[16];
	if (!state || state(0, buffer) != ERROR_DEVICE_NOT_CONNECTED || state(3, buffer) != ERROR_DEVICE_NOT_CONNECTED)
		return 31;
	if (state(4, buffer) != ERROR_BAD_ARGUMENTS)
		return 32;
	return 0;
}

int raven_entry(void)
{
	crt = LoadLibraryA("msvcrt.dll");
	if (!crt)
		return 99;
	for (size_t at = 0; at < sizeof names / sizeof names[0]; ++at)
		if (!find(names[at]))
			return 100 + (int)at;
	int result = formats();
	if (!result)
		result = allocation();
#ifndef _WIN64
	if (!result)
		result = conversions();
#endif
	if (!result)
		result = controllers();
	return result;
}
