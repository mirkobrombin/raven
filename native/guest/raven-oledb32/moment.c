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

/* "2026-12-24", "18:30:00", both with a blank or a T between them, or the same with the marks of ODBC around: {ts '...'}. */
static BOOL take_moment(const WCHAR *text, DBTIMESTAMP *out)
{
	const BOOL marked = *text == '{';
	USHORT year;
	if (marked) {
		while (*text && *text != '\'')
			++text;
		if (*text)
			++text;
	}
	ZeroMemory(out, sizeof *out);
	if (lstrlenW(text) >= 10 && text[4] == '-') {
		if (!take_number(&text, 4, &year) || *text++ != '-' || !take_number(&text, 2, &out->month) || *text++ != '-' || !take_number(&text, 2, &out->day))
			return FALSE;
		out->year = (SHORT)year;
		if ((*text == ' ' || *text == 'T') && !take_time((++text, &text), out))
			return FALSE;
	} else {
		SYSTEMTIME today;
		GetLocalTime(&today);
		if (!take_time(&text, out))
			return FALSE;
		out->year = (SHORT)today.wYear;
		out->month = today.wMonth;
		out->day = today.wDay;
	}
	if (marked && *text == '\'')
		++text;
	if (marked && *text == '}')
		++text;
	while (*text == ' ')
		++text;
	return !*text && out->month >= 1 && out->month <= 12 && out->day >= 1 && out->day <= 31 && out->hour < 24 && out->minute < 60 && out->second < 60;
}

BOOL text_to_moment(const WCHAR *text, DBTIMESTAMP *out)
{
	DATE date;
	while (*text == ' ')
		++text;
	if (take_moment(text, out))
		return TRUE;
	return SUCCEEDED(VarDateFromStr(text, LOCALE_USER_DEFAULT, 0, &date)) && date_to_moment(date, out);
}

BOOL date_to_moment(DATE date, DBTIMESTAMP *out)
{
	SYSTEMTIME time;
	const double day = date < 0 ? -date : date;
	/* The part of a day behind the point counts forward for dates before 1900, too. */
	const double part = (day - (double)(LONGLONG)day) * 86400000.0;
	const DWORD thousandths = (DWORD)(part + 0.5) % 1000;
	if (!VariantTimeToSystemTime(date - (date < 0 ? -1 : 1) * (thousandths / 86400000.0), &time))
		return FALSE;
	*out = (DBTIMESTAMP){(SHORT)time.wYear, time.wMonth, time.wDay, time.wHour, time.wMinute, time.wSecond, thousandths * 1000000};
	return TRUE;
}

BOOL moment_to_date(const DBTIMESTAMP *value, DATE *out)
{
	SYSTEMTIME time = {(WORD)value->year, value->month, 0, value->day, value->hour, value->minute, value->second, 0};
	if (!SystemTimeToVariantTime(&time, out))
		return FALSE;
	*out += (*out < 0 ? -1 : 1) * (value->fraction / 1000000) / 86400000.0;
	return TRUE;
}
