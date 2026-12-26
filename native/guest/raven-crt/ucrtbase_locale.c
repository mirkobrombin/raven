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

/* What a name means: a language with or without its country and a code page, in words, or a name of the system's own, which is told back as it
 * was given and can only ask for UTF-8. */
static BOOL understand(const wchar_t *asked, locale_name *out)
{
	wchar_t words[160], inner[LOCALE_NAME_MAX_LENGTH], shown[320], language[128], country[128];
	if (wcslen(asked) >= 131)
		return FALSE;
	lstrcpynW(words, asked, ARRAYSIZE(words));
	wchar_t *const point = wcschr(words, '.');
	if (point)
		*point = 0;
	const wchar_t *const page_word = point ? point + 1 : NULL;
	wchar_t *const line = wcschr(words, '_');
	locale_search search = {NULL, NULL, L""};
	if (!*words) {
		if (!GetUserDefaultLocaleName(search.found, ARRAYSIZE(search.found)))
			return FALSE;
	} else if (line == words) {
		return FALSE;
	} else {
		if (line)
			*line = 0;
		search.language = meant_word(words, language_words, ARRAYSIZE(language_words));
		search.country = line ? meant_word(line + 1, country_words, ARRAYSIZE(country_words)) : NULL;
		/* A language alone comes before those of its countries, and stands for the one it is most spoken in. */
		EnumSystemLocalesEx(consider_locale, LOCALE_NEUTRALDATA, (LPARAM)&search, NULL);
		if (!*search.found)
			EnumSystemLocalesEx(consider_locale, LOCALE_SPECIFICDATA, (LPARAM)&search, NULL);
		if (line)
			*line = '_';
	}
	if (*search.found) {
		lstrcpynW(inner, search.found, ARRAYSIZE(inner));
		if (!(out->page = named_page(page_word, inner)))
			return FALSE;
		ask(inner, LOCALE_SENGLISHLANGUAGENAME, language, ARRAYSIZE(language));
		ask(inner, LOCALE_SENGLISHCOUNTRYNAME, country, ARRAYSIZE(country));
		if (out->page == CP_UTF8)
			swprintf_s(shown, ARRAYSIZE(shown), L"%ls_%ls.utf8", language, country);
		else
			swprintf_s(shown, ARRAYSIZE(shown), L"%ls_%ls.%u", language, country, out->page);
	} else {
		if ((page_word && !same_word(page_word, L"utf8") && !same_word(page_word, L"utf-8")) || wcslen(words) >= ARRAYSIZE(inner) || !IsValidLocaleName(words))
			return FALSE;
		lstrcpynW(inner, words, ARRAYSIZE(inner));
		out->page = named_page(page_word, inner);
		out->by_system = TRUE;
		lstrcpynW(shown, asked, ARRAYSIZE(shown));
	}
	out->inner = kept_wide(inner);
	out->number = LocaleNameToLCID(inner, 0);
	out->wide_shown = kept_wide(shown);
	out->shown = kept_narrow(shown, CP_ACP);
	return TRUE;
}

/* ---- making ---- */

static SRWLOCK locales_lock = SRWLOCK_INIT;
static locale_name *known_names;
static crt_locale *made_locales;
static const crt_locale *program_locale = &c_locale;

/* Which names a runtime takes: up to 2010 only languages and countries in words, up to 2013 also the system's own names, and UTF-8 since. */
enum { NAMES_IN_WORDS, NAMES_OF_THE_SYSTEM, NAMES_WITH_UTF8 };

/* Names that were understood once are kept. The caller holds the lock. */
static const locale_name *known_name(const char *asked)
{
	wchar_t wide[160];
	if (!strcmp(asked, "C"))
		return &c_name;
	for (const locale_name *known = known_names; known; known = known->next)
		if (!strcmp(known->asked, asked))
			return known;
	locale_name *const name = calloc(1, sizeof *name);
	char *const copy = _strdup(asked);
	if (!name || !copy || !MultiByteToWideChar(CP_ACP, 0, asked, -1, wide, ARRAYSIZE(wide)) || !understand(wide, name)) {
		free(name);
		free(copy);
		return NULL;
	}
	name->asked = copy;
	name->next = known_names;
	return known_names = name;
}

