/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven wbemdisp component: the times of the instrumentation, "yyyymmddhhmmss.uuuuuu+zzz" and the spans "ddddddddhhmmss.uuuuuu:000", in parts and
 * as the times of scripts and of files. */
#include "wbemdisp.h"

enum { YEAR, MONTH, DAY, HOURS, MINUTES, SECONDS, MICROSECONDS, UTC, PARTS };

/* Each part's place and length in the text, and the values it may have. */
static const struct {
	int at, length;
	LONG least, most;
} parts[PARTS] = {{0, 4, 0, 9999}, {4, 2, 1, 12}, {6, 2, 1, 31}, {8, 2, 0, 23}, {10, 2, 0, 59}, {12, 2, 0, 59}, {15, 6, 0, 999999}, {22, 3, -720, 720}};

typedef struct {
	thing base;
	LONG values[PARTS];
	BOOL told[PARTS], span;
} date_time;

static void put_digits(WCHAR *at, int length, ULONG value, BOOL told)
{
	while (length--) {
		at[length] = told ? (WCHAR)('0' + value % 10) : '*';
		value /= 10;
	}
}

static HRESULT WINAPI time_get_Value(date_time *self, BSTR *out)
{
	WCHAR text[26];
	int part;
	for (part = 0; part < PARTS; ++part)
		put_digits(text + parts[part].at, parts[part].length, (ULONG)(self->values[part] < 0 ? -self->values[part] : self->values[part]), self->told[part]);
	if (self->span)
		put_digits(text, 8, (ULONG)self->values[DAY], self->told[DAY]);
	text[14] = '.';
	text[21] = self->span ? ':' : self->values[UTC] < 0 ? '-' : '+';
	if (self->span)
		put_digits(text + 22, 3, 0, TRUE);
	text[25] = 0;
	return give_text(out, text);
}

/* Reads digits, or stars for a part that is not told; those of microseconds may end in stars. */
static BOOL read_digits(const WCHAR *at, int length, LONG *value, BOOL *told)
{
	int index, stars = 0;
	*value = 0;
	for (index = 0; index < length; ++index) {
		if (at[index] == '*')
			++stars;
		else if (at[index] < '0' || at[index] > '9' || stars)
			return FALSE;
		*value = *value * 10 + (at[index] == '*' ? 0 : at[index] - '0');
	}
	*told = stars < length;
	return !stars || stars == length || length == 6;
}

static HRESULT WINAPI time_put_Value(date_time *self, BSTR text)
{
	date_time read = *self;
	int part;
	if (!text || lstrlenW(text) != 25 || text[14] != '.' || (text[21] != ':' && text[21] != '+' && text[21] != '-'))
		return tell(wbemErrInvalidSyntax);
	read.span = text[21] == ':';
	for (part = 0; part < PARTS; ++part) {
		if (read.span && (part == YEAR || part == MONTH))
			continue;
		if (read.span && part == DAY ? !read_digits(text, 8, &read.values[DAY], &read.told[DAY]) :
			!read_digits(text + parts[part].at, parts[part].length, &read.values[part], &read.told[part]))
			return tell(wbemErrInvalidSyntax);
		if (part == UTC && text[21] == '-')
			read.values[UTC] = -read.values[UTC];
		if (read.told[part] && !(read.span && part == DAY) && (read.values[part] < parts[part].least || read.values[part] > parts[part].most))
			return tell(wbemErrInvalidSyntax);
	}
	if (read.span) {
		read.values[YEAR] = read.values[MONTH] = read.values[UTC] = 0;
		read.told[YEAR] = read.told[MONTH] = FALSE;
		read.told[UTC] = TRUE;
	}
	CopyMemory(self->values, read.values, sizeof read.values);
	CopyMemory(self->told, read.told, sizeof read.told);
	self->span = read.span;
	return S_OK;
}
