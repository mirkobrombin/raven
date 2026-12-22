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