static const locale_name *name_of(const char *asked, int taken)
{
	const locale_name *const name = known_name(asked);
	return name && ((name->by_system && taken < NAMES_OF_THE_SYSTEM) || (name->page == CP_UTF8 && taken < NAMES_WITH_UTF8)) ? NULL : name;
}

static void fill_letters(crt_locale *locale)
{
	const unsigned page = locale->code_page;
	CPINFO info = {1};
	wchar_t letters[256], changed[2][256];
	WORD types[256] = {0};
	GetCPInfo(page, &info);
	locale->most_bytes = page == CP_UTF8 ? 4 : (int)info.MaxCharSize;
	locale->classes = locale->class_table + 1;
	for (int byte = 0; byte < 256; ++byte) {
		const char text = (char)byte;
		letters[byte] = page == CP_UTF8 && byte >= 0x80 ? 0 : MultiByteToWideChar(page, 0, &text, 1, letters + byte, 1) == 1 ? letters[byte] : 0;
		locale->lower[byte] = locale->upper[byte] = (unsigned char)byte;
	}
	GetStringTypeW(CT_CTYPE1, letters, 256, types);
	LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, letters, 256, changed[0], 256, NULL, NULL, 0);
	LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_UPPERCASE, letters, 256, changed[1], 256, NULL, NULL, 0);
	for (int byte = 0; byte < 256; ++byte) {
		BOOL lead = page == CP_UTF8 && byte >= 0xc2 && byte <= 0xf4, lost = FALSE;
		for (int range = 0; page != CP_UTF8 && range < MAX_LEADBYTES && info.LeadByte[range]; range += 2)
			lead |= byte >= info.LeadByte[range] && byte <= info.LeadByte[range + 1];
		if (lead || (page == CP_UTF8 && byte >= 0x80)) {
			locale->class_table[byte + 1] = lead ? 0x8000 : 0;
			continue;
		}
		locale->class_table[byte + 1] = types[byte] & 0x3ff;
		if (!(types[byte] & 3))
			continue;
		char bytes[8];
		const int way = types[byte] & 1 ? 0 : 1;
		if (WideCharToMultiByte(page, 0, &changed[way][byte], 1, bytes, sizeof bytes, NULL, page == CP_UTF8 ? NULL : &lost) == 1 && !lost)
			(way ? locale->upper : locale->lower)[byte] = (unsigned char)bytes[0];
	}
}

/* "3;2;0" becomes the bytes 3 and 2. */
static char *grouping_of(const wchar_t *locale, LCTYPE kind)
{
	wchar_t text[32];
	int length = 0;
	ask(locale, kind, text, ARRAYSIZE(text));
	char *const groups = calloc(1, ARRAYSIZE(text));
	if (!groups)
		return no_text;
	for (const wchar_t *at = text; *at; ++at)
		if (*at >= '1' && *at <= '9')
			groups[length++] = (char)(*at - '0');
	return groups;
}

