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

/* The first 256 characters, when they are letters of the other case, change as the bytes of the same number do, whatever those stand for, but in
 * UTF-8, which has none for them. */
CRT wint_t towlower(wint_t c)
{
	const crt_locale *const locale = locale_now();
	return c < 0x100 && locale->code_page && locale->code_page != CP_UTF8 ? iswupper(c) ? locale->lower[c] : c : whole_case(c, FALSE);
}

CRT wint_t towupper(wint_t c)
{
	const crt_locale *const locale = locale_now();
	return c < 0x100 && locale->code_page && locale->code_page != CP_UTF8 ? iswlower(c) ? locale->upper[c] : c : whole_case(c, TRUE);
}

/* A comparison takes the bytes of UTF-8 as they are, too. */
static wint_t compared_case(wint_t c) { return c < 0x100 && locale_now()->code_page ? locale_now()->lower[c] : whole_case(c, FALSE); }

CRT int _wcsicmp(const wchar_t *a, const wchar_t *b)
{
	EXPECT(a && b, NOT_COMPARED);
	while (*a && compared_case(*a) == compared_case(*b))
		++a, ++b;
	return (int)compared_case(*a) - (int)compared_case(*b);
}

CRT int _wcsnicmp(const wchar_t *a, const wchar_t *b, size_t count)
{
	if (!count)
		return 0;
	EXPECT(a && b && count <= 0x7fffffff, NOT_COMPARED);
	for (; count; --count, ++a, ++b) {
		const wint_t one = compared_case(*a), other = compared_case(*b);
		if (one != other)
			return one < other ? -1 : 1;
		if (!one)
			break;
	}
	return 0;
}

/* ---- bytes ---- */

static int byte_class(int c, int type) { return (unsigned)(c + 1) <= 256 ? locale_now()->classes[c] & type : 0; }

CRT int _isctype(int c, int type) { return byte_class(c, type); }
CRT int isalpha(int c) { return byte_class(c, LETTER | UPPER | LOWER); }
CRT int isupper(int c) { return byte_class(c, UPPER); }
CRT int islower(int c) { return byte_class(c, LOWER); }
CRT int isdigit(int c) { return byte_class(c, DIGIT); }
CRT int isxdigit(int c) { return byte_class(c, HEXADECIMAL); }
CRT int isspace(int c) { return byte_class(c, SPACE); }
CRT int ispunct(int c) { return byte_class(c, PUNCTUATION); }
CRT int isalnum(int c) { return byte_class(c, LETTER | UPPER | LOWER | DIGIT); }
CRT int isprint(int c) { return c == '\t' ? 0 : byte_class(c, BLANK | PUNCTUATION | LETTER | UPPER | LOWER | DIGIT); }
CRT int isgraph(int c) { return byte_class(c, PUNCTUATION | LETTER | UPPER | LOWER | DIGIT); }
CRT int iscntrl(int c) { return byte_class(c, CONTROL); }
CRT int isblank(int c) { return c == '\t' ? BLANK : byte_class(c, BLANK); }
CRT int isleadbyte(int c) { return locale_now()->classes[(unsigned char)c] & LEAD; }

/* A character of two bytes comes as one number, with its lead byte on top. */
static int change_byte_case(int c, BOOL upper)
{
	const crt_locale *const locale = locale_now();
	if ((unsigned)c < 0x80 || !locale->code_page || c < 0)
		return upper ? c >= 'a' && c <= 'z' ? c - 32 : c : c >= 'A' && c <= 'Z' ? c + 32 : c;
	if (c < 256)
		return upper ? locale->upper[c] : locale->lower[c];
	char bytes[8] = {(char)(c >> 8), (char)c};
	wchar_t wide;
	BOOL lost = FALSE;
	if (!(locale->classes[(unsigned char)bytes[0]] & LEAD) || locale->code_page == CP_UTF8 ||
		MultiByteToWideChar(locale->code_page, MB_ERR_INVALID_CHARS, bytes, 2, &wide, 1) != 1)
		return c;
	wide = (wchar_t)whole_case(wide, upper);
	const int size = WideCharToMultiByte(locale->code_page, 0, &wide, 1, bytes, sizeof bytes, NULL, &lost);
	return lost || size <= 0 ? c : size == 1 ? (unsigned char)bytes[0] : (unsigned char)bytes[0] << 8 | (unsigned char)bytes[1];
}

