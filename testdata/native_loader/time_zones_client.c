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
