/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven ntdll component: the rest of the C library that ntdll exports: characters, memory, sorting, paths and formatted text. */
#define _CRTIMP
#define _SECIMP
#define __CRT__NO_INLINE
#include "ntdll_private.h"

#define INVALID_ERROR 22
#define RANGE_ERROR 34

/* The kinds of character of the C locale, by the bits of ctype.h. */
#define UPPER 0x001
#define LOWER 0x002
#define DIGIT 0x004
#define SPACE 0x008
#define PUNCTUATION 0x010
#define CONTROL 0x020
#define BLANK 0x040
#define HEXADECIMAL 0x080
#define LETTER 0x100

static int kind_of(unsigned int character)
{
	if (character > 0x7f)
		return 0;
	if (character < ' ' || character == 0x7f)
		return CONTROL | (character >= 9 && character <= 13 ? SPACE : 0) | (character == 9 ? BLANK : 0);
	if (character == ' ')
		return SPACE | BLANK;
	if (character >= '0' && character <= '9')
		return DIGIT | HEXADECIMAL;
	const unsigned int letter = character | 32;
	if (letter >= 'a' && letter <= 'z')
		return LETTER | (character & 32 ? LOWER : UPPER) | (letter <= 'f' ? HEXADECIMAL : 0);
	return PUNCTUATION;
}

/* Some of these are macros of the headers too, which a name in parentheses is not. */
#define CHARACTER_TEST(narrow, wide, kinds) \
	NATIVE_C(int) (narrow)(int character) { return kind_of((unsigned int)character) & (kinds); } \
	NATIVE_C(int) (wide)(wint_t character) { return kind_of(character) & (kinds); }
#define NARROW_TEST(narrow, kinds) \
	NATIVE_C(int) (narrow)(int character) { return kind_of((unsigned int)character) & (kinds); }

CHARACTER_TEST(isalnum, iswalnum, LETTER | DIGIT)
CHARACTER_TEST(isalpha, iswalpha, LETTER)
CHARACTER_TEST(isdigit, iswdigit, DIGIT)
CHARACTER_TEST(isgraph, iswgraph, LETTER | DIGIT | PUNCTUATION)
CHARACTER_TEST(islower, iswlower, LOWER)
CHARACTER_TEST(isxdigit, iswxdigit, HEXADECIMAL)
NARROW_TEST(iscntrl, CONTROL)
NARROW_TEST(ispunct, PUNCTUATION)
NARROW_TEST(isspace, SPACE)
NARROW_TEST(isupper, UPPER)

static int printable(unsigned int character)
{
	return character >= ' ' && character < 0x7f;
}

NATIVE_C(int) (isprint)(int character) { return printable((unsigned int)character); }
NATIVE_C(int) (iswprint)(wint_t character) { return printable(character); }
NATIVE_C(int) (iswctype)(wint_t character, wctype_t kinds) { return kind_of(character) & kinds; }
NATIVE_C(int) (__isascii)(int character) { return (unsigned int)character < 0x80; }
NATIVE_C(int) (iswascii)(wint_t character) { return character < 0x80; }
NATIVE_C(int) (__iscsym)(int character) { return character == '_' || (kind_of((unsigned int)character) & (LETTER | DIGIT)); }
NATIVE_C(int) (__iscsymf)(int character) { return character == '_' || (kind_of((unsigned int)character) & LETTER); }
NATIVE_C(int) (__toascii)(int character) { return character & 0x7f; }
NATIVE_C(int) (_tolower)(int character) { return character + 32; }
NATIVE_C(int) (_toupper)(int character) { return character - 32; }
NATIVE_C(int) (tolower)(int character) { return kind_of((unsigned int)character) & UPPER ? character + 32 : character; }
NATIVE_C(int) (toupper)(int character) { return kind_of((unsigned int)character) & LOWER ? character - 32 : character; }
NATIVE_C(wint_t) (towlower)(wint_t character) { return character < 0x80 ? (wint_t)tolower(character) : RtlDowncaseUnicodeChar(character); }
NATIVE_C(wint_t) (towupper)(wint_t character) { return upper_character(character); }

NATIVE_C(long) labs(long value) { return value < 0 ? -value : value; }
NATIVE_C(double) fabs(double value) { return __builtin_fabs(value); }

NATIVE_C(void *) memchr(const void *memory, int value, size_t size)
{
	for (const BYTE *at = memory; size; --size, ++at)
		if (*at == (BYTE)value)
			return (void *)at;
	return NULL;
}