CRT int tolower(int c) { return change_byte_case(c, FALSE); }
CRT int toupper(int c) { return change_byte_case(c, TRUE); }

/* ---- conversions ---- */

/* The bytes of UTF-8, which may come in pieces: what is known of a character stays in the state with a mark that keeps it from being zero. */
#define PENDING 0x40000000UL

static int read_utf8(unsigned *out, const char *bytes, size_t count, character_state *state)
{
	static const unsigned least[] = {0, 0x80, 0x800, 0x10000};
	unsigned value = state->lead & ~PENDING, awaited = state->awaited, whole = state->seen;
	size_t at = 0;
	if (!count)
		return -2;
	if (!state->lead) {
		const unsigned char first = (unsigned char)bytes[at++];
		if (first < 0x80) {
			*out = first;
			return first != 0;
		}
		if (first < 0xc2 || first > 0xf4)
			goto invalid;
		whole = awaited = first < 0xe0 ? 1 : first < 0xf0 ? 2 : 3;
		value = first & (0x3f >> whole);
	}
	for (; awaited; --awaited) {
		if (at == count) {
			*state = (character_state){value | PENDING, (unsigned short)whole, (unsigned short)awaited};
			return -2;
		}
		const unsigned char next = (unsigned char)bytes[at];
		if ((next & 0xc0) != 0x80)
			goto invalid;
		value = value << 6 | (next & 0x3f);
		++at;
	}
	*state = (character_state){0};
	if (value < least[whole] || value > 0x10ffff || (value >= 0xd800 && value < 0xe000))
		goto invalid;
	*out = value;
	return (int)at;
invalid:
	*state = (character_state){0};
	set_errno(NO_SUCH_CHARACTER);
	return -1;
}

static int write_utf8(char *bytes, unsigned value)
{
	if (value < 0x80)
		return bytes[0] = (char)value, 1;
	const int more = value < 0x800 ? 1 : value < 0x10000 ? 2 : 3;
	bytes[0] = (char)(0xff80 >> more | value >> 6 * more);
	for (int at = 1; at <= more; ++at)
		bytes[at] = (char)(0x80 | (value >> 6 * (more - at) & 0x3f));
	return more + 1;
}

/* Nothing comes of the first half of a pair, and the whole of the second. */
static int encode_utf8(char *bytes, wchar_t wide, character_state *state)
{
	const unsigned before = state->lead & ~PENDING;
	const BOOL high = wide >= 0xd800 && wide < 0xdc00, low = wide >= 0xdc00 && wide < 0xe000;
	state->lead = 0;
	if (!before && high) {
		state->lead = wide | PENDING;
		return 0;
	}
	if ((before != 0) != low) {
		set_errno(NO_SUCH_CHARACTER);
		return -1;
	}
	return write_utf8(bytes, before ? 0x10000 + ((before - 0xd800) << 10) + (wide - 0xdc00) : wide);
}