static void fill_conventions(crt_locale *locale)
{
	LocaleConventions *const out = &locale->conventions;
	const wchar_t *const number = locale->inner[CATEGORY_NUMERIC], *const money = locale->inner[CATEGORY_MONETARY];
	*out = c_locale.conventions;
#define TEXT_OF(narrow, wide, from, kind) (out->wide = kept_answer(locale->inner[from], kind), out->narrow = kept_narrow(out->wide, locale->pages[from]))
	if (number) {
		TEXT_OF(decimal_point, w_decimal_point, CATEGORY_NUMERIC, LOCALE_SDECIMAL);
		TEXT_OF(thousands_sep, w_thousands_sep, CATEGORY_NUMERIC, LOCALE_STHOUSAND);
		out->grouping = grouping_of(number, LOCALE_SGROUPING);
	}
	if (money) {
		TEXT_OF(int_curr_symbol, w_int_curr_symbol, CATEGORY_MONETARY, LOCALE_SINTLSYMBOL);
		TEXT_OF(currency_symbol, w_currency_symbol, CATEGORY_MONETARY, LOCALE_SCURRENCY);
		TEXT_OF(mon_decimal_point, w_mon_decimal_point, CATEGORY_MONETARY, LOCALE_SMONDECIMALSEP);
		TEXT_OF(mon_thousands_sep, w_mon_thousands_sep, CATEGORY_MONETARY, LOCALE_SMONTHOUSANDSEP);
		TEXT_OF(positive_sign, w_positive_sign, CATEGORY_MONETARY, LOCALE_SPOSITIVESIGN);
		TEXT_OF(negative_sign, w_negative_sign, CATEGORY_MONETARY, LOCALE_SNEGATIVESIGN);
		out->mon_grouping = grouping_of(money, LOCALE_SMONGROUPING);
		out->int_frac_digits = (char)number_answer(money, LOCALE_IINTLCURRDIGITS);
		out->frac_digits = (char)number_answer(money, LOCALE_ICURRDIGITS);
		out->p_cs_precedes = (char)number_answer(money, LOCALE_IPOSSYMPRECEDES);
		out->p_sep_by_space = (char)number_answer(money, LOCALE_IPOSSEPBYSPACE);
		out->n_cs_precedes = (char)number_answer(money, LOCALE_INEGSYMPRECEDES);
		out->n_sep_by_space = (char)number_answer(money, LOCALE_INEGSEPBYSPACE);
		out->p_sign_posn = (char)number_answer(money, LOCALE_IPOSSIGNPOSN);
		out->n_sign_posn = (char)number_answer(money, LOCALE_INEGSIGNPOSN);
	}
#undef TEXT_OF
}

static const TimeNames *times_of(const wchar_t *locale, unsigned page)
{
	TimeNames *const out = calloc(1, sizeof *out);
	if (!out)
		return &c_times;
#define TEXT_OF(narrow, wide, kind) (out->wide = kept_answer(locale, kind), out->narrow = kept_narrow(out->wide, page))
	/* The system counts the days from Monday. */
	for (int day = 0; day < 7; ++day) {
		TEXT_OF(wday_abbr[day], _W_wday_abbr[day], LOCALE_SABBREVDAYNAME1 + (day + 6) % 7);
		TEXT_OF(wday[day], _W_wday[day], LOCALE_SDAYNAME1 + (day + 6) % 7);
	}
	for (int month = 0; month < 12; ++month) {
		TEXT_OF(month_abbr[month], _W_month_abbr[month], LOCALE_SABBREVMONTHNAME1 + month);
		TEXT_OF(month[month], _W_month[month], LOCALE_SMONTHNAME1 + month);
	}
	TEXT_OF(ampm[0], _W_ampm[0], LOCALE_S1159);
	TEXT_OF(ampm[1], _W_ampm[1], LOCALE_S2359);
	TEXT_OF(ww_sdatefmt, _W_ww_sdatefmt, LOCALE_SSHORTDATE);
	TEXT_OF(ww_ldatefmt, _W_ww_ldatefmt, LOCALE_SLONGDATE);
	TEXT_OF(ww_timefmt, _W_ww_timefmt, LOCALE_STIMEFORMAT);
#undef TEXT_OF
	out->ww_caltype = (int)number_answer(locale, LOCALE_ICALENDARTYPE);
	out->_W_ww_locale_name = locale;
	out->refcount = 1;
	out->page = page;
	return out;
}

/* All the categories' names in one text, unless they are the same. */
static const wchar_t *shown_together(const crt_locale *locale)
{
	static const wchar_t *const words[CATEGORIES] = {NULL, L"LC_COLLATE=", L";LC_CTYPE=", L";LC_MONETARY=", L";LC_NUMERIC=", L";LC_TIME="};
	size_t length = 1;
	BOOL same = TRUE;
	for (int category = 1; category < CATEGORIES; ++category) {
		same &= !wcscmp(locale->names[category]->wide_shown, locale->names[1]->wide_shown);
		length += wcslen(words[category]) + wcslen(locale->names[category]->wide_shown);
	}
	wchar_t *const text = same ? NULL : malloc(length * sizeof *text), *at = text;
	if (!text)
		return locale->names[1]->wide_shown;
	for (int category = 1; category < CATEGORIES; ++category)
		for (int part = 0; part < 2; ++part) {
			const wchar_t *const word = part ? locale->names[category]->wide_shown : words[category];
			memcpy(at, word, wcslen(word) * sizeof *at);
			at += wcslen(word);
		}
	*at = 0;
	return text;
}

