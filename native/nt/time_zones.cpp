// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.
#include "time_zones.h"
#include "kernel_context.h"
#include "text.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <version>

namespace raven {

namespace {

// Civil date from days since 1970-01-01 (proleptic Gregorian), after Howard Hinnant's public-domain algorithm.
struct Civil {
	int year;
	unsigned month, day;
};

Civil civil_from_days(int64_t days)
{
	days += 719468;
	const int64_t era = (days >= 0 ? days : days - 146096) / 146097;
	const unsigned day_of_era = unsigned(days - era * 146097);
	const unsigned year_of_era = (day_of_era - day_of_era / 1460 + day_of_era / 36524 - day_of_era / 146096) / 365;
	const int64_t year = int64_t(year_of_era) + era * 400;
	const unsigned day_of_year = day_of_era - (365 * year_of_era + year_of_era / 4 - year_of_era / 100);
	const unsigned shifted = (5 * day_of_year + 2) / 153;
	const unsigned day = day_of_year - (153 * shifted + 2) / 5 + 1;
	const unsigned month = shifted < 10 ? shifted + 3 : shifted - 9;
	return {int(year + (month <= 2)), month, day};
}

int64_t days_from_civil(int year, unsigned month, unsigned day)
{
	year -= month <= 2;
	const int64_t era = (year >= 0 ? year : year - 399) / 400;
	const unsigned year_of_era = unsigned(year - era * 400);
	const unsigned day_of_year = (153 * (month > 2 ? month - 3 : month + 9) + 2) / 5 + day - 1;
	const unsigned day_of_era = year_of_era * 365 + year_of_era / 4 - year_of_era / 100 + day_of_year;
	return era * 146097 + int64_t(day_of_era) - 719468;
}

#include "time_zones.inc"

// The years Windows keeps rules of begin about here; one before has the rules of the first.
constexpr int first_year_kept = 2003;
constexpr int64_t ticks_per_minute = 600000000LL;

bool same_name(std::u16string_view one, std::u16string_view other)
{
	return std::ranges::equal(one, other, [](char16_t left, char16_t right) { return upper_case(left) == upper_case(right); });
}

// One change of a zone's clock: the moment, and how far ahead of the world it was before and is after.
struct Change {
	time_t at;
	int before, after;
};

time_t start_of(int year) { return time_t(days_from_civil(year, 1, 1)) * 86400; }

// What a year of a clock is as rules: the lesser of its offsets is standard time, and each change is the weekday of the month it falls
// on, at the local time of the clock it leaves. A year whose clock never moves has no rules.
ZoneRules rules_from(int year, int offset, const std::vector<Change> &changes)
{
	const time_t middle = start_of(year) + 182 * 86400;
	int later = offset;
	for (const auto &change : changes)
		if (change.at <= middle)
			later = change.after;
	const int standard = std::min(offset, later), daylight = std::max(offset, later);
	ZoneRules rules{-standard, 0, standard - daylight, {}, {}};
	if (standard == daylight)
		return rules;
	const auto weekday = [&](unsigned month, unsigned day) { return uint16_t(((days_from_civil(year, month, day) + 4) % 7 + 7) % 7); };
	bool starts = false, ends = false;
	for (const auto &change : changes) {
		const time_t local = change.at + time_t(change.before) * 60;
		tm clock{};
		::gmtime_r(&local, &clock);
		const int month_days = int(days_from_civil(year + (clock.tm_mon == 11), unsigned(clock.tm_mon + 1) % 12 + 1, 1) -
			days_from_civil(year, unsigned(clock.tm_mon + 1), 1));
		const auto occurrence = clock.tm_mday + 7 > month_days ? 5 : (clock.tm_mday - 1) / 7 + 1;
		(change.after == daylight ? rules.daylight : rules.standard) = {0, uint16_t(clock.tm_mon + 1), uint16_t(clock.tm_wday), uint16_t(occurrence),
			uint16_t(clock.tm_hour), uint16_t(clock.tm_min), uint16_t(clock.tm_sec), 0};
		(change.after == daylight ? starts : ends) = true;
	}
	// A zone that keeps daylight time from some day on, as America/Vancouver does from 2026, has a year whose daylight time never ends;
	// one that leaves it has a year that starts in it. Windows describes such a year with a change at its last instant (the last weekday
	// of December at 23:59:59.999) or at its first (the first weekday of January at midnight).
	if (starts && !ends)
		rules.standard = {0, 12, weekday(12, 31), 5, 23, 59, 59, 999};
	if (ends && !starts)
		rules.daylight = {0, 1, weekday(1, 1), 1, 0, 0, 0, 0};
	return rules;
}

// The rules of the system's own clock, found by stepping through the days of the year.
ZoneRules rules_here(int year)
{
	const time_t start = start_of(year);
	std::vector<Change> changes;
	int previous = zone_at(start).offset_minutes;
	for (int day = 1; day <= 366; ++day) {
		const time_t at = start + time_t(day) * 86400;
		const int now = zone_at(at).offset_minutes;
		if (now != previous) {
			// The first second of the new offset, between the two days.
			time_t low = at - 86400, high = at;
			while (high - low > 1) {
				const time_t between = low + (high - low) / 2;
				(zone_at(between).offset_minutes == previous ? low : high) = between;
			}
			changes.push_back({high, previous, now});
		}
		previous = now;
	}
	return rules_from(year, zone_at(start).offset_minutes, changes);
}

int year_now()
{
	const time_t now = ::time(nullptr);
	tm local{};
	::localtime_r(&now, &local);
	return local.tm_year + 1900;
}

const WindowsZone *zone_of_place(std::string_view place)
{
	for (const auto &[zone, places] : zone_places) {
		const std::string_view list(places);
		for (size_t at = list.find(place); at != list.npos; at = list.find(place, at + 1))
			if ((!at || list[at - 1] == ' ') && (at + place.size() == list.size() || list[at + place.size()] == ' '))
				return find_zone(zone);
	}
	return nullptr;
}