static int widen_character(wchar_t *wide, const char *bytes, size_t count, character_state *state)
{
	const crt_locale *const locale = locale_now();
	wchar_t made = 0;
	int taken = 1;
	if (!count)
		return -2;
	if (locale->code_page == CP_UTF8) {
		unsigned value = 0;
		if ((taken = read_utf8(&value, bytes, count, state)) >= 0)
			/* One wide character cannot be a pair of them. */
			made = value > 0xffff ? 0xfffd : (wchar_t)value;
	} else if (state->lead) {
		const char pair[2] = {(char)state->lead, *bytes};
		*state = (character_state){0};
		/* Both bytes are counted, though the first was taken before. */
		taken = MultiByteToWideChar(locale->code_page, MB_PRECOMPOSED | MB_ERR_INVALID_CHARS, pair, 2, &made, 1) == 1 ? 2 : -1;
	} else if (!*bytes)
		taken = 0;
	else if (!locale->code_page)
		made = (unsigned char)*bytes;
	else if (locale->classes[(unsigned char)*bytes] & LEAD) {
		if (count < 2) {
			state->lead = (unsigned char)*bytes;
			if (wide)
				*wide = 0;
			return -2;
		}
		taken = bytes[1] && MultiByteToWideChar(locale->code_page, MB_PRECOMPOSED | MB_ERR_INVALID_CHARS, bytes, 2, &made, 1) == 1 ? 2 : -1;
	} else if (MultiByteToWideChar(locale->code_page, MB_PRECOMPOSED | MB_ERR_INVALID_CHARS, bytes, 1, &made, 1) != 1)
		taken = -1;
	if (taken == -1)
		set_errno(NO_SUCH_CHARACTER);
	else if (wide && taken >= 0)
		*wide = made;
	return taken;
}

/* A character the page lacks leaves the one that stands for it. */
static int narrow_character(char *bytes, wchar_t wide, character_state *state)
{
	const unsigned page = locale_now()->code_page;
	BOOL lost = FALSE;
	int size;
	if (!page) {
		if (wide > 0xff) {
			set_errno(NO_SUCH_CHARACTER);
			return -1;
		}
		*bytes = (char)wide;
		return 1;
	}
	if (page == CP_UTF8)
		return encode_utf8(bytes, wide, state);
	size = WideCharToMultiByte(page, 0, &wide, 1, bytes, 4, NULL, &lost);
	if (size > 0 && !lost)
		return size;
	set_errno(NO_SUCH_CHARACTER);
	return -1;
}

static character_state *shared_state(void *given)
{
	static character_state own;
	return given ? given : &own;
}

CRT size_t mbrtowc(wchar_t *wide, const char *bytes, size_t count, void *state)
{
	if (!bytes) {
		*shared_state(state) = (character_state){0};
		return 0;
	}
	return (size_t)(ptrdiff_t)widen_character(wide, bytes, count, shared_state(state));
}

CRT size_t mbrlen(const char *bytes, size_t count, void *state)
{
	static character_state own;
	return mbrtowc(NULL, bytes, count, state ? state : &own);
}

/* The older form: the bytes the character takes, zero for the terminator, -1 when they are not a character. In UTF-8 one that was begun goes
 * on with the next call. */
CRT int mbtowc(wchar_t *wide, const char *bytes, size_t count)
{
	static character_state utf8;
	character_state fresh = {0};
	character_state *const state = locale_now()->code_page == CP_UTF8 ? &utf8 : &fresh;
	if (!bytes) {
		*state = (character_state){0};
		return 0;
	}
	if (!count)
		return 0;
	const int taken = widen_character(wide, bytes, count, state);
	if (taken == -2)
		set_errno(NO_SUCH_CHARACTER);
	return taken < 0 ? -1 : taken;
}

CRT int mblen(const char *text, size_t count)
{
	character_state state = {0};
	if (!text || !*text || !count)
		return 0;
	const int taken = widen_character(NULL, text, count, &state);
	return taken < 0 ? -1 : taken;
}

CRT size_t wcrtomb(char *to, wchar_t c, void *state)
{
	if (!to) {
		*shared_state(state) = (character_state){0};
		return 1;
	}
	/* Half of a pair is no character here, whatever comes next. */
	character_state own = {0};
	const int size = narrow_character(to, c, &own);
	if (!size)
		set_errno(NO_SUCH_CHARACTER);
	return size ? (size_t)(ptrdiff_t)size : (size_t)-1;
}

CRT int wctomb(char *to, wchar_t character)
{
	character_state state = {0};
	if (!to)
		return 0;
	const int size = narrow_character(to, character, &state);
	if (size > 0)
		return size;
	/* A code page has left its own mark for a character it does not know. */
	if (!locale_now()->code_page)
		*to = 0;
	set_errno(NO_SUCH_CHARACTER);
	return -1;
}

