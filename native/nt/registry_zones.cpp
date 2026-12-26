// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.
#include "registry.h"
#include "time_zones.h"

#include <cstring>

namespace raven {

namespace {

constexpr std::u16string_view zones_key = u"HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Time Zones";
constexpr std::u16string_view clock_key = u"HKEY_LOCAL_MACHINE\\SYSTEM\\CurrentControlSet\\Control\\TimeZoneInformation";

std::u16string capitals(std::u16string_view text)
{
	std::u16string result(text);
	for (auto &character : result)
		if (character >= u'a' && character <= u'z')
			character = char16_t(character - (u'a' - u'A'));
	return result;
}

template<class T>
std::vector<uint8_t> bytes_of(const T &value)
{
	std::vector<uint8_t> bytes(sizeof value);
	std::memcpy(bytes.data(), &value, sizeof value);
	return bytes;
}

std::vector<uint8_t> text_bytes(std::u16string_view text)
{
	std::vector<uint8_t> bytes(text.size() * 2 + 2);
	std::memcpy(bytes.data(), text.data(), text.size() * 2);
	return bytes;
}

}

void NativeRegistry::show_time_zones(std::u16string_view folded)
{
	if (zones_shown || seeding)
		return;
	static const std::u16string zones_folded = capitals(zones_key), clock_folded = capitals(clock_key);
	if (!folded.starts_with(zones_folded) && !folded.starts_with(clock_folded))
		return;
	zones_shown = true;
	add_time_zones();
}

void NativeRegistry::add_time_zones()
{
	// The rules of every year of every zone take a while to work out, and do not change while the program runs.
	using Entry = std::pair<std::u16string, std::vector<Value>>;
	static const std::vector<Entry> entries = [] {
		constexpr uint32_t text = 1, binary = 3, number = 4;
		std::vector<Entry> made;
		made.push_back({std::u16string(zones_key), {}});
		for (const auto &zone : windows_zones()) {
			const auto key = std::u16string(zones_key) + u"\\" + zone.key;
			made.push_back({key, {{u"Display", text, text_bytes(zone.display)}, {u"Dlt", text, text_bytes(zone.daylight_name())},
				{u"Std", text, text_bytes(zone.standard_name())}, {u"TZI", binary, bytes_of(rules_now(zone))}}});
			const auto years = changing_years(zone);
			if (!years)
				continue;
			std::vector<Value> rules{{u"FirstEntry", number, bytes_of(uint32_t(years->first))}, {u"LastEntry", number, bytes_of(uint32_t(years->second))}};
			for (int year = years->first; year <= years->second; ++year) {
				std::u16string name;
				for (const char digit : std::to_string(year))
					name += char16_t(digit);
				rules.push_back({name, binary, bytes_of(rules_of(zone, year))});
			}
			made.push_back({key + u"\\Dynamic DST", std::move(rules)});
		}
		if (const auto *zone = host_zone()) {
			const auto rules = rules_now(*zone);
			const bool daylight = rules.standard[1] && zone_at(::time(nullptr)).offset_minutes != -rules.bias;
			made.push_back({std::u16string(clock_key), {{u"ActiveTimeBias", number, bytes_of(rules.bias + (daylight ? rules.daylight_bias : 0))},
				{u"Bias", number, bytes_of(rules.bias)}, {u"DaylightBias", number, bytes_of(rules.daylight_bias)},
				{u"DaylightName", text, text_bytes(zone->daylight_name())}, {u"DaylightStart", binary, bytes_of(rules.daylight)},
				{u"DynamicDaylightTimeDisabled", number, bytes_of(uint32_t(0))}, {u"StandardBias", number, bytes_of(rules.standard_bias)},
				{u"StandardName", text, text_bytes(zone->standard_name())}, {u"StandardStart", binary, bytes_of(rules.standard)},
				{u"TimeZoneKeyName", text, text_bytes(zone->key)}}});
		}
		return made;
	}();
	for (const auto &[path, values] : entries) {
		const auto folded = capitals(path);
		if (keys.contains(folded))
			continue;
		// The keys above are there, or are made as those a program finds on every system.
		for (size_t end = folded.find(u'\\'); end != folded.npos; end = folded.find(u'\\', end + 1))
			if (!keys.contains(folded.substr(0, end)))
				keys.emplace(folded.substr(0, end), Key{path.substr(0, end), {}, true});
		Key key{path, {}, true};
		for (const auto &value : values)
			key.values.emplace(capitals(value.name), value);
		keys.emplace(folded, std::move(key));
	}
}

}
