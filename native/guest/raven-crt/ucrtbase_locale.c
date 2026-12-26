/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Locales: what a name stands for, what the system says of it, and which one the program, a thread or a call works in. Included by
 * ucrtbase.c. */

/* A function whose name the public headers declare in their own way, or define inline: it has a name of its own here, and the export the
 * documented one. */
#define OWN(type, name) \
	__asm__(".section .drectve\n\t.ascii \" -export:" #name "=raven_crt_" #name "\"\n\t.text"); \
	type raven_crt_##name

/* ---- the C locale ---- */

/* The classes of the bytes in the C locale, with one entry before them for EOF: upper 1, lower 2, digit 4, space 8, punctuation 16, control 32,
 * blank 64, hexadecimal 128 and letter 256. */
#define CLASS(first, last) [(first) + 1 ... (last) + 1]
#define ASCII_CLASSES \
	CLASS(0, 8) = 0x20, CLASS(9, 13) = 0x28, CLASS(14, 31) = 0x20, CLASS(' ', ' ') = 0x48, CLASS('!', '/') = 0x10, \
	CLASS('0', '9') = 0x84, CLASS(':', '@') = 0x10, CLASS('A', 'F') = 0x181, CLASS('G', 'Z') = 0x101, CLASS('[', '`') = 0x10, \
	CLASS('a', 'f') = 0x182, CLASS('g', 'z') = 0x102, CLASS('{', '~') = 0x10, CLASS(127, 127) = 0x20
/* The C locale does not call its letters letters, only capital and small. */
const unsigned short raven_character_classes[257] = {ASCII_CLASSES, CLASS('A', 'F') = 0x81, CLASS('G', 'Z') = 0x01, CLASS('a', 'f') = 0x82,
	CLASS('g', 'z') = 0x02};
/* The first wide characters have classes of their own whatever the locale. */
const unsigned short raven_wide_classes[257] = {ASCII_CLASSES, CLASS(0x80, 0x84) = 0x20, CLASS(0x85, 0x85) = 0x28, CLASS(0x86, 0x9f) = 0x20,
	CLASS(0xa0, 0xa0) = 0x08, CLASS(0xa1, 0xa9) = 0x10, CLASS(0xaa, 0xaa) = 0x112, CLASS(0xab, 0xac) = 0x10, CLASS(0xad, 0xad) = 0x30,
	CLASS(0xae, 0xb1) = 0x10, CLASS(0xb2, 0xb3) = 0x14, CLASS(0xb4, 0xb4) = 0x10, CLASS(0xb5, 0xb5) = 0x112, CLASS(0xb6, 0xb8) = 0x10,
	CLASS(0xb9, 0xb9) = 0x14, CLASS(0xba, 0xba) = 0x112, CLASS(0xbb, 0xbf) = 0x10, CLASS(0xc0, 0xd6) = 0x101, CLASS(0xd7, 0xd7) = 0x10,
	CLASS(0xd8, 0xde) = 0x101, CLASS(0xdf, 0xf6) = 0x102, CLASS(0xf7, 0xf7) = 0x10, CLASS(0xf8, 0xff) = 0x102};
#undef ASCII_CLASSES
#undef CLASS
__asm__(".section .drectve\n\t.ascii \" -export:_wctype=raven_wide_classes,DATA\"\n\t.text");

static const TimeNames c_times = {
	{"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"}, {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"},
	{"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"},
	{"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"},
	{"AM", "PM"}, "MM/dd/yy", "dddd, MMMM dd, yyyy", "HH:mm:ss", 1, 1,
	{L"Sun", L"Mon", L"Tue", L"Wed", L"Thu", L"Fri", L"Sat"}, {L"Sunday", L"Monday", L"Tuesday", L"Wednesday", L"Thursday", L"Friday", L"Saturday"},
	{L"Jan", L"Feb", L"Mar", L"Apr", L"May", L"Jun", L"Jul", L"Aug", L"Sep", L"Oct", L"Nov", L"Dec"},
	{L"January", L"February", L"March", L"April", L"May", L"June", L"July", L"August", L"September", L"October", L"November", L"December"},
	{L"AM", L"PM"}, L"MM/dd/yy", L"dddd, MMMM dd, yyyy", L"HH:mm:ss", L"", 0};

static char no_text[] = "", point_text[] = ".";
static wchar_t no_wide_text[] = L"", point_wide_text[] = L".";
static const locale_name c_name = {NULL, "C", "C", L"C", NULL, 0, 0};
static const crt_locale c_locale = {
	.classes = raven_character_classes + 1, .most_bytes = 1, .names = {[0 ... CATEGORIES - 1] = &c_name}, .shown = "C", .wide_shown = L"C",
	.conventions = {point_text, no_text, no_text, no_text, no_text, no_text, no_text, no_text, no_text, no_text, 127, 127, 127, 127, 127, 127, 127, 127,
		point_wide_text, no_wide_text, no_wide_text, no_wide_text, no_wide_text, no_wide_text, no_wide_text, no_wide_text},
	.times = &c_times};

/* ---- text of the system ---- */

static wchar_t *kept_wide(const wchar_t *text)
{
	const size_t size = (wcslen(text) + 1) * sizeof *text;
	wchar_t *const copy = malloc(size);
	return copy ? memcpy(copy, text, size) : no_wide_text;
}

static char *narrowed(const wchar_t *text, unsigned page)
{
	const int size = WideCharToMultiByte(page, 0, text, -1, NULL, 0, NULL, NULL);
	char *const bytes = size > 0 ? malloc((size_t)size) : NULL;
	if (bytes)
		WideCharToMultiByte(page, 0, text, -1, bytes, size, NULL, NULL);
	return bytes;
}

static char *kept_narrow(const wchar_t *text, unsigned page)
{
	char *const bytes = narrowed(text, page);
	return bytes ? bytes : no_text;
}

static void ask(const wchar_t *locale, LCTYPE kind, wchar_t *out, int size)
{
	if (!GetLocaleInfoEx(locale, kind, out, size))
		*out = 0;
}

static wchar_t *kept_answer(const wchar_t *locale, LCTYPE kind)
{
	wchar_t text[256];
	ask(locale, kind, text, ARRAYSIZE(text));
	return kept_wide(text);
}

static DWORD number_answer(const wchar_t *locale, LCTYPE kind)
{
	DWORD number = 0;
	return GetLocaleInfoEx(locale, kind | LOCALE_RETURN_NUMBER, (wchar_t *)&number, sizeof number / sizeof(wchar_t)) ? number : 0;
}

/* ---- names ---- */

static BOOL same_word(const wchar_t *one, const wchar_t *other) { return CompareStringOrdinal(one, -1, other, -1, TRUE) == CSTR_EQUAL; }

/* The other words for languages and countries that the documentation of setlocale lists, by the abbreviation Windows has for them. */
typedef struct { const wchar_t *word, *stands_for; } other_word;
static const other_word language_words[] = {{L"american", L"ENU"}, {L"american english", L"ENU"}, {L"american-english", L"ENU"},
	{L"australian", L"ENA"}, {L"belgian", L"NLB"}, {L"canadian", L"ENC"}, {L"chinese", L"CHS"}, {L"chinese-hongkong", L"ZHH"},
	{L"chinese-simplified", L"CHS"}, {L"chinese-singapore", L"ZHI"}, {L"chinese-traditional", L"CHT"}, {L"dutch-belgian", L"NLB"},
	{L"english-american", L"ENU"}, {L"english-aus", L"ENA"}, {L"english-can", L"ENC"}, {L"english-nz", L"ENZ"}, {L"english-uk", L"ENG"},
	{L"english-us", L"ENU"}, {L"english-usa", L"ENU"}, {L"french-belgian", L"FRB"}, {L"french-canadian", L"FRC"}, {L"french-swiss", L"FRS"},
	{L"german-austrian", L"DEA"}, {L"german-swiss", L"DES"}, {L"italian-swiss", L"ITS"}, {L"norwegian", L"NOR"}, {L"norwegian-bokmal", L"NOR"},
	{L"norwegian-nynorsk", L"NON"}, {L"portuguese-brazilian", L"PTB"}, {L"spanish-mexican", L"ESM"}, {L"spanish-modern", L"ESN"},
	{L"swiss", L"DES"}, {L"uk", L"ENG"}, {L"us", L"ENU"}, {L"usa", L"ENU"}};
static const other_word country_words[] = {{L"america", L"USA"}, {L"britain", L"GBR"}, {L"england", L"GBR"}, {L"great britain", L"GBR"},
	{L"holland", L"NLD"}, {L"hong-kong", L"HKG"}, {L"new-zealand", L"NZL"}, {L"nz", L"NZL"}, {L"pr china", L"CHN"}, {L"pr-china", L"CHN"},
	{L"puerto-rico", L"PRI"}, {L"slovak", L"SVK"}, {L"south africa", L"ZAF"}, {L"south korea", L"KOR"}, {L"south-africa", L"ZAF"},
	{L"south-korea", L"KOR"}, {L"trinidad & tobago", L"TTO"}, {L"uk", L"GBR"}, {L"united-kingdom", L"GBR"}, {L"united-states", L"USA"},
	{L"us", L"USA"}};

static const wchar_t *meant_word(const wchar_t *word, const other_word *words, size_t count)
{
	for (size_t at = 0; at < count; ++at)
		if (same_word(word, words[at].word))
			return words[at].stands_for;
	return word;
}

typedef struct { const wchar_t *language, *country; wchar_t found[LOCALE_NAME_MAX_LENGTH]; } locale_search;

static BOOL is_called(const wchar_t *locale, const wchar_t *word, LCTYPE name, LCTYPE abbreviation)
{
	wchar_t text[128];
	ask(locale, name, text, ARRAYSIZE(text));
	if (same_word(text, word))
		return TRUE;
	ask(locale, abbreviation, text, ARRAYSIZE(text));
	return same_word(text, word);
}

static BOOL CALLBACK consider_locale(LPWSTR name, DWORD kind, LPARAM parameter)
{
	locale_search *const search = (locale_search *)parameter;
	if (!is_called(name, search->language, LOCALE_SENGLISHLANGUAGENAME, LOCALE_SABBREVLANGNAME) ||
		(search->country && !is_called(name, search->country, LOCALE_SENGLISHCOUNTRYNAME, LOCALE_SABBREVCTRYNAME)))
		return TRUE;
	lstrcpynW(search->found, name, ARRAYSIZE(search->found));
	return FALSE;
}

/* The page after the point of a name: none, the system's, UTF-8, or a number; zero for what is none. */
static unsigned named_page(const wchar_t *word, const wchar_t *locale)
{
	unsigned page = 0;
	if (!word) {
		page = number_answer(locale, LOCALE_IDEFAULTANSICODEPAGE);
		return page ? page : CP_UTF8;
	}
	if (same_word(word, L"utf8") || same_word(word, L"utf-8"))
		return CP_UTF8;
	if (same_word(word, L"ACP"))
		return number_answer(locale, LOCALE_IDEFAULTANSICODEPAGE);
	if (same_word(word, L"OCP"))
		return number_answer(locale, LOCALE_IDEFAULTCODEPAGE);
	for (; *word >= '0' && *word <= '9' && page < 100000; ++word)
		page = page * 10 + (unsigned)(*word - '0');
	return !*word && page != 65000 && IsValidCodePage(page) ? page : 0;
}
