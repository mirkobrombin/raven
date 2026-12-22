/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The less common functions of the C runtime: multibyte strings under the Japanese code page, the floating point control and status words,
 * the rest of the math, text and memory functions, programs started with their arguments in the call, files found and measured with 32-bit
 * times, type names, dynamic_cast and the filter that turns exceptions into signals. The exit code is the line of the check that failed. */
#include <windows.h>

#define CHECK(condition) do { if (!(condition)) ExitProcess(__LINE__); } while (0)
/* Every name comes from the export table, as in the programs that import it. */
#define FROM(type, name, parameters) type (__cdecl *const name) parameters = (type (__cdecl *) parameters)take(#name)

static HMODULE runtime;

/* The compiler's own calls for the structures it clears. */
void *memset(void *to, int value, size_t count)
{
	for (volatile unsigned char *at = to; count--; ++at)
		*at = (unsigned char)value;
	return to;
}

static FARPROC take(const char *name)
{
	const FARPROC found = GetProcAddress(runtime, name);
	if (!found) {
		OutputDebugStringA(name);
		ExitProcess(2);
	}
	return found;
}

static int same(const void *a, const char *b) { return !lstrcmpA((const char *)a, b); }
static int same_wide(const wchar_t *a, const wchar_t *b) { return !lstrcmpW(a, b); }
static int close_to(double value, double expected)
{
	const double off = value - expected, size = expected < 0 ? -expected : expected;
	return (off < 0 ? -off : off) <= 1e-12 * (size + 1e-3);
}

static void multibyte(void)
{
	typedef unsigned char byte;
	FROM(int, _setmbcp, (int));
	FROM(int, _getmbcp, (void));
	FROM(size_t, _mbslen, (const byte *));
	FROM(size_t, _mbsnccnt, (const byte *, size_t));
	FROM(size_t, _mbsnbcnt, (const byte *, size_t));
	FROM(unsigned, _mbcjistojms, (unsigned));
	FROM(unsigned, _mbcjmstojis, (unsigned));
	FROM(unsigned, _mbctohira, (unsigned));
	FROM(unsigned, _mbctokata, (unsigned));
	FROM(unsigned, _mbbtombc, (unsigned));
	FROM(unsigned, _mbctombb, (unsigned));
	FROM(int, _ismbchira, (unsigned));
	FROM(int, _ismbckata, (unsigned));
	FROM(int, _ismbclegal, (unsigned));
	FROM(int, _mbsbtype, (const byte *, size_t));
	FROM(byte *, _mbsncpy, (byte *, const byte *, size_t));
	FROM(byte *, _mbsnbcat, (byte *, const byte *, size_t));
	FROM(int, _mbscpy_s, (byte *, size_t, const byte *));
	FROM(int, _mbsnbcpy_s, (byte *, size_t, const byte *, size_t));
	FROM(int, _mbsncmp, (const byte *, const byte *, size_t));
	FROM(int, _mbsnicmp, (const byte *, const byte *, size_t));
	FROM(byte *, _mbsset, (byte *, unsigned));
	FROM(byte *, _mbstok, (byte *, const byte *));
	FROM(size_t, _o__mbslen, (const byte *));
	/* The letter a, hiragana a, katakana i, and the letter b. */
	static const byte text[] = {'a', 0x82, 0xa0, 0x83, 0x43, 'b', 0};
	byte out[16];
	const int before = _getmbcp();
	CHECK(!_setmbcp(932));
	CHECK(_mbslen(text) == 4 && _o__mbslen(text) == 4);
	CHECK(_mbsnccnt(text, 5) == 3 && _mbsnccnt(text, 4) == 2 && _mbsnbcnt(text, 3) == 5);
	CHECK(_mbcjistojms(0x2422) == 0x82a0 && _mbcjmstojis(0x82a0) == 0x2422 && _mbcjistojms(0x3021) == 0x889f && _mbcjmstojis(0x889f) == 0x3021);
	CHECK(_mbctohira(0x8341) == 0x82a0 && _mbctokata(0x82a0) == 0x8341 && _mbctokata(0x82f1) == 0x8393 && _mbctohira(0x8393) == 0x82f1);
	CHECK(_mbbtombc('A') == 0x8260 && _mbctombb(0x8260) == 'A' && _mbbtombc(0xb1) == 0x8341 && _mbctombb(0x8341) == 0xb1);
	CHECK(_ismbchira(0x82a0) && !_ismbchira(0x8341) && _ismbckata(0x8341) && _ismbclegal(0x82a0) && !_ismbclegal(0x8230));
	CHECK(_mbsbtype(text, 0) == 0 && _mbsbtype(text, 1) == 1 && _mbsbtype(text, 2) == 2 && _mbsbtype(text, 9) == -1);
	FillMemory(out, sizeof out, '#');
	CHECK(_mbsncpy(out, text, 2) == out && out[2] == 0xa0 && out[3] == '#');
	out[3] = 0;
	CHECK(_mbsnbcat(out, text + 3, 1) == out && out[3] == 0);
	CHECK(_mbsnbcat(out, text + 3, 2) == out && out[4] == 0x43 && !out[5]);
	CHECK(_mbscpy_s(out, 6, text) == 34 && !out[0] && !_mbscpy_s(out, 7, text) && out[5] == 'b');
	CHECK(_mbsnbcpy_s(out, 3, text, (size_t)-1) == 80 && out[0] == 'a' && !out[1]);
	CHECK(_mbsncmp(text, (const byte *)"a\x82\xa0z", 2) == 0 && _mbsncmp(text, (const byte *)"a\x82\xa0z", 3) > 0 && !_mbsnicmp(text, (const byte *)"A\x82\xa0", 2));
	lstrcpyA((char *)out, "12345");
	_mbsset(out, 0x82a0);
	CHECK(out[0] == 0x82 && out[3] == 0xa0 && out[4] == ' ' && !out[5]);
	lstrcpyA((char *)out, "a,b");
	CHECK(same(_mbstok(out, (const byte *)","), "a") && same(_mbstok(NULL, (const byte *)","), "b") && !_mbstok(NULL, (const byte *)","));
	_setmbcp(before);
}

