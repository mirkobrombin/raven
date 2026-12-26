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

// The minutes a clock with these rules is ahead of the world's at a moment, none for rules no year can have. The moment is one of the
// world, or what the clock shows. An hour the clock leaves out is already daylight time, but for the calls that take a zone by its name.
enum class Clock { world, local, named_local };
std::optional<int> offset_at(const ZoneRules &rules, uint64_t ticks, Clock clock)
{
	if (!rules.standard[1] || !rules.daylight[1])
		return -rules.bias;
	const int standard = -(rules.bias + rules.standard_bias), daylight = -(rules.bias + rules.daylight_bias);
	const int64_t moment = int64_t(ticks) + (clock == Clock::world ? standard * ticks_per_minute : 0);
	const int year = civil_from_days(moment / (864000000000LL) - 134774).year;
	const auto change = [year](std::array<uint16_t, 8> date) -> std::optional<int64_t> {
		if (!date[0]) {
			const unsigned month = date[1], wanted = date[2], which = date[3];
			if (month > 12 || wanted > 6 || which < 1 || which > 5)
				return std::nullopt;
			const int64_t first = days_from_civil(year, month, 1), next = days_from_civil(year + (month == 12), month % 12 + 1, 1);
			int64_t day = first + int64_t(wanted + 7 - uint64_t(first + 4 + 7 * 1000000) % 7) % 7 + (which - 1) * 7;
			if (day >= next)
				day -= 7;
			date = {uint16_t(year), uint16_t(month), 0, uint16_t(day - first + 1), date[4], date[5], date[6], date[7]};
		}
		std::array<uint8_t, 16> bytes;
		std::memcpy(bytes.data(), date.data(), 16);
		const auto found = ticks_from(bytes);
		return found ? std::optional(int64_t(*found)) : std::nullopt;
	};
	auto start = change(rules.daylight), end = change(rules.standard);
	if (!start || !end)
		return std::nullopt;
	if (clock == Clock::world)
		*end += (standard - daylight) * ticks_per_minute;
	else if (clock == Clock::named_local)
		*start += (daylight - standard) * ticks_per_minute;
	const bool in_daylight = *start < *end ? moment >= *start && moment < *end : moment >= *start || moment < *end;
	return in_daylight ? daylight : standard;
}

// The moment a clock shows for one of the world, or the other way.
std::optional<uint64_t> converted(const ZoneRules &rules, uint64_t ticks, bool to_local, bool named)
{
	const auto offset = offset_at(rules, ticks, to_local ? Clock::world : named ? Clock::named_local : Clock::local);
	if (!offset)
		return std::nullopt;
	const int64_t result = int64_t(ticks) + (to_local ? *offset : -*offset) * ticks_per_minute;
	return result < 0 ? std::nullopt : std::optional(uint64_t(result));
}

// A TIME_ZONE_INFORMATION, and with a key the longer DYNAMIC_TIME_ZONE_INFORMATION.
std::vector<uint8_t> zone_bytes(const ZoneRules &rules, std::u16string_view standard, std::u16string_view daylight, const std::u16string *key)
{
	std::vector<uint8_t> bytes(key ? 432 : 172);
	const auto text = [&](size_t at, std::u16string_view value, size_t room) {
		value = value.substr(0, room - 1);
		std::memcpy(bytes.data() + at, value.data(), value.size() * 2);
	};
	std::memcpy(bytes.data(), &rules.bias, 4);
	text(4, standard, 32);
	std::memcpy(bytes.data() + 68, rules.standard.data(), 16);
	std::memcpy(bytes.data() + 84, &rules.standard_bias, 4);
	text(88, daylight, 32);
	std::memcpy(bytes.data() + 152, rules.daylight.data(), 16);
	std::memcpy(bytes.data() + 168, &rules.daylight_bias, 4);
	if (key)
		text(172, *key, 128);
	return bytes;
}

