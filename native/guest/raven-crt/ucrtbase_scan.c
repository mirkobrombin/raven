/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Formatted input: one reader for text, streams and the console, which takes a character at a time and gives back the one it does not use.
 * Included by ucrtbase.c after the streams. */

#define SCAN_END (-1)
#define NO_WIDTH 0x7fffffff

CRT int _getche(void);
CRT int _ungetch(int key);
CRT wint_t _getwche(void);
CRT wint_t _ungetwch(wint_t key);
CRT wint_t fgetwc(void *stream);

/* Where characters come from: text of at most `left` characters, a stream, or the console when there is neither. */
typedef struct {
	const void *text;
	size_t left;
	void *stream;
	int wide;
	/* The next character, once somebody looked at it. */
	int seen, next;
	int taken;
} scan_source;

static int scan_fetch(scan_source *from)
{
	int c;
	if (from->text) {
		if (!from->left)
			return SCAN_END;
		c = from->wide ? *(const wchar_t *)from->text : *(const unsigned char *)from->text;
		if (!c)
			return SCAN_END;
		from->text = (const char *)from->text + (from->wide ? sizeof(wchar_t) : 1);
		--from->left;
		return c;
	}
	if (!from->wide)
		return from->stream ? stream_get(from->stream) : _getche();
	c = from->stream ? fgetwc(from->stream) : _getwche();
	return c == 0xffff ? SCAN_END : c;
}

static int scan_look(scan_source *from)
{
	if (!from->seen) {
		from->next = scan_fetch(from);
		from->seen = 1;
	}
	return from->next;
}

static int scan_take(scan_source *from)
{
	const int c = scan_look(from);
	from->seen = 0;
	from->taken += c != SCAN_END;
	return c;
}

/* Leaves the stream before the first character that was not used. */
static void scan_leave(scan_source *from)
{
	if (!from->seen || from->next == SCAN_END || from->text)
		return;
	if (from->stream)
		from->wide ? (void)ungetwc((wint_t)from->next, from->stream) : (void)ungetc(from->next, from->stream);
	else
		from->wide ? (void)_ungetwch((wint_t)from->next) : (void)_ungetch(from->next);
}

/* Bytes above ASCII end nothing, whatever the page has them for. */
static int scan_blank(const scan_source *from, int c) { return c >= 0 && (from->wide ? iswspace((wint_t)c) : c < 0x80 && isspace(c)); }

/* Before a value the locale's own blanks are skipped too. */
static void scan_skip_blanks(scan_source *from)
{
	while (scan_blank(from, scan_look(from)) || (!from->wide && scan_look(from) >= 0 && isspace(scan_look(from))))
		scan_take(from);
}

static int scan_digit(int c, int base)
{
	const int value = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : 99;
	return value < base ? value : -1;
}

/* ---- what conversions store ---- */

typedef struct {
	char *narrow;
	wchar_t *wide;
	size_t room, written;
	/* What is known of a character that takes more bytes. */
	character_state state;
	/* Whether the next byte belongs to a character that was stored. */
	int trail;
} scan_target;

/* Stores a character in the width of the target; false when there is no room for it and for what must follow. */
static int scan_store(scan_target *to, const scan_source *from, int c, size_t after)
{
	char bytes[8] = {(char)c};
	wchar_t wide = (wchar_t)c;
	int length = 1;
	if (to->narrow) {
		if (from->wide && (length = narrow_character(bytes, wide, &to->state)) < 0) {
			/* Left out. */
			return 1;
		}
		if (to->written + (size_t)length + after > to->room)
			return 0;
		for (int at = 0; at < length; ++at)
			to->narrow[to->written++] = bytes[at];
	} else if (to->wide) {
		if (!from->wide) {
			/* The runtime widens the byte itself, with its sign, and passes over the one behind a lead byte. */
			if (to->trail) {
				to->trail = 0;
				return 1;
			}
			to->trail = isleadbyte(c) && locale_now()->code_page != CP_UTF8;
			wide = (wchar_t)(signed char)c;
		}
		if (to->written + 1 + after > to->room)
			return 0;
		to->wide[to->written++] = wide;
	}
	return 1;
}

