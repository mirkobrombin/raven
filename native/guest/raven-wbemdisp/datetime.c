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

static HRESULT set_part(date_time *self, int part, LONG value)
{
	const LONG most = self->span && part == DAY ? 99999999 : parts[part].most, least = self->span && part == DAY ? 0 : parts[part].least;
	if (value < least || value > most)
		return tell(wbemErrValueOutOfRange);
	self->values[part] = value;
	self->told[part] = TRUE;
	return S_OK;
}

#define PART(name, part) \
	static HRESULT WINAPI time_get_##name(date_time *self, LONG *out) { return *out = self->values[part], S_OK; } \
	static HRESULT WINAPI time_put_##name(date_time *self, LONG value) { return set_part(self, part, value); } \
	static HRESULT WINAPI time_get_##name##Specified(date_time *self, VARIANT_BOOL *out) { return *out = self->told[part] ? VARIANT_TRUE : VARIANT_FALSE, S_OK; } \
	static HRESULT WINAPI time_put_##name##Specified(date_time *self, VARIANT_BOOL on) { return self->told[part] = on != VARIANT_FALSE, S_OK; }

PART(Year, YEAR)
PART(Month, MONTH)
PART(Day, DAY)
PART(Hours, HOURS)
PART(Minutes, MINUTES)
PART(Seconds, SECONDS)
PART(Microseconds, MICROSECONDS)
PART(UTC, UTC)

static HRESULT WINAPI time_get_IsInterval(date_time *self, VARIANT_BOOL *out) { return *out = self->span ? VARIANT_TRUE : VARIANT_FALSE, S_OK; }

static HRESULT WINAPI time_put_IsInterval(date_time *self, VARIANT_BOOL on)
{
	self->span = on != VARIANT_FALSE;
	if (!self->span && !self->values[DAY])
		self->values[DAY] = 1;
	return S_OK;
}

static const LONGLONG units = 10000000, minute_units = 600000000LL, day_units = 864000000000LL;

/* The time as a file's, in the time of the world or of this place. */
static HRESULT to_units(date_time *self, BOOL local, LONGLONG *out)
{
	SYSTEMTIME fields = {0};
	FILETIME moment, there;
	ULARGE_INTEGER value;
	if (self->span) {
		*out = self->values[DAY] * day_units + self->values[HOURS] * 60 * minute_units + self->values[MINUTES] * minute_units + self->values[SECONDS] * units +
			self->values[MICROSECONDS] * 10;
		return S_OK;
	}
	fields.wYear = (WORD)self->values[YEAR];
	fields.wMonth = (WORD)self->values[MONTH];
	fields.wDay = (WORD)self->values[DAY];
	fields.wHour = (WORD)self->values[HOURS];
	fields.wMinute = (WORD)self->values[MINUTES];
	fields.wSecond = (WORD)self->values[SECONDS];
	if (!SystemTimeToFileTime(&fields, &moment))
		return tell(WBEM_E_FAILED);
	value.LowPart = moment.dwLowDateTime;
	value.HighPart = moment.dwHighDateTime;
	value.QuadPart += (ULONGLONG)(self->values[MICROSECONDS] * 10LL - self->values[UTC] * minute_units);
	if (local) {
		SYSTEMTIME world, here;
		moment.dwLowDateTime = value.LowPart;
		moment.dwHighDateTime = value.HighPart;
		/* By the rules of that day, not of today. */
		if (!FileTimeToSystemTime(&moment, &world) || !SystemTimeToTzSpecificLocalTime(NULL, &world, &here) || !SystemTimeToFileTime(&here, &there))
			return tell(WBEM_E_FAILED);
		value.LowPart = there.dwLowDateTime;
		value.HighPart = there.dwHighDateTime;
	}
	*out = (LONGLONG)value.QuadPart;
	return S_OK;
}

static HRESULT from_units(date_time *self, LONGLONG from, BOOL local)
{
	ULARGE_INTEGER value;
	FILETIME moment, world_time;
	SYSTEMTIME fields, world;
	LONG offset = 0;
	int part;
	value.QuadPart = (ULONGLONG)from;
	moment.dwLowDateTime = value.LowPart;
	moment.dwHighDateTime = value.HighPart;
	if (from < 0 || !FileTimeToSystemTime(&moment, &fields))
		return tell(wbemErrValueOutOfRange);
	if (local && TzSpecificLocalTimeToSystemTime(NULL, &fields, &world) && SystemTimeToFileTime(&world, &world_time)) {
		ULARGE_INTEGER there;
		there.LowPart = world_time.dwLowDateTime;
		there.HighPart = world_time.dwHighDateTime;
		offset = (LONG)((from / units - (LONGLONG)(there.QuadPart / (ULONGLONG)units)) / 60);
	}
	self->span = FALSE;
	self->values[YEAR] = fields.wYear;
	self->values[MONTH] = fields.wMonth;
	self->values[DAY] = fields.wDay;
	self->values[HOURS] = fields.wHour;
	self->values[MINUTES] = fields.wMinute;
	self->values[SECONDS] = fields.wSecond;
	self->values[MICROSECONDS] = (LONG)(from % units / 10);
	self->values[UTC] = offset;
	for (part = 0; part < PARTS; ++part)
		self->told[part] = TRUE;
	return S_OK;
}