// The rules a program wrote into a TIME_ZONE_INFORMATION.
ZoneRules rules_read(ApiCall &call, uint64_t address)
{
	const auto bytes = call.read(address, 172);
	ZoneRules rules;
	std::memcpy(&rules.bias, bytes.data(), 4);
	std::memcpy(rules.standard.data(), bytes.data() + 68, 16);
	std::memcpy(&rules.standard_bias, bytes.data() + 84, 4);
	std::memcpy(rules.daylight.data(), bytes.data() + 152, 16);
	std::memcpy(&rules.daylight_bias, bytes.data() + 168, 4);
	return rules;
}

// The names of the clock's two times: those of Windows, or for a zone it does not know the short ones of the system.
struct Names {
	std::u16string standard, daylight, key;
};
Names names_here(int year)
{
	if (const auto *zone = host_zone())
		return {zone->standard_name(), zone->daylight_name(), zone->key};
	auto first = zone_at(start_of(year)), second = zone_at(start_of(year) + 182 * 86400);
	if (first.offset_minutes > second.offset_minutes)
		std::swap(first, second);
	const auto standard = from_utf8(first.name);
	return {standard, from_utf8(second.name), standard};
}

void convert(ApiCall &call, bool to_local, bool named)
{
	const auto ticks = ticks_from(call.read(call[1], 16));
	if (!ticks) {
		call.fail(87);
		return;
	}
	std::optional<uint64_t> result;
	if (!call[0]) {
		const int64_t moment = int64_t(*ticks);
		// The clock of this system, whose database knows its past; a local time is looked up as if it were one of the world first.
		int offset = zone_at(time_t((moment - int64_t(filetime_epoch_offset)) / 10000000)).offset_minutes;
		if (!to_local)
			offset = zone_at(time_t((moment - offset * ticks_per_minute - int64_t(filetime_epoch_offset)) / 10000000)).offset_minutes;
		const int64_t there = moment + (to_local ? offset : -offset) * ticks_per_minute;
		if (there >= 0)
			result = uint64_t(there);
	} else if (named) {
		const auto key = call.wide(call[0] + 172, 128);
		const auto *zone = find_zone(key);
		if (!zone) {
			call.fail(2);
			return;
		}
		const int year = civil_from_days(int64_t(*ticks / 864000000000ULL) - 134774).year;
		// The last year a clock can show is not one these calls take.
		if (year < 30827)
			result = converted(call.load<uint8_t>(call[0] + 428) ? rules_now(*zone) : rules_of(*zone, year), *ticks, to_local, true);
	} else {
		result = converted(rules_read(call, call[0]), *ticks, to_local, false);
	}
	if (!result) {
		call.fail(87);
		return;
	}
	call.write(call[2], system_time(*result));
	call.ret(1);
}

}

// SYSTEMTIME: year, month, weekday, day, hour, minute, second, milliseconds as 16-bit words.
std::vector<uint8_t> system_time(uint64_t ticks)
{
	const uint64_t seconds = ticks / 10000000ULL;
	const int64_t days = int64_t(seconds / 86400);
	const auto civil = civil_from_days(days - 134774);
	const uint16_t fields[8] = {uint16_t(civil.year), uint16_t(civil.month), uint16_t((days + 1) % 7), uint16_t(civil.day),
		uint16_t(seconds % 86400 / 3600), uint16_t(seconds % 3600 / 60), uint16_t(seconds % 60), uint16_t(ticks / 10000 % 1000)};
	std::vector<uint8_t> bytes(16);
	std::memcpy(bytes.data(), fields, 16);
	return bytes;
}

std::optional<uint64_t> ticks_from(std::span<const uint8_t> bytes)
{
	uint16_t fields[8];
	std::memcpy(fields, bytes.data(), 16);
	if (fields[1] < 1 || fields[1] > 12 || fields[3] < 1 || fields[3] > 31 || fields[4] > 23 || fields[5] > 59 || fields[6] > 59 || fields[7] > 999 || fields[0] < 1601)
		return std::nullopt;
	static constexpr int month_days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
	const bool leap = fields[0] % 4 == 0 && (fields[0] % 100 != 0 || fields[0] % 400 == 0);
	if (fields[3] > month_days[fields[1] - 1] + (fields[1] == 2 && leap))
		return std::nullopt;
	const int64_t days = days_from_civil(fields[0], fields[1], fields[3]) + 134774;
	return (uint64_t(days) * 86400ULL + fields[4] * 3600ULL + fields[5] * 60ULL + fields[6]) * 10000000ULL + fields[7] * 10000ULL;
}