NATIVE_C(void *) _memccpy(void *target, const void *source, int value, size_t size)
{
	BYTE *out = target;
	for (const BYTE *in = source; size; --size)
		if ((*out++ = *in++) == (BYTE)value)
			return out;
	return NULL;
}

NATIVE_C(int) _memicmp(const void *left, const void *right, size_t size)
{
	const BYTE *a = left, *b = right;
	for (; size; --size, ++a, ++b)
		if (tolower(*a) != tolower(*b))
			return tolower(*a) - tolower(*b);
	return 0;
}

static int move_checked(void *target, size_t room, const void *source, size_t size, BOOL clear)
{
	if (!size)
		return 0;
	if (!target)
		return INVALID_ERROR;
	if (source && size <= room) {
		MoveMemory(target, source, size);
		return 0;
	}
	if (clear)
		ZeroMemory(target, room);
	return source ? RANGE_ERROR : INVALID_ERROR;
}

NATIVE_C(int) memcpy_s(void *target, size_t room, const void *source, size_t size) { return move_checked(target, room, source, size, TRUE); }
NATIVE_C(int) memmove_s(void *target, size_t room, const void *source, size_t size) { return move_checked(target, room, source, size, FALSE); }

typedef int (__cdecl *comparer)(const void *left, const void *right);
typedef int (__cdecl *context_comparer)(void *context, const void *left, const void *right);

/* The two kinds of comparer go through one call: without a context the function itself is the context. */
static int __cdecl plain_comparer(void *context, const void *left, const void *right)
{
	return ((comparer)context)(left, right);
}

static void swap_items(BYTE *left, BYTE *right, size_t size)
{
	while (size--) {
		const BYTE value = *left;
		*left++ = *right;
		*right++ = value;
	}
}

/* A heap sort, which needs no memory and has no bad case. */
static void sort(BYTE *base, size_t count, size_t size, context_comparer compare, void *context)
{
	if (count < 2)
		return;
	for (size_t start = count / 2, end = count; end > 1;) {
		if (start)
			--start;
		else
			swap_items(base, base + --end * size, size);
		for (size_t root = start, child; (child = root * 2 + 1) < end; root = child) {
			if (child + 1 < end && compare(context, base + child * size, base + (child + 1) * size) < 0)
				++child;
			if (compare(context, base + root * size, base + child * size) >= 0)
				break;
			swap_items(base + root * size, base + child * size, size);
		}
	}
}

NATIVE_C(void) qsort(void *base, size_t count, size_t size, comparer compare) { sort(base, count, size, plain_comparer, (void *)compare); }
NATIVE_C(void) qsort_s(void *base, size_t count, size_t size, context_comparer compare, void *context) { sort(base, count, size, compare, context); }

static void *search(const void *key, const BYTE *base, size_t count, size_t size, context_comparer compare, void *context)
{
	while (count) {
		const BYTE *middle = base + count / 2 * size;
		const int order = compare(context, key, middle);
		if (!order)
			return (void *)middle;
		if (order > 0) {
			base = middle + size;
			--count;
		}
		count /= 2;
	}
	return NULL;
}

NATIVE_C(void *) bsearch(const void *key, const void *base, size_t count, size_t size, comparer compare)
{
	return search(key, base, count, size, plain_comparer, (void *)compare);
}

NATIVE_C(void *) bsearch_s(const void *key, const void *base, size_t count, size_t size, context_comparer compare, void *context)
{
	return search(key, base, count, size, compare, context);
}

NATIVE_C(void *) _lfind(const void *key, const void *base, unsigned int *count, unsigned int size, comparer compare)
{
	const BYTE *at = base;
	for (unsigned int index = 0; index < *count; ++index, at += size)
		if (!compare(key, at))
			return (void *)at;
	return NULL;
}

NATIVE_C(size_t) mbstowcs(WCHAR *target, const char *source, size_t room)
{
	const int count = MultiByteToWideChar(CP_ACP, 0, source, -1, target, target ? (int)min(room, MAXLONG) : 0);
	return count ? (size_t)count - 1 : target ? room : (size_t)-1;
}

NATIVE_C(size_t) wcstombs(char *target, const WCHAR *source, size_t room)
{
	const int count = WideCharToMultiByte(CP_ACP, 0, source, -1, target, target ? (int)min(room, MAXLONG) : 0, NULL, NULL);
	return count ? (size_t)count - 1 : target ? room : (size_t)-1;
}

NATIVE_C(int *) _errno(void)
{
	static int shared;
	int *(__cdecl *own)(void) = (int *(__cdecl *)(void))GetProcAddress(LoadLibraryW(L"ucrtbase.dll"), "_errno");
	return own ? own() : &shared;
}
