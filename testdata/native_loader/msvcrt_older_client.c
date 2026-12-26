/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What only msvcrt.dll and the C runtimes before it have: scans that leave the rest of a line, the checked and the counted forms of
 * formatted output, names that follow the width of the program, and the variables programs read. The status is the line that failed. */
#include <windows.h>
#include <stddef.h>

static HMODULE runtime;
#define CHECK(condition) do { if (!(condition)) ExitProcess(__LINE__); } while (0)
#define FROM(result, name, parameters) \
	result (__cdecl *const name) parameters = (void *)GetProcAddress(runtime, #name); \
	CHECK(name)

/* The compiler's own calls for the structures it clears and copies. */
void *memset(void *to, int value, size_t count)
{
	for (volatile unsigned char *at = to; count--; ++at)
		*at = (unsigned char)value;
	return to;
}

void *memcpy(void *to, const void *from, size_t count)
{
	volatile unsigned char *at = to;
	for (const unsigned char *source = from; count--;)
		*at++ = *source++;
	return to;
}

static BOOL same(const char *a, const char *b) { return !lstrcmpA(a, b); }

static const char *const every[] = {"_HUGE", "_aexit_rtn", "_cprintf", "_cscanf_s_l", "_ctype", "_cwprintf_l", "_environ", "_findfirsti64", "_fprintf_p_l",
	"_fpieee_flt", "_fstat", "_fstati64", "_ftime", "_futime", "_fwscanf_s_l", "_get_environ", "_get_osver", "_get_winmajor", "_heapadd", "_heapset",
	"_heapused", "_invalid_parameter", "_ismbbalnum", "_ismbbkpunct", "_mbctype", "_mbscat", "_mbscpy", "_mbsncoll", "_mkgmtime", "_osplatform", "_osver",
	"_pctype", "_pgmptr", "_pwctype", "_scprintf_p_l", "_scwprintf", "_snprintf_c_l", "_snscanf_s_l", "_snwscanf", "_strcmpi", "_swprintf_c",
	"_utime", "_vcwprintf_l", "_vfwprintf_p_l", "_vscwprintf_p_l", "_vsnwprintf_s_l", "_vsprintf_p", "_vswprintf_c_l", "_wctime", "_wenviron",
	"_wfindnexti64", "_winmajor", "_winver", "_wpgmptr", "_wscanf_s_l", "_wstati64", "_wutime", "__CppXcptFilter", "__CxxDetectRethrow",
	"__CxxQueryExceptionSize", "__crtCompareStringW", "__crtGetStringTypeW", "__crtLCMapStringA", "__get_app_type", "__lc_handle", "__setlc_active",
	"__wargv", "ctime", "difftime", "fprintf_s", "fwprintf_s", "scanf_s", "vprintf_s", "vwprintf", "wscanf"};

static void reading(void)
{
	FROM(void *, tmpfile, (void));
	FROM(int, fputs, (const char *, void *));
	FROM(void, rewind, (void *));
	FROM(int, fgetc, (void *));
	FROM(int, fclose, (void *));
	FROM(int, fscanf, (void *, const char *, ...));
	FROM(int, fwscanf, (void *, const WCHAR *, ...));
	FROM(int, sscanf, (const char *, const char *, ...));
	FROM(int, sscanf_s, (const char *, const char *, ...));
	FROM(int, _snscanf, (const char *, size_t, const char *, ...));
	FROM(int, swscanf, (const WCHAR *, const WCHAR *, ...));
	FROM(int, _fileno, (void *));
	FROM(int, _setmode, (int, int));
	void *const file = tmpfile();
	int a = 0, b = 0, count = 0;
	unsigned hexadecimal = 0;
	long long wide = 0;
	double number = 0;
	char word[8] = "", letters[4] = "";
	WCHAR text[8];
	CHECK(file && fputs("10 20 thirty\n\n\n  0x40;last 5.5e1x", file) >= 0);
	rewind(file);
	/* A binary stream would give wide scans two bytes at a time. */
	CHECK(_setmode(_fileno(file), 0x4000) == 0x8000);
	/* Each scan goes on where the one before it stopped, on the same line and over blank ones. */
	CHECK(fscanf(file, "%d", &a) == 1 && a == 10);
	CHECK(fscanf(file, "%d %3s", &b, word) == 2 && b == 20 && same(word, "thi"));
	CHECK(fscanf(file, "%7s%x", word, &hexadecimal) == 2 && same(word, "rty") && hexadecimal == 0x40);
	CHECK(fgetc(file) == ';' && fwscanf(file, L"%7s", text) == 1 && !lstrcmpW(text, L"last"));
	CHECK(fscanf(file, "%lf", &number) == 1 && number == 55 && fgetc(file) == 'x' && fscanf(file, "%d", &a) == -1);
	fclose(file);
	CHECK(sscanf("ab12-7 end", "%[a-z]%2d%d%n", word, &a, &b, &count) == 3 && same(word, "ab") && a == 12 && b == -7 && count == 6);
	CHECK(sscanf("300 9000000000 12", "%hhd %I64d %*d", word, &wide) == 2 && word[0] == 44 && wide == 9000000000LL);
	CHECK(sscanf("x", "%d", &a) == 0 && sscanf("", "%d", &a) == -1 && sscanf("5%", "%d%%", &a) == 1);
	CHECK(sscanf_s("abcdef", "%s", letters, 4u) == 0 && !letters[0] && sscanf_s("abc", "%s", letters, 4u) == 1 && same(letters, "abc"));
	CHECK(_snscanf("12345", 3, "%d", &a) == 1 && a == 123);
	CHECK(swscanf(L"nine 9", L"%hs%d", word, &a) == 2 && same(word, "nine") && a == 9);
}

static void writing(void)
{
	FROM(int, sprintf_s, (char *, size_t, const char *, ...));
	FROM(int, _snprintf_c, (char *, size_t, const char *, ...));
	FROM(int, _snprintf_s, (char *, size_t, size_t, const char *, ...));
	FROM(int, _sprintf_p, (char *, size_t, const char *, ...));
	FROM(int, _scprintf, (const char *, ...));
	FROM(int, _scwprintf_l, (const WCHAR *, void *, ...));
	FROM(int, _swprintf, (WCHAR *, const WCHAR *, ...));
	char text[16];
	WCHAR wide[16];
	CHECK(sprintf_s(text, sizeof text, "%d-%s", 7, "x") == 3 && same(text, "7-x"));
	CHECK(_snprintf_c(text, 4, "%s", "abcdef") == -1 && same(text, "abc"));
	CHECK(_snprintf_s(text, sizeof text, 2, "%s", "abcdef") == -1 && same(text, "ab"));
	CHECK(_sprintf_p(text, sizeof text, "%2$s %1$s", "world", "hello") == 11 && same(text, "hello world"));
	CHECK(_scprintf("%05d", 3) == 5 && _scwprintf_l(L"%s", NULL, L"four") == 4);
	CHECK(_swprintf(wide, L"%s%d", L"n", 5) == 2 && !lstrcmpW(wide, L"n5"));
}

static void widths(void)
{
	struct moment { int second, minute, hour, day, month, year, weekday, yearday, summer; };
	typedef LONG_PTR moment_number;
	struct {
		unsigned attributes;
		moment_number created, accessed, written;
		unsigned long size;
		char name[260];
	} found;
	FROM(moment_number, time, (moment_number *));
	FROM(struct moment *, localtime, (const moment_number *));
	FROM(moment_number, mktime, (struct moment *));
	FROM(double, difftime, (moment_number, moment_number));
	FROM(intptr_t, _findfirst, (const char *, void *));
	FROM(int, _findnext, (intptr_t, void *));
	FROM(int, _findclose, (intptr_t));
	const moment_number now = time(NULL);
	struct moment fields;
	CHECK(localtime(&now));
	fields = *localtime(&now);
	CHECK(fields.year > 120 && mktime(&fields) == now && difftime(now, now - 60) == 60);
	const intptr_t search = _findfirst("C:\\Windows\\System32\\*.dll", &found);
	CHECK(search != -1 && lstrlenA(found.name) > 4 && same(found.name + lstrlenA(found.name) - 4, ".dll") && found.written > 0);
	_findnext(search, &found);
	CHECK(!_findclose(search));
}

static void variables(void)
{
	char ***const environment = (void *)GetProcAddress(runtime, "_environ");
	const unsigned short **const classes = (void *)GetProcAddress(runtime, "_pctype");
	const unsigned *const major = (void *)GetProcAddress(runtime, "_winmajor"), *const version = (void *)GetProcAddress(runtime, "_winver");
	char **const program = (void *)GetProcAddress(runtime, "_pgmptr");
	const double *const huge = (void *)GetProcAddress(runtime, "_HUGE");
	CHECK(*environment && **environment && ((*classes)['a'] & 2) && !((*classes)['1'] & 0x100));
	CHECK(*major == LOBYTE(GetVersion()) && *version >> 8 == *major && *program && lstrlenA(*program) > 4 && *huge > 1e300);
}

#ifdef __i386__
static void oldest(void)
{
	static const char *const names[] = {"crtdll.dll", "msvcrt20.dll", "msvcrt40.dll"};
	int count = 0;
	char **words = NULL, **environment = NULL;
	for (int at = 0; at < 3; ++at) {
		runtime = LoadLibraryA(names[at]);
		CHECK(runtime && GetProcAddress(runtime, "printf") && GetProcAddress(runtime, "_except_handler2"));
	}
	runtime = LoadLibraryA("crtdll.dll");
	FROM(void, __GetMainArgs, (int *, char ***, char ***, int));
	FROM(char *, _strinc, (const char *));
	int *const told = (void *)GetProcAddress(runtime, "__argc_dll");
	__GetMainArgs(&count, &words, &environment, 0);
	CHECK(count >= 1 && words && words[0] && environment && told && *told == count && *_strinc("ab") == 'b');
}
#endif

void raven_entry(void)
{
	runtime = LoadLibraryW(L"msvcrt.dll");
	CHECK(runtime);
	for (unsigned at = 0; at < sizeof every / sizeof *every; ++at)
		if (!GetProcAddress(runtime, every[at])) {
			DWORD written;
			WriteFile(GetStdHandle(STD_ERROR_HANDLE), every[at], (DWORD)lstrlenA(every[at]), &written, NULL);
			ExitProcess(1);
		}
	reading();
	writing();
	widths();
	variables();
#ifdef __i386__
	oldest();
#endif
	ExitProcess(0);
}