CRT int wctomb_s(int *length, char *to, size_t size, wchar_t character)
{
	char bytes[8];
	if (length)
		*length = 0;
	if (!to)
		return 0;
	const int used = wctomb(bytes, character);
	if (used < 0) {
		memset(to, 0, size);
		if (length)
			*length = -1;
		return NO_SUCH_CHARACTER;
	}
	if ((size_t)used > size)
		return refuse(34);
	memcpy(to, bytes, (size_t)used);
	if (length)
		*length = used;
	return 0;
}

CRT wint_t btowc(int c)
{
	const crt_locale *const locale = locale_now();
	const char byte = (char)c;
	character_state state = {0};
	wchar_t wide = 0;
	if (c == -1)
		return 0xffff;
	if ((locale->classes[(unsigned char)c] & LEAD) || (locale->code_page == CP_UTF8 && (byte & 0x80)))
		return 0xffff;
	return widen_character(&wide, &byte, 1, &state) < 0 ? 0xffff : wide;
}

OWN(int, wctob)(wint_t c)
{
	char bytes[8];
	return c != 0xffff && wctomb(bytes, (wchar_t)c) == 1 ? bytes[0] : -1;
}

/* The units of the character at the start of a text, two of them for one beyond the first 65536: the bytes it takes, or -1 for what is none. */
static int widen_next(wchar_t *units, size_t *made, const char *text, character_state *state)
{
	unsigned value = 0;
	int taken;
	*made = 1;
	if (!(*text & 0x80) && !state->lead)
		return (units[0] = (unsigned char)*text) != 0;
	if (locale_now()->code_page != CP_UTF8) {
		taken = widen_character(units, text, text[0] && text[1] ? 2 : 1, state);
		return taken < 0 ? -1 : taken;
	}
	if ((taken = read_utf8(&value, text, 4, state)) > 0 && value > 0xffff) {
		units[0] = (wchar_t)(0xd800 + ((value - 0x10000) >> 10));
		units[1] = (wchar_t)(0xdc00 + (value & 0x3ff));
		*made = 2;
	} else
		units[0] = (wchar_t)value;
	return taken < 0 ? -1 : taken;
}

/* Wide text from bytes and back a character at a time, up to `count` units, which may end without a terminator. Without a destination the
 * whole is counted. The source, when asked for, is told where it stopped: nowhere once the terminator was converted. */
static size_t widen_text_units(wchar_t *to, const char *text, size_t count, const char **stopped, character_state *state)
{
	size_t done = 0;
	while (!to || done < count) {
		wchar_t units[2] = {0};
		size_t made;
		const int taken = widen_next(units, &made, text, state);
		if (taken < 0) {
			set_errno(NO_SUCH_CHARACTER);
			if (stopped && to)
				*stopped = text;
			return (size_t)-1;
		}
		if (to && done + made > count)
			break;
		if (to)
			memcpy(to + done, units, made * sizeof *to);
		if (!taken) {
			text = NULL;
			break;
		}
		text += taken;
		done += made;
	}
	if (stopped && to)
		*stopped = text;
	return done;
}

static size_t narrow_text_units(char *to, const wchar_t *text, size_t count, const wchar_t **stopped, character_state *state)
{
	const unsigned page = locale_now()->code_page;
	size_t done = 0;
	BOOL lost = FALSE;
	while (!to || done < count) {
		char bytes[8];
		int size = *text < 0x80 && !state->lead ? (*bytes = (char)*text, 1) : narrow_character(bytes, *text, state);
		if (size < 0 && page && page != CP_UTF8) {
			/* The rest is written all the same. */
			lost = TRUE;
			size = 1;
			*bytes = '?';
		}
		if (size < 0) {
			if (stopped && to)
				*stopped = text;
			return (size_t)-1;
		}
		if (to && done + (size_t)size > count)
			break;
		if (to)
			memcpy(to + done, bytes, (size_t)size);
		if (!*text) {
			text = NULL;
			break;
		}
		++text;
		done += (size_t)size;
	}
	if (stopped && to)
		*stopped = text;
	return lost ? (size_t)-1 : done;
}