static void floating_point(void)
{
	typedef struct { unsigned control, status; } environment;
	FROM(unsigned, _controlfp, (unsigned, unsigned));
	FROM(int, _controlfp_s, (unsigned *, unsigned, unsigned));
	FROM(unsigned, _statusfp, (void));
	FROM(unsigned, _clearfp, (void));
	FROM(int, fegetenv, (environment *));
	FROM(int, fesetenv, (const environment *));
	FROM(int, feholdexcept, (environment *));
	FROM(int, fetestexcept, (int));
	FROM(double, rint, (double));
	FROM(double, _j0, (double));
	FROM(double, _j1, (double));
	FROM(double, _jn, (int, double));
	FROM(double, _y0, (double));
	FROM(double, _y1, (double));
	FROM(double, _yn, (int, double));
	FROM(double, remquo, (double, double, int *));
	FROM(double, fdim, (double, double));
	FROM(float, erff, (float));
	FROM(int, _fpclassf, (float));
	FROM(double, _chgsign, (double));
	FROM(double, logbl, (double));
	FROM(int, _atodbl, (double *, char *));
	FROM(char *, _gcvt, (double, int, char *));
	volatile double one = 1, zero = 0, half = 2.5;
	double number;
	environment saved;
	unsigned now;
	int quotient;
	char digits[32];
	const unsigned first = _controlfp(0, 0);
	/* Every exception is masked and numbers round to the nearest when a program starts. */
	CHECK((first & 0x31f) == 0x1f);
	CHECK((_controlfp(0x100, 0x300) & 0x300) == 0x100 && rint(-half) == -3 && rint(half) == 2);
	CHECK((_controlfp(0x200, 0x300) & 0x300) == 0x200 && rint(half) == 3);
	CHECK(!_controlfp_s(&now, 0, 0x300) && (now & 0x300) == 0 && rint(half) == 2);
	CHECK(_controlfp_s(&now, 0x80, 0x80) == 22);
	_clearfp();
	CHECK(!(_statusfp() & 8));
	one /= zero;
	CHECK(one > 1 && (_statusfp() & 8) && fetestexcept(8) == 8);
	CHECK(!fegetenv(&saved) && (_clearfp() & 8) && !(_statusfp() & 8));
	CHECK(!fesetenv(&saved) && (_statusfp() & 8));
	CHECK(!feholdexcept(&saved) && !fetestexcept(0x1f));
	_clearfp();
	CHECK(close_to(_j0(1), 0.7651976865579665) && close_to(_j1(1), 0.4400505857449336) && close_to(_j0(30), -0.08636798358104025));
	CHECK(close_to(_jn(2, 3), 0.4860912605858911) && close_to(_jn(5, 2.5), 0.019501625134503212) && close_to(_jn(7, 40), -0.10802343173577943));
	CHECK(close_to(_y0(1), 0.08825696421567698) && close_to(_y1(1), -0.7812128213002887));
	CHECK(close_to(_yn(2, 3), -0.1604003934849238) && close_to(_yn(5, 2.5), -3.830176000740752) && close_to(_y0(30), -0.11729573168666402));
	CHECK(_j0(0) == 1 && _j1(0) == 0 && _j1(-1) == -_j1(1) && _y0(0) < -1e300);
	CHECK(remquo(29, 3, &quotient) == -1 && (quotient & 7) == 2 && remquo(-7, 2, &quotient) == 1 && quotient == -4);
	CHECK(fdim(3, 1) == 2 && fdim(1, 3) == 0 && close_to(erff(0.5f), 0.5204998850822449) && _fpclassf(1e-40f) == 0x80 && _fpclassf(-1) == 8);
	CHECK(_chgsign(2) == -2 && logbl(10) == 3);
	CHECK(!_atodbl(&number, "12.5") && number == 12.5 && _atodbl(&number, "1e999") == 3);
	CHECK(same(_gcvt(3.25, 6, digits), "3.25"));
}

