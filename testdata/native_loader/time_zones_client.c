/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * Moments in time zones a program gives: rules of its own, those of the zones Windows names, in years that had other rules, and the hours
 * a change of the clock leaves out or gives twice. */
#include <windows.h>
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "time_zones_answers.inc"
#endif

typedef BOOL (WINAPI *convert_ex)(const DYNAMIC_TIME_ZONE_INFORMATION *zone, const SYSTEMTIME *from, SYSTEMTIME *to);

static convert_ex to_local, to_world;
static DWORD (WINAPI *each_zone)(DWORD index, DYNAMIC_TIME_ZONE_INFORMATION *zone);
static DWORD (WINAPI *known_years)(const DYNAMIC_TIME_ZONE_INFORMATION *zone, DWORD *first, DWORD *last);

static void show_time(const char *what, BOOL done, const SYSTEMTIME *time)
{
	if (!done) {
		note(" %s", what);
		note(" fails %lu", GetLastError());
		return;
	}
	note(" %s %d-%d-%d", what, time->wYear, time->wMonth, time->wDay);
	note(" (%d) %02d:%02d", time->wDayOfWeek, time->wHour, time->wMinute);
	note(":%02d.%d", time->wSecond, time->wMilliseconds);
}

static const SYSTEMTIME moments[] = {
	{2024, 1, 0, 15, 12, 30, 5, 250}, {2024, 7, 0, 15, 23, 30}, {2024, 3, 0, 31, 0, 59, 59, 999}, {2024, 3, 0, 31, 1}, {2024, 3, 0, 31, 2}, {2024, 3, 0, 31, 2, 30},
	{2024, 3, 0, 31, 3}, {2024, 10, 0, 27, 0, 30}, {2024, 10, 0, 27, 1}, {2024, 10, 0, 27, 2}, {2024, 10, 0, 27, 2, 30}, {2024, 10, 0, 27, 3}, {2024, 12, 0, 31, 23, 30},
	{2025, 1, 0, 1, 0, 30}, {1999, 7, 0, 1, 12}, {2006, 4, 0, 10, 12}, {2006, 3, 0, 20, 12}, {2030, 7, 0, 1, 12}, {1601, 1, 0, 1, 0, 30}, {30827, 7, 0, 1},
	{2024, 2, 0, 30, 1}, {2024, 13, 0, 1, 1}, {2024, 5, 0, 5, 24}, {1600, 5, 0, 5, 1}, {2024, 5, 3, 5, 6, 60}};

static void show_moments(const TIME_ZONE_INFORMATION *zone)
{
	for (int at = 0; at < ARRAYSIZE(moments); ++at) {
		SYSTEMTIME there = {0};
		BOOL done = SystemTimeToTzSpecificLocalTime(zone, &moments[at], &there);
		note("%d:", at);
		show_time("local", done, &there);
		done = TzSpecificLocalTimeToSystemTime(zone, &moments[at], &there);
		show_time("world", done, &there);
		note("\n");
	}
}

static void show_own_rules(void)
{
	static const struct {
		const char *name;
		LONG bias, standard, daylight;
		SYSTEMTIME ends, starts;
	} rules[] = {
		{"north", -60, 0, -60, {0, 10, 0, 5, 3}, {0, 3, 0, 5, 2}},
		{"south", 180, 0, -60, {0, 2, 0, 3, 0}, {0, 10, 0, 3, 0}},
		{"none", 300, 0, -60},
		{"biased", 300, 15, -60, {0, 11, 0, 1, 2}, {0, 3, 0, 2, 2}},
		{"fixed days", -60, 0, -60, {2024, 10, 0, 1, 3}, {2024, 5, 0, 1, 2}},
		{"half", -570, 0, -30, {0, 4, 0, 1, 3}, {0, 10, 0, 1, 2}},
		{"only start", -60, 0, -60, {0}, {0, 3, 0, 5, 2}},
		{"wrong day", -60, 0, -60, {0, 10, 7, 5, 3}, {0, 3, 0, 6, 2}},
		{"last instant", -60, 0, -60, {0, 12, 2, 5, 23, 59, 59, 999}, {0, 3, 0, 5, 2}},
	};
	for (int at = 0; at < ARRAYSIZE(rules); ++at) {
		TIME_ZONE_INFORMATION zone = {rules[at].bias, L"standard", rules[at].ends, rules[at].standard, L"daylight", rules[at].starts, rules[at].daylight};
		note("-- %s\n", rules[at].name);
		show_moments(&zone);
	}
}

static void show_rule(const char *what, const SYSTEMTIME *rule, LONG bias)
{
	note(" %s %ld", what, bias);
	note(" at %d-%d-%d", rule->wYear, rule->wMonth, rule->wDay);
	note(" (%d) %d:%d", rule->wDayOfWeek, rule->wHour, rule->wMinute);
	note(":%d.%d", rule->wSecond, rule->wMilliseconds);
}