static void scan_finish(scan_target *to)
{
	if (to->narrow)
		to->narrow[to->written] = 0;
	else if (to->wide)
		to->wide[to->written] = 0;
}

/* A text that does not fit leaves an empty one. */
static void scan_empty(scan_target *to)
{
	to->written = 0;
	if (to->room)
		scan_finish(to);
}

static void store_integer(void *to, int bytes, unsigned long long value)
{
	switch (bytes) {
	case 1: *(char *)to = (char)value; break;
	case 2: *(short *)to = (short)value; break;
	case 8: *(long long *)to = (long long)value; break;
	default: *(int *)to = (int)value; break;
	}
}

/* ---- numbers ---- */

static int read_integer(scan_source *from, int base, int width, unsigned long long *out)
{
	unsigned long long value = 0;
	int negative = 0, digits = 0, digit;
	const int sign = scan_look(from);
	if (width && (sign == '-' || sign == '+')) {
		negative = sign == '-';
		scan_take(from);
		--width;
	}
	if ((base == 0 || base == 16) && width && scan_look(from) == '0') {
		scan_take(from);
		--width;
		++digits;
		if (width && (scan_look(from) == 'x' || scan_look(from) == 'X')) {
			scan_take(from);
			--width;
			digits = 0;
			base = 16;
		} else if (!base)
			base = 8;
	}
	if (!base)
		base = 10;
	for (; width && (digit = scan_digit(scan_look(from), base)) >= 0; --width, ++digits) {
		value = value * (unsigned)base + (unsigned)digit;
		scan_take(from);
	}
	*out = negative ? 0 - value : value;
	return digits;
}

/* A number as strtod reads it, or infinity and not-a-number by name. */
static int read_float(scan_source *from, int width, double *out)
{
	wchar_t field[900];
	const wchar_t dot = decimal_point();
	size_t length = 0, used = 0;
	int negative = 0, exponent = 0, point = 0, base = 10;
	const int sign = scan_look(from);
#define KEEP() (field[length++] = (wchar_t)scan_take(from), --width)
#define MORE() (width && length + 1 < sizeof field / sizeof *field)
	if (width && (sign == '-' || sign == '+')) {
		negative = sign == '-';
		scan_take(from);
		--width;
	}
	int c = scan_look(from);
	if ((c | 0x20) == 'i' || (c | 0x20) == 'n') {
		const char *const name = (c | 0x20) == 'i' ? "infinity" : "nan";
		for (int at = 0; MORE() && name[at] && (scan_look(from) | 0x20) == name[at]; ++at)
			KEEP();
	} else {
		if (c == '0' && MORE()) {
			KEEP();
			if (MORE() && (scan_look(from) | 0x20) == 'x') {
				KEEP();
				base = 16;
			}
		}
		for (; MORE(); KEEP()) {
			c = scan_look(from);
			if (!exponent && c == dot && !point)
				point = 1;
			else if (!exponent && length && (c | 0x20) == (base == 16 ? 'p' : 'e')) {
				KEEP();
				exponent = 1;
				if (!MORE() || (scan_look(from) != '+' && scan_look(from) != '-' && scan_digit(scan_look(from), 10) < 0))
					break;
			} else if (scan_digit(c, exponent ? 10 : base) < 0)
				break;
		}
	}
#undef KEEP
#undef MORE
	field[length] = 0;
	const double value = float_read(field, &used);
	*out = negative ? -value : value;
	return used != 0;
}

/* ---- the format ---- */

/* The bytes of an integer by the letters before its conversion; `letters` moves past them. */
static int integer_size(const wchar_t **letters, int *size)
{
	const wchar_t *at = *letters;
	int bytes = 4;
	*size = 0;
	if (at[0] == 'h') {
		*size = -1;
		bytes = at[1] == 'h' ? 1 : 2;
		at += at[1] == 'h' ? 2 : 1;
	} else if (at[0] == 'l' || at[0] == 'w') {
		*size = 1;
		bytes = at[0] == 'l' && at[1] == 'l' ? 8 : 4;
		at += at[0] == 'l' && at[1] == 'l' ? 2 : 1;
	} else if (at[0] == 'I' && at[1] == '6' && at[2] == '4') {
		bytes = 8;
		at += 3;
	} else if (at[0] == 'I' && at[1] == '3' && at[2] == '2')
		at += 3;
	else if (at[0] == 'I' || at[0] == 'z' || at[0] == 't') {
		bytes = sizeof(size_t);
		++at;
	} else if (at[0] == 'L' || at[0] == 'j') {
		*size = 1;
		bytes = 8;
		++at;
	}
	*letters = at;
	return bytes;
}