ZoneInfo zone_at(time_t instant)
{
	tm local{};
	::localtime_r(&instant, &local);
	return {int(local.tm_gmtoff / 60), local.tm_isdst > 0, local.tm_zone ? local.tm_zone : "UTC"};
}

std::u16string WindowsZone::standard_name() const { return standard ? standard : key; }

std::u16string WindowsZone::daylight_name() const
{
	if (daylight)
		return daylight;
	std::u16string name(key);
	const std::u16string_view usual = u"Standard Time";
	if (const auto at = name.find(usual); at != name.npos)
		name.replace(at, usual.size(), u"Daylight Time");
	return name;
}

std::span<const WindowsZone> windows_zones() { return zones; }

const WindowsZone *find_zone(std::u16string_view key)
{
	const auto found = std::ranges::find_if(zones, [&](const WindowsZone &zone) { return same_name(zone.key, key); });
	return found == std::end(zones) ? nullptr : &*found;
}

const WindowsZone *host_zone()
{
	static const WindowsZone *const found = []() -> const WindowsZone * {
		std::string place;
		if (const char *given = std::getenv("TZ"); given && *given) {
			place = *given == ':' ? given + 1 : given;
		} else {
			std::error_code error;
			auto link = std::filesystem::path("/etc/localtime");
			for (int depth = 0; depth < 4 && std::filesystem::is_symlink(link, error) && link.string().find("zoneinfo/") == std::string::npos; ++depth) {
				const auto target = std::filesystem::read_symlink(link, error);
				link = target.is_absolute() ? target : link.parent_path() / target;
			}
			place = link.string();
		}
		if (const auto at = place.find("zoneinfo/"); at != place.npos)
			place = place.substr(at + 9);
		else if (place.starts_with('/'))
			place = "UTC";
		for (const std::string_view other : {"posix/", "right/"})
			if (place.starts_with(other))
				place.erase(0, other.size());
		const auto *zone = zone_of_place(place);
		// What the clock shows is right in any case: a name whose clock is another one is not its name.
		return zone && rules_now(*zone).bias == rules_here(year_now()).bias ? zone : nullptr;
	}();
	return found;
}

ZoneRules rules_of(const WindowsZone &zone, int year)
{
	year = std::clamp(year, first_year_kept, 2100);
#if __cpp_lib_chrono >= 201907L
	try {
		const auto *place = *zone.place ? std::chrono::locate_zone(zone.place) : nullptr;
		if (place) {
			using namespace std::chrono;
			const sys_seconds start{seconds(start_of(year))}, end{seconds(start_of(year + 1))};
			const auto minutes_of = [](const sys_info &about) { return int(duration_cast<minutes>(about.offset).count()); };
			auto about = place->get_info(start);
			const int first = minutes_of(about);
			std::vector<Change> changes;
			while (about.end < end) {
				const auto next = place->get_info(about.end);
				if (minutes_of(next) != minutes_of(about))
					changes.push_back({time_t(next.begin.time_since_epoch().count()), minutes_of(about), minutes_of(next)});
				about = next;
			}
			auto rules = rules_from(year, first, changes);
			// A clock that is never moved keeps the hour it would be moved by.
			if (!rules.standard[1])
				rules.daylight_bias = zone.known.daylight_bias;
			return rules;
		}
	} catch (const std::runtime_error &) {
		// The system has no database, or none that knows the place.
	}
#endif
	return zone.known;
}

ZoneRules rules_now(const WindowsZone &zone) { return rules_of(zone, year_now()); }

