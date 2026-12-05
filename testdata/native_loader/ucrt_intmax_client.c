#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <wchar.h>

/* ucrtbase.dll's <inttypes.h> conversions strtoimax, strtoumax, wcstoimax and wcstoumax (PPTXCompressor imports strtoumax), for 64-bit
   and 32-bit callers: intmax_t and uintmax_t are 64 bits on both. The whole unsigned range, the signed limits, a negative number read as
   unsigned, bases 0, 8 and 16, where the digits stop, and a text with no number in it, which gives 0 and leaves the end at its start. The
   exit code names the first check that failed; 100 and up names an export ucrtbase.dll does not have. */

typedef long long (__cdecl *to_signed)(const char *, char **, int);
typedef unsigned long long (__cdecl *to_unsigned)(const char *, char **, int);
typedef long long (__cdecl *to_signed_wide)(const wchar_t *, wchar_t **, int);
typedef unsigned long long (__cdecl *to_unsigned_wide)(const wchar_t *, wchar_t **, int);

static const char *const names[] = { "strtoimax", "strtoumax", "wcstoimax", "wcstoumax" };

static HMODULE crt;
static FARPROC find(const char *name) { return GetProcAddress(crt, name); }

int raven_entry(void)
{
	crt = LoadLibraryA("ucrtbase.dll");
	if (!crt)
		return 1;
	for (size_t at = 0; at < sizeof names / sizeof names[0]; ++at)
		if (!find(names[at]))
			return 100 + (int)at;
	to_signed strtoimax = (to_signed)find("strtoimax");
	to_unsigned strtoumax = (to_unsigned)find("strtoumax");
	to_signed_wide wcstoimax = (to_signed_wide)find("wcstoimax");
	to_unsigned_wide wcstoumax = (to_unsigned_wide)find("wcstoumax");
	char *end;
	wchar_t *wide_end;

	/* strtoumax: the largest value, a hexadecimal one after spaces with base 0, octal by base and by prefix, and -1 as the largest. */
	const char *largest = "18446744073709551615";
	if (strtoumax(largest, &end, 10) != 0xffffffffffffffffULL || end != largest + 20)
		return 10;
	const char *hex = "  0x7fffFFFFffffFFFF rest";
	if (strtoumax(hex, &end, 0) != 0x7fffffffffffffffULL || end != hex + 20)
		return 11;
	if (strtoumax("777", NULL, 8) != 511 || strtoumax("0755", NULL, 0) != 493 || strtoumax("ff", NULL, 16) != 255)
		return 12;
	if (strtoumax("-1", NULL, 10) != 0xffffffffffffffffULL)
		return 13;
	const char *none = "xyz";
	if (strtoumax(none, &end, 10) != 0 || end != none)
		return 14;

	/* strtoimax: both limits, past them the limit, and where the digits stop. */
	if (strtoimax("-9223372036854775808", NULL, 10) != (long long)0x8000000000000000ULL ||
		strtoimax("9223372036854775807", NULL, 10) != 0x7fffffffffffffffLL)
		return 20;
	if (strtoimax("9223372036854775808", NULL, 10) != 0x7fffffffffffffffLL || strtoimax("-9223372036854775809", NULL, 10) != (long long)0x8000000000000000ULL)
		return 21;
	const char *mixed = "-42abc";
	if (strtoimax(mixed, &end, 10) != -42 || end != mixed + 3)
		return 22;
	if (strtoimax(none, &end, 10) != 0 || end != none)
		return 23;

	/* The wide forms. */
	const wchar_t *wide_largest = L"18446744073709551615";
	if (wcstoumax(wide_largest, &wide_end, 10) != 0xffffffffffffffffULL || wide_end != wide_largest + 20)
		return 30;
	if (wcstoumax(L"0x10", NULL, 0) != 16)
		return 31;
	const wchar_t *wide_mixed = L" -123 apples";
	if (wcstoimax(wide_mixed, &wide_end, 10) != -123 || wide_end != wide_mixed + 5)
		return 32;
	if (wcstoimax(L"-9223372036854775808", NULL, 10) != (long long)0x8000000000000000ULL)
		return 33;
	const wchar_t *wide_none = L"z";
	if (wcstoumax(wide_none, &wide_end, 10) != 0 || wide_end != wide_none || wcstoimax(wide_none, &wide_end, 10) != 0 || wide_end != wide_none)
		return 34;
	return 0;
}
