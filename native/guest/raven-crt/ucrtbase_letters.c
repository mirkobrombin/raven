/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What depends on the letters of a locale: the classes of characters, their two cases, the order of texts, and bytes against wide characters.
 * Included by ucrtbase.c after the locales. */

/* The public headers have macros for some of these. */
#undef isblank
#undef iscntrl
#undef isgraph
#undef isprint
#undef ispunct
#undef iswascii
#undef iswblank
#undef iswgraph
#undef iswprint
#undef _isctype
#undef _tolower
#undef _toupper

enum { UPPER = 1, LOWER = 2, DIGIT = 4, SPACE = 8, PUNCTUATION = 0x10, CONTROL = 0x20, BLANK = 0x40, HEXADECIMAL = 0x80, LETTER = 0x100, LEAD = 0x8000 };
enum { NO_SUCH_CHARACTER = 42 };

/* ---- wide characters, which are the same in every locale but for their case ---- */

typedef struct { unsigned short classes[0x10000]; wchar_t lower[0x10000], upper[0x10000]; } letter_tables;

/* What the system knows of every character, asked for once. */
static const letter_tables *all_letters(void)
{
	static letter_tables *volatile known;
	if (known)
		return known;
	letter_tables *const made = VirtualAlloc(NULL, sizeof *made, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
	wchar_t *const every = made ? malloc(0x10000 * sizeof *every) : NULL;
	if (!every)
		return NULL;
	for (unsigned c = 0; c < 0x10000; ++c)
		every[c] = (wchar_t)c;
	GetStringTypeW(CT_CTYPE1, every, 0x10000, made->classes);
	LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, every, 0x10000, made->lower, 0x10000, NULL, NULL, 0);
	LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_UPPERCASE, every, 0x10000, made->upper, 0x10000, NULL, NULL, 0);
	free(every);
	if (InterlockedCompareExchangePointer((void *volatile *)&known, made, NULL))
		VirtualFree(made, 0, MEM_RELEASE);
	return known;
}

static unsigned wide_class(wint_t c)
{
	if (c < 0x100)
		return raven_wide_classes[c + 1];
	const letter_tables *const letters = c == 0xffff ? NULL : all_letters();
	return letters ? letters->classes[c] : 0;
}

CRT int iswctype(wint_t c, unsigned short type) { return (int)(wide_class(c) & type); }
CRT int iswalpha(wint_t c) { return iswctype(c, LETTER | UPPER | LOWER); }
CRT int iswupper(wint_t c) { return iswctype(c, UPPER); }
CRT int iswlower(wint_t c) { return iswctype(c, LOWER); }
CRT int iswdigit(wint_t c) { return iswctype(c, DIGIT); }
CRT int iswxdigit(wint_t c) { return iswctype(c, HEXADECIMAL); }
CRT int iswspace(wint_t c) { return iswctype(c, SPACE); }
CRT int iswpunct(wint_t c) { return iswctype(c, PUNCTUATION); }
CRT int iswalnum(wint_t c) { return iswctype(c, LETTER | UPPER | LOWER | DIGIT); }
CRT int iswprint(wint_t c) { return iswctype(c, BLANK | PUNCTUATION | LETTER | UPPER | LOWER | DIGIT); }
CRT int iswgraph(wint_t c) { return iswctype(c, PUNCTUATION | LETTER | UPPER | LOWER | DIGIT); }
CRT int iswcntrl(wint_t c) { return iswctype(c, CONTROL); }
CRT int iswblank(wint_t c) { return c == '\t' ? BLANK : iswctype(c, BLANK); }
CRT int iswascii(wint_t c) { return c < 0x80; }

CRT unsigned short wctype(const char *name)
{
	static const struct { const char *name; unsigned short bits; } table[] = {
		{"upper", UPPER}, {"lower", LOWER}, {"digit", DIGIT}, {"space", SPACE}, {"punct", PUNCTUATION}, {"cntrl", CONTROL}, {"blank", BLANK},
		{"xdigit", HEXADECIMAL}, {"alpha", LETTER}, {"alnum", LETTER | DIGIT}, {"graph", LETTER | DIGIT | PUNCTUATION},
		{"print", LETTER | DIGIT | PUNCTUATION | BLANK}};
	for (size_t at = 0; at < sizeof table / sizeof table[0]; ++at)
		if (!strcmp(name, table[at].name))
			return table[at].bits;
	return 0;
}

/* The C locale changes the case of the letters of ASCII alone. */
static wint_t whole_case(wint_t c, BOOL upper)
{
	if (c < 0x80)
		return upper ? c >= 'a' && c <= 'z' ? c - 32 : c : c >= 'A' && c <= 'Z' ? c + 32 : c;
	const letter_tables *const letters = locale_now()->code_page ? all_letters() : NULL;
	return !letters ? c : upper ? letters->upper[c] : letters->lower[c];
}