CRT size_t mbstowcs(wchar_t *to, const char *text, size_t count)
{
	if (!text) {
		if (to && count)
			*to = 0;
		refuse(22);
		return (size_t)-1;
	}
	const unsigned page = locale_now()->code_page;
	character_state state = {0};
	/* In a page of its own a text that is none leaves the destination alone, unless there is no room for all of it: then only what is taken counts. */
	if (to && page && page != CP_UTF8 && (size_t)MultiByteToWideChar(page, 0, text, -1, NULL, 0) <= count && widen_text_units(NULL, text, 0, NULL, &state) == (size_t)-1)
		return (size_t)-1;
	return widen_text_units(to, text, count, NULL, &state);
}

CRT size_t wcstombs(char *to, const wchar_t *text, size_t count)
{
	EXPECT(text, (size_t)-1);
	character_state state = {0};
	return narrow_text_units(to, text, count, NULL, &state);
}

CRT size_t mbsrtowcs(wchar_t *to, const char **from, size_t count, void *state) { return widen_text_units(to, *from, count, from, shared_state(state)); }
OWN(size_t, wcsrtombs)(char *to, const wchar_t **from, size_t count, void *state) { return narrow_text_units(to, *from, count, from, shared_state(state)); }

/* The characters of a text, or -1 when some of its bytes are none. A lead byte counts together with the one behind it, also where a character
 * takes more than two. */
static size_t count_characters(const char *text, size_t most)
{
	const crt_locale *const locale = locale_now();
	size_t characters = 0;
	if (most && !MultiByteToWideChar(locale->code_page, MB_ERR_INVALID_CHARS, text, (int)most, NULL, 0)) {
		set_errno(NO_SUCH_CHARACTER);
		return (size_t)-1;
	}
	for (size_t at = 0; at < most; ++at, ++characters)
		at += (locale->classes[(unsigned char)text[at]] & LEAD) != 0;
	return characters;
}

CRT size_t _mbstrlen(const char *text) { return locale_now()->most_bytes == 1 ? strlen(text) : count_characters(text, strlen(text)); }
OWN(size_t, _mbstrnlen)(const char *text, size_t most)
{
	size_t length = 0;
	while (length < most && text[length])
		++length;
	return locale_now()->most_bytes == 1 ? length : count_characters(text, length);
}

/* ---- texts in the other case ---- */

/* A text the locale's page cannot read whole stays as it is. */
static char *change_text_case(char *text, BOOL upper)
{
	const crt_locale *const locale = locale_now();
	if (locale->most_bytes == 1) {
		for (char *at = text; *at; ++at)
			*at = (char)change_byte_case((unsigned char)*at, upper);
		return text;
	}
	const int length = MultiByteToWideChar(locale->code_page, MB_ERR_INVALID_CHARS, text, -1, NULL, 0);
	wchar_t *const wide = length > 0 ? malloc((size_t)length * sizeof *wide) : NULL;
	if (!wide) {
		set_errno(NO_SUCH_CHARACTER);
		return text;
	}
	MultiByteToWideChar(locale->code_page, 0, text, -1, wide, length);
	for (wchar_t *at = wide; *at; ++at)
		*at = (wchar_t)(whole_case(*at, upper));
	char *const changed = narrowed(wide, locale->code_page);
	const size_t size = strlen(text);
	if (changed && strlen(changed) <= size)
		memcpy(text, changed, strlen(changed) + 1);
	free(changed);
	free(wide);
	return text;
}

CRT char *_strlwr(char *text)
{
	EXPECT(text, NULL);
	return change_text_case(text, FALSE);
}

CRT char *_strupr(char *text)
{
	EXPECT(text, NULL);
	return change_text_case(text, TRUE);
}

CRT wchar_t *_wcslwr(wchar_t *text)
{
	EXPECT(text, NULL);
	for (wchar_t *at = text; *at; ++at)
		*at = whole_case(*at, FALSE);
	return text;
}

CRT wchar_t *_wcsupr(wchar_t *text)
{
	EXPECT(text, NULL);
	for (wchar_t *at = text; *at; ++at)
		*at = whole_case(*at, TRUE);
	return text;
}

