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