static int __cdecl by_value(const void *a, const void *b) { return *(const int *)a - *(const int *)b; }

static int __cdecl print(char *out, const char *format, ...)
{
	FROM(int, __stdio_common_vsprintf, (unsigned long long, char *, size_t, const char *, void *, va_list));
	va_list arguments;
	va_start(arguments, format);
	const int length = __stdio_common_vsprintf(0, out, 64, format, NULL, arguments);
	va_end(arguments);
	return length;
}

static void text(void)
{
	typedef struct { long long quotient, remainder; } division;
	FROM(char *, _strnset, (char *, int, size_t));
	FROM(int, _wcsset_s, (wchar_t *, size_t, wchar_t));
	FROM(char *, _strerror, (const char *));
	FROM(wchar_t *, _wcserror, (int));
	FROM(wchar_t *, __wcserror, (const wchar_t *));
	FROM(char *, strerror, (int));
	FROM(int, _set_errno, (int));
	FROM(void, _makepath, (char *, const char *, const char *, const char *, const char *));
	unsigned (__cdecl *const rotate)(unsigned, int) = (unsigned (__cdecl *)(unsigned, int))take("_rotl");
	unsigned long long (__cdecl *const rotate_wide)(unsigned long long, int) = (unsigned long long (__cdecl *)(unsigned long long, int))take("_rotr64");
	FROM(unsigned long, _byteswap_ulong, (unsigned long));
	FROM(division, lldiv, (long long, long long));
	FROM(division, imaxdiv, (long long, long long));
	FROM(size_t, wcsrtombs, (char *, const wchar_t **, size_t, void *));
	FROM(int, wctob, (unsigned short));
	FROM(unsigned short, wctrans, (const char *));
	FROM(unsigned short, towctrans, (unsigned short, unsigned short));
	FROM(void *, _lsearch, (const void *, void *, unsigned *, unsigned, int (__cdecl *)(const void *, const void *)));
	FROM(void *, _aligned_malloc, (size_t, size_t));
	FROM(void *, _aligned_recalloc, (void *, size_t, size_t, size_t));
	FROM(void, _aligned_free, (void *));
	FROM(int, _atoi_l, (const char *, void *));
	FROM(int, _set_printf_count_output, (int));
	char line[64], *block;
	wchar_t wide[8] = L"abc";
	const wchar_t *from = L"xyz";
	int table[4] = {3, 5}, key = 7;
	unsigned count = 2;
	const unsigned short *classes = (const unsigned short *)take("_wctype");
	lstrcpyA(line, "abcdef");
	CHECK(same(_strnset(line, 'x', 2), "xxcdef") && !_wcsset_s(wide, 8, L'q') && same_wide(wide, L"qqq"));
	_set_errno(2);
	lstrcpyA(line, "open: ");
	lstrcatA(line, strerror(2));
	lstrcatA(line, "\n");
	CHECK(same(_strerror("open"), line) && same(_strerror(NULL), line + 6) && lstrlenW(_wcserror(2)) == lstrlenA(strerror(2)));
	CHECK(lstrlenW(__wcserror(L"open")) == lstrlenA(line));
	_makepath(line, "c", "\\one", "two", "txt");
	CHECK(same(line, "c:\\one\\two.txt"));
	CHECK(rotate(0x80000001u, 1) == 3 && rotate_wide(1, 1) == 0x8000000000000000ull && _byteswap_ulong(0x01020304) == 0x04030201);
	CHECK(lldiv(-7, 2).quotient == -3 && lldiv(-7, 2).remainder == -1 && imaxdiv(1ll << 40, 1 << 20).quotient == 1 << 20);
	CHECK(wcsrtombs(NULL, &from, 0, NULL) == 3 && from && wcsrtombs(line, &from, sizeof line, NULL) == 3 && !from && same(line, "xyz"));
	CHECK(wctob('a') == 'a' && wctob(0x4e2d) == -1 && towctrans('a', wctrans("toupper")) == 'A' && towctrans('A', wctrans("tolower")) == 'a');
	CHECK(_lsearch(&key, table, &count, sizeof key, by_value) == &table[2] && count == 3 && table[2] == 7);
	CHECK(_lsearch(&key, table, &count, sizeof key, by_value) == &table[2] && count == 3);
	block = _aligned_malloc(16, 64);
	CHECK(block && !((ULONG_PTR)block & 63));
	FillMemory(block, 16, 9);
	block = _aligned_recalloc(block, 40, 4, 64);
	CHECK(block && !((ULONG_PTR)block & 63) && block[15] == 9 && !block[159]);
	_aligned_free(block);
	CHECK(_atoi_l("41", NULL) == 41 && classes[1 + 'a'] == 0x182 && classes[1 + ' '] == 0x48);
	CHECK(!_set_printf_count_output(1) && print(line, "ab%n%d", &key, 5) == 3 && key == 2 && same(line, "ab5"));
	CHECK(_set_printf_count_output(0) == 1);
}