/* The one locale with these names. The caller holds the lock. */
static const crt_locale *locale_of_names(const locale_name *const *names)
{
	BOOL plain = TRUE;
	for (int category = 1; category < CATEGORIES; ++category)
		plain &= names[category] == &c_name;
	if (plain)
		return &c_locale;
	for (const crt_locale *made = made_locales; made; made = made->next)
		if (!memcmp(made->names + 1, names + 1, (CATEGORIES - 1) * sizeof *names))
			return made;
	crt_locale *const locale = malloc(sizeof *locale);
	if (!locale)
		return NULL;
	*locale = c_locale;
	for (int category = 1; category < CATEGORIES; ++category) {
		locale->names[category] = names[category];
		locale->inner[category] = names[category]->inner;
		locale->pages[category] = names[category]->page;
		locale->numbers[category] = names[category]->number;
	}
	locale->code_page = locale->pages[CATEGORY_CTYPE];
	if (locale->inner[CATEGORY_CTYPE])
		fill_letters(locale);
	fill_conventions(locale);
	if (locale->inner[CATEGORY_TIME])
		locale->times = times_of(locale->inner[CATEGORY_TIME], locale->pages[CATEGORY_TIME]);
	locale->wide_shown = shown_together(locale);
	locale->shown = kept_narrow(locale->wide_shown, CP_ACP);
	locale->next = made_locales;
	made_locales = locale;
	locales_used = TRUE;
	return locale;
}

/* A locale like another but for a category, or for those that a text of all of them names; those it names wrongly stay. */
static const crt_locale *changed_locale(const crt_locale *base, int category, const char *text, int taken)
{
	static const char *const words[CATEGORIES] = {NULL, "LC_COLLATE", "LC_CTYPE", "LC_MONETARY", "LC_NUMERIC", "LC_TIME"};
	const locale_name *names[CATEGORIES];
	const crt_locale *made = NULL;
	BOOL changed = FALSE;
	memcpy(names, base->names, sizeof names);
	AcquireSRWLockExclusive(&locales_lock);
	if (category == CATEGORY_ALL && !strncmp(text, "LC_", 3)) {
		while (text && *text) {
			const char *const sign = strchr(text, '='), *const end = sign ? strchr(sign, ';') : NULL;
			char word[132];
			int named = 1;
			const size_t length = sign ? end ? (size_t)(end - sign - 1) : strlen(sign + 1) : 0;
			while (named < CATEGORIES && (!sign || strlen(words[named]) != (size_t)(sign - text) || strncmp(words[named], text, (size_t)(sign - text))))
				++named;
			if (named == CATEGORIES || !length || length >= sizeof word) {
				changed = FALSE;
				break;
			}
			memcpy(word, sign + 1, length);
			word[length] = 0;
			const locale_name *const name = name_of(word, taken);
			if (name) {
				names[named] = name;
				changed = TRUE;
			}
			text = end ? end + 1 : NULL;
		}
	} else {
		const locale_name *const name = name_of(text, taken);
		if ((changed = name != NULL))
			for (int at = 1; at < CATEGORIES; ++at)
				if (category == CATEGORY_ALL || category == at)
					names[at] = name;
	}
	if (changed)
		made = locale_of_names(names);
	ReleaseSRWLockExclusive(&locales_lock);
	return made;
}

/* ---- setting ---- */

/* The variables that older programs read themselves tell the program's locale. */
unsigned int raven_lc_codepage = 0;
int raven_mb_cur_max = 1;
__asm__(".section .drectve\n\t.ascii \" -export:__lc_codepage=raven_lc_codepage,DATA -export:__mb_cur_max=raven_mb_cur_max,DATA\"\n\t.text");
extern const unsigned short *raven_crt__pctype;
extern LCID raven_crt___lc_handle[6];
extern unsigned raven_crt___lc_collate_cp;

