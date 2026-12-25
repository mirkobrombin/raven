/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven oledb32 component: points in time as databases write them, "2026-12-24 18:30:00.5", and as Automation counts them. */
#include "data.h"

static WCHAR *put_digits(WCHAR *out, unsigned value, int count)
{
	int index;
	for (index = count; index--; value /= 10)
		out[index] = (WCHAR)('0' + value % 10);
	return out + count;
}

void moment_to_text(const DBTIMESTAMP *value, BOOL date, BOOL time, WCHAR *out)
{
	if (date) {
		out = put_digits(out, value->year, 4);
		*out++ = '-';
		out = put_digits(out, value->month, 2);
		*out++ = '-';
		out = put_digits(out, value->day, 2);
	}
	if (date && time)
		*out++ = ' ';
	if (time) {
		out = put_digits(out, value->hour, 2);
		*out++ = ':';
		out = put_digits(out, value->minute, 2);
		*out++ = ':';
		out = put_digits(out, value->second, 2);
	}
	if (time && date && value->fraction) {
		*out++ = '.';
		out = put_digits(out, value->fraction, 9);
		while (out[-1] == '0')
			--out;
	}
	*out = 0;
}

static BOOL take_number(const WCHAR **text, int digits, USHORT *out)
{
	unsigned value = 0;
	while (digits--) {
		if (**text < '0' || **text > '9')
			return FALSE;
		value = value * 10 + (*(*text)++ - '0');
	}
	*out = (USHORT)value;
	return TRUE;
}

static BOOL take_time(const WCHAR **text, DBTIMESTAMP *out)
{
	ULONG unit = 100000000;
	if (!take_number(text, 2, &out->hour) || *(*text)++ != ':' || !take_number(text, 2, &out->minute))
		return FALSE;
	if (**text != ':')
		return TRUE;
	++*text;
	if (!take_number(text, 2, &out->second))
		return FALSE;
	if (**text == '.')
		for (++*text; **text >= '0' && **text <= '9'; ++*text, unit /= 10)
			out->fraction += (**text - '0') * unit;
	return TRUE;
}