static void files_and_programs(void)
{
	typedef struct { unsigned attributes; long created, accessed, written; unsigned long size; char name[260]; } found_file;
	typedef struct { unsigned device; unsigned short node, mode; short links, user, group; unsigned special; long size, accessed, written, changed; } file_status;
	FROM(intptr_t, _findfirst32, (const char *, found_file *));
	FROM(int, _findnext32, (intptr_t, found_file *));
	FROM(int, _findclose, (intptr_t));
	FROM(int, _stat32, (const char *, file_status *));
	FROM(int, _wcreat, (const wchar_t *, int));
	FROM(void *, _wfdopen, (int, const wchar_t *));
	FROM(int, _putw, (int, void *));
	FROM(int, fclose, (void *));
	FROM(int, _putenv, (const char *));
	FROM(int, _searchenv_s, (const char *, const char *, char *, size_t));
	FROM(wchar_t *, _wmktemp, (wchar_t *));
	FROM(intptr_t, _spawnl, (int, const char *, const char *, ...));
	FROM(intptr_t, _spawnle, (int, const char *, const char *, ...));
	FROM(intptr_t, _spawnv, (int, const char *, const char *const *));
	FROM(intptr_t, _wspawnlp, (int, const wchar_t *, const wchar_t *, ...));
	char folder[MAX_PATH], path[MAX_PATH], self[MAX_PATH], variable[MAX_PATH + 16];
	wchar_t wide[MAX_PATH], name[] = L"testXXXXXX";
	const char *const arguments[] = {"client", "child", NULL}, *const environment[] = {"RAVEN_CHILD=yes", NULL};
	found_file found;
	file_status status;
	CHECK(GetTempPathA(MAX_PATH, folder) && GetModuleFileNameA(NULL, self, MAX_PATH));
	wsprintfA(path, "%scrt rest.bin", folder);
	MultiByteToWideChar(CP_ACP, 0, path, -1, wide, MAX_PATH);
	const int descriptor = _wcreat(wide, 0x180);
	CHECK(descriptor >= 0);
	void *const stream = _wfdopen(descriptor, L"wb");
	CHECK(stream && _putw(0x01020304, stream) == 0x01020304 && !fclose(stream));
	CHECK(!_stat32(path, &status) && status.size == 4 && status.written > 1600000000);
	const intptr_t search = _findfirst32(path, &found);
	CHECK(search != -1 && found.size == 4 && same(found.name, "crt rest.bin") && found.written == status.written);
	CHECK(_findnext32(search, &found) == -1 && !_findclose(search));
	wsprintfA(variable, "RAVEN_FOLDERS=C:\\nowhere;%s", folder);
	CHECK(!_putenv(variable) && !_searchenv_s("crt rest.bin", "RAVEN_FOLDERS", variable, MAX_PATH) && !lstrcmpiA(variable, path));
	CHECK(_searchenv_s("no such file", "RAVEN_FOLDERS", variable, MAX_PATH) == 2 && !variable[0]);
	DeleteFileA(path);
	CHECK(_wmktemp(name) && name[4] == L'a');
	CHECK(_spawnl(0, self, "client", "child", NULL) == 42);
	CHECK(_spawnv(0, self, arguments) == 42);
	CHECK(_spawnle(0, self, "client", "child", NULL, environment) == 43);
	MultiByteToWideChar(CP_ACP, 0, self, -1, wide, MAX_PATH);
	CHECK(_wspawnlp(0, wide, L"client", L"child", NULL) == 42);
}

