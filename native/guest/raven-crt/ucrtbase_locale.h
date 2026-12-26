/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The locale the runtime's functions work in. A locale never changes and is never freed once made: setting one points the program or the
 * thread at another, so what a function handed out of it, such as the names of the days, stays valid. */
#ifndef RAVEN_UCRTBASE_LOCALE_H
#define RAVEN_UCRTBASE_LOCALE_H

enum { CATEGORY_ALL, CATEGORY_COLLATE, CATEGORY_CTYPE, CATEGORY_MONETARY, CATEGORY_NUMERIC, CATEGORY_TIME, CATEGORIES };

typedef struct {
	char *decimal_point, *thousands_sep, *grouping, *int_curr_symbol, *currency_symbol, *mon_decimal_point, *mon_thousands_sep, *mon_grouping,
		*positive_sign, *negative_sign;
	char int_frac_digits, frac_digits, p_cs_precedes, p_sep_by_space, n_cs_precedes, n_sep_by_space, p_sign_posn, n_sign_posn;
	wchar_t *w_decimal_point, *w_thousands_sep, *w_int_curr_symbol, *w_currency_symbol, *w_mon_decimal_point, *w_mon_thousands_sep,
		*w_positive_sign, *w_negative_sign;
} LocaleConventions;

/* The names and formats of times in the layout of the CRT's __lc_time_data, which programs hand back as they got it, and after them the code
 * page of the narrow ones. */
typedef struct {
	const char *wday_abbr[7], *wday[7], *month_abbr[12], *month[12], *ampm[2], *ww_sdatefmt, *ww_ldatefmt, *ww_timefmt;
	int ww_caltype;
	long refcount;
	const wchar_t *_W_wday_abbr[7], *_W_wday[7], *_W_month_abbr[12], *_W_month[12], *_W_ampm[2], *_W_ww_sdatefmt, *_W_ww_ldatefmt,
		*_W_ww_timefmt, *_W_ww_locale_name;
	unsigned page;
} TimeNames;

/* What a name given to setlocale stands for: the name it tells, the system's name, nothing for the C locale, its code page and its number. */
typedef struct locale_name {
	struct locale_name *next;
	const char *asked, *shown;
	const wchar_t *wide_shown, *inner;
	unsigned page;
	LCID number;
	/* Named as the system names its locales, "it-IT", and not in words. */
	BOOL by_system;
} locale_name;

typedef struct crt_locale {
	/* The start is what the public headers show of it: the classes of the bytes, the bytes of the longest character, and the code page, which
	 * is zero for the C locale. */
	const unsigned short *classes;
	int most_bytes;
	unsigned code_page;
	struct crt_locale *next;
	/* By category; the first of the arrays is for none of them. */
	const locale_name *names[CATEGORIES];
	const wchar_t *inner[CATEGORIES];
	unsigned pages[CATEGORIES];
	LCID numbers[CATEGORIES];
	/* The name of all of them together. */
	const char *shown;
	const wchar_t *wide_shown;
	unsigned short class_table[257];
	unsigned char lower[256], upper[256];
	LocaleConventions conventions;
	const TimeNames *times;
} crt_locale;

/* Whether anything but the C locale was ever asked for; until then nobody looks for the thread's. */
static BOOL locales_used;
static const crt_locale c_locale;
static const TimeNames c_times;
static const crt_locale *thread_locale(void);
static inline const crt_locale *locale_now(void) { return locales_used ? thread_locale() : &c_locale; }

/* A function that is given a locale works in it until it returns; without one it works in the current one. */
static const crt_locale *locale_borrow(void *given);
static void locale_give_back(const crt_locale *before);
#define UNDER(locale, call) ({ \
		const crt_locale *const before_ = locale_borrow(locale); \
		__typeof__(call) result_ = (call); \
		locale_give_back(before_); \
		result_; \
	})

static inline wchar_t decimal_point(void) { return *locale_now()->conventions.w_decimal_point; }

/* One character from the bytes of the locale and back: the bytes taken or written, -1 for none, and -2 for bytes that end inside one. */
typedef struct { unsigned long lead; unsigned short seen, awaited; } character_state;
static int widen_character(wchar_t *wide, const char *bytes, size_t count, character_state *state);
static int narrow_character(char *bytes, wchar_t wide, character_state *state);
/* The same for UTF-8 whatever the locale. */
static int read_utf8(unsigned *out, const char *bytes, size_t count, character_state *state);
static int encode_utf8(char *bytes, wchar_t wide, character_state *state);
/* A whole text into the code page of a category; the caller frees it. */
static char *narrowed(const wchar_t *text, unsigned page);
int mbtowc(wchar_t *wide, const char *bytes, size_t count);
int swprintf_s(wchar_t *buffer, size_t size, const wchar_t *text, ...);

#endif