/* ---- order ---- */

/* A bounded text up to its end; a count of -1 is the whole. */
static size_t text_length(const char *text, size_t most)
{
	size_t length = 0;
	while (length < most && text[length])
		++length;
	return length;
}

static size_t wide_text_length(const wchar_t *text, size_t most)
{
	size_t length = 0;
	while (length < most && text[length])
		++length;
	return length;
}

/* The bytes of the text in the page the order of the locale has, and one more unit; the caller frees it. */
static wchar_t *widened_for_order(const char *text, size_t size, int *length)
{
	const unsigned page = locale_now()->pages[CATEGORY_COLLATE];
	*length = size ? MultiByteToWideChar(page, MB_ERR_INVALID_CHARS, text, (int)size, NULL, 0) : 0;
	if (size && *length <= 0)
		return NULL;
	wchar_t *const wide = malloc(((size_t)*length + 1) * sizeof *wide);
	if (wide && size)
		MultiByteToWideChar(page, 0, text, (int)size, wide, *length);
	return wide;
}

static int order_of(const wchar_t *a, int a_length, const wchar_t *b, int b_length, DWORD flags)
{
	const int order = a_length && b_length ?
		CompareStringEx(locale_now()->inner[CATEGORY_COLLATE], SORT_STRINGSORT | flags, a, a_length, b, b_length, NULL, NULL, 0) :
		2 + (a_length > 0) - (b_length > 0);
	if (order)
		return order - 2;
	set_errno(22);
	return NOT_COMPARED;
}

static int narrow_order(const char *a, const char *b, size_t count, DWORD flags)
{
	int a_length, b_length, order = NOT_COMPARED;
	wchar_t *const a_wide = widened_for_order(a, text_length(a, count), &a_length), *const b_wide = widened_for_order(b, text_length(b, count), &b_length);
	if (a_wide && b_wide)
		order = order_of(a_wide, a_length, b_wide, b_length, flags);
	else
		set_errno(22);
	free(a_wide);
	free(b_wide);
	return order;
}

static BOOL has_order(void) { return locale_now()->inner[CATEGORY_COLLATE] != NULL; }
#define WIDE_ORDER(a, b, count, flags) order_of(a, (int)wide_text_length(a, count), b, (int)wide_text_length(b, count), flags)

CRT int strcoll(const char *a, const char *b)
{
	EXPECT(a && b, NOT_COMPARED);
	return has_order() ? narrow_order(a, b, (size_t)-1, 0) : strcmp(a, b);
}

CRT int wcscoll(const wchar_t *a, const wchar_t *b)
{
	EXPECT(a && b, NOT_COMPARED);
	return has_order() ? WIDE_ORDER(a, b, (size_t)-1, 0) : wcscmp(a, b);
}

OWN(int, _stricoll)(const char *a, const char *b)
{
	EXPECT(a && b, NOT_COMPARED);
	return has_order() ? narrow_order(a, b, (size_t)-1, NORM_IGNORECASE) : _stricmp(a, b);
}

CRT int _wcsicoll(const wchar_t *a, const wchar_t *b)
{
	EXPECT(a && b, NOT_COMPARED);
	return has_order() ? WIDE_ORDER(a, b, (size_t)-1, NORM_IGNORECASE) : _wcsicmp(a, b);
}

OWN(int, _strncoll)(const char *a, const char *b, size_t count)
{
	if (!count)
		return 0;
	EXPECT(a && b && count <= 0x7fffffff, NOT_COMPARED);
	return has_order() ? narrow_order(a, b, count, 0) : strncmp(a, b, count);
}

OWN(int, _strnicoll)(const char *a, const char *b, size_t count)
{
	if (!count)
		return 0;
	EXPECT(a && b && count <= 0x7fffffff, NOT_COMPARED);
	return has_order() ? narrow_order(a, b, count, NORM_IGNORECASE) : _strnicmp(a, b, count);
}

