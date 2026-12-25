/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* When a trigger starts its task: on which days, how often on each, and the words that say so. */
#include "mstask.h"

#define TICKS_IN_MINUTE 600000000ll
/* A day that a trigger waits for longer than a leap year in a century that has none does not come. */
#define MOST_DAYS (366 * 9)
#define LEAP_YEAR 2000

INT64 minutes_of(const SYSTEMTIME *time)
{
	FILETIME ticks;
	if (!SystemTimeToFileTime(time, &ticks))
		return NO_TIME;
	return ((INT64)ticks.dwHighDateTime << 32 | ticks.dwLowDateTime) / TICKS_IN_MINUTE;
}

void time_of(INT64 minutes, SYSTEMTIME *out)
{
	const INT64 ticks = minutes * TICKS_IN_MINUTE;
	const FILETIME time = {(DWORD)ticks, (DWORD)(ticks >> 32)};
	FileTimeToSystemTime(&time, out);
}

static INT64 day_of(WORD year, WORD month, WORD day)
{
	const SYSTEMTIME time = {.wYear = year, .wMonth = month, .wDay = day};
	const INT64 minutes = minutes_of(&time);
	return minutes == NO_TIME ? NO_TIME : minutes / MINUTES_IN_DAY;
}

static UINT days_in_month(UINT year, UINT month)
{
	static const BYTE days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
	return days[month - 1] + (month == 2 && !(year % 4) && (year % 100 || !(year % 400)));
}

BOOL is_date(WORD year, WORD month, WORD day) { return month && month <= 12 && day && day <= days_in_month(year, month); }

BOOL has_days(const TASK_TRIGGER *of)
{
	const MONTHLYDATE *const date = &of->Type.MonthlyDate;
	const MONTHLYDOW *const its = &of->Type.MonthlyDOW;
	switch (of->TriggerType) {
	case TASK_TIME_TRIGGER_DAILY:
		return of->Type.Daily.DaysInterval;
	case TASK_TIME_TRIGGER_WEEKLY:
		return of->Type.Weekly.WeeksInterval && of->Type.Weekly.rgfDaysOfTheWeek && of->Type.Weekly.rgfDaysOfTheWeek <= 0x7f;
	case TASK_TIME_TRIGGER_MONTHLYDATE:
		if (date->rgfMonths > 0xfff)
			return FALSE;
		for (UINT month = 1; month <= 12; ++month)
			if (date->rgfMonths >> (month - 1) & 1 && date->rgfDays << (32 - days_in_month(LEAP_YEAR, month)))
				return TRUE;
		return FALSE;
	case TASK_TIME_TRIGGER_MONTHLYDOW:
		return its->wWhichWeek >= TASK_FIRST_WEEK && its->wWhichWeek <= TASK_LAST_WEEK && its->rgfDaysOfTheWeek && its->rgfDaysOfTheWeek <= 0x7f && its->rgfMonths && its->rgfMonths <= 0xfff;
	default:
		return TRUE;
	}
}

/* Day zero was a Monday, and weeks begin on Sunday. */
static BOOL is_day(const TASK_TRIGGER *of, INT64 begin, INT64 day)
{
	const UINT weekday = (UINT)((day + 1) % 7);
	SYSTEMTIME date;
	switch (of->TriggerType) {
	case TASK_TIME_TRIGGER_ONCE:
		return day == begin;
	case TASK_TIME_TRIGGER_DAILY:
		return of->Type.Daily.DaysInterval && !((day - begin) % of->Type.Daily.DaysInterval);
	case TASK_TIME_TRIGGER_WEEKLY:
		return of->Type.Weekly.WeeksInterval && !(((day + 1) / 7 - (begin + 1) / 7) % of->Type.Weekly.WeeksInterval) && of->Type.Weekly.rgfDaysOfTheWeek >> weekday & 1;
	case TASK_TIME_TRIGGER_MONTHLYDATE:
		time_of(day * MINUTES_IN_DAY, &date);
		return of->Type.MonthlyDate.rgfMonths >> (date.wMonth - 1) & 1 && of->Type.MonthlyDate.rgfDays >> (date.wDay - 1) & 1;
	case TASK_TIME_TRIGGER_MONTHLYDOW: {
		const MONTHLYDOW *const its = &of->Type.MonthlyDOW;
		time_of(day * MINUTES_IN_DAY, &date);
		if (!(its->rgfMonths >> (date.wMonth - 1) & 1) || !(its->rgfDaysOfTheWeek >> weekday & 1))
			return FALSE;
		return its->wWhichWeek == TASK_LAST_WEEK ? date.wDay + 7u > days_in_month(date.wYear, date.wMonth) : (date.wDay - 1) / 7 + 1 == its->wWhichWeek;
	}
	default:
		return FALSE;
	}
}

INT64 next_of(const TASK_TRIGGER *of, INT64 from)
{
	const INT64 begin = day_of(of->wBeginYear, of->wBeginMonth, of->wBeginDay), start = of->wStartHour * 60 + of->wStartMinute;
	const INT64 end = of->rgFlags & TASK_TRIGGER_FLAG_HAS_END_DATE ? day_of(of->wEndYear, of->wEndMonth, of->wEndDay) : NO_TIME;
	if (of->rgFlags & TASK_TRIGGER_FLAG_DISABLED || begin == NO_TIME)
		return NO_TIME;
	/* The times of a day may go on into the next ones. */
	INT64 day = from / MINUTES_IN_DAY - of->MinutesDuration / MINUTES_IN_DAY - 1;
	if (day < begin)
		day = begin;
	INT64 best = NO_TIME;
	for (const INT64 last = day + MOST_DAYS; day < last && (end == NO_TIME || day <= end); ++day) {
		INT64 time = day * MINUTES_IN_DAY + start;
		if (best != NO_TIME && time >= best)
			break;
		if (!is_day(of, begin, day))
			continue;
		if (time < from && of->MinutesInterval) {
			const INT64 steps = (from - time + of->MinutesInterval - 1) / of->MinutesInterval;
			if (steps * of->MinutesInterval < of->MinutesDuration)
				time += steps * of->MinutesInterval;
		}
		if (time >= from && (best == NO_TIME || time < best))
			best = time;
	}
	return best;
}

/* ---- in words ---- */

typedef struct words {
	WCHAR text[1024];
	UINT size;
} words;

static void say(words *to, const WCHAR *text)
{
	while (*text && to->size + 1 < ARRAYSIZE(to->text))
		to->text[to->size++] = *text++;
	to->text[to->size] = 0;
}
static void say_number(words *to, UINT number)
{
	WCHAR text[16];
	wsprintfW(text, L"%u", number);
	say(to, text);
}

/* The names whose bits are set, one after the other, from the one that has a bit. */
static void say_names(words *to, UINT bits, UINT count, LCTYPE first, UINT bit)
{
	BOOL any = FALSE;
	for (UINT at = 0; at < count; ++at) {
		WCHAR name[80];
		if (!(bits >> (at + bit) % count & 1))
			continue;
		if (any)
			say(to, L", ");
		GetLocaleInfoW(LOCALE_USER_DEFAULT, first + at, name, ARRAYSIZE(name));
		say(to, name);
		any = TRUE;
	}
}

static void say_date(words *to, const WCHAR *before, WORD year, WORD month, WORD day)
{
	const SYSTEMTIME date = {.wYear = year, .wMonth = month, .wDay = day};
	WCHAR text[80];
	say(to, before);
	if (GetDateFormatW(LOCALE_USER_DEFAULT, DATE_SHORTDATE, &date, NULL, text, ARRAYSIZE(text)))
		say(to, text);
}
