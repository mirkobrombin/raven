/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven ntdll component: moments as 100 nanosecond steps since 1601, as dates, and as seconds since 1970 and 1980. */
#include "ntdll_private.h"

typedef struct {
	SHORT Year, Month, Day, Hour, Minute, Second, Milliseconds, Weekday;
} TIME_FIELDS;

#define PER_MILLISECOND 10000LL
#define PER_SECOND 10000000LL
#define DAY_SECONDS 86400LL
#define TO_1970 11644473600LL
#define TO_1980 11960006400LL

static BOOL leap(int year)
{
	return !(year % 4) && (year % 100 || !(year % 400));
}

static int month_days(int year, int month)
{
	static const BYTE days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
	return days[month - 1] + (month == 2 && leap(year));
}

/* The days from the first of January 1601 to that of a year. */
static LONGLONG days_before(int year)
{
	const LONGLONG past = year - 1601;
	return past * 365 + past / 4 - past / 100 + past / 400;
}

NATIVE(void) RtlTimeToTimeFields(const LARGE_INTEGER *time, TIME_FIELDS *fields)
{
	const LONGLONG seconds = time->QuadPart / PER_SECOND, day = seconds / DAY_SECONDS, rest = seconds % DAY_SECONDS;
	int year = 1601 + (int)(day * 400 / 146097), month = 1;
	while (days_before(year + 1) <= day)
		++year;
	while (days_before(year) > day)
		--year;
	int left = (int)(day - days_before(year));
	while (left >= month_days(year, month))
		left -= month_days(year, month++);
	fields->Year = (SHORT)year;
	fields->Month = (SHORT)month;
	fields->Day = (SHORT)(left + 1);
	fields->Hour = (SHORT)(rest / 3600);
	fields->Minute = (SHORT)(rest / 60 % 60);
	fields->Second = (SHORT)(rest % 60);
	fields->Milliseconds = (SHORT)(time->QuadPart % PER_SECOND / PER_MILLISECOND);
	/* 1601 began on a Monday. */
	fields->Weekday = (SHORT)((day + 1) % 7);
}

NATIVE(BOOLEAN) RtlTimeFieldsToTime(const TIME_FIELDS *fields, LARGE_INTEGER *time)
{
	if (fields->Year < 1601 || fields->Month < 1 || fields->Month > 12 || fields->Day < 1 || fields->Day > month_days(fields->Year, fields->Month) ||
		fields->Hour < 0 || fields->Hour > 23 || fields->Minute < 0 || fields->Minute > 59 || fields->Second < 0 || fields->Second > 59 ||
		fields->Milliseconds < 0 || fields->Milliseconds > 999)
		return FALSE;
	LONGLONG day = days_before(fields->Year) + fields->Day - 1;
	for (int month = 1; month < fields->Month; ++month)
		day += month_days(fields->Year, month);
	time->QuadPart = ((day * DAY_SECONDS + fields->Hour * 3600 + fields->Minute * 60 + fields->Second) * 1000 + fields->Milliseconds) * PER_MILLISECOND;
	return TRUE;
}

/* A span of time, whose days are counted whole. */
NATIVE(void) RtlTimeToElapsedTimeFields(const LARGE_INTEGER *time, TIME_FIELDS *fields)
{
	const LONGLONG seconds = time->QuadPart / PER_SECOND, rest = seconds % DAY_SECONDS;
	ZeroMemory(fields, sizeof *fields);
	fields->Day = (SHORT)(seconds / DAY_SECONDS);
	fields->Hour = (SHORT)(rest / 3600);
	fields->Minute = (SHORT)(rest / 60 % 60);
	fields->Second = (SHORT)(rest % 60);
	fields->Milliseconds = (SHORT)(time->QuadPart % PER_SECOND / PER_MILLISECOND);
}

static BOOLEAN seconds_since(const LARGE_INTEGER *time, LONGLONG start, ULONG *seconds)
{
	const LONGLONG since = time->QuadPart / PER_SECOND - start;
	if (since < 0 || since > 0xffffffffLL)
		return FALSE;
	*seconds = (ULONG)since;
	return TRUE;
}

NATIVE(BOOLEAN) RtlTimeToSecondsSince1970(const LARGE_INTEGER *time, ULONG *seconds)
{
	return seconds_since(time, TO_1970, seconds);
}