OWN(int, _wcsncoll)(const wchar_t *a, const wchar_t *b, size_t count)
{
	if (!count)
		return 0;
	EXPECT(a && b && count <= 0x7fffffff, NOT_COMPARED);
	return has_order() ? WIDE_ORDER(a, b, count, 0) : wcsncmp(a, b, count);
}

OWN(int, _wcsnicoll)(const wchar_t *a, const wchar_t *b, size_t count)
{
	if (!count)
		return 0;
	EXPECT(a && b && count <= 0x7fffffff, NOT_COMPARED);
	return has_order() ? WIDE_ORDER(a, b, count, NORM_IGNORECASE) : _wcsnicmp(a, b, count);
}

/* The key of a text, whose bytes order as the locale does; the caller frees it. The size counts the zero that ends it. */
static unsigned char *order_key(const wchar_t *text, int length, int *size)
{
	const wchar_t *const locale = locale_now()->inner[CATEGORY_COLLATE];
	const DWORD flags = LCMAP_SORTKEY | SORT_STRINGSORT;
	*size = LCMapStringEx(locale, flags, text, length, NULL, 0, NULL, NULL, 0);
	unsigned char *const key = *size > 0 ? malloc((size_t)*size) : NULL;
	if (key)
		LCMapStringEx(locale, flags, text, length, (wchar_t *)key, *size, NULL, NULL, 0);
	else
		set_errno(NO_SUCH_CHARACTER);
	return key;
}

CRT size_t strxfrm(char *to, const char *from, size_t count)
{
	size_t length = strlen(from);
	if (!has_order()) {
		if (to && count)
			strncpy(to, from, count);
		return length;
	}
	int wide_length, size = 0;
	wchar_t *const wide = widened_for_order(from, length, &wide_length);
	unsigned char *const key = wide && length ? order_key(wide, wide_length, &size) : NULL;
	free(wide);
	if (!wide)
		set_errno(NO_SUCH_CHARACTER);
	if (!key && (!wide || length))
		return NOT_COMPARED;
	length = key ? (size_t)size - 1 : 0;
	if (to && count > length)
		memcpy(to, key ? (const char *)key : "", length + 1);
	else if (to && count) {
		*to = 0;
		set_errno(34);
	}
	free(key);
	return length;
}

CRT size_t wcsxfrm(wchar_t *to, const wchar_t *from, size_t count)
{
	size_t length = wcslen(from);
	if (!has_order()) {
		if (to && count)
			wcsncpy(to, from, count);
		return length;
	}
	int size = 0;
	unsigned char *const key = length ? order_key(from, (int)length, &size) : NULL;
	if (!key && length)
		return NOT_COMPARED;
	length = key ? (size_t)size - 1 : 0;
	if (to && count > length)
		/* Each byte of the key becomes a character. */
		for (size_t at = 0; at <= length; ++at)
			to[at] = key ? key[at] : 0;
	else if (to && count) {
		*to = 0;
		set_errno(34);
	}
	free(key);
	return length;
}

/* ---- the same under a locale that is passed ---- */