std::optional<std::pair<int, int>> changing_years(const WindowsZone &zone)
{
	const int begin = first_year_kept, end = year_now() + 5;
	int first = begin, last = end;
	const auto oldest = rules_of(zone, begin), newest = rules_of(zone, end);
	while (first < end && rules_of(zone, first + 1) == oldest)
		++first;
	if (first == end)
		return std::nullopt;
	while (last > begin && rules_of(zone, last - 1) == newest)
		--last;
	return std::pair(first, last);
}

void register_time_zone_api(ApiRegistry &registry)
{
	const auto here = [](ApiCall &call, bool dynamic) {
		const int year = year_now();
		const auto rules = rules_here(year);
		const auto names = names_here(year);
		call.write(call[0], zone_bytes(rules, names.standard, names.daylight, dynamic ? &names.key : nullptr));
		// Daylight time is whatever the clock is ahead of the year's standard time by, whatever the zone calls it: America/Vancouver's
		// lasting daylight time is named MST, a standard time to the host.
		call.ret(!rules.standard[1] ? 0 : zone_at(::time(nullptr)).offset_minutes != -rules.bias ? 2 : 1);
	};
	registry.add("GetTimeZoneInformation", 1, [here](ApiCall &call) { here(call, false); });
	registry.add("GetDynamicTimeZoneInformation", 1, [here](ApiCall &call) { here(call, true); });
	// A year's rules for the zone named, or for the clock of this system when none is.
	registry.add("GetTimeZoneInformationForYear", 3, [](ApiCall &call) {
		if (!call[2]) {
			call.fail(87);
			return;
		}
		const int year = uint16_t(call[0]) ? int(uint16_t(call[0])) : year_now();
		if (!call[1]) {
			const auto names = names_here(year);
			call.write(call[2], zone_bytes(rules_here(year), names.standard, names.daylight, nullptr));
			call.ret(1);
			return;
		}
		const auto key = call.wide(call[1] + 172, 128);
		const auto *zone = find_zone(key);
		// The clock of this system may follow a zone Windows has no name for.
		const auto names = names_here(year);
		if (!zone && (key.empty() || key != names.key)) {
			call.fail(2);
			return;
		}
		const bool lasting = call.load<uint8_t>(call[1] + 428);
		if (zone)
			call.write(call[2], zone_bytes(lasting ? rules_now(*zone) : rules_of(*zone, year), zone->standard_name(),
				zone->daylight_name(), nullptr));
		else
			call.write(call[2], zone_bytes(rules_here(lasting ? year_now() : year), names.standard, names.daylight, nullptr));
		call.ret(1);
	});
	registry.add("SystemTimeToTzSpecificLocalTime", 3, [](ApiCall &call) { convert(call, true, false); });
	registry.add("SystemTimeToTzSpecificLocalTimeEx", 3, [](ApiCall &call) { convert(call, true, true); });
	registry.add("TzSpecificLocalTimeToSystemTime", 3, [](ApiCall &call) { convert(call, false, false); });
	registry.add("TzSpecificLocalTimeToSystemTimeEx", 3, [](ApiCall &call) { convert(call, false, true); });
	registry.add("EnumDynamicTimeZoneInformation", 2, [](ApiCall &call) {
		if (!call[1]) {
			call.ret(87);
			return;
		}
		if (call.u32(0) >= std::size(zones)) {
			call.ret(259);
			return;
		}
		const auto &zone = zones[call.u32(0)];
		const std::u16string key = zone.key;
		call.write(call[1], zone_bytes(rules_now(zone), zone.standard_name(), zone.daylight_name(), &key));
		call.ret(0);
	});
	registry.add("GetDynamicTimeZoneInformationEffectiveYears", 3, [](ApiCall &call) {
		if (!call[0] || !call[1] || !call[2]) {
			call.ret(87);
			return;
		}
		const auto *zone = find_zone(call.wide(call[0] + 172, 128));
		const auto years = zone ? changing_years(*zone) : std::nullopt;
		if (!years) {
			call.ret(2);
			return;
		}
		call.store<uint32_t>(call[1], uint32_t(years->first));
		call.store<uint32_t>(call[2], uint32_t(years->second));
		call.ret(0);
	});
}

}
