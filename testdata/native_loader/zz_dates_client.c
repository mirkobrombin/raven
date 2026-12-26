#include "measured_lines.h"

struct calendar { int second, minute, hour, day, month, year, weekday, yearday, summer; };

static void __cdecl allowed(const WCHAR *a, const WCHAR *b, const WCHAR *c, unsigned d, uintptr_t e) { }

void raven_entry(void)
{
	static const char *const names[] = {"ucrtbase.dll", "msvcrt.dll"};
	for (int at = 0; at < 2; ++at) {
		const HMODULE library = LoadLibraryA(names[at]);
		char *(__cdecl *text_of)(const struct calendar *) = (void *)GetProcAddress(library, "asctime");
		char *(__cdecl *text64)(const long long *) = (void *)GetProcAddress(library, "_ctime64");
		int (__cdecl *get_dos)(unsigned long *) = (void *)GetProcAddress(library, "_get_doserrno");
		int (__cdecl *get_error)(int *) = (void *)GetProcAddress(library, "_get_errno");
		int *(__cdecl *error)(void) = (void *)GetProcAddress(library, "_errno");
		int (__cdecl *utc32_s)(struct calendar *, const long *) = (void *)GetProcAddress(library, "_gmtime32_s");
		int (__cdecl *local32_s)(struct calendar *, const long *) = (void *)GetProcAddress(library, "_localtime32_s");
		int (__cdecl *utc64_s)(struct calendar *, const long long *) = (void *)GetProcAddress(library, "_gmtime64_s");
		struct calendar *(__cdecl *utc32)(const long *) = (void *)GetProcAddress(library, "_gmtime32");
		struct calendar *(__cdecl *utc64)(const long long *) = (void *)GetProcAddress(library, "_gmtime64");
		void *(__cdecl *allow)(void *) = (void *)GetProcAddress(library, "_set_invalid_parameter_handler");
		if (allow) allow(allowed);
		const struct calendar day = {0, 30, 12, 1, 0, 100, 6, 0, 0};
		const long long moment = 946728000;
		note("%s\n", names[at]);
		const char *text = text_of(&day);
		note("asctime %s", text ? text : "null\n");
		text = text64(&moment);
		note("ctime %s", text ? text : "null\n");
		*error() = 123;
		if (get_dos) { const int told = get_dos(NULL); note("doserrno %d errno %d\n", told, *error()); }
		*error() = 123;
		if (get_error) { const int told = get_error(NULL); note("errno %d errno %d\n", told, *error()); }
		static const long moments[] = {-1, -43199, -43200, -43201, -86400, (long)0x80000000, 0, 0x7fffffff};
		for (int i = 0; i < 8; ++i) {
			struct calendar out = {7, 7, 7, 7, 7, 7, 7, 7, 7};
			const long long wide = moments[i];
			*error() = 123;
			if (utc32_s) { const int told = utc32_s(&out, &moments[i]); note("utc32_s %d: %d %d y%d d%d h%d w%d\n", moments[i], told, *error(), out.year, out.day, out.hour, out.weekday); }
			*error() = 123;
			if (utc64_s) { const int told = utc64_s(&out, &wide); note("utc64_s %d: %d %d y%d d%d h%d w%d\n", moments[i], told, *error(), out.year, out.day, out.hour, out.weekday); }
			*error() = 123;
			if (local32_s) { const int told = local32_s(&out, &moments[i]); note("local32_s %d: %d %d y%d\n", moments[i], told, *error(), out.year); }
			if (utc32) note("utc32 %d\n", utc32(&moments[i]) != NULL);
			if (utc64) note("utc64 %d\n", utc64(&wide) != NULL);
		}
	}
	measured_end();
}
