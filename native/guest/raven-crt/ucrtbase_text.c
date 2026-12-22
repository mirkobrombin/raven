/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The rest of the text, number and memory functions, and of what a program asks the runtime about itself: fills, bounded collation, error
 * messages, rotations, tables with their own context, aligned blocks, and the handlers it keeps. Included by ucrtbase.c after the parts it
 * takes its helpers from. */

/* ---- fills ---- */

OWN(char *, _strnset)(char *text, int c, size_t count)
{
	for (char *at = text; count-- && *at; ++at)
		*at = (char)c;
	return text;
}

OWN(wchar_t *, _wcsnset)(wchar_t *text, wchar_t c, size_t count)
{
	for (wchar_t *at = text; count-- && *at; ++at)
		*at = c;
	return text;
}

OWN(char *, _strset)(char *text, int c) { return raven_crt__strnset(text, c, (size_t)-1); }
OWN(wchar_t *, _wcsset)(wchar_t *text, wchar_t c) { return raven_crt__wcsnset(text, c, (size_t)-1); }

/* The secure fills empty a buffer whose text does not end inside it. */
OWN(int, _strnset_s)(char *text, size_t size, int c, size_t count)
{
	if (!text || !size || strnlen(text, size) == size) {
		if (text && size)
			*text = 0;
		set_errno(22);
		return 22;
	}
	raven_crt__strnset(text, c, count);
	return 0;
}

OWN(int, _wcsnset_s)(wchar_t *text, size_t size, wchar_t c, size_t count)
{
	if (!text || !size || wcsnlen(text, size) == size) {
		if (text && size)
			*text = 0;
		set_errno(22);
		return 22;
	}
	raven_crt__wcsnset(text, c, count);
	return 0;
}

OWN(int, _wcsset_s)(wchar_t *text, size_t size, wchar_t c) { return raven_crt__wcsnset_s(text, size, c, (size_t)-1); }

/* ---- collation, which is the order of the codes here ---- */

OWN(int, _stricoll)(const char *a, const char *b) { return _stricmp(a, b); }
OWN(int, _strncoll)(const char *a, const char *b, size_t count) { return strncmp(a, b, count); }
OWN(int, _strnicoll)(const char *a, const char *b, size_t count) { return _strnicmp(a, b, count); }
OWN(int, _wcsncoll)(const wchar_t *a, const wchar_t *b, size_t count) { return wcsncmp(a, b, count); }
OWN(int, _wcsnicoll)(const wchar_t *a, const wchar_t *b, size_t count) { return _wcsnicmp(a, b, count); }
OWN(int, _mbsnbcoll)(const unsigned char *a, const unsigned char *b, size_t bytes) { return _mbsnbcmp(a, b, bytes); }
OWN(int, _mbsnbicoll)(const unsigned char *a, const unsigned char *b, size_t bytes) { return _mbsnbicmp(a, b, bytes); }

/* ---- characters ---- */

OWN(int, __isascii)(int c) { return (unsigned)c < 0x80; }
OWN(int, __toascii)(int c) { return c & 0x7f; }
OWN(int, __iscsymf)(int c) { return c == '_' || isalpha(c); }
OWN(int, __iscsym)(int c) { return c == '_' || isalnum(c); }
OWN(int, __iswcsymf)(wint_t c) { return c == '_' || iswalpha(c); }
OWN(int, __iswcsym)(wint_t c) { return c == '_' || iswalnum(c); }
/* The forms that take the letter's case for granted. */
OWN(int, _tolower)(int c) { return c - 'A' + 'a'; }
OWN(int, _toupper)(int c) { return c - 'a' + 'A'; }

OWN(int, wctob)(wint_t c)
{
	char bytes[4];
	const wchar_t wide = (wchar_t)c;
	BOOL replaced = FALSE;
	if (c == 0xffff)
		return -1;
	if (c < 0x80)
		return (int)c;
	return WideCharToMultiByte(CP_ACP, 0, &wide, 1, bytes, sizeof bytes, NULL, &replaced) == 1 && !replaced ? (unsigned char)bytes[0] : -1;
}

/* The two conversions a program can name: 1 to capitals, 2 to small letters. */
OWN(unsigned short, wctrans)(const char *name) { return !strcmp(name, "toupper") ? 1 : !strcmp(name, "tolower") ? 2 : 0; }
OWN(wint_t, towctrans)(wint_t c, unsigned short conversion) { return conversion == 1 ? towupper(c) : towlower(c); }

/* Text up to and including its end; the source pointer follows what was converted, and is cleared once all was. */
OWN(size_t, wcsrtombs)(char *to, const wchar_t **from, size_t count, void *state)
{
	size_t done = 0;
	for (const wchar_t *at = *from;; ++at) {
		char bytes[4];
		BOOL replaced = FALSE;
		const int size = !*at ? 1 : WideCharToMultiByte(CP_ACP, 0, at, 1, bytes, sizeof bytes, NULL, GetACP() == CP_UTF8 ? NULL : &replaced);
		if (size <= 0 || replaced) {
			if (to)
				*from = at;
			set_errno(42);
			return (size_t)-1;
		}
		if (to && done + (size_t)size > count) {
			*from = at;
			return done;
		}
		if (to)
			memcpy(to + done, *at ? bytes : "", (size_t)size);
		if (!*at) {
			if (to)
				*from = NULL;
			return done;
		}
		done += (size_t)size;
	}
}

/* ---- error messages ---- */

/* The message of the last error behind the program's own words, or alone, as a line. */
OWN(char *, _strerror)(const char *words)
{
	static char line[256];
	char *at = line, *const end = line + sizeof line - 2;
	const char *parts[] = {words && *words ? words : "", words && *words ? ": " : "", strerror(*_errno())};
	for (size_t part = 0; part < 3; ++part)
		for (const char *from = parts[part]; *from && at < end; ++from)
			*at++ = *from;
	*at++ = '\n';
	*at = 0;
	return line;
}

OWN(wchar_t *, _wcserror)(int code)
{
	static wchar_t text[128];
	_wcserror_s(text, 128, code);
	return text;
}

OWN(int, __wcserror_s)(wchar_t *buffer, size_t size, const wchar_t *words)
{
	const char *message = strerror(*_errno());
	const size_t length = words && *words ? wcslen(words) : 0, needed = (length ? length + 2 : 0) + strlen(message) + 2;
	if (!buffer || !size) {
		set_errno(22);
		return 22;
	}
	if (needed > size) {
		*buffer = 0;
		set_errno(34);
		return 34;
	}
	if (length) {
		memcpy(buffer, words, length * sizeof *buffer);
		buffer[length] = ':';
		buffer[length + 1] = ' ';
		buffer += length + 2;
	}
	while (*message)
		*buffer++ = (unsigned char)*message++;
	buffer[0] = '\n';
	buffer[1] = 0;
	return 0;
}

OWN(wchar_t *, __wcserror)(const wchar_t *words)
{
	static wchar_t text[256];
	return raven_crt___wcserror_s(text, 256, words) ? NULL : text;
}