static int in_set(const wchar_t *set, const wchar_t *end, int c)
{
	for (const wchar_t *at = set; at < end; ++at)
		if (at + 2 < end && at[1] == '-') {
			const wchar_t low = at[0] < at[2] ? at[0] : at[2], high = at[0] < at[2] ? at[2] : at[0];
			if (c >= low && c <= high)
				return 1;
			at += 2;
		} else if (*at == c)
			return 1;
	return 0;
}

/* Reads what the format asks for. With `narrow` set, strings without a size are narrow ones, as sscanf's are. With `secure`, the room of
 * each string follows it. */
static int scan_format(scan_source *from, const wchar_t *format, va_list arguments, int narrow, int secure)
{
	int assigned = 0, converted = 0;
	while (*format) {
		wchar_t c = *format++;
		if (iswspace(c)) {
			scan_skip_blanks(from);
			continue;
		}
		if (c != '%' || *format == '%') {
			if (c == '%') {
				++format;
				scan_skip_blanks(from);
			}
			if (scan_look(from) == SCAN_END)
				return converted ? assigned : SCAN_END;
			if (scan_look(from) != c)
				return assigned;
			scan_take(from);
			continue;
		}
		const int store = *format != '*';
		int width = 0, size;
		format += !store;
		for (; *format >= '0' && *format <= '9'; ++format)
			width = width * 10 + (*format - '0');
		const int bytes = integer_size(&format, &size);
		if (!(c = *format))
			return assigned;
		++format;
		if (c == 'n') {
			if (store)
				store_integer(va_arg(arguments, void *), bytes, (unsigned long long)from->taken);
			continue;
		}
		const int text = c == 's' || c == 'S' || c == 'c' || c == 'C' || c == '[';
		if (c != 'c' && c != 'C' && c != '[')
			scan_skip_blanks(from);
		if (scan_look(from) == SCAN_END)
			return converted ? assigned : SCAN_END;
		if (text) {
			const int own = c == 'S' || c == 'C' ? !narrow : narrow, one = c == 'c' || c == 'C';
			const wchar_t *set = NULL, *end = NULL;
			void *const place = store ? va_arg(arguments, void *) : NULL;
			scan_target to = {.room = store && secure ? va_arg(arguments, unsigned) : (size_t)-1 / 2};
			int inverted = 0, first = 1;
			if (size < 0 || (!size && own))
				to.narrow = place;
			else
				to.wide = place;
			if (c == '[') {
				inverted = *format == '^';
				format += inverted;
				set = format;
				format += *format == ']';
				while (*format && *format != ']')
					++format;
				end = format;
				format += *format == ']';
			}
			for (int left = width ? width : one ? 1 : NO_WIDTH; left; --left, first = 0) {
				const int next = scan_look(from);
				if (next == SCAN_END || (set ? in_set(set, end, next) == inverted : !one && scan_blank(from, next)))
					break;
				if (!scan_store(&to, from, next, !one)) {
					scan_empty(&to);
					set_errno(12);
					return assigned;
				}
				scan_take(from);
			}
			if (first)
				return assigned;
			if (!one)
				scan_finish(&to);
		} else if (c == 'e' || c == 'f' || c == 'g' || c == 'a' || c == 'E' || c == 'F' || c == 'G' || c == 'A') {
			double value;
			if (!read_float(from, width ? width : NO_WIDTH, &value))
				return assigned;
			if (store && size > 0)
				*va_arg(arguments, double *) = value;
			else if (store)
				*va_arg(arguments, float *) = (float)value;
		} else {
			const int base = c == 'x' || c == 'X' || c == 'p' ? 16 : c == 'o' ? 8 : c == 'i' ? 0 : c == 'd' || c == 'u' ? 10 : -1;
			unsigned long long value;
			if (base < 0 || !read_integer(from, base, width ? width : NO_WIDTH, &value))
				return assigned;
			if (store)
				store_integer(va_arg(arguments, void *), c == 'p' ? (int)sizeof(void *) : bytes, value);
		}
		assigned += store;
		converted = 1;
	}
	return assigned;
}