static const crt_locale *thread_locale(void)
{
	const ErrorState *const state = thread_errors();
	return state->borrowed_locale ? state->borrowed_locale : state->own_locale ? state->own_locale : program_locale;
}

static const crt_locale *locale_borrow(void *given)
{
	ErrorState *const state = thread_errors();
	const crt_locale *const before = state->borrowed_locale;
	if (given)
		state->borrowed_locale = *(const crt_locale *const *)given;
	return before;
}

static void locale_give_back(const crt_locale *before) { thread_errors()->borrowed_locale = before; }

static const crt_locale *set_locale(int category, const char *name, int taken)
{
	if (category < CATEGORY_ALL || category >= CATEGORIES) {
		refuse(22);
		return NULL;
	}
	if (!name)
		return locale_now();
	const crt_locale *const locale = changed_locale(locale_now(), category, name, taken);
	if (!locale)
		return NULL;
	ErrorState *const state = thread_errors();
	if (state->own_locale)
		return state->own_locale = locale;
	program_locale = locale;
	raven_lc_codepage = locale->code_page;
	raven_mb_cur_max = locale->most_bytes;
	raven_crt__pctype = locale->classes;
	raven_crt___lc_collate_cp = locale->pages[CATEGORY_COLLATE];
	memcpy(raven_crt___lc_handle, locale->numbers, sizeof locale->numbers);
	return locale;
}

static char *choose(int category, const char *name, int taken)
{
	const crt_locale *const locale = set_locale(category, name, taken);
	return (char *)(!locale ? NULL : category ? locale->names[category]->shown : locale->shown);
}

static wchar_t *choose_wide(int category, const wchar_t *name, int taken)
{
	char *const narrow = name ? narrowed(name, CP_ACP) : NULL;
	const crt_locale *const locale = name && !narrow ? NULL : set_locale(category, narrow, taken);
	free(narrow);
	return (wchar_t *)(!locale ? NULL : category ? locale->names[category]->wide_shown : locale->wide_shown);
}

CRT char *setlocale(int category, const char *name) { return choose(category, name, NAMES_WITH_UTF8); }
CRT wchar_t *_wsetlocale(int category, const wchar_t *name) { return choose_wide(category, name, NAMES_WITH_UTF8); }
CRT char *raven_msvcrt_setlocale(int category, const char *name) { return choose(category, name, NAMES_IN_WORDS); }
CRT wchar_t *raven_msvcrt__wsetlocale(int category, const wchar_t *name) { return choose_wide(category, name, NAMES_IN_WORDS); }
CRT char *raven_msvcr110_setlocale(int category, const char *name) { return choose(category, name, NAMES_OF_THE_SYSTEM); }
CRT wchar_t *raven_msvcr110__wsetlocale(int category, const wchar_t *name) { return choose_wide(category, name, NAMES_OF_THE_SYSTEM); }

/* A thread has the program's locale (2) until it asks for one of its own (1); asked for either, it hears which it had. */
CRT int _configthreadlocale(int mode)
{
	ErrorState *const state = thread_errors();
	const int before = state->own_locale ? 1 : 2;
	if (mode == 1 && !state->own_locale)
		state->own_locale = program_locale;
	else if (mode == 2)
		state->own_locale = NULL;
	else if (mode != 0 && mode != 1 && mode != -1) {
		refuse(22);
		return -1;
	}
	return before;
}

/* A locale for the functions that take one: the locale, and the classes of multibyte characters, which here are the program's. */
typedef struct { const crt_locale *locale; const void *bytes; } passed_locale;

static void *pass_locale(const crt_locale *locale)
{
	passed_locale *const passed = locale ? calloc(1, sizeof *passed) : NULL;
	if (passed)
		passed->locale = locale;
	return passed;
}

static void *make_locale(int category, const char *name, int taken)
{
	return name && category >= CATEGORY_ALL && category < CATEGORIES ? pass_locale(changed_locale(&c_locale, category, name, taken)) : NULL;
}