/* The descriptions a compiler keeps for: struct A, struct B, struct D : A, B, where A and B each have a virtual function. */
#ifdef _WIN64
typedef unsigned reference;
#define REFER(object) ((unsigned)((const char *)&(object) - (const char *)GetModuleHandleW(NULL)))
#else
typedef const void *reference;
#define REFER(object) ((const void *)&(object))
#endif
typedef struct { const void *table; char *readable; char mangled[24]; } type;
typedef struct { reference type; unsigned contained; int offsets[3]; unsigned attributes; } base;
typedef struct { unsigned signature, attributes, count; reference bases; } hierarchy;
typedef struct {
	unsigned signature, offset, constructor_offset;
	reference type, hierarchy;
#ifdef _WIN64
	unsigned self;
#endif
} locator;

static type types[4] = {{0, 0, ".?AUA@@"}, {0, 0, ".?AUB@@"}, {0, 0, ".?AUD@one@@"}, {0, 0, ".?AUX@@"}};
static base bases[3];
static reference list[3];
static hierarchy whole;
static locator locators[2];
static const void *tables[2][2];

static void type_descriptions(void)
{
	FROM(const void *, __RTtypeid, (const void *));
	FROM(void *, __RTCastToVoid, (void *));
	FROM(void *, __RTDynamicCast, (void *, long, void *, void *, int));
	FROM(const char *, __std_type_info_name, (void *, SLIST_HEADER *));
	FROM(int, __std_type_info_compare, (const void *, const void *));
	FROM(size_t, __std_type_info_hash, (const void *));
	FROM(void, __std_type_info_destroy_list, (SLIST_HEADER *));
	struct { const void *first, *second; } object;
	SLIST_HEADER names __attribute__((aligned(16)));
	const int order[3] = {2, 0, 1};
	for (int at = 0; at < 3; ++at) {
		bases[at] = (base){REFER(types[order[at]]), at ? 0 : 2, {at == 2 ? (int)sizeof(void *) : 0, -1, 0}, 0};
		list[at] = REFER(bases[at]);
	}
	whole = (hierarchy){0, 1, 3, REFER(list)};
	for (int at = 0; at < 2; ++at) {
		locators[at] = (locator){sizeof(void *) == 8, at * (unsigned)sizeof(void *), 0, REFER(types[2]), REFER(whole)};
#ifdef _WIN64
		locators[at].self = REFER(locators[at]);
#endif
		tables[at][0] = &locators[at];
	}
	object.first = &tables[0][1];
	object.second = &tables[1][1];
	CHECK(__RTtypeid(&object.second) == &types[2] && __RTCastToVoid(&object.second) == &object);
	CHECK(__RTDynamicCast(&object.second, 0, &types[1], &types[2], 0) == &object);
	CHECK(__RTDynamicCast(&object.first, 0, &types[0], &types[1], 0) == &object.second);
	CHECK(__RTDynamicCast(&object.second, 0, &types[1], &types[0], 0) == &object.first);
	CHECK(!__RTDynamicCast(&object.first, 0, &types[0], &types[3], 0) && !__RTDynamicCast(NULL, 0, &types[0], &types[1], 1));
	InitializeSListHead(&names);
	CHECK(same(__std_type_info_name(&types[2].readable, &names), "struct one::D"));
	CHECK(__std_type_info_name(&types[2].readable, &names) == types[2].readable && QueryDepthSList(&names) == 1);
	CHECK(!__std_type_info_compare(&types[2].readable, &types[2].readable) && __std_type_info_compare(&types[0].readable, &types[1].readable) < 0);
	CHECK(__std_type_info_hash(&types[0].readable) != __std_type_info_hash(&types[1].readable));
	__std_type_info_destroy_list(&names);
}