#define SCANF_SECURE 1ULL

static int scan_from(scan_source *from, const void *format, va_list arguments, unsigned long long options)
{
	wchar_t near_format[128], *copy = NULL;
	const wchar_t *wide = format;
	if (!format || (!from->text && !from->stream && from->left)) {
		set_errno(22);
		return SCAN_END;
	}
	if (!from->wide) {
		const size_t length = strlen(format);
		wide = copy = length < sizeof near_format / sizeof *near_format ? near_format : malloc((length + 1) * sizeof *copy);
		if (!copy)
			return SCAN_END;
		for (size_t at = 0; at <= length; ++at)
			copy[at] = ((const unsigned char *)format)[at];
	}
	const int result = scan_format(from, wide, arguments, !from->wide, (options & SCANF_SECURE) != 0);
	scan_leave(from);
	if (copy != near_format)
		free(copy);
	return result;
}

/* ---- the common entry points ---- */

CRT int __stdio_common_vsscanf(unsigned long long options, const char *input, size_t count, const char *format, void *locale, va_list arguments)
{
	scan_source from = {.text = input, .left = count ? count : !input};
	return UNDER(locale, scan_from(&from, format, arguments, options));
}

CRT int __stdio_common_vswscanf(unsigned long long options, const wchar_t *input, size_t count, const wchar_t *format, void *locale, va_list arguments)
{
	scan_source from = {.text = input, .left = count ? count : !input, .wide = 1};
	return UNDER(locale, scan_from(&from, format, arguments, options));
}

CRT int __stdio_common_vfscanf(unsigned long long options, void *stream, const char *format, void *locale, va_list arguments)
{
	scan_source from = {.stream = stream, .left = !stream};
	return UNDER(locale, scan_from(&from, format, arguments, options));
}

CRT int __stdio_common_vfwscanf(unsigned long long options, void *stream, const wchar_t *format, void *locale, va_list arguments)
{
	scan_source from = {.stream = stream, .left = !stream, .wide = 1};
	return UNDER(locale, scan_from(&from, format, arguments, options));
}

CRT int __conio_common_vcscanf(unsigned long long options, const char *format, void *locale, va_list arguments)
{
	scan_source from = {0};
	return UNDER(locale, scan_from(&from, format, arguments, options));
}

CRT int __conio_common_vcwscanf(unsigned long long options, const wchar_t *format, void *locale, va_list arguments)
{
	scan_source from = {.wide = 1};
	return UNDER(locale, scan_from(&from, format, arguments, options));
}

CRT int vsscanf(const char *input, const char *format, va_list arguments) { return __stdio_common_vsscanf(0, input, (size_t)-1, format, NULL, arguments); }
CRT int vswscanf(const wchar_t *input, const wchar_t *format, va_list arguments)
{
	return __stdio_common_vswscanf(0, input, (size_t)-1, format, NULL, arguments);
}

/* The functions with their arguments after the format. */
#define SCANS(name, source, character, common, options, ...) \
	CRT int name(source, const character *format, ...) \
	{ \
		va_list arguments; \
		va_start(arguments, format); \
		const int result = common(options, __VA_ARGS__, format, NULL, arguments); \
		va_end(arguments); \
		return result; \
	}
SCANS(sscanf, const char *input, char, __stdio_common_vsscanf, 0, input, (size_t)-1)
SCANS(sscanf_s, const char *input, char, __stdio_common_vsscanf, SCANF_SECURE, input, (size_t)-1)
SCANS(swscanf, const wchar_t *input, wchar_t, __stdio_common_vswscanf, 0, input, (size_t)-1)
SCANS(swscanf_s, const wchar_t *input, wchar_t, __stdio_common_vswscanf, SCANF_SECURE, input, (size_t)-1)
SCANS(fscanf, void *stream, char, __stdio_common_vfscanf, 0, stream)
#undef SCANS
