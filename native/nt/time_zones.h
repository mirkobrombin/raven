// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.
#pragma once
#include <array>
#include <cstdint>
#include <ctime>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace raven {

class ApiRegistry;

// A moment as 100 nanosecond steps since 1601, and as a SYSTEMTIME; there is none for a date that does not exist.
std::vector<uint8_t> system_time(uint64_t ticks);
std::optional<uint64_t> ticks_from(std::span<const uint8_t> bytes);

// How far local time is ahead of the world's in minutes at a moment, whether that is daylight time, and the zone's short name.
struct ZoneInfo {
	int offset_minutes;
	bool daylight;
	std::string name;
};
ZoneInfo zone_at(time_t instant);

// The rules of a zone as the registry keeps them: how many minutes are added to local time, how many more in standard and in daylight
// time, and when each of the two begins, as a SYSTEMTIME that says which weekday of a month, or none.
struct ZoneRules {
	int32_t bias, standard_bias, daylight_bias;
	std::array<uint16_t, 8> standard, daylight;
	bool operator==(const ZoneRules &) const = default;
};
static_assert(sizeof(ZoneRules) == 44);

// A zone as Windows names it. The names of its two times are the key's own when there are none here.
struct WindowsZone {
	const char16_t *key, *standard, *daylight, *display;
	const char *place;
	ZoneRules known;
	std::u16string standard_name() const;
	std::u16string daylight_name() const;
};
std::span<const WindowsZone> windows_zones();
const WindowsZone *find_zone(std::u16string_view key);
// The zone the clock of this system follows, when Windows has a name for it.
const WindowsZone *host_zone();
// The rules of a year, by the time zone database of the system when it has one, and the first and the last year whose rules are not those
// of the years before and after, when there are such years.
ZoneRules rules_of(const WindowsZone &zone, int year);
ZoneRules rules_now(const WindowsZone &zone);
std::optional<std::pair<int, int>> changing_years(const WindowsZone &zone);

void register_time_zone_api(ApiRegistry &registry);

}