/* Days of scripts begin on 30 December 1899. */
static const LONGLONG first_day = 94353120000000000LL;

static HRESULT WINAPI time_GetVarDate(date_time *self, VARIANT_BOOL local, DATE *out)
{
	LONGLONG value;
	const HRESULT status = to_units(self, local != VARIANT_FALSE, &value);
	*out = 0;
	if (FAILED(status))
		return status;
	if (self->span)
		*out = (double)value / (double)day_units;
	else {
		const LONGLONG since = value - first_day, day = since >= 0 ? since / day_units : -((-since + day_units - 1) / day_units);
		const double rest = (double)(since - day * day_units) / (double)day_units;
		/* Before that day the hours still count forward. */
		*out = day >= 0 ? (double)day + rest : (double)day - rest;
	}
	return S_OK;
}

static HRESULT WINAPI time_SetVarDate(date_time *self, DATE from, VARIANT_BOOL local)
{
	const LONGLONG day = (LONGLONG)from;
	const double rest = from >= 0 ? from - (double)day : (double)day - from;
	/* Scripts tell times to the second. */
	const LONGLONG seconds = (LONGLONG)(rest * 86400.0 + 0.5);
	return from_units(self, first_day + day * day_units + seconds * units, local != VARIANT_FALSE);
}

static HRESULT WINAPI time_GetFileTime(date_time *self, VARIANT_BOOL local, BSTR *out)
{
	WCHAR text[24];
	LONGLONG value;
	int at = ARRAYSIZE(text) - 1;
	const HRESULT status = to_units(self, local != VARIANT_FALSE, &value);
	*out = NULL;
	if (FAILED(status))
		return status;
	text[at] = 0;
	do
		text[--at] = (WCHAR)('0' + value % 10);
	while (value /= 10);
	return give_text(out, text + at);
}

static HRESULT WINAPI time_SetFileTime(date_time *self, BSTR text, VARIANT_BOOL local)
{
	LONGLONG value = 0;
	const WCHAR *at = text ? text : L"";
	if (!*at)
		return tell(wbemErrInvalidSyntax);
	for (; *at; ++at) {
		if (*at < '0' || *at > '9')
			return tell(wbemErrInvalidSyntax);
		if (value > (0x7fffffffffffffffLL - 9) / 10)
			return tell(wbemErrValueOutOfRange);
		value = value * 10 + (*at - '0');
	}
	return from_units(self, value, local != VARIANT_FALSE);
}

#define PART_METHODS(name) time_get_##name, time_put_##name, time_get_##name##Specified, time_put_##name##Specified
static const void *const time_methods[] = {BASE, time_get_Value, time_put_Value, PART_METHODS(Year), PART_METHODS(Month), PART_METHODS(Day), PART_METHODS(Hours),
	PART_METHODS(Minutes), PART_METHODS(Seconds), PART_METHODS(Microseconds), PART_METHODS(UTC), time_get_IsInterval, time_put_IsInterval, time_GetVarDate,
	time_SetVarDate, time_GetFileTime, time_SetFileTime};
#define PART_MEMBERS(name, place, id) \
	{name, place, GET, "", 'l', 0, id}, {name, place + 1, PUT, "l", 0, 0, id}, {name L"Specified", place + 2, GET, "", 'b', 0, id + 1}, \
		{name L"Specified", place + 3, PUT, "b", 0, 0, id + 1}
static const member time_members[] = {{L"Value", 7, GET, "", 's'}, {L"Value", 8, PUT, "s"}, PART_MEMBERS(L"Year", 9, 1), PART_MEMBERS(L"Month", 13, 3),
	PART_MEMBERS(L"Day", 17, 5), PART_MEMBERS(L"Hours", 21, 7), PART_MEMBERS(L"Minutes", 25, 9), PART_MEMBERS(L"Seconds", 29, 11),
	PART_MEMBERS(L"Microseconds", 33, 13), PART_MEMBERS(L"UTC", 37, 15), {L"IsInterval", 41, GET, "", 'b', 0, 17}, {L"IsInterval", 42, PUT, "b", 0, 0, 17},
	{L"GetVarDate", 43, METHOD, "o", 'd', 1, 18}, {L"SetVarDate", 44, METHOD, "do", 0, 1, 19}, {L"GetFileTime", 45, METHOD, "o", 's', 1, 20},
	{L"SetFileTime", 46, METHOD, "so", 0, 1, 21}};
static const thing_kind time_kind = KIND(SWbemDateTime, time_members, NULL, NULL, L"Value");

HRESULT datetime_create(IDispatch **out)
{
	date_time *const made = thing_new(sizeof *made, time_methods, &time_kind);
	int part;
	*out = (IDispatch *)made;
	if (!made)
		return E_OUTOFMEMORY;
	for (part = 0; part < PARTS; ++part)
		made->told[part] = TRUE;
	made->values[MONTH] = made->values[DAY] = 1;
	return S_OK;
}