#define UNDER_LOCALE(type, name, parameters, call) OWN(type, name) parameters { return UNDER(locale, call); }
#define BYTE_UNDER_LOCALE(name) UNDER_LOCALE(int, _##name##_l, (int c, void *locale), name(c))
BYTE_UNDER_LOCALE(isalnum)
BYTE_UNDER_LOCALE(isalpha)
BYTE_UNDER_LOCALE(isblank)
BYTE_UNDER_LOCALE(iscntrl)
BYTE_UNDER_LOCALE(isdigit)
BYTE_UNDER_LOCALE(isgraph)
BYTE_UNDER_LOCALE(isleadbyte)
BYTE_UNDER_LOCALE(islower)
BYTE_UNDER_LOCALE(isprint)
BYTE_UNDER_LOCALE(ispunct)
BYTE_UNDER_LOCALE(isspace)
BYTE_UNDER_LOCALE(isupper)
BYTE_UNDER_LOCALE(isxdigit)
BYTE_UNDER_LOCALE(tolower)
BYTE_UNDER_LOCALE(toupper)
UNDER_LOCALE(int, _isctype_l, (int c, int type, void *locale), byte_class(c, type))
UNDER_LOCALE(wint_t, _towlower_l, (wint_t c, void *locale), towlower(c))
UNDER_LOCALE(wint_t, _towupper_l, (wint_t c, void *locale), towupper(c))
UNDER_LOCALE(int, _mbtowc_l, (wchar_t *wide, const char *bytes, size_t count, void *locale), mbtowc(wide, bytes, count))
UNDER_LOCALE(int, _mblen_l, (const char *bytes, size_t count, void *locale), mblen(bytes, count))
UNDER_LOCALE(int, _wctomb_l, (char *to, wchar_t c, void *locale), wctomb(to, c))
UNDER_LOCALE(int, _wctomb_s_l, (int *length, char *to, size_t size, wchar_t c, void *locale), wctomb_s(length, to, size, c))
UNDER_LOCALE(size_t, _mbstowcs_l, (wchar_t *to, const char *text, size_t count, void *locale), mbstowcs(to, text, count))
UNDER_LOCALE(size_t, _wcstombs_l, (char *to, const wchar_t *text, size_t count, void *locale), wcstombs(to, text, count))
UNDER_LOCALE(size_t, _mbstrlen_l, (const char *text, void *locale), _mbstrlen(text))
UNDER_LOCALE(size_t, _mbstrnlen_l, (const char *text, size_t most, void *locale), raven_crt__mbstrnlen(text, most))
UNDER_LOCALE(char *, _strlwr_l, (char *text, void *locale), _strlwr(text))
UNDER_LOCALE(char *, _strupr_l, (char *text, void *locale), _strupr(text))
UNDER_LOCALE(wchar_t *, _wcslwr_l, (wchar_t *text, void *locale), _wcslwr(text))
UNDER_LOCALE(wchar_t *, _wcsupr_l, (wchar_t *text, void *locale), _wcsupr(text))
UNDER_LOCALE(int, _stricmp_l, (const char *a, const char *b, void *locale), _stricmp(a, b))
UNDER_LOCALE(int, _strnicmp_l, (const char *a, const char *b, size_t count, void *locale), _strnicmp(a, b, count))
UNDER_LOCALE(int, _wcsicmp_l, (const wchar_t *a, const wchar_t *b, void *locale), _wcsicmp(a, b))
UNDER_LOCALE(int, _wcsnicmp_l, (const wchar_t *a, const wchar_t *b, size_t count, void *locale), _wcsnicmp(a, b, count))
UNDER_LOCALE(int, _strcoll_l, (const char *a, const char *b, void *locale), strcoll(a, b))
UNDER_LOCALE(int, _wcscoll_l, (const wchar_t *a, const wchar_t *b, void *locale), wcscoll(a, b))
UNDER_LOCALE(int, _stricoll_l, (const char *a, const char *b, void *locale), raven_crt__stricoll(a, b))
UNDER_LOCALE(int, _wcsicoll_l, (const wchar_t *a, const wchar_t *b, void *locale), _wcsicoll(a, b))
UNDER_LOCALE(int, _strncoll_l, (const char *a, const char *b, size_t count, void *locale), raven_crt__strncoll(a, b, count))
UNDER_LOCALE(int, _strnicoll_l, (const char *a, const char *b, size_t count, void *locale), raven_crt__strnicoll(a, b, count))
UNDER_LOCALE(int, _wcsncoll_l, (const wchar_t *a, const wchar_t *b, size_t count, void *locale), raven_crt__wcsncoll(a, b, count))
UNDER_LOCALE(int, _wcsnicoll_l, (const wchar_t *a, const wchar_t *b, size_t count, void *locale), raven_crt__wcsnicoll(a, b, count))
UNDER_LOCALE(size_t, _strxfrm_l, (char *to, const char *from, size_t count, void *locale), strxfrm(to, from, count))
UNDER_LOCALE(size_t, _wcsxfrm_l, (wchar_t *to, const wchar_t *from, size_t count, void *locale), wcsxfrm(to, from, count))