static void *make_locale_wide(int category, const wchar_t *name, int taken)
{
	char *const narrow = name ? narrowed(name, CP_ACP) : NULL;
	void *const locale = make_locale(category, narrow, taken);
	free(narrow);
	return locale;
}

CRT void *_create_locale(int category, const char *name) { return make_locale(category, name, NAMES_WITH_UTF8); }
CRT void *_wcreate_locale(int category, const wchar_t *name) { return make_locale_wide(category, name, NAMES_WITH_UTF8); }
CRT void *raven_msvcrt__create_locale(int category, const char *name) { return make_locale(category, name, NAMES_IN_WORDS); }
CRT void *raven_msvcrt__wcreate_locale(int category, const wchar_t *name) { return make_locale_wide(category, name, NAMES_IN_WORDS); }
CRT void *raven_msvcr110__create_locale(int category, const char *name) { return make_locale(category, name, NAMES_OF_THE_SYSTEM); }
CRT void *raven_msvcr110__wcreate_locale(int category, const wchar_t *name) { return make_locale_wide(category, name, NAMES_OF_THE_SYSTEM); }

CRT void _free_locale(void *locale) { free(locale); }
CRT void *_get_current_locale(void) { return pass_locale(locale_now()); }

/* ---- what is said of it ---- */

CRT void *localeconv(void) { return (void *)&locale_now()->conventions; }
CRT int ___mb_cur_max_func(void) { return locale_now()->most_bytes; }
CRT int ___mb_cur_max_l_func(_locale_t locale) { return UNDER(locale, ___mb_cur_max_func()); }
CRT unsigned ___lc_codepage_func(void) { return locale_now()->code_page; }
CRT unsigned ___lc_collate_cp_func(void) { return locale_now()->pages[CATEGORY_COLLATE]; }
CRT wchar_t **___lc_locale_name_func(void) { return (wchar_t **)locale_now()->inner; }
OWN(LCID *, ___lc_handle_func)(void) { return (LCID *)locale_now()->numbers; }
CRT const unsigned short *__pctype_func(void) { return locale_now()->classes; }
OWN(const unsigned short *, __pwctype_func)(void) { return raven_wide_classes + 1; }
/* Locales do not change once made, so nothing has to be locked for the C++ library to read them. */
CRT void _lock_locales(void) {}
CRT void _unlock_locales(void) {}

/* The names as the C++ library asks for them: ":Sun:Sunday:Mon:Monday..." in memory the caller frees. */
#define JOINED_NAMES(name, character) \
	static character *name(const character *const *brief, const character *const *whole, int count) \
	{ \
		size_t size = 1; \
		for (int index = 0; index < count * 2; ++index) { \
			for (const character *at = index % 2 ? whole[index / 2] : brief[index / 2]; *at; ++at) \
				++size; \
			++size; \
		} \
		character *const text = malloc(size * sizeof *text), *to = text; \
		if (!text) \
			return NULL; \
		for (int index = 0; index < count * 2; ++index) { \
			*to++ = ':'; \
			for (const character *at = index % 2 ? whole[index / 2] : brief[index / 2]; *at; ++at) \
				*to++ = *at; \
		} \
		*to = 0; \
		return text; \
	}
JOINED_NAMES(joined_names, char)
JOINED_NAMES(joined_wide_names, wchar_t)

CRT char *_Getdays(void) { return joined_names(locale_now()->times->wday_abbr, locale_now()->times->wday, 7); }
CRT char *_Getmonths(void) { return joined_names(locale_now()->times->month_abbr, locale_now()->times->month, 12); }
CRT wchar_t *_W_Getdays(void) { return joined_wide_names(locale_now()->times->_W_wday_abbr, locale_now()->times->_W_wday, 7); }
CRT wchar_t *_W_Getmonths(void) { return joined_wide_names(locale_now()->times->_W_month_abbr, locale_now()->times->_W_month, 12); }

/* The names and formats of times in memory the caller frees as one block; the texts are the locale's own. */
CRT void *_Gettnames(void)
{
	TimeNames *const names = malloc(sizeof *names);
	if (names)
		*names = *locale_now()->times;
	return names;
}
CRT void *_W_Gettnames(void) { return _Gettnames(); }