static void show_named(void)
{
	static const WCHAR *const names[] = {L"W. Europe Standard Time", L"Eastern Standard Time", L"UTC", L"E. South America Standard Time", L"India Standard Time",
		L"w. europe standard time", L"Nowhere Standard Time", L""};
	for (int at = 0; at < ARRAYSIZE(names); ++at)
		for (int off = 0; off < 2; ++off) {
			DYNAMIC_TIME_ZONE_INFORMATION zone = {0};
			TIME_ZONE_INFORMATION rules;
			DWORD first = 7, last = 7;
			char name[64];
			lstrcpyW(zone.TimeZoneKeyName, names[at]);
			zone.DynamicDaylightTimeDisabled = (BOOLEAN)off;
			zone.Bias = -120;
			zone.DaylightBias = -60;
			WideCharToMultiByte(CP_ACP, 0, names[at], -1, name, sizeof name, NULL, NULL);
			note("-- '%s' %d\n", name, off);
			const DWORD error = known_years(&zone, &first, &last);
			note("years %lu\n", error);
			static const USHORT years[] = {1990, 2006, 2007, 2016, 2024, 2030};
			for (int year = 0; year < ARRAYSIZE(years); ++year) {
				SetLastError(0);
				ZeroMemory(&rules, sizeof rules);
				const BOOL done = GetTimeZoneInformationForYear(years[year], &zone, &rules);
				note("%d: %d", years[year], done);
				note(" %lu", done ? 0 : GetLastError());
				note(", %ld", rules.Bias);
				show_rule("standard", &rules.StandardDate, rules.StandardBias);
				show_rule("daylight", &rules.DaylightDate, rules.DaylightBias);
				note("\n");
			}
			for (int moment = 0; moment < ARRAYSIZE(moments); ++moment) {
				SYSTEMTIME there = {0};
				SetLastError(0);
				BOOL done = to_local(&zone, &moments[moment], &there);
				note("%d:", moment);
				show_time("local", done, &there);
				SetLastError(0);
				done = to_world(&zone, &moments[moment], &there);
				show_time("world", done, &there);
				note("\n");
			}
		}
}

/* The zones this system knows, as far as two systems can be expected to know the same. */
static void show_known(void)
{
	static const WCHAR *const looked[] = {L"UTC", L"GMT Standard Time", L"Romance Standard Time", L"Tokyo Standard Time", L"Pacific Standard Time",
		L"Nepal Standard Time", L"AUS Eastern Standard Time", L"Lord Howe Standard Time"};
	DYNAMIC_TIME_ZONE_INFORMATION zone;
	DWORD count = 0;
	int found = 0;
	while (!each_zone(count, &zone)) {
		for (int at = 0; at < ARRAYSIZE(looked); ++at)
			found += !lstrcmpW(zone.TimeZoneKeyName, looked[at]);
		++count;
	}
	note("many %d, found %d", count > 100, found);
	note(", then %lu\n", each_zone(count, &zone));
	for (int at = 0; at < ARRAYSIZE(looked); ++at) {
		WCHAR path[128] = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Time Zones\\", text[128];
		HKEY key;
		struct {
			LONG bias, standard, daylight;
			SYSTEMTIME ends, starts;
		} rules = {0};
		DWORD size = sizeof rules, kind = 0;
		lstrcatW(path, looked[at]);
		LONG error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, KEY_READ, &key);
		note("key %d: %ld", at, error);
		if (error) {
			note("\n");
			continue;
		}
		error = RegQueryValueExW(key, L"TZI", NULL, &kind, (BYTE *)&rules, &size);
		note(" rules %ld %lu %lu", error, kind, size);
		note(" %ld", rules.bias);
		show_rule("standard", &rules.ends, rules.standard);
		show_rule("daylight", &rules.starts, rules.daylight);
		static const WCHAR *const texts[] = {L"Display", L"Std", L"Dlt"};
		for (int value = 0; value < 3; ++value) {
			size = sizeof text;
			*text = 0;
			error = RegQueryValueExW(key, texts[value], NULL, &kind, (BYTE *)text, &size);
			note(" %ld %lu %d", error, kind, *text != 0);
		}
		note("\n");
		RegCloseKey(key);
	}
	DYNAMIC_TIME_ZONE_INFORMATION here;
	GetDynamicTimeZoneInformation(&here);
	BOOL named = FALSE;
	for (DWORD at = 0; !each_zone(at, &zone); ++at)
		if (!lstrcmpW(zone.TimeZoneKeyName, here.TimeZoneKeyName)) {
			named = TRUE;
			note("this zone: %d", zone.Bias == here.Bias);
			note(" %d", !lstrcmpW(zone.StandardName, here.StandardName));
			note(" %d", !lstrcmpW(zone.DaylightName, here.DaylightName));
			note("\n");
		}
	note("this zone is one of them: %d\n", named);
}

void raven_entry(void)
{
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	HMODULE kernel = GetModuleHandleA("kernel32.dll"), advapi = LoadLibraryA("advapi32.dll");
	to_local = (convert_ex)(void *)GetProcAddress(kernel, "SystemTimeToTzSpecificLocalTimeEx");
	to_world = (convert_ex)(void *)GetProcAddress(kernel, "TzSpecificLocalTimeToSystemTimeEx");
	each_zone = (void *)GetProcAddress(advapi, "EnumDynamicTimeZoneInformation");
	known_years = (void *)GetProcAddress(advapi, "GetDynamicTimeZoneInformationEffectiveYears");
	show_own_rules();
	show_named();
	show_known();
	measured_end();
}