static int signalled, detail;
static void __cdecl on_signal(int number, int code) { signalled = number; detail = code; }
static void __cdecl nothing(void) {}

static void handlers(void)
{
	typedef void (__cdecl *handler)(void);
	FROM(void *, signal, (int, void *));
	FROM(int, _XcptFilter, (unsigned long, EXCEPTION_POINTERS *));
	FROM(int, _seh_filter_exe, (unsigned long, EXCEPTION_POINTERS *));
	FROM(handler, _set_purecall_handler, (handler));
	FROM(handler, _get_purecall_handler, (void));
	FROM(handler, set_unexpected, (handler));
	FROM(handler, _get_unexpected, (void));
	FROM(handler, _get_terminate, (void));
	FROM(handler, _set_se_translator, (handler));
	FROM(int *, __processing_throw, (void));
	FROM(unsigned long, __threadid, (void));
	EXCEPTION_POINTERS pointers = {0};
	CHECK(_XcptFilter(EXCEPTION_ACCESS_VIOLATION, &pointers) == EXCEPTION_CONTINUE_SEARCH);
	signal(11, (void *)on_signal);
	CHECK(_XcptFilter(EXCEPTION_ACCESS_VIOLATION, &pointers) == EXCEPTION_CONTINUE_EXECUTION && signalled == 11);
	/* The handler ran, and the signal has its default action again. */
	CHECK(_seh_filter_exe(EXCEPTION_ACCESS_VIOLATION, &pointers) == EXCEPTION_CONTINUE_SEARCH);
	signal(8, (void *)on_signal);
	CHECK(_seh_filter_exe(EXCEPTION_FLT_DIVIDE_BY_ZERO, &pointers) == EXCEPTION_CONTINUE_EXECUTION && signalled == 8 && detail == 0x83);
	CHECK(!_set_purecall_handler(nothing) && _get_purecall_handler() == nothing && _set_purecall_handler(NULL) == nothing);
	CHECK(set_unexpected(nothing) && _get_unexpected() == nothing && _get_terminate());
	CHECK(!_set_se_translator(nothing) && _set_se_translator(NULL) == nothing && !*__processing_throw());
	CHECK(__threadid() == GetCurrentThreadId());
}

static BOOL ends_with_child(const char *line)
{
	const int length = lstrlenA(line);
	return length > 5 && same(line + length - 5, "child");
}

void raven_entry(void)
{
	char value[8];
	if (ends_with_child(GetCommandLineA()))
		ExitProcess(GetEnvironmentVariableA("RAVEN_CHILD", value, sizeof value) == 3 ? 43 : 42);
	runtime = LoadLibraryW(L"ucrtbase.dll");
	CHECK(runtime);
	multibyte();
	floating_point();
	text();
	files_and_programs();
	type_descriptions();
	handlers();
	ExitProcess(0);
}
